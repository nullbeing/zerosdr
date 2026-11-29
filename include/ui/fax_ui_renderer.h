#ifndef FAX_UI_RENDERER_H
#define FAX_UI_RENDERER_H

#include "framebuffer.h"
#include "wefax/wefax_decoder.h"

#include <cstdint>
#include <string>

class FaxUIRenderer {
public:
    explicit FaxUIRenderer(Framebuffer& fb);

    void render(const wefax::Decoder& decoder, uint32_t frequency_hz,
                int gain_tenths, bool agc, bool receiving,
                const std::string& message, bool rotate = false,
                int phase = 0);
    void renderHelp();
    void renderDialog(const char* title, const char* message,
                      const char* hint);

private:
    void drawText(int x, int y, const char* text, uint16_t color);
    void drawSmall(int x, int y, const char* text, uint16_t color);
    int smallWidth(const char* text) const;
    void drawMeter(int x, int y, int w, const char* label, float value,
                   uint16_t color);

    Framebuffer& fb_;

    static constexpr uint16_t kBg = 0x0841;
    static constexpr uint16_t kPanel = 0x10A2;
    static constexpr uint16_t kGrid = 0x2124;
    static constexpr uint16_t kDim = 0x8410;
    static constexpr uint16_t kText = 0xCE79;
    static constexpr uint16_t kAccent = 0xFD20;
    static constexpr uint16_t kGreen = 0x07E0;
};

#endif  // FAX_UI_RENDERER_H
