#ifndef SETTINGS_PAGE_H
#define SETTINGS_PAGE_H

#include "core/ipage.h"
#include "framebuffer.h"
#include "input_handler.h"
#include "ui/ttf_text.h"

#include <string>
#include <vector>

/**
 * SettingsPage - system, location, map, region and page-menu settings.
 *
 * One place for everything that is not tied to a single receiver page:
 * system volume and backlight, the observer position used by ADSB/AIS/APRS,
 * the map background, the regional APRS frequency and which pages appear in
 * the Tab menu. Stored in ~/.config/zerosdr/config.json.
 */
class SettingsPage : public IPage {
public:
    explicit SettingsPage(Framebuffer& fb);

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    const char* backTarget() override;
    const char* getName() const override { return "Settings"; }
    const char* getDescription() const override {
        return "System, location, map and menu settings";
    }

    // Page names the operator can hide from the menu, in menu order.
    static const std::vector<std::string>& menuPages();

private:
    enum class Kind {
        Volume,
        Backlight,
        Theme,
        Latitude,
        Longitude,
        MapProvider,
        MapEnabled,
        MapDim,
        AprsRegion,
        PageVisibility,
        Info,
    };

    struct Item {
        Kind kind = Kind::Info;
        std::string name;
        int page_id = -1;
        bool header = false;
    };

    void buildItems();
    void loadConfig();
    void saveConfig();
    void applyVolume(int percent);
    void applyBacklight(int value);
    int backlightMax() const;
    int backlightValue() const;
    bool isHidden(const std::string& page) const;
    void toggleHidden(const std::string& page);
    void beginEdit(Kind kind);
    void commitEdit();
    void render();
    void renderModern();
    void drawText(int x, int y, const char* text, uint16_t color);
    void ensureTitleFont() const;
    void ensureModernFonts() const;
    void drawTtf(const TtfText& font, int x, int baseline, const char* text,
                 uint16_t color);
    void drawSmall(int x, int baseline, const char* text, uint16_t color);
    int smallWidth(const char* text) const;
    int drawModernValue(int row_y, const char* text, uint16_t color);
    void drawToggle(int x, int y, bool on);
    int drawValue(int y, const char* text, uint16_t color);
    void drawIcon(Kind kind, int x, int y, uint16_t color);
    void drawBar(int x, int y, int w, float value, uint16_t color);

    Framebuffer& fb_;
    std::vector<Item> items_;
    std::vector<std::string> hidden_;

    int selected_ = 0;
    int volume_percent_ = -1;
    int backlight_ = -1;
    double latitude_ = 0.0;
    double longitude_ = 0.0;
    int map_provider_ = 0;
    bool retro_theme_ = false;
    bool map_enabled_ = true;
    double map_dim_ = 0.0;  // map.dim is a 0..1 blend factor
    int aprs_region_ = 0;

    bool location_edited_ = false;
    bool editing_ = false;
    Kind edit_kind_ = Kind::Info;
    std::string edit_buffer_;

    mutable TtfText title_font_;
    mutable bool title_font_loaded_ = false;
    mutable TtfText modern_title_;
    mutable TtfText modern_section_;
    mutable TtfText modern_label_;
    mutable TtfText modern_value_;
    mutable TtfText modern_small_;
    mutable TtfText modern_edit_;
    mutable bool modern_fonts_loaded_ = false;
    bool dirty_ = true;
    bool back_armed_ = false;
    float render_accum_ = 0.0f;
};

#endif  // SETTINGS_PAGE_H
