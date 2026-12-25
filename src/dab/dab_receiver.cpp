// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#include "dab/dab_receiver.h"

#include "audio_output.h"
#include "sdr_controller.h"
#include "radio-receiver.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iostream>
#include <utility>
#if (defined(__ARM_NEON) && defined(__aarch64__))
#  include <arm_neon.h>
#endif

namespace dab {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// The OFDM decoder sometimes asks for individual samples while synchronizing.
// Pull IQ from the application's ring buffer in chunks to avoid a lock per sample.
class RtlInput final : public InputInterface {
public:
    explicit RtlInput(SDRController& sdr) : sdr_(sdr) {}

    bool restart() override {
        reset();
        return sdr_.isCapturing();
    }
    void reset() override {
        iq_.clear();
        position_ = 0;
        last_read_ = Clock::now();
    }
    bool is_ok() override { return sdr_.isCapturing() && Clock::now() - last_read_ < 1s; }
    void stop() override { sdr_.stopCapture(); }
    void setFrequency(int hz) override { sdr_.setFrequency(hz); }
    int getFrequency() const override { return sdr_.getFrequency(); }
    float setGain(int gain) override { sdr_.setGain(gain); return getGain(); }
    float getGain() const override { return sdr_.getGainTenths() / 10.0f; }
    int getGainCount() override { return static_cast<int>(sdr_.getSupportedGainTenths().size()); }
    void setAgc(bool enabled) override { sdr_.setAGCMode(enabled); }
    std::string getDescription() override { return "ZeroSDR RTL-SDR"; }
    std::vector<DSPCOMPLEX> getSpectrumSamples(int) override { return {}; }

    int32_t getSamplesToRead() override {
        // The OFDM thread calls this in a loop with a 10 us sleep until enough
        // samples have arrived. The tuner delivers 8 ms blocks, so that loop
        // woke up thousands of times per block. When less than the largest
        // single request (a null symbol, 2656 samples) is pending, wait for the
        // next block instead; the thread then runs once per block.
        constexpr size_t kLargestRequest = 2656;
        const uint64_t serial = sdr_.dataSerial();
        size_t pending = (iq_.size() - position_ + sdr_.getAvailableSamples()) / 2;
        if (pending < kLargestRequest) {
            sdr_.waitForData(serial, 3ms);
            pending = (iq_.size() - position_ + sdr_.getAvailableSamples()) / 2;
        }
        return static_cast<int32_t>(pending);
    }

    int32_t getSamples(DSPCOMPLEX* output, int32_t count) override {
        int32_t copied = 0;
        while (copied < count) {
            if (position_ == iq_.size()) {
                const size_t available = std::min<size_t>(16384, sdr_.getAvailableSamples()) & ~size_t{1};
                if (available == 0 || !sdr_.getLatestSamples(iq_, available)) break;
                position_ = 0;
                last_read_ = Clock::now();
            }
            const int32_t block = std::min(count - copied,
                static_cast<int32_t>((iq_.size() - position_) / 2));
            // (byte - 127.5) / 128 for interleaved I/Q bytes; std::complex<float>
            // is two adjacent floats, so the bytes convert in one flat run.
            // std::complex<float> is two adjacent floats on every ABI we
            // support; assert it so a toolchain change cannot silently break
            // this bulk conversion.
            static_assert(sizeof(std::complex<float>) == 2 * sizeof(float),
                          "std::complex<float> must be two adjacent floats");
            float* out = reinterpret_cast<float*>(output + copied);
            const uint8_t* in = iq_.data() + position_;
            const int32_t count = block * 2;
            int32_t n = 0;
#if (defined(__ARM_NEON) && defined(__aarch64__))
            const float32x4_t offset = vdupq_n_f32(127.5f);
            for (; n + 8 <= count; n += 8) {
                const uint16x8_t wide = vmovl_u8(vld1_u8(in + n));
                const float32x4_t lo = vcvtq_f32_u32(vmovl_u16(vget_low_u16(wide)));
                const float32x4_t hi = vcvtq_f32_u32(vmovl_u16(vget_high_u16(wide)));
                vst1q_f32(out + n, vmulq_n_f32(vsubq_f32(lo, offset), 1.0f / 128.0f));
                vst1q_f32(out + n + 4, vmulq_n_f32(vsubq_f32(hi, offset), 1.0f / 128.0f));
            }
#endif
            for (; n < count; ++n) out[n] = (in[n] - 127.5f) / 128.0f;
            copied += block;
            position_ += count;
        }
        return copied;
    }

private:
    SDRController& sdr_;
    std::vector<uint8_t> iq_;
    size_t position_ = 0;
    Clock::time_point last_read_{};
};

std::string trimLabel(const DabLabel& label) {
    std::string text = label.utf8_label();
    const auto begin = text.find_first_not_of(' ');
    if (begin == std::string::npos) return {};
    return text.substr(begin, text.find_last_not_of(' ') - begin + 1);
}

AudioServiceComponentType audioType(const RadioReceiver& receiver, const Service& service) {
    for (const auto& component : receiver.getComponents(service)) {
        if (component.transportMode() != TransportMode::Audio ||
            !receiver.getSubchannel(component).valid()) continue;
        if (!component.CAflag) return component.audioType();
        break;
    }
    return AudioServiceComponentType::Unknown;
}

}  // namespace

struct Receiver::Impl final : RadioControllerInterface, ProgrammeHandlerInterface {
    explicit Impl(SDRController& sdr) : sdr(sdr), input(sdr) { audio.setQuiet(true); }

    SDRController& sdr;
    RtlInput input;
    AudioOutput audio;
    std::unique_ptr<RadioReceiver> radio;
    bool owns_input = false;
    State state = State::Idle;
    std::string error;
    std::vector<Channel> scan_channels;
    std::vector<Station> results;
    Channel channel{};
    size_t scan_index = 0;
    Station selected{};
    Clock::time_point tuned_at{};
    std::vector<int> tuner_gains;
    std::vector<uint8_t> gain_samples;
    int tuner_gain = 0;
    int gain_steps = 0;
    bool programme_started = false;
    unsigned audio_rate = 0;
    Clock::time_point audio_wait_since{};
    std::atomic<bool> input_failed{false};
    std::atomic<bool> audio_failed{false};
    std::atomic<bool> signal_seen{false};
    std::atomic<bool> valid_fib{false};
    std::atomic<int> correction_hz{0};
    std::atomic<Clock::time_point> last_audio{};

    void onSNR(float) override {}
    void onFrequencyCorrectorChange(int fine, int coarse) override { correction_hz = fine + coarse; }
    void onSyncChange(char synchronized) override { if (synchronized) signal_seen = true; }
    void onSignalPresence(bool) override {}
    void onServiceDetected(uint32_t) override {}
    void onNewEnsemble(uint16_t) override {}
    void onSetEnsembleLabel(DabLabel&) override {}
    void onDateTimeUpdate(const dab_date_time_t&) override {}
    void onFIBDecodeSuccess(bool valid, const uint8_t*) override { if (valid) valid_fib = true; }
    void onNewImpulseResponse(std::vector<float>&&) override {}
    void onConstellationPoints(std::vector<DSPCOMPLEX>&&) override {}
    void onNewNullSymbol(std::vector<DSPCOMPLEX>&&) override {}
    void onTIIMeasurement(tii_measurement_t&&) override {}
    void onMessage(message_level_t level, const std::string& text, const std::string& detail) override {
        if (level == message_level_t::Error) std::cerr << "DAB: " << text << ' ' << detail << '\n';
    }
    void onInputFailure() override { input_failed = true; }

    void onFrameErrors(int) override {}
    void onRsErrors(bool, int) override {}
    void onAacErrors(int) override {}
    void onNewDynamicLabel(const std::string&) override {}
    void onMOT(const mot_file_t&) override {}
    void onPADLengthError(size_t, size_t) override {}

    void onNewAudio(std::vector<int16_t>&& pcm, int rate, const std::string&) override {
        if (pcm.empty() || rate <= 0 || audio_failed) return;
        if (audio_rate != static_cast<unsigned>(rate)) {
            audio.close(false);
            audio.init("default", rate, 2, true);
            audio_rate = rate;
            audio_wait_since = Clock::now();
        }
        // The codec can be busy for a few seconds after another program played a
        // sound: keep decoding and retry before giving up.
        if (!audio.ensureOpen()) {
            if (Clock::now() - audio_wait_since > 9s) audio_failed = true;
            return;
        }
        if (audio.write(pcm)) last_audio = Clock::now();
    }

    void stopRadio() {
        // The receiver joins its OFDM and programme threads before any input or audio is closed.
        radio.reset();
        audio.close(false);
        audio_rate = 0;
        last_audio = Clock::time_point{};
    }

    void stop() {
        stopRadio();
        if (owns_input) sdr.close();
        owns_input = false;
        state = State::Idle;
    }

    void fail(const char* message) {
        stop();
        error = message;
        state = State::Error;
    }

    bool openInput() {
        if (!sdr.init(0)) {
            fail("Cannot open RTL-SDR. Check dongle and permissions.");
            return false;
        }
        owns_input = true;
        tuner_gains = sdr.getSupportedGainTenths();
        return true;
    }

    int nearestGain(int requested) const {
        if (tuner_gains.empty()) return requested;
        return *std::min_element(tuner_gains.begin(), tuner_gains.end(), [=](int a, int b) {
            return std::abs(a - requested) < std::abs(b - requested);
        });
    }

    bool adjustGain() {
        constexpr size_t sample_bytes = 65536;
        if (tuner_gains.empty() || gain_steps >= 4 || sdr.getAvailableSamples() < sample_bytes ||
            !sdr.getLatestSamplesSnapshot(gain_samples, sample_bytes)) return false;

        // Some RTL tuners overdrive the ADC in their auto mode on strong DAB multiplexes.
        // Set a comfortable level before synchronization, leaving headroom for OFDM peaks.
        int64_t sum = 0;
        int64_t squares = 0;
        size_t clipped = 0;
        for (const uint8_t byte : gain_samples) {
            const int sample = byte - 128;
            sum += sample;
            squares += sample * sample;
            if (byte == 0 || byte == 255) ++clipped;
        }
        const double mean = static_cast<double>(sum) / sample_bytes;
        const double variance = static_cast<double>(squares) / sample_bytes - mean * mean;
        const double rms = std::sqrt(std::max(variance, 0.0));
        const bool overloaded = clipped > sample_bytes / 200;
        if (!overloaded && rms >= 13.0 && rms <= 27.0) return false;

        int change = static_cast<int>(std::lround(200 * std::log10(20.0 / std::max(rms, 1.0))));
        if (overloaded) change = std::min(change, -60);
        const int proposed = nearestGain(tuner_gain + std::clamp(change, -180, 180));
        if (proposed == tuner_gain || !sdr.setGainTenths(proposed)) return false;
        tuner_gain = proposed;
        ++gain_steps;
        sdr.flushBuffer();
        return true;
    }

    bool tune(const Channel& next) {
        stopRadio();
        channel = next;
        if (!sdr.setFrequency(channel.frequency_hz)) return false;
        if (!sdr.isCapturing() && (!sdr.setSampleRate(INPUT_RATE) || !sdr.setAGCMode(tuner_gains.empty()))) {
            return false;
        }
        if (!tuner_gains.empty()) {
            tuner_gain = nearestGain(230);
            if (!sdr.setGainTenths(tuner_gain)) return false;
        }
        if (!sdr.isCapturing() && !sdr.startCapture()) return false;
        sdr.flushBuffer();
        tuned_at = Clock::now();
        gain_steps = 0;
        input_failed = false;
        audio_failed = false;
        signal_seen = false;
        valid_fib = false;
        correction_hz = 0;
        programme_started = false;
        return true;
    }

    void advanceScan() {
        while (scan_index < scan_channels.size()) {
            if (tune(scan_channels[scan_index])) return;
            if (scan_channels.size() == 1 || !sdr.isCapturing()) {
                fail("Cannot tune RTL-SDR to this frequency.");
                return;
            }
            ++scan_index;
        }
        stop();
        state = State::ScanComplete;
    }

    void collectStations() {
        const uint16_t ensemble_id = radio->getEnsembleId();
        if (!valid_fib || ensemble_id == 0 || std::abs(correction_hz.load()) > 65000) return;
        const auto ensemble = trimLabel(radio->getEnsembleLabel());
        for (const auto& service : radio->getServiceList()) {
            const auto type = audioType(*radio, service);
            if (type != AudioServiceComponentType::DAB && type != AudioServiceComponentType::DABPlus) continue;
            auto name = trimLabel(service.serviceLabel);
            if (name.empty()) {
                char sid[16];
                std::snprintf(sid, sizeof(sid), "SID %04X", service.serviceId);
                name = sid;
            }
            results.push_back({channel.frequency_hz, service.serviceId, ensemble_id,
                               std::move(name), ensemble, type == AudioServiceComponentType::DABPlus});
        }
    }

    void update() {
        if (state != State::Scanning && state != State::Tuning && state != State::Playing) return;
        const auto now = Clock::now();
        if (!radio) {
            if (now - tuned_at < 100ms) return;
            if (adjustGain()) {
                tuned_at = now;
                return;
            }
            sdr.flushBuffer();
            RadioReceiverOptions options;
            options.decodeTII = false;
            radio = std::make_unique<RadioReceiver>(*this, input, options);
            radio->restart(state == State::Scanning);
            tuned_at = Clock::now();
            return;
        }
        if (input_failed) {
            fail("RTL-SDR stopped sending samples.");
        } else if (audio_failed) {
            fail("Cannot open audio output.");
        } else if (state == State::Scanning) {
            // Allow extra time for coarse frequency lock and service labels on weak signals.
            const auto dwell = (signal_seen || valid_fib || scan_channels.size() == 1) ? 7s : 1800ms;
            if (now - tuned_at < dwell) return;
            collectStations();
            ++scan_index;
            advanceScan();
        } else if (!programme_started) {
            if (now - tuned_at > 12s) {
                fail("Station unavailable. Try a new scan.");
                return;
            }
            if (radio->getEnsembleId() != selected.ensemble_id) return;
            const auto service = radio->getService(selected.service_id);
            const auto type = audioType(*radio, service);
            if (service.serviceId != 0 &&
                (type == AudioServiceComponentType::DAB || type == AudioServiceComponentType::DABPlus)) {
                programme_started = radio->playSingleProgramme(*this, "", service);
            }
        } else {
            const auto received = last_audio.load();
            if (now - (received == Clock::time_point{} ? tuned_at : received) > 12s) {
                fail("No audio received. Check DAB signal.");
            } else {
                state = received != Clock::time_point{} && now - received < 2s
                            ? State::Playing : State::Tuning;
            }
        }
    }
};

Receiver::Receiver(SDRController& sdr) : impl_(std::make_unique<Impl>(sdr)) {}
Receiver::~Receiver() { impl_->stop(); }

void Receiver::scan(std::vector<Channel> channels) {
    stop();
    impl_->results.clear();
    if (channels.empty() || !impl_->openInput()) return;
    impl_->scan_channels = std::move(channels);
    impl_->scan_index = 0;
    impl_->state = State::Scanning;
    impl_->advanceScan();
}

void Receiver::play(const Station& station) {
    stop();
    if (!impl_->openInput()) return;
    impl_->selected = station;
    impl_->state = State::Tuning;
    if (!impl_->tune({channelLabel(station.frequency_hz), station.frequency_hz})) {
        impl_->fail("Cannot tune RTL-SDR to this frequency.");
    }
}

void Receiver::stop() { impl_->stop(); }

void Receiver::update() {
    try {
        impl_->update();
    } catch (const std::exception& error) {
        std::cerr << "DAB: " << error.what() << '\n';
        impl_->fail("DAB decoder failed.");
    }
}

Receiver::State Receiver::state() const { return impl_->state; }
const std::string& Receiver::error() const { return impl_->error; }
const std::vector<Station>& Receiver::results() const { return impl_->results; }
const Channel& Receiver::channel() const { return impl_->channel; }
size_t Receiver::scanIndex() const { return impl_->scan_index; }
size_t Receiver::scanSize() const { return impl_->scan_channels.size(); }

}  // namespace dab
