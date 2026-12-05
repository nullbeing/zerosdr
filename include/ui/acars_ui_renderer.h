#ifndef ACARS_UI_RENDERER_H
#define ACARS_UI_RENDERER_H

#include "acars/acars_controller.h"
#include "framebuffer.h"
#include "ui/ttf_text.h"

#include <cstdint>
#include <string>
#include <vector>

class MapBackground;

class AcarsUIRenderer {
public:
    explicit AcarsUIRenderer(Framebuffer& fb);

    void renderList(const std::vector<acars::Message>& messages,
                    int selected_index, uint64_t total, float rate,
                    const std::vector<float>& channels, float gain_db,
                    bool running, const std::string& error);
    void renderDetail(const acars::Message& message, int& scroll,
                      MapBackground* map = nullptr, int map_zoom = 9);
    void renderHelp();
    void renderDialog(const char* title, const char* message,
                      const char* hint);

    int selectedRowY() const { return selected_row_y_; }
    int selectedRowHeight() const { return selected_row_h_; }

    // Draw the detail map as a normal raster patch (after the paper pass).
    void drawDetailMap(Framebuffer& fb, MapBackground* map, int map_zoom = 9);

private:
    void drawChar(int x, int y, char c, uint16_t color);
    void drawText(int x, int y, const char* text, uint16_t color);
    void drawSmall(int x, int y, const char* text, uint16_t color);
    int smallWidth(const char* text) const;
    // JetBrains Mono for the title bar and the column headers; the list
    // rows keep the compact 6x8 bitmap font.
    void drawTitle(int x, int baseline, const char* text, uint16_t color);
    int titleWidth(const char* text) const;
    void drawHeader(int x, int baseline, const char* text, uint16_t color);
    void ensureFonts() const;
    void drawPanel(int x, int y, int w, int h, uint16_t color);

    Framebuffer& fb_;
    int selected_row_y_ = -1;
    int selected_row_h_ = 12;
    int map_row_y_ = -1;
    double map_lat_ = 0.0;
    double map_lon_ = 0.0;
    mutable TtfText title_font_;
    mutable TtfText header_font_;
    mutable int font_theme_ = -1;  // -1 unloaded, 0 modern, 1 retro

    static constexpr uint16_t kBg = 0x0841;
    static constexpr uint16_t kPanel = 0x10A2;
    static constexpr uint16_t kGrid = 0x2124;
    static constexpr uint16_t kDim = 0x8410;
    static constexpr uint16_t kText = 0xCE79;
    static constexpr uint16_t kAccent = 0xFD20;
    static constexpr uint16_t kGreen = 0x07E0;
    static constexpr uint16_t kRed = 0xF800;
};

#endif  // ACARS_UI_RENDERER_H
