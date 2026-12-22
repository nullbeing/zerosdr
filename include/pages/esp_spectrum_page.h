#ifndef ESP_SPECTRUM_PAGE_H
#define ESP_SPECTRUM_PAGE_H

#include "core/ipage.h"
#include "esp/esp_sdr_device.h"
#include "framebuffer.h"
#include "sdr_controller.h"
#include "ui/base_ui_renderer.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

// 2.4 GHz analyzer fed by an ESP32 running the ESP-SDR firmware. The chip
// computes the FFTs itself, so 16, 40 or 80 MHz are visible at once without
// sweeping. Display only: this mode delivers no IQ to demodulate.
class EspSpectrumPage : public IPage {
public:
    EspSpectrumPage(Framebuffer& fb, SDRController& sdr);
    ~EspSpectrumPage() override;

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    void onVolumeChanged(int percent) override;
    const char* getName() const override { return "2.4 GHz"; }
    const char* getDescription() const override {
        return "2.4 GHz spectrum analyzer (ESP32)";
    }

private:
    enum class Overlay { Wifi, Zigbee, Ble, Off };

    void loadConfig();
    void saveConfig() const;
    void applySettings();
    void tune(int mhz);
    void changeSpan(int direction);
    void changeGain(int delta);
    void resetTraces();
    void toast(const std::string& text);

    void consume(const espsdr::Spectrum& spectrum, float elapsed);
    void draw();
    void drawNoSignal(const espsdr::Status& status);
    void drawChannels();
    void drawTraces();
    void drawPeak();
    void drawAxis();
    void drawWaterfall();
    void drawStatusBar(const espsdr::Status& status);
    void drawHelp();
    int xForMhz(double mhz) const;
    int yForDb(float db) const;
    uint16_t heatColor(float level) const;

    Framebuffer& fb_;
    SDRController& sdr_;
    BaseUIRenderer ui_;
    espsdr::Device device_;
    espsdr::Settings settings_;
    std::string port_;  // "" = auto-detect

    Overlay overlay_ = Overlay::Wifi;
    bool max_hold_ = true;
    bool paused_ = false;
    bool help_visible_ = false;
    std::string entry_;  // frequency being typed, MHz

    std::vector<float> row_db_;
    std::vector<float> hold_db_;
    std::vector<uint16_t> waterfall_;
    bool have_data_ = false;
    float floor_db_ = -90.0f;
    float render_accum_ = 0.0f;
    float since_spectrum_ = 0.0f;

    std::string toast_;
    std::chrono::steady_clock::time_point toast_until_{};
};

#endif  // ESP_SPECTRUM_PAGE_H
