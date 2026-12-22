#include "esp/remote_id_receiver.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace remoteid {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr speed_t kBaud = B460800;
// The board reports every second and needs about one to boot.
constexpr int kSilenceMs = 4000;
constexpr size_t kMaxLine = 1024;
constexpr size_t kMaxQueued = 1000;

class Port {
public:
    explicit Port(const std::string& path)
        : fd(open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC)) {
        if (fd < 0) {
            throw std::runtime_error(errno == EACCES ? "NO PERMISSION FOR PORT"
                                                     : "CANNOT OPEN PORT");
        }
        ioctl(fd, TIOCEXCL);
        termios tio{};
        if (tcgetattr(fd, &tio) != 0) {
            release();
            throw std::runtime_error("NOT A SERIAL PORT");
        }
        cfmakeraw(&tio);
        tio.c_cflag |= CLOCAL | CREAD;
        // Keep DTR/RTS steady on close; toggling them can reset the chip.
        tio.c_cflag &= ~(HUPCL | CRTSCTS);
        cfsetspeed(&tio, kBaud);
        if (tcsetattr(fd, TCSANOW, &tio) != 0) {
            release();
            throw std::runtime_error("CANNOT CONFIGURE PORT");
        }
    }
    ~Port() { release(); }
    Port(const Port&) = delete;
    Port& operator=(const Port&) = delete;

    const int fd;

private:
    void release() {
        ioctl(fd, TIOCNXCL);
        close(fd);
    }
};

}  // namespace

std::vector<std::string> Receiver::findPorts() {
    namespace fs = std::filesystem;
    std::vector<std::string> ports;
    std::error_code ec;
    for (fs::directory_iterator it("/sys/class/tty", ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind("ttyUSB", 0) == 0) {
            ports.push_back("/dev/" + name);
        } else if (name.rfind("ttyACM", 0) == 0) {
            // Newer WCH bridges use the CDC driver. Leave other CDC devices
            // alone, among them the analyzer's ESP32-S3.
            std::error_code link_ec;
            const fs::path interface =
                fs::canonical(it->path() / "device", link_ec);
            std::ifstream in(interface.parent_path() / "idVendor");
            std::string vendor;
            if (!link_ec && in >> vendor && vendor == "1a86") {
                ports.push_back("/dev/" + name);
            }
        }
    }
    std::sort(ports.begin(), ports.end());
    return ports;
}

void Receiver::start(const std::string& port) {
    stop();
    forced_port_ = port;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = false;
        status_ = Status{};
        reports_.clear();
    }
    thread_ = std::thread(&Receiver::run, this);
}

void Receiver::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

Status Receiver::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

std::vector<Report> Receiver::takeReports() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Report> out;
    out.swap(reports_);
    return out;
}

bool Receiver::stopping() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_;
}

bool Receiver::sleepFor(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    return !wake_.wait_for(lock, milliseconds(ms), [this] { return stop_; });
}

void Receiver::setState(State state, const std::string& port,
                        const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.port = port;
    status_.error = error;
}

void Receiver::run() {
    do {
        const std::vector<std::string> ports =
            forced_port_.empty() ? findPorts()
                                 : std::vector<std::string>{forced_port_};
        if (ports.empty()) setState(State::Searching, "");
        for (const std::string& port : ports) {
            if (stopping()) return;
            try {
                // Keep showing the last error while retrying.
                if (status().state != State::Error) {
                    setState(State::Connecting, port);
                }
                listen(port);
            } catch (const std::exception& e) {
                setState(State::Error, port, e.what());
            }
        }
    } while (sleepFor(1000));
}

void Receiver::listen(const std::string& path) {
    const Port port(path);
    std::string line;
    bool connected = false;
    auto last_valid = Clock::now();
    while (!stopping()) {
        pollfd p{port.fd, POLLIN, 0};
        const int ready = poll(&p, 1, 100);
        if (ready < 0 && errno != EINTR) throw std::runtime_error("PORT ERROR");
        char chunk[1024];
        ssize_t n = 0;
        if (ready > 0) {
            n = read(port.fd, chunk, sizeof(chunk));
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                throw std::runtime_error("BOARD DISCONNECTED");
            }
        }
        for (ssize_t i = 0; i < n; ++i) {
            if (chunk[i] != '\n') {
                // Other devices may never send a newline.
                if (line.size() < kMaxLine) line += chunk[i];
                continue;
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            Report report;
            ReceiverInfo info;
            const LineType type = parseLine(line, report, info);
            line.clear();
            if (type == LineType::Invalid) continue;
            last_valid = Clock::now();
            if (!connected) setState(State::Receiving, path);
            connected = true;
            std::lock_guard<std::mutex> lock(mutex_);
            if (type == LineType::Info) {
                status_.info = info;
            } else if (reports_.size() < kMaxQueued) {
                reports_.push_back(std::move(report));
            }
        }
        if (Clock::now() - last_valid > milliseconds(kSilenceMs)) {
            throw std::runtime_error(connected ? "BOARD STOPPED SENDING"
                                               : "NO REMOTE ID FIRMWARE");
        }
    }
}

}  // namespace remoteid
