#include "pages/esp_spectrum_page.h"

#include "app_config.h"
#include "ui/ui_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 170;
constexpr int kSpectrumH = 92;
constexpr int kAxisY = 92;
constexpr int kAxisH = 12;
constexpr int kWaterfallY = 104;
constexpr int kWaterfallH = 52;
constexpr int kStatusY = 156;
constexpr int kCharW = 7;

constexpr float kRenderInterval = 1.0f / 15.0f;
constexpr float kDbSpan = 60.0f;
constexpr float kHoldDecayDbPerS = 1.5f;
constexpr float kNoData = -200.0f;

// Where the ESP32 family was measured to receive, with a little margin.
constexpr int kMinMhz = 1850;
constexpr int kMaxMhz = 2850;
constexpr int kDefaultMhz = 2442;
// Default gain. The hardware AGC settles on Wi-Fi packets and lifts the noise
// floor by some 12 dB, which hides weaker signals.
constexpr int kDefaultManualGain = 50;
constexpr uint32_t kSpans[] = {16000000, 40000000, 80000000};
constexpr int kSpanCount = 3;

constexpr uint16_t kPaper = 0xFD80;
constexpr uint16_t kInk = 0x28C0;
constexpr uint16_t kDimBrown = 0x7A80;
constexpr uint16_t kGridBrown = 0xC420;
constexpr uint16_t kOrange = 0xA200;
constexpr uint16_t kPanelAmber = 0xE4C0;

uint16_t lerp565(uint16_t a, uint16_t b, float t) {
    const auto mix = [t](int from, int to) {
        return from + static_cast<int>(std::lround((to - from) * t));
    };
    return static_cast<uint16_t>(
        (mix((a >> 11) & 0x1F, (b >> 11) & 0x1F) << 11) |
        (mix((a >> 5) & 0x3F, (b >> 5) & 0x3F) << 5) |
        mix(a & 0x1F, b & 0x1F));
}

int spanIndex(uint32_t rate) {
    for (int i = 0; i < kSpanCount; ++i) {
        if (kSpans[i] == rate) return i;
    }
    return kSpanCount - 1;
}

int textWidth(const std::string& text) {
    return static_cast<int>(text.size()) * kCharW;
}

}  // namespace

EspSpectrumPage::EspSpectrumPage(Framebuffer& fb, SDRController& sdr)
    : fb_(fb), sdr_(sdr), ui_(fb) {
    settings_.gain = kDefaultManualGain;
    resetTraces();
}

EspSpectrumPage::~EspSpectrumPage() { cleanup(); }

bool EspSpectrumPage::init() {
    loadConfig();
    return true;
}

void EspSpectrumPage::cleanup() { device_.stop(); }

void EspSpectrumPage::loadConfig() {
    const auto& data = AppConfig::instance().data();
    const auto it = data.find("esp32");
    if (it == data.end() || !it->is_object()) return;
    const auto number = [&](const char* key, int fallback) {
        const auto v = it->find(key);
        return v != it->end() && v->is_number_integer() ? v->get<int>()
                                                        : fallback;
    };
    const auto flag = [&](const char* key, bool fallback) {
        const auto v = it->find(key);
        return v != it->end() && v->is_boolean() ? v->get<bool>() : fallback;
    };
    settings_.frequency_mhz = static_cast<unsigned>(
        std::clamp(number("frequency_mhz", kDefaultMhz), kMinMhz, kMaxMhz));
    settings_.rate_hz =
        kSpans[spanIndex(static_cast<uint32_t>(number("span_hz", 80000000)))];
    settings_.gain = std::clamp(number("gain", kDefaultManualGain), -1, 127);
    settings_.peak_detector = flag("peak_detector", true);
    max_hold_ = flag("max_hold", true);
    overlay_ = static_cast<Overlay>(std::clamp(number("overlay", 0), 0, 3));
    const auto port = it->find("port");
    if (port != it->end() && port->is_string()) port_ = port->get<std::string>();
}

void EspSpectrumPage::saveConfig() const {
    auto& data = AppConfig::instance().data();
    if (!data.contains("esp32") || !data["esp32"].is_object()) {
        data["esp32"] = nlohmann::json::object();
    }
    auto& esp = data["esp32"];
    esp["frequency_mhz"] = settings_.frequency_mhz;
    esp["span_hz"] = settings_.rate_hz;
    esp["gain"] = settings_.gain;
    esp["peak_detector"] = settings_.peak_detector;
    esp["max_hold"] = max_hold_;
    esp["overlay"] = static_cast<int>(overlay_);
    esp["port"] = port_;
    AppConfig::instance().save();
}

void EspSpectrumPage::onEnter() {
    std::cout << "EspSpectrumPage: Entering" << std::endl;
    // This page does not use the RTL-SDR; do not leave it streaming.
    if (sdr_.isCapturing()) sdr_.stopCapture();
    entry_.clear();
    help_visible_ = false;
    paused_ = false;
    resetTraces();
    device_.start(port_, settings_);
}

void EspSpectrumPage::onExit() {
    std::cout << "EspSpectrumPage: Exiting" << std::endl;
    device_.stop();
    saveConfig();
}

void EspSpectrumPage::resetTraces() {
    row_db_.assign(kWidth, kNoData);
    hold_db_.assign(kWidth, kNoData);
    waterfall_.assign(static_cast<size_t>(kWidth) * kWaterfallH,
                      ui::retro() ? kPaper : COLOR_BG_DARK);
    have_data_ = false;
    since_spectrum_ = 0.0f;
}

void EspSpectrumPage::toast(const std::string& text) {
    toast_ = text;
    toast_until_ = std::chrono::steady_clock::now() +
                   std::chrono::milliseconds(1500);
}

void EspSpectrumPage::applySettings() {
    paused_ = false;
    resetTraces();
    device_.configure(settings_);
}

void EspSpectrumPage::tune(int mhz) {
    const auto target =
        static_cast<unsigned>(std::clamp(mhz, kMinMhz, kMaxMhz));
    if (target == settings_.frequency_mhz) return;
    settings_.frequency_mhz = target;
    applySettings();
}

void EspSpectrumPage::changeSpan(int direction) {
    const int current = spanIndex(settings_.rate_hz);
    const int next = std::clamp(current + direction, 0, kSpanCount - 1);
    if (next == current) return;
    settings_.rate_hz = kSpans[next];
    applySettings();
}

void EspSpectrumPage::changeGain(int delta) {
    const int max = device_.status().gain_max;
    const int from = settings_.gain < 0 ? kDefaultManualGain : settings_.gain;
    settings_.gain = std::clamp(from + delta, 0, max);
    applySettings();
    toast("GAIN " + std::to_string(settings_.gain) + "/" + std::to_string(max));
}

bool EspSpectrumPage::handleInput(AppKeyCode key) {
    if (help_visible_) {
        if (key == APPKEY_H || key == APPKEY_ESC) help_visible_ = false;
        return true;
    }
    if (key >= APPKEY_0 && key <= APPKEY_9) {
        if (entry_.size() < 4) {
            entry_ += static_cast<char>('0' + (key - APPKEY_0));
        }
        return true;
    }
    if (!entry_.empty()) {
        if (key == APPKEY_BACKSPACE) {
            entry_.pop_back();
            return true;
        }
        if (key == APPKEY_ESC) {
            entry_.clear();
            return true;
        }
        if (key == APPKEY_ENTER) {
            const int mhz = std::atoi(entry_.c_str());
            entry_.clear();
            if (mhz < kMinMhz || mhz > kMaxMhz) {
                toast("1850-2850 MHZ");
            } else {
                tune(mhz);
            }
            return true;
        }
    }

    const int center = static_cast<int>(settings_.frequency_mhz);
    const int step = static_cast<int>(settings_.rate_hz / 8000000);
    switch (key) {
        case APPKEY_LEFT:
            tune(center - step);
            return true;
        case APPKEY_RIGHT:
            tune(center + step);
            return true;
        case APPKEY_UP:
            changeSpan(-1);
            return true;
        case APPKEY_DOWN:
            changeSpan(1);
            return true;
        case APPKEY_PLUS:
            changeGain(5);
            return true;
        case APPKEY_MINUS:
            changeGain(-5);
            return true;
        case APPKEY_G:
            if (settings_.gain < 0) {
                changeGain(0);
            } else {
                settings_.gain = -1;
                applySettings();
                toast("GAIN AUTO");
            }
            return true;
        case APPKEY_D:
            settings_.peak_detector = !settings_.peak_detector;
            applySettings();
            toast(settings_.peak_detector ? "DETECTOR PEAK" : "DETECTOR MEAN");
            return true;
        case APPKEY_P:
            max_hold_ = !max_hold_;
            std::fill(hold_db_.begin(), hold_db_.end(), kNoData);
            toast(max_hold_ ? "MAX HOLD ON" : "MAX HOLD OFF");
            return true;
        case APPKEY_L: {
            static const char* const names[] = {"WI-FI CHANNELS",
                                                "ZIGBEE CHANNELS",
                                                "BLE ADVERTISING",
                                                "CHANNELS OFF"};
            const int next = (static_cast<int>(overlay_) + 1) % 4;
            overlay_ = static_cast<Overlay>(next);
            toast(names[next]);
            return true;
        }
        case APPKEY_SPACE:
            paused_ = !paused_;
            return true;
        case APPKEY_ENTER:
            settings_.rate_hz = kSpans[kSpanCount - 1];
            settings_.frequency_mhz = kDefaultMhz;
            applySettings();
            return true;
        case APPKEY_H:
            help_visible_ = true;
            return true;
        default:
            return false;
    }
}

void EspSpectrumPage::onVolumeChanged(int percent) {
    toast(percent >= 0 ? "VOL " + std::to_string(percent) + "%" : "NO VOL");
}

void EspSpectrumPage::update(float delta_time) {
    render_accum_ += delta_time;
    since_spectrum_ += delta_time;
    if (render_accum_ < kRenderInterval) return;
    render_accum_ = 0.0f;

    espsdr::Spectrum spectrum;
    // Always collect, so a pause does not end in one huge merged frame.
    if (device_.takeSpectrum(spectrum) && !paused_ &&
        spectrum.frequency_mhz == settings_.frequency_mhz &&
        spectrum.rate_hz == settings_.rate_hz) {
        consume(spectrum, since_spectrum_);
        since_spectrum_ = 0.0f;
    }
    draw();
}

void EspSpectrumPage::consume(const espsdr::Spectrum& spectrum,
                              float elapsed) {
    const size_t bins = spectrum.dbfs.size();
    if (bins == 0) return;
    for (int x = 0; x < kWidth; ++x) {
        const size_t begin = static_cast<size_t>(x) * bins / kWidth;
        const size_t end =
            std::max(begin + 1, static_cast<size_t>(x + 1) * bins / kWidth);
        row_db_[x] = *std::max_element(
            spectrum.dbfs.begin() + static_cast<std::ptrdiff_t>(begin),
            spectrum.dbfs.begin() + static_cast<std::ptrdiff_t>(end));
        hold_db_[x] =
            std::max(row_db_[x], hold_db_[x] - kHoldDecayDbPerS * elapsed);
    }

    // Follow the noise floor slowly. The lower quartile stays on the noise
    // even while a 40 MHz Wi-Fi channel fills half the view.
    std::vector<float> sorted = row_db_;
    std::nth_element(sorted.begin(), sorted.begin() + kWidth / 4, sorted.end());
    const float target = sorted[kWidth / 4] - 8.0f;
    floor_db_ = have_data_ ? 0.95f * floor_db_ + 0.05f * target : target;
    have_data_ = true;

    std::memmove(waterfall_.data() + kWidth, waterfall_.data(),
                 static_cast<size_t>(kWidth) * (kWaterfallH - 1) *
                     sizeof(uint16_t));
    for (int x = 0; x < kWidth; ++x) {
        waterfall_[x] = heatColor((row_db_[x] - floor_db_) / kDbSpan);
    }
}

uint16_t EspSpectrumPage::heatColor(float level) const {
    level = std::clamp(level, 0.0f, 1.0f);
    if (ui::retro()) return lerp565(kPaper, kInk, std::pow(level, 1.25f));
    static constexpr uint16_t stops[] = {0x0000, 0x0010, 0x001F, 0x03FF,
                                         0x07E0, 0xFFE0, 0xFC00, 0xF800};
    constexpr int last = static_cast<int>(sizeof(stops) / sizeof(stops[0])) - 1;
    const float position = level * last;
    const int index = std::min(last - 1, static_cast<int>(position));
    return lerp565(stops[index], stops[index + 1], position - index);
}

int EspSpectrumPage::xForMhz(double mhz) const {
    const double span = settings_.rate_hz / 1e6;
    const double start = settings_.frequency_mhz - span / 2.0;
    return static_cast<int>(std::lround((mhz - start) / span * kWidth));
}

int EspSpectrumPage::yForDb(float db) const {
    const float level = std::clamp((db - floor_db_) / kDbSpan, 0.0f, 1.0f);
    return kSpectrumH - 1 - static_cast<int>(level * (kSpectrumH - 3));
}

void EspSpectrumPage::draw() {
    const espsdr::Status status = device_.status();
    fb_.clear(ui::retro() ? kPaper : COLOR_BG_DARK);
    for (int i = 1; i <= 3; ++i) {
        for (int x = 0; x < kWidth; x += 4) {
            fb_.fillRect(x, i * kSpectrumH / 4, 2, 1,
                         ui::retro() ? kGridBrown : COLOR_GRID);
        }
    }
    drawChannels();
    if (have_data_) drawTraces();
    drawAxis();
    drawWaterfall();
    if (status.state != espsdr::State::Streaming && !paused_) {
        drawNoSignal(status);
    }
    drawStatusBar(status);
    if (help_visible_) drawHelp();
    fb_.update();
}

void EspSpectrumPage::drawChannels() {
    if (overlay_ == Overlay::Off) return;
    struct Channel {
        int number;
        int mhz;
    };
    std::vector<Channel> channels;
    if (overlay_ == Overlay::Wifi) {
        for (int n = 1; n <= 13; ++n) channels.push_back({n, 2407 + 5 * n});
        channels.push_back({14, 2484});
    } else if (overlay_ == Overlay::Zigbee) {
        for (int n = 11; n <= 26; ++n) channels.push_back({n, 2350 + 5 * n});
    } else {
        channels = {{37, 2402}, {38, 2426}, {39, 2480}};
    }
    const uint16_t line = ui::retro() ? kGridBrown : COLOR_GRID;
    const uint16_t text = ui::retro() ? kDimBrown : COLOR_TEXT_DIM;
    for (const Channel& channel : channels) {
        const int x = xForMhz(channel.mhz);
        if (x < 0 || x >= kWidth) continue;
        const std::string label = std::to_string(channel.number);
        const int w = textWidth(label);
        fb_.fillRect(x, 11, 1, kSpectrumH - 11, line);
        ui_.drawText(std::clamp(x - w / 2, 0, kWidth - w), 2, label.c_str(),
                     text);
    }
}

void EspSpectrumPage::drawTraces() {
    const auto curve = [&](const std::vector<float>& values, uint16_t color) {
        for (int x = 1; x < kWidth; ++x) {
            fb_.drawLine(x - 1, yForDb(values[x - 1]), x, yForDb(values[x]),
                         color);
        }
    };
    if (max_hold_) curve(hold_db_, ui::retro() ? kOrange : COLOR_RED);
    curve(row_db_, ui::retro() ? kInk : COLOR_YELLOW);
    drawPeak();
}

void EspSpectrumPage::drawPeak() {
    const auto& trace = max_hold_ ? hold_db_ : row_db_;
    const auto peak = std::max_element(trace.begin(), trace.end());
    if (*peak < floor_db_ + 22.0f) return;
    const int x = static_cast<int>(peak - trace.begin());
    const double span = settings_.rate_hz / 1e6;
    const double mhz =
        settings_.frequency_mhz - span / 2.0 + (x + 0.5) * span / kWidth;
    char label[32];
    std::snprintf(label, sizeof(label), "%.1f %.0fdB", mhz, *peak);
    const int w = textWidth(label);
    const int lx = std::clamp(x - w / 2, 1, kWidth - w - 1);
    const int ly = std::max(12, yForDb(*peak) - 11);
    fb_.fillRect(lx - 1, ly - 1, w + 2, 10, ui::retro() ? kInk : COLOR_BLACK);
    ui_.drawText(lx, ly, label, ui::retro() ? kPaper : COLOR_YELLOW);
}

void EspSpectrumPage::drawAxis() {
    const bool retro = ui::retro();
    fb_.fillRect(0, kAxisY, kWidth, kAxisH, retro ? kPanelAmber : 0x0841);
    fb_.fillRect(0, kAxisY, kWidth, 1, retro ? kGridBrown : COLOR_GRID);
    const int center = static_cast<int>(settings_.frequency_mhz);
    const int half = static_cast<int>(settings_.rate_hz / 2000000);
    for (int i = 0; i <= 4; ++i) {
        const std::string label = std::to_string(center - half + i * half / 2);
        const int x = i * (kWidth - 1) / 4;
        fb_.fillRect(x, kAxisY, 1, 3, retro ? kDimBrown : COLOR_TEXT_DIM);
        ui_.drawText(
            std::clamp(x - textWidth(label) / 2, 0, kWidth - textWidth(label)),
            kAxisY + 3, label.c_str(), retro ? kDimBrown : COLOR_TEXT_DIM);
    }
}

void EspSpectrumPage::drawWaterfall() {
    if (static_cast<size_t>(fb_.getWidth()) == static_cast<size_t>(kWidth) &&
        fb_.getHeight() >= kWaterfallY + kWaterfallH) {
        std::memcpy(fb_.pixels() + static_cast<size_t>(kWaterfallY) * kWidth,
                    waterfall_.data(), waterfall_.size() * sizeof(uint16_t));
        return;
    }
    for (int y = 0; y < kWaterfallH; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            fb_.drawPixel(x, kWaterfallY + y, waterfall_[y * kWidth + x]);
        }
    }
}

void EspSpectrumPage::drawNoSignal(const espsdr::Status& status) {
    // Retuning takes a moment; only a missing first connection needs text.
    const char* title = "CONNECTING...";
    std::string detail = status.port;
    const char* hint = "";
    if (status.state == espsdr::State::Searching) {
        title = "ESP32 NOT FOUND";
        detail = "CONNECT THE BOARD'S PORT MARKED USB";
        hint = "NEEDS THE ESP-SDR FIRMWARE";
    } else if (status.state == espsdr::State::Error) {
        title = "ESP32 ERROR";
        detail = status.error;
        hint = "RETRYING...";
    }
    const bool retro = ui::retro();
    fb_.fillRect(20, 28, kWidth - 40, 50, retro ? kPanelAmber : COLOR_DIALOG_BG);
    fb_.drawRect(20, 28, kWidth - 40, 50, retro ? kInk : COLOR_DIALOG_BORDER);
    const auto centered = [&](int y, const std::string& text, uint16_t color) {
        ui_.drawText((kWidth - textWidth(text)) / 2, y, text.c_str(), color);
    };
    centered(34, title, retro ? kInk : COLOR_YELLOW);
    centered(49, detail, retro ? kInk : COLOR_TEXT_BRIGHT);
    centered(63, hint, retro ? kDimBrown : COLOR_TEXT_BRIGHT);
}

void EspSpectrumPage::drawStatusBar(const espsdr::Status& status) {
    const bool retro = ui::retro();
    const uint16_t bright = retro ? kPaper : COLOR_TEXT_BRIGHT;
    const uint16_t accent = retro ? kPaper : COLOR_YELLOW;
    fb_.fillRect(0, kStatusY, kWidth, kHeight - kStatusY,
                 retro ? kInk : COLOR_STATUSBAR);
    const int y = kStatusY + 3;

    if (!entry_.empty()) {
        ui_.drawText(2, y, ("TUNE " + entry_ + "_ MHZ   ENTER").c_str(), accent);
        return;
    }
    char left[40];
    std::snprintf(left, sizeof(left), "%uM SPAN %uM", settings_.frequency_mhz,
                  static_cast<unsigned>(settings_.rate_hz / 1000000));
    ui_.drawText(2, y, left, bright);

    if (!toast_.empty() && std::chrono::steady_clock::now() < toast_until_) {
        ui_.drawText(kWidth - 2 - textWidth(toast_), y, toast_.c_str(), accent);
        return;
    }
    const std::string gain =
        settings_.gain < 0 ? "AUTO" : "G" + std::to_string(settings_.gain);
    char right[48];
    std::snprintf(right, sizeof(right), "%s %s %s", gain.c_str(),
                  settings_.peak_detector ? "PEAK" : "MEAN",
                  paused_ ? "PAUSED" : "");
    ui_.drawText(130, y, right, paused_ ? accent : bright);
    if (!paused_ && status.state == espsdr::State::Streaming) {
        // Share of the airtime that actually went into an FFT.
        char coverage[24];
        std::snprintf(coverage, sizeof(coverage), "COV %.1f%%",
                      status.coverage * 100.0f);
        ui_.drawText(kWidth - 2 - textWidth(coverage), y, coverage, bright);
    }
}

void EspSpectrumPage::drawHelp() {
    static const char* const rows[][2] = {
        {"LEFT/RIGHT", "TUNE"},
        {"UP/DOWN", "SPAN 16 / 40 / 80 MHZ"},
        {"0-9 ENTER", "TUNE TO MHZ"},
        {"ENTER", "WHOLE 2.4 GHZ BAND"},
        {"G", "GAIN AUTO / MANUAL"},
        {"+ / -", "MANUAL GAIN"},
        {"D", "DETECTOR PEAK / MEAN"},
        {"P", "MAX HOLD"},
        {"L", "WI-FI / ZIGBEE / BLE / OFF"},
        {"SPACE", "PAUSE"},
        {"TAB", "MENU"},
        {"HOLD ESC", "EXIT"},
        {"H", "CLOSE"},
    };
    const bool retro = ui::retro();
    fb_.fillRect(20, 4, kWidth - 40, kHeight - 8,
                 retro ? kPaper : COLOR_DIALOG_BG);
    fb_.drawRect(20, 4, kWidth - 40, kHeight - 8,
                 retro ? kInk : COLOR_DIALOG_BORDER);
    const std::string title = "2.4 GHZ ANALYZER HELP";
    ui_.drawText((kWidth - textWidth(title)) / 2, 10, title.c_str(),
                 retro ? kInk : COLOR_YELLOW);
    int y = 26;
    for (const auto& row : rows) {
        ui_.drawText(30, y, row[0], retro ? kInk : COLOR_YELLOW);
        ui_.drawText(112, y, row[1], retro ? kDimBrown : COLOR_TEXT_BRIGHT);
        y += 10;
    }
}
