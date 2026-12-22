#ifndef ESP_SDR_DEVICE_H
#define ESP_SDR_DEVICE_H

#include "esp/esp_sdr_protocol.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace espsdr {

struct Settings {
    unsigned frequency_mhz = 2442;
    uint32_t rate_hz = 80000000;
    int gain = -1;            // PHY gain index, -1 = hardware AGC
    bool peak_detector = true;  // false: mean power

    bool operator==(const Settings& o) const {
        return frequency_mhz == o.frequency_mhz && rate_hz == o.rate_hz &&
               gain == o.gain && peak_detector == o.peak_detector;
    }
    bool operator!=(const Settings& o) const { return !(*this == o); }
};

enum class State { Searching, Connecting, Streaming, Error };

struct Status {
    State state = State::Searching;
    std::string port;
    std::string error;       // set in State::Error
    float frames_per_second = 0.0f;
    float coverage = 0.0f;   // share of the signal that went into an FFT
    int gain_max = 82;
    uint64_t crc_errors = 0;
};

struct Spectrum {
    unsigned frequency_mhz = 0;
    uint32_t rate_hz = 0;
    std::vector<float> dbfs;  // low to high frequency
};

// An ESP32 with ESP-SDR firmware on its native USB port. A worker thread
// finds the board, keeps it streaming on-chip spectra and reconnects after
// an unplug, so no call here blocks on the hardware (except stop()).
class Device {
public:
    ~Device() { stop(); }

    // First Espressif USB Serial/JTAG port, or "" when none is connected.
    static std::string findPort();

    // An empty port means auto-detect.
    void start(const std::string& port, const Settings& settings);
    void stop();
    void configure(const Settings& settings);

    Status status() const;
    // Merge of everything received since the last call: maximum for the peak
    // detector, mean power otherwise. False when nothing new arrived.
    bool takeSpectrum(Spectrum& out);

private:
    void run();
    void session(const std::string& port);
    void synchronize();
    void stream(const Settings& settings);
    void finishStream(StreamDecoder& decoder);
    void addFrame(const Settings& settings, const SpectrumFrame& frame);
    const Profile& selectProfile(uint32_t rate_hz) const;

    void send(const std::string& line);
    void command(const std::string& line);
    std::string query(const std::string& line, const std::string& prefix);
    bool readLine(std::string& line, int timeout_ms);
    size_t readSome(uint8_t* data, size_t size, int timeout_ms);
    Settings wanted() const;
    void setState(State state, const std::string& error = "");

    std::string forced_port_;
    std::thread thread_;
    std::atomic<bool> run_{false};

    // Worker thread only.
    int fd_ = -1;
    std::string rx_;
    std::vector<Profile> profiles_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    Settings settings_;
    Status status_;
    Spectrum pending_;
    std::vector<double> pending_power_;
    unsigned pending_frames_ = 0;
    bool pending_peak_ = true;
};

}  // namespace espsdr

#endif  // ESP_SDR_DEVICE_H
