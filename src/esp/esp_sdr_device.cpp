#include "esp/esp_sdr_device.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace espsdr {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr unsigned kPreferredBins = 512;
constexpr int kReplyTimeoutMs = 3000;
constexpr int kStallTimeoutMs = 3000;

int remainingMs(Clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<milliseconds>(
        deadline - Clock::now()).count();
    return static_cast<int>(std::max<long long>(0, left));
}

std::string readWord(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::string word;
    in >> word;
    return word;
}

}  // namespace

std::string Device::findPort() {
    namespace fs = std::filesystem;
    std::vector<std::string> ports;
    std::error_code ec;
    for (fs::directory_iterator it("/sys/class/tty", ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind("ttyACM", 0) != 0) continue;
        // .../tty/ttyACM0/device is the USB interface; its parent is the
        // device that carries the IDs. 303a:1001 is the ROM's fixed identity
        // for the USB Serial/JTAG port.
        std::error_code link_ec;
        const fs::path interface = fs::canonical(it->path() / "device", link_ec);
        if (link_ec) continue;
        const fs::path usb = interface.parent_path();
        if (readWord(usb / "idVendor") == "303a" &&
            readWord(usb / "idProduct") == "1001") {
            ports.push_back("/dev/" + name);
        }
    }
    if (ports.empty()) return "";
    return *std::min_element(ports.begin(), ports.end());
}

void Device::start(const std::string& port, const Settings& settings) {
    stop();
    forced_port_ = port;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_ = settings;
        status_ = Status{};
        pending_frames_ = 0;
    }
    run_ = true;
    thread_ = std::thread(&Device::run, this);
}

void Device::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        run_ = false;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Device::configure(const Settings& settings) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (settings_ == settings) return;
    settings_ = settings;
    pending_frames_ = 0;
}

Status Device::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

Settings Device::wanted() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

void Device::setState(State state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.error = error;
    if (state != State::Streaming) {
        status_.frames_per_second = 0.0f;
        status_.coverage = 0.0f;
    }
}

bool Device::takeSpectrum(Spectrum& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pending_frames_ == 0) return false;
    if (pending_peak_) {
        out = pending_;
    } else {
        out.frequency_mhz = pending_.frequency_mhz;
        out.rate_hz = pending_.rate_hz;
        out.dbfs.resize(pending_power_.size());
        for (size_t i = 0; i < pending_power_.size(); ++i) {
            out.dbfs[i] = static_cast<float>(
                10.0 * std::log10(pending_power_[i] / pending_frames_));
        }
    }
    pending_frames_ = 0;
    return true;
}

void Device::addFrame(const Settings& settings, const SpectrumFrame& frame) {
    std::vector<float> dbfs = toDbfs(frame);
    std::lock_guard<std::mutex> lock(mutex_);
    // Settings changed while this frame was on the wire.
    if (settings != settings_) return;
    if (pending_frames_ > 0 && pending_.dbfs.size() != dbfs.size()) {
        pending_frames_ = 0;
    }
    if (pending_frames_ == 0) {
        pending_.frequency_mhz = settings.frequency_mhz;
        pending_.rate_hz = settings.rate_hz;
        pending_.dbfs.assign(dbfs.size(), -200.0f);
        pending_power_.assign(dbfs.size(), 0.0);
        pending_peak_ = settings.peak_detector;
    }
    for (size_t i = 0; i < dbfs.size(); ++i) {
        if (pending_peak_) {
            pending_.dbfs[i] = std::max(pending_.dbfs[i], dbfs[i]);
        } else {
            pending_power_[i] += std::pow(10.0, dbfs[i] / 10.0);
        }
    }
    ++pending_frames_;
}

void Device::run() {
    while (run_) {
        const std::string port =
            forced_port_.empty() ? findPort() : forced_port_;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.port = port;
        }
        if (port.empty()) {
            setState(State::Searching);
        } else {
            try {
                setState(State::Connecting);
                session(port);
            } catch (const std::exception& e) {
                setState(State::Error, e.what());
            }
            if (fd_ >= 0) {
                ioctl(fd_, TIOCNXCL);
                close(fd_);
                fd_ = -1;
            }
        }
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, milliseconds(1000), [this] { return !run_; });
    }
}

void Device::session(const std::string& port) {
    fd_ = open(port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        throw std::runtime_error(errno == EACCES ? "NO PERMISSION FOR PORT"
                                                 : "CANNOT OPEN PORT");
    }
    ioctl(fd_, TIOCEXCL);
    termios tio{};
    if (tcgetattr(fd_, &tio) != 0) throw std::runtime_error("NOT A SERIAL PORT");
    cfmakeraw(&tio);
    tio.c_cflag |= CLOCAL | CREAD;
    // Keep DTR/RTS steady on close; toggling them can reset the chip.
    tio.c_cflag &= ~(HUPCL | CRTSCTS);
    cfsetspeed(&tio, B115200);  // ignored by native USB
    if (tcsetattr(fd_, TCSANOW, &tio) != 0) {
        throw std::runtime_error("CANNOT CONFIGURE PORT");
    }

    synchronize();
    if (!run_) return;

    // "INFO" answers e.g. "S3SDR 6 burst 16380".
    send("INFO");
    std::string line;
    const auto deadline = Clock::now() + milliseconds(kReplyTimeoutMs);
    while (true) {
        if (!readLine(line, remainingMs(deadline))) {
            throw std::runtime_error("NO ESP-SDR FIRMWARE");
        }
        if (line.find("SDR ") != std::string::npos) break;
    }

    profiles_ = parseSpecInfo(query("SPECINFO?", "SPECINFO "));
    if (profiles_.empty()) throw std::runtime_error("NO SPECTRUM SUPPORT");

    const std::string limits = query("LIMITS?", "LIMITS ");
    int gain_min = 0;
    int gain_max = 0;
    const size_t gain = limits.find("\"gain\":[");
    if (gain != std::string::npos &&
        std::sscanf(limits.c_str() + gain, "\"gain\":[%d,%d", &gain_min,
                    &gain_max) == 2 && gain_max > 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.gain_max = gain_max;
    }

    while (run_) stream(wanted());
    send("RELEASE");
}

void Device::synchronize() {
    // The leading newline ends a stream left over from a crashed client. The
    // board may also still be booting, so repeat until it answers.
    const auto nonce = static_cast<unsigned long long>(
        Clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 10 && run_; ++attempt) {
        const std::string marker = "SYNC " + std::to_string(nonce + attempt);
        send("\n" + marker);
        const auto deadline = Clock::now() + milliseconds(500);
        std::string line;
        while (run_ && readLine(line, remainingMs(deadline))) {
            // Binary leftovers may precede the echo on the same "line".
            if (line.size() >= marker.size() &&
                line.compare(line.size() - marker.size(), marker.size(),
                             marker) == 0) {
                rx_.clear();
                return;
            }
        }
    }
    if (run_) throw std::runtime_error("NO ESP-SDR FIRMWARE");
}

const Profile& Device::selectProfile(uint32_t rate_hz) const {
    const Profile* best = nullptr;
    for (const Profile& p : profiles_) {
        if (p.rate_hz != rate_hz) continue;
        const auto distance = [](const Profile& q) {
            return std::abs(static_cast<int>(q.bins) -
                            static_cast<int>(kPreferredBins));
        };
        if (!best || distance(p) < distance(*best)) best = &p;
    }
    if (!best) throw std::runtime_error("SPAN NOT SUPPORTED BY BOARD");
    return *best;
}

void Device::stream(const Settings& settings) {
    const Profile& profile = selectProfile(settings.rate_hz);

    // The chip decimates 80 to 40 or 16 MS/s without a digital filter, so
    // signals outside the span fold into it. Match the analog filter to the
    // span; at 80 MS/s use its widest setting (0).
    command(settings.rate_hz >= 80000000
                ? std::string("BANDWIDTH 0")
                : "BANDWIDTH " + std::to_string(settings.rate_hz / 1000000));
    command(settings.gain < 0 ? "GAIN HARDWARE"
                              : "GAIN MANUAL " + std::to_string(settings.gain));
    command("FREQ " + std::to_string(settings.frequency_mhz));

    // The chip sends frames as fast as USB takes them (about 460 per second
    // on an S3 at 80 MS/s) and merges the FFTs in between.
    query("SPEC 0 " + std::to_string(profile.stride) + " " +
              std::to_string(profile.units_per_frame) +
              (settings.peak_detector ? " 1 " : " 0 ") +
              std::to_string(profile.rate_code) + " " +
              std::to_string(profile.bins),
          "SPEC ");

    StreamDecoder decoder;
    std::vector<SpectrumFrame> frames;
    std::vector<uint8_t> chunk(16384);
    // readLine() may already have picked up the start of the binary stream.
    decoder.feed(reinterpret_cast<const uint8_t*>(rx_.data()), rx_.size(),
                 frames);
    rx_.clear();
    setState(State::Streaming);

    auto last_frame = Clock::now();
    auto rate_start = last_frame;
    unsigned rate_frames = 0;
    double rate_pairs = 0.0;
    double rate_analyzed = 0.0;
    uint64_t crc_seen = 0;

    while (run_ && !decoder.ended() && wanted() == settings) {
        const size_t got = readSome(chunk.data(), chunk.size(), 50);
        decoder.feed(chunk.data(), got, frames);
        const auto now = Clock::now();
        for (const SpectrumFrame& frame : frames) {
            addFrame(settings, frame);
            ++rate_frames;
            rate_pairs += frame.pairs;
            rate_analyzed += static_cast<double>(frame.ffts) *
                             static_cast<double>(frame.codes.size());
            last_frame = now;
        }
        frames.clear();

        const double elapsed =
            std::chrono::duration<double>(now - rate_start).count();
        if (elapsed >= 1.0) {
            std::lock_guard<std::mutex> lock(mutex_);
            status_.frames_per_second = static_cast<float>(rate_frames / elapsed);
            status_.coverage = rate_pairs > 0.0
                ? static_cast<float>(std::min(1.0, rate_analyzed / rate_pairs))
                : 0.0f;
            status_.crc_errors += decoder.crcErrors() - crc_seen;
            crc_seen = decoder.crcErrors();
            rate_start = now;
            rate_frames = 0;
            rate_pairs = rate_analyzed = 0.0;
        }
        if (now - last_frame > milliseconds(kStallTimeoutMs)) {
            throw std::runtime_error("BOARD STOPPED SENDING");
        }
    }

    if (decoder.ended()) {
        // Ended by the board, not by us.
        throw std::runtime_error("CAPTURE STOPPED, CODE " +
                                 std::to_string(decoder.endStatus()));
    }
    finishStream(decoder);
}

void Device::finishStream(StreamDecoder& decoder) {
    send("");  // any byte ends the run
    std::vector<uint8_t> chunk(16384);
    std::vector<SpectrumFrame> frames;
    const auto deadline = Clock::now() + milliseconds(kReplyTimeoutMs);
    while (!decoder.ended()) {
        if (remainingMs(deadline) == 0) {
            throw std::runtime_error("BOARD DID NOT STOP");
        }
        const size_t got = readSome(chunk.data(), chunk.size(), 200);
        if (got > 0) {
            decoder.feed(chunk.data(), got, frames);
        } else {
            decoder.skipPartial(frames);
        }
        frames.clear();
    }
}

void Device::send(const std::string& line) {
    const std::string data = line + "\n";
    const auto deadline = Clock::now() + milliseconds(1000);
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = write(fd_, data.data() + done, data.size() - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
        } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
            throw std::runtime_error("BOARD DISCONNECTED");
        } else {
            pollfd p{fd_, POLLOUT, 0};
            const int left = remainingMs(deadline);
            if (left == 0 || (poll(&p, 1, left) > 0 &&
                              (p.revents & (POLLERR | POLLHUP)))) {
                throw std::runtime_error("BOARD NOT RESPONDING");
            }
        }
    }
}

void Device::command(const std::string& line) { query(line, "OK"); }

std::string Device::query(const std::string& line, const std::string& prefix) {
    send(line);
    const auto deadline = Clock::now() + milliseconds(kReplyTimeoutMs);
    std::string reply;
    while (readLine(reply, remainingMs(deadline))) {
        if (reply.rfind(prefix, 0) == 0) return reply;
        if (reply.rfind("ERR", 0) == 0) {
            throw std::runtime_error("BOARD REJECTED " +
                                     line.substr(0, line.find(' ')));
        }
    }
    throw std::runtime_error("NO REPLY TO " + line.substr(0, line.find(' ')));
}

bool Device::readLine(std::string& line, int timeout_ms) {
    const auto deadline = Clock::now() + milliseconds(timeout_ms);
    while (true) {
        const size_t end = rx_.find('\n');
        if (end != std::string::npos) {
            line = rx_.substr(0, end);
            rx_.erase(0, end + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return true;
        }
        const int left = remainingMs(deadline);
        if (left == 0) return false;
        uint8_t chunk[4096];
        const size_t got = readSome(chunk, sizeof(chunk), left);
        rx_.append(reinterpret_cast<const char*>(chunk), got);
    }
}

size_t Device::readSome(uint8_t* data, size_t size, int timeout_ms) {
    pollfd p{fd_, POLLIN, 0};
    const int ready = poll(&p, 1, timeout_ms);
    if (ready < 0 && errno != EINTR) throw std::runtime_error("PORT ERROR");
    if (ready <= 0) return 0;
    const ssize_t n = read(fd_, data, size);
    if (n > 0) return static_cast<size_t>(n);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    // EOF or EIO: the board was unplugged.
    throw std::runtime_error("BOARD DISCONNECTED");
}

}  // namespace espsdr
