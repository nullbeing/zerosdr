#include "ui/ui_theme.h"

#include <iostream>

#include "app_config.h"
#include "framebuffer.h"

namespace ui {

namespace {
int g_retro = -1;

void paperInk(Paper paper, int& pr, int& pg, int& pb, int& ir, int& ig,
              int& ib) {
    switch (paper) {
        case Paper::Amber:
            pr = 255; pg = 176; pb = 32; ir = 48; ig = 18; ib = 0;
            break;
        case Paper::Green:
            pr = 176; pg = 226; pb = 186; ir = 0; ig = 44; ib = 22;
            break;
        case Paper::Cyan:
            pr = 176; pg = 226; pb = 236; ir = 0; ig = 40; ib = 52;
            break;
        case Paper::Grey:
            pr = 214; pg = 220; pb = 226; ir = 26; ig = 30; ib = 36;
            break;
        case Paper::Cream:
        default:
            pr = 242; pg = 234; pb = 212; ir = 42; ig = 36; ib = 26;
            break;
    }
}
}  // namespace

bool retro() {
    // Read every call: the very first page (SDR) can render before any
    // cache refresh, and a stale false would leave it in the dark palette.
    const auto& data = AppConfig::instance().data();
    const auto it = data.find("ui");
    if (it != data.end() && it->is_object()) {
        const auto theme = it->find("theme");
        if (theme != it->end() && theme->is_string()) {
            return theme->get<std::string>() == "retro";
        }
    }
    return false;
}

void refreshTheme() {}

bool loadRetroText(TtfText& font, int pixel_size) {
    static const char* const kCandidates[] = {
        "/usr/share/fonts/truetype/ibm-plex/IBMPlexMono-Medium.ttf",
        "/usr/share/fonts/truetype/ibm-plex/IBMPlexMono-Regular.ttf",
        "/usr/share/fonts/truetype/ibm-plex/IBMPlexMono-Text.ttf",
    };
    for (const char* path : kCandidates) {
        if (font.load(path, pixel_size)) return true;
    }
    return loadDefaultUiFont(font, pixel_size);
}

bool loadRetroDisplay(TtfText& font, int pixel_size) {
    static const char* const kCandidates[] = {
        "/usr/share/fonts/truetype/ibm-plex/IBMPlexMono-SemiBold.ttf",
        "/usr/share/fonts/truetype/ibm-plex/IBMPlexMono-Bold.ttf",
    };
    for (const char* path : kCandidates) {
        if (font.load(path, pixel_size)) return true;
    }
    return loadRetroText(font, pixel_size);
}

bool loadAviationText(TtfText& font, int pixel_size, bool bold) {
    const char* path = bold
        ? "/usr/share/fonts/opentype/b612/B612Mono-Bold.otf"
        : "/usr/share/fonts/opentype/b612/B612Mono-Regular.otf";
    if (font.load(path, pixel_size)) return true;
    return loadRetroText(font, pixel_size);
}

void applyPaper(Framebuffer& fb, Paper paper, int inverse_top,
                int inverse_bottom) {
    int pr, pg, pb, ir, ig, ib;
    paperInk(paper, pr, pg, pb, ir, ig, ib);

    uint16_t* px = fb.pixels();
    const int n = fb.pixelCount();
    const int width = fb.getWidth() > 0 ? fb.getWidth() : 320;
    for (int i = 0; i < n; ++i) {
        const uint16_t c = px[i];
        const int r = ((c >> 11) & 0x1F) << 3;
        const int g = ((c >> 5) & 0x3F) << 2;
        const int b = (c & 0x1F) << 3;

        const int y = i / width;
        const bool band = (y < inverse_top) ||
                          (inverse_bottom >= 0 && y >= inverse_bottom);
        const int qr = band ? ir : pr;
        const int qg = band ? ig : pg;
        const int qb = band ? ib : pb;
        const int kr = band ? pr : ir;
        const int kg = band ? pg : ig;
        const int kb = band ? pb : ib;

        // Keep red alerts readable on paper (lighter red on a dark band).
        if (r > 70 && r > 2 * g && r > 2 * b) {
            const int rr = band ? 230 : 150;
            const int rg = band ? 90 : 24;
            const int rb = band ? 70 : 18;
            px[i] = static_cast<uint16_t>(((rr >> 3) << 11) |
                                          ((rg >> 2) << 5) | (rb >> 3));
            continue;
        }

        const int luma = (77 * r + 150 * g + 29 * b) >> 8;  // 0..255
        const int t = luma > 255 ? 255 : luma;
        const int R = (qr * (255 - t) + kr * t) / 255;
        const int G = (qg * (255 - t) + kg * t) / 255;
        const int B = (qb * (255 - t) + kb * t) / 255;
        px[i] = static_cast<uint16_t>(((R >> 3) << 11) | ((G >> 2) << 5) |
                                      (B >> 3));
    }
}

void tintPaperBand(Framebuffer& fb, Paper paper, int y, int h,
                   float amount) {
    int pr, pg, pb, ir, ig, ib;
    paperInk(paper, pr, pg, pb, ir, ig, ib);
    amount = std::clamp(amount, 0.0f, 1.0f);

    const int width = fb.getWidth() > 0 ? fb.getWidth() : 320;
    const int height = fb.getHeight();
    const int y0 = std::max(0, y);
    const int y1 = std::min(height, y + h);
    if (y1 <= y0) return;

    uint16_t* px = fb.pixels();
    for (int row = y0; row < y1; ++row) {
        for (int x = 0; x < width; ++x) {
            const int i = row * width + x;
            const uint16_t c = px[i];
            const int r = ((c >> 11) & 0x1F) << 3;
            const int g = ((c >> 5) & 0x3F) << 2;
            const int b = (c & 0x1F) << 3;
            const int R = static_cast<int>(r + (ir - r) * amount);
            const int G = static_cast<int>(g + (ig - g) * amount);
            const int B = static_cast<int>(b + (ib - b) * amount);
            px[i] = static_cast<uint16_t>(((R >> 3) << 11) | ((G >> 2) << 5) |
                                          (B >> 3));
        }
    }
}

}  // namespace ui
