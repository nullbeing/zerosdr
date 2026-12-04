#include "ui/ttf_text.h"

#include "framebuffer.h"

#include <algorithm>
#include <cstring>

namespace {

uint32_t nextCodepoint(const char*& text) {
    const auto lead = static_cast<unsigned char>(*text++);
    if (lead < 0x80) return lead;
    if (lead < 0xC2 || lead > 0xF4) return 0xFFFD;
    const int length = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    uint32_t codepoint = lead & (0x7F >> length);
    for (int i = 1; i < length; ++i) {
        const auto tail = static_cast<unsigned char>(*text);
        if ((tail & 0xC0) != 0x80) return 0xFFFD;
        ++text;
        codepoint = (codepoint << 6) | (tail & 0x3F);
    }
    const uint32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (codepoint < minimum[length] || codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF)) return 0xFFFD;
    return codepoint;
}

}  // namespace

bool loadDefaultUiFont(TtfText& font, int pixel_size) {
    static const char* kFonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
    };
    for (const char* path : kFonts) {
        if (font.load(path, pixel_size)) return true;
    }
    return false;
}

TtfText::~TtfText() { reset(); }

void TtfText::reset() {
    cache_.clear();
    if (face_ != nullptr) {
        FT_Done_Face(face_);
        face_ = nullptr;
    }
    if (library_ != nullptr) {
        FT_Done_FreeType(library_);
        library_ = nullptr;
    }
    pixel_size_ = 0;
    height_ = 0;
}

bool TtfText::load(const char* path, int pixel_size) {
    if (path == nullptr || pixel_size <= 0) return false;
    if (face_ != nullptr) return true;

    if (FT_Init_FreeType(&library_) != 0) {
        library_ = nullptr;
        return false;
    }
    if (FT_New_Face(library_, path, 0, &face_) != 0) {
        FT_Done_FreeType(library_);
        library_ = nullptr;
        face_ = nullptr;
        return false;
    }
    if (FT_Set_Pixel_Sizes(face_, 0, static_cast<FT_UInt>(pixel_size)) != 0) {
        FT_Done_Face(face_);
        FT_Done_FreeType(library_);
        face_ = nullptr;
        library_ = nullptr;
        return false;
    }

    pixel_size_ = pixel_size;
    height_ = static_cast<int>(face_->size->metrics.height >> 6);
    cache_.clear();
    return true;
}

const TtfText::Glyph* TtfText::glyphFor(uint32_t c) const {
    if (face_ == nullptr) return nullptr;

    auto it = cache_.find(c);
    if (it != cache_.end()) return &it->second;

    if (FT_Load_Char(face_, c, FT_LOAD_RENDER) != 0) return nullptr;

    const FT_GlyphSlot slot = face_->glyph;
    Glyph glyph;
    glyph.width = static_cast<int>(slot->bitmap.width);
    glyph.height = static_cast<int>(slot->bitmap.rows);
    glyph.bearing_x = slot->bitmap_left;
    glyph.bearing_y = slot->bitmap_top;
    glyph.advance = static_cast<int>(slot->advance.x >> 6);
    glyph.coverage.assign(static_cast<size_t>(glyph.width) * glyph.height, 0);

    for (int row = 0; row < glyph.height; ++row) {
        const unsigned char* src = slot->bitmap.buffer + row * slot->bitmap.pitch;
        std::memcpy(&glyph.coverage[static_cast<size_t>(row) * glyph.width],
                    src, static_cast<size_t>(glyph.width));
    }

    auto inserted = cache_.emplace(c, std::move(glyph));
    return &inserted.first->second;
}

int TtfText::textWidth(const char* text) const {
    if (face_ == nullptr || text == nullptr) return 0;
    int width = 0;
    for (const char* p = text; *p;) {
        const Glyph* g = glyphFor(nextCodepoint(p));
        width += g ? g->advance : pixel_size_ / 2;
    }
    return width;
}

void TtfText::draw(Framebuffer& fb, int x, int baseline, const char* text,
                   uint16_t color, uint8_t alpha, int max_width) const {
    if (face_ == nullptr || text == nullptr) return;

    int pen = x;
    for (const char* p = text; *p;) {
        const Glyph* g = glyphFor(nextCodepoint(p));
        if (g == nullptr) continue;
        if (max_width >= 0 && pen - x + std::max(g->advance, g->bearing_x + g->width) > max_width) break;

        const int gx = pen + g->bearing_x;
        const int gy = baseline - g->bearing_y;

        for (int row = 0; row < g->height; ++row) {
            for (int col = 0; col < g->width; ++col) {
                const uint8_t cov =
                    g->coverage[static_cast<size_t>(row) * g->width + col];
                if (cov == 0) continue;
                const int a = (cov * alpha) / 255;
                if (a == 0) continue;
                fb.blendPixel(gx + col, gy + row, color,
                              static_cast<float>(a) / 255.0f);
            }
        }
        pen += g->advance;
    }
}
