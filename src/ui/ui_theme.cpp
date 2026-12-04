#include "ui/ui_theme.h"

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
    if (g_retro >= 0) return g_retro == 1;
    bool on = false;
    const auto& data = AppConfig::instance().data();
    const auto it = data.find("ui");
    if (it != data.end() && it->is_object()) {
        const auto theme = it->find("theme");
        if (theme != it->end() && theme->is_string() &&
            theme->get<std::string>() == "retro") {
            on = true;
        }
    }
    g_retro = on ? 1 : 0;
    return on;
}

void refreshTheme() { g_retro = -1; }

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

void applyPaper(Framebuffer& fb, Paper paper) {
    int pr, pg, pb, ir, ig, ib;
    paperInk(paper, pr, pg, pb, ir, ig, ib);

    uint16_t* px = fb.pixels();
    const int n = fb.pixelCount();
    for (int i = 0; i < n; ++i) {
        const uint16_t c = px[i];
        const int r = ((c >> 11) & 0x1F) << 3;
        const int g = ((c >> 5) & 0x3F) << 2;
        const int b = (c & 0x1F) << 3;

        // Keep red alerts readable on paper.
        if (r > 70 && r > 2 * g && r > 2 * b) {
            const int rr = 150;
            const int rg = 24;
            const int rb = 18;
            px[i] = static_cast<uint16_t>(((rr >> 3) << 11) |
                                          ((rg >> 2) << 5) | (rb >> 3));
            continue;
        }

        const int luma = (77 * r + 150 * g + 29 * b) >> 8;  // 0..255
        const int t = luma > 255 ? 255 : luma;
        const int R = (pr * (255 - t) + ir * t) / 255;
        const int G = (pg * (255 - t) + ig * t) / 255;
        const int B = (pb * (255 - t) + ib * t) / 255;
        px[i] = static_cast<uint16_t>(((R >> 3) << 11) | ((G >> 2) << 5) |
                                      (B >> 3));
    }
}

}  // namespace ui
