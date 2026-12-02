#include "ui/mono_font.h"

#include "ui/ttf_text.h"

bool loadMonoFont(TtfText& font, int pixel_size) {
    static const char* const kCandidates[] = {
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Medium.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Regular.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMonoNL-Medium.ttf",
        "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMonoNL-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    };
    for (const char* path : kCandidates) {
        if (font.load(path, pixel_size)) return true;
    }
    return loadDefaultUiFont(font, pixel_size);
}
