#include "pages/fax_page.h"

#include "app_config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

#include "stb_image_write.h"

namespace {

constexpr uint32_t kFaxSampleRate = 288000;

std::string imagePath() {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    std::filesystem::path dir;
    if (xdg && *xdg) {
        dir = std::filesystem::path(xdg) / "zerosdr" / "fax";
    } else {
        const char* home = std::getenv("HOME");
        dir = (home ? std::filesystem::path(home)
                    : std::filesystem::path("/tmp")) /
              ".local" / "share" / "zerosdr" / "fax";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    std::time_t now = std::time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    char name[64];
    std::snprintf(name, sizeof(name), "fax_%04d%02d%02d_%02d%02d%02d.png",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                  local.tm_hour, local.tm_min, local.tm_sec);
    return (dir / name).string();
}

}  // namespace

FaxPage::FaxPage(Framebuffer& fb, SDRController& sdr, InputHandler& input,
                 FaxUIRenderer& ui)
    : fb_(fb), sdr_(sdr), input_(input), ui_(ui) {}

FaxPage::~FaxPage() {
    stopDecodeThread();
}

bool FaxPage::init() {
    std::cout << "FaxPage: Initializing..." << std::endl;
    loadConfig();
    wefax::Config config;
    config.audio_rate = 48000.0;
    decoder_.init(config);
    return true;
}

void FaxPage::cleanup() {
    stopDecodeThread();
}

void FaxPage::loadConfig() {
    const auto& data = AppConfig::instance().data();
    if (!data.contains("fax") || !data["fax"].is_object()) return;
    const auto& fax = data["fax"];
    frequency_hz_ = fax.value("frequency", frequency_hz_);
    const double gain = fax.value("gain", gain_tenths_ / 10.0);
    gain_tenths_ = static_cast<int>(std::lround(gain * 10.0));
    agc_ = fax.value("agc", agc_);
    if (frequency_hz_ < 100000u || frequency_hz_ > 30000000u) {
        frequency_hz_ = 16824400;
    }
}

void FaxPage::applyTune() {
    if (!sdr_.isCapturing()) return;
    sdr_.setFrequency(frequency_hz_);
    sdr_.flushBuffer();
    std::cout << "FaxPage: tuned to " << frequency_hz_ << " Hz" << std::endl;
}

bool FaxPage::startReceiver() {
    if (sdr_.isCapturing()) sdr_.stopCapture();
    sdr_.close();
    std::system("pkill -9 readsb 2>/dev/null");
    usleep(400000);

    if (!sdr_.init(0)) {
        ui_.renderDialog("FAX", "RTL-SDR not available", "ESC / TAB");
        fb_.update();
        return false;
    }
    sdr_.setFrequency(frequency_hz_);
    sdr_.setSampleRate(kFaxSampleRate);
    sdr_.setAGCMode(agc_);
    if (!agc_) sdr_.setGain(gain_tenths_);
    if (!sdr_.startCapture()) {
        ui_.renderDialog("FAX", "Cannot start SDR capture", "ESC / TAB");
        fb_.update();
        sdr_.close();
        return false;
    }
    sdr_.flushBuffer();

    demod_.setSampleRate(kFaxSampleRate);
    demod_.setMode(AudioDemodulator::MODE_USB);
    demod_.setDemodBandwidth(3000);
    demod_.setSquelch(0.0f);
    demod_.setAudioAGC(true);
    demod_.setVolume(1.0f);
    return true;
}

void FaxPage::onEnter() {
    std::cout << "FaxPage: Entering fax mode" << std::endl;
    loadConfig();
    saved_ = false;
    last_saved_.clear();
    status_message_.clear();

    wefax::Config config;
    config.audio_rate = 48000.0;
    {
        std::lock_guard<std::mutex> lock(decoder_mutex_);
        decoder_.init(config);
    }

    sdr_ready_ = startReceiver();
    if (sdr_ready_) startDecodeThread();
    render();
}

void FaxPage::onExit() {
    std::cout << "FaxPage: Exiting fax mode" << std::endl;
    if (saved_ || frequency_hz_ != 16824400u) {
        auto& data = AppConfig::instance().data();
        if (!data.contains("fax") || !data["fax"].is_object()) {
            data["fax"] = nlohmann::json::object();
        }
        data["fax"]["frequency"] = frequency_hz_;
        data["fax"]["gain"] = gain_tenths_ / 10.0;
        data["fax"]["agc"] = agc_;
        AppConfig::instance().save();
    }
    stopDecodeThread();
    if (sdr_.isCapturing()) sdr_.stopCapture();
    sdr_.close();
}

void FaxPage::startDecodeThread() {
    if (running_.load()) return;
    running_ = true;
    thread_ = std::thread(&FaxPage::decodeLoop, this);
}

void FaxPage::stopDecodeThread() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
}

void FaxPage::decodeLoop() {
    iq_samples_.reserve(kFaxSampleRate / 5 * 2);
    const size_t chunk = kFaxSampleRate / 5;  // ~200 ms

    while (running_.load()) {
        if (!sdr_.getLatestSamples(iq_samples_, chunk)) {
            usleep(2000);
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(decoder_mutex_);
            demod_.demodulate(iq_samples_, pcm_samples_);
            if (!pcm_samples_.empty()) {
                decoder_.process(pcm_samples_.data(), pcm_samples_.size());
            }
        }
    }
}

void FaxPage::saveImage() {
    std::lock_guard<std::mutex> lock(decoder_mutex_);
    if (decoder_.height() <= 0) return;
    const std::string path = imagePath();
    const bool ok = stbi_write_png(path.c_str(), decoder_.width(),
                                   decoder_.height(), 1, decoder_.pixels(),
                                   decoder_.width()) != 0;
    if (ok) {
        last_saved_ = path;
        status_message_ = "SAVED " + path;
        std::cout << "FaxPage: saved " << path << std::endl;
    } else {
        status_message_ = "CANNOT SAVE PNG";
        std::cerr << "FaxPage: cannot write " << path << std::endl;
    }
    saved_ = true;
}

void FaxPage::update(float delta_time) {
    // Held Left/Right repeats the 100 Hz step so a few kHz of tuning does not
    // need dozens of taps.
    if (held_tune_key_ != APPKEY_NONE) {
        const int hold_ms = input_.getHoldDuration(held_tune_key_);
        if (hold_ms <= 0) {
            held_tune_key_ = APPKEY_NONE;
            tune_repeat_accum_ = 0.0f;
        } else if (hold_ms >= 500) {
            tune_repeat_accum_ += delta_time;
            while (tune_repeat_accum_ >= 0.08f) {
                tune_repeat_accum_ -= 0.08f;
                const int32_t delta =
                    (held_tune_key_ == APPKEY_RIGHT) ? 100 : -100;
                const int64_t next =
                    static_cast<int64_t>(frequency_hz_) + delta;
                if (next > 100000 && next < 30000000) {
                    frequency_hz_ = static_cast<uint32_t>(next);
                    applyTune();
                }
            }
        }
    }

    bool done = false;
    {
        std::lock_guard<std::mutex> lock(decoder_mutex_);
        done = decoder_.state() == wefax::State::Done;
    }
    if (done && !saved_) saveImage();

    static int frame = 0;
    if (++frame < 6) return;
    frame = 0;
    render();
}

void FaxPage::render() {
    std::lock_guard<std::mutex> lock(decoder_mutex_);
    ui_.render(decoder_, frequency_hz_, gain_tenths_, agc_, sdr_ready_,
               status_message_);
    if (help_visible_) ui_.renderHelp();
    fb_.update();
}

bool FaxPage::handleInput(AppKeyCode key) {
    if (key == APPKEY_H) {
        help_visible_ = !help_visible_;
        render();
        return true;
    }
    if (help_visible_) {
        if (key == APPKEY_ESC) {
            help_visible_ = false;
            render();
        }
        return true;
    }

    switch (key) {
        case APPKEY_ENTER: {
            bool stop = false;
            {
                std::lock_guard<std::mutex> lock(decoder_mutex_);
                stop = decoder_.state() == wefax::State::Image;
                if (!stop) {
                    decoder_.startNow();
                    saved_ = false;
                    status_message_ = "MANUAL START";
                }
            }
            if (stop) {
                saveImage();
            }
            render();
            return true;
        }
        case APPKEY_R: {
            std::lock_guard<std::mutex> lock(decoder_mutex_);
            decoder_.reset();
            saved_ = false;
            status_message_.clear();
            render();
            return true;
        }
        case APPKEY_LEFT:
        case APPKEY_RIGHT: {
            const int32_t delta = (key == APPKEY_RIGHT) ? 100 : -100;
            const int64_t next =
                static_cast<int64_t>(frequency_hz_) + delta;
            if (next > 100000 && next < 30000000) {
                frequency_hz_ = static_cast<uint32_t>(next);
                applyTune();
            }
            held_tune_key_ = key;
            tune_repeat_accum_ = 0.0f;
            render();
            return true;
        }
        case APPKEY_PLUS:
        case APPKEY_MINUS: {
            if (agc_) return true;
            gain_tenths_ += (key == APPKEY_PLUS) ? 10 : -10;
            gain_tenths_ = std::clamp(gain_tenths_, 0, 496);
            if (sdr_.isCapturing()) sdr_.setGain(gain_tenths_);
            render();
            return true;
        }
        case APPKEY_1:
        case APPKEY_2:
        case APPKEY_3:
        case APPKEY_4:
        case APPKEY_5:
        case APPKEY_6:
        case APPKEY_7: {
            // XSQ Guangzhou / HLL2 Seoul night and day channels, already
            // shifted 1.9 kHz below the published subcarrier.
            static const uint32_t kPresets[] = {
                4197900,   // XSQ 4199.8
                8410600,   // XSQ 8412.5
                12627400,  // XSQ 12629.3
                16824400,  // XSQ 16826.3
                7431600,   // HLL2 7433.5
                9163100,   // HLL2 9165
                13568100,  // HLL2 13570
            };
            const int index = key - APPKEY_1;
            if (index >= 0 && index < 7) {
                frequency_hz_ = kPresets[index];
                applyTune();
                status_message_ = "PRESET";
            }
            render();
            return true;
        }
        case APPKEY_G:
            agc_ = !agc_;
            if (sdr_.isCapturing()) {
                if (agc_) {
                    sdr_.setAGCMode(true);
                } else {
                    sdr_.setAGCMode(false);
                    sdr_.setGain(gain_tenths_);
                }
            }
            render();
            return true;
        default:
            return false;
    }
}
