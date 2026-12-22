#ifndef DRONES_PAGE_H
#define DRONES_PAGE_H

#include "core/ipage.h"
#include "esp/remote_id.h"
#include "esp/remote_id_receiver.h"
#include "framebuffer.h"
#include "sdr_controller.h"
#include "ui/base_ui_renderer.h"

#include <chrono>
#include <string>
#include <utility>
#include <vector>

// Drones that broadcast Remote ID over Wi-Fi or Bluetooth, received by an
// ESP32 with firmware/remote-id-receiver. Does not use the RTL-SDR.
class DronesPage : public IPage {
public:
    DronesPage(Framebuffer& fb, SDRController& sdr);
    ~DronesPage() override;

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    void onVolumeChanged(int percent) override;
    const char* getName() const override { return "Drones"; }
    const char* getDescription() const override {
        return "Drone Remote ID receiver (ESP32)";
    }

private:
    using Clock = std::chrono::steady_clock;

    void loadConfig();
    void draw(const remoteid::Status& status, double now);
    void drawMap(double now);
    void drawList(double now);
    void drawDetails(const remoteid::Drone& drone, double now);
    void drawNoSignal(const remoteid::Status& status);
    void drawStatusBar(const remoteid::Status& status);
    void drawHelp();
    void drawPanel(int x, int y, int w, int h, const std::string& title);

    std::vector<unsigned> order() const;  // display order, newest drone last
    const remoteid::Drone* selected() const;
    void moveSelection(int direction);
    bool mapCenter(remoteid::Position& center) const;
    std::string distanceText(const remoteid::Drone& drone) const;

    Framebuffer& fb_;
    SDRController& sdr_;
    BaseUIRenderer ui_;
    remoteid::Receiver receiver_;
    remoteid::DroneStore store_;

    std::string port_;            // "" = auto-detect
    remoteid::Position station_;  // the ADSB page's observer position
    unsigned selected_ = 0;       // DroneStore key, 0 = none
    bool details_ = false;
    bool help_visible_ = false;
    float render_accum_ = 0.0f;

    std::string toast_;
    Clock::time_point toast_until_{};
};

#endif  // DRONES_PAGE_H
