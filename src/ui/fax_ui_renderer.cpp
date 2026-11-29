#include "ui/fax_ui_renderer.h"

#include "font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

uint16_t gray565(int value) {
    const int v = std::clamp(value, 0, 255);
    const uint16_t r = static_cast<uint16_t>(v >> 3);
    const uint16_t g = static_cast<uint16_t>(v >> 2);
    const uint16_t b = static_cast<uint16_t>(v >> 3);
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

}  // namespace

FaxUIRenderer::FaxUIRenderer(Framebuffer& fb) : fb_(fb) {}

void FaxUIRenderer::drawText(int x, int y, const char* text, uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const char c = *p;
        if (c < 0x20 || c > 0x7e) {
            cursor += FONT_8X16_WIDTH;
            continue;
        }
        const uint8_t* glyph = font8x16[c - 0x20];
        for (int row = 0; row < FONT_8X16_HEIGHT; ++row) {
            const uint8_t line = glyph[row];
            for (int col = 0; col < FONT_8X16_WIDTH; ++col) {
                if (line & (0x80 >> col)) {
                    fb_.drawPixel(cursor + col, y + row, color);
                }
            }
        }
        cursor += FONT_8X16_WIDTH + 1;
    }
}

void FaxUIRenderer::drawSmall(int x, int y, const char* text,
                              uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const char c = *p;
        if (c >= 0x20 && c <= 0x7e) {
            const uint8_t* glyph = font6x8[c - 0x20];
            for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
                const uint8_t line = glyph[row];
                for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                    if (line & (0x80 >> col)) {
                        fb_.drawPixel(cursor + col, y + row, color);
                    }
                }
            }
        }
        cursor += FONT_6X8_WIDTH + 1;
    }
}

int FaxUIRenderer::smallWidth(const char* text) const {
    return text ? static_cast<int>(std::strlen(text)) *
                      (FONT_6X8_WIDTH + 1)
                : 0;
}

void FaxUIRenderer::drawMeter(int x, int y, int w, const char* label,
                              float value, uint16_t color) {
    const int label_w = static_cast<int>(std::strlen(label)) * 7;
    drawSmall(x, y, label, kDim);
    const int bx = x + label_w + 4;
    const int bw = w - label_w - 4;
    fb_.fillRect(bx, y + 1, bw, 5, kGrid);
    const int fill = static_cast<int>(std::clamp(value, 0.0f, 1.0f) * bw);
    if (fill > 0) fb_.fillRect(bx, y + 1, fill, 5, color);
}

void FaxUIRenderer::render(const wefax::Decoder& decoder,
                           uint32_t frequency_hz, int gain_tenths, bool agc,
                           bool receiving, const std::string& message,
                           bool rotate, int phase) {
    fb_.fillRect(0, 0, 320, 170, kBg);

    const int image_h = 158;
    const int src_w = decoder.width();
    const int src_h = decoder.height();
    // Many HF fax charts (JMH/HLL2) are drummed rotated: the chart text runs
    // along the scan direction, so the buffer has to be turned a quarter turn
    // to read it. `I` toggles this view.
    const int width = rotate ? src_h : src_w;
    const int height = rotate ? src_w : src_h;

    // width is 0 when the chart is rotated and nothing has been received
    // yet: dividing by it produced an inf/NaN scale and the draw loop ran
    // far outside the framebuffer (segfault on Enter after a chart ended).
    if (height > 0 && width > 0) {
        // Fit the chart into the screen while keeping the aspect ratio.
        const float scale = std::min(320.0f / static_cast<float>(width),
                                     static_cast<float>(image_h) /
                                         static_cast<float>(height));
        const int dst_w = std::max(1, static_cast<int>(width * scale));
        const int dst_h = std::max(1, static_cast<int>(height * scale));
        const int ox = (320 - dst_w) / 2;
        const int oy = (image_h - dst_h) / 2;
        const uint8_t* pixels = decoder.pixels();
        for (int y = 0; y < dst_h; ++y) {
            const int ty = std::min(height - 1,
                                    static_cast<int>(y / scale));
            for (int x = 0; x < dst_w; ++x) {
                const int tx = std::min(width - 1,
                                        static_cast<int>(x / scale));
                const int col = rotate
                    ? ((src_w - 1 - ty + phase) % src_w + src_w) % src_w
                    : (tx + phase) % src_w;
                const uint8_t v =
                    pixels[static_cast<size_t>(rotate ? tx : ty) * src_w + col];
                fb_.drawPixel(ox + x, oy + y, gray565(v));
            }
        }
    } else {
        drawText(8, 8, "HF WEATHER FAX", kAccent);
        char line[48];
        std::snprintf(line, sizeof(line), "%.4f MHz  USB",
                      frequency_hz / 1e6);
        drawText(8, 28, line, kText);
        drawSmall(8, 50, "WAITING FOR APT START TONE", kDim);
        if (message.empty()) {
            drawSmall(8, 62, "ENTER START  ESC BACK  S SAVE", kDim);
        } else {
            drawSmall(8, 62, message.c_str(), kAccent);
        }
        drawSmall(8, 74, "1-9 PRESET   +/- GAIN   H HELP", kDim);
        // Live tone meters: the operator can tell a fax from data bursts.
        drawMeter(8, 92, 150, "300Hz", decoder.startTone(), kGreen);
        drawMeter(8, 106, 150, "1900Hz", decoder.subcarrier(), kAccent);
        drawMeter(8, 120, 150, "450Hz", decoder.stopTone(), kDim);
        char video[32];
        std::snprintf(video, sizeof(video), "VIDEO %3d%%",
                      static_cast<int>(decoder.video() * 100.0f));
        drawSmall(8, 136, video, kText);
    }

    // A finished chart keeps the image on screen, so the SAVED / PRESET
    // message needs a banner over the picture - otherwise the operator
    // cannot tell that reception ended and the file was written.
    if (height > 0 && width > 0 && !message.empty()) {
        const int y = 148;
        fb_.fillRect(0, y, 320, 12, kPanel);
        char clipped[54];
        std::snprintf(clipped, sizeof(clipped), "%s", message.c_str());
        drawSmall(2, y + 3, clipped, kGreen);
    }

    // Status bar.
    fb_.fillRect(0, 160, 320, 10, kPanel);
    char status[64];
    std::snprintf(status, sizeof(status), "%s %5.4fM",
                  decoder.stateName(), frequency_hz / 1e6);
    drawSmall(2, 161, status, kText);
    // Line count is always the number of received scan lines, even when the
    // view is quarter-turned (where `height` is the chart width).
    std::snprintf(status, sizeof(status), "%d LN", src_h);
    drawSmall(108, 161, status, kDim);
    std::snprintf(status, sizeof(status), "%s",
                  agc ? "AGC" : (gain_tenths >= 0 ? "MAN" : "AUTO"));
    drawSmall(178, 161, status, kDim);
    if (!receiving) {
        drawSmall(250, 161, "STOPPED", kAccent);
    } else if (decoder.state() == wefax::State::Image) {
        drawSmall(250, 161, "RX", kGreen);
    } else {
        drawSmall(250, 161, "WAIT", kDim);
    }
}

void FaxUIRenderer::renderHelp() {
    fb_.fillRect(10, 24, 300, 122, kPanel);
    fb_.drawRect(10, 24, 300, 122, kText);
    drawText(18, 28, "FAX KEYS", kAccent);
    static const char* const lines[] = {
        "ENTER   START NOW / STOP + SAVE",
        "R       CLEAR, BACK TO WAIT",
        "S       SAVE WITHOUT STOPPING",
        "ESC     BACK TO SDR PAGE",
        "UP/DOWN SHIFT CHART PHASE",
        "LEFT/RIGHT  TUNE -/+ 100 HZ",
        "+/-     GAIN      G  AGC ON/OFF",
        "1-4     XSG 4.2/8.3/12.4/16.6M",
        "5-7     JMH 3.6/7.8/14.0M",
        "8/9/0   XSQ 16.8 / HLL2 / XSQ 4.2",
        "P       CYCLE ALL PRESETS",
        "I/M     ROTATE QUARTER TURN",
        "A  AUTO ALIGN    H  CLOSE HELP",
    };
    for (int i = 0; i < 14; ++i) {
        drawSmall(18, 38 + i * 7, lines[i], i < 4 ? kAccent : kText);
    }
    drawSmall(18, 136, "1.9 kHz BELOW THE PUBLISHED FREQ", kDim);
}

void FaxUIRenderer::renderDialog(const char* title, const char* message,
                                 const char* hint) {
    fb_.fillRect(20, 60, 280, 52, kPanel);
    fb_.drawRect(20, 60, 280, 52, kText);
    const int title_w = static_cast<int>(std::strlen(title)) * 9;
    drawText((320 - title_w) / 2, 66, title, kAccent);
    const int message_w = static_cast<int>(std::strlen(message)) * 7;
    drawSmall((320 - message_w) / 2, 88, message, kText);
    const int hint_w = static_cast<int>(std::strlen(hint)) * 7;
    drawSmall((320 - hint_w) / 2, 100, hint, kDim);
}
