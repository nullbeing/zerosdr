// Copyright 2026 zeroSDR contributors
#include "pages/sat_page.h"

#include "ui/ui_theme.h"

#include "app_config.h"
#include "font.h"
#include "sat/frequencies.h"
#include "system_volume.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <unistd.h>

#include "stb_image.h"

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kLightSpeed = 299792458.0;
constexpr uint32_t kTrackSampleRate = 1024000;
constexpr int kStatusH = 20;
constexpr int kHeaderY = 20;
constexpr int kHeaderH = 18;
constexpr int kListY = 38;
constexpr int kListH = 114;
constexpr int kStatsY = 152;
constexpr int kStatsH = 18;
constexpr int kRowHeight = 19;
constexpr int kRows = 6;
constexpr int kPlotCx = 74;
constexpr int kPlotCy = 95;
constexpr int kPlotRadius = 62;

const char* compass(double az) {
    static const char* const names[] = {"N",  "NNE", "NE", "ENE", "E",  "ESE",
                                        "SE", "SSE", "S",  "SSW", "SW", "WSW",
                                        "W",  "WNW", "NW", "NNW"};
    int index = static_cast<int>(std::lround(az / 22.5)) % 16;
    if (index < 0) index += 16;
    return names[index];
}

void formatClock(double unix_time, char* buffer, size_t size) {
    const time_t t = static_cast<time_t>(unix_time);
    struct tm utc {};
    gmtime_r(&t, &utc);
    std::snprintf(buffer, size, "%02d:%02d", utc.tm_hour, utc.tm_min);
}

void formatIn(double seconds, char* buffer, size_t size) {
    if (seconds < 0) seconds = 0;
    const int total = static_cast<int>(seconds);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    if (h > 0) std::snprintf(buffer, size, "%dh%02dm", h, m);
    else if (m > 0) std::snprintf(buffer, size, "%dm%02ds", m, total % 60);
    else std::snprintf(buffer, size, "%ds", total % 60);
}

// "145.80012 MHz" without trailing zeros.
void formatMhz(uint32_t hz, char* buffer, size_t size) {
    std::snprintf(buffer, size, "%u.%06u", hz / 1000000u, hz % 1000000u);
    char* dot = std::strchr(buffer, '.');
    if (dot != nullptr) {
        char* end = buffer + std::strlen(buffer) - 1;
        while (end > dot && *end == '0') *--end = '\0';
        if (end == dot) *++end = '\0';
    }
}

// Heat palette for the LRPT waterfall: black -> blue -> cyan -> yellow -> red.
uint16_t heatColor(float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    static const float stops[5][3] = {
        {0.0f, 0.0f, 40.0f}, {0.0f, 60.0f, 255.0f}, {0.0f, 255.0f, 255.0f},
        {255.0f, 255.0f, 0.0f}, {255.0f, 40.0f, 0.0f},
    };
    const float p = t * 4.0f;
    const int i = std::min(3, static_cast<int>(p));
    const float f = p - i;
    const int r = static_cast<int>(stops[i][0] +
                                   (stops[i + 1][0] - stops[i][0]) * f);
    const int g = static_cast<int>(stops[i][1] +
                                   (stops[i + 1][1] - stops[i][1]) * f);
    const int b = static_cast<int>(stops[i][2] +
                                   (stops[i + 1][2] - stops[i][2]) * f);
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Azimuth/elevation in degrees -> pixel on the polar plot. `rotation` is the
// compass heading placed at the top (0 = north up).
void skyPoint(double az, double el, double rotation, int& x, int& y) {
    el = std::max(0.0, std::min(90.0, el));
    const double r = kPlotRadius * (90.0 - el) / 90.0;
    const double rad = (az - rotation) * kPi / 180.0;
    x = kPlotCx + static_cast<int>(std::lround(std::sin(rad) * r));
    y = kPlotCy - static_cast<int>(std::lround(std::cos(rad) * r));
}

}  // namespace

SatPage::SatPage(Framebuffer& fb, SDRController& sdr, AudioOutput& audio,
                 ImuCompass& imu)
    : fb_(fb), sdr_(sdr), audio_(audio), imu_(imu),
      demod_(kTrackSampleRate) {}

bool SatPage::init() { return true; }

void SatPage::cleanup() { stopTracking(); }

void SatPage::loadConfig() {
    const auto& data = AppConfig::instance().data();
    const auto adsb = data.find("adsb");
    if (adsb != data.end() && adsb->is_object()) {
        latitude_ = adsb->value("observer_latitude", latitude_);
        longitude_ = adsb->value("observer_longitude", longitude_);
    }
    const auto imu = data.find("imu");
    if (imu != data.end() && imu->is_object()) {
        compass_enabled_ = imu->value("enabled", true);
        imu_.setOffsetDeg(imu->value("offset_deg", 0.0f));
        imu_.setInvert(imu->value("invert", false));
    }
    const auto radar = data.find("radar");
    if (radar != data.end() && radar->is_object()) {
        radar_red_ = radar->value("theme", "green") == "red";
    }
    loadSatConfig();
}

void SatPage::loadSatConfig() {
    const auto& data = AppConfig::instance().data();
    const auto sat = data.find("sat");
    if (sat == data.end() || !sat->is_object()) return;
    doppler_ = sat->value("doppler", doppler_);
    demod_mode_ = sat->value("mode", demod_mode_);
    agc_ = sat->value("agc", agc_);
    gain_tenths_ = sat->value("gain_tenths", gain_tenths_);
    audio_agc_ = sat->value("audio_agc", audio_agc_);
    sky_heading_up_ = sat->value("heading_up", sky_heading_up_);
    lrpt_keep_iq_ = sat->value("lrpt_keep_iq", lrpt_keep_iq_);
    demod_mode_ = std::max(0, std::min(2, demod_mode_));
}

void SatPage::saveSatConfig() {
    auto& data = AppConfig::instance().data();
    auto& sat = data["sat"];
    sat["doppler"] = doppler_;
    sat["mode"] = demod_mode_;
    sat["agc"] = agc_;
    sat["gain_tenths"] = gain_tenths_;
    sat["audio_agc"] = audio_agc_;
    sat["heading_up"] = sky_heading_up_;
    sat["lrpt_keep_iq"] = lrpt_keep_iq_;
    if (nominal_hz_ > 0 && selected_ >= 0 &&
        selected_ < static_cast<int>(catalog_.satellites.size())) {
        sat["frequencies"][std::to_string(catalog_.satellites[(size_t)selected_].norad())] =
            nominal_hz_;
    }
    AppConfig::instance().save();
}

bool SatPage::savedFrequency(uint32_t& hz) const {
    if (selected_ < 0 || selected_ >= static_cast<int>(catalog_.satellites.size())) {
        return false;
    }
    const auto& data = AppConfig::instance().data();
    const auto sat = data.find("sat");
    if (sat == data.end() || !sat->is_object()) return false;
    const auto frequencies = sat->find("frequencies");
    if (frequencies == sat->end() || !frequencies->is_object()) return false;
    const auto entry = frequencies->find(
        std::to_string(catalog_.satellites[(size_t)selected_].norad()));
    if (entry == frequencies->end() || !entry->is_number()) return false;
    const long long value = entry->get<long long>();
    if (value < 20000000LL || value > 1800000000LL) return false;
    hz = static_cast<uint32_t>(value);
    return true;
}

void SatPage::onEnter() {
    loadConfig();
    status_.clear();
    view_ = View::List;
    help_ = false;
    freq_editing_ = false;
    freq_input_.clear();
    selected_ = 0;
    first_ = 0;
    refresh(false);
    if (!weather_loaded_ || tle_age_days_ < 0.0 || tle_age_days_ > 1.0) {
        startFetch();
    }
    if (compass_enabled_ && !imu_.available()) imu_.open();
    render();
}

void SatPage::onExit() {
    stopTracking();
    lrpt_waiting_ = false;
    freq_editing_ = false;
    freq_input_.clear();
}

void SatPage::refresh(bool allow_fetch) {
    int keep_norad = -1;
    if (selected_ >= 0 &&
        selected_ < static_cast<int>(catalog_.satellites.size())) {
        keep_norad = catalog_.satellites[(size_t)selected_].norad();
    }
    sat::Catalog amateur;
    sat::Catalog weather;
    std::string error;
    std::string weather_error;
    const bool ok_amateur =
        sat::loadCatalog("amateur", allow_fetch, amateur, error);
    const bool ok_weather =
        sat::loadCatalog("weather", allow_fetch, weather, weather_error);
    weather_loaded_ = ok_weather;
    if (!ok_amateur && !ok_weather) {
        status_ = error;
        passes_.clear();
        has_pass_.clear();
        sunlit_.clear();
        return;
    }

    catalog_ = sat::Catalog{};
    catalog_.satellites = std::move(amateur.satellites);
    for (auto& satellite : weather.satellites) {
        bool duplicate = false;
        for (const auto& known : catalog_.satellites) {
            if (known.norad() == satellite.norad()) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) catalog_.satellites.push_back(std::move(satellite));
    }
    catalog_.updated_unix = (ok_amateur && ok_weather)
        ? std::min(amateur.updated_unix, weather.updated_unix)
        : (ok_amateur ? amateur.updated_unix : weather.updated_unix);
    catalog_.fetched = amateur.fetched || weather.fetched;
    std::cout << "SatPage: " << catalog_.satellites.size()
              << " satellites (amateur + weather)" << std::endl;

    if (catalog_.fetched) {
        status_ = "TLE UPDATED";
        status_until_ = std::time(nullptr) + 5.0;
    } else if (!ok_weather) {
        status_ = "weather TLE missing";
        status_until_ = std::time(nullptr) + 6.0;
    }
    tle_age_days_ = -1.0;
    if (catalog_.updated_unix > 0) {
        tle_age_days_ = (std::time(nullptr) - catalog_.updated_unix) / 86400.0;
    }
    predictAll(keep_norad);
}

void SatPage::startFetch() {
    if (!fetch_state_) fetch_state_ = std::make_shared<std::atomic<int>>(0);
    int expected = 0;
    if (!fetch_state_->compare_exchange_strong(expected, 1)) return;
    status_ = "updating...";
    status_until_ = 0.0;
    auto state = fetch_state_;
    std::thread([state]() {
        const bool amateur = sat::updateCatalog("amateur");
        const bool weather = sat::updateCatalog("weather");
        state->store((amateur || weather) ? 2 : 3);
    }).detach();
}

void SatPage::predictAll(int keep_norad) {
    const double now = static_cast<double>(std::time(nullptr));
    const size_t count = catalog_.satellites.size();
    const int selected_norad = keep_norad;
    passes_.assign(count, sat::Pass{});
    has_pass_.assign(count, 0);
    sunlit_.assign(count, 0);
    for (size_t i = 0; i < count; ++i) {
        has_pass_[i] = sat::nextPass(catalog_.satellites[i], latitude_, longitude_,
                                     now, 24.0, 10.0, passes_[i])
                           ? 1
                           : 0;
        if (has_pass_[i]) {
            sunlit_[i] =
                catalog_.satellites[i].sunlit(passes_[i].tca) ? 1 : 0;
        }
    }
    // Sort: passes soonest first, satellites without a pass at the end.
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (has_pass_[a] != has_pass_[b]) return has_pass_[a] != 0;
        if (!has_pass_[a]) return false;
        return passes_[a].aos < passes_[b].aos;
    });
    std::vector<sat::Satellite> sats;
    sats.reserve(count);
    std::vector<sat::Pass> sorted_passes(count);
    std::vector<char> sorted_has(count);
    std::vector<char> sorted_sunlit(count);
    for (size_t i = 0; i < count; ++i) {
        sats.push_back(catalog_.satellites[order[i]]);
        sorted_passes[i] = passes_[order[i]];
        sorted_has[i] = has_pass_[order[i]];
        sorted_sunlit[i] = sunlit_[order[i]];
    }
    catalog_.satellites = std::move(sats);
    passes_ = std::move(sorted_passes);
    has_pass_ = std::move(sorted_has);
    sunlit_ = std::move(sorted_sunlit);
    // The list is re-sorted by the next AOS; keep the cursor (and the tracked
    // satellite) on the same NORAD id instead of the same row number.
    selected_ = 0;
    if (selected_norad >= 0) {
        for (size_t i = 0; i < catalog_.satellites.size(); ++i) {
            if (catalog_.satellites[i].norad() == selected_norad) {
                selected_ = static_cast<int>(i);
                break;
            }
        }
    }
    last_predict_ = now;
}

void SatPage::setNominalFrequency(uint32_t hz) {
    nominal_hz_ = hz;
    saveSatConfig();
}

const char* SatPage::demodName() const {
    if (lrpt_mode_) return "LRPT";
    switch (demod_mode_) {
        case 1: return "USB";
        case 2: return "AM";
        default: return "NFM";
    }
}

void SatPage::applyDemodSettings() {
    std::lock_guard<std::mutex> lock(demod_mutex_);
    demod_.setMode(demod_mode_ == 1 ? AudioDemodulator::MODE_USB
                                    : (demod_mode_ == 2 ? AudioDemodulator::MODE_AM
                                                        : AudioDemodulator::MODE_NFM));
    demod_.setDemodBandwidth(demod_mode_ == 1 ? 2700u
                                              : (demod_mode_ == 2 ? 10000u : 12500u));
    demod_.setDeemphasis(demod_mode_ == 0);
    demod_.setAudioAGC(audio_agc_);
    demod_.setVolume(volume_);
    demod_.setSquelch(0.0f);
}

uint32_t SatPage::dopplerFrequency(double unix_time) const {
    if (nominal_hz_ == 0) return 0;
    if (selected_ < 0 || selected_ >= static_cast<int>(catalog_.satellites.size())) {
        return nominal_hz_;
    }
    double az = 0.0, el = 0.0, range0 = 0.0, range1 = 0.0;
    const auto& sat = catalog_.satellites[(size_t)selected_];
    double az1 = 0.0, el1 = 0.0;
    if (!sat.lookAngles(unix_time, latitude_, longitude_, az, el, range0) ||
        !sat.lookAngles(unix_time + 2.0, latitude_, longitude_, az1, el1,
                        range1)) {
        return nominal_hz_;
    }
    const double rate_km_s = (range1 - range0) / 2.0;  // + = receding
    const double shifted =
        static_cast<double>(nominal_hz_) *
        (1.0 - rate_km_s * 1000.0 / kLightSpeed);
    if (!(shifted > 1000000.0)) return nominal_hz_;
    return static_cast<uint32_t>(std::llround(shifted));
}

void SatPage::startTracking() {
    if (tracking_) return;
    if (catalog_.satellites.empty()) return;
    track_error_.clear();

    const std::string sat_name =
        catalog_.satellites[(size_t)selected_].name();
    lrpt_mode_ = sat::isLrptBird(sat_name);
    // A decode from a previous pass may still be running; its files are in
    // the old directory, so detach it from this session's state.
    lrpt_decoding_ = false;
    lrpt_decode_state_.reset();

    uint32_t hz = 0;
    if (!savedFrequency(hz)) {
        sat::Downlink downlink;
        if (!sat::lookupDownlink(sat_name, downlink)) {
            freq_editing_ = true;
            start_after_edit_ = true;
            freq_input_.clear();
            track_error_ = "NO DOWNLINK";
            view_ = View::Track;
            return;
        }
        hz = downlink.hz;
        demod_mode_ = downlink.mode;
        nominal_hz_ = hz;
        saveSatConfig();  // remember the table value for this satellite
    }
    nominal_hz_ = hz;

    // LRPT: open a live preview (spectrum/waterfall) right away, but start
    // writing the IQ file only 20 s before AOS; a pass already over is
    // refused.
    lrpt_waiting_ = false;
    if (lrpt_mode_ && has_pass_[selected_]) {
        const sat::Pass& pass = passes_[selected_];
        const double now = static_cast<double>(std::time(nullptr));
        if (now > pass.los + 30.0) {
            track_error_ = "PASS OVER";
            view_ = View::Track;
            return;
        }
        if (now < pass.aos - 20.0) {
            lrpt_waiting_ = true;
            lrpt_wait_until_ = pass.aos - 20.0;
        }
    }

    // Take the dongle from the SDR page or readsb and open our own capture.
    if (sdr_.isCapturing()) sdr_.stopCapture();
    sdr_.close();
    std::system("pkill -9 readsb 2>/dev/null");
    usleep(400000);

    if (!sdr_.init(0)) {
        track_error_ = "RTL-SDR NOT AVAILABLE";
        view_ = View::Track;
        return;
    }
    const uint32_t capture_rate = lrpt_mode_ ? 288000u : kTrackSampleRate;
    sdr_.setSampleRate(capture_rate);
    applied_hz_ = dopplerFrequency(static_cast<double>(std::time(nullptr)));
    if (applied_hz_ == 0) applied_hz_ = nominal_hz_;
    sdr_.setFrequency(applied_hz_);
    sdr_.setAGCMode(agc_);
    if (!agc_) sdr_.setGain(gain_tenths_);

    if (!sdr_.startCapture()) {
        track_error_ = "CANNOT START CAPTURE";
        sdr_.close();
        view_ = View::Track;
        return;
    }
    sdr_.flushBuffer();

    if (lrpt_mode_) {
        audio_ok_ = false;
        if (!lrpt_waiting_ && !openLrptFile()) {
            track_error_ = "CANNOT CREATE IQ FILE";
            sdr_.stopCapture();
            sdr_.close();
            view_ = View::Track;
            return;
        }
        if (lrpt_waiting_) {
            std::cout << "SatPage: LRPT preview until AOS" << std::endl;
        }
    } else {
        // Re-open the PCM so a stream left idle by the SDR page starts clean.
        audio_ok_ = true;
        if (audio_.isOpen()) audio_.close(false);
        if (!audio_.init("default", 48000, 1)) audio_ok_ = false;
        const int percent = systemVolumeRefresh();
        if (percent >= 0) volume_ = static_cast<float>(percent) / 100.0f;

        demod_.setSampleRate(kTrackSampleRate);
        applyDemodSettings();
    }
    audio_muted_.store(false);
    level_db_.store(-999);

    track_running_.store(true);
    track_thread_ = std::thread(&SatPage::trackAudioLoop, this);
    tracking_ = true;
    view_ = View::Track;
    last_doppler_ = static_cast<double>(std::time(nullptr));
    std::cout << "SatPage: tracking " << sat_name << " at "
              << nominal_hz_ / 1000 << " kHz (" << demodName() << ")"
              << std::endl;
}
void SatPage::stopTracking(bool decode) {
    if (!track_running_.exchange(false)) {
        tracking_ = false;
        return;
    }
    if (track_thread_.joinable()) track_thread_.join();
    if (lrpt_mode_) {
        if (lrpt_file_.is_open()) lrpt_file_.close();
        std::error_code size_ec;
        const uintmax_t real_bytes =
            lrpt_path_.empty()
                ? 0
                : std::filesystem::file_size(lrpt_path_, size_ec);
        if (!decode) {
            if (real_bytes > 200000) {
                lrpt_status_ = "RECORDING DISCARDED";
                lrpt_status_until_ = std::time(nullptr) + 5.0;
            }
        } else if (real_bytes > 200000) {
            startLrptDecode();
        } else {
            lrpt_status_ = "NO IQ RECORDED";
            lrpt_status_until_ = std::time(nullptr) + 5.0;
        }
    }
    if (sdr_.isCapturing()) sdr_.stopCapture();
    sdr_.close();
    tracking_ = false;
    lrpt_waiting_ = false;
    level_db_.store(-999);
    std::cout << "SatPage: tracking stopped" << std::endl;
}
void SatPage::trackAudioLoop() {
    std::vector<uint8_t> iq_samples;
    std::vector<int16_t> pcm_samples;
    const size_t chunk_samples = lrpt_mode_ ? 28800 : kTrackSampleRate / 20;

    while (track_running_.load()) {
        if (!sdr_.getLatestSamples(iq_samples, chunk_samples)) {
            usleep(2000);
            continue;
        }

        // Signal level for the UI: RMS of the first few thousand samples.
        const size_t iq_count = iq_samples.size() / 2;
        const size_t probe = std::min<size_t>(4096, iq_count);
        if (probe > 0) {
            // Remove the DC term first: the RTL-SDR leaves an offset on I/Q
            // that would otherwise dominate the RMS and peg the meter.
            double mean_i = 0.0;
            double mean_q = 0.0;
            for (size_t i = 0; i < probe; ++i) {
                mean_i += static_cast<int>(iq_samples[i * 2]) - 128;
                mean_q += static_cast<int>(iq_samples[i * 2 + 1]) - 128;
            }
            mean_i /= static_cast<double>(probe);
            mean_q /= static_cast<double>(probe);
            double sum = 0.0;
            for (size_t i = 0; i < probe; ++i) {
                const double i_val =
                    static_cast<int>(iq_samples[i * 2]) - 128 - mean_i;
                const double q_val =
                    static_cast<int>(iq_samples[i * 2 + 1]) - 128 - mean_q;
                sum += i_val * i_val + q_val * q_val;
            }
            const double rms = std::sqrt(sum / (2.0 * probe)) / 128.0;
            int db = static_cast<int>(
                std::lround(20.0 * std::log10(rms + 1e-6) * 10.0));
            db = std::max(-900, std::min(0, db));
            const int old = level_db_.load();
            level_db_.store(old < -900 ? db : old + (db - old) / 4);
        }

        if (lrpt_mode_) {
            if (lrpt_file_.is_open()) {
                lrpt_file_.write(
                    reinterpret_cast<const char*>(iq_samples.data()),
                    static_cast<std::streamsize>(iq_samples.size()));
                lrpt_bytes_.fetch_add(iq_samples.size());
            }
            continue;
        }

        const bool muted = audio_muted_.load();
        if (muted) continue;

        {
            std::lock_guard<std::mutex> lock(demod_mutex_);
            demod_.demodulate(iq_samples, pcm_samples);
        }
        if (!muted && audio_.isOpen() && !pcm_samples.empty()) {
            audio_.write(pcm_samples);
        }
    }
}
void SatPage::onVolumeChanged(int percent) {
    if (percent < 0) return;
    volume_ = static_cast<float>(percent) / 100.0f;
    if (tracking_) {
        std::lock_guard<std::mutex> lock(demod_mutex_);
        demod_.setVolume(volume_);
    }
}

void SatPage::update(float delta_time) {
    const double now = static_cast<double>(std::time(nullptr));
    if (fetch_state_) {
        const int state = fetch_state_->load();
        if (state == 2 || state == 3) {
            fetch_state_->store(0);
            if (state == 2) {
                refresh(false);
                status_ = "TLE UPDATED";
                status_until_ = now + 5.0;
            } else {
                status_ = "update failed (offline)";
                status_until_ = now + 6.0;
            }
        }
    }
    if (status_until_ > 0.0 && now >= status_until_) {
        status_.clear();
        status_until_ = 0.0;
    }
    const int level_now = level_db_.load();
    if (level_now > level_peak_db_) {
        level_peak_db_ = level_now;
    } else {
        level_peak_db_ = std::max(
            level_now, level_peak_db_ - static_cast<int>(delta_time * 120.0f));
    }
    if (tracking_ && lrpt_mode_ && now - last_spectrum_ >= 0.1) {
        last_spectrum_ = now;
        if (sdr_.getLatestSamplesSnapshot(fft_samples_,
                                          fft_.getFFTSize() * 2)) {
            fft_.process(fft_samples_.data(), fft_samples_.size(),
                         fft_magnitude_);
            updateLrptWaterfall();
        }
    }
    if (lrpt_waiting_ && tracking_ && now >= lrpt_wait_until_) {
        if (openLrptFile()) {
            lrpt_waiting_ = false;
        } else {
            track_error_ = "CANNOT CREATE IQ FILE";
            lrpt_waiting_ = false;
            stopTracking(false);
            view_ = View::Track;
        }
    }
    if (tracking_ && lrpt_mode_ && has_pass_[selected_]) {
        const sat::Pass& pass = passes_[selected_];
        if (now > pass.los + 5.0) {
            stopTracking();
        }
    }
    pollLrptDecode();
    if (lrpt_status_until_ > 0.0 && now >= lrpt_status_until_) {
        lrpt_status_.clear();
        lrpt_status_until_ = 0.0;
    }
    if (compass_enabled_ && imu_.available()) imu_.update(delta_time);
    if (view_ == View::Sky) {
        float target = 0.0f;
        if (sky_heading_up_ && compass_enabled_ && imu_.hasHeading()) {
            target = imu_.heading();
        }
        const float delta =
            std::remainder(target - sky_rotation_, 360.0f);
        const float step = std::min(1.0f, delta_time * 8.0f);
        sky_rotation_ =
            std::fmod(sky_rotation_ + delta * step + 360.0f, 360.0f);
    }
    if (last_predict_ > 0 && now - last_predict_ > 300.0) {
        int keep_norad = -1;
        if (selected_ >= 0 &&
            selected_ < static_cast<int>(catalog_.satellites.size())) {
            keep_norad = catalog_.satellites[(size_t)selected_].norad();
        }
        predictAll(keep_norad);
    }

    if (tracking_) {
        // Follow the Doppler shift once a second, in small steps so the
        // tuner does not click more than necessary.
        if (doppler_ && now - last_doppler_ >= 1.0) {
            last_doppler_ = now;
            const uint32_t target = dopplerFrequency(now);
            if (target > 0) {
                const int64_t diff = static_cast<int64_t>(target) -
                                     static_cast<int64_t>(applied_hz_);
                if (std::llabs(diff) >= 40) {
                    if (sdr_.setFrequency(target)) applied_hz_ = target;
                }
            }
        }
        if (selected_ >= 0 && selected_ < static_cast<int>(catalog_.satellites.size())) {
            double az = 0.0, el = 0.0, range = 0.0;
            if (catalog_.satellites[(size_t)selected_].lookAngles(
                    now, latitude_, longitude_, az, el, range)) {
                range_km_ = range;
                last_az_ = az;
                last_el_ = el;
                above_horizon_ = el > 0.0;
            }
            double az1 = 0.0, el1 = 0.0, range1 = 0.0;
            if (catalog_.satellites[(size_t)selected_].lookAngles(
                    now + 2.0, latitude_, longitude_, az1, el1, range1)) {
                range_rate_ = (range1 - range) / 2.0;
            }
        }
    }

    (void)delta_time;
    render();
}

void SatPage::drawText(int x, int y, const char* text, uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e) {
            cursor += FONT_6X8_WIDTH + 1;
            continue;
        }
        const uint8_t* glyph = font6x8[c - 0x20];
        for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
            for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                if (glyph[row] & (0x80 >> col)) {
                    fb_.drawPixel(cursor + col, y + row, color);
                }
            }
        }
        cursor += FONT_6X8_WIDTH + 1;
    }
}

void SatPage::drawTextScaled(int x, int y, const char* text, uint16_t color,
                             int scale) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e) {
            cursor += (FONT_6X8_WIDTH + 1) * scale;
            continue;
        }
        const uint8_t* glyph = font6x8[c - 0x20];
        for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
            for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                if (glyph[row] & (0x80 >> col)) {
                    fb_.fillRect(cursor + col * scale, y + row * scale, scale,
                                 scale, color);
                }
            }
        }
        cursor += (FONT_6X8_WIDTH + 1) * scale;
    }
}

void SatPage::drawText8(int x, int y, const char* text, uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e) {
            cursor += FONT_8X16_WIDTH + 1;
            continue;
        }
        const uint8_t* glyph = font8x16[c - 0x20];
        for (int row = 0; row < FONT_8X16_HEIGHT; ++row) {
            for (int col = 0; col < FONT_8X16_WIDTH; ++col) {
                if (glyph[row] & (0x80 >> col)) {
                    fb_.drawPixel(cursor + col, y + row, color);
                }
            }
        }
        cursor += FONT_8X16_WIDTH + 1;
    }
}

void SatPage::drawRight8(int right, int y, const char* text, uint16_t color) {
    drawText8(right - static_cast<int>(std::strlen(text)) * 9, y, text, color);
}

void SatPage::ensureUiFont() {
    if (ui_font_loaded_) return;
    ui_font_loaded_ = true;
    loadDefaultUiFont(ui_font_, 12);
}

void SatPage::drawBarText(int baseline, const char* text, uint16_t color) {
    ensureUiFont();
    if (ui_font_.valid()) {
        ui_font_.draw(fb_, 2, baseline, text, color);
    } else {
        drawText8(2, baseline - 13, text, color);
    }
}

bool SatPage::ensureFreqFont() {
    const int want = ui::retro() ? 1 : 0;
    if (freq_font_theme_ == want) return freq_font_.valid();
    freq_font_theme_ = want;
    freq_font_.reset();
    if (want) return ui::loadRetroDisplay(freq_font_, 24);
    // JetBrains Mono for the big frequency readout; fall back to the other
    // monospace font and finally to the default UI sans.
    static const char* const kCandidates[] = {
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Medium.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Regular.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMonoNL-Medium.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMonoNL-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    };
    for (const char* path : kCandidates) {
        if (freq_font_.load(path, 24)) return true;
    }
    return loadDefaultUiFont(freq_font_, 24);
}

void SatPage::drawBarRight(int baseline, const char* text, uint16_t color) {
    ensureUiFont();
    if (ui_font_.valid()) {
        const int width = ui_font_.textWidth(text);
        ui_font_.draw(fb_, fb_.getWidth() - 2 - width, baseline, text, color);
    } else {
        drawText8(fb_.getWidth() - 2 -
                      static_cast<int>(std::strlen(text)) * 9,
                  baseline - 13, text, color);
    }
}

std::string SatPage::countdownText(size_t index) const {
    if (!has_pass_[index]) return "--";
    const double now = static_cast<double>(std::time(nullptr));
    if (now >= passes_[index].aos && now <= passes_[index].los) return "now";
    if (now > passes_[index].los) return "over";
    const int seconds = static_cast<int>(passes_[index].aos - now);
    char buffer[8];
    if (seconds >= 3600) {
        std::snprintf(buffer, sizeof(buffer), "%dh%02d", seconds / 3600,
                      (seconds % 3600) / 60);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%dm",
                      (seconds + 59) / 60);
    }
    return buffer;
}

void SatPage::drawRoundedPanel(int x, int y, int w, int h, int radius,
                               uint16_t color, float alpha) {
    if (w <= 0 || h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(w / 2, h / 2)));
    for (int row = 0; row < h; ++row) {
        int inset = 0;
        if (row < radius) {
            const float dy = radius - (row + 0.5f);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        } else if (row >= h - radius) {
            const float dy = (row + 0.5f) - (h - radius);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        }
        for (int col = 0; col < w - 2 * inset; ++col) {
            fb_.blendPixel(x + inset + col, y + row, color, alpha);
        }
    }
}

std::string SatPage::tleAge() const {
    if (tle_age_days_ < 0.0) return "TLE --";
    char buffer[16];
    if (tle_age_days_ < 1.0) {
        std::snprintf(buffer, sizeof(buffer), "TLE %dh",
                      static_cast<int>(tle_age_days_ * 24.0));
    } else {
        std::snprintf(buffer, sizeof(buffer), "TLE %.1fd", tle_age_days_);
    }
    return buffer;
}

void SatPage::render() {
    const int w = fb_.getWidth();
    fb_.clear(COLOR_BG_DARK);

    // Top status bar, same blue/yellow style as the ADSB list.
    fb_.fillRect(0, 0, w, kStatusH, COLOR_ADSB_STATUSBAR_BG);
    const std::string age = tleAge();
    const int count = static_cast<int>(catalog_.satellites.size());
    char bar[64];
    if (view_ == View::List) {
        std::snprintf(bar, sizeof(bar), "SAT:%d  %s  NEXT 24H", count,
                      age.c_str());
    } else if (view_ == View::Sky) {
        std::snprintf(bar, sizeof(bar), "SKY %d  %s", count, age.c_str());
    } else if (view_ == View::Image) {
        std::string name;
        if (selected_ >= 0 &&
            selected_ < static_cast<int>(catalog_.satellites.size())) {
            name = catalog_.satellites[(size_t)selected_].name();
        }
        if (!lrpt_image_.empty()) {
            std::snprintf(bar, sizeof(bar), "LRPT  %s  %dx%d", name.c_str(),
                          lrpt_image_w_, lrpt_image_h_);
        } else {
            std::snprintf(bar, sizeof(bar), "LRPT  %s  %s", name.c_str(),
                          lrpt_decoding_ ? "DECODING..." : "NO IMAGE");
        }
    } else {
        std::snprintf(bar, sizeof(bar), "TRACK  %s  %s", age.c_str(),
                      demodName());
    }
    drawBarText(13, bar, COLOR_ADSB_STATUSBAR_TEXT);
    if (view_ == View::Sky) {
        char hint[40];
        const bool live = compass_enabled_ && imu_.hasHeading();
        if (sky_heading_up_) {
            if (live) {
                std::snprintf(hint, sizeof(hint), "HDG %03.0f  I:NORTH  0:ZERO",
                              imu_.heading());
            } else {
                std::snprintf(hint, sizeof(hint), "I: NORTH");
            }
        } else if (live) {
            std::snprintf(hint, sizeof(hint), "NORTH  I:HEADING  0:ZERO");
        } else {
            std::snprintf(hint, sizeof(hint), "NORTH  I: HEADING");
        }
        drawBarRight(13, hint, COLOR_ADSB_STATUSBAR_TEXT);
    } else if (view_ == View::Image) {
        drawBarRight(13, "L TRACK  T STOP", COLOR_ADSB_STATUSBAR_TEXT);
    } else if (view_ == View::Track && lrpt_mode_ &&
               has_pass_[selected_]) {
        const sat::Pass& pass = passes_[selected_];
        const double now = static_cast<double>(std::time(nullptr));
        char hint[24];
        char in[16];
        if (now < pass.aos) {
            formatIn(pass.aos - now, in, sizeof(in));
            std::snprintf(hint, sizeof(hint), "AOS IN %s", in);
        } else if (now <= pass.los) {
            formatIn(pass.los - now, in, sizeof(in));
            std::snprintf(hint, sizeof(hint), "LOS IN %s", in);
        } else {
            std::snprintf(hint, sizeof(hint), "PASS OVER");
        }
        drawBarRight(13, hint, COLOR_ADSB_STATUSBAR_TEXT);
    }

    switch (view_) {
        case View::List: renderList(); break;
        case View::Sky: renderSky(); break;
        case View::Track: renderTrack(); break;
        case View::Image: renderImage(); break;
    }
    if (help_) renderHelp();

    // Bottom bar: keys, or the transient TLE status. The sky view is the
    // satellite detail and uses the full height, so it has no bottom bar.
    if (view_ == View::Sky) {
        fb_.update();
        return;
    }
    fb_.fillRect(0, kStatsY, w, kStatsH, COLOR_ADSB_STATUSBAR_BG);
    char bottom[80];
    if (view_ == View::Image) {
        if (!lrpt_status_.empty() && std::time(nullptr) < lrpt_status_until_) {
            std::snprintf(bottom, sizeof(bottom), "%s", lrpt_status_.c_str());
        } else {
            std::snprintf(bottom, sizeof(bottom),
                          "L track   U delete IQ   T stop");
        }
    } else if (view_ == View::Track && lrpt_mode_) {
        if (lrpt_waiting_) {
            std::snprintf(bottom, sizeof(bottom),
                          "PREVIEW   T / ESC cancel");
        } else if (!lrpt_status_.empty() &&
                   std::time(nullptr) < lrpt_status_until_) {
            std::snprintf(bottom, sizeof(bottom), "%s", lrpt_status_.c_str());
        } else {
            std::snprintf(bottom, sizeof(bottom),
                          "T stop   L image   U discard   H help");
        }
    } else if (freq_editing_ && view_ != View::Track) {
        std::snprintf(bottom, sizeof(bottom), "FREQ %s_ MHz   ENTER ok  ESC back",
                      freq_input_.c_str());
    } else if (view_ == View::List) {
        if (!status_.empty()) {
            std::snprintf(bottom, sizeof(bottom), "%d SATS  %s", count,
                          status_.c_str());
        } else {
            std::snprintf(bottom, sizeof(bottom),
                          "ENTER sky   T track   S TLE   H help");
        }
    } else if (freq_editing_) {
        std::snprintf(bottom, sizeof(bottom),
                      "TYPE MHz   ENTER set   ESC cancel");
    } else if (track_error_.empty()) {
        std::snprintf(bottom, sizeof(bottom),
                      "T stop   D mode   P doppler   H help");
    } else {
        std::snprintf(bottom, sizeof(bottom), "%s   T retry   ENTER back",
                      track_error_.c_str());
    }
    drawBarText(kStatsY + 13, bottom, COLOR_ADSB_STATUSBAR_TEXT);

    if (ui::retro() && view_ == View::List) {
        ui::applyPaper(fb_, ui::Paper::Grey);
        if (!help_ && selected_ >= first_ && selected_ < first_ + kRows) {
            const int row = selected_ - first_;
            ui::invertPaperBand(fb_, ui::Paper::Grey,
                                kListY + row * kRowHeight, kRowHeight);
        }
    }
    fb_.update();
}
void SatPage::renderList() {
    const int w = fb_.getWidth();
    const int count = static_cast<int>(catalog_.satellites.size());

    // Column header, drawn with the 8x16 font like the ADSB list.
    fb_.fillRect(0, kHeaderY, w, kHeaderH, COLOR_BG_DARK);
    fb_.fillRect(0, kHeaderY + kHeaderH - 1, w, 1, COLOR_GRID);
    drawText8(2, kHeaderY + 1, "SATELLITE", COLOR_TEXT);
    drawRight8(201, kHeaderY + 1, "NEXT", COLOR_TEXT);
    drawRight8(262, kHeaderY + 1, "EL", COLOR_TEXT);
    drawRight8(316, kHeaderY + 1, "AZ", COLOR_TEXT);

    if (count == 0) {
        drawText(8, 60, status_.empty() ? "no TLE data" : status_.c_str(),
                 COLOR_TEXT_BRIGHT);
        drawText(8, 78, "S: download TLEs over Wi-Fi", COLOR_TEXT_DIM);
        return;
    }

    if (selected_ < first_) first_ = selected_;
    if (selected_ >= first_ + kRows) first_ = selected_ - kRows + 1;

    fb_.fillRect(0, kListY, w, kListH, COLOR_BG_DARK);
    for (int i = 0; i < kRows; ++i) {
        const int index = first_ + i;
        if (index >= count) break;
        const int y = kListY + i * kRowHeight;
        const bool sel = index == selected_;
        const bool has = has_pass_[(size_t)index] != 0;
        if (sel) fb_.fillRect(0, y, w, kRowHeight, COLOR_SELECTED);

        std::string name = catalog_.satellites[(size_t)index].name();
        if (name.size() > 16) {
            name.resize(14);
            name += "..";
        }
        drawText8(2, y + 2, name.c_str(),
                  sel ? COLOR_WHITE : (has ? COLOR_TEXT : COLOR_TEXT_DIM));

        if (has && sunlit_[(size_t)index]) {
            drawText(149, y + 6, "*", COLOR_YELLOW);
        }

        const std::string when = countdownText((size_t)index);
        const bool in_pass = has &&
            std::time(nullptr) >= passes_[(size_t)index].aos &&
            std::time(nullptr) <= passes_[(size_t)index].los;
        drawRight8(201, y + 2, when.c_str(),
                   has ? (in_pass ? COLOR_YELLOW : COLOR_TEXT)
                       : COLOR_TEXT_DIM);

        char text[8];
        if (has) {
            std::snprintf(text, sizeof(text), "%.0f",
                          passes_[(size_t)index].max_el);
        } else {
            std::snprintf(text, sizeof(text), "--");
        }
        drawRight8(262, y + 2, text, has ? COLOR_TEXT : COLOR_TEXT_DIM);
        drawRight8(316, y + 2,
                   has ? compass(passes_[(size_t)index].aos_az) : "--",
                   has ? COLOR_TEXT : COLOR_TEXT_DIM);
    }
    fb_.fillRect(0, kListY + kListH - 1, w, 1, COLOR_GRID);
}
void SatPage::renderSky() {
    const int w = fb_.getWidth();
    const int count = static_cast<int>(catalog_.satellites.size());
    if (count == 0) return;

    // Same scope palette as the ADSB radar (it follows radar.theme).
    const uint16_t ring = radar_red_ ? 0xF946 : 0x07E0;
    const uint16_t label = radar_red_ ? 0xFCD1 : 0x9E9F;
    const float rot = sky_rotation_;

    // 60/30 degree rings dashed, the horizon solid; ticks every 15 degrees
    // on the rim and cardinal labels riding on the compass rose, like the
    // ADSB radar scope.
    for (int step = 1; step <= 3; ++step) {
        const double el = (step == 3) ? 0.0 : (step == 2 ? 30.0 : 60.0);
        if (step == 3) {
            int px = 0, py = 0;
            skyPoint(0.0, 0.0, 0.0, px, py);
            for (int a = 1; a <= 360; ++a) {
                int x = 0, y = 0;
                skyPoint(static_cast<double>(a), 0.0, 0.0, x, y);
                fb_.drawLine(px, py, x, y, ring);
                px = x;
                py = y;
            }
        } else {
            for (int a = 0; a < 360; ++a) {
                if ((a / 4) % 2) continue;  // dashed
                int x = 0, y = 0;
                skyPoint(static_cast<double>(a), el, 0.0, x, y);
                fb_.drawPixel(x, y, ring);
            }
        }
    }

    for (int a = 0; a < 360; a += 15) {
        const int len = (a % 30 == 0) ? 6 : 3;
        const double rad = (a - rot) * kPi / 180.0;
        const int x1 = kPlotCx + static_cast<int>(std::lround(
                           std::sin(rad) * (kPlotRadius - len)));
        const int y1 = kPlotCy - static_cast<int>(std::lround(
                           std::cos(rad) * (kPlotRadius - len)));
        const int x2 = kPlotCx + static_cast<int>(std::lround(
                           std::sin(rad) * kPlotRadius));
        const int y2 = kPlotCy - static_cast<int>(std::lround(
                           std::cos(rad) * kPlotRadius));
        fb_.drawLine(x1, y1, x2, y2, ring);
    }

    static const char* const kCardinals[4] = {"N", "E", "S", "W"};
    const int label_radius = kPlotRadius + 7;
    for (int i = 0; i < 4; ++i) {
        const double rad = (i * 90.0 - rot) * kPi / 180.0;
        int x = kPlotCx + static_cast<int>(std::lround(
                    std::sin(rad) * label_radius)) - 2;
        int y = kPlotCy - static_cast<int>(std::lround(
                    std::cos(rad) * label_radius)) - 4;
        x = std::max(2, std::min(144, x));
        y = std::max(22, std::min(170 - 9, y));
        drawText(x, y, kCardinals[i], label);
    }

    // Elevation labels sit on the south-west diagonal, like the ADSB range
    // labels, and do not rotate with the rose.
    for (int step = 1; step <= 2; ++step) {
        const int r = kPlotRadius * step / 3;
        const int x = kPlotCx - static_cast<int>(r * 0.7071) - 10;
        const int y = kPlotCy + static_cast<int>(r * 0.7071) - 4;
        drawText(x, y, step == 1 ? "60" : "30", label);
    }

    // Zenith / observer cross.
    fb_.drawPixel(kPlotCx, kPlotCy, label);
    fb_.drawPixel(kPlotCx - 2, kPlotCy, label);
    fb_.drawPixel(kPlotCx + 2, kPlotCy, label);
    fb_.drawPixel(kPlotCx, kPlotCy - 2, label);
    fb_.drawPixel(kPlotCx, kPlotCy + 2, label);

    const size_t sel = (size_t)selected_;
    std::string name = catalog_.satellites[sel].name();
    if (name.size() > 18) {
        name.resize(16);
        name += "..";
    }
    drawText8(150, 24, name.c_str(), COLOR_WHITE);

    if (!has_pass_[sel]) {
        drawText(150, 46, "NO PASS IN 24H", COLOR_TEXT_DIM);
        drawText(150, 62, "Try S to update", COLOR_TEXT_DIM);
        drawText(150, 78, "the orbit data (Wi-Fi)", COLOR_TEXT_DIM);
        return;
    }

    const sat::Pass& pass = passes_[sel];
    const double now = static_cast<double>(std::time(nullptr));

    // Ground track from AOS to LOS in the rotating scope.
    bool have_prev = false;
    int px = 0, py = 0;
    for (double t = pass.aos; t <= pass.los; t += 5.0) {
        double az = 0.0, el = 0.0, range = 0.0;
        if (!catalog_.satellites[sel].lookAngles(t, latitude_, longitude_, az,
                                                 el, range)) {
            have_prev = false;
            continue;
        }
        if (el < 0.0) continue;
        int x = 0, y = 0;
        skyPoint(az, el, rot, x, y);
        if (have_prev) fb_.drawLine(px, py, x, y, COLOR_SPECTRUM);
        px = x;
        py = y;
        have_prev = true;
    }

    int ax = 0, ay = 0, tx = 0, ty = 0, lx = 0, ly = 0;
    skyPoint(pass.aos_az, 0.0, rot, ax, ay);
    skyPoint(pass.tca_az, pass.max_el, rot, tx, ty);
    skyPoint(pass.los_az, 0.0, rot, lx, ly);
    fb_.fillRect(ax - 1, ay - 1, 3, 3, COLOR_CYAN);
    fb_.fillRect(lx - 1, ly - 1, 3, 3, COLOR_CYAN);
    fb_.drawPixel(tx, ty - 2, COLOR_YELLOW);
    fb_.drawPixel(tx - 1, ty - 1, COLOR_YELLOW);
    fb_.drawPixel(tx + 1, ty - 1, COLOR_YELLOW);
    fb_.drawPixel(tx - 2, ty, COLOR_YELLOW);
    fb_.drawPixel(tx + 2, ty, COLOR_YELLOW);
    fb_.drawPixel(tx - 1, ty + 1, COLOR_YELLOW);
    fb_.drawPixel(tx + 1, ty + 1, COLOR_YELLOW);
    fb_.drawPixel(tx, ty + 2, COLOR_YELLOW);

    char line[40];
    char t1[8], t2[8], t3[8];
    formatClock(pass.aos, t1, sizeof(t1));
    formatClock(pass.tca, t2, sizeof(t2));
    formatClock(pass.los, t3, sizeof(t3));

    std::snprintf(line, sizeof(line), "AOS %s %s", t1, compass(pass.aos_az));
    drawText(150, 46, line, COLOR_TEXT_BRIGHT);
    std::snprintf(line, sizeof(line), "MAX %s el%.0f", t2, pass.max_el);
    drawText(150, 60, line, COLOR_YELLOW);
    std::snprintf(line, sizeof(line), "LOS %s %s", t3, compass(pass.los_az));
    drawText(150, 74, line, COLOR_TEXT_BRIGHT);

    const int dur_min = static_cast<int>(std::lround((pass.los - pass.aos) / 60.0));
    std::snprintf(line, sizeof(line), "DUR %dm  %s", dur_min,
                  sunlit_[sel] ? "VIS" : "DARK");
    drawText(150, 88, line, COLOR_TEXT_DIM);

    if (now >= pass.aos && now <= pass.los) {
        double az = 0.0, el = 0.0, range = 0.0;
        if (catalog_.satellites[sel].lookAngles(now, latitude_, longitude_, az,
                                                el, range)) {
            int x = 0, y = 0;
            skyPoint(az, el, rot, x, y);
            fb_.fillRect(x - 2, y - 2, 5, 5, COLOR_GREEN);
            fb_.fillRect(x - 1, y - 1, 3, 3, COLOR_BG_DARK);
            std::snprintf(line, sizeof(line), "AZ %.0f  EL %.0f", az, el);
            drawText(150, 104, line, COLOR_GREEN);
            std::snprintf(line, sizeof(line), "RNG %.0f km", range);
            drawText(150, 118, line, COLOR_TEXT_DIM);
        }
    } else {
        char in[16];
        formatIn(pass.aos - now, in, sizeof(in));
        std::snprintf(line, sizeof(line), "IN %s", in);
        drawText(150, 104, line, COLOR_TEXT_BRIGHT);
    }

    // AOS -> LOS timeline, filled up to "now", with the peak marked.
    const int bar_x = 150;
    const int bar_w = w - 12 - bar_x;
    const int bar_y = 136;
    fb_.fillRect(bar_x, bar_y, bar_w, 3, COLOR_GRID);
    const double span = std::max(1.0, pass.los - pass.aos);
    const double elapsed = std::max(0.0, std::min(span, now - pass.aos));
    const int done = static_cast<int>(bar_w * elapsed / span);
    fb_.fillRect(bar_x, bar_y, std::max(0, std::min(bar_w, done)), 3,
                 COLOR_SPECTRUM);
    const int peak = static_cast<int>(bar_w * (pass.tca - pass.aos) / span);
    fb_.fillRect(bar_x + std::max(0, std::min(bar_w - 1, peak)), bar_y - 1, 1,
                 5, COLOR_YELLOW);
    const int now_x = bar_x + std::max(0, std::min(bar_w - 1, done));
    fb_.fillRect(now_x, bar_y - 2, 1, 7, COLOR_WHITE);
    drawText(bar_x, bar_y + 7, "AOS", COLOR_TEXT_DIM);
    drawText(bar_x + bar_w - 3 * 7, bar_y + 7, "LOS", COLOR_TEXT_DIM);
}void SatPage::renderTrack() {
    const int w = fb_.getWidth();
    if (catalog_.satellites.empty()) return;

    const size_t sel = (size_t)selected_;
    std::string name = catalog_.satellites[sel].name();
    if (name.size() > 18) {
        name.resize(16);
        name += "..";
    }
    drawText8(6, 22, name.c_str(), COLOR_WHITE);

    char line[64];
    char freq[24];
    const bool big_font = ensureFreqFont();
    const char* shown = nullptr;
    const uint16_t big_color = COLOR_YELLOW;
    if (freq_editing_) {
        shown = freq_input_.empty() ? "_" : freq_input_.c_str();
    } else {
        formatMhz(applied_hz_ > 0 ? applied_hz_ : nominal_hz_, freq, sizeof(freq));
        shown = freq;
    }
    int big_w = 0;
    if (big_font) {
        freq_font_.draw(fb_, 6, 58, shown, big_color);
        big_w = freq_font_.textWidth(shown);
    } else {
        drawTextScaled(6, 42, shown, big_color, 2);
        big_w = static_cast<int>(std::strlen(shown)) * 14;
    }
    ensureUiFont();
    if (ui_font_.valid()) {
        ui_font_.draw(fb_, 6 + big_w + 6, 58, "MHz", COLOR_TEXT_DIM);
    } else {
        drawText(6 + big_w + 6, 50, "MHz", COLOR_TEXT_DIM);
    }

    if (freq_editing_) {
        drawText(6, 64, "ENTER set   ESC cancel", COLOR_TEXT_DIM);
        if (nominal_hz_ > 0) {
            char nominal[24];
            formatMhz(nominal_hz_, nominal, sizeof(nominal));
            std::snprintf(line, sizeof(line), "DL %s", nominal);
            drawText(6, 78, line, COLOR_TEXT_DIM);
        }
    } else if (nominal_hz_ > 0) {
        char nominal[24];
        formatMhz(nominal_hz_, nominal, sizeof(nominal));
        const long offset = static_cast<long>(applied_hz_) -
                            static_cast<long>(nominal_hz_);
        std::snprintf(line, sizeof(line), "DL %s  DOP %+ld Hz", nominal, offset);
        drawText(6, 64, line, COLOR_TEXT_DIM);
    } else {
        drawText(6, 64, "DL ---", COLOR_TEXT_DIM);
    }

    if (!track_error_.empty() && !freq_editing_) {
        drawText(6, 86, track_error_.c_str(), COLOR_RED);
    } else if (lrpt_mode_ && !freq_editing_) {
        renderLrptSpectrum();
        std::snprintf(line, sizeof(line), "AZ %.0f  EL %.0f  RNG %.0f km",
                      last_az_, last_el_, range_km_);
        drawText(6, 134, line, COLOR_TEXT_BRIGHT);
        char tag[16];
        if (lrpt_waiting_) {
            std::snprintf(tag, sizeof(tag), "PREVIEW");
        } else {
            std::snprintf(tag, sizeof(tag), "REC %.1f MB",
                          lrpt_bytes_.load() / (1024.0 * 1024.0));
        }
        drawText(318 - static_cast<int>(std::strlen(tag)) * 7, 134, tag,
                 lrpt_waiting_ ? COLOR_YELLOW : COLOR_TEXT_DIM);

        const int lvl = level_db_.load();
        drawText(6, 144, "LVL", COLOR_TEXT_DIM);
        const int bar_x = 34;
        const int bar_w = 230;
        fb_.fillRect(bar_x, 144, bar_w, 5, COLOR_GRID);
        if (lvl > -900) {
            const int db = std::max(-60, std::min(0, lvl / 10));
            const int fill = (db + 60) * bar_w / 60;
            const uint16_t color = db > -12 ? COLOR_GREEN
                                   : (db > -30 ? COLOR_YELLOW
                                               : COLOR_TEXT_DIM);
            fb_.fillRect(bar_x, 144, fill, 5, color);
            if (level_peak_db_ > -900) {
                const int peak = std::max(-60, std::min(0, level_peak_db_ / 10));
                fb_.fillRect(bar_x + (peak + 60) * bar_w / 60, 143, 1, 7,
                             COLOR_WHITE);
            }
            char text[16];
            std::snprintf(text, sizeof(text), "%d dB", db);
            drawText(bar_x + bar_w + 6, 144, text, COLOR_TEXT_DIM);
        } else {
            drawText(bar_x + bar_w + 6, 144, "--", COLOR_TEXT_DIM);
        }
        return;
    } else if (!freq_editing_) {
        std::snprintf(line, sizeof(line), "AZ %.0f  EL %.0f  RNG %.0f km",
                      last_az_, last_el_, range_km_);
        drawText(6, 76, line, COLOR_TEXT_BRIGHT);
        std::snprintf(line, sizeof(line), "RR %+.2f km/s  %s", range_rate_,
                      above_horizon_ ? "ABOVE HORIZON" : "BELOW HORIZON");
        drawText(6, 88, line, COLOR_TEXT_DIM);

        const int gain_db = gain_tenths_ / 10;
        if (lrpt_mode_) {
            const double mb = lrpt_bytes_.load() / (1024.0 * 1024.0);
            std::snprintf(line, sizeof(line), "LRPT REC  %.1f MB", mb);
        } else if (gain_tenths_ % 10) {
            std::snprintf(line, sizeof(line), "%s %s G%d.%d V%d%%%s",
                          demodName(), agc_ ? "AGC" : "MAN", gain_db,
                          gain_tenths_ % 10,
                          static_cast<int>(volume_ * 100.0f),
                          audio_ok_ ? "" : " NOAUD");
        } else {
            std::snprintf(line, sizeof(line), "%s %s G%d V%d%%%s", demodName(),
                          agc_ ? "AGC" : "MAN", gain_db,
                          static_cast<int>(volume_ * 100.0f),
                          audio_ok_ ? "" : " NOAUD");
        }
        drawText(6, 100, line, COLOR_TEXT_DIM);

        // Signal strength in dBFS with a peak marker.
        drawText(6, 112, "LVL", COLOR_TEXT_DIM);
        const int bar_x = 34;
        const int bar_w = 230;
        fb_.fillRect(bar_x, 112, bar_w, 6, COLOR_GRID);
        const int lvl = level_db_.load();
        if (lvl > -900) {
            const int db = std::max(-60, std::min(0, lvl / 10));
            const int filled = (db + 60) * bar_w / 60;
            const uint16_t color = db > -12 ? COLOR_GREEN
                                   : (db > -30 ? COLOR_YELLOW
                                               : COLOR_TEXT_DIM);
            fb_.fillRect(bar_x, 112, filled, 6, color);
            if (level_peak_db_ > -900) {
                const int peak = std::max(-60, std::min(0, level_peak_db_ / 10));
                fb_.fillRect(bar_x + (peak + 60) * bar_w / 60, 111, 1, 8,
                             COLOR_WHITE);
            }
            char text[16];
            std::snprintf(text, sizeof(text), "%d dB", db);
            drawText(270, 112, text, COLOR_TEXT_DIM);
        } else {
            drawText(270, 112, "--", COLOR_TEXT_DIM);
        }
        if (audio_muted_.load()) drawText(270, 100, "MUTE", COLOR_RED);

        // Pass timeline (same as the sky view).
        if (has_pass_[sel]) {
            const sat::Pass& pass = passes_[sel];
            const double now = static_cast<double>(std::time(nullptr));
            const double span = std::max(1.0, pass.los - pass.aos);
            const double elapsed = std::max(0.0, std::min(span, now - pass.aos));
            const int tl_x = 6;
            const int tl_w = w - 12;
            const int tl_y = 126;
            fb_.fillRect(tl_x, tl_y, tl_w, 3, COLOR_GRID);
            const int done = static_cast<int>(tl_w * elapsed / span);
            fb_.fillRect(tl_x, tl_y, std::max(0, std::min(tl_w, done)), 3,
                         COLOR_SPECTRUM);
            const int peak = static_cast<int>(tl_w * (pass.tca - pass.aos) / span);
            fb_.fillRect(tl_x + std::max(0, std::min(tl_w - 1, peak)),
                         tl_y - 1, 1, 5, COLOR_YELLOW);
            drawText(tl_x, tl_y + 7, "AOS", COLOR_TEXT_DIM);
            drawText(tl_x + tl_w - 3 * 7, tl_y + 7, "LOS", COLOR_TEXT_DIM);

            if (now < pass.aos) {
                char in[16];
                formatIn(pass.aos - now, in, sizeof(in));
                std::snprintf(line, sizeof(line), "AOS IN %s", in);
            } else if (now <= pass.los) {
                char in[16];
                formatIn(pass.los - now, in, sizeof(in));
                std::snprintf(line, sizeof(line), "LOS IN %s", in);
            } else {
                std::snprintf(line, sizeof(line), "PASS OVER");
            }
            drawText(6, 144, line, COLOR_TEXT_BRIGHT);
        }
    }
}
void SatPage::updateLrptWaterfall() {
    if (fft_magnitude_.size() < 16) return;
    constexpr int kWfH = 24;
    if (lrpt_wf_.size() != static_cast<size_t>(320 * kWfH)) {
        lrpt_wf_.assign(static_cast<size_t>(320 * kWfH), 0);
    }
    const int bins = static_cast<int>(fft_magnitude_.size());
    float low = fft_magnitude_[0];
    float high = fft_magnitude_[0];
    for (int i = 1; i < bins; ++i) {
        low = std::min(low, fft_magnitude_[i]);
        high = std::max(high, fft_magnitude_[i]);
    }
    wf_floor_ = 0.95f * wf_floor_ + 0.05f * low;
    wf_ceiling_ = 0.95f * wf_ceiling_ + 0.05f * high;
    const float range = std::max(1.0f, wf_ceiling_ - wf_floor_);

    std::memmove(&lrpt_wf_[320], &lrpt_wf_[0],
                 static_cast<size_t>(320 * (kWfH - 1)) * sizeof(uint16_t));
    for (int x = 0; x < 320; ++x) {
        int idx = x * bins / 320;
        idx = std::max(0, std::min(bins - 1, idx));
        const float t = (fft_magnitude_[idx] - wf_floor_) / range;
        lrpt_wf_[x] = heatColor(t);
    }
}

void SatPage::renderLrptSpectrum() {
    constexpr int kTop = 70;
    constexpr int kHeight = 38;
    constexpr int kWfTop = kTop + kHeight;
    constexpr int kWfH = 24;
    fb_.fillRect(0, kTop, 320, kHeight, COLOR_BG_DARK);
    fb_.fillRect(0, kWfTop, 320, kWfH, COLOR_BG_DARK);
    fb_.drawRect(0, kTop, 320, kHeight + kWfH, COLOR_GRID);

    if (fft_magnitude_.size() < 16) {
        drawText(6, kTop + 12, "NO IQ SPECTRUM", COLOR_TEXT_DIM);
        return;
    }

    const int bins = static_cast<int>(fft_magnitude_.size());
    float low = fft_magnitude_[0];
    float high = fft_magnitude_[0];
    for (int i = 1; i < bins; ++i) {
        low = std::min(low, fft_magnitude_[i]);
        high = std::max(high, fft_magnitude_[i]);
    }
    spec_floor_ = 0.90f * spec_floor_ + 0.10f * low;
    spec_ceiling_ = 0.90f * spec_ceiling_ + 0.10f * high;
    const float range = std::max(1.0f, spec_ceiling_ - spec_floor_);

    int prev_x = 0;
    int prev_y = kTop + kHeight - 1;
    for (int x = 0; x < 320; ++x) {
        int idx = x * bins / 320;
        idx = std::max(0, std::min(bins - 1, idx));
        float t = (fft_magnitude_[idx] - spec_floor_) / range;
        t = std::max(0.0f, std::min(1.0f, t));
        const int y = kTop + kHeight - 1 -
                      static_cast<int>(t * (kHeight - 2));
        if (x > 0) fb_.drawLine(prev_x, prev_y, x, y, COLOR_GREEN);
        prev_x = x;
        prev_y = y;
    }

    // Centre (tuned) marker.
    for (int y = kTop; y < kTop + kHeight; y += 3) {
        fb_.drawPixel(160, y, COLOR_TEXT_DIM);
    }
    drawText(3, kTop + 2, "-144k", COLOR_TEXT_DIM);
    drawText(320 - 3 - 5 * 7, kTop + 2, "+144k", COLOR_TEXT_DIM);
    char freq[24];
    formatMhz(nominal_hz_, freq, sizeof(freq));
    drawText(160 - static_cast<int>(std::strlen(freq)) * 7 / 2,
             kTop + kHeight - 9, freq, COLOR_TEXT_DIM);

    if (lrpt_wf_.size() == static_cast<size_t>(320 * kWfH)) {
        for (int row = 0; row < kWfH; ++row) {
            for (int x = 0; x < 320; ++x) {
                fb_.drawPixel(x, kWfTop + row, lrpt_wf_[row * 320 + x]);
            }
        }
        for (int y = kWfTop; y < kWfTop + kWfH; y += 3) {
            fb_.drawPixel(160, y, COLOR_TEXT_DIM);
        }
    }
}

void SatPage::renderImage() {
    const int top = kStatusH;
    const int bottom = kStatsY;
    if (lrpt_image_.empty()) {
        drawText(6, 62, lrpt_decoding_ ? "DECODING LRPT..." : "NO LRPT IMAGE",
                 COLOR_TEXT_DIM);
        drawText(6, 80, "Record a Meteor pass, then wait",
                 COLOR_TEXT_DIM);
        return;
    }

    const int avail_w = 320;
    const int avail_h = bottom - top;
    const float scale = std::min(
        static_cast<float>(avail_w) / lrpt_image_w_,
        static_cast<float>(avail_h) / lrpt_image_h_);
    const int dst_w = std::max(1, static_cast<int>(lrpt_image_w_ * scale));
    const int dst_h = std::max(1, static_cast<int>(lrpt_image_h_ * scale));
    const int ox = (avail_w - dst_w) / 2;
    const int oy = top + (avail_h - dst_h) / 2;
    for (int y = 0; y < dst_h; ++y) {
        const int sy =
            std::min(lrpt_image_h_ - 1, static_cast<int>(y / scale));
        for (int x = 0; x < dst_w; ++x) {
            const int sx =
                std::min(lrpt_image_w_ - 1, static_cast<int>(x / scale));
            const size_t idx =
                (static_cast<size_t>(sy) * lrpt_image_w_ + sx) * 3;
            const uint8_t r = lrpt_image_[idx];
            const uint8_t g = lrpt_image_[idx + 1];
            const uint8_t b = lrpt_image_[idx + 2];
            const uint16_t pixel = static_cast<uint16_t>(
                ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            fb_.drawPixel(ox + x, oy + y, pixel);
        }
    }
}

bool SatPage::loadLrptImage() {
    if (lrpt_out_dir_.empty()) return false;
    std::error_code ec;
    std::string best;
    uintmax_t best_size = 0;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(lrpt_out_dir_, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        for (char& c : ext) c = static_cast<char>(std::tolower(c));
        if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") continue;
        const uintmax_t size = entry.file_size(ec);
        if (size > best_size) {
            best_size = size;
            best = entry.path().string();
        }
    }
    if (best.empty()) return false;

    int w = 0, h = 0, channels = 0;
    unsigned char* data = stbi_load(best.c_str(), &w, &h, &channels, 3);
    if (data == nullptr || w <= 0 || h <= 0) {
        if (data != nullptr) stbi_image_free(data);
        return false;
    }
    lrpt_image_.assign(data,
                       data + static_cast<size_t>(w) * h * 3);
    stbi_image_free(data);
    lrpt_image_w_ = w;
    lrpt_image_h_ = h;
    lrpt_image_channels_ = 3;
    std::cout << "SatPage: LRPT image " << best << " (" << w << "x" << h
              << ")" << std::endl;
    return true;
}

bool SatPage::openLrptFile() {
    if (catalog_.satellites.empty()) return false;
    const std::string sat_name =
        catalog_.satellites[(size_t)selected_].name();
    const char* home = std::getenv("HOME");
    const std::string base =
        std::string(home ? home : ".") + "/.local/share/zerosdr/lrpt";
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    std::string safe = sat_name;
    for (char& c : safe) {
        if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
    }
    char stamp[32];
    const time_t now = std::time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    if (lrpt_file_.is_open()) lrpt_file_.close();
    lrpt_file_.clear();
    lrpt_path_ = base + "/" + safe + "_" + stamp + ".cs8";
    lrpt_out_dir_ = base + "/" + safe + "_" + stamp;
    lrpt_file_.open(lrpt_path_, std::ios::binary | std::ios::trunc);
    lrpt_bytes_.store(0);
    lrpt_image_.clear();
    lrpt_image_w_ = 0;
    lrpt_image_h_ = 0;
    if (!lrpt_file_.is_open()) {
        lrpt_path_.clear();
        lrpt_out_dir_.clear();
        return false;
    }
    std::cout << "SatPage: LRPT recording to " << lrpt_path_ << std::endl;
    return true;
}

void SatPage::startLrptDecode() {
    lrpt_status_.clear();
    if (lrpt_path_.empty() || lrpt_bytes_.load() < 200000) {
        lrpt_status_ = "NO IQ RECORDED";
        lrpt_status_until_ = std::time(nullptr) + 5.0;
        return;
    }
    if (access("/usr/bin/satdump", X_OK) != 0) {
        lrpt_status_ = "SATDUMP NOT INSTALLED";
        lrpt_status_until_ = std::time(nullptr) + 8.0;
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(lrpt_out_dir_, ec);

    lrpt_decode_state_ = std::make_shared<std::atomic<int>>(1);
    auto state = lrpt_decode_state_;
    const std::string iq = lrpt_path_;
    const std::string dir = lrpt_out_dir_;
    std::thread([state, iq, dir]() {
        const std::string log = dir + "/decode.log";
        const std::string cmd =
            "satdump meteor_m2-x_lrpt baseband '" + iq + "' '" + dir +
            "' --samplerate 288000 --baseband_format cu8 > '" + log +
            "' 2>&1";
        const int rc = std::system(cmd.c_str());
        state->store(rc == 0 ? 2 : 3);
    }).detach();
    lrpt_decoding_ = true;
    lrpt_decode_started_ = std::time(nullptr);
    std::cout << "SatPage: decoding LRPT with satdump" << std::endl;
}

void SatPage::pollLrptDecode() {
    if (!lrpt_decoding_ || !lrpt_decode_state_) return;
    const int state = lrpt_decode_state_->load();
    if (state == 1) return;
    if (state == 2) {
        if (loadLrptImage()) {
            lrpt_status_ = "LRPT IMAGE READY";
            view_ = View::Image;
            // Only drop the recording once an image exists; a silent pass
            // can be inspected or decoded again.
            if (!lrpt_keep_iq_ && !lrpt_path_.empty()) {
                std::remove(lrpt_path_.c_str());
            }
        } else {
            lrpt_status_ = "NO IMAGE (NO SIGNAL)";
        }
    } else {
        lrpt_status_ = "LRPT DECODE FAILED";
    }
    if (view_ != View::Image) {
        status_ = lrpt_status_;
        status_until_ = std::time(nullptr) + 6.0;
    }
    lrpt_status_until_ = std::time(nullptr) + 8.0;
    lrpt_decoding_ = false;
    lrpt_decode_state_->store(0);
}

void SatPage::discardLrptRecording(bool remove_output) {
    if (tracking_) stopTracking(false);
    if (!lrpt_path_.empty()) {
        std::remove(lrpt_path_.c_str());
        lrpt_path_.clear();
    }
    if (remove_output && !lrpt_out_dir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(lrpt_out_dir_, ec);
        lrpt_out_dir_.clear();
    }
    lrpt_bytes_.store(0);
    lrpt_status_ = "RECORDING DISCARDED";
    lrpt_status_until_ = std::time(nullptr) + 5.0;
    view_ = View::List;
}

void SatPage::renderHelp() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            fb_.blendPixel(x, y, COLOR_BLACK, 0.45f);
        }
    }

    const int panel_w = 270;
    const int panel_h = 146;
    const int px = (w - panel_w) / 2;
    const int py = (h - panel_h) / 2;
    drawRoundedPanel(px, py, panel_w, panel_h, 9, COLOR_DIALOG_BG, 0.86f);

    const bool on_track = view_ == View::Track || view_ == View::Image;
    const char* title = on_track ? "TRACK KEYS" : "SAT KEYS";
    drawText(px + (panel_w - static_cast<int>(std::strlen(title)) * 7) / 2,
             py + 8, title, COLOR_YELLOW);

    static const char* const browse_keys[] = {
        "UP/DOWN", "ENTER", "T", "S", "ESC", "0", "TAB", "H", "HOLD ESC",
    };
    static const char* const browse_actions[] = {
        "SELECT SATELLITE", "LIST / SKY VIEW", "TRACK (TAKES THE SDR)",
        "UPDATE TLE (WI-FI)", "BACK TO LIST / MENU", "ZERO COMPASS (NORTH)",
        "MENU", "CLOSE", "EXIT",
    };
    static const char* const track_keys[] = {
        "T / ENTER", "ESC", "L", "U", "D", "P", "SPACE", "A", "+ / -  G",
        "0-9 . ENTER",
    };
    static const char* const track_actions[] = {
        "STOP TRACKING", "STOP + LIST", "LRPT IMAGE (METEOR)",
        "DISCARD LRPT REC", "NFM / USB / AM", "DOPPLER ON/OFF",
        "MUTE / UNMUTE", "AUDIO AGC", "GAIN / AGC", "SET DOWNLINK MHz",
    };
    const char* const* keys = on_track ? track_keys : browse_keys;
    const char* const* actions = on_track ? track_actions : browse_actions;

    const int row_y = py + 26;
    const int row_step = 11;
    const size_t rows = on_track ? 10 : 9;
    for (size_t i = 0; i < rows; ++i) {
        const int y = row_y + static_cast<int>(i) * row_step;
        drawText(px + 14, y, keys[i], COLOR_YELLOW);
        drawText(px + 110, y, actions[i], COLOR_TEXT_BRIGHT);
    }
}

bool SatPage::handleInput(AppKeyCode key) {
    if (help_) {
        if (key == APPKEY_H || key == APPKEY_ESC) {
            help_ = false;
            return true;
        }
        return true;
    }

    if (freq_editing_) {
        if (key >= APPKEY_0 && key <= APPKEY_9) {
            if (freq_input_.size() < 9) freq_input_.push_back(
                static_cast<char>('0' + (key - APPKEY_0)));
            return true;
        }
        if (key == APPKEY_DOT) {
            if (freq_input_.find('.') == std::string::npos && !freq_input_.empty()) {
                freq_input_.push_back('.');
            }
            return true;
        }
        if (key == APPKEY_BACKSPACE) {
            if (!freq_input_.empty()) freq_input_.pop_back();
            return true;
        }
        if (key == APPKEY_ESC) {
            freq_editing_ = false;
            start_after_edit_ = false;
            freq_input_.clear();
            return true;
        }
        if (key == APPKEY_ENTER) {
            if (freq_input_.empty()) {
                freq_editing_ = false;
                return true;
            }
            const double mhz = std::strtod(freq_input_.c_str(), nullptr);
            const double hz = mhz * 1e6;
            if (hz >= 20000000.0 && hz <= 1800000000.0) {
                setNominalFrequency(static_cast<uint32_t>(std::llround(hz)));
                freq_editing_ = false;
                freq_input_.clear();
                const bool launch = start_after_edit_;
                start_after_edit_ = false;
                if (launch && !tracking_) {
                    startTracking();
                } else if (tracking_) {
                    applied_hz_ = dopplerFrequency(
                        static_cast<double>(std::time(nullptr)));
                    sdr_.setFrequency(applied_hz_);
                }
            } else {
                freq_input_.clear();  // out of range: start again
            }
            return true;
        }
        return true;
    }

    const int count = static_cast<int>(catalog_.satellites.size());
    if (view_ == View::Image) {
        switch (key) {
            case APPKEY_L:
                view_ = View::Track;
                return true;
            case APPKEY_U:
                if (!lrpt_path_.empty()) {
                    std::remove(lrpt_path_.c_str());
                    lrpt_path_.clear();
                    lrpt_status_ = "IQ RECORDING DELETED";
                    lrpt_status_until_ = std::time(nullptr) + 5.0;
                }
                return true;
            case APPKEY_H:
                help_ = true;
                return true;
            case APPKEY_T:
            case APPKEY_ENTER:
            case APPKEY_ESC:
                if (lrpt_waiting_) {
                    lrpt_waiting_ = false;
                    stopTracking(false);
                    lrpt_status_.clear();
                } else {
                    stopTracking();
                }
                view_ = View::List;
                return true;
            default:
                return true;
        }
    }
    if (view_ == View::Track) {
        switch (key) {
            case APPKEY_T:
                if (lrpt_waiting_) {
                    lrpt_waiting_ = false;
                    stopTracking(false);
                    lrpt_status_.clear();
                    view_ = View::List;
                } else if (!tracking_ && !track_error_.empty()) {
                    startTracking();
                } else {
                    stopTracking();
                    view_ = View::Sky;
                }
                return true;
            case APPKEY_U:
                if (lrpt_mode_ && tracking_) discardLrptRecording(true);
                return true;
            case APPKEY_ENTER:
                stopTracking();
                view_ = View::Sky;
                return true;
            case APPKEY_L:
                if (lrpt_mode_) view_ = View::Image;
                return true;
            case APPKEY_D:
                demod_mode_ = (demod_mode_ + 1) % 3;
                applyDemodSettings();
                saveSatConfig();
                return true;
            case APPKEY_P:
                doppler_ = !doppler_;
                saveSatConfig();
                return true;
            case APPKEY_SPACE:
                audio_muted_.store(!audio_muted_.load());
                return true;
            case APPKEY_A:
                audio_agc_ = !audio_agc_;
                applyDemodSettings();
                saveSatConfig();
                return true;
            case APPKEY_G:
                agc_ = !agc_;
                if (tracking_) {
                    sdr_.setAGCMode(agc_);
                    if (!agc_) sdr_.setGain(gain_tenths_);
                }
                saveSatConfig();
                return true;
            case APPKEY_PLUS:
            case APPKEY_MINUS:
                gain_tenths_ = std::max(0, std::min(496,
                    gain_tenths_ + (key == APPKEY_PLUS ? 10 : -10)));
                agc_ = false;
                if (tracking_) {
                    sdr_.setAGCMode(false);
                    sdr_.setGain(gain_tenths_);
                }
                saveSatConfig();
                return true;
            case APPKEY_H:
                help_ = true;
                return true;
            case APPKEY_0:
            case APPKEY_1:
            case APPKEY_2:
            case APPKEY_3:
            case APPKEY_4:
            case APPKEY_5:
            case APPKEY_6:
            case APPKEY_7:
            case APPKEY_8:
            case APPKEY_9:
            case APPKEY_DOT:
                freq_editing_ = true;
                start_after_edit_ = false;
                freq_input_.clear();
                return handleInput(key);
            case APPKEY_ESC:
                if (lrpt_waiting_) {
                    lrpt_waiting_ = false;
                    stopTracking(false);
                    lrpt_status_.clear();
                } else {
                    stopTracking();
                }
                view_ = View::List;
                return true;
            default:
                return true;
        }
    }

    switch (key) {
        case APPKEY_DOWN:
            if (count > 0) selected_ = (selected_ + 1) % count;
            return true;
        case APPKEY_UP:
            if (count > 0) selected_ = (selected_ + count - 1) % count;
            return true;
        case APPKEY_ENTER:
            view_ = view_ == View::List ? View::Sky : View::List;
            return true;
        case APPKEY_T:
            if (count > 0) startTracking();
            return true;
        case APPKEY_S:
            startFetch();
            return true;
        case APPKEY_H:
            help_ = true;
            return true;
        case APPKEY_I:
            if (view_ == View::Sky) {
                sky_heading_up_ = !sky_heading_up_;
                saveSatConfig();
                return true;
            }
            return false;
        case APPKEY_0:
            if (view_ == View::Sky) {
                // Compass calibration, like the ADSB radar: point the top
                // edge north, then press 0. The offset is shared with ADSB.
                if (compass_enabled_ && imu_.available() && imu_.hasHeading()) {
                    float offset = std::fmod(
                        imu_.offsetDeg() - imu_.heading(), 360.0f);
                    if (offset < 0.0f) offset += 360.0f;
                    imu_.setOffsetDeg(offset);
                    imu_.resetSmoothing();
                    sky_rotation_ = 0.0f;
                    auto& data = AppConfig::instance().data();
                    if (!data.contains("imu") || !data["imu"].is_object()) {
                        data["imu"] = nlohmann::json::object();
                    }
                    data["imu"]["offset_deg"] = imu_.offsetDeg();
                    AppConfig::instance().save();
                    std::cout << "SatPage: compass zeroed, offset " << offset
                              << " deg" << std::endl;
                }
                return true;
            }
            freq_editing_ = true;
            start_after_edit_ = false;
            freq_input_.clear();
            return handleInput(key);
        case APPKEY_1:
        case APPKEY_2:
        case APPKEY_3:
        case APPKEY_4:
        case APPKEY_5:
        case APPKEY_6:
        case APPKEY_7:
        case APPKEY_8:
        case APPKEY_9:
        case APPKEY_DOT:
            freq_editing_ = true;
            freq_input_.clear();
            return handleInput(key);
        case APPKEY_ESC:
            if (view_ == View::Sky) {
                view_ = View::List;
                return true;
            }
            return false;  // PageManager opens the page menu
        default:
            return false;
    }
}
