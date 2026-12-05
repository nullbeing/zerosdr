#include "ui/fax_ui_renderer.h"

#include "ui/ui_theme.h"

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
    drawSmall(x, y, label, pal_.dim);
    const int bx = x + label_w + 4;
    const int bw = w - label_w - 4;
    fb_.fillRect(bx, y + 1, bw, 5, pal_.grid);
    const int fill = static_cast<int>(std::clamp(value, 0.0f, 1.0f) * bw);
    if (fill > 0) fb_.fillRect(bx, y + 1, fill, 5, color);
}

namespace {

uint16_t rgb565(int r, int g, int b) {
    r = std::clamp(r, 0, 255);
    g = std::clamp(g, 0, 255);
    b = std::clamp(b, 0, 255);
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Waterfall colour ramp: black -> blue -> cyan -> yellow -> white.
uint16_t heat565(int v) {
    v = std::clamp(v, 0, 255);
    int r = 0, g = 0, b = 0;
    if (v < 64) {
        b = v * 4;
    } else if (v < 128) {
        g = (v - 64) * 4;
        b = 255;
    } else if (v < 192) {
        r = (v - 128) * 4;
        g = 255;
        b = 255 - (v - 128) * 4;
    } else {
        r = 255;
        g = 255 - (v - 192) * 4;
        b = 0;
    }
    return rgb565(r, g, b);
}

uint16_t duotone565(int v, uint16_t paper, uint16_t ink) {
    const int t = 255 - std::clamp(v, 0, 255);
    const int pr = ((paper >> 11) & 0x1F) << 3;
    const int pg = ((paper >> 5) & 0x3F) << 2;
    const int pb = (paper & 0x1F) << 3;
    const int ir = ((ink >> 11) & 0x1F) << 3;
    const int ig = ((ink >> 5) & 0x3F) << 2;
    const int ib = (ink & 0x1F) << 3;
    const int r = (pr * (255 - t) + ir * t) / 255;
    const int g = (pg * (255 - t) + ig * t) / 255;
    const int b = (pb * (255 - t) + ib * t) / 255;
    return rgb565(r, g, b);
}

uint16_t thermal565(int v, uint16_t paper, uint16_t ink) {
    const int t = static_cast<int>(255.0 * std::pow(
        std::clamp(v, 0, 255) / 255.0, 1.5));
    return duotone565(255 - t, paper, ink);
}

}  // namespace

void FaxUIRenderer::ensureFonts() const {
    if (fonts_loaded_) return;
    fonts_loaded_ = true;
    ui::loadRetroText(header_font_, 12);
    ui::loadRetroDisplay(big_font_, 24);
    ui::loadRetroText(label_font_, 10);
}

void FaxUIRenderer::updatePalette() {
    if (ui::retro()) {
        // Amber paper, like the Scanner/Settings pages: dark ink on amber.
        pal_.bg = 0xFD80;         // #FFB000
        pal_.panel = 0xE4C0;      // darker amber band
        pal_.grid = 0xC420;       // #C08400
        pal_.dim = 0x7A80;        // #7A5200
        pal_.text = 0x28C0;       // #2A1A00 ink
        pal_.accent = 0xA200;     // deep burnt orange
        pal_.green = 0x0B60;      // dark green
        pal_.cyan = 0x0B60;
        pal_.red = 0xA000;
        pal_.header_bg = 0x28C0;  // ink bar
        pal_.header_fg = 0xFD80;  // amber text
        pal_.spec_bg = 0xFD80;
        pal_.trace = 0x28C0;
    } else {
        pal_.bg = 0x0841;
        pal_.panel = 0x10A2;
        pal_.grid = 0x2124;
        pal_.dim = 0x8410;
        pal_.text = 0xCE79;
        pal_.accent = 0xFD20;
        pal_.green = 0x07E0;
        pal_.cyan = 0x07FF;
        pal_.red = 0xF800;
        pal_.header_bg = 0x10A2;
        pal_.header_fg = 0x07FF;
        pal_.spec_bg = 0x0882;
        pal_.trace = 0x07E0;
    }
}

void FaxUIRenderer::drawHeader(const FaxView& view) {
    fb_.fillRect(0, 0, 320, 18, pal_.header_bg);
    if (header_font_.valid()) {
        header_font_.draw(fb_, 6, 14, "WEATHER FAX", pal_.header_fg);
    } else {
        drawText(6, 1, "WEATHER FAX", pal_.header_fg);
    }

    const char* state = view.receiving ? view.decoder.stateName() : "STOPPED";
    uint16_t color = pal_.dim;
    if (!view.receiving) {
        color = pal_.accent;
    } else if (view.decoder.state() == wefax::State::Image) {
        color = pal_.green;
    } else if (view.decoder.state() == wefax::State::Done) {
        color = pal_.accent;
    }
    if (ui::retro()) color = pal_.header_fg;
    if (label_font_.valid()) {
        const int w = label_font_.textWidth(state);
        label_font_.draw(fb_, 314 - w, 14, state, color);
    } else {
        drawSmall(320 - smallWidth(state) - 2, 5, state, color);
    }
}

void FaxUIRenderer::drawTuning(const FaxView& view) {
    char text[24];
    std::snprintf(text, sizeof(text), "%.4f", view.frequency_hz / 1e6);

    const uint16_t freq_color = ui::retro() ? pal_.text : pal_.accent;
    int mhz_x = 4;
    if (big_font_.valid()) {
        big_font_.draw(fb_, 4, 46, text, freq_color);
        mhz_x = 4 + big_font_.textWidth(text) + 6;
    } else {
        drawText(6, 24, text, freq_color);
        mhz_x = 6 + static_cast<int>(std::strlen(text)) * 9 + 4;
    }
    if (label_font_.valid()) {
        label_font_.draw(fb_, mhz_x, 46, "MHz", pal_.dim);
        const int usb_x = mhz_x + label_font_.textWidth("MHz ") + 6;
        if (ui::retro()) {
            fb_.fillRect(usb_x, 40, 32, 10, pal_.text);
            label_font_.draw(fb_, usb_x + 5, 48, "USB", pal_.bg);
        } else {
            fb_.drawRect(usb_x, 40, 32, 10, pal_.grid);
            label_font_.draw(fb_, usb_x + 5, 48, "USB", pal_.cyan);
        }
    } else {
        drawSmall(mhz_x, 31, "MHz", pal_.dim);
    }

    const std::string station = view.station.empty() ? "NO STATION" : view.station;
    if (label_font_.valid()) {
        const int sw = label_font_.textWidth(station.c_str());
        label_font_.draw(fb_, 314 - sw, 30, station.c_str(), pal_.text);
        if (!view.message.empty()) {
            const bool alert = view.message.rfind("FAX ON AIR", 0) == 0;
            const int mw = label_font_.textWidth(view.message.c_str());
            label_font_.draw(fb_, 314 - mw, 44, view.message.c_str(),
                             alert ? pal_.green : pal_.dim);
        }
    }
}

void FaxUIRenderer::render(const FaxView& view) {
    updatePalette();
    fb_.fillRect(0, 0, 320, 170, pal_.bg);
    ensureFonts();

    const bool chart = view.decoder.height() > 0;
    if (chart) {
        drawHeader(view);
        int top = 20;
        if (view.strip) {
            drawSpectrum(20, 42, view);
            drawWaterfall(62, 20, view);
            top = 82;
        }
        // A hairline separates the chart from the panadapter and the paper
        // background of a duotone chart from the page.
        fb_.fillRect(0, top - 1, 320, 1, pal_.grid);
        drawChart(top, kContentBottom - top, view);
        if (!view.message.empty()) {
            fb_.fillRect(0, kContentBottom - 13, 320, 1, pal_.grid);
            fb_.fillRect(0, kContentBottom - 12, 320, 12, pal_.panel);
            char clipped[54];
            std::snprintf(clipped, sizeof(clipped), "%s", view.message.c_str());
            drawSmall(2, kContentBottom - 9, clipped, pal_.green);
        }
    } else {
        drawHeader(view);
        drawTuning(view);
        if (view.strip) {
            drawSpectrum(56, 44, view);
            drawWaterfall(100, 20, view);
        }
        drawWait(120, 32, view);
    }

    drawStatus(view);
    if (view.list_open) drawPresetList(view);
}

void FaxUIRenderer::drawSpectrum(int y, int h, const FaxView& view) {
    fb_.fillRect(0, y, 320, h, pal_.spec_bg);
    for (int i = 1; i < 3; ++i) {
        fb_.fillRect(0, y + (h * i) / 3, 320, 1, pal_.grid);
    }

    const float lo = view.spec_min_db;
    const float hi = view.spec_max_db;
    const float range = std::max(1.0f, hi - lo);

    if (view.spectrum != nullptr && view.spectrum_bins > 1) {
        const int n = view.spectrum_bins;
        const double fs = view.sample_rate > 0.0 ? view.sample_rate : 288000.0;
        const double span = view.span_hz > 0.0 ? view.span_hz : 16000.0;
        const int plot_top = y + 10;        // room for the dB label
        const int plot_bot = y + h - 12;    // room for the kHz labels
        int prev_y = -1;
        for (int x = 0; x < 320; ++x) {
            const double hz = ((x + 0.5) / 320.0 - 0.5) * span;
            int bin = n / 2 + static_cast<int>(hz / fs * n);
            bin = std::clamp(bin, 1, n - 2);
            // Peak-hold over the two neighbours so narrow carriers stay visible.
            const float db = std::max(view.spectrum[bin - 1],
                                      std::max(view.spectrum[bin],
                                               view.spectrum[bin + 1]));
            float t = (db - lo) / range;
            t = std::clamp(t, 0.0f, 1.0f);
            const int py = plot_bot -
                static_cast<int>(t * (plot_bot - plot_top));
            if (prev_y < 0) {
                fb_.drawPixel(x, py, pal_.trace);
            } else {
                const int a = std::min(prev_y, py);
                const int b = std::max(prev_y, py);
                for (int yy = a; yy <= b; ++yy) fb_.drawPixel(x, yy, pal_.trace);
            }
            prev_y = py;
        }
    }

    // Centre (tuned LO) and the +1.9 kHz fax carrier marker.
    fb_.fillRect(159, y + 1, 1, h - 2, pal_.dim);
    const int fax_x = 160 + static_cast<int>(1900.0 /
                      (view.span_hz > 0.0 ? view.span_hz : 16000.0) * 320.0);
    if (fax_x > 2 && fax_x < 318) {
        fb_.fillRect(fax_x, y + 1, 1, h - 2, pal_.accent);
        drawSmall(std::min(fax_x + 2, 276), y + 2, "1.9k", pal_.accent);
    }

    char buf[20];
    // Which band the panadapter is looking at, right above the centre marker.
    std::snprintf(buf, sizeof(buf), "%.4fM", view.frequency_hz / 1e6);
    drawSmall(160 - smallWidth(buf) / 2, y + 1, buf, pal_.text);
    if (view.snr_db > 0.5f) {
        const uint16_t c = view.snr_db >= 15.0f ? pal_.green
                          : view.snr_db >= 6.0f ? pal_.accent : pal_.dim;
        drawSmall(240, y + 1, "SNR", pal_.dim);
        std::snprintf(buf, sizeof(buf), "%3.0f", view.snr_db);
        drawSmall(268, y + 1, buf, c);
    }
    std::snprintf(buf, sizeof(buf), "-%.0fk", (view.span_hz / 2) / 1000.0);
    drawSmall(2, y + h - 9, buf, pal_.dim);
    std::snprintf(buf, sizeof(buf), "+%.0fk", (view.span_hz / 2) / 1000.0);
    drawSmall(320 - smallWidth(buf) - 2, y + h - 9, buf, pal_.dim);
    std::snprintf(buf, sizeof(buf), "%.0f", static_cast<double>(hi));
    drawSmall(2, y + 1, buf, pal_.dim);
}

void FaxUIRenderer::drawWaterfall(int y, int h, const FaxView& view) {
    fb_.fillRect(0, y, 320, h, pal_.bg);
    if (view.waterfall == nullptr || view.wf_width <= 0 || view.wf_height <= 0) {
        return;
    }
    for (int row = 0; row < h; ++row) {
        const int src = (view.wf_head + row) % view.wf_height;
        const uint8_t* line = view.waterfall + static_cast<size_t>(src) * view.wf_width;
        for (int x = 0; x < 320; ++x) {
            const int sx = x * view.wf_width / 320;
            if (ui::retro()) {
                fb_.drawPixel(x, y + row,
                              thermal565(line[sx], pal_.bg, pal_.text));
            } else {
                fb_.drawPixel(x, y + row, heat565(line[sx]));
            }
        }
    }
}

void FaxUIRenderer::drawChart(int y, int h, const FaxView& view) {
    const int src_w = view.decoder.width();
    const int src_h = view.decoder.height();
    if (src_w <= 0 || src_h <= 0) return;

    const int width = view.rotate ? src_h : src_w;
    const int height = view.rotate ? src_w : src_h;
    if (width <= 0 || height <= 0) return;

    float scale;
    int ox = 0;
    int oy = y;
    int dst_w = 320;
    int dst_h = 1;
    if (view.rotate) {
        // A quarter-turned chart is reviewed as a whole; fit both axes.
        scale = std::min(320.0f / static_cast<float>(width),
                         static_cast<float>(h) / static_cast<float>(height));
        dst_w = std::max(1, static_cast<int>(width * scale));
        dst_h = std::max(1, static_cast<int>(height * scale));
        ox = (320 - dst_w) / 2;
        oy = y + (h - dst_h) / 2;
    } else {
        // Keep the full 320-pixel line width at all times. Once the chart is
        // taller than the area the newest lines push the older ones up,
        // instead of shrinking the whole picture to fit.
        scale = 320.0f / static_cast<float>(width);
        dst_w = 320;
        dst_h = std::max(1, static_cast<int>(std::lround(height * scale)));
        oy = (dst_h > h) ? (y + h - dst_h) : y;
    }

    const uint8_t* px = view.decoder.pixels();
    for (int dy = 0; dy < dst_h; ++dy) {
        const int sy = oy + dy;
        if (sy < y || sy >= y + h) continue;
        const int ty = std::min(height - 1, static_cast<int>(dy / scale));
        for (int dx = 0; dx < dst_w; ++dx) {
            const int tx = std::min(width - 1, static_cast<int>(dx / scale));
            const int col = view.rotate
                ? (((src_w - 1 - ty + view.phase) % src_w) + src_w) % src_w
                : ((tx + view.phase) % src_w + src_w) % src_w;
            const uint8_t v =
                px[static_cast<size_t>(view.rotate ? tx : ty) * src_w + col];
            if (ui::retro()) {
                fb_.drawPixel(ox + dx, sy,
                              duotone565(v, pal_.bg, pal_.text));
            } else {
                fb_.drawPixel(ox + dx, sy, gray565(v));
            }
        }
    }
}

void FaxUIRenderer::drawWait(int y, int h, const FaxView& view) {
    (void)h;
    ensureFonts();

    const auto meter = [&](int my, const char* label, float value,
                           uint16_t color, const char* value_text) {
        if (label_font_.valid()) {
            label_font_.draw(fb_, 6, my + 8, label, pal_.dim);
        } else {
            drawSmall(6, my + 1, label, pal_.dim);
        }
        const int bx = 64;
        const int bw = 120;
        fb_.fillRect(bx, my + 1, bw, 6, pal_.grid);
        const int fill =
            static_cast<int>(std::clamp(value, 0.0f, 1.0f) * bw);
        if (fill > 0) fb_.fillRect(bx, my + 1, fill, 6, color);
        fb_.fillRect(bx + bw / 2, my, 1, 8, pal_.dim);
        if (label_font_.valid()) {
            const int vw = label_font_.textWidth(value_text);
            label_font_.draw(fb_, bx + bw + 8, my + 8, value_text, pal_.text);
            (void)vw;
        } else {
            drawSmall(bx + bw + 8, my + 1, value_text, pal_.text);
        }
    };

    char value[16];
    std::snprintf(value, sizeof(value), "%3.0f%%",
                  view.decoder.startTone() * 100.0f);
    meter(y, "300 Hz", view.decoder.startTone(), pal_.green, value);
    std::snprintf(value, sizeof(value), "%3.0f%%",
                  view.decoder.subcarrier() * 100.0f);
    meter(y + 11, "1900 Hz", view.decoder.subcarrier(), pal_.accent, value);
    std::snprintf(value, sizeof(value), "%3.0f%%",
                  view.decoder.stopTone() * 100.0f);
    meter(y + 22, "450 Hz", view.decoder.stopTone(), pal_.dim, value);

    // Quality column on the right.
    const uint16_t snr_color = view.snr_db >= 15.0f ? pal_.green
                               : view.snr_db >= 6.0f ? pal_.accent
                                                     : pal_.dim;
    const int rx = 250;
    if (label_font_.valid()) {
        label_font_.draw(fb_, rx, y + 8, "SNR", pal_.dim);
        std::snprintf(value, sizeof(value), "%+3.0f", view.snr_db);
        label_font_.draw(fb_, rx + 28, y + 8, value, snr_color);
        label_font_.draw(fb_, rx + 54, y + 8, "dB", pal_.dim);

        label_font_.draw(fb_, rx, y + 19, "OFF", pal_.dim);
        if (view.snr_db >= 6.0f) {
            std::snprintf(value, sizeof(value), "%+5.0f", view.carrier_off_hz);
        } else {
            std::snprintf(value, sizeof(value), "%5s", "--");
        }
        label_font_.draw(fb_, rx + 28, y + 19, value, pal_.text);

        label_font_.draw(fb_, rx, y + 30, "VID", pal_.dim);
        std::snprintf(value, sizeof(value), "%3d%%",
                      static_cast<int>(view.decoder.video() * 100.0f));
        label_font_.draw(fb_, rx + 28, y + 30, value, pal_.text);
    } else {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "SNR%+3.0f", view.snr_db);
        drawSmall(rx, y + 1, buf, snr_color);
        std::snprintf(buf, sizeof(buf), "OFF%+5.0f", view.carrier_off_hz);
        drawSmall(rx, y + 12, buf, pal_.text);
        std::snprintf(buf, sizeof(buf), "VID %3.0f%%",
                      view.decoder.video() * 100.0f);
        drawSmall(rx, y + 23, buf, pal_.text);
    }
}

void FaxUIRenderer::drawStatus(const FaxView& view) {
    fb_.fillRect(0, kStatusY, 320, 16, pal_.panel);
    fb_.fillRect(0, kStatusY, 320, 1, pal_.grid);

    const char* state = view.receiving ? view.decoder.stateName() : "STOPPED";
    uint16_t color = pal_.dim;
    if (!view.receiving) {
        color = pal_.accent;
    } else if (view.decoder.state() == wefax::State::Image) {
        color = pal_.green;
    } else if (view.decoder.state() == wefax::State::Done) {
        color = pal_.accent;
    }

    char freq[24];
    std::snprintf(freq, sizeof(freq), "%.4f MHz", view.frequency_hz / 1e6);
    char right[32];
    std::snprintf(right, sizeof(right), "%d LN  %s", view.decoder.height(),
                  view.agc ? "AGC"
                           : (view.gain_tenths >= 0 ? "MAN" : "AUTO"));

    if (label_font_.valid()) {
        int x = 6;
        label_font_.draw(fb_, x, kStatusY + 12, state, color);
        x += label_font_.textWidth(state) + 10;
        label_font_.draw(fb_, x, kStatusY + 12, freq, pal_.text);
        const int rw = label_font_.textWidth(right);
        label_font_.draw(fb_, 314 - rw, kStatusY + 12, right, pal_.dim);
    } else {
        drawSmall(6, kStatusY + 4, state, color);
        drawSmall(6 + smallWidth(state) + 10, kStatusY + 4, freq, pal_.text);
        drawSmall(314 - smallWidth(right), kStatusY + 4, right, pal_.dim);
    }
}

void FaxUIRenderer::drawPresetList(const FaxView& view) {
    fb_.fillRect(6, 10, 308, 148, pal_.panel);
    fb_.drawRect(6, 10, 308, 148, pal_.text);
    drawText(14, 14, "PRESETS", pal_.accent);

    const std::vector<FaxPreset>* list = view.presets;
    if (list != nullptr && !list->empty()) {
        const int rows = 10;
        int start = view.list_cursor - rows / 2;
        start = std::clamp(start, 0,
                           std::max(0, static_cast<int>(list->size()) - rows));
        for (int i = 0; i < rows && start + i < static_cast<int>(list->size());
             ++i) {
            const int idx = start + i;
            const int ry = 36 + i * 10;
            const bool sel = idx == view.list_cursor;
            if (sel) fb_.fillRect(10, ry - 1, 300, 10, pal_.grid);
            char row[48];
            std::snprintf(row, sizeof(row), "%s%-8s %11.4f MHz%s",
                          sel ? ">" : " ", list->at(idx).name.c_str(),
                          list->at(idx).hz / 1e6,
                          list->at(idx).custom ? " *" : "");
            drawSmall(12, ry, row, sel ? pal_.accent : pal_.text);
        }
    }
    drawSmall(12, 146, "ENTER TUNE   U ADD   D DEL   ESC", pal_.dim);
}

void FaxUIRenderer::renderHelp() {
    fb_.fillRect(4, 12, 312, 146, pal_.panel);
    fb_.drawRect(4, 12, 312, 146, pal_.text);
    drawText(12, 16, "FAX KEYS", pal_.accent);
    drawSmall(252, 22, "H = CLOSE", pal_.dim);

    // Two clean columns: key at x=12, description at x=60. Nine pixel
    // leading keeps the 6x8 glyphs from touching.
    struct Row {
        const char* key;
        const char* text;
        bool dim;
    };
    static const Row rows[] = {
        {"ENTER", "start now / stop + save", false},
        {"R", "clear, back to WAIT", false},
        {"S", "save image now", false},
        {"ESC", "back to SDR page", false},
        {"L", "preset list", false},
        {"1-0", "quick preset, P = next", false},
        {"<- ->", "fine tune 100 Hz", false},
        {"+ -", "gain, G = AGC", false},
        {"UP/DN", "shift chart phase", false},
        {"I/M", "rotate 90 degrees", false},
        {"A", "auto align", false},
        {"SHIFT+Z", "panadapter strip on/off", false},
        {"", "1.9 kHz below the published carrier", true},
    };
    int y = 38;
    for (const Row& r : rows) {
        if (r.key[0] != '\0') drawSmall(12, y, r.key, pal_.accent);
        drawSmall(r.dim ? 12 : 68, y, r.text, r.dim ? pal_.dim : pal_.text);
        y += 9;
    }
}

void FaxUIRenderer::renderDialog(const char* title, const char* message,
                                 const char* hint) {
    fb_.fillRect(20, 60, 280, 52, pal_.panel);
    fb_.drawRect(20, 60, 280, 52, pal_.text);
    const int title_w = static_cast<int>(std::strlen(title)) * 9;
    drawText((320 - title_w) / 2, 66, title, pal_.accent);
    const int message_w = static_cast<int>(std::strlen(message)) * 7;
    drawSmall((320 - message_w) / 2, 88, message, pal_.text);
    const int hint_w = static_cast<int>(std::strlen(hint)) * 7;
    drawSmall((320 - hint_w) / 2, 100, hint, pal_.dim);
}
