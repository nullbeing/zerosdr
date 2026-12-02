#ifndef SETTINGS_PAGE_H
#define SETTINGS_PAGE_H

#include "core/ipage.h"
#include "framebuffer.h"
#include "input_handler.h"

#include <string>
#include <vector>

/**
 * SettingsPage - system settings and page-menu configuration.
 *
 * One place for the things that are not tied to a single receiver page:
 * system volume, display backlight and which pages appear in the Tab menu.
 * Everything is stored in ~/.config/zerosdr/config.json under "system" and
 * "menu".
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
        return "System settings and page menu";
    }

    // Page names the operator can hide from the menu, in menu order.
    static const std::vector<std::string>& menuPages();

private:
    enum class Kind { Volume, Backlight, PageVisibility, Info };

    struct Item {
        Kind kind = Kind::Info;
        std::string name;   // page name for PageVisibility, label otherwise
        int page_id = -1;   // index into menuPages()
        bool header = false;  // section label, not selectable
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
    void render();
    void drawText(int x, int y, const char* text, uint16_t color);

    Framebuffer& fb_;
    std::vector<Item> items_;
    std::vector<std::string> hidden_;
    int selected_ = 0;
    int volume_percent_ = -1;
    int backlight_ = -1;
    bool dirty_ = true;
    bool back_armed_ = false;
    float render_accum_ = 0.0f;
};

#endif  // SETTINGS_PAGE_H
