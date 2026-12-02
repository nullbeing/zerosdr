#include "ui/fax_ui_renderer.h"

#include "font.h"
#include "ui/mono_font.h"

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

bool FaxUIRenderer::ensureFreqFont() const {
    if (freq_font_loaded_) return freq_font_.valid();
    freq_font_loaded_ = true;
    return loadMonoFont(freq_font_, 20);
}

bool FaxUIRenderer::ensureSmallFont() const {
    if (small_font_loaded_) return small_font_.valid();
    small_font_loaded_ = true;
    return loadMonoFont(small_font_, 12);
}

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

}  // namespace

void FaxUIRenderer::render(const FaxView& view) {
    fb_.fillRect(0, 0, 320, 170, kBg);

    int top = 0;
    if (view.strip) {
        drawSpectrum(0, kSpecH, view);
        drawWaterfall(kSpecH, kWfH, view);
        top = kSpecH + kWfH;
    }
    const int content_h = kContentBottom - top;

    if (view.decoder.height() > 0) {
        drawChart(top, content_h, view);
    } else {
        drawWait(top, content_h, view);
    }

    // Banner for SAVED / PRESET messages, over the picture when there is one.
    if (view.decoder.height() > 0 && !view.message.empty()) {
        fb_.fillRect(0, kContentBottom - 12, 320, 12, kPanel);
        char clipped[54];
        std::snprintf(clipped, sizeof(clipped), "%s", view.message.c_str());
        drawSmall(2, kContentBottom - 9, clipped, kGreen);
    }

    drawStatus(view);
    if (view.list_open) drawPresetList(view);

}

void FaxUIRenderer::drawSpectrum(int y, int h, const FaxView& view) {
    fb_.fillRect(0, y, 320, h, 0x0882);
    for (int i = 1; i < 3; ++i) {
        fb_.fillRect(0, y + (h * i) / 3, 320, 1, kGrid);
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
                fb_.drawPixel(x, py, kGreen);
            } else {
                const int a = std::min(prev_y, py);
                const int b = std::max(prev_y, py);
                for (int yy = a; yy <= b; ++yy) fb_.drawPixel(x, yy, kGreen);
            }
            prev_y = py;
        }
    }

    // Centre (tuned LO) and the +1.9 kHz fax carrier marker.
    fb_.fillRect(159, y + 1, 1, h - 2, kDim);
    const int fax_x = 160 + static_cast<int>(1900.0 /
                      (view.span_hz > 0.0 ? view.span_hz : 16000.0) * 320.0);
    if (fax_x > 2 && fax_x < 318) {
        fb_.fillRect(fax_x, y + 1, 1, h - 2, kAccent);
        drawSmall(std::min(fax_x + 2, 276), y + 2, "1.9k", kAccent);
    }

    char buf[20];
    // Which band the panadapter is looking at, right above the centre marker.
    std::snprintf(buf, sizeof(buf), "%.4fM", view.frequency_hz / 1e6);
    if (ensureSmallFont()) {
        const int label_w = small_font_.textWidth(buf);
        small_font_.draw(fb_, 160 - label_w / 2, y + 11, buf, kText);
    } else {
        drawSmall(160 - smallWidth(buf) / 2, y + 1, buf, kText);
    }
    if (view.snr_db > 0.5f) {
        const uint16_t c = view.snr_db >= 15.0f ? kGreen
                          : view.snr_db >= 6.0f ? kAccent : kDim;
        drawSmall(240, y + 1, "SNR", kDim);
        std::snprintf(buf, sizeof(buf), "%3.0f", view.snr_db);
        drawSmall(268, y + 1, buf, c);
    }
    std::snprintf(buf, sizeof(buf), "-%.0fk", (view.span_hz / 2) / 1000.0);
    drawSmall(2, y + h - 9, buf, kDim);
    std::snprintf(buf, sizeof(buf), "+%.0fk", (view.span_hz / 2) / 1000.0);
    drawSmall(320 - smallWidth(buf) - 2, y + h - 9, buf, kDim);
    std::snprintf(buf, sizeof(buf), "%.0f", static_cast<double>(hi));
    drawSmall(2, y + 1, buf, kDim);
}

void FaxUIRenderer::drawWaterfall(int y, int h, const FaxView& view) {
    fb_.fillRect(0, y, 320, h, kBg);
    if (view.waterfall == nullptr || view.wf_width <= 0 || view.wf_height <= 0) {
        return;
    }
    for (int row = 0; row < h; ++row) {
        const int src = (view.wf_head + row) % view.wf_height;
        const uint8_t* line = view.waterfall + static_cast<size_t>(src) * view.wf_width;
        for (int x = 0; x < 320; ++x) {
            const int sx = x * view.wf_width / 320;
            fb_.drawPixel(x, y + row, heat565(line[sx]));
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

    const float scale = std::min(320.0f / static_cast<float>(width),
                                 static_cast<float>(h) /
                                     static_cast<float>(height));
    const int dst_w = std::max(1, static_cast<int>(width * scale));
    const int dst_h = std::max(1, static_cast<int>(height * scale));
    const int ox = (320 - dst_w) / 2;
    const int oy = y + (h - dst_h) / 2;

    const uint8_t* px = view.decoder.pixels();
    for (int dy = 0; dy < dst_h; ++dy) {
        const int ty = std::min(height - 1, static_cast<int>(dy / scale));
        for (int dx = 0; dx < dst_w; ++dx) {
            const int tx = std::min(width - 1, static_cast<int>(dx / scale));
            const int col = view.rotate
                ? (((src_w - 1 - ty + view.phase) % src_w) + src_w) % src_w
                : ((tx + view.phase) % src_w + src_w) % src_w;
            const uint8_t v =
                px[static_cast<size_t>(view.rotate ? tx : ty) * src_w + col];
            fb_.drawPixel(ox + dx, oy + dy, gray565(v));
        }
    }
}

void FaxUIRenderer::drawWait(int y, int h, const FaxView& view) {
    drawText(8, y + 1, "HF WEATHER FAX", kAccent);

    char line[48];
    std::snprintf(line, sizeof(line), "%.4f MHz  USB", view.frequency_hz / 1e6);
    if (ensureFreqFont()) {
        freq_font_.draw(fb_, 8, y + 34, line, kText);
    } else {
        drawText(8, y + 19, line, kText);
    }

    if (!view.station.empty()) {
        drawSmall(8, y + 37, view.station.c_str(), kAccent);
    }
    if (!view.message.empty()) {
        const bool alert = view.message.rfind("FAX ON AIR", 0) == 0;
        drawSmall(110, y + 37, view.message.c_str(), alert ? kAccent : kDim);
    }

    const int my = y + 48;
    drawMeter(8, my, 168, "300Hz", view.decoder.startTone(), kGreen);
    drawMeter(8, my + 11, 168, "1900Hz", view.decoder.subcarrier(), kAccent);
    drawMeter(8, my + 22, 168, "450Hz", view.decoder.stopTone(), kDim);

    // Fixed columns: the value fields have a constant width, so the labels
    // never move while the numbers change.
    const uint16_t snr_color = view.snr_db >= 15.0f ? kGreen
                               : view.snr_db >= 6.0f ? kAccent
                                                     : kDim;
    char value[16];
    drawSmall(188, my, "SNR", kDim);
    std::snprintf(value, sizeof(value), "%+3.0f", view.snr_db);
    drawSmall(216, my, value, snr_color);
    drawSmall(244, my, "dB", kDim);

    drawSmall(188, my + 11, "OFF", kDim);
    if (view.snr_db >= 6.0f) {
        std::snprintf(value, sizeof(value), "%+5.0f", view.carrier_off_hz);
    } else {
        std::snprintf(value, sizeof(value), "%5s", "--");
    }
    drawSmall(216, my + 11, value, kText);
    drawSmall(260, my + 11, "Hz", kDim);

    drawSmall(188, my + 22, "VIDEO", kDim);
    std::snprintf(value, sizeof(value), "%3d",
                  static_cast<int>(view.decoder.video() * 100.0f));
    drawSmall(230, my + 22, value, kText);
    drawSmall(252, my + 22, "%", kDim);
}

void FaxUIRenderer::drawStatus(const FaxView& view) {
    fb_.fillRect(0, kStatusY, 320, 10, kPanel);
    char status[64];
    std::snprintf(status, sizeof(status), "%s %5.4fM",
                  view.decoder.stateName(), view.frequency_hz / 1e6);
    drawSmall(2, kStatusY + 1, status, kText);
    std::snprintf(status, sizeof(status), "%d LN", view.decoder.height());
    drawSmall(108, kStatusY + 1, status, kDim);
    std::snprintf(status, sizeof(status), "%s",
                  view.agc ? "AGC" : (view.gain_tenths >= 0 ? "MAN" : "AUTO"));
    drawSmall(178, kStatusY + 1, status, kDim);
    if (!view.receiving) {
        drawSmall(250, kStatusY + 1, "STOPPED", kAccent);
    } else if (view.decoder.state() == wefax::State::Image) {
        drawSmall(250, kStatusY + 1, "RX", kGreen);
    } else if (view.decoder.state() == wefax::State::Done) {
        drawSmall(250, kStatusY + 1, "DONE", kAccent);
    } else {
        drawSmall(250, kStatusY + 1, "WAIT", kDim);
    }
}

void FaxUIRenderer::drawPresetList(const FaxView& view) {
    fb_.fillRect(6, 10, 308, 148, kPanel);
    fb_.drawRect(6, 10, 308, 148, kText);
    drawText(14, 14, "PRESETS", kAccent);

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
            if (sel) fb_.fillRect(10, ry - 1, 300, 10, kGrid);
            char row[48];
            std::snprintf(row, sizeof(row), "%s%-8s %11.4f MHz%s",
                          sel ? ">" : " ", list->at(idx).name.c_str(),
                          list->at(idx).hz / 1e6,
                          list->at(idx).custom ? " *" : "");
            drawSmall(12, ry, row, sel ? kAccent : kText);
        }
    }
    drawSmall(12, 146, "ENTER TUNE   U ADD   D DEL   ESC", kDim);
}

void FaxUIRenderer::renderHelp() {
    fb_.fillRect(4, 12, 312, 146, kPanel);
    fb_.drawRect(4, 12, 312, 146, kText);
    drawText(12, 16, "FAX KEYS", kAccent);
    drawSmall(252, 22, "H = CLOSE", kDim);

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
        if (r.key[0] != '\0') drawSmall(12, y, r.key, kAccent);
        drawSmall(r.dim ? 12 : 68, y, r.text, r.dim ? kDim : kText);
        y += 9;
    }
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
