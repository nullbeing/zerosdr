#ifndef SAT_PAGE_H
#define SAT_PAGE_H

#include "core/ipage.h"
#include "framebuffer.h"
#include "input_handler.h"
#include "sat/catalog.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

/**
 * SatPage - satellite pass monitor.
 *
 * Downloads a Celestrak TLE group, predicts the next pass for every
 * satellite and shows it as a list or as a polar sky track. Receive only;
 * the RTL-SDR cannot transmit.
 */
class SatPage : public IPage {
public:
    explicit SatPage(Framebuffer& fb);

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    const char* getName() const override { return "SAT"; }
    const char* getDescription() const override {
        return "Satellite pass monitor";
    }

private:
    enum class View { List, Sky };

    void loadConfig();
    void refresh(bool allow_fetch);
    void startFetch();
    void predictAll();
    void render();
    void renderList();
    void renderSky();
    void renderHelp();
    void drawText(int x, int y, const char* text, uint16_t color);
    void drawRoundedPanel(int x, int y, int w, int h, int radius,
                          uint16_t color, float alpha);
    std::string passSummary(size_t index) const;
    std::string tleAge() const;

    Framebuffer& fb_;
    sat::Catalog catalog_;
    std::vector<sat::Pass> passes_;
    std::vector<char> has_pass_;
    std::vector<char> sunlit_;
    View view_ = View::List;
    int selected_ = 0;
    int first_ = 0;
    double latitude_ = 0.0;
    double longitude_ = 0.0;
    std::string status_;
    double status_until_ = 0.0;
    double tle_age_days_ = -1.0;
    std::shared_ptr<std::atomic<int>> fetch_state_;
    bool dirty_ = true;
    bool help_ = false;
    float render_accum_ = 0.0f;
    double last_predict_ = 0.0;
};

#endif  // SAT_PAGE_H
