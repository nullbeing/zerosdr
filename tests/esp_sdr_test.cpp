// ESP-SDR stream decoder and driver test. The driver part talks to a
// simulated board on a pseudo terminal, so no hardware is needed.
#include "esp/esp_sdr_device.h"
#include "esp/esp_sdr_protocol.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <pty.h>
#include <string>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace espsdr;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
            std::exit(1);                                                   \
        }                                                                   \
    } while (0)

namespace {

void put(std::vector<uint8_t>& out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(value >> (8 * i)));
}

std::vector<uint8_t> makeFrame(uint32_t sequence, unsigned log2_bins,
                               size_t tone_bin) {
    std::vector<uint8_t> f = {'S', 'P', 'C', '1'};
    put(f, sequence, 4);
    put(f, uint64_t(sequence) * 1000, 8);
    put(f, 1u << (log2_bins + 2), 4);  // four FFT lengths, one analyzed
    put(f, 1, 2);
    put(f, 0, 2);  // flags, gain
    put(f, 0, 2);
    f.push_back(uint8_t(log2_bins));
    f.push_back(2);
    const size_t bins = size_t{1} << log2_bins;
    for (size_t i = 0; i < bins; ++i) f.push_back(i == tone_bin ? 120 : 20);
    put(f, crc32(f.data(), f.size()), 4);
    return f;
}

const char kEnd[] = "SPECEND 0 0 1 2 3 4 5 6 7 8 9 1\n";

void testCrcAndProfiles() {
    const char* text = "123456789";
    CHECK(crc32(reinterpret_cast<const uint8_t*>(text), 9) == 0xCBF43926u);

    const auto profiles = parseSpecInfo(
        "SPECINFO {\"continuous\":true,\"transports\":[\"USB\"],\"profiles\":"
        "[[16000000,6,256,2,1],[80000000,0,512,12,10,1],[1,2]]}");
    CHECK(profiles.size() == 2);
    CHECK(profiles[1].rate_hz == 80000000 && profiles[1].rate_code == 0);
    CHECK(profiles[1].bins == 512 && profiles[1].stride == 12);
    CHECK(profiles[1].units_per_frame == 10);
    CHECK(parseSpecInfo("SPECINFO {\"profiles\":[").empty());
    CHECK(parseSpecInfo("ERR command").empty());
}

void testFrequencyOrder() {
    // The board's I/-Q samples put a signal above the LO at a negative bin.
    std::vector<SpectrumFrame> frames;
    StreamDecoder decoder;
    const auto data = makeFrame(0, 8, 256 - 40);
    decoder.feed(data.data(), data.size(), frames);
    CHECK(frames.size() == 1);
    const auto db = toDbfs(frames[0]);
    const auto peak = std::max_element(db.begin(), db.end()) - db.begin();
    CHECK(peak == 128 + 40);
    CHECK(std::fabs(db[size_t(peak)] - (60.0f - 84.3f)) < 0.01f);

    // LO leakage at DC is bridged.
    frames.clear();
    const auto dc = makeFrame(1, 8, 0);
    decoder.feed(dc.data(), dc.size(), frames);
    const auto flat = toDbfs(frames.at(0));
    CHECK(std::fabs(flat[128] - flat[10]) < 0.01f);
}

void testDecoderRecovery() {
    std::vector<uint8_t> stream = {'x', 'S', 'P', 'C'};
    const auto append = [&](const std::vector<uint8_t>& f) {
        stream.insert(stream.end(), f.begin(), f.end());
    };
    append(makeFrame(1, 8, 5));
    auto damaged = makeFrame(2, 8, 5);
    damaged[100] ^= 1;
    append(damaged);
    append(makeFrame(3, 9, 5));
    stream.insert(stream.end(), kEnd, kEnd + std::strlen(kEnd));

    for (size_t chunk : {size_t{1}, size_t{7}, size_t{64}, stream.size()}) {
        StreamDecoder decoder;
        std::vector<SpectrumFrame> frames;
        for (size_t i = 0; i < stream.size(); i += chunk) {
            decoder.feed(&stream[i], std::min(chunk, stream.size() - i), frames);
        }
        CHECK(frames.size() == 2);
        CHECK(frames[0].sequence == 1 && frames[1].sequence == 3);
        CHECK(frames[1].codes.size() == 512);
        CHECK(decoder.crcErrors() == 1);
        CHECK(decoder.ended() && decoder.endStatus() == 0);
    }

    // A frame cut short by the stop must not hide the end report.
    StreamDecoder decoder;
    std::vector<SpectrumFrame> frames;
    auto cut = makeFrame(4, 9, 5);
    cut.resize(90);
    cut.insert(cut.end(), kEnd, kEnd + std::strlen(kEnd));
    decoder.feed(cut.data(), cut.size(), frames);
    CHECK(!decoder.ended());
    decoder.skipPartial(frames);
    CHECK(decoder.ended() && frames.empty());
}

class FakeBoard {
public:
    explicit FakeBoard(bool firmware = true) : firmware_(firmware) {
        char name[128];
        CHECK(openpty(&master_, &slave_, name, nullptr, nullptr) == 0);
        termios tio{};
        tcgetattr(slave_, &tio);
        cfmakeraw(&tio);
        tcsetattr(slave_, TCSANOW, &tio);
        port = name;
        thread_ = std::thread(&FakeBoard::serve, this);
    }
    ~FakeBoard() { unplug(); }

    void unplug() {
        run_ = false;
        if (thread_.joinable()) thread_.join();
        if (master_ >= 0) close(master_);
        if (slave_ >= 0) close(slave_);
        master_ = slave_ = -1;
    }

    bool received(const std::string& line) {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::find(log_.begin(), log_.end(), line) != log_.end();
    }

    std::string port;
    std::atomic<bool> mute{false};

private:
    void write(const void* data, size_t size) {
        const char* p = static_cast<const char*>(data);
        while (size > 0 && run_) {
            pollfd out{master_, POLLOUT, 0};
            if (poll(&out, 1, 50) <= 0) continue;
            const ssize_t n = ::write(master_, p, size);
            if (n <= 0) return;
            p += n;
            size -= size_t(n);
        }
    }
    void reply(const std::string& line) {
        write((line + "\n").data(), line.size() + 1);
    }

    void serve() {
        std::string line;
        uint32_t sequence = 0;
        while (run_) {
            pollfd in{master_, POLLIN, 0};
            if (poll(&in, 1, 5) <= 0 || !(in.revents & POLLIN)) {
                if (streaming_ && !mute) {
                    const auto f = makeFrame(sequence++, 9, 512 - 128);
                    write(f.data(), f.size());
                }
                continue;
            }
            char c;
            if (read(master_, &c, 1) != 1) continue;
            if (streaming_) {
                streaming_ = false;
                const auto f = makeFrame(sequence++, 9, 512 - 128);
                write(f.data(), 200);  // truncated last frame
                write(kEnd, std::strlen(kEnd));
                continue;
            }
            if (c != '\n') {
                line += c;
                continue;
            }
            if (firmware_ && !line.empty()) handle(line);
            line.clear();
        }
    }

    void handle(const std::string& line) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            log_.push_back(line);
        }
        if (line.rfind("SYNC ", 0) == 0) {
            reply("boot log noise");
            reply(line);
        } else if (line == "INFO") {
            reply("S3SDR 6 burst 16380");
        } else if (line == "SPECINFO?") {
            reply("SPECINFO {\"profiles\":[[16000000,6,512,2,2],"
                  "[80000000,0,256,10,6],[80000000,0,512,12,10]]}");
        } else if (line == "LIMITS?") {
            reply("LIMITS {\"gain\":[0,76,1],\"bandwidth\":[13,69,1,20]}");
        } else if (line.rfind("SPEC ", 0) == 0) {
            reply("SPEC 512 80000000 12288 2442");
            streaming_ = true;
        } else {
            reply("OK");
        }
    }

    bool firmware_;
    int master_ = -1;
    int slave_ = -1;
    std::atomic<bool> run_{true};
    bool streaming_ = false;
    std::mutex mutex_;
    std::vector<std::string> log_;
    std::thread thread_;
};

template <typename Predicate>
bool waitFor(Predicate predicate, int timeout_ms) {
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < end) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

void testDevice() {
    FakeBoard board;
    Device device;
    Settings settings;
    device.start(board.port, settings);

    Spectrum spectrum;
    CHECK(waitFor([&] { return device.takeSpectrum(spectrum); }, 5000));
    CHECK(spectrum.frequency_mhz == 2442 && spectrum.rate_hz == 80000000);
    CHECK(spectrum.dbfs.size() == 512);
    CHECK(std::max_element(spectrum.dbfs.begin(), spectrum.dbfs.end()) -
              spectrum.dbfs.begin() == 256 + 128);
    CHECK(board.received("FREQ 2442"));
    CHECK(board.received("GAIN HARDWARE"));
    CHECK(board.received("BANDWIDTH 0"));
    CHECK(board.received("SPEC 0 12 10 1 0 512"));
    CHECK(device.status().gain_max == 76);

    // Retune while streaming: stop, drain, restart with the new settings.
    settings.frequency_mhz = 2410;
    settings.rate_hz = 16000000;
    settings.gain = 40;
    settings.peak_detector = false;
    device.configure(settings);
    CHECK(waitFor([&] { return device.takeSpectrum(spectrum); }, 5000));
    CHECK(spectrum.frequency_mhz == 2410 && spectrum.rate_hz == 16000000);
    CHECK(std::fabs(spectrum.dbfs[256 + 128] - (60.0f - 84.3f)) < 0.05f);
    CHECK(board.received("GAIN MANUAL 40"));
    CHECK(board.received("BANDWIDTH 16"));
    CHECK(board.received("SPEC 0 2 2 0 6 512"));
    CHECK(waitFor([&] { return device.status().coverage > 0.0f; }, 3000));
    CHECK(std::fabs(device.status().coverage - 0.25f) < 0.01f);

    // A board that hangs is reported, then picked up again.
    board.mute = true;
    CHECK(waitFor([&] { return device.status().state == State::Error; }, 6000));
    board.mute = false;
    CHECK(waitFor([&] { return device.status().state == State::Streaming; },
                  6000));

    device.stop();
    CHECK(board.received("RELEASE"));

    device.start(board.port, settings);
    CHECK(waitFor([&] { return device.status().state == State::Streaming; },
                  5000));
    board.unplug();
    CHECK(waitFor([&] { return device.status().state == State::Error; }, 5000));
}

void testOtherFirmware() {
    FakeBoard board(false);
    Device device;
    device.start(board.port, Settings{});
    CHECK(waitFor([&] { return device.status().state == State::Error; }, 8000));
    CHECK(device.status().error == "NO ESP-SDR FIRMWARE");
}

}  // namespace

int main() {
    testCrcAndProfiles();
    testFrequencyOrder();
    testDecoderRecovery();
    testDevice();
    testOtherFirmware();
    std::puts("esp_sdr_test: all checks passed");
    return 0;
}
