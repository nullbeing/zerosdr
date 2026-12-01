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

// Published frequency minus 1.9 kHz (radiofax is USB; the receiver must tune
// below the carrier). XSG and JMH are the reliable stations; XSQ is included
// because it is the one we have decoded here.
constexpr int kWfWidth = 320;
constexpr int kWfHeight = 26;

std::string imagePath(uint32_t frequency_hz) {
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
    // Keep the tuned frequency in the name: a station repeats the same chart
    // on several bands, and the folder fills up quickly during unattended
    // reception.
    std::snprintf(name, sizeof(name),
                  "fax_%.4fMHz_%04d%02d%02d_%02d%02d%02d.png",
                  frequency_hz / 1e6, local.tm_year + 1900, local.tm_mon + 1,
                  local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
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
    strip_ = fax.value("strip", strip_);
    if (frequency_hz_ < 100000u || frequency_hz_ > 30000000u) {
        frequency_hz_ = 16824400;
    }
}

void FaxPage::applyTune() {
    if (!sdr_.isCapturing()) return;
    sdr_.setFrequency(frequency_hz_);
    sdr_.flushBuffer();
    // Drop the old band's traces so the panadapter visibly follows the tune
    // instead of scrolling the previous signal out over the next seconds.
    if (waterfall_.size() == static_cast<size_t>(kWfWidth) * kWfHeight) {
        std::fill(waterfall_.begin(), waterfall_.end(), 0);
        wf_head_ = 0;
    }
    spectrum_.assign(fft_.getFFTSize(), -120.0f);
    spec_accum_ = 0.0f;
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
    std::cout << "FaxPage: SDR rate " << sdr_.getSampleRate()
              << " Hz, freq " << sdr_.getFrequency() << " Hz" << std::endl;
    return true;
}

void FaxPage::onEnter() {
    std::cout << "FaxPage: Entering fax mode" << std::endl;
    loadConfig();
    loadPresets();
    waterfall_.assign(static_cast<size_t>(kWfWidth) * kWfHeight, 0);
    wf_head_ = 0;
    spectrum_.assign(fft_.getFFTSize(), -120.0f);
    list_open_ = false;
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
    // Leaving the page (ESC or Tab) must not throw away a chart the operator
    // has been receiving for ten minutes.
    if (decoder_.height() > 0 && !saved_) saveImage();
    if (saved_ || frequency_hz_ != 16824400u) {
        auto& data = AppConfig::instance().data();
        if (!data.contains("fax") || !data["fax"].is_object()) {
            data["fax"] = nlohmann::json::object();
        }
        data["fax"]["frequency"] = frequency_hz_;
        data["fax"]["gain"] = gain_tenths_ / 10.0;
        data["fax"]["agc"] = agc_;
        data["fax"]["strip"] = strip_;
        savePresets();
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
    // SDRController::getLatestSamples() counts *bytes* of interleaved IQ,
    // while Decoder::processIQ() counts complex samples. Asking for 57600
    // bytes but then handing 57600 complex samples to the decoder read past
    // the buffer and produced a 100 ms garbage gap in every line.
    const size_t chunk_complex = kFaxSampleRate / 5;  // ~200 ms
    const size_t chunk_bytes = chunk_complex * 2;
    iq_samples_.reserve(chunk_bytes);

    bool logged = false;
    // Debug aid: FAX_DUMP_IQ=<path> writes the exact byte stream the page
    // hands to the decoder, so it can be replayed through the offline
    // harness and compared with the on-screen result.
    const char* dump_path = getenv("FAX_DUMP_IQ");
    FILE* dump = dump_path ? fopen(dump_path, "wb") : nullptr;
    size_t dumped = 0;

    while (running_.load()) {
        if (!sdr_.getLatestSamples(iq_samples_, chunk_bytes)) {
            usleep(2000);
            continue;
        }
        if (dump && dumped < 40u * 1024u * 1024u) {
            size_t n = std::min(iq_samples_.size(), 40u * 1024u * 1024u - dumped);
            if (fwrite(iq_samples_.data(), 1, n, dump) == n) dumped += n;
        }
        {
            std::lock_guard<std::mutex> lock(decoder_mutex_);
            // Feed the raw IQ: the decoder mixes the 1900 Hz subcarrier and
            // discriminates it itself, so the audio AGC/resampler cannot
            // smear the fax phase.
            decoder_.processIQ(iq_samples_.data(),
                               iq_samples_.size() / 2, kFaxSampleRate);
        }
    }
    if (dump) {
        fclose(dump);
        std::cout << "FaxPage: dumped " << dumped << " bytes to "
                  << dump_path << std::endl;
    }
}

void FaxPage::saveImage() {
    std::lock_guard<std::mutex> lock(decoder_mutex_);
    if (decoder_.height() <= 0) return;
    const std::string path = imagePath(frequency_hz_);
    const int src_w = decoder_.width();
    const int src_h = decoder_.height();
    const uint8_t* src = decoder_.pixels();
    auto src_at = [&](int y, int x) -> uint8_t {
        const int col = ((x + phase_) % src_w + src_w) % src_w;
        return src[static_cast<size_t>(y) * src_w + col];
    };
    bool ok = false;
    if (rotate_) {
        // Same quarter turn as the on-screen view, so the saved file opens
        // the right way up.
        std::vector<uint8_t> turned(static_cast<size_t>(src_w) * src_h);
        for (int y = 0; y < src_w; ++y) {
            for (int x = 0; x < src_h; ++x) {
                turned[static_cast<size_t>(y) * src_h + x] =
                    src_at(x, (src_w - 1 - y + src_w) % src_w);
            }
        }
        ok = stbi_write_png(path.c_str(), src_h, src_w, 1, turned.data(),
                            src_h) != 0;
    } else if (phase_ % src_w == 0) {
        ok = stbi_write_png(path.c_str(), src_w, src_h, 1, src, src_w) != 0;
    } else {
        std::vector<uint8_t> shifted(static_cast<size_t>(src_w) * src_h);
        for (int y = 0; y < src_h; ++y)
            for (int x = 0; x < src_w; ++x)
                shifted[static_cast<size_t>(y) * src_w + x] = src_at(y, x);
        ok = stbi_write_png(path.c_str(), src_w, src_h, 1, shifted.data(),
                            src_w) != 0;
    }
    if (ok) {
        last_saved_ = path;
        // Short banner for the screen; the log keeps the full path.
        status_message_ = "SAVED " +
            std::filesystem::path(path).filename().string();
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

    updateSpectrum(delta_time);

    // A chart that is already on the air never sends another 300 Hz start
    // tone, so waiting can look like a dead page. Tell the operator to join.
    {
        std::lock_guard<std::mutex> lock(decoder_mutex_);
        const bool idle = decoder_.state() == wefax::State::Idle;
        const float vid = decoder_.video();
        const bool active = idle && decoder_.subcarrier() > 0.20f &&
                            vid > 0.15f && vid < 0.85f;
        if (active) join_hint_ += delta_time; else join_hint_ = 0.0f;
        if (join_hint_ > 2.0f && status_message_.empty()) {
            status_message_ = "FAX ON AIR - ENTER";
        } else if (join_hint_ <= 2.0f &&
                   status_message_ == "FAX ON AIR - ENTER") {
            status_message_.clear();
        }
    }

    bool done = false;
    {
        std::lock_guard<std::mutex> lock(decoder_mutex_);
        const wefax::State st = decoder_.state();
        done = st == wefax::State::Done;
        // The station started the next chart: the previous one was saved when
        // it finished, so reset the per-chart state here.
        if (st == wefax::State::StartTone &&
            (saved_ || auto_phase_done_ || phase_ != 0)) {
            saved_ = false;
            phase_ = 0;
            auto_phase_done_ = false;
            status_message_ = "AUTO START";
        }
    }
    if (done && !saved_) saveImage();
    // The chart is on disk, so drop back to WAIT after a few seconds and keep
    // listening: the next 300 Hz start tone then opens the next chart with no
    // key press (continuous unattended reception).
    if (done && saved_) {
        done_hold_ += delta_time;
        if (done_hold_ >= 4.0f) {
            done_hold_ = 0.0f;
            restartDecode("WAIT FOR NEXT CHART");
        }
    } else if (!done) {
        done_hold_ = 0.0f;
    }
    // The margin bar is not always in the first lines of a chart, so keep
    // trying every couple of seconds until it is found (or Up/Down / A
    // override it).
    if (!auto_phase_done_) {
        auto_phase_accum_ += delta_time;
        if (decoder_.height() >= 120 && auto_phase_accum_ >= 2.0f) {
            auto_phase_accum_ = 0.0f;
            if (autoPhase()) auto_phase_done_ = true;
        }
    }
    if (phase_hint_ticks_ > 0) --phase_hint_ticks_;

    static int frame = 0;
    if (++frame < 6) return;
    frame = 0;
    render();
}

void FaxPage::render() {
    std::lock_guard<std::mutex> lock(decoder_mutex_);
    FaxView view{decoder_};
    view.frequency_hz = frequency_hz_;
    view.gain_tenths = gain_tenths_;
    view.agc = agc_;
    view.receiving = sdr_ready_ && sdr_.isCapturing();
    view.message = status_message_;
    view.station = stationName();
    view.rotate = rotate_;
    view.phase = phase_;
    view.strip = strip_;
    view.spectrum = spectrum_.data();
    view.spectrum_bins = static_cast<int>(spectrum_.size());
    view.spec_min_db = spec_min_db_;
    view.spec_max_db = spec_max_db_;
    view.snr_db = snr_db_;
    view.carrier_off_hz = carrier_off_hz_;
    view.sample_rate = kFaxSampleRate;
    view.span_hz = 16000.0;
    view.waterfall = waterfall_.data();
    view.wf_width = kWfWidth;
    view.wf_height = kWfHeight;
    view.wf_head = wf_head_;
    view.list_open = list_open_;
    view.presets = &presets_;
    view.list_cursor = list_cursor_;
    ui_.render(view);
    if (help_visible_) ui_.renderHelp();
    fb_.update();
}
const char* FaxPage::backTarget() {
    if (!back_armed_) return nullptr;
    back_armed_ = false;
    return "SDR";
}

// Retuning invalidates the chart on screen, so presets drop back to WAIT.
void FaxPage::restartDecode(const char* message) {
    {
        std::lock_guard<std::mutex> lock(decoder_mutex_);
        decoder_.reset();
        saved_ = false;
    }
    phase_ = 0;
    auto_phase_done_ = false;
    status_message_ = message ? message : "";
}

// Align the wrap point with the chart's frame so the picture is not split.
bool FaxPage::autoPhase() {
    std::lock_guard<std::mutex> lock(decoder_mutex_);
    const int h = decoder_.height();
    const int w = decoder_.width();
    if (h < 6 || w <= 0) return false;
    const uint8_t* px = decoder_.pixels();
    std::vector<int> dark(static_cast<size_t>(w), 0);
    std::vector<int> bright(static_cast<size_t>(w), 0);
    int rows = 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = px + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            if (row[x] < 110) ++dark[x];
            if (row[x] > 170) ++bright[x];
        }
        ++rows;
    }
    if (rows == 0) return false;

    // The chart's frame shows up as a column that is dark in most lines.
    const int dark_needed = (rows * 3) / 5;  // 60 % of the received lines
    int best_len = 0, best_start = -1;
    for (int x = 0; x < w;) {
        if (dark[x] < dark_needed) { ++x; continue; }
        int end = x;
        while (end < w && dark[end] >= dark_needed) ++end;
        if (end - x > best_len) { best_len = end - x; best_start = x; }
        x = end;
    }
    if (best_len < 10 || best_start < 0) return false;
    phase_ = best_start;

    // Snap to a paper column so the cut never goes through text.
    const int paper = (rows * 98) / 100;
    int best_cut = -1;
    int best_dist = w + 1;
    for (int x = 0; x < w;) {
        if (bright[x] < paper) { ++x; continue; }
        int end = x;
        while (end < w && bright[end] >= paper) ++end;
        if (end - x >= 2) {
            const int cut = (x + end) / 2;
            int d = std::abs(cut - phase_);
            d = std::min(d, w - d);
            if (d < best_dist) { best_dist = d; best_cut = cut; }
        }
        x = end;
    }
    if (best_cut >= 0 && best_dist <= 40) phase_ = best_cut;
    std::cout << "FaxPage: auto phase " << phase_ << " (margin "
              << best_start << ", paper gap " << best_dist << ")" << std::endl;
    return true;
}

void FaxPage::loadPresets() {
    presets_.clear();
    auto& data = AppConfig::instance().data();
    if (data.contains("fax") && data["fax"].contains("presets") &&
        data["fax"]["presets"].is_array()) {
        for (const auto& e : data["fax"]["presets"]) {
            FaxPreset p;
            p.name = e.value("name", std::string("?"));
            p.hz = e.value("hz", 0u);
            p.custom = e.value("custom", false);
            if (p.hz > 100000u && p.hz < 30000000u) presets_.push_back(p);
        }
    }
    if (presets_.empty()) {
        presets_ = {
            {"XSG", 4170100, false},  {"XSG", 8300100, false},
            {"XSG", 12380100, false}, {"XSG", 16557100, false},
            {"JMH", 3620600, false},  {"JMH", 7793100, false},
            {"JMH", 13986600, false}, {"XSQ", 16824400, false},
            {"HLL2", 13568100, false},{"XSQ", 4197900, false},
            {"XSQ", 12627400, false}, {"XSQ", 8410600, false},
        };
    }
}

void FaxPage::savePresets() {
    auto& data = AppConfig::instance().data();
    if (!data.contains("fax") || !data["fax"].is_object()) {
        data["fax"] = nlohmann::json::object();
    }
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& p : presets_) {
        arr.push_back({{"name", p.name}, {"hz", p.hz}, {"custom", p.custom}});
    }
    data["fax"]["presets"] = arr;
}

int FaxPage::indexOfFrequency(uint32_t hz) const {
    for (size_t i = 0; i < presets_.size(); ++i) {
        if (presets_[i].hz == hz) return static_cast<int>(i);
    }
    return -1;
}

std::string FaxPage::stationName() const {
    const int i = indexOfFrequency(frequency_hz_);
    return i < 0 ? std::string() : presets_[i].name;
}

void FaxPage::tuneTo(uint32_t hz, const std::string& name) {
    frequency_hz_ = hz;
    const int i = indexOfFrequency(hz);
    if (i >= 0) preset_index_ = i;
    applyTune();
    char message[32];
    std::snprintf(message, sizeof(message), "%s %.4f", name.c_str(), hz / 1e6);
    restartDecode(message);
    std::cout << "FaxPage: tuned to " << hz << " Hz (" << name << ")"
              << std::endl;
}

// Narrow-band panadapter: a 4096 point FFT over +-8 kHz around the carrier.
void FaxPage::updateSpectrum(float delta_time) {
    if (!sdr_.isCapturing()) return;
    spec_accum_ += delta_time;
    if (spec_accum_ < 0.10f) return;
    spec_accum_ = 0.0f;
    if (!sdr_.getLatestSamplesSnapshot(spec_iq_, 8192)) return;
    fft_.process(spec_iq_, spectrum_);
    if (spectrum_.size() < 16) return;
    std::rotate(spectrum_.begin(), spectrum_.begin() + spectrum_.size() / 2,
                spectrum_.end());

    std::vector<float> sorted(spectrum_);
    const size_t mid = sorted.size() / 2;
    std::nth_element(sorted.begin(), sorted.begin() + mid, sorted.end());
    const float floor_db = sorted[mid];
    spec_min_db_ = floor_db + 4.0f;
    spec_max_db_ = floor_db + 44.0f;

    // SNR of the fax channel: strongest tone between 400 and 3400 Hz above
    // the carrier, referenced to the band noise floor. The offset tells how
    // far the station is from our 1900 Hz assumption.
    const int bins = static_cast<int>(spectrum_.size());
    int peak_bin = -1;
    float peak_db = -999.0f;
    for (int i = 1; i < bins - 1; ++i) {
        const double hz = (i - bins / 2.0) * kFaxSampleRate / bins;
        if (hz > 400.0 && hz < 3400.0 && spectrum_[i] > peak_db) {
            peak_db = spectrum_[i];
            peak_bin = i;
        }
    }
    if (peak_bin >= 0) {
        snr_db_ = peak_db - floor_db;
        const double hz = (peak_bin - bins / 2.0) * kFaxSampleRate / bins;
        carrier_off_hz_ = static_cast<float>(hz - 1900.0);
    }

    if (waterfall_.size() == static_cast<size_t>(kWfWidth) * kWfHeight) {
        uint8_t* row = waterfall_.data() +
                       static_cast<size_t>(wf_head_) * kWfWidth;
        const int bins = static_cast<int>(spectrum_.size());
        for (int x = 0; x < kWfWidth; ++x) {
            const double hz = ((x + 0.5) / kWfWidth - 0.5) * 16000.0;
            int bin = bins / 2 + static_cast<int>(hz / kFaxSampleRate * bins);
            bin = std::clamp(bin, 1, bins - 2);
            const float db = std::max(spectrum_[bin - 1],
                                      std::max(spectrum_[bin],
                                               spectrum_[bin + 1]));
            float t = (db - spec_min_db_) / 40.0f;
            row[x] = static_cast<uint8_t>(std::clamp(t, 0.0f, 1.0f) * 255.0f);
        }
        wf_head_ = (wf_head_ + 1) % kWfHeight;
    }
}

bool FaxPage::handleInput(AppKeyCode key) {
    // The preset list is modal: it owns the arrows and ENTER.
    if (list_open_) {
        if (key == APPKEY_ESC) {
            list_open_ = false;
            render();
            return true;
        }
        if (!presets_.empty()) {
            if (key == APPKEY_UP) {
                list_cursor_ = (list_cursor_ + static_cast<int>(presets_.size()) - 1) %
                               static_cast<int>(presets_.size());
            } else if (key == APPKEY_DOWN) {
                list_cursor_ = (list_cursor_ + 1) % static_cast<int>(presets_.size());
            } else if (key == APPKEY_ENTER) {
                const FaxPreset& p = presets_[list_cursor_];
                tuneTo(p.hz, p.name);
                list_open_ = false;
            } else if (key == APPKEY_D) {
                if (presets_[list_cursor_].custom) {
                    presets_.erase(presets_.begin() + list_cursor_);
                    if (list_cursor_ >= static_cast<int>(presets_.size())) {
                        list_cursor_ = std::max(0, static_cast<int>(presets_.size()) - 1);
                    }
                    savePresets();
                }
            }
        }
        render();
        return true;
    }

    if (key == APPKEY_ESC) {
        if (help_visible_) {
            help_visible_ = false;
            render();
            return true;
        }
        back_armed_ = true;
        return true;
    }
    if (key == APPKEY_L) {
        loadPresets();
        list_open_ = true;
        list_cursor_ = std::max(0, indexOfFrequency(frequency_hz_));
        render();
        return true;
    }
    if (key == APPKEY_U) {
        if (indexOfFrequency(frequency_hz_) < 0 && presets_.size() < 40) {
            char name[16];
            std::snprintf(name, sizeof(name), "C%d",
                          static_cast<int>(presets_.size()));
            presets_.push_back({name, frequency_hz_, true});
            savePresets();
            status_message_ = "ADDED TO PRESETS";
            std::cout << "FaxPage: custom preset " << name << " "
                      << frequency_hz_ << " Hz" << std::endl;
        } else {
            status_message_ = "ALREADY IN PRESETS";
        }
        render();
        return true;
    }
    if (key == APPKEY_H) {
        help_visible_ = !help_visible_;
        render();
        return true;
    }
    if (key == APPKEY_A) {
        if (autoPhase()) auto_phase_done_ = true;
        render();
        return true;
    }
    if (key == APPKEY_I || key == APPKEY_M) {
        rotate_ = !rotate_;
        render();
        return true;
    }
    if (key == APPKEY_ZOOM) {  // Shift+Z toggles the panadapter strip
        strip_ = !strip_;
        render();
        return true;
    }
    if (help_visible_) return true;

    switch (key) {
        case APPKEY_ENTER: {
            bool stop = false;
            {
                std::lock_guard<std::mutex> lock(decoder_mutex_);
                stop = decoder_.state() == wefax::State::Image;
                if (!stop) {
                    decoder_.startNow();
                    saved_ = false;
                    phase_ = 0;
                    auto_phase_done_ = false;
                    status_message_ = "MANUAL START";
                }
            }
            if (stop) saveImage();
            render();
            return true;
        }
        case APPKEY_UP:
        case APPKEY_DOWN: {
            const int w = decoder_.width();
            if (w > 0) {
                phase_ += (key == APPKEY_UP) ? 10 : -10;
                phase_ = ((phase_ % w) + w) % w;
                auto_phase_done_ = true;
                char message[32];
                std::snprintf(message, sizeof(message), "PHASE %d", phase_);
                status_message_ = message;
                phase_hint_ticks_ = 40;
            }
            render();
            return true;
        }
        case APPKEY_S:
            saveImage();
            render();
            return true;
        case APPKEY_R: {
            {
                std::lock_guard<std::mutex> lock(decoder_mutex_);
                decoder_.reset();
                saved_ = false;
                status_message_.clear();
            }
            render();
            return true;
        }
        case APPKEY_LEFT:
        case APPKEY_RIGHT: {
            const int32_t delta = (key == APPKEY_RIGHT) ? 100 : -100;
            const int64_t next = static_cast<int64_t>(frequency_hz_) + delta;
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
        case APPKEY_0:
        case APPKEY_1:
        case APPKEY_2:
        case APPKEY_3:
        case APPKEY_4:
        case APPKEY_5:
        case APPKEY_6:
        case APPKEY_7:
        case APPKEY_8:
        case APPKEY_9: {
            const int index = (key == APPKEY_0) ? 9 : (key - APPKEY_1);
            if (index < static_cast<int>(presets_.size())) {
                const FaxPreset& p = presets_[index];
                tuneTo(p.hz, p.name);
            }
            render();
            return true;
        }
        case APPKEY_P:
            if (!presets_.empty()) {
                preset_index_ = (preset_index_ + 1) %
                                static_cast<int>(presets_.size());
                const FaxPreset& p = presets_[preset_index_];
                tuneTo(p.hz, p.name);
            }
            render();
            return true;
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
