#ifndef UI_THEME_H
#define UI_THEME_H

#include <cstdint>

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

// Remap the whole framebuffer to dark ink on `paper`. Red stays red so
// alerts survive the conversion.
void applyPaper(Framebuffer& fb, Paper paper);

}  // namespace ui

#endif  // UI_THEME_H
