#include "pages/sdr_page.h"

#include "ui/ui_theme.h"
#include "app_config.h"
#include "core/first_run_guide.h"
#include <iostream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <unistd.h>
#include <fstream>
#include <cstdlib>
#include <sys/stat.h>

// Static member initialization
// The existing wide rates come first so the default stays 1.024 MHz and a
// command line -s value still matches. The narrow modes capture at 288 or
// 384 kHz (the RTL-SDR floor is ~225 kHz) and decimate the audio to the
// selected rate; the spectrum is the centre slice of that capture.
const SDRPage::RatePreset SDRPage::sample_rates_[] = {
    {1024000, 1024000, 1},
    {1200000, 1200000, 1},
    {1800000, 1800000, 1},
    {2048000, 2048000, 1},
    {2400000, 2400000, 1},
    // Rates between 300 kHz and 900 kHz are not reachable on the RTL2832U,
    // so the 192-768 kHz modes capture at 1.152 or 1.536 MHz and decimate.
    {768000, 1536000, 2},
    {384000, 1152000, 3},
    {192000, 1152000, 6},
    {96000, 288000, 3},
    {48000, 288000, 6},
};
const int SDRPage::num_sample_rates_ = 10;

const size_t SDRPage::fft_sizes_[] = {256, 512, 1024, 2048};
const int SDRPage::num_fft_sizes_ = 4;

const uint32_t SDRPage::display_bw_[] = {
    10000, 25000, 48000, 96000, 192000, 384000, 768000,
    1024000, 2000000, 2800000, 3200000};
const int SDRPage::num_display_bw_ = 11;

const uint32_t SDRPage::fm_bandwidths_[] = {200000, 250000, 300000, 400000, 500000};
const uint32_t SDRPage::nfm_bandwidths_[] = {6250, 12500, 25000};
const uint32_t SDRPage::am_bandwidths_[] = {5000, 10000, 15000};
const uint32_t SDRPage::ssb_bandwidths_[] = {2400, 2700, 3000};

const char* SDRPage::demod_names_[] = {"FM", "NFM", "AM", "USB", "LSB"};

// Explicit step sizes (Hz). Index 0 is reserved for "Auto" (see getCurrentStep).
// The T key cycles through these in order, wrapping back to Auto.
const uint32_t SDRPage::step_sizes_[] = {0, 100, 1000, 5000, 10000, 100000, 1000000};
const int SDRPage::num_step_sizes_ = 7;

SDRPage::SDRPage(Framebuffer& fb, SDRController& sdr, AudioOutput& audio,
                 SDRUIRenderer& ui, InputHandler& input)
    : fb_(fb), sdr_(sdr), audio_(audio), ui_(ui), input_(input),
      fft_(512),
      demod_(1024000, 48000),
      center_freq_(100000000),
      sample_rate_(1024000),
      gain_(-1),
      volume_(1.0f),
      squelch_(0.0f),
      demod_mode_(0),
      audio_enabled_(true),
      audio_thread_running_(false),
      rate_index_(0),
      fft_index_(1),
      bw_index_(4),
      display_span_(1000000),
      fm_bw_index_(2),
      nfm_bw_index_(1),
      am_bw_index_(1),
      ssb_bw_index_(1),
      freq_input_len_(0),
      deemphasis_tau_us_(50.0f),
      step_index_(0),  // 0 = Auto
      squelch_values_{0.0f, 0.0f, 0.0f, 0.0f, 0.0f},  // FM/NFM/AM/USB/LSB
      frame_accumulator_(0.0f) {
    memset(freq_input_buffer_, 0, sizeof(freq_input_buffer_));
    // Pre-allocate audio output buffer (~200ms at 48kHz = 9600 samples)
    audio_samples_.reserve(9600);
}

SDRPage::~SDRPage() {
    stopAudioThread();
}

bool SDRPage::init() {
    std::cout << "SDRPage: Initializing..." << std::endl;
    loadSettings();
    ui_.setTheme(theme_index_);
    system_volume_ok_ = systemVolumeInit();
    // The sink already applies the volume, so the demod path stays at unity
    // gain instead of attenuating twice.
    demod_.setVolume(1.0f);
    if (system_volume_ok_) {
        const int system_percent = systemVolumeRefresh();
        if (system_percent >= 0) {
            volume_ = static_cast<float>(system_percent) / 100.0f;
            std::cout << "System volume: " << system_percent << "%"
                      << std::endl;
        }
    } else {
        std::cout << "System volume unavailable (" << systemVolumeError()
                  << ")" << std::endl;
    }
    demod_.setSquelch(squelch_);
    demod_.setMode((AudioDemodulator::DemodMode)demod_mode_);
    demod_.setDeemphasisTau(deemphasis_tau_us_);
    demod_.setAudioAGC(audio_agc_);
    demod_.setDemodBandwidth(effectiveDemodBandwidth());
    fft_.setFFTSize(fft_sizes_[fft_index_]);
    setSpanToSampleRate();
    decimator_.configure(capture_rate_, decimation_);
    std::cout << "SDR settings: deemphasis " << (int)deemphasis_tau_us_
              << " us, audio AGC " << (audio_agc_ ? "on" : "off")
              << ", FFT " << fft_sizes_[fft_index_]
              << ", sample rate " << sample_rates_[rate_index_].rate << " Hz"
              << " (capture " << capture_rate_ << " Hz, 1/"
              << decimation_ << ")" << std::endl;
    std::cout << "SDRPage: Initialized" << std::endl;
    return true;
}

void SDRPage::cleanup() {
    std::cout << "SDRPage: Cleaning up..." << std::endl;
    saveSettings();
    stopAudioThread();
}

void SDRPage::onEnter() {
    ui::refreshTheme();
    std::cout << "SDRPage: Entering SDR mode" << std::endl;
    // The launcher may have changed the system volume while another page was
    // active, so pick it up again here.
    refreshSystemVolume();

    // Check if SDR is already initialized and capturing
    // If so, we're coming from startup or another SDR-using page
    if (sdr_.isCapturing()) {
        std::cout << "SDRPage: SDR already capturing, no reinitialization needed" << std::endl;
        // Sync our state from the SDR's current configuration. A CLI -f
        // wins; if the tuner is still on the built-in default, restore the
        // tune saved at the last exit instead.
        const uint32_t current = sdr_.getFrequency();
        if (resume_pending_) {
            if (current != 100000000u) {
                center_freq_ = current;
            } else {
                sdr_.setFrequency(center_freq_);
            }
            resume_pending_ = false;
        } else {
            center_freq_ = current;
        }
        const uint32_t device_rate = sdr_.getSampleRate();
        if (!rate_initialized_) {
            rate_initialized_ = true;
            // A command line -s rate wins on the first entry; otherwise the
            // saved preset is restored when the device is still on the
            // built-in 1.024 MHz default used by main().
            const int device_index = indexOfHardwareRate(device_rate);
            if (device_rate != 1024000 && device_index >= 0) {
                rate_index_ = device_index;
                sample_rate_ = sample_rates_[device_index].rate;
                capture_rate_ = sample_rates_[device_index].hardware;
                decimation_ = sample_rates_[device_index].factor;
                decimator_.configure(capture_rate_, decimation_);
                std::lock_guard<std::mutex> lock(demod_mutex_);
                demod_.setSampleRate(sample_rate_);
            } else if (saved_sample_rate_ != 0) {
                const int saved_index = indexOfRate(saved_sample_rate_);
                if (saved_index >= 0) applyRateIndex(saved_index);
            }
        } else if (device_rate != capture_rate_) {
            // Another page (AIS, APRS, spectrum) retuned the dongle; put the
            // SDR page's own capture and demod rate back.
            sdr_.setSampleRate(capture_rate_);
            decimator_.configure(capture_rate_, decimation_);
            std::lock_guard<std::mutex> lock(demod_mutex_);
            demod_.setSampleRate(sample_rate_);
            demod_.setDemodBandwidth(effectiveDemodBandwidth());
        }
        // Keep the zoom inside the captured band (preserve the user's choice
        // when it still fits).
        if (display_span_ > sample_rate_) {
            setSpanToSampleRate();
        }
        startAudioThread();
        fb_.clear(ui::retro() ? 0xFD80 : COLOR_BG_DARK);
        fb_.update();
        return;
    }

    // SDR is not capturing, we're likely coming from ADSB/Radar page
    // Kill any running readsb process to free up the SDR device
    std::cout << "SDRPage: Killing readsb process..." << std::endl;
    system("pkill -9 readsb 2>/dev/null");

    // Wait longer for USB device to be fully released
    // USB device release can take time after process termination
    usleep(1000000);  // 1 second delay

    // Try multiple times to reinitialize if device is still busy
    bool sdr_initialized = false;
    for (int retry = 0; retry < 3 && !sdr_initialized; retry++) {
        if (retry > 0) {
            std::cout << "SDRPage: Retry " << retry << " to initialize SDR device..." << std::endl;
            usleep(500000);  // Additional 500ms between retries
        }

        if (sdr_.init(0)) {
            sdr_initialized = true;
            std::cout << "SDRPage: Successfully reinitialized SDR device" << std::endl;
        }
    }

    if (!sdr_initialized) {
        std::cerr << "SDRPage: Failed to reinitialize SDR device after retries" << std::endl;
        // Show error on screen
        fb_.clear(ui::retro() ? 0xFD80 : COLOR_BG_DARK);
        ui_.drawText(10, 80, "SDR Device Busy", COLOR_RED);
        ui_.drawText(10, 100, "Please wait and try again", COLOR_TEXT_DIM);
        fb_.update();
        return;
    }

    sdr_.setFrequency(center_freq_);
    sdr_.setSampleRate(capture_rate_);
    decimator_.configure(capture_rate_, decimation_);
    {
        std::lock_guard<std::mutex> lock(demod_mutex_);
        demod_.setSampleRate(sample_rate_);
        demod_.setDemodBandwidth(effectiveDemodBandwidth());
    }
    resume_pending_ = false;
    if (gain_ >= 0) {
        // Manual mode first, gain last: setAGCMode(false) resets the
        // LNA/mixer to zero, so setting the gain before it would be lost.
        sdr_.setAGCMode(false);
        sdr_.setGain(gain_);
    } else {
        sdr_.setAGCMode(true);
    }
    if (!sdr_.isCapturing()) {
        sdr_.startCapture();
        std::cout << "SDRPage: Started SDR capture" << std::endl;
    }
    startAudioThread();
    fb_.clear(ui::retro() ? 0xFD80 : COLOR_BG_DARK);
    fb_.update();
}

void SDRPage::onExit() {
    std::cout << "SDRPage: Exiting SDR mode" << std::endl;
    saveSettings();
    stopAudioThread();
}

void SDRPage::update(float delta_time) {
    // Left/right tuning: hold to keep stepping. The initial press has
    // already tuned once; after a short delay repeat the same step, then
    // accelerate. A key release (getHoldDuration() == 0) ends the repeat.
    if (held_tune_key_ != APPKEY_NONE) {
        if (help_visible_ || memory_panel_ || freq_input_len_ > 0) {
            held_tune_key_ = APPKEY_NONE;
            tune_repeat_accum_ = 0.0f;
        } else {
            const int hold_ms = input_.getHoldDuration(held_tune_key_);
            if (hold_ms <= 0) {
                held_tune_key_ = APPKEY_NONE;
                tune_repeat_accum_ = 0.0f;
            } else if (hold_ms >= 400) {
                tune_repeat_accum_ += delta_time;
                const float interval = (hold_ms >= 1200) ? 0.04f : 0.08f;
                int guard = 0;
                while (tune_repeat_accum_ >= interval && guard++ < 8) {
                    tune_repeat_accum_ -= interval;
                    handleNavigationKeys(held_tune_key_);
                }
            }
        }
    }

    // Keep the displayed value in step with the system sink (it may also
    // change from the launcher while another page is active).
    volume_poll_accum_ += delta_time;
    if (system_volume_ok_ && volume_poll_accum_ >= 0.5f) {
        volume_poll_accum_ = 0.0f;
        refreshSystemVolume();
    }

    // Audio is handled continuously by audioLoop(). The UI only needs a
    // non-consuming snapshot of the newest samples for the FFT.
    frame_accumulator_ += delta_time;
    if (frame_accumulator_ >= FRAME_INTERVAL_SEC) {
        frame_accumulator_ = 0.0f;
        const size_t fft_size = fft_.getFFTSize();
        if (decimation_ > 1) {
            // Snapshot enough captured samples for the filter warm-up plus
            // one FFT window, then analyse the decimated tail. This keeps the
            // bins at the selected rate (47 Hz at 48k/1024) instead of the
            // 288 kHz capture rate.
            const size_t needed = fft_size * decimation_ + decimator_.taps();
            if (sdr_.getLatestSamplesSnapshot(fft_samples_, needed * 2)) {
                Decimator block;
                block.configure(capture_rate_, decimation_);
                block.process(fft_samples_, fft_decimated_);
                const size_t bytes = fft_size * 2;
                if (fft_decimated_.size() >= bytes) {
                    fft_.process(fft_decimated_.data() +
                                     fft_decimated_.size() - bytes,
                                 bytes, magnitude_);
                    renderFrame();
                }
            }
        } else {
            const size_t bytes = fft_size * 2;
            if (sdr_.getLatestSamplesSnapshot(fft_samples_, bytes)) {
                fft_.process(fft_samples_.data(), bytes, magnitude_);
                renderFrame();
            }
        }
    }

    // Persist the last tune after the user stops turning the dial, so a
    // restart resumes where they left off even if the app is killed.
    const uint32_t bandwidth = getCurrentDemodBandwidth();
    if (center_freq_ != last_saved_freq_ ||
        demod_mode_ != last_saved_mode_ || bandwidth != last_saved_bw_ ||
        std::fabs(squelch_ - last_saved_squelch_) > 0.001f) {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_tune_save_ > std::chrono::milliseconds(1500)) {
            saveSettings();
        }
    }
}

void SDRPage::startAudioThread() {
    if (audio_thread_running_.load()) {
        return;
    }
    audio_thread_running_ = true;
    audio_thread_ = std::thread(&SDRPage::audioLoop, this);
}

void SDRPage::stopAudioThread() {
    if (!audio_thread_running_.load()) {
        return;
    }
    audio_thread_running_ = false;
    if (audio_thread_.joinable()) {
        audio_thread_.join();
    }
}

void SDRPage::audioLoop() {
    // ~200 ms per chunk. The audio thread processes a chunk faster than
    // real-time, which keeps the ALSA buffer filled with a comfortable
    // cushion for UI/FFT and scheduler jitter. The DSP state is continuous
    // across chunks, so this does not introduce boundary clicks.
    std::vector<uint8_t> iq_samples;
    std::vector<int16_t> pcm_samples;
    uint64_t chunks = 0;
    uint64_t last_dropped = 0;
    auto last_success = std::chrono::steady_clock::now();

    while (audio_thread_running_.load()) {
        size_t chunk_samples = std::max<size_t>(2048, capture_rate_ / 5);
        if (!sdr_.getLatestSamples(iq_samples, chunk_samples)) {
            usleep(2000);
            continue;
        }

        auto now = std::chrono::steady_clock::now();
        double iq_gap_ms = std::chrono::duration<double, std::milli>(now - last_success).count();
        if (iq_gap_ms > 400.0) {
            std::cerr << "IQ gap " << (int)iq_gap_ms << " ms" << std::endl;
        }
        last_success = now;

        if ((++chunks % 25) == 0) {
            uint64_t dropped = sdr_.getDroppedBytes();
            if (dropped != last_dropped) {
                std::cerr << "SDR ring dropped " << (dropped - last_dropped)
                          << " bytes" << std::endl;
                last_dropped = dropped;
            }
        }

        // Always drain the ring so it stays fresh, even when audio is muted.
        if (!audio_enabled_.load() || !audio_.isOpen()) {
            continue;
        }

        auto t0 = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> lock(demod_mutex_);
            if (decimation_ > 1) {
                decimator_.process(iq_samples, decimated_samples_);
                demod_.demodulate(decimated_samples_, pcm_samples);
            } else {
                demod_.demodulate(iq_samples, pcm_samples);
            }
        }
        auto t1 = std::chrono::steady_clock::now();

        if (!pcm_samples.empty()) {
            audio_.write(pcm_samples);
        }
        auto t2 = std::chrono::steady_clock::now();

        double dsp_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        double write_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
        if (dsp_ms > 300.0) {
            std::cerr << "Audio DSP " << (int)dsp_ms << " ms" << std::endl;
        }
        if (write_ms > 300.0) {
            std::cerr << "Audio write " << (int)write_ms << " ms" << std::endl;
        }
    }
}

bool SDRPage::handleInput(AppKeyCode key) {
    if (memory_panel_) {
        if (key == APPKEY_H) return true;  // keep the panel modal
        handleMemoryPanelInput(key);
        return true;
    }
    if (key == APPKEY_H) {
        help_visible_ = !help_visible_;
        help_tab_ = 0;
        settings_index_ = 0;
        return true;
    }
    if (help_visible_) {
        handleOverlayInput(key);
        return true;
    }
    if (key == APPKEY_P) {
        toggleMemoryPanel();
        return true;
    }
    if (key >= APPKEY_0 && key <= APPKEY_9) {
        handleFrequencyInput(key);
        return true;
    }
    if (key == APPKEY_DOT || key == APPKEY_BACKSPACE || key == APPKEY_ENTER ||
        key == APPKEY_ESC) {
        if (key == APPKEY_ESC && freq_input_len_ == 0) {
            return false;  // nothing to cancel: ESC opens the page menu
        }
        handleFrequencyInput(key);
        return true;
    }
    if (key == APPKEY_LEFT || key == APPKEY_RIGHT ||
        key == APPKEY_LEFT_COARSE || key == APPKEY_RIGHT_COARSE ||
        key == APPKEY_UP || key == APPKEY_DOWN) {
        handleNavigationKeys(key);
        if (key == APPKEY_LEFT || key == APPKEY_RIGHT ||
            key == APPKEY_LEFT_COARSE || key == APPKEY_RIGHT_COARSE) {
            held_tune_key_ = key;
            tune_repeat_accum_ = 0.0f;
        }
        return true;
    }
    if (key == APPKEY_V || key == APPKEY_C || key == APPKEY_S ||
        key == APPKEY_SPACE || key == APPKEY_D) {
        handleAudioControls(key);
        return true;
    }
    if (key == APPKEY_M || key == APPKEY_G || key == APPKEY_RES || key == APPKEY_BW ||
        key == APPKEY_ZOOM || key == APPKEY_PLUS || key == APPKEY_MINUS || key == APPKEY_T) {
        handleModeControls(key);
        return true;
    }
    return false;
}

uint32_t SDRPage::getCurrentDemodBandwidth() const {
    switch (demod_mode_) {
        case 0: return fm_bandwidths_[fm_bw_index_];
        case 1: return nfm_bandwidths_[nfm_bw_index_];
        case 2: return am_bandwidths_[am_bw_index_];
        case 3: return ssb_bandwidths_[ssb_bw_index_];  // USB
        case 4: return ssb_bandwidths_[ssb_bw_index_];  // LSB
        default: return 200000;
    }
}

uint32_t SDRPage::effectiveDemodBandwidth() const {
    // The demodulator filters at half the RF bandwidth; keeping that below
    // Nyquist keeps the biquads stable on the narrow rates.
    const uint32_t limit = sample_rate_ * 9 / 10;
    return std::min(getCurrentDemodBandwidth(), limit);
}

int SDRPage::indexOfHardwareRate(uint32_t rate) const {
    for (int i = 0; i < num_sample_rates_; ++i) {
        if (sample_rates_[i].hardware == rate) return i;
    }
    return -1;
}

int SDRPage::indexOfRate(uint32_t rate) const {
    for (int i = 0; i < num_sample_rates_; ++i) {
        if (sample_rates_[i].rate == rate) return i;
    }
    return -1;
}

void SDRPage::applyRateIndex(int index) {
    if (index < 0 || index >= num_sample_rates_) return;
    rate_index_ = index;
    sample_rate_ = sample_rates_[index].rate;
    capture_rate_ = sample_rates_[index].hardware;
    decimation_ = sample_rates_[index].factor;

    sdr_.setSampleRate(capture_rate_);
    // The ring still holds samples from the old rate; start clean so the
    // demodulator does not chew through them at the new rate.
    sdr_.flushBuffer();
    {
        std::lock_guard<std::mutex> lock(demod_mutex_);
        decimator_.configure(capture_rate_, decimation_);
        // 48 kHz cannot carry an FM broadcast's +/-75 kHz deviation; fall
        // back to narrow FM instead of leaving the user with aliased noise.
        if (sample_rate_ < 200000 && demod_mode_ == 0) {
            squelch_values_[0] = squelch_;
            demod_mode_ = 1;
            squelch_ = squelch_values_[1];
            demod_.setMode((AudioDemodulator::DemodMode)demod_mode_);
            demod_.setSquelch(squelch_);
            std::cout << "Narrow rate: FM switched to NFM" << std::endl;
        }
        demod_.setSampleRate(sample_rate_);
        demod_.setDemodBandwidth(effectiveDemodBandwidth());
    }
    setSpanToSampleRate();
    std::cout << "Sample rate: " << sample_rate_ << " Hz (capture "
              << capture_rate_ << " Hz, 1/" << decimation_ << "), span "
              << display_span_ / 1000 << " kHz" << std::endl;
}

uint32_t SDRPage::getAutoStep() const {
    // Sensible default per demod mode. Auto aims at the channel spacing
    // common for that mode; SSB gets a finer step than the demod bandwidth
    // so users can dial onto voice peaks.
    switch (demod_mode_) {
        case 0: return 100000;   // FM broadcast: 100 kHz channel spacing
        case 1: return 12500;    // NFM: 12.5 kHz channel
        case 2: return 5000;     // AM: 5 kHz
        case 3:                   // USB
        case 4: return 1000;     // LSB: 1 kHz (finer than 2.4 kHz demod bw)
        default: return 100000;
    }
}

int SDRPage::maxSpanIndex() const {
    int max_index = 0;
    for (int i = 0; i < num_display_bw_; ++i) {
        if (display_bw_[i] <= sample_rate_) {
            max_index = i;
        }
    }
    return max_index;
}

void SDRPage::setSpanToSampleRate() {
    bw_index_ = maxSpanIndex();
    display_span_ = display_bw_[bw_index_];
}

uint32_t SDRPage::getCurrentStep() const {
    if (step_index_ == 0) return getAutoStep();
    return step_sizes_[step_index_];
}

const char* SDRPage::getStepLabel() const {
    if (step_index_ == 0) return "AUTO";
    uint32_t hz = step_sizes_[step_index_];
    if (hz >= 1000000) return "1M";
    if (hz >= 100000)  return "100k";
    if (hz >= 10000)   return "10k";
    if (hz >= 5000)    return "5k";
    if (hz >= 1000)    return "1k";
    return "100";
}

void SDRPage::renderFrame() {
    // RETRO: a dark display window on the amber sheet.
    fb_.fillRect(0, 0, 320, 77,
                 ui::retro() ? 0x2103 : COLOR_BG_DARK);
    uint32_t current_demod_bw = effectiveDemodBandwidth();
    // The magnitude buffer covers the analysis rate: either the raw capture
    // (wide modes) or the decimated stream (narrow modes).
    uint32_t sample_rate = sample_rate_;

    // A zoom level wider than the current sample rate would stretch the
    // frequency axis beyond the data actually captured. Clamp the rendered
    // span so the axis labels, red center marker and waterfall agree.
    uint32_t effective_span = std::min(display_span_, sample_rate);

    std::vector<uint32_t> memory_marks;
    memory_marks.reserve(memories_.size());
    for (const auto& memory : memories_) memory_marks.push_back(memory.freq);
    ui_.setMemoryMarks(memory_marks, currentMemoryIndex());

    ui_.renderSpectrum(magnitude_, sdr_.getFrequency(), effective_span, sample_rate,
                       demod_mode_, current_demod_bw);
    ui_.renderWaterfall(magnitude_, effective_span, sample_rate);

    bool squelch_open;
    {
        std::lock_guard<std::mutex> lock(demod_mutex_);
        squelch_open = demod_.isSquelchOpen();
    }

    const char* input_display = (freq_input_len_ > 0) ? freq_input_buffer_ : nullptr;
    ui_.renderStatusBar(sdr_.getFrequency(), effective_span, sdr_.getGain(), input_display,
                       demod_names_[demod_mode_], volume_, squelch_open,
                       squelch_, audio_enabled_, sdr_.getAGCEnabled(), getStepLabel());

    if (help_visible_) {
        if (help_tab_ == 0) {
            ui_.renderKeyHelp();
        } else {
            SdrSettingsView view{};
            view.deemphasis_us = static_cast<int>(deemphasis_tau_us_);
            view.audio_agc = audio_agc_;
            view.fft_size = static_cast<int>(fft_sizes_[fft_index_]);
            view.sample_rate = static_cast<int>(sample_rate_);
            view.selected = settings_index_;
            ui_.renderSettings(view);
        }
    }

    if (memory_panel_) {
        std::vector<SdrMemoryView> views;
        views.reserve(memories_.size());
        const int current = currentMemoryIndex();
        for (size_t i = 0; i < memories_.size(); ++i) {
            const Memory& memory = memories_[i];
            views.push_back({
                memory.freq,
                demod_names_[memory.mode],
                memory.bandwidth,
                static_cast<int>(std::lround(memory.squelch * 100.0f)),
                memory.name.c_str(),
                static_cast<int>(i) == current,
            });
        }
        ui_.renderMemoryPanel(views, memory_selected_, memory_confirm_delete_);
    }

    if (!memory_toast_.empty() &&
        std::chrono::steady_clock::now() < memory_toast_until_) {
        const int width = static_cast<int>(memory_toast_.size()) * 7 + 8;
        fb_.fillRect(2, 2, width, 12, COLOR_BG_DARK);
        fb_.drawRect(2, 2, width, 12, COLOR_GRID);
        ui_.drawText(6, 4, memory_toast_.c_str(), COLOR_YELLOW);
    }

    fb_.update();
}

void SDRPage::handleFrequencyInput(AppKeyCode key) {
    if (key >= APPKEY_0 && key <= APPKEY_9) {
        if (freq_input_len_ < 15) {
            freq_input_buffer_[freq_input_len_++] = '0' + (key - APPKEY_0);
            freq_input_buffer_[freq_input_len_] = '\0';
        }
    } else if (key == APPKEY_DOT) {
        if (freq_input_len_ < 15) {
            freq_input_buffer_[freq_input_len_++] = '.';
            freq_input_buffer_[freq_input_len_] = '\0';
        }
    } else if (key == APPKEY_BACKSPACE) {
        if (freq_input_len_ > 0) {
            freq_input_buffer_[--freq_input_len_] = '\0';
        }
    } else if (key == APPKEY_ENTER && freq_input_len_ > 0) {
        float freq_mhz = atof(freq_input_buffer_);
        if (freq_mhz > 0 && freq_mhz < 2000) {
            center_freq_ = (uint32_t)(freq_mhz * 1e6);
            sdr_.setFrequency(center_freq_);
            std::cout << "Set frequency to " << freq_mhz << " MHz" << std::endl;
        }
        freq_input_len_ = 0;
        freq_input_buffer_[0] = '\0';
    } else if (key == APPKEY_ESC && freq_input_len_ > 0) {
        freq_input_len_ = 0;
        freq_input_buffer_[0] = '\0';
    }
}

void SDRPage::handleNavigationKeys(AppKeyCode key) {
    // Tuning: arrow = current step, alt+arrow = step * 10.
    uint32_t step = getCurrentStep();
    uint32_t coarse = step * 10;

    switch (key) {
        case APPKEY_RIGHT:
        case APPKEY_RIGHT_COARSE:
            {
                uint32_t delta = (key == APPKEY_RIGHT_COARSE) ? coarse : step;
                center_freq_ += delta;
                sdr_.setFrequency(center_freq_);
            }
            break;
        case APPKEY_LEFT:
        case APPKEY_LEFT_COARSE:
            {
                uint32_t delta = (key == APPKEY_LEFT_COARSE) ? coarse : step;
                if (center_freq_ > delta) center_freq_ -= delta;
                else center_freq_ = 0;
                sdr_.setFrequency(center_freq_);
            }
            break;
        case APPKEY_UP:
            if (gain_ < 0) {
                gain_ = 0;
                sdr_.setAGCMode(false);
                sdr_.setGain(gain_);
            } else if (gain_ < 490) {
                gain_ += 10;
                sdr_.setGain(gain_);
            }
            break;
        case APPKEY_DOWN:
            if (gain_ < 0) {
                gain_ = 0;
                sdr_.setAGCMode(false);
                sdr_.setGain(gain_);
            } else if (gain_ > 0) {
                gain_ -= 10;
                sdr_.setGain(gain_);
            }
            break;
    }
}

void SDRPage::handleAudioControls(AppKeyCode key) {
    switch (key) {
        case APPKEY_V:
            // Volume-up also unmutes; the main loop reports the new level.
            audio_enabled_ = true;
            break;
        case APPKEY_C:
            break;
        case APPKEY_S: {
            // Hold-to-accelerate: short tap = fine (5%), medium hold = 10%, long hold = 25%
            int hold_ms = input_.getLastReleasedHoldDuration(APPKEY_S);
            float step = 0.05f;
            if (hold_ms > 1500)      step = 0.25f;
            else if (hold_ms > 500)  step = 0.1f;

            std::lock_guard<std::mutex> lock(demod_mutex_);
            squelch_ += step;
            if (squelch_ > 1.0f) squelch_ = 0.0f;
            squelch_values_[demod_mode_] = squelch_;
            demod_.setSquelch(squelch_);
            std::cout << "Squelch: " << (int)(squelch_ * 100) << "%"
                      << " (step " << (int)(step * 100) << "%, hold "
                      << hold_ms << "ms)" << std::endl;
            break;
        }
        case APPKEY_SPACE:
            audio_enabled_ = !audio_enabled_;
            std::cout << "Audio: " << (audio_enabled_ ? "ON" : "OFF") << std::endl;
            break;
        case APPKEY_D: {
            std::lock_guard<std::mutex> lock(demod_mutex_);
            int old_mode = demod_mode_;
            demod_mode_ = (demod_mode_ + 1) % 5;
            if (sample_rate_ < 200000 && demod_mode_ == 0) {
                // The narrow modes cannot demodulate broadcast FM.
                demod_mode_ = 1;
            }
            demod_.setMode((AudioDemodulator::DemodMode)demod_mode_);
            // Save old mode's squelch, load new mode's squelch
            squelch_values_[old_mode] = squelch_;
            squelch_ = squelch_values_[demod_mode_];
            demod_.setSquelch(squelch_);

            uint32_t new_bw = effectiveDemodBandwidth();
            demod_.setDemodBandwidth(new_bw);
            std::cout << "Demod mode: " << demod_names_[demod_mode_]
                      << ", bandwidth: " << new_bw / 1000 << " kHz"
                      << ", squelch: " << (int)(squelch_ * 100) << "%" << std::endl;
            break;
        }
    }
}

void SDRPage::onVolumeChanged(int percent) {
    if (percent < 0) return;
    volume_ = static_cast<float>(percent) / 100.0f;
}

void SDRPage::refreshSystemVolume() {
    if (!system_volume_ok_) return;
    const int percent = systemVolumeRefresh();
    if (percent < 0) return;
    volume_ = static_cast<float>(percent) / 100.0f;
}

void SDRPage::handleModeControls(AppKeyCode key) {
    switch (key) {
        case APPKEY_M:
            theme_index_ = (theme_index_ + 1) % ui_.themeCount();
            ui_.setTheme(theme_index_);
            fb_.clear(ui::retro() ? 0xFD80 : COLOR_BG_DARK);
            std::cout << "Theme: " << ui_.themeName() << std::endl;
            saveSettings();
            break;
        case APPKEY_G:
            if (sdr_.getAGCEnabled()) {
                gain_ = 0;
                sdr_.setAGCMode(false);
                sdr_.setGain(gain_);
                std::cout << "AGC: OFF (manual gain " << gain_/10 << " dB)" << std::endl;
            } else {
                gain_ = -1;
                sdr_.setAGCMode(true);
                std::cout << "AGC: ON" << std::endl;
            }
            break;
        case APPKEY_RES:
            fft_index_ = (fft_index_ + 1) % num_fft_sizes_;
            fft_.setFFTSize(fft_sizes_[fft_index_]);
            std::cout << "FFT size: " << fft_sizes_[fft_index_] << std::endl;
            break;
        case APPKEY_BW:
            {
                switch (demod_mode_) {
                    case 0: fm_bw_index_ = (fm_bw_index_ + 1) % 5; break;
                    case 1: nfm_bw_index_ = (nfm_bw_index_ + 1) % 3; break;
                    case 2: am_bw_index_ = (am_bw_index_ + 1) % 3; break;
                    case 3: ssb_bw_index_ = (ssb_bw_index_ + 1) % 3; break;  // USB
                    case 4: ssb_bw_index_ = (ssb_bw_index_ + 1) % 3; break;  // LSB
                }
                uint32_t new_bw = effectiveDemodBandwidth();
                {
                    std::lock_guard<std::mutex> lock(demod_mutex_);
                    demod_.setDemodBandwidth(new_bw);
                }
                std::cout << "Demod bandwidth: " << new_bw / 1000 << " kHz" << std::endl;
            }
            break;
        case APPKEY_ZOOM: {
            // Only cycle through spans the current sample rate can actually
            // fill; wider levels would be clamped and appear dead.
            int max_index = maxSpanIndex();
            if (bw_index_ <= 0 || bw_index_ > max_index) {
                bw_index_ = max_index;
            } else {
                --bw_index_;
            }
            display_span_ = display_bw_[bw_index_];
            std::cout << "Display zoom: " << display_span_ / 1000 << " kHz"
                      << " (sample rate " << sample_rate_ / 1000 << " kHz)"
                      << std::endl;
            break;
        }
        case APPKEY_PLUS:
            applyRateIndex((rate_index_ + 1) % num_sample_rates_);
            break;
        case APPKEY_MINUS:
            applyRateIndex((rate_index_ + num_sample_rates_ - 1) %
                           num_sample_rates_);
            break;
        case APPKEY_T:
            // Cycle tuning step: Auto -> 100 -> 1k -> 5k -> 10k -> 100k -> 1M -> Auto
            step_index_ = (step_index_ + 1) % num_step_sizes_;
            std::cout << "Tuning step: " << getStepLabel()
                      << " (" << getCurrentStep() << " Hz)" << std::endl;
            break;
    }
}

// ---------------------------------------------------------------------------
// Frequency memories (P key)
// ---------------------------------------------------------------------------

void SDRPage::sortMemories() {
    std::sort(memories_.begin(), memories_.end(),
              [](const Memory& a, const Memory& b) {
                  if (a.freq != b.freq) return a.freq < b.freq;
                  return a.mode < b.mode;
              });
}

int SDRPage::currentMemoryIndex() const {
    for (size_t i = 0; i < memories_.size(); ++i) {
        if (memories_[i].freq == center_freq_ &&
            memories_[i].mode == demod_mode_) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const char* SDRPage::autoMemoryName(uint32_t freq) const {
    if (freq >= 162400000u && freq <= 162600000u) return "WX";
    if (freq >= 161900000u && freq <= 162100000u) return "AIS";
    if (freq >= 156000000u && freq <= 163000000u) return "MARINE";
    if (freq >= 118000000u && freq <= 137000000u) return "AIR";
    if (freq >= 87500000u && freq <= 108000000u) return "FM";
    if (freq >= 144000000u && freq <= 148000000u) return "2M";
    if (freq >= 430000000u && freq <= 440000000u) return "70CM";
    if (freq >= 902000000u && freq <= 928000000u) return "ISM";
    return "";
}

std::string SDRPage::formatBandwidth(uint32_t hz) {
    char buffer[16];
    if (hz >= 1000000u) {
        snprintf(buffer, sizeof(buffer), "%.1fM", hz / 1e6);
    } else if (hz >= 100000u) {
        snprintf(buffer, sizeof(buffer), "%.0fk", hz / 1000.0);
    } else if (hz >= 1000u) {
        snprintf(buffer, sizeof(buffer), "%.1fk", hz / 1000.0);
    } else {
        snprintf(buffer, sizeof(buffer), "%uh", hz);
    }
    return std::string(buffer);
}

void SDRPage::setDemodBandwidthIndex(int mode, uint32_t bandwidth) {
    if (bandwidth == 0) return;
    const auto find = [](const uint32_t* values, int count,
                         uint32_t wanted) {
        for (int i = 0; i < count; ++i) {
            if (values[i] == wanted) return i;
        }
        return -1;
    };
    switch (mode) {
        case 0: {
            const int index = find(fm_bandwidths_, 5, bandwidth);
            if (index >= 0) fm_bw_index_ = index;
            break;
        }
        case 1: {
            const int index = find(nfm_bandwidths_, 3, bandwidth);
            if (index >= 0) nfm_bw_index_ = index;
            break;
        }
        case 2: {
            const int index = find(am_bandwidths_, 3, bandwidth);
            if (index >= 0) am_bw_index_ = index;
            break;
        }
        case 3:
        case 4: {
            const int index = find(ssb_bandwidths_, 3, bandwidth);
            if (index >= 0) ssb_bw_index_ = index;
            break;
        }
        default:
            break;
    }
}

void SDRPage::applyTuneState() {
    sdr_.setFrequency(center_freq_);
    std::lock_guard<std::mutex> lock(demod_mutex_);
    demod_.setMode((AudioDemodulator::DemodMode)demod_mode_);
    demod_.setSquelch(squelch_);
    demod_.setDemodBandwidth(effectiveDemodBandwidth());
}

void SDRPage::toggleMemoryPanel() {
    memory_panel_ = !memory_panel_;
    memory_confirm_delete_ = false;
    if (memory_panel_) {
        sortMemories();
        const int current = currentMemoryIndex();
        memory_selected_ = current >= 0 ? current : 0;
        if (memory_selected_ >= static_cast<int>(memories_.size())) {
            memory_selected_ = std::max(0,
                static_cast<int>(memories_.size()) - 1);
        }
    }
}

void SDRPage::handleMemoryPanelInput(AppKeyCode key) {
    if (key == APPKEY_P || key == APPKEY_ESC) {
        if (memory_confirm_delete_) {
            memory_confirm_delete_ = false;
        } else {
            memory_panel_ = false;
        }
        return;
    }
    if (memory_confirm_delete_) {
        if (key == APPKEY_ENTER) deleteSelectedMemory();
        return;
    }

    switch (key) {
        case APPKEY_UP:
            if (memory_selected_ > 0) --memory_selected_;
            break;
        case APPKEY_DOWN:
            if (memory_selected_ + 1 < static_cast<int>(memories_.size())) {
                ++memory_selected_;
            }
            break;
        case APPKEY_ENTER:
            if (!memories_.empty()) {
                const int index = std::clamp(
                    memory_selected_, 0,
                    static_cast<int>(memories_.size()) - 1);
                recallMemory(memories_[static_cast<size_t>(index)]);
                memory_panel_ = false;
            }
            break;
        case APPKEY_S:
            saveCurrentMemory();
            break;
        case APPKEY_BACKSPACE:
            if (!memories_.empty()) memory_confirm_delete_ = true;
            break;
        default:
            break;
    }
}

void SDRPage::saveCurrentMemory() {
    Memory memory;
    memory.freq = center_freq_;
    memory.mode = demod_mode_;
    memory.bandwidth = getCurrentDemodBandwidth();
    memory.squelch = squelch_;
    memory.name = autoMemoryName(memory.freq);

    bool replaced = false;
    for (auto& existing : memories_) {
        if (existing.freq == memory.freq && existing.mode == memory.mode) {
            existing = memory;
            replaced = true;
            break;
        }
    }
    if (!replaced) memories_.push_back(memory);
    sortMemories();

    memory_selected_ = currentMemoryIndex();
    if (memory_selected_ < 0) memory_selected_ = 0;
    saveSettings();

    char toast[32];
    snprintf(toast, sizeof(toast), "MEM %02d %s", memory_selected_ + 1,
             replaced ? "UPDATED" : "SAVED");
    memory_toast_ = toast;
    memory_toast_until_ = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(1500);
}

void SDRPage::recallMemory(const Memory& memory) {
    center_freq_ = memory.freq;
    demod_mode_ = memory.mode;
    squelch_values_[demod_mode_] = std::clamp(memory.squelch, 0.0f, 1.0f);
    squelch_ = squelch_values_[demod_mode_];
    setDemodBandwidthIndex(demod_mode_, memory.bandwidth);
    applyTuneState();
    saveSettings();

    const int index = currentMemoryIndex();
    char toast[40];
    snprintf(toast, sizeof(toast), "MEM %02d %.3f %s", index + 1,
             center_freq_ / 1e6, demod_names_[demod_mode_]);
    memory_toast_ = toast;
    memory_toast_until_ = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(1500);
}

void SDRPage::deleteSelectedMemory() {
    if (memories_.empty()) {
        memory_confirm_delete_ = false;
        return;
    }
    const int index = std::clamp(memory_selected_, 0,
                                 static_cast<int>(memories_.size()) - 1);
    memories_.erase(memories_.begin() + index);
    if (memory_selected_ >= static_cast<int>(memories_.size())) {
        memory_selected_ = std::max(0,
            static_cast<int>(memories_.size()) - 1);
    }
    memory_confirm_delete_ = false;
    saveSettings();
    memory_toast_ = "MEMORY DELETED";
    memory_toast_until_ = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(1500);
}

void SDRPage::saveLastTune() {
    saveSettings();
}

// ---------------------------------------------------------------------------
// Help / settings overlay
// ---------------------------------------------------------------------------

void SDRPage::handleOverlayInput(AppKeyCode key) {
    // Left/Right switches between the key list and the settings tab.
    if (key == APPKEY_LEFT || key == APPKEY_RIGHT) {
        help_tab_ = (help_tab_ + 1) % 2;
        settings_index_ = 0;
        return;
    }
    if (help_tab_ != 1) {
        return;
    }
    if (key == APPKEY_UP) {
        settings_index_ = (settings_index_ + 4) % 5;
    } else if (key == APPKEY_DOWN) {
        settings_index_ = (settings_index_ + 1) % 5;
    } else if (key == APPKEY_ENTER) {
        cycleSetting(settings_index_);
    }
}

void SDRPage::cycleSetting(int index) {
    switch (index) {
        case 0:
            deemphasis_tau_us_ = (deemphasis_tau_us_ > 60.0f) ? 50.0f : 75.0f;
            demod_.setDeemphasisTau(deemphasis_tau_us_);
            std::cout << "FM deemphasis: " << (int)deemphasis_tau_us_ << " us"
                      << std::endl;
            break;
        case 1:
            audio_agc_ = !audio_agc_;
            demod_.setAudioAGC(audio_agc_);
            std::cout << "Audio AGC: " << (audio_agc_ ? "ON" : "OFF") << std::endl;
            break;
        case 2:
            fft_index_ = (fft_index_ + 1) % num_fft_sizes_;
            fft_.setFFTSize(fft_sizes_[fft_index_]);
            std::cout << "FFT size: " << fft_sizes_[fft_index_] << std::endl;
            break;
        case 4:
            // Open the guide right away instead of only arming it for the
            // next start.
            help_visible_ = false;
            runFirstRunGuide(fb_, input_);
            break;
        case 3:
            applyRateIndex((rate_index_ + 1) % num_sample_rates_);
            break;
        default:
            return;
    }
    saveSettings();
}

void SDRPage::loadSettings() {
    const auto& data = AppConfig::instance().data();
    const nlohmann::json sdr = data.value("sdr", nlohmann::json::object());

    deemphasis_tau_us_ =
        (sdr.value("deemphasis_us", 50) == 75) ? 75.0f : 50.0f;
    audio_agc_ = sdr.value("audio_agc", true);
    theme_index_ = sdr.value("theme", 0);
    if (theme_index_ < 0 || theme_index_ >= ui_.themeCount()) theme_index_ = 0;

    memories_.clear();
    if (sdr.contains("memories") && sdr["memories"].is_array()) {
        for (const auto& item : sdr["memories"]) {
            if (!item.is_object()) continue;
            Memory memory;
            memory.freq = item.value("freq", 0u);
            memory.mode = item.value("mode", 0);
            memory.bandwidth = item.value("bandwidth", 0u);
            memory.squelch = item.value("squelch", 0.0f);
            memory.name = item.value("name", std::string());
            if (memory.freq == 0 || memory.mode < 0 || memory.mode > 4) {
                continue;
            }
            if (memory.bandwidth == 0) memory.bandwidth = 12500;
            memory.squelch = std::clamp(memory.squelch, 0.0f, 1.0f);
            if (memory.name.empty()) {
                memory.name = autoMemoryName(memory.freq);
            }
            memories_.push_back(std::move(memory));
        }
    }
    sortMemories();

    if (sdr.contains("last") && sdr["last"].is_object()) {
        const auto& last = sdr["last"];
        const uint32_t freq = last.value("freq", 0u);
        const int mode = last.value("mode", 0);
        if (freq > 0 && mode >= 0 && mode <= 4) {
            center_freq_ = freq;
            demod_mode_ = mode;
            squelch_values_[mode] = std::clamp(
                last.value("squelch", 0.0f), 0.0f, 1.0f);
            squelch_ = squelch_values_[mode];
            setDemodBandwidthIndex(mode, last.value("bandwidth", 0u));
            resume_pending_ = true;
        }
    }

    last_saved_freq_ = center_freq_;
    last_saved_mode_ = demod_mode_;
    last_saved_bw_ = getCurrentDemodBandwidth();
    last_saved_squelch_ = squelch_;

    const long long fft = sdr.value("fft_size", 1024);
    for (int i = 0; i < num_fft_sizes_; ++i) {
        if (static_cast<long long>(fft_sizes_[i]) == fft) {
            fft_index_ = i;
            break;
        }
    }
    const long long rate = sdr.value("sample_rate", 0);
    for (int i = 0; i < num_sample_rates_; ++i) {
        if (static_cast<long long>(sample_rates_[i].rate) == rate) {
            rate_index_ = i;
            saved_sample_rate_ = sample_rates_[i].rate;
            break;
        }
    }
    std::cout << "SDR settings: loaded " << AppConfig::instance().path()
              << std::endl;
}

void SDRPage::saveSettings() {
    auto& data = AppConfig::instance().data();
    if (!data.contains("sdr") || !data["sdr"].is_object()) {
        data["sdr"] = nlohmann::json::object();
    }
    auto& sdr = data["sdr"];
    sdr["deemphasis_us"] = static_cast<int>(deemphasis_tau_us_);
    sdr["audio_agc"] = audio_agc_;
    sdr["fft_size"] = fft_sizes_[fft_index_];
    sdr["sample_rate"] = sample_rates_[rate_index_].rate;
    sdr["theme"] = theme_index_;

    sdr["memories"] = nlohmann::json::array();
    for (const auto& memory : memories_) {
        sdr["memories"].push_back({
            {"freq", memory.freq},
            {"mode", memory.mode},
            {"bandwidth", memory.bandwidth},
            {"squelch", memory.squelch},
            {"name", memory.name},
        });
    }
    sdr["last"] = {
        {"freq", center_freq_},
        {"mode", demod_mode_},
        {"bandwidth", getCurrentDemodBandwidth()},
        {"squelch", squelch_},
    };

    last_saved_freq_ = center_freq_;
    last_saved_mode_ = demod_mode_;
    last_saved_bw_ = getCurrentDemodBandwidth();
    last_saved_squelch_ = squelch_;
    last_tune_save_ = std::chrono::steady_clock::now();

    AppConfig::instance().save();
}
