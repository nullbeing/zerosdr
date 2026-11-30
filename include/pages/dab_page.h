// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#pragma once

#include "core/ipage.h"
#include "dab/dab_receiver.h"
#include "ui/base_ui_renderer.h"
#include "ui/ttf_text.h"

#include <chrono>
#include <functional>

class AudioOutput;

class DabPage final : public IPage {
public:
    DabPage(Framebuffer& fb, SDRController& sdr, AudioOutput& shared_audio,
            std::function<void()> release_adsb);

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    const char* getName() const override { return "DAB+"; }
    const char* getDescription() const override { return "Digital radio and station scan"; }

private:
    void render();
    void startScan(uint32_t frequency_hz = 0);
    void finishScan(bool complete);
    void playSelection();
    bool handleFrequencyInput(AppKeyCode key);
    void loadStations();
    void saveStations();
    void drawLabel(int x, int y, int width, const std::string& text, uint16_t color);

    Framebuffer& fb_;
    SDRController& sdr_;
    AudioOutput& shared_audio_;
    std::function<void()> release_adsb_;
    BaseUIRenderer ui_;
    TtfText font_;
    dab::Receiver receiver_;
    std::vector<dab::Station> stations_;
    int selected_ = 0;
    int playing_ = -1;
    uint32_t manual_hz_ = 0;
    bool submitting_frequency_ = false;
    bool restore_audio_ = false;
    std::string frequency_input_;
    std::string status_;
    std::chrono::steady_clock::time_point last_render_{};
};
