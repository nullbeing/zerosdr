#ifndef SDR_CONTROLLER_H
#define SDR_CONTROLLER_H

#include <rtl-sdr.h>
#include <stdint.h>
#include <atomic>
#include <thread>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <mutex>

class SDRController {
public:
    SDRController();
    ~SDRController();

    bool init(uint32_t device_index = 0);
    void close();

    bool setFrequency(uint32_t freq_hz);
    bool setSampleRate(uint32_t rate);
    bool setGain(int gain);
    bool setAutoGain(bool enable);

    uint32_t getFrequency() const { return current_frequency; }
    uint32_t getSampleRate() const { return current_sample_rate; }
    int getGain() const { return current_gain; }
    int getGainTenths() const;
    std::vector<int> getSupportedGainTenths() const;
    bool setGainTenths(int gain);

    bool setAGCMode(bool enable);
    bool getAGCEnabled() const { return agc_enabled; }

    bool startCapture();
    void stopCapture();
    bool isCapturing() const { return capturing; }

    // Get continuous IQ samples from ring buffer (consumes them)
    bool getLatestSamples(std::vector<uint8_t>& samples, size_t count);
    // Number of unread bytes, with two interleaved bytes per IQ sample.
    size_t getAvailableSamples() const;

    // Copy the most recent IQ samples without consuming them (for FFT/UI)
    bool getLatestSamplesSnapshot(std::vector<uint8_t>& samples, size_t count);

    // Wake-up for consumers that would otherwise poll: the serial grows with
    // every block the tuner delivers. waitForData() returns once it differs
    // from `seen` (or after `timeout`, or when capture stops) and reports
    // whether it did.
    uint64_t dataSerial() const { return data_serial.load(std::memory_order_acquire); }
    bool waitForData(uint64_t seen, std::chrono::milliseconds timeout);

    // Drop everything currently buffered (used after retuning for a sweep).
    void flushBuffer();

    // Number of IQ bytes dropped because the ring buffer was full
    uint64_t getDroppedBytes() const { return dropped_bytes.load(); }

private:
    rtlsdr_dev_t* device;
    bool initialized;
    bool agc_enabled;
    std::atomic<bool> capturing;

    uint32_t current_frequency;
    uint32_t current_sample_rate;
    int current_gain;

    std::thread capture_thread;

    // Ring buffer for continuous sample storage
    std::vector<uint8_t> ring_buffer;
    size_t ring_buffer_size;
    std::atomic<size_t> write_pos;  // Where RTL-SDR writes
    std::atomic<size_t> read_pos;   // Where we read from
    std::atomic<uint64_t> dropped_bytes{0};
    std::mutex buffer_mutex;
    std::condition_variable data_cv;
    std::atomic<uint64_t> data_serial{0};

    static void rtlsdr_callback(unsigned char* buf, uint32_t len, void* ctx);
    void captureLoop();
};

#endif // SDR_CONTROLLER_H
