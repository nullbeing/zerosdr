#include "ui/sdr_ui_renderer.h"

#include "ui/ui_theme.h"
#include "font.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>

namespace {

constexpr uint16_t kPaper = 0xFD80;
constexpr uint16_t kInk = 0x28C0;
constexpr uint16_t kDimBrown = 0x7A80;
constexpr uint16_t kGridBrown = 0xC420;
constexpr uint16_t kOrange = 0xA200;
constexpr uint16_t kPanelAmber = 0xE4C0;
constexpr uint16_t kScope = 0xE4A2;      // FFT window, a shade darker
constexpr uint16_t kScopeGrid = 0xC444;  // grid on the FFT window
constexpr uint16_t kDarkRed = 0xA000;

uint16_t mix565(uint16_t a, uint16_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const int ar = ((a >> 11) & 0x1F) << 3;
    const int ag = ((a >> 5) & 0x3F) << 2;
    const int ab = (a & 0x1F) << 3;
    const int br = ((b >> 11) & 0x1F) << 3;
    const int bg = ((b >> 5) & 0x3F) << 2;
    const int bb = (b & 0x1F) << 3;
    const int r = static_cast<int>(ar + (br - ar) * t);
    const int g = static_cast<int>(ag + (bg - ag) * t);
    const int bl = static_cast<int>(ab + (bb - ab) * t);
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) |
                                 (bl >> 3));
}

uint16_t mixPaperInk(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const int pr = ((kPaper >> 11) & 0x1F) << 3;
    const int pg = ((kPaper >> 5) & 0x3F) << 2;
    const int pb = (kPaper & 0x1F) << 3;
    const int ir = ((kInk >> 11) & 0x1F) << 3;
    const int ig = ((kInk >> 5) & 0x3F) << 2;
    const int ib = (kInk & 0x1F) << 3;
    const int r = static_cast<int>(pr + (ir - pr) * t);
    const int g = static_cast<int>(pg + (ig - pg) * t);
    const int b = static_cast<int>(pb + (ib - pb) * t);
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Spectrum fill gradient plus a five-stop waterfall ramp (0, 0.25, 0.5,
// 0.75, 1.0).
struct ThemeStop {
    float pos;
    uint16_t color;
};

// Spectrum fill gradient plus an eight-stop waterfall ramp. The ramps are
// classic SDR heat, Google Turbo and the matplotlib scientific colormaps.
struct Theme {
    const char* name;
    uint16_t spectrum_dark;
    uint16_t spectrum_mid;
    uint16_t spectrum_light;
    ThemeStop waterfall[8];
};

const Theme kThemes[] = {
    {"DEFAULT", 0x0320, 0x07E0, 0x9FE7,
     {{0.00f, 0x0862}, {0.14f, 0x1045}, {0.28f, 0x188A}, {0.42f, 0x1958},
      {0.56f, 0x22DF}, {0.70f, 0x455F}, {0.85f, 0x96DF}, {1.00f, 0xFFFF}}},
    {"CLASSIC", 0x0010, 0xF810, 0xFFEC,
     {{0.00f, 0x0000}, {0.14f, 0x0015}, {0.28f, 0x001F}, {0.42f, 0x801F},
      {0.56f, 0xF810}, {0.70f, 0xF800}, {0.85f, 0xFC00}, {1.00f, 0xFFEC}}},
    {"TURBO", 0x3087, 0x3D1F, 0xF627,
     {{0.00f, 0x3087}, {0.14f, 0x4235}, {0.28f, 0x3D1F}, {0.42f, 0x1E7A},
      {0.56f, 0x67ED}, {0.70f, 0xD746}, {0.85f, 0xFCC5}, {1.00f, 0xB0C0}}},
    {"INFERNO", 0x486D, 0xEB44, 0xFFF4,
     {{0.00f, 0x0000}, {0.14f, 0x1868}, {0.28f, 0x486D}, {0.42f, 0x78ED},
      {0.56f, 0xA16C}, {0.70f, 0xEB44}, {0.85f, 0xF687}, {1.00f, 0xFFF4}}},
    {"VIRIDIS", 0x3A51, 0x35AF, 0xFF24,
     {{0.00f, 0x400A}, {0.14f, 0x3A51}, {0.28f, 0x3351}, {0.42f, 0x1CF1},
      {0.56f, 0x35AF}, {0.70f, 0x6E6B}, {0.85f, 0xB6E5}, {1.00f, 0xFF24}}},
    {"PLASMA", 0x7015, 0xDAAD, 0xF7C4,
     {{0.00f, 0x0850}, {0.14f, 0x4013}, {0.28f, 0x7015}, {0.42f, 0x98B3},
      {0.56f, 0xB9B0}, {0.70f, 0xDAAD}, {0.85f, 0xEBCA}, {1.00f, 0xF7C4}}},
};

constexpr int kThemeCount = sizeof(kThemes) / sizeof(kThemes[0]);

uint16_t lerp565(uint16_t a, uint16_t b, float t) {
    const int ar = (a >> 11) & 0x1F;
    const int ag = (a >> 5) & 0x3F;
    const int ab = a & 0x1F;
    const int br = (b >> 11) & 0x1F;
    const int bg = (b >> 5) & 0x3F;
    const int bb = b & 0x1F;
    const int r = ar + static_cast<int>((br - ar) * t + 0.5f);
    const int g = ag + static_cast<int>((bg - ag) * t + 0.5f);
    const int bl = ab + static_cast<int>((bb - ab) * t + 0.5f);
    return static_cast<uint16_t>((r << 11) | (g << 5) | bl);
}

}  // namespace

SDRUIRenderer::SDRUIRenderer(Framebuffer& fb)
    : BaseUIRenderer(fb), theme_index_(0), wf_floor_(-80.0f), wf_ceiling_(-20.0f) {
    // Allocate waterfall pixel buffer (80 rows × 320 pixels)
    wf_pixels_.resize(WATERFALL_H * 320,
                      ui::retro() ? kPaper : COLOR_BG_DARK);
}

SDRUIRenderer::~SDRUIRenderer() {
}

void SDRUIRenderer::renderSpectrum(const std::vector<float>& magnitude, uint32_t center_freq, uint32_t span, uint32_t sample_rate, int demod_mode, uint32_t demod_bandwidth) {
    if (magnitude.empty()) return;

    // RETRO: the graph sits in a recessed amber window, one shade below
    // the paper sheet. It is not a black display.
    if (ui::retro()) {
        fb_.fillRect(0, 0, 320, SPECTRUM_H, kScope);
    }

    // Calculate zoom: extract center portion of magnitude based on span/sample_rate ratio
    float zoom_ratio = (float)span / sample_rate;
    if (zoom_ratio > 1.0f) zoom_ratio = 1.0f;
    if (zoom_ratio < 0.01f) zoom_ratio = 0.01f;  // Minimum 1% zoom

    size_t total_bins = magnitude.size();
    size_t display_bins = (size_t)(total_bins * zoom_ratio);
    if (display_bins < 4) display_bins = 4;  // Minimum 4 bins

    // Keep the FFT's DC bin (total_bins / 2 after the FFT shift) exactly
    // in the middle of the zoomed window, including odd display_bins.
    size_t start_bin = total_bins / 2 - display_bins / 2;
    if (start_bin + display_bins > total_bins) {
        start_bin = total_bins - display_bins;
    }
    std::vector<float> zoomed_mag(magnitude.begin() + start_bin,
                                   magnitude.begin() + start_bin + display_bins);

    // Find min/max for dB scale
    float min_mag = *std::min_element(zoomed_mag.begin(), zoomed_mag.end());
    float max_mag = *std::max_element(zoomed_mag.begin(), zoomed_mag.end());

    // Draw dB scale on left side
    drawDbScale(2, 10, SPECTRUM_H - 12, min_mag, max_mag);

    // Draw spectrum graph with zoomed data
    drawSpectrumGraph(zoomed_mag, 0, 0, 320, SPECTRUM_H, center_freq, span, demod_bandwidth);

    // Draw frequency axis below spectrum
    drawFreqAxis(center_freq, span, FREQAXIS_Y, FREQAXIS_H);
}

void SDRUIRenderer::renderWaterfall(const std::vector<float>& magnitude, uint32_t span, uint32_t sample_rate) {
    if (magnitude.empty() || sample_rate == 0) return;
    const bool retro = ui::retro();
    retro_ = retro;

    int width = 320;

    // Use the same center zoom as renderSpectrum(), otherwise a zoomed
    // spectrum and a full-band waterfall show different frequency ranges
    // and the signal appears misaligned with the center marker/axis.
    float zoom_ratio = (float)span / (float)sample_rate;
    if (zoom_ratio > 1.0f) zoom_ratio = 1.0f;
    if (zoom_ratio < 0.01f) zoom_ratio = 0.01f;

    size_t total_bins = magnitude.size();
    size_t display_bins = (size_t)(total_bins * zoom_ratio);
    if (display_bins < 4) display_bins = 4;
    if (display_bins > total_bins) display_bins = total_bins;
    size_t start_bin = total_bins / 2 - display_bins / 2;
    if (start_bin + display_bins > total_bins) {
        start_bin = total_bins - display_bins;
    }

    // Update dynamic range (exponential smoothing) over the displayed range
    float frame_min = magnitude[start_bin];
    float frame_max = magnitude[start_bin];
    for (size_t i = start_bin; i < start_bin + display_bins; i++) {
        frame_min = std::min(frame_min, magnitude[i]);
        frame_max = std::max(frame_max, magnitude[i]);
    }
    wf_floor_   = 0.95f * wf_floor_   + 0.05f * frame_min;
    wf_ceiling_ = 0.95f * wf_ceiling_ + 0.05f * frame_max;
    float range = wf_ceiling_ - wf_floor_;
    if (range < 1.0f) range = 1.0f;

    // Shift existing waterfall down by 1 row (memmove for performance)
    if (WATERFALL_H > 1) {
        memmove(&wf_pixels_[width], &wf_pixels_[0], (WATERFALL_H - 1) * width * sizeof(uint16_t));
    }

    // Render new line at top (row 0 of wf_pixels_)
    float line[320];
    for (int x = 0; x < width; x++) {
        size_t idx = start_bin + (size_t)((x * display_bins) / width);
        if (idx >= start_bin + display_bins) idx = start_bin + display_bins - 1;
        line[x] = magnitude[idx];
    }

    if (retro) {
        // Thermal paper has a soft stylus: smooth across frequency so a
        // single noisy FFT bin does not become a hard black dot.
        float pass1[320];
        for (int x = 0; x < width; ++x) {
            const float l = line[x > 0 ? x - 1 : 0];
            const float r = line[x + 1 < width ? x + 1 : width - 1];
            pass1[x] = (l + 2.0f * line[x] + r) * 0.25f;
        }
        for (int x = 0; x < width; ++x) {
            const float l = pass1[x > 0 ? x - 1 : 0];
            const float r = pass1[x + 1 < width ? x + 1 : width - 1];
            line[x] = (l + 2.0f * pass1[x] + r) * 0.25f;
        }
    }

    for (int x = 0; x < width; x++) {
        float norm = (line[x] - wf_floor_) / range;
        if (retro) {
            // Only the strongest 15 dB under the ceiling ink in, so the
            // noise floor stays on the sheet.
            constexpr float window = 15.0f;
            norm = (line[x] - (wf_ceiling_ - window)) / window;
        }
        norm = std::max(0.0f, std::min(1.0f, norm));

        uint16_t color = magnitudeToColor(norm);
        if (retro && WATERFALL_H > 1) {
            // Two-row persistence turns single-frame speckle into short
            // thermal streaks.
            color = mix565(wf_pixels_[width + x], color, 0.45f);
        }
        wf_pixels_[x] = color;
    }

    // Blit waterfall buffer to framebuffer at y=WATERFALL_Y
    for (int row = 0; row < WATERFALL_H; row++) {
        for (int x = 0; x < width; x++) {
            fb_.drawPixel(x, WATERFALL_Y + row, wf_pixels_[row * width + x]);
        }
    }
}

void SDRUIRenderer::renderStatusBar(uint32_t freq, uint32_t span, int gain, const char* freq_input,
                                  const char* demod_mode, float volume, bool squelch_open, float squelch,
                                  bool audio_enabled, bool agc_enabled, const char* step_label) {
    const bool retro = ui::retro();
    const uint16_t bar_bg = retro ? kInk : COLOR_STATUSBAR;
    const uint16_t bright = retro ? kPaper : COLOR_TEXT_BRIGHT;
    const uint16_t dimc = retro ? kPanelAmber : COLOR_TEXT_DIM;
    const uint16_t modec = retro ? 0xFDA0 : COLOR_RED;
    const uint16_t accent = retro ? kOrange : COLOR_YELLOW;
    const uint16_t chip_fg = retro ? kInk : COLOR_BLACK;
    const uint16_t chip_bg = retro ? kPaper : COLOR_WHITE;
    const uint16_t track = retro ? mix565(kInk, kPaper, 0.22f) : 0x2124;

    fb_.fillRect(0, STATUSBAR_Y, 320, STATUSBAR_H, bar_bg);

    // Frequency input mode replaces the whole bar with the typed value.
    if (freq_input != nullptr && freq_input[0] != '\0') {
        char input_display[32];
        snprintf(input_display, sizeof(input_display), "FREQ  %s MHz", freq_input);
        drawText(2, STATUSBAR_Y + 3, input_display, bright);
        return;
    }

    // Fixed slots keep the bar steady while values change width:
    // FREQ | MODE | STEP | GAIN | SPAN | SQL | VOL
    char freq_str[16];
    formatFrequency(freq, freq_str, sizeof(freq_str));
    drawText(2, STATUSBAR_Y + 3, freq_str, bright);

    if (audio_enabled) {
        drawText(64, STATUSBAR_Y + 3, demod_mode, modec);
    } else {
        drawText(64, STATUSBAR_Y + 3, "--", dimc);
    }

    if (step_label != nullptr) {
        const uint16_t step_color = (step_label[0] == 'A') ? dimc : bright;
        drawText(96, STATUSBAR_Y + 3, step_label, step_color);
    }

    char gain_str[16];
    if (agc_enabled) {
        snprintf(gain_str, sizeof(gain_str), "AGC");
        drawTextBg(136, STATUSBAR_Y + 3, gain_str, chip_fg, chip_bg);
    } else if (gain >= 0) {
        snprintf(gain_str, sizeof(gain_str), "+%ddB", gain / 10);
        drawTextBg(136, STATUSBAR_Y + 3, gain_str, chip_fg, chip_bg);
    } else {
        snprintf(gain_str, sizeof(gain_str), "AUTO");
        drawText(136, STATUSBAR_Y + 3, gain_str, dimc);
    }

    char span_str[16];
    if (span >= 1000000) {
        snprintf(span_str, sizeof(span_str), "%.1fM", span / 1e6);
    } else {
        snprintf(span_str, sizeof(span_str), "%dk", span / 1000);
    }
    drawText(178, STATUSBAR_Y + 3, span_str, dimc);

    char sq_str[8];
    uint16_t sq_color = dimc;
    if (squelch <= 0.0f) {
        snprintf(sq_str, sizeof(sq_str), "SQ:OFF");
    } else {
        snprintf(sq_str, sizeof(sq_str), "SQ:%d%%", (int)(squelch * 100));
        sq_color = squelch_open ? bright : accent;
    }
    drawText(216, STATUSBAR_Y + 3, sq_str, sq_color);

    if (audio_enabled) {
        drawText(262, STATUSBAR_Y + 3, "VOL", bright);

        const int bar_x = 290;
        const int bar_y = STATUSBAR_Y + 5;
        const int bar_w = 28;
        const int bar_h = 4;
        fb_.fillRect(bar_x, bar_y, bar_w, bar_h, track);
        int filled = (int)(std::clamp(volume, 0.0f, 1.0f) * bar_w);
        if (filled > 0) {
            fb_.fillRect(bar_x, bar_y, filled, bar_h,
                         squelch_open ? bright : kPaper);
        }
    }
}

void SDRUIRenderer::drawSpectrumGraph(const std::vector<float>& mag, int x, int y, int w, int h, uint32_t center_freq, uint32_t span, uint32_t demod_bandwidth) {
    if (mag.empty()) return;
    const bool retro = ui::retro();

    float min_mag = *std::min_element(mag.begin(), mag.end());
    float max_mag = *std::max_element(mag.begin(), mag.end());
    float range = max_mag - min_mag;
    if (range < 1.0f) range = 1.0f;

    // Dashed grid lines.
    for (int i = 1; i <= 3; i++) {
        int grid_y = y + (i * h) / 4;
        for (int gx = x; gx < x + w; gx += 4) {
            fb_.drawPixel(gx, grid_y, retro ? kScopeGrid : COLOR_GRID);
            fb_.drawPixel(gx + 1, grid_y, retro ? kScopeGrid : COLOR_GRID);
        }
    }

    const Theme& theme = kThemes[theme_index_];

    int center_x = x + w / 2;
    float pixels_per_hz = span > 0 ? (float)w / (float)span : 0.0f;
    int bw_half_width = (int)(demod_bandwidth / 2 * pixels_per_hz);
    int bw_left = center_x - bw_half_width;
    int bw_right = center_x + bw_half_width;

    if (retro) {
        // Pen plot: aggregate the bin span per column, smooth lightly, then
        // shade under the trace in the same amber family as the window.
        std::vector<float> trace((size_t)w, min_mag);
        for (int px = 0; px < w; ++px) {
            size_t first = (size_t)px * mag.size() / (size_t)w;
            size_t last = (size_t)(px + 1) * mag.size() / (size_t)w;
            if (last <= first) last = first + 1;
            if (last > mag.size()) last = mag.size();
            float peak = mag[first];
            for (size_t i = first; i < last; ++i) {
                peak = std::max(peak, mag[i]);
            }
            trace[(size_t)px] = peak;
        }
        std::vector<float> smooth = trace;
        for (int px = 0; px < w; ++px) {
            const float l = trace[(size_t)std::max(0, px - 1)];
            const float r = trace[(size_t)std::min(w - 1, px + 1)];
            smooth[(size_t)px] = (l + 2.0f * trace[(size_t)px] + r) * 0.25f;
        }

        auto y_for = [&](float v) {
            float norm = (v - min_mag) / range;
            norm = std::clamp(norm, 0.0f, 1.0f);
            int py = y + h - 1 - (int)(norm * (h - 3));
            return std::clamp(py, y, y + h - 1);
        };

        // The demodulator window is shown as two dotted guides, not as a
        // dark translucent block across the graph.
        for (int sy = y; sy < y + h; sy += 2) {
            if (bw_left >= x && bw_left < x + w)
                fb_.drawPixel(bw_left, sy, kOrange);
            if (bw_right >= x && bw_right < x + w)
                fb_.drawPixel(bw_right, sy, kOrange);
        }

        const uint16_t shade = mix565(kScope, kInk, 0.12f);
        for (int px = 0; px < w; ++px) {
            const int py = y_for(smooth[(size_t)px]);
            for (int fy = y + h - 1; fy >= py; --fy) {
                fb_.drawPixel(x + px, fy, shade);
            }
        }
        for (int px = 1; px < w; ++px) {
            fb_.drawLine(x + px - 1, y_for(smooth[(size_t)(px - 1)]),
                         x + px, y_for(smooth[(size_t)px]), kInk);
        }

        // Dashed centre marker keeps the middle readable without a bright
        // red stripe over the whole graph.
        for (int cy = y; cy < y + h; cy += 2) {
            fb_.drawPixel(center_x, cy, kDarkRed);
        }
        return;
    }

    // Draw spectrum with the active theme's gradient fill.
    for (int px = x; px < x + w; px++) {
        size_t i = (size_t)((px - x) * mag.size()) / (size_t)w;
        if (i >= mag.size()) i = mag.size() - 1;

        float norm = (mag[i] - min_mag) / range;
        int py = y + h - (int)(norm * (h - 2));
        py = std::max(y, std::min(y + h - 1, py));

        for (int fy = y + h - 1; fy >= py; fy--) {
            float fill_ratio = (float)(y + h - 1 - fy) / (float)(y + h - 1 - py + 1);
            uint16_t color = (fill_ratio < 0.5f) ? theme.spectrum_dark
                                                 : theme.spectrum_mid;
            if (fy == py) color = theme.spectrum_light;
            fb_.drawPixel(px, fy, color);
        }
    }

    // Demodulation bandwidth: translucent vertical shading.
    uint16_t shade_color = 0x2945;
    for (int bx = bw_left; bx <= bw_right; bx++) {
        if (bx >= x && bx < x + w) {
            for (int sy = y; sy < y + h; sy += 2) {
                fb_.drawPixel(bx, sy, shade_color);
            }
        }
    }

    // Centre frequency indicator.
    for (int cy = y; cy < y + h; cy++) {
        fb_.drawPixel(center_x, cy, COLOR_RED);
    }
}

void SDRUIRenderer::drawFreqAxis(uint32_t center_freq, uint32_t span, int y, int h) {
    // Clear axis area completely first
    fb_.fillRect(0, y, 320, h,
                 ui::retro() ? kPaper : 0x0841);
    if (ui::retro()) {
        fb_.fillRect(0, y, 320, 1, kInk);
    }

    // Five ticks: left edge, 1/4, center, 3/4, right edge.
    uint32_t freqs[5] = {
        center_freq - span / 2,
        center_freq - span / 4,
        center_freq,
        center_freq + span / 4,
        center_freq + span / 2,
    };
    int tick_x[5] = {0, 80, 160, 240, 319};

    // Pre-format the labels and their clamped positions. On a small screen
    // the edge labels can collide with the quarter labels, so detect that
    // and fall back to three labels (left / centre / right).
    // A narrow span needs sub-kHz axis labels; a wide one does not.
    int decimals = 3;
    if (span < 1000000) decimals = 4;
    if (span < 200000) decimals = 4;
    if (span < 50000) decimals = 5;
    if (span < 10000) decimals = 6;
    char labels[5][24];
    int label_w[5];
    int label_x[5];
    for (int i = 0; i < 5; ++i) {
        formatFrequency(freqs[i], labels[i], sizeof(labels[i]), decimals);
        label_w[i] = (int)strlen(labels[i]) * 7;
        label_x[i] = tick_x[i] - label_w[i] / 2;
        if (label_x[i] < 0) label_x[i] = 0;
        if (label_x[i] + label_w[i] > 320) {
            label_x[i] = 320 - label_w[i];
        }
    }

    bool crowded = false;
    for (int i = 0; i < 4; ++i) {
        if (label_x[i] + label_w[i] + 2 > label_x[i + 1]) {
            crowded = true;
            break;
        }
    }

    for (int i = 0; i < 5; ++i) {
        const int tx = tick_x[i];

        // Tick mark (short vertical line); the centre tick is red and taller.
        const uint16_t tick = ui::retro() ? kGridBrown : COLOR_TEXT_DIM;
        fb_.drawPixel(tx, y + 1, tick);
        fb_.drawPixel(tx, y + 2, tick);
        if (i == 2) {
            const uint16_t centre_tick = ui::retro() ? kDarkRed : COLOR_RED;
            fb_.drawPixel(tx, y + 1, centre_tick);
            fb_.drawPixel(tx, y + 2, centre_tick);
            fb_.drawPixel(tx, y + 3, centre_tick);
        }

        // When crowded, keep only the left/centre/right labels.
        if (crowded && (i == 1 || i == 3)) continue;

        const uint16_t color = ui::retro()
                                   ? (i == 2 ? kInk : kDimBrown)
                                   : (i == 2 ? COLOR_TEXT_BRIGHT
                                             : COLOR_TEXT_DIM);
        drawText(label_x[i], y + 4, labels[i], color);
    }

    // Small marks for saved frequency memories.
    if (span > 0 && !memory_marks_.empty()) {
        const uint32_t low = center_freq > span / 2 ? center_freq - span / 2
                                                    : 0;
        for (size_t i = 0; i < memory_marks_.size(); ++i) {
            const uint32_t freq = memory_marks_[i];
            if (freq < low || freq > center_freq + span / 2) continue;
            const int x = static_cast<int>(
                (static_cast<uint64_t>(freq - low) * 319ULL) / span);
            const uint16_t color =
                ui::retro()
                    ? ((static_cast<int>(i) == memory_current_) ? kOrange
                                                                : kDimBrown)
                    : ((static_cast<int>(i) == memory_current_)
                           ? COLOR_YELLOW
                           : COLOR_TEXT_DIM);
            fb_.drawPixel(x, y + 1, color);
            fb_.drawPixel(x, y + 2, color);
            if (static_cast<int>(i) == memory_current_) {
                fb_.drawPixel(x, y + 3, color);
            }
        }
    }
}

void SDRUIRenderer::setMemoryMarks(const std::vector<uint32_t>& freqs,
                                   int current_index) {
    memory_marks_ = freqs;
    memory_current_ = current_index;
}

void SDRUIRenderer::renderMemoryPanel(
    const std::vector<SdrMemoryView>& rows, int selected, bool confirm_delete) {
    const bool retro = ui::retro();
    const uint16_t bg = retro ? kPaper : COLOR_BG_DARK;
    const uint16_t fg = retro ? kInk : COLOR_TEXT_BRIGHT;
    const uint16_t dimc = retro ? kDimBrown : COLOR_TEXT_DIM;
    const uint16_t accent = retro ? kOrange : COLOR_YELLOW;
    const uint16_t rule = retro ? kGridBrown : COLOR_GRID;

    const int top = WATERFALL_Y;
    fb_.fillRect(0, top, 320, 170 - top, bg);
    fb_.fillRect(0, top, 320, 1, retro ? kInk : COLOR_GRID);

    drawText(4, top + 3, "MEMORIES", retro ? kInk : COLOR_YELLOW);
    char count[16];
    snprintf(count, sizeof(count), "%d", static_cast<int>(rows.size()));
    drawText(320 - static_cast<int>(strlen(count)) * 7 - 4, top + 3, count,
             dimc);
    fb_.fillRect(0, top + 12, 320, 1, rule);

    if (rows.empty()) {
        drawText(108, top + 31, "NO MEMORIES", fg);
        drawText(50, top + 47, "S SAVES THE CURRENT TUNE", dimc);
        drawText(4, 160, "S SAVE   P / ESC CLOSE", dimc);
        return;
    }

    const int visible = 5;
    const int first = std::max(0, selected - visible + 1);
    for (int i = 0; i < visible; ++i) {
        const int index = first + i;
        if (index >= static_cast<int>(rows.size())) break;
        const int y = top + 15 + i * 13;
        const bool is_selected = index == selected;
        if (is_selected) {
            fb_.fillRect(0, y - 1, 320, 12,
                         retro ? kInk : 0x10A2);
            fb_.fillRect(0, y - 1, 2, 12, accent);
        }

        const SdrMemoryView& row = rows[static_cast<size_t>(index)];
        if (row.current) {
            drawText(2, y, "*", accent);
        }

        char slot[8];
        snprintf(slot, sizeof(slot), "%02d", index + 1);
        drawText(12, y, slot, is_selected ? fg : dimc);

        char freq[16];
        snprintf(freq, sizeof(freq), "%7.3f", row.freq / 1e6);
        const uint16_t text_color = is_selected ? (retro ? kPaper : 0xFFFF)
                                                : fg;
        drawText(28, y, freq, text_color);

        drawText(88, y, row.mode != nullptr ? row.mode : "--",
                 is_selected ? text_color : accent);

        char bw[12];
        if (row.bandwidth >= 1000000) {
            snprintf(bw, sizeof(bw), "%.1fM", row.bandwidth / 1e6);
        } else if (row.bandwidth >= 100000) {
            snprintf(bw, sizeof(bw), "%.0fk", row.bandwidth / 1000.0);
        } else if (row.bandwidth >= 1000) {
            snprintf(bw, sizeof(bw), "%.1fk", row.bandwidth / 1000.0);
        } else {
            snprintf(bw, sizeof(bw), "%uh", row.bandwidth);
        }
        drawText(110, y, bw, is_selected ? text_color : dimc);

        char squelch[8];
        snprintf(squelch, sizeof(squelch), "Q%02d", row.squelch);
        drawText(150, y, squelch, is_selected ? text_color : dimc);

        if (row.name != nullptr && row.name[0] != '\0') {
            drawText(177, y, row.name, text_color);
        }
    }

    if (confirm_delete) {
        drawText(24, 160, "DELETE MEMORY?  ENTER YES  ESC NO",
                 retro ? kDarkRed : COLOR_RED);
    } else {
        drawText(4, 160, "S SAVE  ENTER TUNE  BKSP DEL  ESC", dimc);
    }
}

void SDRUIRenderer::drawDbScale(int x, int y, int h, float db_min, float db_max) {
    char buf[8];
    float range = db_max - db_min;
    if (range < 1.0f) return;

    // Draw 4 labels
    for (int i = 0; i < 4; i++) {
        float db = db_max - (i * range / 3);
        int label_y = y + (i * h) / 3;
        snprintf(buf, sizeof(buf), "%+.0f", db);
        drawText(x, label_y, buf,
                 ui::retro() ? kDimBrown : COLOR_TEXT_DIM);
    }
}

uint16_t SDRUIRenderer::magnitudeToColor(float norm) const {
    norm = std::clamp(norm, 0.0f, 1.0f);
    if (retro_) {
        // Thermal paper: noise is the sheet, peaks are dark ink.
        float t = std::clamp((norm - 0.30f) / 0.70f, 0.0f, 1.0f);
        t = std::pow(t, 2.0f);
        const int pr = ((kPaper >> 11) & 0x1F) << 3;
        const int pg = ((kPaper >> 5) & 0x3F) << 2;
        const int pb = (kPaper & 0x1F) << 3;
        const int ir = ((kInk >> 11) & 0x1F) << 3;
        const int ig = ((kInk >> 5) & 0x3F) << 2;
        const int ib = (kInk & 0x1F) << 3;
        const int r = static_cast<int>(pr + (ir - pr) * t);
        const int g = static_cast<int>(pg + (ig - pg) * t);
        const int b = static_cast<int>(pb + (ib - pb) * t);
        return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) |
                                     (b >> 3));
    }
    const Theme& theme = kThemes[theme_index_];
    constexpr int kStops = 8;

    if (norm <= theme.waterfall[0].pos) return theme.waterfall[0].color;
    for (int i = 1; i < kStops; ++i) {
        if (norm <= theme.waterfall[i].pos) {
            const float span =
                theme.waterfall[i].pos - theme.waterfall[i - 1].pos;
            const float t = span > 0.0f
                                ? (norm - theme.waterfall[i - 1].pos) / span
                                : 0.0f;
            return lerp565(theme.waterfall[i - 1].color,
                           theme.waterfall[i].color, t);
        }
    }
    return theme.waterfall[kStops - 1].color;
}

void SDRUIRenderer::setTheme(int index) {
    if (kThemeCount <= 0) return;
    theme_index_ = ((index % kThemeCount) + kThemeCount) % kThemeCount;
    std::fill(wf_pixels_.begin(), wf_pixels_.end(),
              kThemes[theme_index_].waterfall[0].color);
}

void SDRUIRenderer::cycleTheme() { setTheme(theme_index_ + 1); }

int SDRUIRenderer::themeCount() const { return kThemeCount; }

const char* SDRUIRenderer::themeName() const {
    return kThemes[theme_index_].name;
}

void SDRUIRenderer::formatFrequency(uint32_t freq, char* buf, size_t size,
                                    int decimals) const {
    if (freq >= 1000000000) {
        snprintf(buf, size, "%.*fG", decimals, freq / 1e9);
    } else if (freq >= 1000000) {
        snprintf(buf, size, "%.*fM", decimals, freq / 1e6);
    } else if (freq >= 1000) {
        snprintf(buf, size, "%.*fk", decimals, freq / 1e3);
    } else {
        snprintf(buf, size, "%uHz", freq);
    }
}

void SDRUIRenderer::renderDialog(const char* title, const char* message, const char* hint) {
    const bool retro = ui::retro();
    int dialog_w = 280;
    int dialog_h = 70;
    int dialog_x = (320 - dialog_w) / 2;
    int dialog_y = WATERFALL_Y + (WATERFALL_H - dialog_h) / 2;

    // Wash the waterfall behind the dialog so the message reads clearly.
    for (int y = WATERFALL_Y; y < STATUSBAR_Y; y++) {
        for (int x = 0; x < 320; x++) {
            if (x < dialog_x || x >= dialog_x + dialog_w ||
                y < dialog_y || y >= dialog_y + dialog_h) {
                if (retro) {
                    fb_.blendPixel(x, y, kPaper, 0.55f);
                } else {
                    fb_.drawPixel(x, y, 0x2104);
                }
            }
        }
    }

    fb_.fillRect(dialog_x, dialog_y, dialog_w, dialog_h,
                 retro ? kPaper : 0x2945);
    fb_.drawRect(dialog_x, dialog_y, dialog_w, dialog_h,
                 retro ? kInk : COLOR_TEXT_BRIGHT);
    fb_.drawRect(dialog_x + 1, dialog_y + 1, dialog_w - 2, dialog_h - 2,
                 retro ? kInk : COLOR_TEXT_BRIGHT);

    int title_len = strlen(title);
    int title_w = title_len * 7;
    int title_x = dialog_x + (dialog_w - title_w) / 2;
    if (retro) {
        fb_.fillRect(dialog_x + 2, dialog_y + 5, dialog_w - 4, 12, kInk);
        drawText(title_x, dialog_y + 7, title, kPaper);
    } else {
        drawTextBg(title_x, dialog_y + 8, title, COLOR_YELLOW, 0x2945);
    }

    int msg_len = strlen(message);
    int msg_w = msg_len * 7;
    int msg_x = dialog_x + (dialog_w - msg_w) / 2;
    drawText(msg_x, dialog_y + 28, message,
             retro ? kInk : COLOR_TEXT_BRIGHT);

    int hint_len = strlen(hint);
    int hint_w = hint_len * 7;
    int hint_x = dialog_x + (dialog_w - hint_w) / 2;
    drawText(hint_x, dialog_y + 50, hint,
             retro ? kDimBrown : COLOR_TEXT_DIM);
}

void SDRUIRenderer::drawLogo(int x, int y) {
    // "ZeroSDR" logo with elegant large font (9x13 pixel characters, 3px spacing)
    // Scaled up for better visibility
    // Color: subtle cyan-blue gradient

    const uint16_t logo_color_bright = 0x4FDF;  // Bright cyan #4FC3FF
    const uint16_t logo_color_mid    = 0x2D7F;  // Mid cyan #2DA7FF
    const uint16_t logo_color_dim    = 0x1C9F;  // Dim cyan #1C93FF

    // Character width: 9 pixels, height: 13 pixels, spacing: 3 pixels between chars
    // "ZeroSDR" = 7 characters
    const int char_w = 9;
    const int char_h = 13;
    const int char_spacing = 3;
    const int total_width = 7 * char_w + 6 * char_spacing;  // 81 pixels

    // Center the logo horizontally
    int start_x = x + (320 - total_width) / 2;
    int start_y = y + 20;  // 20px from top of spectrum area for better centering

    // Define 9x13 bitmap font for "ZeroSDR" (larger, more elegant)
    // Each character is represented as 13 rows, each row has 9 bits
    const uint16_t font_z[] = {
        0b111111111,
        0b111111111,
        0b000000011,
        0b000000110,
        0b000001100,
        0b000011000,
        0b000110000,
        0b001100000,
        0b011000000,
        0b110000000,
        0b110000000,
        0b111111111,
        0b111111111
    };

    const uint16_t font_e[] = {
        0b111111111,
        0b111111111,
        0b110000000,
        0b110000000,
        0b110000000,
        0b111111110,
        0b111111110,
        0b110000000,
        0b110000000,
        0b110000000,
        0b110000000,
        0b111111111,
        0b111111111
    };

    const uint16_t font_r[] = {
        0b111111110,
        0b111111111,
        0b110000011,
        0b110000011,
        0b110000011,
        0b111111110,
        0b111111100,
        0b110011000,
        0b110001100,
        0b110000110,
        0b110000011,
        0b110000011,
        0b110000011
    };

    const uint16_t font_o[] = {
        0b001111100,
        0b011111110,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b011111110,
        0b001111100
    };

    const uint16_t font_S[] = {
        0b011111111,
        0b111111111,
        0b110000000,
        0b110000000,
        0b110000000,
        0b011111110,
        0b001111111,
        0b000000011,
        0b000000011,
        0b000000011,
        0b000000011,
        0b111111110,
        0b111111100
    };

    const uint16_t font_D[] = {
        0b111111100,
        0b111111110,
        0b110000111,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000011,
        0b110000111,
        0b111111110,
        0b111111100
    };

    const uint16_t font_R[] = {
        0b111111110,
        0b111111111,
        0b110000011,
        0b110000011,
        0b110000011,
        0b111111110,
        0b111111100,
        0b110011000,
        0b110001100,
        0b110000110,
        0b110000011,
        0b110000011,
        0b110000011
    };

    const uint16_t* chars[] = {font_z, font_e, font_r, font_o, font_S, font_D, font_R};

    // Draw each character
    for (int ch = 0; ch < 7; ch++) {
        int cx = start_x + ch * (char_w + char_spacing);
        const uint16_t* bitmap = chars[ch];

        for (int row = 0; row < char_h; row++) {
            uint16_t line = bitmap[row];
            for (int col = 0; col < char_w; col++) {
                if (line & (1 << (char_w - 1 - col))) {
                    // Gradient effect: top rows brighter, bottom rows dimmer
                    uint16_t color;
                    if (row < 4) {
                        color = logo_color_bright;
                    } else if (row < 9) {
                        color = logo_color_mid;
                    } else {
                        color = logo_color_dim;
                    }
                    fb_.drawPixel(cx + col, start_y + row, color);
                }
            }
        }
    }
}


// Full-screen key reference. Uses the 6x8 base font so all bindings fit on
// the 320x170 panel: two columns of 12 rows plus a one-line title.
void SDRUIRenderer::renderKeyHelp() {
    struct Entry {
        const char* key;  // nullptr = section header, action holds the title
        const char* action;
    };

    static const Entry left[] = {
        {nullptr,  "TUNE"},
        {"Z / C",  "TUNE - / +"},
        {"ALT+Z/C","COARSE x10"},
        {"0-9 .",  "FREQ INPUT"},
        {"ENTER",  "APPLY"},
        {"ESC",    "CANCEL"},
        {"P",      "MEMORIES"},
        {nullptr,  "VIEW"},
        {"F / X",  "GAIN - / +"},
        {"D",      "DEMOD MODE"},
        {"B",      "BANDWIDTH"},
        {"T",      "TUNE STEP"},
        {"M",      "COLOR THEME"},
    };
    static const Entry right[] = {
        {nullptr,  "AUDIO"},
        {"FN+D / S","VOLUME"},
        {"S",      "SQUELCH"},
        {"SPACE",  "AUDIO ON/OFF"},
        {"G",      "HW AGC"},
        {nullptr,  "DISPLAY"},
        {"Y",      "ZOOM"},
        {nullptr,  "SYSTEM"},
        {"FN+P",   "SCREENSHOT"},
        {"TAB",    "PAGE MENU"},
        {"HOLD ESC","QUIT"},
    };

    constexpr int left_rows = sizeof(left) / sizeof(left[0]);
    constexpr int right_rows = sizeof(right) / sizeof(right[0]);

    const bool retro = ui::retro();
    fb_.fillRect(0, 0, 320, 170, retro ? kPaper : COLOR_BLACK);
    fb_.drawRect(1, 1, 318, 168, retro ? kGridBrown : COLOR_TEXT_DIM);
    if (retro) {
        fb_.fillRect(0, 0, 320, 18, kInk);
        drawText(6, 1, "KEY HELP", kPaper);
        drawText(68, 1, "H close   ", kPanelAmber);
        drawText(128, 1, "> settings", kPaper);
    } else {
        drawText(6, 5, "KEY HELP", COLOR_YELLOW);
        drawText(68, 5, "H close   ", COLOR_TEXT_DIM);
        drawText(128, 5, "> settings", COLOR_YELLOW);
    }

    constexpr int left_x = 6;
    constexpr int right_x = 168;
    constexpr int action_dx = 64;
    constexpr int row_y = 20;
    constexpr int row_step = 11;

    auto draw_column = [&](const Entry* entries, int rows, int x) {
        for (int i = 0; i < rows; ++i) {
            const int y = row_y + i * row_step;
            if (entries[i].key == nullptr) {
                drawText(x, y, entries[i].action,
                         retro ? kOrange : COLOR_SPECTRUM);
            } else {
                drawText(x, y, entries[i].key, retro ? kInk : COLOR_YELLOW);
                drawText(x + action_dx, y, entries[i].action,
                         retro ? kDimBrown : COLOR_WHITE);
            }
        }
    };

    draw_column(left, left_rows, left_x);
    draw_column(right, right_rows, right_x);
}

void SDRUIRenderer::renderSettings(const SdrSettingsView& view) {
    static const char* labels[5] = {
        "FM DEEMPH", "AUDIO AGC", "FFT SIZE", "SAMPLE RATE", "SHOW GUIDE"
    };
    char values[5][24] = {{0}};
    std::snprintf(values[0], sizeof(values[0]), "%d us (%s)",
                  view.deemphasis_us, view.deemphasis_us == 50 ? "CN/EU" : "US");
    std::snprintf(values[1], sizeof(values[1]), "%s", view.audio_agc ? "ON" : "OFF");
    std::snprintf(values[2], sizeof(values[2]), "%d", view.fft_size);
    if (view.sample_rate >= 1000000) {
        std::snprintf(values[3], sizeof(values[3]), "%.3f MHz",
                      view.sample_rate / 1e6);
    } else {
        std::snprintf(values[3], sizeof(values[3]), "%d kHz",
                      view.sample_rate / 1000);
    }
    std::snprintf(values[4], sizeof(values[4]), "OPEN NOW");

    const bool retro = ui::retro();
    fb_.fillRect(0, 0, 320, 170, retro ? kPaper : COLOR_BLACK);
    fb_.drawRect(1, 1, 318, 168, retro ? kGridBrown : COLOR_TEXT_DIM);
    if (retro) {
        fb_.fillRect(0, 0, 320, 18, kInk);
        drawText(6, 1, "SETTINGS", kPaper);
        drawText(76, 1, "H close   <> keys", kPanelAmber);
    } else {
        drawText(6, 5, "SETTINGS", COLOR_YELLOW);
        drawText(76, 5, "H close   <> keys", COLOR_TEXT_DIM);
    }

    for (int i = 0; i < 5; ++i) {
        const int y = 40 + i * 22;
        if (i == view.selected) {
            fb_.fillRect(6, y - 6, 308, 18,
                         retro ? kInk : COLOR_SELECTED);
            drawText(12, y, ">", retro ? kPaper : COLOR_YELLOW);
        }
        drawText(24, y, labels[i],
                 retro ? (i == view.selected ? kPaper : kInk)
                       : (i == view.selected ? COLOR_WHITE
                                             : COLOR_TEXT_BRIGHT));
        drawText(196, y, values[i], retro ? kDimBrown : COLOR_YELLOW);
    }

    drawText(6, 150, "UP/DOWN SELECT   ENTER CHANGE",
             retro ? kDimBrown : COLOR_TEXT_DIM);
}
