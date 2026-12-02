#ifndef UI_MONO_FONT_H
#define UI_MONO_FONT_H

class TtfText;

/** Load the monospaced readout face for frequency displays.
 *
 * Prefers JetBrains Mono (the system fonts-jetbrains-mono package), then
 * DejaVu Sans Mono, and finally the default UI sans. Returns true when a
 * face was loaded. */
bool loadMonoFont(TtfText& font, int pixel_size);

#endif  // UI_MONO_FONT_H
