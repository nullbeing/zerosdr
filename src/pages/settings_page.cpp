// Copyright 2026 zeroSDR contributors
#include "pages/settings_page.h"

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
        map_dim_ = map->value("dim", 0.0);
    }

    const auto aprs = data.find("aprs");
    if (aprs != data.end() && aprs->is_object()) {
        aprs_region_ = nearestAprsRegion(aprs->value("frequency", 144640000u));
    }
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
    data["map"]["dim"] = map_dim_;

    if (!data.contains("aprs") || !data["aprs"].is_object()) {
        data["aprs"] = nlohmann::json::object();
    }
    data["aprs"]["frequency"] = kAprsRegions[aprs_region_].frequency_hz;

    config.save();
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
    row(Kind::Volume, "Volume");
    row(Kind::Backlight, "Backlight");

    header("LOCATION");
    row(Kind::Latitude, "Latitude");
    row(Kind::Longitude, "Longitude");

    header("MAP");
    row(Kind::MapProvider, "Source");
    row(Kind::MapDim, "Darken");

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

void SettingsPage::render() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    fb_.clear(COLOR_BG_DARK);

    // Header bar.
    fb_.fillRect(0, 0, w, 20, COLOR_STATUSBAR);
    {
        int cursor = 8;
        const char* title = "SETTINGS";
        for (const char* p = title; *p; ++p) {
            const uint8_t* glyph = font8x16[*p - 0x20];
            for (int row = 0; row < FONT_8X16_HEIGHT; ++row) {
                for (int col = 0; col < FONT_8X16_WIDTH; ++col) {
                    if (glyph[row] & (0x80 >> col)) {
                        fb_.drawPixel(cursor + col, 2 + row, COLOR_SPECTRUM);
                    }
                }
            }
            cursor += FONT_8X16_WIDTH + 1;
        }
    }
    drawValue(6, ZEROSDR_VERSION, COLOR_TEXT_DIM);

    const int top = 24;
    const int row_h = 14;
    const int visible = (h - top - 2) / row_h;

    int first = 0;
    if (selected_ >= visible) first = selected_ - visible + 1;

    // One colour per section so the page is not a single shade of blue.
    const auto section_colour = [](const std::string& name) -> uint16_t {
        if (name == "SYSTEM") return 0x4D5F;      // sky blue
        if (name == "LOCATION") return 0x4E88;    // green
        if (name == "MAP") return 0xFD20;         // amber
        if (name == "REGION") return 0xB81F;      // violet
        if (name == "MENU ITEMS") return 0x3ED1;  // teal
        return 0x8410;                            // grey (ABOUT)
    };

    uint16_t section = COLOR_SPECTRUM;
    for (int i = 0; i < visible; ++i) {
        const int index = first + i;
        if (index >= static_cast<int>(items_.size())) break;
        const Item& item = items_[index];
        const int y = top + i * row_h;

        if (item.header) {
            section = section_colour(item.name);
            fb_.fillRect(0, y - 3, w, row_h - 1, 0x18C3);
            fb_.fillRect(0, y - 3, 4, row_h - 1, section);
            drawText(12, y, item.name.c_str(), section);
            continue;
        }

        const bool sel = index == selected_;
        if (sel) {
            fb_.fillRect(2, y - 3, w - 4, row_h - 1, COLOR_SELECTED);
            fb_.fillRect(2, y - 3, 3, row_h - 1, section);
        } else if (index % 2 == 0) {
            fb_.fillRect(0, y - 3, w, row_h - 1, 0x0861);
        }
        drawIcon(item.kind, 8, y, sel ? COLOR_WHITE : section);
        drawText(20, y, item.name.c_str(), sel ? COLOR_WHITE : COLOR_TEXT);

        char value[40] = "";
        switch (item.kind) {
            case Kind::Volume:
                if (volume_percent_ >= 0) {
                    std::snprintf(value, sizeof(value), "%d%%", volume_percent_);
                } else {
                    std::snprintf(value, sizeof(value), "n/a");
                }
                break;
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
            case Kind::MapProvider:
                std::snprintf(value, sizeof(value), "%s",
                              kMapProviders[map_provider_].label);
                break;
            case Kind::MapDim:
                std::snprintf(value, sizeof(value), "%.2f", map_dim_);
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
        }
        if (value[0]) {
            uint16_t color = sel ? COLOR_WHITE : COLOR_TEXT_BRIGHT;
            if (item.kind == Kind::PageVisibility && isHidden(item.name)) {
                color = COLOR_TEXT_DIM;
            }
            drawValue(y, value, color);
        }
        if (item.kind == Kind::Volume && volume_percent_ >= 0) {
            drawBar(20, y + 10, w - 30, volume_percent_ / 100.0f,
                    volume_percent_ >= 85 ? 0xF800
                    : volume_percent_ >= 60 ? 0xFD20
                                            : section);
        } else if (item.kind == Kind::Backlight && backlight_ >= 0) {
            drawBar(20, y + 10, w - 30,
                    static_cast<float>(backlight_) / backlightMax(), section);
        } else if (item.kind == Kind::MapDim) {
            drawBar(20, y + 10, w - 30, static_cast<float>(map_dim_), section);
        }
    }

    // Numeric editor for the observer position.
    if (editing_) {
        const int box_w = 210;
        const int box_h = 54;
        const int bx = (w - box_w) / 2;
        const int by = (h - box_h) / 2;
        fb_.fillRect(bx, by, box_w, box_h, COLOR_STATUSBAR);
        fb_.drawRect(bx, by, box_w, box_h, COLOR_SPECTRUM);
        const char* label = (edit_kind_ == Kind::Latitude)
                                ? "LATITUDE  (-90 .. 90)"
                                : "LONGITUDE  (-180 .. 180)";
        drawText(bx + 8, by + 8, label, COLOR_TEXT_DIM);
        drawText(bx + 8, by + 24, edit_buffer_.c_str(), COLOR_WHITE);
        const int cursor_x = bx + 8 +
            static_cast<int>(edit_buffer_.size()) * (FONT_6X8_WIDTH + 1);
        fb_.fillRect(cursor_x, by + 24, 6, FONT_6X8_HEIGHT, COLOR_SPECTRUM);
        drawText(bx + 8, by + 38, "ENTER OK   ESC CANCEL", COLOR_TEXT_DIM);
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
                case Kind::Volume:
                    applyVolume((volume_percent_ < 0 ? 0 : volume_percent_) + dir * 5);
                    break;
                case Kind::Backlight: {
                    const int step = std::max(1, backlightMax() / 20);
                    applyBacklight((backlight_ < 0 ? 0 : backlight_) + dir * step);
                    break;
                }
                case Kind::MapProvider:
                    map_provider_ = (map_provider_ + dir + kMapProviderCount) %
                                    kMapProviderCount;
                    saveConfig();
                    break;
                case Kind::MapDim:
                    map_dim_ = std::clamp(map_dim_ + dir * 0.05, 0.0, 1.0);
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
                case Kind::MapProvider:
                    map_provider_ = (map_provider_ + 1) % kMapProviderCount;
                    saveConfig();
                    dirty_ = true;
                    break;
                case Kind::MapDim:
                    map_dim_ = map_dim_ > 0.5 ? 0.0 : 0.9;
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
            back_armed_ = true;
            return false;
        default:
            return false;
    }
}
