#include "wefax/wefax_decoder.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace wefax {
namespace {

constexpr double kPi = 3.14159265358979323846;

float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// Normalised Goertzel energy: 1.0 for a pure tone at `freq_hz`.
float toneRatio(const float* samples, size_t count, double freq_hz,
                double sample_rate) {
    if (count == 0) return 0.0f;
    const double w = 2.0 * kPi * freq_hz / sample_rate;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0;
    double s2 = 0.0;
    double total = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double v = samples[i];
        total += v * v;
        const double s0 = v + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    if (total < 1e-9) return 0.0f;
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    const double ratio = 2.0 * power / (static_cast<double>(count) * total);
    return static_cast<float>(std::clamp(ratio, 0.0, 1.0));
}

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

    void lowPass(double cutoff_hz, double sample_rate, double q = 0.7071) {
        const double w0 = 2.0 * kPi * cutoff_hz / sample_rate;
        const double alpha = std::sin(w0) / (2.0 * q);
        const double cosw = std::cos(w0);
        const double a0 = 1.0 + alpha;
        b0 = static_cast<float>((1.0 - cosw) / 2.0 / a0);
        b1 = static_cast<float>((1.0 - cosw) / a0);
        b2 = b0;
        a1 = static_cast<float>(-2.0 * cosw / a0);
        a2 = static_cast<float>((1.0 - alpha) / a0);
        x1 = x2 = y1 = y2 = 0.0f;
    }

    float process(float x) {
        const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

}  // namespace

struct Decoder::Impl {
    Config cfg;
    State state = State::Idle;

    double input_rate = 48000.0;
    int decim = 4;
    double nco_phase = 0.0;
    double nco_step = 0.0;
    float nco_cos = 1.0f;
    float nco_sin = 0.0f;
    // Eighth-order low-pass after the mixer. It must remove the negative
    // frequency image at -(2*1900 + deviation) ~ -3.4 kHz, otherwise the
    // discriminator sees a phase-perturbed tone and the video is wrong.
    static constexpr int kFilterStages = 4;
    Biquad lpf_i[kFilterStages];
    Biquad lpf_q[kFilterStages];
    std::complex<float> previous{0.0f, 0.0f};
    int decim_count = 0;

    float video = 0.0f;
    float video_smooth = 0.0f;
    float start_tone = 0.0f;
    float stop_tone = 0.0f;
    float subcarrier = 0.0f;

    double filt_acc = 0.0;  // carrier power after the NCO and low-pass
    double in_acc = 0.0;    // input power
    int meter_count = 0;
    std::vector<float> vblock;  // video window for the APT tones (10 ms)
    size_t vfill = 0;

    uint64_t samples_in = 0;
    uint64_t samples_dev = 0;
    uint64_t line_samples = 6000;  // 12 kHz / 2 Hz line rate
    uint64_t line_anchor = 0;
    uint64_t line_index = 0;  // phasing lines seen / image lines emitted

    bool phasing_locked = false;
    bool edge_armed = false;
    float last_edge_video = 0.0f;
    uint64_t phasing_white = 0;
    uint64_t phasing_samples = 0;
    uint64_t tone_end_sample = 0;

    std::vector<uint8_t> image;
    int height = 0;

    bool start_hist[10] = {false};
    int start_hist_pos = 0;
    int start_votes = 0;
    int silence_run = 0;
    int stop_run = 0;

    // Streaming image line accumulator.
    uint64_t line_cursor = 0;
    int pixel = 0;
    float pixel_sum = 0.0f;
    int pixel_count = 0;

    void configureInput(double rate) {
        if (rate <= 0.0 || std::fabs(rate - input_rate) < 0.5) return;
        input_rate = rate;
        decim = std::max(1, static_cast<int>(std::lround(rate / 12000.0)));
        nco_step = 2.0 * kPi * cfg.subcarrier_hz / rate;
        nco_phase = 0.0;
        nco_cos = 1.0f;
        nco_sin = 0.0f;
        decim_count = 0;
        previous = std::complex<float>(0.0f, 0.0f);
        for (int i = 0; i < kFilterStages; ++i) {
            lpf_i[i].lowPass(1200.0, rate);
            lpf_q[i].lowPass(1200.0, rate);
        }
        filt_acc = in_acc = 0.0;
        meter_count = 0;
        const double vrate = rate / static_cast<double>(decim);
        vblock.assign(static_cast<size_t>(std::lround(vrate * 0.01)), 0.0f);
        vfill = 0;
        for (int i = 0; i < 10; ++i) start_hist[i] = false;
        start_hist_pos = 0;
        start_votes = 0;
        silence_run = 0;
        stop_run = 0;
        start_tone = stop_tone = subcarrier = 0.0f;
    }

    void pushSample(float in_i, float in_q) {

        nco_cos = static_cast<float>(std::cos(nco_phase));
        nco_sin = static_cast<float>(std::sin(nco_phase));
        nco_phase += nco_step;
        if (nco_phase > 2.0 * kPi) nco_phase -= 2.0 * kPi;

        const std::complex<float> mixed(in_i * nco_cos + in_q * nco_sin,
                                        in_q * nco_cos - in_i * nco_sin);
        float fi = mixed.real();
        float fq = mixed.imag();
        for (int stage = 0; stage < kFilterStages; ++stage) {
            fi = lpf_i[stage].process(fi);
            fq = lpf_q[stage].process(fq);
        }
        const std::complex<float> filtered(fi, fq);

        // Carrier-in-the-passband meter: after the 1900 Hz NCO the carrier is
        // DC, so the filtered power over the unfiltered power is ~1 for a fax
        // and ~0.09 for noise. A plain Goertzel at 1900 Hz read zero on a
        // modulated carrier, which made the meter useless.
        ++meter_count;
        filt_acc += fi * fi + fq * fq;
        in_acc += in_i * in_i + in_q * in_q;
        if (meter_count >= 288) {  // 1 ms at 288 kHz
            meter_count = 0;
            const double r = in_acc > 1e-12 ? std::sqrt(filt_acc / in_acc) : 0.0;
            subcarrier = clamp01(static_cast<float>(r) * 1.5f);
            filt_acc = in_acc = 0.0;
        }

        if (++decim_count >= decim) {
            decim_count = 0;
            const std::complex<float> product =
                filtered * std::conj(previous);
            previous = filtered;
            const float radians = std::atan2(product.imag(), product.real());
            const float dev_hz = radians * static_cast<float>(input_rate / decim) /
                                 static_cast<float>(2.0 * kPi);
            const float v =
                clamp01((dev_hz + static_cast<float>(cfg.deviation_hz)) /
                        (2.0f * static_cast<float>(cfg.deviation_hz)));
            ++samples_dev;
            processVideoSample(v);
        }
        ++samples_in;
    }

    void startImage(uint64_t anchor) {
        state = State::Image;
        line_anchor = anchor;
        line_cursor = anchor;
        line_index = 0;
        height = 0;
        pixel = 0;
        pixel_sum = 0.0f;
        pixel_count = 0;
    }

    void finish() {
        state = State::Done;
    }

    void emitPixel(uint8_t value) {
        if (height >= cfg.max_lines) return;
        image[static_cast<size_t>(height) * cfg.width + pixel] = value;
    }

    void commitPixel(float value) {
        if (pixel < 0 || pixel >= cfg.width) return;
        const int v = static_cast<int>(clamp01(value) * 255.0f + 0.5f);
        emitPixel(static_cast<uint8_t>(v));
    }

    // The station's white/black levels drift from line to line and the HF
    // AGC adds its own slow swing, so a raw chart comes out covered in
    // vertical bands. Stretch every finished line between its own 2 % / 98 %
    // percentiles before it is committed.
    void normalizeLine(int row) {
        if (row < 0 || row >= cfg.max_lines) return;
        uint8_t* line = &image[static_cast<size_t>(row) * cfg.width];
        uint32_t hist[256] = {0};
        for (int i = 0; i < cfg.width; ++i) ++hist[line[i]];
        const uint32_t low_target = static_cast<uint32_t>(cfg.width) / 50;
        uint32_t acc = 0;
        int lo = 0;
        while (lo < 255 && acc < low_target) acc += hist[lo++];
        acc = 0;
        int hi = 255;
        const uint32_t high_target = static_cast<uint32_t>(cfg.width) -
                                     static_cast<uint32_t>(cfg.width) / 50;
        while (hi > 0) {
            acc += hist[hi];
            if (acc >= high_target) break;
            --hi;
        }
        if (hi - lo < 24) return;  // blank line: leave it alone
        const float gain = 255.0f / static_cast<float>(hi - lo);
        for (int i = 0; i < cfg.width; ++i) {
            const int v = static_cast<int>((line[i] - lo) * gain + 0.5f);
            line[i] = static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
    }

    void advanceLine() {
        // Finish the last partial pixel.
        if (pixel_count > 0 && pixel < cfg.width) {
            commitPixel(pixel_sum / pixel_count);
        }
        if (cfg.normalize_lines) normalizeLine(height);
        ++height;
        pixel = 0;
        pixel_sum = 0.0f;
        pixel_count = 0;
        line_anchor += line_samples;
        line_cursor = line_anchor;
        if (height >= cfg.max_lines) finish();
    }

    void processVideoSample(float v) {
        video = v;
        video_smooth += 0.55f * (v - video_smooth);

        // APT start (300 Hz) and stop (450 Hz) tones live in the demodulated
        // video. Measuring them on the IQ's real part looked for 300 Hz in a
        // band where the tone sits at 1900 +- 300 Hz, so auto-start could
        // never fire on IQ input.
        if (!vblock.empty()) {
            vblock[vfill++] = video_smooth;
            if (vfill == vblock.size()) {
                vfill = 0;
                const double vrate = input_rate / static_cast<double>(decim);
                double mean = 0.0;
                for (float s : vblock) mean += s;
                mean /= static_cast<double>(vblock.size());
                std::vector<float> centered(vblock.size());
                for (size_t i = 0; i < vblock.size(); ++i) {
                    centered[i] = vblock[i] - static_cast<float>(mean);
                }
                start_tone = toneRatio(centered.data(), centered.size(),
                                       300.0, vrate);
                stop_tone = toneRatio(centered.data(), centered.size(),
                                      450.0, vrate);

                // Sliding vote over the last ten 10 ms blocks: eight of ten
                // above 0.35 is a real APT tone, while fading only drops a
                // few blocks and noise never keeps eight blocks up.
                const bool on = start_tone > 0.35f;
                start_votes -= start_hist[start_hist_pos] ? 1 : 0;
                start_hist[start_hist_pos] = on;
                start_votes += on ? 1 : 0;
                start_hist_pos = (start_hist_pos + 1) % 10;

                if (start_votes >= 8) {
                    if (state == State::Idle || state == State::Done) {
                        state = State::StartTone;
                    }
                    silence_run = 0;
                } else {
                    if (state == State::StartTone) {
                        if (++silence_run >= 3) {
                            state = State::Phasing;
                            tone_end_sample = samples_dev;
                            phasing_locked = false;
                            edge_armed = true;
                            phasing_white = 0;
                            phasing_samples = 0;
                        }
                    }
                }

                // A stricter threshold than the start tone: a chart can hold
                // a tonal 450 Hz pattern for a while, a real stop tone is a
                // clean sine.
                if ((state == State::Image || state == State::Phasing) &&
                    stop_tone > 0.45f) {
                    if (++stop_run >= 20) finish();
                } else {
                    stop_run = 0;
                }

                // No phasing lock within nine lines: start anyway so a
                // marginal start tone cannot block the chart forever.
                if (state == State::Phasing && !phasing_locked &&
                    samples_dev - tone_end_sample > line_samples * 9) {
                    startImage(samples_dev);
                }
            }
        }

        const float level = video_smooth;

        // Edge detector for the phasing pulse (white at the line start).
        // Lock onto the first pulse after the start tone; later pulses are
        // part of the regular line clock and must not move the anchor.
        if (state == State::Phasing) {
            if (level < 0.3f) edge_armed = true;
            if (!phasing_locked && edge_armed && level > 0.6f) {
                phasing_locked = true;
                edge_armed = false;
                line_anchor = samples_dev;
                line_index = 0;
                phasing_white = 0;
                phasing_samples = 0;
            }
        }

        if (state == State::Phasing) {
            if (!phasing_locked) return;
            ++phasing_samples;
            if (level > 0.5f) ++phasing_white;
            if (samples_dev - line_anchor >= line_samples) {
                const float white =
                    static_cast<float>(phasing_white) /
                    static_cast<float>(phasing_samples);
                line_anchor += line_samples;
                ++line_index;
                phasing_white = 0;
                phasing_samples = 0;
                // The end-of-phasing line is solid white; the chart follows.
                if (line_index >= 3 && white > 0.8f) {
                    startImage(line_anchor);
                }
            }
            return;
        }

        if (state == State::Image) {
            while (samples_dev - line_cursor >= line_samples) {
                advanceLine();
                if (state != State::Image) return;
            }
            const uint64_t pos = samples_dev - line_cursor;
            const int px = static_cast<int>(
                pos * static_cast<uint64_t>(cfg.width) / line_samples);
            if (px != pixel) {
                if (pixel_count > 0 && pixel < cfg.width) {
                    commitPixel(pixel_sum / pixel_count);
                }
                pixel = std::min(px, cfg.width - 1);
                pixel_sum = 0.0f;
                pixel_count = 0;
            }
            pixel_sum += level;
            ++pixel_count;
        }
    }
};

Decoder::Decoder() : impl_(std::make_unique<Impl>()) {}
Decoder::~Decoder() = default;

bool Decoder::init(const Config& config) {
    impl_->cfg = config;
    if (impl_->cfg.audio_rate < 8000.0 || impl_->cfg.width < 1 ||
        impl_->cfg.lines_per_minute < 1) {
        return false;
    }
    const double dev_rate = impl_->cfg.audio_rate / 4.0;
    impl_->line_samples = static_cast<uint64_t>(
        std::lround(dev_rate * 60.0 / impl_->cfg.lines_per_minute));
    impl_->nco_step = 2.0 * kPi * impl_->cfg.subcarrier_hz /
                      impl_->cfg.audio_rate;
    for (int i = 0; i < Impl::kFilterStages; ++i) {
        impl_->lpf_i[i].lowPass(1000.0, impl_->cfg.audio_rate);
        impl_->lpf_q[i].lowPass(1000.0, impl_->cfg.audio_rate);
    }
    // Forget the previously configured input rate: init() rebuilds the
    // filters for the 48 kHz audio default, so the next processIQ()/process()
    // must re-run configureInput() for whatever rate actually arrives.
    // Without this a mid-stream startNow()/reset() left the 48 kHz biquads in
    // place while the 288 kHz IQ stream kept arriving, and every line came
    // out as noise.
    impl_->input_rate = 0.0;
    impl_->vblock.assign(120, 0.0f);  // 10 ms of 12 kHz video
    impl_->vfill = 0;
    impl_->start_tone = impl_->stop_tone = impl_->subcarrier = 0.0f;
    for (int i = 0; i < 10; ++i) impl_->start_hist[i] = false;
    impl_->start_hist_pos = 0;
    impl_->start_votes = 0;
    impl_->silence_run = 0;
    impl_->stop_run = 0;
    impl_->image.assign(static_cast<size_t>(impl_->cfg.width) *
                            impl_->cfg.max_lines,
                        0);
    // Full reset of the streaming state. Without this reset()/init() left the
    // old height in place, so R did not return the page to the WAIT screen.
    impl_->state = State::Idle;
    impl_->samples_in = 0;
    impl_->samples_dev = 0;
    impl_->line_anchor = 0;
    impl_->line_cursor = 0;
    impl_->line_index = 0;
    impl_->height = 0;
    impl_->pixel = 0;
    impl_->pixel_sum = 0.0f;
    impl_->pixel_count = 0;
    impl_->phasing_locked = false;
    impl_->edge_armed = false;
    impl_->phasing_white = 0;
    impl_->phasing_samples = 0;
    impl_->tone_end_sample = 0;
    impl_->video = 0.0f;
    impl_->video_smooth = 0.0f;
    impl_->previous = std::complex<float>(0.0f, 0.0f);
    impl_->decim_count = 0;
    return true;
}

void Decoder::reset() {
    const Config cfg = impl_->cfg;
    init(cfg);
}

void Decoder::startNow() {
    // Manual start: begin on the next video sample. The operator presses Enter
    // during a chart, so an arbitrary line offset is acceptable for a first
    // look; R resets and waits for the next start tone.
    reset();
    Impl& s = *impl_;
    s.state = State::Image;
    s.line_anchor = s.samples_dev;
    s.line_cursor = s.samples_dev;
    s.height = 0;
    s.pixel = 0;
    s.pixel_sum = 0.0f;
    s.pixel_count = 0;
}

void Decoder::process(const int16_t* samples, size_t count) {
    if (samples == nullptr || count == 0) return;
    impl_->configureInput(impl_->cfg.audio_rate);
    for (size_t i = 0; i < count; ++i) {
        impl_->pushSample(static_cast<float>(samples[i]) / 32768.0f, 0.0f);
    }
}

void Decoder::processIQ(const uint8_t* iq, size_t count, double iq_rate) {
    if (iq == nullptr || count == 0) return;
    impl_->configureInput(iq_rate);
    for (size_t i = 0; i < count; ++i) {
        const float vi = (iq[i * 2] - 127.5f) / 128.0f;
        const float vq = (iq[i * 2 + 1] - 127.5f) / 128.0f;
        impl_->pushSample(vi, vq);
    }
}

State Decoder::state() const { return impl_->state; }

const char* Decoder::stateName() const {
    switch (impl_->state) {
        case State::Idle: return "WAIT";
        case State::StartTone: return "START";
        case State::Phasing: return "PHASE";
        case State::Image: return "IMAGE";
        case State::Done: return "DONE";
    }
    return "?";
}

bool Decoder::hasImage() const { return impl_->height > 0; }

int Decoder::width() const { return impl_->cfg.width; }

int Decoder::height() const { return impl_->height; }

const uint8_t* Decoder::pixels() const { return impl_->image.data(); }

float Decoder::video() const { return impl_->video_smooth; }
float Decoder::startTone() const { return impl_->start_tone; }
float Decoder::stopTone() const { return impl_->stop_tone; }
float Decoder::subcarrier() const { return impl_->subcarrier; }
uint64_t Decoder::lineCount() const { return impl_->height; }

}  // namespace wefax
