#ifndef FAX_UI_RENDERER_H
#define FAX_UI_RENDERER_H

#include "framebuffer.h"
#include "ui/ttf_text.h"
#include "wefax/wefax_decoder.h"

#include <cstdint>
#include <string>
#include <vector>

/** One tuning preset: name, tuned frequency and whether it is user defined. */
struct FaxPreset {
    std::string name;
    uint32_t hz = 0;
    bool custom = false;
};

/**
 * Everything the fax screen needs for one frame. Keeping it in a struct keeps
 * the renderer signature readable while the page grew a spectrum, a
 * waterfall and a preset list.
 */
struct FaxView {
    const wefax::Decoder& decoder;

    uint32_t frequency_hz = 0;
    int gain_tenths = 0;
    bool agc = false;
    bool receiving = false;
    std::string message;
    std::string station;   // preset name at the tuned frequency, if any

    bool rotate = false;   // quarter turn for portrait transmissions
    int phase = 0;         // line phase, pixels

    // Analysis strip (spectrum + waterfall) above the content.
    bool strip = true;
    const float* spectrum = nullptr;  // fftshifted, dB
    int spectrum_bins = 0;
    float spec_min_db = -110.0f;
    float spec_max_db = -40.0f;
    double sample_rate = 288000.0;
    double span_hz = 16000.0;         // displayed span, +-span/2

    float snr_db = 0.0f;        // fax channel SNR, dB
    float carrier_off_hz = 0.0f; // strongest tone relative to +1.9 kHz

    const uint8_t* waterfall = nullptr;  // wf_height rows of wf_width
    int wf_width = 0;
    int wf_height = 0;
    int wf_head = 0;                     // next row to overwrite

    bool list_open = false;
    const std::vector<FaxPreset>* presets = nullptr;
    int list_cursor = 0;
};

class FaxUIRenderer {
public:
    explicit FaxUIRenderer(Framebuffer& fb);

    void render(const FaxView& view);
    void renderHelp();
    void renderDialog(const char* title, const char* message,
                      const char* hint);

private:
    void drawText(int x, int y, const char* text, uint16_t color);
    void drawSmall(int x, int y, const char* text, uint16_t color);
    int smallWidth(const char* text) const;
    void drawMeter(int x, int y, int w, const char* label, float value,
                   uint16_t color);
    void drawSpectrum(int y, int h, const FaxView& view);
    void drawWaterfall(int y, int h, const FaxView& view);
    void drawChart(int y, int h, const FaxView& view);
    void drawWait(int y, int h, const FaxView& view);
    void drawHeader(const FaxView& view);
    void drawTuning(const FaxView& view);
    void drawStatus(const FaxView& view);
    void ensureFonts() const;
    void drawPresetList(const FaxView& view);

    Framebuffer& fb_;

    static constexpr uint16_t kBg = 0x0841;
    static constexpr uint16_t kPanel = 0x10A2;
    static constexpr uint16_t kGrid = 0x2124;
    static constexpr uint16_t kDim = 0x8410;
    static constexpr uint16_t kText = 0xCE79;
    static constexpr uint16_t kAccent = 0xFD20;
    static constexpr uint16_t kGreen = 0x07E0;
    static constexpr uint16_t kCyan = 0x07FF;
    static constexpr uint16_t kRed = 0xF800;

    mutable TtfText header_font_;
    mutable TtfText big_font_;
    mutable TtfText label_font_;
    mutable bool fonts_loaded_ = false;

    static constexpr int kSpecH = 44;
    static constexpr int kWfH = 26;
    static constexpr int kStatusY = 154;
    static constexpr int kContentBottom = 152;
};

#endif  // FAX_UI_RENDERER_H
