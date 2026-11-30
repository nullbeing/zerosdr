#ifndef FAX_PAGE_H
#define FAX_PAGE_H

#include "core/ipage.h"
#include "framebuffer.h"
#include "input_handler.h"
#include "fft_processor.h"
#include "sdr_controller.h"
#include "ui/fax_ui_renderer.h"
#include "wefax/wefax_decoder.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/**
 * HF weather fax page.
 *
 * Takes the dongle, tunes 1.9 kHz below the published fax frequency (so the
 * 1900 Hz subcarrier lands in the audio passband), demodulates AM/USB and
 * feeds the audio to the WEFAX decoder. The decoded chart fills the screen
 * and is written to a PNG when the stop tone ends the reception.
 */
class FaxPage : public IPage {
public:
    FaxPage(Framebuffer& fb, SDRController& sdr, InputHandler& input,
            FaxUIRenderer& ui);
    ~FaxPage() override;

    bool init() override;
    void cleanup() override;
    void onEnter() override;
    void onExit() override;
    void update(float delta_time) override;
    bool handleInput(AppKeyCode key) override;
    const char* backTarget() override;
    const char* getName() const override { return "FAX"; }
    const char* getDescription() const override {
        return "HF Weather Fax";
    }

private:
    void loadConfig();
    bool startReceiver();
    void stopReceiver();
    void startDecodeThread();
    void stopDecodeThread();
    void decodeLoop();
    void render();
    void applyTune();
    void saveImage();
    void restartDecode(const char* message);
    bool autoPhase();
    void updateSpectrum(float delta_time);
    void loadPresets();
    void savePresets();
    void tuneTo(uint32_t hz, const std::string& name);
    std::string stationName() const;
    int indexOfFrequency(uint32_t hz) const;

    Framebuffer& fb_;
    SDRController& sdr_;
    InputHandler& input_;
    FaxUIRenderer& ui_;

    wefax::Decoder decoder_;
    std::mutex decoder_mutex_;

    std::thread thread_;
    std::atomic<bool> running_{false};
    bool sdr_ready_ = false;

    // Radiofax is USB: the published frequency is the 1900 Hz subcarrier, so
    // the receiver (and this page) tunes 1.9 kHz below it. XSQ Guangzhou
    // publishes 16826.3 kHz -> 16824.4 kHz here.
    int preset_index_ = 0;
    uint32_t frequency_hz_ = 16824400;
    // 40 dB overloads the RTL-SDR front end on 12-16 MHz in the evening and
    // turns the chart into grey bands; 24 dB decoded cleanly in testing.
    int gain_tenths_ = 240;
    bool agc_ = false;
    bool help_visible_ = false;
    bool back_armed_ = false;  // ESC tap asks PageManager to leave the page
    // Horizontal wrap of the chart. A manual start lands at an arbitrary
    // point of the 1810 px line, so the chart can be split in two halves;
    // this rotates every row so the halves join up. AUTO guesses it from the
    // widest dark margin, Up/Down nudges it by 20 px.
    int phase_ = 0;
    bool auto_phase_done_ = false;
    float auto_phase_accum_ = 0.0f;
    float join_hint_ = 0.0f;  // seconds a chart has been seen mid-flight
    float done_hold_ = 0.0f;  // time the finished chart stays on screen
    int phase_hint_ticks_ = 0;
    bool rotate_ = false;  // quarter-turn the chart for portrait transmissions
    bool saved_ = false;
    std::string last_saved_;
    std::string status_message_;

    AppKeyCode held_tune_key_ = APPKEY_NONE;
    float tune_repeat_accum_ = 0.0f;

    std::vector<uint8_t> iq_samples_;
    std::vector<int16_t> pcm_samples_;

    // Narrow-band panadapter around the tuned carrier. The fax occupies only
    // ~3 kHz, so the view is zoomed to +-8 kHz instead of the full 288 kHz.
    FFTProcessor fft_{4096};
    std::vector<uint8_t> spec_iq_;
    std::vector<float> spectrum_;
    std::vector<uint8_t> waterfall_;
    int wf_head_ = 0;
    float spec_accum_ = 0.0f;
    float spec_min_db_ = -110.0f;
    float spec_max_db_ = -60.0f;
    float snr_db_ = 0.0f;
    float carrier_off_hz_ = 0.0f;
    bool strip_ = true;   // spectrum + waterfall above the chart

    std::vector<FaxPreset> presets_;
    bool list_open_ = false;
    int list_cursor_ = 0;
};

#endif  // FAX_PAGE_H
