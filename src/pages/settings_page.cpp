// Copyright 2026 zeroSDR contributors
#include "pages/settings_page.h"

#include "app_config.h"
#include "font.h"
#include "system_volume.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace {

constexpr const char* kBacklightPath = "/sys/class/backlight/backlight/brightness";
constexpr const char* kBacklightMaxPath = "/sys/class/backlight/backlight/max_brightness";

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
    volume_percent_ = systemVolumeRefresh();
    backlight_ = backlightValue();
    selected_ = 0;
    buildItems();
    dirty_ = true;
    render();
}

void SettingsPage::onExit() { saveConfig(); }

void SettingsPage::loadConfig() {
    hidden_.clear();
    const auto& data = AppConfig::instance().data();
    const auto menu = data.find("menu");
    if (menu != data.end() && menu->is_object()) {
        const auto list = menu->find("hidden");
        if (list != menu->end() && list->is_array()) {
            for (const auto& entry : *list) {
                if (entry.is_string()) hidden_.push_back(entry.get<std::string>());
            }
        }
    }
}

void SettingsPage::saveConfig() {
    auto& config = AppConfig::instance();
    auto& data = config.data();
    if (!data.contains("menu") || !data["menu"].is_object()) {
        data["menu"] = nlohmann::json::object();
    }
    data["menu"]["hidden"] = hidden_;
    if (volume_percent_ >= 0) {
        if (!data.contains("system") || !data["system"].is_object()) {
            data["system"] = nlohmann::json::object();
        }
        data["system"]["volume"] = volume_percent_;
    }
    if (backlight_ >= 0) {
        if (!data.contains("system") || !data["system"].is_object()) {
            data["system"] = nlohmann::json::object();
        }
        data["system"]["backlight"] = backlight_;
    }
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
}

void SettingsPage::applyBacklight(int value) {
    // Re-read first: the launcher or the idle timer may have changed it.
    const int current = backlightValue();
    if (current >= 0) backlight_ = current;
    const int max = backlightMax();
    value = std::clamp(value, 0, max);
    writeNumber(kBacklightPath, value);
    backlight_ = value;
}

void SettingsPage::buildItems() {
    items_.clear();
    Item volume;
    volume.kind = Kind::Volume;
    volume.name = "Volume";
    items_.push_back(volume);

    Item backlight;
    backlight.kind = Kind::Backlight;
    backlight.name = "Backlight";
    items_.push_back(backlight);

    Item menu_header;
    menu_header.kind = Kind::Info;
    menu_header.name = "MENU ITEMS";
    menu_header.header = true;
    items_.push_back(menu_header);

    const auto& pages = menuPages();
    for (size_t i = 0; i < pages.size(); ++i) {
        Item item;
        item.kind = Kind::PageVisibility;
        item.name = pages[i];
        item.page_id = static_cast<int>(i);
        items_.push_back(item);
    }

    Item info;
    info.kind = Kind::Info;
    info.name = "About";
    items_.push_back(info);
}

void SettingsPage::update(float delta_time) {
    if (!dirty_) return;
    render_accum_ += delta_time;
    if (render_accum_ < 0.1f) return;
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

const char* SettingsPage::backTarget() {
    if (!back_armed_) return nullptr;
    back_armed_ = false;
    return "SDR";
}

void SettingsPage::render() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    fb_.clear(COLOR_BG_DARK);

    fb_.fillRect(0, 0, w, 20, COLOR_STATUSBAR);
    // Title with the 8x16 face, the rest with the small face.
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
    drawText(w - 68, 7, "ESC BACK", COLOR_TEXT_DIM);

    const int top = 24;
    const int row_h = 13;
    const int visible = (h - top - 30) / row_h;

    // Keep the selection inside the window.
    int first = 0;
    if (selected_ >= visible) first = selected_ - visible + 1;

    for (int i = 0; i < visible; ++i) {
        const int index = first + i;
        if (index >= static_cast<int>(items_.size())) break;
        const Item& item = items_[index];
        const int y = top + i * row_h;

        if (item.header) {
            drawText(10, y, item.name.c_str(), COLOR_SPECTRUM);
            continue;
        }

        const bool sel = index == selected_;
        if (sel) fb_.fillRect(4, y - 2, w - 8, row_h - 1, COLOR_SELECTED);
        drawText(10, y, item.name.c_str(), sel ? COLOR_WHITE : COLOR_TEXT);

        char value[32] = "";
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
                    std::snprintf(value, sizeof(value), "%d", backlight_);
                } else {
                    std::snprintf(value, sizeof(value), "n/a");
                }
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
            const int text_w = static_cast<int>(std::strlen(value)) * 7;
            drawText(w - 12 - text_w, y,
                     value, item.kind == Kind::PageVisibility && isHidden(item.name)
                                ? COLOR_TEXT_DIM
                                : (sel ? COLOR_WHITE : COLOR_TEXT_BRIGHT));
        }
    }

    fb_.fillRect(0, h - 16, w, 16, COLOR_STATUSBAR);
    drawText(4, h - 13, "UP/DN SELECT  LR ADJUST  ENTER TOGGLE",
             COLOR_TEXT_DIM);
    fb_.update();
}

bool SettingsPage::handleInput(AppKeyCode key) {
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
            if (item.kind == Kind::Volume) {
                applyVolume((volume_percent_ < 0 ? 0 : volume_percent_) + dir * 5);
                dirty_ = true;
            } else if (item.kind == Kind::Backlight) {
                const int step = std::max(1, backlightMax() / 20);
                applyBacklight((backlight_ < 0 ? 0 : backlight_) + dir * step);
                dirty_ = true;
            }
            return true;
        }
        case APPKEY_ENTER: {
            const Item& item = items_[selected_];
            if (item.kind == Kind::PageVisibility) {
                toggleHidden(item.name);
                dirty_ = true;
            }
            return true;
        }
        case APPKEY_ESC:
            back_armed_ = true;
            return false;  // let the page manager use it as "back"
        default:
            return false;
    }
}
