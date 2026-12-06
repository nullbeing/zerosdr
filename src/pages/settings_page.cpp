// Copyright 2026 zeroSDR contributors
#include "pages/settings_page.h"

#include "ui/ui_theme.h"

#include "app_config.h"
#include "font.h"
#include "system_volume.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace {

constexpr const char* kBacklightPath = "/sys/class/backlight/backlight/brightness";
constexpr const char* kBacklightMaxPath = "/sys/class/backlight/backlight/max_brightness";

struct MapProvider {
    const char* key;
    const char* label;
};

constexpr MapProvider kMapProviders[] = {
    {"esri_dark", "Esri Dark"},
    {"esri_imagery", "Esri Sat"},
    {"osm", "OpenStreetMap"},
    {"amap", "AMap"},
};
constexpr int kMapProviderCount =
    static_cast<int>(sizeof(kMapProviders) / sizeof(kMapProviders[0]));

struct AprsRegion {
    const char* label;
    uint32_t frequency_hz;
};

constexpr AprsRegion kAprsRegions[] = {
    {"China 144.640", 144640000u},
    {"Europe 144.800", 144800000u},
    {"US 144.390", 144390000u},
};
constexpr int kAprsRegionCount =
    static_cast<int>(sizeof(kAprsRegions) / sizeof(kAprsRegions[0]));

int readNumber(const char* path, int fallback) {
    std::ifstream in(path);
    int value = 0;
    if (!(in >> value)) return fallback;
    return value;
}

void writeNumber(const char* path, int value) {
    std::ofstream out(path);
    if (out) out << value;
}

int nearestAprsRegion(uint32_t frequency_hz) {
    for (int i = 0; i < kAprsRegionCount; ++i) {
        if (kAprsRegions[i].frequency_hz == frequency_hz) return i;
    }
    return 0;
}

int indexOfProvider(const std::string& key) {
    for (int i = 0; i < kMapProviderCount; ++i) {
        if (key == kMapProviders[i].key) return i;
    }
    return 0;
}

constexpr uint16_t rgb565(int r, int g, int b) {
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) |
                                 (b >> 3));
}

uint16_t mix565(uint16_t a, uint16_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const int ar = ((a >> 11) & 0x1F) << 3;
    const int ag = ((a >> 5) & 0x3F) << 2;
    const int ab = (a & 0x1F) << 3;
    const int br = ((b >> 11) & 0x1F) << 3;
    const int bg = ((b >> 5) & 0x3F) << 2;
    const int bb = (b & 0x1F) << 3;
    const int r = static_cast<int>(ar + (br - ar) * t);
    const int g = static_cast<int>(ag + (bg - ag) * t);
    const int bl = static_cast<int>(ab + (bb - ab) * t);
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) |
                                 (bl >> 3));
}

// Modern settings palette: graphite with a cyan accent and amber values.
constexpr uint16_t kBgTop = rgb565(7, 10, 15);
constexpr uint16_t kBgBottom = rgb565(11, 17, 25);
constexpr uint16_t kHeader = rgb565(8, 12, 18);
constexpr uint16_t kHair = rgb565(28, 42, 54);
constexpr uint16_t kTextColor = rgb565(204, 216, 228);
constexpr uint16_t kDimColor = rgb565(112, 128, 144);
constexpr uint16_t kAccent = rgb565(83, 199, 240);
constexpr uint16_t kAccentDim = rgb565(58, 122, 148);
constexpr uint16_t kValueColor = rgb565(255, 196, 92);
constexpr uint16_t kValueBright = rgb565(255, 216, 138);
constexpr uint16_t kSelColor = rgb565(14, 37, 51);
constexpr uint16_t kPanelColor = rgb565(12, 19, 27);
constexpr uint16_t kGreen = rgb565(123, 216, 160);
constexpr uint16_t kWhite = rgb565(240, 246, 252);

}  // namespace

SettingsPage::SettingsPage(Framebuffer& fb) : fb_(fb) {}

const std::vector<std::string>& SettingsPage::menuPages() {
    static const std::vector<std::string> pages = {
        "SDR", "Spectrum", "RFI", "ADSB", "AIS",
        "APRS", "ACARS", "FAX", "Scanner", "DAB+",
    };
    return pages;
}

bool SettingsPage::init() {
    loadConfig();
    return true;
}

void SettingsPage::cleanup() {}

void SettingsPage::onEnter() {
    loadConfig();
    volume_percent_ = systemVolumeRefresh();
    backlight_ = backlightValue();
    selected_ = 0;
    editing_ = false;
    buildItems();
    while (selected_ < static_cast<int>(items_.size()) &&
           items_[selected_].header) {
        ++selected_;
    }
    if (selected_ >= static_cast<int>(items_.size())) selected_ = 0;
    dirty_ = true;
    render();
}

void SettingsPage::onExit() {
    if (editing_) commitEdit();
    saveConfig();
}

void SettingsPage::loadConfig() {
    hidden_.clear();
    auto& data = AppConfig::instance().data();

    const auto menu = data.find("menu");
    if (menu != data.end() && menu->is_object()) {
        const auto list = menu->find("hidden");
        if (list != menu->end() && list->is_array()) {
            for (const auto& entry : *list) {
                if (entry.is_string()) hidden_.push_back(entry.get<std::string>());
            }
        }
    }

    const auto adsb = data.find("adsb");
    if (adsb != data.end() && adsb->is_object()) {
        latitude_ = adsb->value("observer_latitude", latitude_);
        longitude_ = adsb->value("observer_longitude", longitude_);
    }

    const auto map = data.find("map");
    if (map != data.end() && map->is_object()) {
        map_provider_ = indexOfProvider(map->value("provider", "esri_dark"));
        map_enabled_ = true;
    }

    const auto aprs = data.find("aprs");
    if (aprs != data.end() && aprs->is_object()) {
        aprs_region_ = nearestAprsRegion(aprs->value("frequency", 144640000u));
    }

    const auto ui_cfg = data.find("ui");
    if (ui_cfg != data.end() && ui_cfg->is_object()) {
        retro_theme_ = ui_cfg->value("theme", std::string("modern")) == "retro";
    }
    ui::refreshTheme();
}

void SettingsPage::saveConfig() {
    auto& config = AppConfig::instance();
    auto& data = config.data();

    if (!data.contains("menu") || !data["menu"].is_object()) {
        data["menu"] = nlohmann::json::object();
    }
    data["menu"]["hidden"] = hidden_;

    if (!data.contains("system") || !data["system"].is_object()) {
        data["system"] = nlohmann::json::object();
    }
    if (volume_percent_ >= 0) data["system"]["volume"] = volume_percent_;
    if (backlight_ >= 0) data["system"]["backlight"] = backlight_;

    if (!data.contains("adsb") || !data["adsb"].is_object()) {
        data["adsb"] = nlohmann::json::object();
    }
    data["adsb"]["observer_latitude"] = latitude_;
    data["adsb"]["observer_longitude"] = longitude_;
    // Only force manual positioning when the operator actually typed a
    // coordinate here.
    data["adsb"]["manual_override"] =
        location_edited_ || data["adsb"].value("manual_override", false);

    if (!data.contains("map") || !data["map"].is_object()) {
        data["map"] = nlohmann::json::object();
    }
    data["map"]["provider"] = kMapProviders[map_provider_].key;
    data["map"]["enabled"] = true;  // the background is always available

    if (!data.contains("aprs") || !data["aprs"].is_object()) {
        data["aprs"] = nlohmann::json::object();
    }
    data["aprs"]["frequency"] = kAprsRegions[aprs_region_].frequency_hz;

    if (!data.contains("ui") || !data["ui"].is_object()) {
        data["ui"] = nlohmann::json::object();
    }
    data["ui"]["theme"] = retro_theme_ ? "retro" : "modern";

    config.save();
    ui::refreshTheme();
}

bool SettingsPage::isHidden(const std::string& page) const {
    return std::find(hidden_.begin(), hidden_.end(), page) != hidden_.end();
}

void SettingsPage::toggleHidden(const std::string& page) {
    const auto it = std::find(hidden_.begin(), hidden_.end(), page);
    if (it == hidden_.end()) hidden_.push_back(page);
    else hidden_.erase(it);
    saveConfig();
}

int SettingsPage::backlightMax() const {
    return std::max(1, readNumber(kBacklightMaxPath, 100));
}

int SettingsPage::backlightValue() const {
    return readNumber(kBacklightPath, -1);
}

void SettingsPage::applyVolume(int percent) {
    percent = std::clamp(percent, 0, 100);
    if (systemVolumeStep(percent - volume_percent_) < 0) return;
    volume_percent_ = percent;
    saveConfig();
}

void SettingsPage::applyBacklight(int value) {
    const int current = backlightValue();
    if (current >= 0) backlight_ = current;
    const int max = backlightMax();
    value = std::clamp(value, 0, max);
    writeNumber(kBacklightPath, value);
    backlight_ = value;
    saveConfig();
}

void SettingsPage::buildItems() {
    items_.clear();
    const auto header = [&](const char* name) {
        Item item;
        item.kind = Kind::Info;
        item.name = name;
        item.header = true;
        items_.push_back(item);
    };
    const auto row = [&](Kind kind, const char* name) {
        Item item;
        item.kind = kind;
        item.name = name;
        items_.push_back(item);
    };

    header("SYSTEM");
    row(Kind::Backlight, "Backlight");
    row(Kind::Theme, "Theme");

    header("POSITION & MAP");
    row(Kind::Latitude, "Latitude");
    row(Kind::Longitude, "Longitude");
    row(Kind::MapProvider, "Map source");

    header("REGION");
    row(Kind::AprsRegion, "APRS frequency");

    header("MENU ITEMS");
    const auto& pages = menuPages();
    for (size_t i = 0; i < pages.size(); ++i) {
        Item item;
        item.kind = Kind::PageVisibility;
        item.name = pages[i];
        item.page_id = static_cast<int>(i);
        items_.push_back(item);
    }

    header("ABOUT");
    row(Kind::Info, "Version");
}

void SettingsPage::beginEdit(Kind kind) {
    char buffer[32];
    const double value = (kind == Kind::Latitude) ? latitude_ : longitude_;
    std::snprintf(buffer, sizeof(buffer), "%.4f", value);
    edit_buffer_ = buffer;
    edit_kind_ = kind;
    editing_ = true;
    dirty_ = true;
}

void SettingsPage::commitEdit() {
    editing_ = false;
    if (edit_buffer_.empty()) {
        dirty_ = true;
        return;
    }
    char* end = nullptr;
    const double value = std::strtod(edit_buffer_.c_str(), &end);
    if (end != nullptr && *end == '\0' && std::isfinite(value)) {
        if (edit_kind_ == Kind::Latitude) {
            latitude_ = std::clamp(value, -90.0, 90.0);
        } else {
            longitude_ = std::clamp(value, -180.0, 180.0);
        }
        location_edited_ = true;
        saveConfig();
    }
    dirty_ = true;
}

void SettingsPage::update(float delta_time) {
    if (!dirty_) return;
    render_accum_ += delta_time;
    if (render_accum_ < 0.08f) return;
    render_accum_ = 0.0f;
    dirty_ = false;
    render();
}

void SettingsPage::ensureTitleFont() const {
    if (title_font_loaded_) return;
    title_font_loaded_ = true;
    ui::loadRetroText(title_font_, 12);
}

void SettingsPage::drawText(int x, int y, const char* text, uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e) {
            cursor += FONT_6X8_WIDTH + 1;
            continue;
        }
        const uint8_t* glyph = font6x8[c - 0x20];
        for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
            const uint8_t line = glyph[row];
            for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                if (line & (0x80 >> col)) {
                    fb_.drawPixel(cursor + col, y + row, color);
                }
            }
        }
        cursor += FONT_6X8_WIDTH + 1;
    }
}

int SettingsPage::drawValue(int y, const char* text, uint16_t color) {
    const int w = static_cast<int>(std::strlen(text)) * (FONT_6X8_WIDTH + 1) - 1;
    const int x = fb_.getWidth() - 10 - w;
    drawText(x, y, text, color);
    return x;
}

void SettingsPage::drawBar(int x, int y, int w, float value, uint16_t color) {
    value = std::clamp(value, 0.0f, 1.0f);
    fb_.fillRect(x, y, w, 2, 0x2124);
    const int fill = static_cast<int>(value * w);
    if (fill > 0) fb_.fillRect(x, y, fill, 2, color);
}

void SettingsPage::drawIcon(Kind kind, int x, int y, uint16_t color) {
    switch (kind) {
        case Kind::Volume:
            // Speaker with two sound arcs.
            fb_.fillRect(x, y + 2, 2, 4, color);
            fb_.drawLine(x + 2, y + 3, x + 4, y, color);
            fb_.drawLine(x + 2, y + 4, x + 4, y + 7, color);
            fb_.drawLine(x + 4, y, x + 4, y + 7, color);
            fb_.drawPixel(x + 6, y + 2, color);
            fb_.drawPixel(x + 6, y + 5, color);
            break;
        case Kind::Backlight:
            // Sun.
            fb_.fillRect(x + 2, y + 2, 4, 4, color);
            fb_.fillRect(x + 3, y, 1, 1, color);
            fb_.fillRect(x + 3, y + 7, 1, 1, color);
            fb_.fillRect(x, y + 3, 1, 1, color);
            fb_.fillRect(x + 7, y + 3, 1, 1, color);
            break;
        case Kind::Latitude:
        case Kind::Longitude:
            // Map pin.
            fb_.drawRect(x + 1, y, 6, 5, color);
            fb_.drawPixel(x + 3, y + 6, color);
            fb_.drawPixel(x + 3, y + 7, color);
            break;
        case Kind::MapProvider:
        case Kind::MapDim:
            // Folded map.
            fb_.drawRect(x, y + 1, 8, 6, color);
            fb_.drawLine(x + 3, y + 1, x + 3, y + 6, color);
            fb_.drawLine(x + 5, y + 1, x + 5, y + 6, color);
            break;
        case Kind::AprsRegion:
            // Globe.
            fb_.drawRect(x + 1, y, 6, 7, color);
            fb_.fillRect(x + 1, y + 3, 6, 1, color);
            break;
        case Kind::PageVisibility: {
            // Four tiles.
            fb_.fillRect(x, y, 3, 3, color);
            fb_.fillRect(x + 5, y, 3, 3, color);
            fb_.fillRect(x, y + 5, 3, 3, color);
            fb_.fillRect(x + 5, y + 5, 3, 3, color);
            break;
        }
        case Kind::Info:
            // Info dot and stem.
            fb_.fillRect(x + 3, y, 2, 2, color);
            fb_.fillRect(x + 3, y + 3, 2, 5, color);
            break;
    }
}

void SettingsPage::ensureModernFonts() const {
    if (modern_fonts_loaded_) return;
    modern_fonts_loaded_ = true;
    ui::loadRetroDisplay(modern_title_, 15);
    ui::loadRetroText(modern_section_, 8);
    ui::loadRetroText(modern_label_, 9);
    ui::loadRetroDisplay(modern_value_, 9);
    ui::loadRetroText(modern_small_, 7);
    ui::loadRetroDisplay(modern_edit_, 18);
}

void SettingsPage::drawTtf(const TtfText& font, int x, int baseline,
                           const char* text, uint16_t color) {
    if (font.valid()) {
        font.draw(fb_, x, baseline, text, color);
    } else {
        drawText(x, baseline - (FONT_6X8_HEIGHT - 1), text, color);
    }
}

void SettingsPage::drawSmall(int x, int baseline, const char* text,
                             uint16_t color) {
    // The original bitmap small face, kept for the fine print and hints.
    drawText(x, baseline - (FONT_6X8_HEIGHT - 1), text, color);
}

int SettingsPage::smallWidth(const char* text) const {
    return static_cast<int>(std::strlen(text)) * (FONT_6X8_WIDTH + 1) - 1;
}

int SettingsPage::drawModernValue(int row_y, const char* text,
                                  uint16_t color) {
    int tw = 0;
    if (modern_value_.valid()) {
        tw = modern_value_.textWidth(text);
    } else {
        tw = static_cast<int>(std::strlen(text)) * (FONT_6X8_WIDTH + 1) - 1;
    }
    int x = 310 - tw;
    if (x < 126) x = 126;
    drawTtf(modern_value_, x, row_y + 10, text, color);
    return x;
}

void SettingsPage::drawToggle(int x, int y, bool on) {
    constexpr int tw = 24;
    constexpr int th = 10;
    const uint16_t track = on ? rgb565(23, 90, 69) : rgb565(28, 35, 43);
    const uint16_t edge = on ? rgb565(44, 126, 99) : rgb565(42, 51, 64);
    const uint16_t knob = on ? kGreen : rgb565(94, 108, 122);

    // Pill outline, then the inset track.
    fb_.fillRect(x + 1, y, tw - 2, 1, edge);
    fb_.fillRect(x + 1, y + th - 1, tw - 2, 1, edge);
    fb_.fillRect(x, y + 1, 1, th - 2, edge);
    fb_.fillRect(x + tw - 1, y + 1, 1, th - 2, edge);
    fb_.fillRect(x + 1, y + 1, tw - 2, th - 2, track);

    const int kx = on ? x + tw - 9 : x + 1;
    fb_.fillRect(kx + 1, y + 1, 6, th - 2, knob);
    fb_.fillRect(kx + 2, y, 4, 1, knob);
    fb_.fillRect(kx + 2, y + th - 1, 4, 1, knob);
}

void SettingsPage::renderModern() {
    ensureModernFonts();
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();

    // Deep graphite gradient with a quiet header band.
    for (int y = 0; y < h; ++y) {
        const float t = (h > 1) ? static_cast<float>(y) / (h - 1) : 0.0f;
        fb_.fillRect(0, y, w, 1, mix565(kBgTop, kBgBottom, t));
    }
    fb_.fillRect(0, 0, w, 32, kHeader);

    // Header: overline, title, version and a cyan rule.
    fb_.fillRect(10, 7, 2, 20, kAccent);
    drawSmall(18, 11, "SYSTEM CONFIGURATION", kAccentDim);
    const char* version = "v" ZEROSDR_VERSION;
    const int vw = smallWidth(version);
    drawSmall(310 - vw, 11, version, kDimColor);
    drawTtf(modern_title_, 18, 27, "SETTINGS", kWhite);
    fb_.fillRect(0, 32, w, 1, kHair);
    fb_.fillRect(10, 32, 44, 1, kAccentDim);

    const int content_top = 38;
    const int footer_y = 155;
    const int row_h = 13;
    const int visible = (footer_y - content_top) / row_h;

    int first = 0;
    if (selected_ >= visible) first = selected_ - visible + 1;

    for (int i = 0; i < visible; ++i) {
        const int index = first + i;
        if (index >= static_cast<int>(items_.size())) break;
        const Item& item = items_[index];
        const int y = content_top + i * row_h;

        if (item.header) {
            fb_.fillRect(10, y + 5, 3, 3, kAccentDim);
            drawTtf(modern_section_, 18, y + 10, item.name.c_str(),
                    kAccentDim);
            const int tw = modern_section_.valid()
                               ? modern_section_.textWidth(item.name.c_str())
                               : static_cast<int>(item.name.size()) * 7;
            const int lx = 18 + tw + 8;
            if (lx < 310) fb_.fillRect(lx, y + 6, 310 - lx, 1, kHair);
            continue;
        }

        const bool sel = index == selected_;
        if (sel) {
            fb_.fillRect(6, y, 308, 12, kSelColor);
            fb_.fillRect(6, y, 2, 12, kAccent);
        }

        const bool hidden_page =
            item.kind == Kind::PageVisibility && isHidden(item.name);
        const uint16_t label_color =
            sel ? kWhite : (hidden_page ? kDimColor : kTextColor);
        drawTtf(modern_label_, 14, y + 10, item.name.c_str(), label_color);

        char value[48] = "";
        uint16_t value_color = sel ? kValueBright : kValueColor;
        switch (item.kind) {
            case Kind::Backlight:
                if (backlight_ >= 0) {
                    std::snprintf(value, sizeof(value), "%d/%d", backlight_,
                                  backlightMax());
                } else {
                    std::snprintf(value, sizeof(value), "n/a");
                }
                break;
            case Kind::Latitude:
                std::snprintf(value, sizeof(value), "%.4f", latitude_);
                break;
            case Kind::Longitude:
                std::snprintf(value, sizeof(value), "%.4f", longitude_);
                break;
            case Kind::Theme:
                std::snprintf(value, sizeof(value), "%s",
                              retro_theme_ ? "RETRO" : "MODERN");
                value_color = retro_theme_ ? kValueColor : kAccent;
                break;
            case Kind::MapProvider:
                std::snprintf(value, sizeof(value), "%s",
                              kMapProviders[map_provider_].label);
                break;
            case Kind::AprsRegion:
                std::snprintf(value, sizeof(value), "%s",
                              kAprsRegions[aprs_region_].label);
                break;
            case Kind::PageVisibility:
                break;
            case Kind::Info:
                std::snprintf(value, sizeof(value), "v%s", ZEROSDR_VERSION);
                value_color = kDimColor;
                break;
            case Kind::Volume:
            case Kind::MapEnabled:
            case Kind::MapDim:
                break;
        }

        if (item.kind == Kind::PageVisibility) {
            drawToggle(284, y + 1, !isHidden(item.name));
        } else if (value[0] != '\0') {
            drawModernValue(y, value, value_color);
        }
    }

    // Scroll position.
    const int sb_x = 316;
    const int sb_top = content_top;
    const int sb_h = footer_y - content_top - 1;
    fb_.fillRect(sb_x, sb_top, 2, sb_h, kHair);
    const int total = static_cast<int>(items_.size());
    if (total > visible) {
        const int thumb_h = std::max(10, sb_h * visible / total);
        const int max_first = std::max(1, total - visible);
        const int thumb_y = sb_top + (sb_h - thumb_h) * first / max_first;
        fb_.fillRect(sb_x, thumb_y, 2, thumb_h, kAccentDim);
    }

    // Footer key hints.
    fb_.fillRect(0, footer_y, w, 1, kHair);
    drawSmall(10, 166, "UP/DN SELECT  LT/RT CHANGE  ENTER EDIT  ESC",
              kDimColor);

    // Numeric editor.
    if (editing_) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) fb_.blendPixel(x, y, 0x0000, 0.5f);
        }
        const int px = 36;
        const int py = 44;
        const int pw = 248;
        const int ph = 84;
        fb_.fillRect(px, py, pw, ph, kPanelColor);
        fb_.drawRect(px, py, pw, ph, kHair);
        fb_.fillRect(px, py, pw, 2, kAccent);

        const char* label = (edit_kind_ == Kind::Latitude)
                                ? "LATITUDE"
                                : "LONGITUDE";
        drawTtf(modern_section_, px + 12, py + 20, label, kAccent);
        const char* range = (edit_kind_ == Kind::Latitude) ? "-90 .. 90"
                                                           : "-180 .. 180";
        const int rw = smallWidth(range);
        drawSmall(px + pw - 12 - rw, py + 20, range, kDimColor);

        fb_.fillRect(px + 12, py + 52, pw - 24, 1, kHair);
        fb_.fillRect(px + 12, py + 52, 44, 1, kAccentDim);
        drawTtf(modern_edit_, px + 14, py + 47, edit_buffer_.c_str(),
                kValueBright);
        const int iw = modern_edit_.valid()
                           ? modern_edit_.textWidth(edit_buffer_.c_str())
                           : static_cast<int>(edit_buffer_.size()) * 7;
        int cx = px + 14 + iw + 1;
        if (cx > px + pw - 18) cx = px + pw - 18;
        fb_.fillRect(cx, py + 28, 2, 20, kAccent);

        drawSmall(px + 12, py + 72, "ENTER APPLY   ESC CANCEL",
                  kDimColor);
    }
}

void SettingsPage::render() {
    if (!ui::retro()) {
        renderModern();
        fb_.update();
        return;
    }
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();

    // Same visual language as the SDR page: black, thin frame, yellow title,
    // spectrum-coloured section labels, inverse highlight on the selection.
    fb_.clear(COLOR_BLACK);
    fb_.drawRect(1, 1, w - 2, h - 2, COLOR_TEXT_DIM);
    if (ui::retro()) ensureTitleFont();
    if (ui::retro() && title_font_.valid()) {
        title_font_.draw(fb_, 6, 15, "SETTINGS", COLOR_YELLOW);
        const int vw = title_font_.textWidth(ZEROSDR_VERSION);
        title_font_.draw(fb_, w - 10 - vw, 15, ZEROSDR_VERSION,
                         COLOR_TEXT_DIM);
    } else {
        drawText(6, 4, "SETTINGS", COLOR_YELLOW);
        drawValue(4, ZEROSDR_VERSION, COLOR_TEXT_DIM);
    }

    const int top = 22;
    const int row_h = 13;
    const int visible = (h - top - 4) / row_h;

    int first = 0;
    if (selected_ >= visible) first = selected_ - visible + 1;

    for (int i = 0; i < visible; ++i) {
        const int index = first + i;
        if (index >= static_cast<int>(items_.size())) break;
        const Item& item = items_[index];
        const int y = top + i * row_h;

        if (item.header) {
            drawText(6, y, item.name.c_str(), COLOR_SPECTRUM);
            continue;
        }

        const bool sel = index == selected_;
        if (sel) {
            fb_.fillRect(2, y - 2, w - 4, row_h - 1, COLOR_SELECTED);
            drawText(5, y, ">", COLOR_YELLOW);
        }
        drawText(14, y, item.name.c_str(), sel ? COLOR_WHITE : COLOR_TEXT_BRIGHT);

        char value[40] = "";
        switch (item.kind) {
            case Kind::Backlight:
                if (backlight_ >= 0) {
                    std::snprintf(value, sizeof(value), "%d/%d", backlight_,
                                  backlightMax());
                } else {
                    std::snprintf(value, sizeof(value), "n/a");
                }
                break;
            case Kind::Latitude:
                std::snprintf(value, sizeof(value), "%.4f", latitude_);
                break;
            case Kind::Longitude:
                std::snprintf(value, sizeof(value), "%.4f", longitude_);
                break;
            case Kind::Theme:
                std::snprintf(value, sizeof(value), "%s",
                              retro_theme_ ? "RETRO" : "MODERN");
                break;
            case Kind::MapProvider:
                std::snprintf(value, sizeof(value), "%s",
                              kMapProviders[map_provider_].label);
                break;
            case Kind::AprsRegion:
                std::snprintf(value, sizeof(value), "%s",
                              kAprsRegions[aprs_region_].label);
                break;
            case Kind::PageVisibility:
                std::snprintf(value, sizeof(value), "%s",
                              isHidden(item.name) ? "hidden" : "shown");
                break;
            case Kind::Info:
                std::snprintf(value, sizeof(value), "%s", ZEROSDR_VERSION);
                break;
            case Kind::Volume:
            case Kind::MapEnabled:
            case Kind::MapDim:
                break;
        }
        if (value[0]) {
            uint16_t color = sel ? COLOR_WHITE : COLOR_YELLOW;
            if (item.kind == Kind::PageVisibility && isHidden(item.name)) {
                color = COLOR_TEXT_DIM;
            }
            drawValue(y, value, color);
        }
    }


    // Numeric editor for the observer position.
    if (editing_) {
        const int box_w = 210;
        const int box_h = 54;
        const int bx = (w - box_w) / 2;
        const int by = (h - box_h) / 2;
        fb_.fillRect(bx, by, box_w, box_h, COLOR_BLACK);
        fb_.drawRect(bx, by, box_w, box_h, COLOR_TEXT_DIM);
        const char* label = (edit_kind_ == Kind::Latitude)
                                ? "LATITUDE  (-90 .. 90)"
                                : "LONGITUDE  (-180 .. 180)";
        drawText(bx + 8, by + 8, label, COLOR_TEXT_DIM);
        drawText(bx + 8, by + 22, edit_buffer_.c_str(), COLOR_YELLOW);
        const int cursor_x = bx + 8 +
            static_cast<int>(edit_buffer_.size()) * (FONT_6X8_WIDTH + 1);
        fb_.fillRect(cursor_x, by + 22, 6, FONT_6X8_HEIGHT, COLOR_YELLOW);
        drawText(bx + 8, by + 38, "ENTER OK   ESC CANCEL", COLOR_TEXT_DIM);
    }

    if (ui::retro()) {
        ui::applyPaper(fb_, ui::Paper::Amber, 18, -1);
        if (!editing_ && selected_ < static_cast<int>(items_.size()) &&
            !items_[selected_].header) {
            const int first = (selected_ >= visible) ? selected_ - visible + 1 : 0;
            const int y = top + (selected_ - first) * row_h;
            ui::tintPaperBand(fb_, ui::Paper::Amber, y - 2, row_h - 1);
        }
    }
    fb_.update();
}

const char* SettingsPage::backTarget() {
    if (!back_armed_) return nullptr;
    back_armed_ = false;
    return "SDR";
}

bool SettingsPage::handleInput(AppKeyCode key) {
    if (editing_) {
        if (key == APPKEY_ESC) {
            editing_ = false;
            dirty_ = true;
            return true;
        }
        if (key == APPKEY_ENTER) {
            commitEdit();
            return true;
        }
        if (key == APPKEY_BACKSPACE) {
            if (!edit_buffer_.empty()) edit_buffer_.pop_back();
            dirty_ = true;
            return true;
        }
        if (key >= APPKEY_0 && key <= APPKEY_9) {
            if (edit_buffer_.size() < 10) {
                edit_buffer_ += static_cast<char>('0' + key - APPKEY_0);
            }
            dirty_ = true;
            return true;
        }
        if (key == APPKEY_DOT && edit_buffer_.find('.') == std::string::npos) {
            edit_buffer_ += '.';
            dirty_ = true;
            return true;
        }
        if (key == APPKEY_MINUS && edit_buffer_.find('-') == std::string::npos &&
            edit_buffer_.find_first_not_of("0.") == std::string::npos) {
            edit_buffer_.insert(edit_buffer_.begin(), '-');
            dirty_ = true;
            return true;
        }
        return true;
    }

    const int count = static_cast<int>(items_.size());
    if (count == 0) return false;

    const auto move = [&](int step) {
        int index = selected_;
        for (int guard = 0; guard < count; ++guard) {
            index = (index + step + count) % count;
            if (!items_[index].header) {
                selected_ = index;
                dirty_ = true;
                return;
            }
        }
    };

    switch (key) {
        case APPKEY_DOWN:
            move(1);
            return true;
        case APPKEY_UP:
            move(-1);
            return true;
        case APPKEY_LEFT:
        case APPKEY_RIGHT: {
            const int dir = (key == APPKEY_RIGHT) ? 1 : -1;
            const Item& item = items_[selected_];
            switch (item.kind) {
                case Kind::Backlight: {
                    const int step = std::max(1, backlightMax() / 20);
                    applyBacklight((backlight_ < 0 ? 0 : backlight_) + dir * step);
                    break;
                }
                case Kind::Theme:
                    retro_theme_ = !retro_theme_;
                    saveConfig();
                    break;
                case Kind::MapProvider:
                    map_provider_ = (map_provider_ + dir + kMapProviderCount) %
                                    kMapProviderCount;
                    saveConfig();
                    break;
                case Kind::AprsRegion:
                    aprs_region_ = (aprs_region_ + dir + kAprsRegionCount) %
                                   kAprsRegionCount;
                    saveConfig();
                    break;
                default:
                    break;
            }
            dirty_ = true;
            return true;
        }
        case APPKEY_ENTER: {
            const Item& item = items_[selected_];
            switch (item.kind) {
                case Kind::Latitude:
                case Kind::Longitude:
                    beginEdit(item.kind);
                    break;
                case Kind::PageVisibility:
                    toggleHidden(item.name);
                    dirty_ = true;
                    break;
                case Kind::Theme:
                    retro_theme_ = !retro_theme_;
                    saveConfig();
                    dirty_ = true;
                    break;
                case Kind::MapProvider:
                    map_provider_ = (map_provider_ + 1) % kMapProviderCount;
                    saveConfig();
                    dirty_ = true;
                    break;
                case Kind::AprsRegion:
                    aprs_region_ = (aprs_region_ + 1) % kAprsRegionCount;
                    saveConfig();
                    dirty_ = true;
                    break;
                default:
                    break;
            }
            return true;
        }
        case APPKEY_ESC:
            return false;  // PageManager opens the page menu
        default:
            return false;
    }
}
