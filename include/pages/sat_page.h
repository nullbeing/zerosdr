#ifndef SAT_PAGE_H
#define SAT_PAGE_H

#include "audio_demodulator.h"
#include "audio_output.h"
#include "core/ipage.h"
#include "fft_processor.h"
#include "framebuffer.h"
#include "imu_compass.h"
#include "input_handler.h"
#include "sat/catalog.h"
#include "sdr_controller.h"
#include "ui/ttf_text.h"

#include <atomic>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/**
 * SatPage - satellite pass monitor.
 *
 * Downloads a Celestrak TLE group, predicts the next pass for every
 * satellite and shows it as a list or as a polar sky track. The track view
 * takes the RTL-SDR from the SDR/ADSB pages, tunes the satellite downlink and
 * follows its Doppler shift while demodulating the audio.
 */
class SatPage : public IPage {
public:
    SatPage(Framebuffer& fb, SDRController& sdr, AudioOutput& audio,
            ImuCompass& imu);

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    void onVolumeChanged(int percent) override;
    const char* getName() const override { return "SAT"; }
    const char* getDescription() const override {
        return "Satellite pass monitor";
    }

private:
    enum class View { List, Sky, Track, Image };

    void loadConfig();
    void loadSatConfig();
    void saveSatConfig();
    void refresh(bool allow_fetch);
    void startFetch();
    void predictAll(int keep_norad);

    void startTracking();
    void stopTracking(bool decode = true);
    void trackAudioLoop();
    void applyDemodSettings();
    void setNominalFrequency(uint32_t hz);
    uint32_t dopplerFrequency(double unix_time) const;
    bool savedFrequency(uint32_t& hz) const;
    const char* demodName() const;

    void render();
    void renderModern();
    void renderModernList();
    void renderModernSky();
    void renderModernTrack();
    void renderModernImage();
    void renderModernHelp();
    void drawModernHeader(const char* overline, const char* title,
                          const char* right_top, const char* right_bottom,
                          uint16_t right_top_color,
                          uint16_t right_bottom_color);
    void drawModernFooter(const char* left, const char* right,
                          uint16_t left_color, uint16_t right_color);
    void ensureModernFonts() const;
    void drawMText(const TtfText& font, int x, int baseline,
                   const char* text, uint16_t color);
    int mWidth(const TtfText& font, const char* text) const;
    void drawMRight(const TtfText& font, int right, int baseline,
                    const char* text, uint16_t color);
    void renderModernLrptSpectrum();
    void renderList();
    void renderSky();
    void renderTrack();
    void renderLrptSpectrum();
    void updateLrptWaterfall();
    void renderImage();
    bool openLrptFile();
    void startLrptDecode();
    void discardLrptRecording(bool remove_output);
    void pollLrptDecode();
    bool loadLrptImage();
    void renderHelp();
    void drawText(int x, int y, const char* text, uint16_t color);
    void drawTextScaled(int x, int y, const char* text, uint16_t color,
                        int scale);
    void drawRoundedPanel(int x, int y, int w, int h, int radius,
                          uint16_t color, float alpha);
    std::string countdownText(size_t index) const;
    std::string tleAge() const;
    void ensureUiFont();
    void drawText8(int x, int y, const char* text, uint16_t color);
    void drawRight8(int right, int y, const char* text, uint16_t color);
    void drawBarText(int y, const char* text, uint16_t color);
    void drawBarRight(int baseline, const char* text, uint16_t color);
    bool ensureFreqFont();

    Framebuffer& fb_;
    SDRController& sdr_;
    AudioOutput& audio_;
    ImuCompass& imu_;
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
    bool weather_loaded_ = false;
    double tle_age_days_ = -1.0;
    std::shared_ptr<std::atomic<int>> fetch_state_;
    bool help_ = false;
    bool compass_enabled_ = true;
    bool sky_heading_up_ = true;
    float sky_rotation_ = 0.0f;
    bool radar_red_ = false;
    TtfText ui_font_;
    bool ui_font_loaded_ = false;
    TtfText freq_font_;
    int freq_font_theme_ = -1;  // -1 unloaded, 0 modern, 1 retro
    mutable TtfText m_title_;
    mutable TtfText m_section_;
    mutable TtfText m_label_;
    mutable TtfText m_value_;
    mutable TtfText m_small_;
    mutable TtfText m_big_;
    mutable bool m_fonts_loaded_ = false;

    // Tracking (RTL-SDR + demodulator)
    AudioDemodulator demod_;
    std::thread track_thread_;
    std::atomic<bool> track_running_{false};
    std::atomic<bool> audio_muted_{false};
    std::atomic<int> level_db_{-999};  // dBFS x 10
    int level_peak_db_ = -999;
    mutable std::mutex demod_mutex_;
    bool tracking_ = false;
    uint32_t nominal_hz_ = 0;
    uint32_t applied_hz_ = 0;
    int demod_mode_ = 0;  // 0 = NFM, 1 = USB, 2 = AM
    bool doppler_ = true;
    bool agc_ = true;
    int gain_tenths_ = 300;
    bool audio_agc_ = true;
    float volume_ = 0.3f;
    double last_doppler_ = 0.0;
    double range_km_ = 0.0;
    double range_rate_ = 0.0;
    double last_az_ = 0.0;
    double last_el_ = 0.0;
    bool above_horizon_ = false;
    std::atomic<bool> audio_ok_{true};
    std::string track_error_;

    // Frequency editor
    std::string freq_input_;
    bool freq_editing_ = false;
    bool start_after_edit_ = false;

    double last_predict_ = 0.0;

    // Meteor-M LRPT: record raw IQ during the pass, then decode with SatDump.
    bool lrpt_mode_ = false;
    bool lrpt_keep_iq_ = false;
    std::ofstream lrpt_file_;
    std::atomic<uint64_t> lrpt_bytes_{0};
    std::string lrpt_path_;
    std::string lrpt_out_dir_;
    std::shared_ptr<std::atomic<int>> lrpt_decode_state_;
    bool lrpt_waiting_ = false;
    double lrpt_wait_until_ = 0.0;
    bool lrpt_decoding_ = false;
    double lrpt_decode_started_ = 0.0;
    std::vector<uint8_t> lrpt_image_;
    int lrpt_image_w_ = 0;
    int lrpt_image_h_ = 0;
    int lrpt_image_channels_ = 0;
    std::string lrpt_status_;
    double lrpt_status_until_ = 0.0;

    // Live LRPT spectrum and waterfall around the tuned frequency.
    FFTProcessor fft_{1024};
    std::vector<uint8_t> fft_samples_;
    std::vector<float> fft_magnitude_;
    std::vector<uint16_t> lrpt_wf_;  // 320 x 24 pixels, newest row on top
    float spec_floor_ = -90.0f;
    float spec_ceiling_ = -30.0f;
    float wf_floor_ = -90.0f;
    float wf_ceiling_ = -30.0f;
    double last_spectrum_ = 0.0;
};

#endif  // SAT_PAGE_H
