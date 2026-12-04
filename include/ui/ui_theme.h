#ifndef UI_THEME_H
#define UI_THEME_H

#include <cstdint>

#include "ui/ttf_text.h"

class Framebuffer;

// Modern / Retro appearance switch. Retro turns the text pages into
// "paper" panels (dark ink on a light sheet); instrument pages keep their
// phosphor look.
namespace ui {

enum class Paper {
    Amber,   // scanner, ACARS
    Green,   // APRS
    Cyan,    // AIS
    Grey,    // ADSB list, SAT list
    Cream,   // settings
};

bool retro();
void refreshTheme();

// Paper-mode faces. They fall back to the default UI font when the
// packages are not installed.
bool loadRetroText(TtfText& font, int pixel_size);
bool loadRetroDisplay(TtfText& font, int pixel_size);
bool loadAviationText(TtfText& font, int pixel_size, bool bold);

// Remap the whole framebuffer to dark ink on `paper`. Red stays red so
// alerts survive the conversion. Rows above `inverse_top` and from
// `inverse_bottom` on can be drawn as reverse-video bars (ink background,
// paper text); pass -1 to disable the bottom band.
void applyPaper(Framebuffer& fb, Paper paper, int inverse_top = 0,
                int inverse_bottom = -1);

// Darken one row band of an already-papered frame (selected list row).
// `amount` is the blend towards the ink colour (0 = none, 1 = ink).
void tintPaperBand(Framebuffer& fb, Paper paper, int y, int h,
                   float amount = 0.12f);

}  // namespace ui

#endif  // UI_THEME_H
