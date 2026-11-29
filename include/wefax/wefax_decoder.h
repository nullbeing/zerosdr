#ifndef WEFAX_DECODER_H
#define WEFAX_DECODER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wefax {

enum class State {
    Idle,       // waiting for a start tone (or Enter)
    StartTone,  // 300 Hz APT start tone detected
    Phasing,    // black/white phasing lines
    Image,      // receiving the chart
    Done,       // stop tone or line limit reached
};

/** Decoder settings. Defaults match the common IOC 576 / 120 lpm service. */
struct Config {
    double audio_rate = 48000.0;
    double subcarrier_hz = 1900.0;
    double deviation_hz = 400.0;
    int lines_per_minute = 120;
    int width = 1810;   // IOC 576: 576 * pi
    int max_lines = 2400;  // a full 120 lpm chart is about 20 minutes
    bool normalize_lines = true;  // per-line contrast stretch
};

/**
 * HF weather-fax decoder.
 *
 * The page feeds it the USB-demodulated audio at 48 kHz. The fax subcarrier is
 * a 1900 Hz tone frequency-modulated between 1500 Hz (black) and 2300 Hz
 * (white). The decoder mixes the tone to baseband, discriminates the phase to
 * recover the video, detects the 300 Hz APT start tone and the phasing lines,
 * and samples the image at the line rate.
 */
class Decoder {
public:
    Decoder();
    ~Decoder();

    bool init(const Config& config);
    void reset();

    /** Skips tone/phasing detection and starts the next line immediately. */
    void startNow();

    /** Processes mono 16-bit audio at Config::audio_rate. */
    void process(const int16_t* samples, size_t count);

    /**
     * Processes raw unsigned 8-bit IQ at `iq_rate` (e.g. 288 kHz from the
     * RTL-SDR). This skips the intermediate audio demodulator, so the FM
     * phase is not disturbed by its AGC or resampler.
     */
    void processIQ(const uint8_t* iq, size_t count, double iq_rate);

    State state() const;
    const char* stateName() const;
    bool hasImage() const;
    int width() const;
    int height() const;
    /** width * height grayscale, 0 = black, 255 = white. */
    const uint8_t* pixels() const;

    float video() const;       // latest video level 0..1
    float startTone() const;   // 300 Hz energy ratio 0..1
    float stopTone() const;    // 450 Hz energy ratio 0..1
    float subcarrier() const;  // 1900 Hz energy ratio 0..1
    uint64_t lineCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace wefax

#endif  // WEFAX_DECODER_H
