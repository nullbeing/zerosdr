#ifndef SDR_UI_RENDERER_H
#define SDR_UI_RENDERER_H

#include "ui/base_ui_renderer.h"
#include <vector>
#include <cstdint>

// Layout constants (320x170 display)
static const int SPECTRUM_Y  = 0;
static const int SPECTRUM_H  = 65;
static const int FREQAXIS_Y  = 65;
static const int FREQAXIS_H  = 12;
static const int WATERFALL_Y = 77;
static const int WATERFALL_H = 79;
static const int STATUSBAR_Y = 156;
static const int STATUSBAR_H = 14;

/**
 * SDRUIRenderer - SDR-specific UI rendering
 *
 * Extends BaseUIRenderer with SDR spectrum analyzer specific rendering:
 * - Spectrum graph
 * - Waterfall display
 * - Frequency axis
 * - Status bar with SDR parameters
 */
struct SdrSettingsView {
    int deemphasis_us;   // 50 or 75
    bool audio_agc;
    int fft_size;
    int sample_rate;
    int selected;        // highlighted row
};

// One row of the P-key memory panel.
struct SdrMemoryView {
    uint32_t freq;
    const char* mode;
    uint32_t bandwidth;
    int squelch;         // 0..100
    const char* name;
    bool current;        // the live tune matches this memory
};

class SDRUIRenderer : public BaseUIRenderer {
public:
    explicit SDRUIRenderer(Framebuffer& fb);
    ~SDRUIRenderer();

    // SDR-specific rendering methods
    void renderSpectrum(const std::vector<float>& magnitude, uint32_t center_freq,
                       uint32_t span, uint32_t sample_rate, int demod_mode,
                       uint32_t demod_bandwidth);

    void renderWaterfall(const std::vector<float>& magnitude, uint32_t span, uint32_t sample_rate);

    void renderStatusBar(uint32_t freq, uint32_t span, int gain, const char* eq_input,
                         const char* demod_mode, float volume, bool squelch_open,
                         float squelch, bool audio_enabled, bool agc_enabled,
                         const char* step_label);

    // Colour themes for the spectrum and waterfall (M key).
    void cycleTheme();
    void setTheme(int index);
    int getTheme() const { return theme_index_; }
    int themeCount() const;
    const char* themeName() const;

    // Public helper for rendering frequency axis (used in device detection)
    void drawFreqAxis(uint32_t center_freq, uint32_t span, int y, int h);

    // Draw ZeroSDR logo in spectrum area
    void drawLogo(int x, int y);

    // Override renderDialog for SDR-specific dialog rendering (with overlay)
    void renderDialog(const char* title, const char* message, const char* hint) override;

    // Full-screen key reference (toggled with H)
    void renderKeyHelp();

    // Settings tab of the same overlay
    void renderSettings(const SdrSettingsView& view);

    // Frequency memories (P key).
    void setMemoryMarks(const std::vector<uint32_t>& freqs, int current_index);
    void renderMemoryPanel(const std::vector<SdrMemoryView>& rows,
                           int selected, bool confirm_delete);

private:
    int theme_index_ = 0;  // index into the spectrum/waterfall palettes
    std::vector<uint32_t> memory_marks_;
    int memory_current_ = -1;

    // Waterfall: direct pixel buffer for the waterfall region
    std::vector<uint16_t> wf_pixels_; // WATERFALL_H * 320 pixels

    // Dynamic range tracking for waterfall color mapping
    float wf_floor_;   // dB floor (smoothed)
    float wf_ceiling_; // dB ceiling (smoothed)
    bool retro_ = false;  // cached for the per-pixel waterfall ramp

    // Helper methods
    void drawSpectrumGraph(const std::vector<float>& mag, int x, int y, int w, int h,
                          uint32_t center_freq, uint32_t span, uint32_t demod_bandwidth);
    void drawDbScale(int x, int y, int h, float db_min, float db_max);
    uint16_t magnitudeToColor(float norm) const;
    void formatFrequency(uint32_t freq, char* buf, size_t size,
                         int decimals = 3) const;
};

#endif // SDR_UI_RENDERER_H
