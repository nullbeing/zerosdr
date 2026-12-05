#include "ui/acars_ui_renderer.h"

#include "adsb/map_background.h"
#include "ui/ui_theme.h"

#include "acars/acars_labels.h"
#include "acars/acars_parser.h"
#include "acars/airports.h"
#include "font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

std::string clockString(double timestamp) {
    time_t seconds = static_cast<time_t>(timestamp);
    if (seconds <= 0) seconds = time(nullptr);
    struct tm local {};
    localtime_r(&seconds, &local);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d", local.tm_hour,
                  local.tm_min, local.tm_sec);
    return buffer;
}

std::string dateString(double timestamp) {
    time_t seconds = static_cast<time_t>(timestamp);
    if (seconds <= 0) seconds = time(nullptr);
    struct tm local {};
    localtime_r(&seconds, &local);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    return buffer;
}

std::vector<std::string> wrapText(const std::string& text, int columns) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
            continue;
        }
        current.push_back(c);
        if (static_cast<int>(current.size()) >= columns) {
            size_t cut = current.find_last_of(' ');
            if (cut != std::string::npos && cut > 10) {
                lines.push_back(current.substr(0, cut));
                current.erase(0, cut + 1);
            } else {
                lines.push_back(current);
                current.clear();
            }
        }
    }
    if (!current.empty()) lines.push_back(current);
    if (lines.empty()) lines.push_back("");
    return lines;
}

std::string firstLine(const std::string& text) {
    const size_t end = text.find('\n');
    return end == std::string::npos ? text : text.substr(0, end);
}

std::string upperText(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

// Short display label for an ICAO ident: the city when known, otherwise the
// airport name. Empty when the bundled table has no entry.
std::string airportLabel(const std::string& ident) {
    const acars::Airport* airport = acars::findAirport(ident);
    if (airport == nullptr) return {};
    const std::string& text =
        airport->city.empty() ? airport->name : airport->city;
    std::string label = upperText(text);
    if (label.size() > 17) label.resize(17);
    return label;
}

}  // namespace

AcarsUIRenderer::AcarsUIRenderer(Framebuffer& fb) : fb_(fb) {}

namespace {
bool loadJetBrains(TtfText& font, int pixel_size) {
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
}  // namespace

void AcarsUIRenderer::ensureFonts() const {
    const int want = ui::retro() ? 1 : 0;
    if (font_theme_ == want) return;
    font_theme_ = want;
    title_font_.reset();
    header_font_.reset();
    if (want) {
        // Paper mode: the font Airbus designed for cockpit screens.
        ui::loadAviationText(title_font_, 12, true);
        ui::loadAviationText(header_font_, 10, false);
    } else {
        loadJetBrains(title_font_, 12);
        loadJetBrains(header_font_, 10);
    }
}

void AcarsUIRenderer::drawTitle(int x, int baseline, const char* text,
                                uint16_t color) {
    if (!text) return;
    ensureFonts();
    if (title_font_.valid()) {
        title_font_.draw(fb_, x, baseline, text, color);
    } else {
        drawText(x, baseline - 12, text, color);
    }
}

int AcarsUIRenderer::titleWidth(const char* text) const {
    if (!text) return 0;
    ensureFonts();
    return title_font_.valid() ? title_font_.textWidth(text)
                               : static_cast<int>(std::strlen(text)) * 9;
}

void AcarsUIRenderer::drawHeader(int x, int baseline, const char* text,
                                 uint16_t color) {
    if (!text) return;
    ensureFonts();
    if (header_font_.valid()) {
        header_font_.draw(fb_, x, baseline, text, color);
    } else {
        drawSmall(x, baseline - 8, text, color);
    }
}

void AcarsUIRenderer::drawChar(int x, int y, char c, uint16_t color) {
    if (c < 0x20 || c > 0x7e) return;
    const uint8_t* glyph = font8x16[c - 0x20];
    for (int row = 0; row < FONT_8X16_HEIGHT; ++row) {
        const uint8_t line = glyph[row];
        for (int col = 0; col < FONT_8X16_WIDTH; ++col) {
            if (line & (0x80 >> col)) {
                fb_.drawPixel(x + col, y + row, color);
            }
        }
    }
}

void AcarsUIRenderer::drawText(int x, int y, const char* text,
                               uint16_t color) {
    if (!text) return;
    int cursor = x;
    while (*text) {
        drawChar(cursor, y, *text, color);
        cursor += FONT_8X16_WIDTH + 1;
        ++text;
    }
}

void AcarsUIRenderer::drawSmall(int x, int y, const char* text,
                                uint16_t color) {
    if (!text) return;
    int cursor = x;
    while (*text) {
        const char c = *text;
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
        ++text;
    }
}

int AcarsUIRenderer::smallWidth(const char* text) const {
    return text ? static_cast<int>(std::strlen(text)) *
                      (FONT_6X8_WIDTH + 1)
                : 0;
}

void AcarsUIRenderer::drawPanel(int x, int y, int w, int h, uint16_t color) {
    fb_.fillRect(x, y, w, h, color);
    fb_.drawRect(x, y, w, h, 0x39E7);
}

void AcarsUIRenderer::renderList(
    const std::vector<acars::Message>& messages, int selected_index,
    uint64_t total, float rate, const std::vector<float>& channels,
    float gain_db, bool running, const std::string& error) {
    fb_.fillRect(0, 0, 320, 170, kBg);

    drawTitle(2, 15, "ACARS", kAccent);
    char status[48];
    std::snprintf(status, sizeof(status), "%llu MSG  %.1f/M",
                  static_cast<unsigned long long>(total), rate * 60.0f);
    drawTitle(320 - titleWidth(status) - 2, 15, status, kDim);

    drawHeader(2, 30, "TIME", kDim);
    drawHeader(42, 30, "FLIGHT", kDim);
    drawHeader(100, 30, "TAIL", kDim);
    drawHeader(151, 30, "LB", kDim);
    drawHeader(168, 30, "TAG", kDim);
    drawHeader(200, 30, "TEXT", kDim);
    fb_.fillRect(0, 31, 320, 1, kGrid);

    if (messages.empty()) {
        const char* waiting = running ? "WAITING FOR ACARS" : "ACARS NOT RUNNING";
        drawSmall((320 - smallWidth(waiting)) / 2, 74, waiting,
                  running ? kAccent : kRed);
        if (!error.empty()) {
            drawSmall((320 - smallWidth(error.c_str())) / 2, 88,
                      error.c_str(), kRed);
        }
        std::string channel_line = "CH";
        for (float channel : channels) {
            char part[24];
            std::snprintf(part, sizeof(part), "  %.3f", channel);
            channel_line += part;
        }
        drawSmall((320 - smallWidth(channel_line.c_str())) / 2, 104,
                  channel_line.c_str(), kDim);
        drawSmall((320 - smallWidth("R RESTART   TAB PAGES")) / 2, 124,
                  "R RESTART   TAB PAGES", kDim);
    } else {
        const int count = static_cast<int>(messages.size());
        const int selected = std::max(0, std::min(selected_index, count - 1));
        constexpr int kListTop = 33;
        constexpr int kListBottom = 150;
        constexpr int kMsgHeight = 13;
        constexpr int kDateHeight = 11;
        constexpr int kViewport = kListBottom - kListTop;

        const auto startsDay = [&messages](int index) {
            if (index <= 0) return true;
            return dateString(
                       messages[static_cast<size_t>(index)].timestamp) !=
                   dateString(
                       messages[static_cast<size_t>(index - 1)].timestamp);
        };

        // Walk backwards until the selected row plus the date headers above
        // it fill the viewport.
        int first = selected;
        int used = kMsgHeight + (startsDay(selected) ? kDateHeight : 0);
        while (first > 0) {
            const int height =
                kMsgHeight + (startsDay(first - 1) ? kDateHeight : 0);
            if (used + height > kViewport) break;
            used += height;
            --first;
        }

        int y = kListTop;
        selected_row_y_ = -1;
        for (int index = first; index < count; ++index) {
            if (startsDay(index)) {
                if (y + kDateHeight > kListBottom) break;
                const std::string date = dateString(
                    messages[static_cast<size_t>(index)].timestamp);
                fb_.fillRect(0, y, 320, kDateHeight, kAccent);
                drawSmall(3, y + 2, date.c_str(), 0x0000);
                y += kDateHeight;
            }
            if (y + kMsgHeight > kListBottom) break;

            const acars::Message& msg = messages[static_cast<size_t>(index)];
            const bool is_selected = index == selected;
            if (is_selected) {
                fb_.fillRect(0, y - 1, 320, 12, kPanel);
                fb_.fillRect(0, y - 1, 2, 12, kAccent);
                selected_row_y_ = y - 1;
                selected_row_h_ = 12;
            }

            const uint16_t color = is_selected ? 0xFFFF : kText;
            // Seconds only matter in the detail view; HH:MM keeps the row
            // readable on 320 px.
            const std::string time = clockString(msg.timestamp).substr(0, 5);
            drawSmall(2, y, time.c_str(), kDim);

            std::string flight = msg.flight.empty() ? "--" : msg.flight;
            if (flight.size() > 8) flight.resize(8);
            drawSmall(42, y, flight.c_str(), is_selected ? 0xFFFF : kAccent);

            std::string tail = msg.tail.empty() ? "--" : msg.tail;
            if (tail.size() > 7) tail.resize(7);
            drawSmall(100, y, tail.c_str(), color);

            std::string label = msg.label.empty() ? "--" : msg.label;
            if (label.size() > 2) label.resize(2);
            drawSmall(151, y, label.c_str(), kText);

            const acars::Decoded decoded = acars::decodeText(msg);
            uint16_t tag_color = kDim;
            if (decoded.kind == acars::Kind::Position) {
                tag_color = kAccent;
            } else if (decoded.kind != acars::Kind::FreeText &&
                       decoded.kind != acars::Kind::None) {
                tag_color = kText;
            }
            drawSmall(168, y, acars::kindTag(decoded.kind), tag_color);

            std::string snippet = firstLine(msg.text);
            if (decoded.kind == acars::Kind::Position) {
                if (!decoded.origin.empty() && !decoded.destination.empty()) {
                    snippet = decoded.origin + ">" + decoded.destination;
                } else if (decoded.has_position) {
                    char coord[24];
                    std::snprintf(coord, sizeof(coord), "%.2f%c %.2f%c",
                                  std::fabs(decoded.latitude),
                                  decoded.latitude >= 0.0 ? 'N' : 'S',
                                  std::fabs(decoded.longitude),
                                  decoded.longitude >= 0.0 ? 'E' : 'W');
                    snippet = coord;
                }
            }
            if (msg.repeat_count > 1) {
                char repeat[8];
                std::snprintf(repeat, sizeof(repeat), "x%u ",
                              static_cast<unsigned>(msg.repeat_count));
                snippet = repeat + snippet;
            }
            if (snippet.size() > 16) snippet.resize(16);
            drawSmall(200, y, snippet.c_str(), color);

            y += kMsgHeight;
        }
    }

    char footer[64];
    float channel = channels.empty() ? 0.0f : channels.front();
    if (channels.size() > 1) {
        std::snprintf(footer, sizeof(footer), "%.3f +%zu  %.0fDB",
                      channel, channels.size() - 1, gain_db);
    } else {
        std::snprintf(footer, sizeof(footer), "%.3f  %.0fDB", channel,
                      gain_db);
    }
    drawSmall(2, 158, footer, kDim);
    const char* hint = messages.empty() ? "H HELP" : "ENT DETAIL  H HELP";
    drawSmall(320 - smallWidth(hint) - 2, 158, hint, kDim);
}

namespace {
float acarsMapRangeKm(int zoom) {
    static const float kRanges[] = {35.0f, 17.5f, 8.75f, 4.4f,
                                    2.2f,  1.1f,  0.55f};
    const int z = std::max(9, std::min(15, zoom)) - 9;
    return kRanges[z];
}
}  // namespace

void AcarsUIRenderer::renderDetail(const acars::Message& message,
                                   int& scroll, MapBackground* map,
                                   int map_zoom) {
    fb_.fillRect(0, 0, 320, 170, kBg);

    std::string title = message.flight;
    if (title.empty()) title = message.tail.empty() ? "ACARS" : message.tail;
    drawTitle(2, 15, title.c_str(), kAccent);

    std::string label = message.label.empty() ? "--" : message.label;
    char right[40];
    std::snprintf(right, sizeof(right), "%s  %.3f", label.c_str(),
                  message.freq_mhz);
    drawTitle(320 - titleWidth(right) - 2, 15, right, kText);
    fb_.fillRect(0, 19, 320, 1, kGrid);

    const std::string meaning = acars::labelDescription(message.label);
    const acars::Decoded decoded = acars::decodeText(message);
    const bool has_block = decoded.kind != acars::Kind::FreeText;
    const bool has_map = map != nullptr && decoded.has_position;

    char repeats[12] = "";
    if (message.repeat_count > 1) {
        std::snprintf(repeats, sizeof(repeats), "  x%u",
                      static_cast<unsigned>(message.repeat_count));
    }
    char meta[64];
    std::snprintf(meta, sizeof(meta), "%s  %s  L:%d%s",
                  clockString(message.timestamp).c_str(),
                  message.tail.empty() ? "--" : message.tail.c_str(),
                  static_cast<int>(message.level), repeats);
    char meta2[48];
    std::snprintf(meta2, sizeof(meta2), "MODE %s  ERR %d%s",
                  message.mode.empty() ? "-" : message.mode.c_str(),
                  message.error, message.ack ? "  ACK" : "");
    char meta3[64];
    std::snprintf(meta3, sizeof(meta3), "SUB %s  BLK %s  MSG %s  CH %d%s",
                  message.sublabel.empty() ? "--" : message.sublabel.c_str(),
                  message.block_id.empty() ? "-" : message.block_id.c_str(),
                  message.msgno.empty() ? "---" : message.msgno.c_str(),
                  message.channel + 1,
                  message.block_count > 1 ? "  MULTI" : "");

    char head[48] = "";
    std::string detail;
    std::string route_names;
    if (has_block) {
        if (!decoded.subtype.empty()) {
            std::snprintf(head, sizeof(head), "%s  %s",
                          acars::kindName(decoded.kind),
                          decoded.subtype.c_str());
        } else {
            std::snprintf(head, sizeof(head), "%s",
                          acars::kindName(decoded.kind));
        }
        if (decoded.has_position) {
            char coord[32];
            std::snprintf(coord, sizeof(coord), "%.4f%c %.4f%c",
                          std::fabs(decoded.latitude),
                          decoded.latitude >= 0.0 ? 'N' : 'S',
                          std::fabs(decoded.longitude),
                          decoded.longitude >= 0.0 ? 'E' : 'W');
            detail = coord;
        }
        if (!decoded.origin.empty() || !decoded.destination.empty()) {
            if (!detail.empty()) detail += "  ";
            detail += decoded.origin.empty() ? "----" : decoded.origin;
            detail += ">";
            detail += decoded.destination.empty() ? "----"
                                                 : decoded.destination;
        }
        if (!decoded.report_time.empty()) {
            if (!detail.empty()) detail += "  ";
            detail += decoded.report_time;
        }
        if (decoded.has_altitude) {
            char altitude[16];
            std::snprintf(altitude, sizeof(altitude), "%dFT",
                          decoded.altitude_ft);
            if (!detail.empty()) detail += "  ";
            detail += altitude;
        }
        if (detail.size() > 44) detail.resize(44);
        if (!decoded.origin.empty() && !decoded.destination.empty()) {
            const std::string from = airportLabel(decoded.origin);
            const std::string to = airportLabel(decoded.destination);
            if (!from.empty() && !to.empty()) {
                route_names = from + " > " + to;
                if (route_names.size() > 44) route_names.resize(44);
            }
        }
    }

    const auto lines = wrapText(message.text, 45);

    // Document layout: everything below the title bar scrolls, with the map
    // flowing straight after the text like a web page.
    int y = 21;
    const int meaning_y = y;
    if (!meaning.empty()) y += 9;
    const int meta_y = y;
    y += 9;
    const int meta3_y = y;
    y += 9;
    const int rule1_y = y + 1;
    y += 4;

    int head_y = 0;
    int detail_y = 0;
    int route_y = 0;
    int rule2_y = 0;
    if (has_block) {
        head_y = y;
        y += 9;
        if (!detail.empty()) {
            detail_y = y;
            y += 9;
        }
        if (!route_names.empty()) {
            route_y = y;
            y += 9;
        }
        rule2_y = y;
        y += 4;
    }

    const int text_y = y;
    y += static_cast<int>(lines.size()) * 10;
    y += 6;

    int map_head_y = 0;
    int map_y = 0;
    const int map_h = 100;
    if (has_map) {
        map_head_y = y;
        y += 10;
        map_y = y;
        y += map_h;
    }

    const int content_top = 21;
    const int content_bottom = 150;
    const int view_h = content_bottom - content_top;
    const int max_scroll = std::max(0, y - content_bottom);
    scroll = std::max(0, std::min(scroll, max_scroll));
    const int off = scroll;

    const auto visible = [&](int yy, int h) {
        return yy + h > content_top && yy < content_bottom;
    };
    const auto put = [&](int bx, int by, const char* text, uint16_t color) {
        const int yy = by - off;
        if (visible(yy, 8)) drawSmall(bx, yy, text, color);
    };

    if (!meaning.empty()) put(2, meaning_y, meaning.c_str(), kAccent);
    put(2, meta_y, meta, kDim);
    put(320 - smallWidth(meta2) - 2, meta_y, meta2, kDim);
    put(2, meta3_y, meta3, kDim);
    if (visible(rule1_y - off, 1)) {
        fb_.fillRect(0, rule1_y - off, 320, 1, kGrid);
    }

    if (has_block) {
        put(2, head_y, head, kAccent);
        if (!detail.empty()) put(2, detail_y, detail.c_str(), kText);
        if (!route_names.empty()) {
            put(2, route_y, route_names.c_str(), kText);
        }
        if (visible(rule2_y - off, 1)) {
            fb_.fillRect(0, rule2_y - off, 320, 1, kGrid);
        }
    }

    for (size_t i = 0; i < lines.size(); ++i) {
        const int yy = text_y + static_cast<int>(i) * 10 - off;
        if (yy >= content_top - 8 && yy < content_bottom) {
            drawSmall(2, yy, lines[i].c_str(), kText);
        }
    }

    map_row_y_ = -1;
    if (has_map) {
        const int hy = map_head_y - off;
        const int my = map_y - off;
        if (my < content_bottom && my + map_h > content_top) {
            map->request(decoded.latitude, decoded.longitude,
                         acarsMapRangeKm(map_zoom), map_zoom);
            if (visible(hy, 9)) {
                char header[48];
                std::snprintf(header, sizeof(header),
                              "MAP  %.3f%c  %.3f%c  Z%d",
                              std::fabs(decoded.latitude),
                              decoded.latitude >= 0.0 ? 'N' : 'S',
                              std::fabs(decoded.longitude),
                              decoded.longitude >= 0.0 ? 'E' : 'W',
                              map_zoom);
                drawSmall(2, hy, header, kAccent);
            }
            map_row_y_ = my;
            map_lat_ = decoded.latitude;
            map_lon_ = decoded.longitude;
            if (!map->hasImage()) {
                drawSmall(160 - smallWidth("MAP LOADING...") / 2,
                          my + map_h / 2, "MAP LOADING...", kDim);
            }
        }
    }

    // Web-style scrollbar on the right edge.
    if (max_scroll > 0) {
        fb_.fillRect(318, content_top, 1, view_h, kGrid);
        const int thumb =
            std::max(8, view_h * view_h / (view_h + max_scroll));
        const int pos = content_top + scroll * (view_h - thumb) / max_scroll;
        fb_.fillRect(317, pos, 2, thumb, kDim);
    }

    drawSmall(2, 160, "UP/DN SCROLL  L/R MSG  I/O ZOOM  H", kDim);
    if (has_map && scroll < max_scroll) {
        drawSmall(320 - smallWidth("v MAP") - 2, 160, "v MAP", kDim);
    } else if (scroll > 0) {
        char pct[8];
        std::snprintf(pct, sizeof(pct), "%d%%",
                      max_scroll ? scroll * 100 / max_scroll : 100);
        drawSmall(320 - smallWidth(pct) - 2, 160, pct, kDim);
    }
}

void AcarsUIRenderer::drawDetailMap(Framebuffer& fb, MapBackground* map,
                                    int map_zoom) {
    if (map == nullptr || map_row_y_ < 0) return;
    map->request(map_lat_, map_lon_, acarsMapRangeKm(map_zoom), map_zoom);
    if (!map->hasImage()) return;

    constexpr int kTop = 21;
    constexpr int kBottom = 150;
    std::vector<uint16_t> top(static_cast<size_t>(kTop) * 320);
    std::vector<uint16_t> bottom(static_cast<size_t>(170 - kBottom) * 320);
    std::memcpy(top.data(), fb.pixels(), top.size() * sizeof(uint16_t));
    std::memcpy(bottom.data(),
                fb.pixels() + static_cast<size_t>(kBottom) * 320,
                bottom.size() * sizeof(uint16_t));

    map->drawRectLight(fb, 0, map_row_y_, 320, 100,
                       acarsMapRangeKm(map_zoom));

    std::memcpy(fb.pixels(), top.data(), top.size() * sizeof(uint16_t));
    std::memcpy(fb.pixels() + static_cast<size_t>(kBottom) * 320,
                bottom.data(), bottom.size() * sizeof(uint16_t));
}

void AcarsUIRenderer::renderHelp() {
    drawPanel(12, 26, 296, 120, kPanel);
    fb_.fillRect(12, 26, 296, 1, kAccent);
    drawText(22, 32, "ACARS KEYS", kAccent);
    const char* lines[] = {
        "ENTER   OPEN / CLOSE MESSAGE",
        "UP/DN   SELECT OR SCROLL",
        "LEFT/RIGHT  PREV / NEXT MSG",
        "R       RESTART DECODER",
        "I / O   MAP ZOOM IN / OUT",
        "TAB     PAGE MENU",
        "ESC     BACK / CLOSE",
        "",
        "LOG  ~/.local/share/zerosdr/acars",
        "TAGS POS ATS ADSC SYS TXT",
    };
    for (int i = 0; i < 10; ++i) {
        drawSmall(24, 48 + i * 10, lines[i], i < 7 ? kText : kDim);
    }
}

void AcarsUIRenderer::renderDialog(const char* title, const char* message,
                                   const char* hint) {
    fb_.fillRect(20, 56, 280, 60, kPanel);
    fb_.drawRect(20, 56, 280, 60, 0xFFFF);
    fb_.drawRect(21, 57, 278, 58, 0xFFFF);
    const int title_width = static_cast<int>(std::strlen(title)) * 8;
    drawText((320 - title_width) / 2, 64, title, kAccent);
    const int message_width = static_cast<int>(std::strlen(message)) * 7;
    drawSmall((320 - message_width) / 2, 88, message, kText);
    const int hint_width = static_cast<int>(std::strlen(hint)) * 7;
    drawSmall((320 - hint_width) / 2, 102, hint, kDim);
}
