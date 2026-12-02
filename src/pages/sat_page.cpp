// Copyright 2026 zeroSDR contributors
#include "pages/sat_page.h"

#include "app_config.h"
#include "font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kRowHeight = 12;
constexpr int kListTop = 20;
constexpr int kPlotCx = 78;
constexpr int kPlotCy = 96;
constexpr int kPlotRadius = 60;

const char* compass(double az) {
    static const char* const names[] = {"N",  "NNE", "NE", "ENE", "E",  "ESE",
                                        "SE", "SSE", "S",  "SSW", "SW", "WSW",
                                        "W",  "WNW", "NW", "NNW"};
    int index = static_cast<int>(std::lround(az / 22.5)) % 16;
    if (index < 0) index += 16;
    return names[index];
}

void formatClock(double unix_time, char* buffer, size_t size) {
    const time_t t = static_cast<time_t>(unix_time);
    struct tm utc {};
    gmtime_r(&t, &utc);
    std::snprintf(buffer, size, "%02d:%02d", utc.tm_hour, utc.tm_min);
}

void formatIn(double seconds, char* buffer, size_t size) {
    if (seconds < 0) seconds = 0;
    const int total = static_cast<int>(seconds);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    if (h > 0) std::snprintf(buffer, size, "%dh%02dm", h, m);
    else if (m > 0) std::snprintf(buffer, size, "%dm%02ds", m, total % 60);
    else std::snprintf(buffer, size, "%ds", total % 60);
}

// Azimuth/elevation in degrees -> pixel on the polar plot (north up).
void skyPoint(double az, double el, int& x, int& y) {
    el = std::max(0.0, std::min(90.0, el));
    const double r = kPlotRadius * (90.0 - el) / 90.0;
    const double rad = az * kPi / 180.0;
    x = kPlotCx + static_cast<int>(std::lround(std::sin(rad) * r));
    y = kPlotCy - static_cast<int>(std::lround(std::cos(rad) * r));
}

}  // namespace

SatPage::SatPage(Framebuffer& fb) : fb_(fb) {}

bool SatPage::init() { return true; }

void SatPage::cleanup() {}

void SatPage::loadConfig() {
    const auto& data = AppConfig::instance().data();
    const auto adsb = data.find("adsb");
    if (adsb != data.end() && adsb->is_object()) {
        latitude_ = adsb->value("observer_latitude", latitude_);
        longitude_ = adsb->value("observer_longitude", longitude_);
    }
}

void SatPage::onEnter() {
    loadConfig();
    status_.clear();
    view_ = View::List;
    help_ = false;
    selected_ = 0;
    first_ = 0;
    refresh(false);
    if (tle_age_days_ < 0.0 || tle_age_days_ > 1.0) startFetch();
    dirty_ = true;
    render();
}

void SatPage::onExit() {}

void SatPage::refresh(bool allow_fetch) {
    std::string error;
    if (!sat::loadCatalog("amateur", allow_fetch, catalog_, error)) {
        status_ = error;
        passes_.clear();
        has_pass_.clear();
        sunlit_.clear();
        return;
    }
    if (catalog_.fetched) {
        status_ = "TLE UPDATED";
        status_until_ = std::time(nullptr) + 5.0;
    }
    tle_age_days_ = -1.0;
    if (catalog_.updated_unix > 0) {
        tle_age_days_ = (std::time(nullptr) - catalog_.updated_unix) / 86400.0;
    }
    predictAll();
    dirty_ = true;
}

void SatPage::startFetch() {
    if (!fetch_state_) fetch_state_ = std::make_shared<std::atomic<int>>(0);
    int expected = 0;
    if (!fetch_state_->compare_exchange_strong(expected, 1)) return;
    status_ = "updating...";
    status_until_ = 0.0;
    dirty_ = true;
    auto state = fetch_state_;
    std::thread([state]() {
        const bool ok = sat::updateCatalog("amateur");
        state->store(ok ? 2 : 3);
    }).detach();
}

void SatPage::predictAll() {
    const double now = static_cast<double>(std::time(nullptr));
    const size_t count = catalog_.satellites.size();
    passes_.assign(count, sat::Pass{});
    has_pass_.assign(count, 0);
    sunlit_.assign(count, 0);
    for (size_t i = 0; i < count; ++i) {
        has_pass_[i] = sat::nextPass(catalog_.satellites[i], latitude_, longitude_,
                                     now, 24.0, 10.0, passes_[i])
                           ? 1
                           : 0;
        if (has_pass_[i]) sunlit_[i] = catalog_.satellites[i].sunlit(passes_[i].tca) ? 1 : 0;
    }
    // Sort: passes soonest first, satellites without a pass at the end.
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (has_pass_[a] != has_pass_[b]) return has_pass_[a] != 0;
        if (!has_pass_[a]) return false;
        return passes_[a].aos < passes_[b].aos;
    });
    std::vector<sat::Satellite> sats;
    sats.reserve(count);
    std::vector<sat::Pass> sorted_passes(count);
    std::vector<char> sorted_has(count);
    std::vector<char> sorted_sunlit(count);
    for (size_t i = 0; i < count; ++i) {
        sats.push_back(catalog_.satellites[order[i]]);
        sorted_passes[i] = passes_[order[i]];
        sorted_has[i] = has_pass_[order[i]];
        sorted_sunlit[i] = sunlit_[order[i]];
    }
    catalog_.satellites = std::move(sats);
    passes_ = std::move(sorted_passes);
    has_pass_ = std::move(sorted_has);
    sunlit_ = std::move(sorted_sunlit);
    last_predict_ = now;
}

void SatPage::update(float delta_time) {
    const double now = static_cast<double>(std::time(nullptr));
    if (fetch_state_) {
        const int state = fetch_state_->load();
        if (state == 2 || state == 3) {
            fetch_state_->store(0);
            if (state == 2) {
                refresh(false);
                status_ = "TLE UPDATED";
                status_until_ = now + 5.0;
            } else {
                status_ = "update failed (offline)";
                status_until_ = now + 6.0;
            }
            dirty_ = true;
        }
    }
    if (status_until_ > 0.0 && now >= status_until_) {
        status_.clear();
        status_until_ = 0.0;
        dirty_ = true;
    }
    // Re-predict every five minutes so the "in Xm" column stays current, and
    // redraw once a second so the countdown and the live sky position move.
    if (last_predict_ > 0 && now - last_predict_ > 300.0) {
        predictAll();
        dirty_ = true;
    }
    render_accum_ += delta_time;
    if (dirty_ && render_accum_ < 0.15f) return;
    if (!dirty_ && render_accum_ < 1.0f) return;
    render_accum_ = 0.0f;
    dirty_ = false;
    render();
}

void SatPage::drawText(int x, int y, const char* text, uint16_t color) {
    int cursor = x;
    for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7e) {
            cursor += FONT_6X8_WIDTH + 1;
            continue;
        }
        const uint8_t* glyph = font6x8[c - 0x20];
        for (int row = 0; row < FONT_6X8_HEIGHT; ++row) {
            for (int col = 0; col < FONT_6X8_WIDTH; ++col) {
                if (glyph[row] & (0x80 >> col)) {
                    fb_.drawPixel(cursor + col, y + row, color);
                }
            }
        }
        cursor += FONT_6X8_WIDTH + 1;
    }
}

void SatPage::drawRoundedPanel(int x, int y, int w, int h, int radius,
                               uint16_t color, float alpha) {
    if (w <= 0 || h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(w / 2, h / 2)));
    for (int row = 0; row < h; ++row) {
        int inset = 0;
        if (row < radius) {
            const float dy = radius - (row + 0.5f);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        } else if (row >= h - radius) {
            const float dy = (row + 0.5f) - (h - radius);
            inset = radius - static_cast<int>(std::lround(
                                 std::sqrt(radius * radius - dy * dy)));
        }
        for (int col = 0; col < w - 2 * inset; ++col) {
            fb_.blendPixel(x + inset + col, y + row, color, alpha);
        }
    }
}

std::string SatPage::tleAge() const {
    if (tle_age_days_ < 0.0) return "TLE --";
    char buffer[16];
    if (tle_age_days_ < 1.0) {
        std::snprintf(buffer, sizeof(buffer), "TLE %dh",
                      static_cast<int>(tle_age_days_ * 24.0));
    } else {
        std::snprintf(buffer, sizeof(buffer), "TLE %.1fd", tle_age_days_);
    }
    return buffer;
}

std::string SatPage::passSummary(size_t index) const {
    if (!has_pass_[index]) return "no pass";
    char in[16];
    formatIn(passes_[index].aos - std::time(nullptr), in, sizeof(in));
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%c%s el%2.0f %s",
                  sunlit_[index] ? '*' : ' ', in, passes_[index].max_el,
                  compass(passes_[index].aos_az));
    return buffer;
}

void SatPage::render() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    fb_.clear(COLOR_BLACK);
    fb_.drawRect(1, 1, w - 2, h - 2, COLOR_TEXT_DIM);
    drawText(6, 4, "SATELLITES", COLOR_YELLOW);

    const std::string age = tleAge();
    drawText(w - 12 - static_cast<int>(age.size()) * 7, 4, age.c_str(),
             COLOR_TEXT_DIM);

    if (view_ == View::List) {
        renderList();
    } else {
        renderSky();
    }
    if (help_) renderHelp();
    fb_.update();
}

void SatPage::renderList() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    const int visible = (h - kListTop - 16) / kRowHeight;
    const int count = static_cast<int>(catalog_.satellites.size());

    if (count == 0) {
        drawText(8, kListTop + 6,
                 status_.empty() ? "no TLE data" : status_.c_str(),
                 COLOR_TEXT_BRIGHT);
        drawText(8, kListTop + 26, "S: download TLEs over Wi-Fi", COLOR_TEXT_DIM);
        drawText(6, h - 12, "ESC menu", COLOR_TEXT_DIM);
        return;
    }

    if (selected_ < first_) first_ = selected_;
    if (selected_ >= first_ + visible) first_ = selected_ - visible + 1;

    for (int i = 0; i < visible; ++i) {
        const int index = first_ + i;
        if (index >= count) break;
        const int y = kListTop + i * kRowHeight;
        const bool sel = index == selected_;
        if (sel) {
            fb_.fillRect(2, y - 2, w - 4, kRowHeight - 1, COLOR_SELECTED);
            drawText(5, y, ">", COLOR_YELLOW);
        }
        std::string name = catalog_.satellites[(size_t)index].name();
        if (name.size() > 20) {
            name.resize(18);
            name += "..";
        }
        drawText(14, y, name.c_str(), sel ? COLOR_WHITE : COLOR_TEXT_BRIGHT);
        const std::string summary = passSummary((size_t)index);
        const int sx = w - 10 - static_cast<int>(summary.size()) * 7;
        drawText(sx, y, summary.c_str(),
                 has_pass_[(size_t)index] ? COLOR_YELLOW : COLOR_TEXT_DIM);
    }

    char footer[48];
    if (!status_.empty()) {
        std::snprintf(footer, sizeof(footer), "%d sats  %s", count,
                      status_.c_str());
    } else {
        std::snprintf(footer, sizeof(footer), "%d sats  H help  S update", count);
    }
    drawText(6, h - 12, footer, COLOR_TEXT_DIM);
}

void SatPage::renderSky() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    const int count = static_cast<int>(catalog_.satellites.size());
    if (count == 0) return;

    // Elevation rings at 60, 30 and 0 degrees, drawn as dotted circles.
    for (int step = 1; step <= 3; ++step) {
        const int r = kPlotRadius * step / 3;
        for (int a = 0; a < 360; a += 4) {
            const double rad = a * kPi / 180.0;
            const int x = kPlotCx + static_cast<int>(std::lround(std::sin(rad) * r));
            const int y = kPlotCy - static_cast<int>(std::lround(std::cos(rad) * r));
            fb_.drawPixel(x, y, COLOR_GRID);
        }
    }
    drawText(kPlotCx + 3, kPlotCy - kPlotRadius / 3 * 2 - 8, "30", COLOR_TEXT_DIM);
    drawText(kPlotCx + 3, kPlotCy - kPlotRadius / 3 - 8, "60", COLOR_TEXT_DIM);
    drawText(kPlotCx - 2, kPlotCy - kPlotRadius - 10, "N", COLOR_TEXT_DIM);
    drawText(kPlotCx + kPlotRadius + 4, kPlotCy - 3, "E", COLOR_TEXT_DIM);
    drawText(kPlotCx - 2, kPlotCy + kPlotRadius + 2, "S", COLOR_TEXT_DIM);
    drawText(kPlotCx - kPlotRadius - 10, kPlotCy - 3, "W", COLOR_TEXT_DIM);
    // Observer at the zenith of the plot.
    fb_.drawPixel(kPlotCx, kPlotCy, COLOR_TEXT_DIM);
    fb_.drawPixel(kPlotCx - 1, kPlotCy, COLOR_TEXT_DIM);
    fb_.drawPixel(kPlotCx + 1, kPlotCy, COLOR_TEXT_DIM);
    fb_.drawPixel(kPlotCx, kPlotCy - 1, COLOR_TEXT_DIM);
    fb_.drawPixel(kPlotCx, kPlotCy + 1, COLOR_TEXT_DIM);

    const size_t sel = (size_t)selected_;
    const std::string name = catalog_.satellites[sel].name();
    drawText(150, 24, name.c_str(), COLOR_WHITE);

    if (!has_pass_[sel]) {
        drawText(150, 44, "NO PASS IN 24H", COLOR_TEXT_DIM);
        drawText(150, 60, "Try S to update", COLOR_TEXT_DIM);
        drawText(150, 76, "the orbit data (Wi-Fi)", COLOR_TEXT_DIM);
        drawText(150, h - 12, "ENTER list  H help", COLOR_TEXT_DIM);
        return;
    }

    const sat::Pass& pass = passes_[sel];
    const double now = static_cast<double>(std::time(nullptr));

    // Ground track from AOS to LOS: cyan line with endpoint markers.
    bool have_prev = false;
    int px = 0, py = 0;
    for (double t = pass.aos; t <= pass.los; t += 5.0) {
        double az = 0.0, el = 0.0, range = 0.0;
        if (!catalog_.satellites[sel].lookAngles(t, latitude_, longitude_, az,
                                                 el, range)) {
            have_prev = false;
            continue;
        }
        if (el < 0.0) continue;
        int x = 0, y = 0;
        skyPoint(az, el, x, y);
        if (have_prev) fb_.drawLine(px, py, x, y, COLOR_SPECTRUM);
        px = x;
        py = y;
        have_prev = true;
    }

    int ax = 0, ay = 0, tx = 0, ty = 0, lx = 0, ly = 0;
    skyPoint(pass.aos_az, 0.0, ax, ay);
    skyPoint(pass.tca_az, pass.max_el, tx, ty);
    skyPoint(pass.los_az, 0.0, lx, ly);
    fb_.fillRect(ax - 1, ay - 1, 3, 3, COLOR_CYAN);
    fb_.fillRect(lx - 1, ly - 1, 3, 3, COLOR_CYAN);
    // Peak: a small diamond in yellow.
    fb_.drawPixel(tx, ty - 2, COLOR_YELLOW);
    fb_.drawPixel(tx - 1, ty - 1, COLOR_YELLOW);
    fb_.drawPixel(tx + 1, ty - 1, COLOR_YELLOW);
    fb_.drawPixel(tx - 2, ty, COLOR_YELLOW);
    fb_.drawPixel(tx + 2, ty, COLOR_YELLOW);
    fb_.drawPixel(tx - 1, ty + 1, COLOR_YELLOW);
    fb_.drawPixel(tx + 1, ty + 1, COLOR_YELLOW);
    fb_.drawPixel(tx, ty + 2, COLOR_YELLOW);

    char line[40];
    char t1[8], t2[8], t3[8];
    formatClock(pass.aos, t1, sizeof(t1));
    formatClock(pass.tca, t2, sizeof(t2));
    formatClock(pass.los, t3, sizeof(t3));

    std::snprintf(line, sizeof(line), "AOS %s %s", t1, compass(pass.aos_az));
    drawText(150, 38, line, COLOR_TEXT_BRIGHT);
    std::snprintf(line, sizeof(line), "MAX %s el%.0f", t2, pass.max_el);
    drawText(150, 50, line, COLOR_YELLOW);
    std::snprintf(line, sizeof(line), "LOS %s %s", t3, compass(pass.los_az));
    drawText(150, 62, line, COLOR_TEXT_BRIGHT);

    const int dur_min = static_cast<int>(std::lround((pass.los - pass.aos) / 60.0));
    std::snprintf(line, sizeof(line), "DUR %dm  %s", dur_min,
                  sunlit_[sel] ? "VIS" : "DARK");
    drawText(150, 74, line, COLOR_TEXT_DIM);

    const double span = std::max(1.0, pass.los - pass.aos);
    const double elapsed = std::max(0.0, std::min(span, now - pass.aos));
    if (now >= pass.aos && now <= pass.los) {
        double az = 0.0, el = 0.0, range = 0.0;
        if (catalog_.satellites[sel].lookAngles(now, latitude_, longitude_, az,
                                                el, range)) {
            int x = 0, y = 0;
            skyPoint(az, el, x, y);
            fb_.fillRect(x - 2, y - 2, 5, 5, COLOR_GREEN);
            fb_.fillRect(x - 1, y - 1, 3, 3, COLOR_BLACK);
            std::snprintf(line, sizeof(line), "AZ %.0f  EL %.0f", az, el);
            drawText(150, 90, line, COLOR_GREEN);
            std::snprintf(line, sizeof(line), "RNG %.0f km", range);
            drawText(150, 102, line, COLOR_TEXT_DIM);
        }
    } else {
        char in[16];
        formatIn(pass.aos - now, in, sizeof(in));
        std::snprintf(line, sizeof(line), "IN %s", in);
        drawText(150, 90, line, COLOR_TEXT_BRIGHT);
    }

    // AOS -> LOS timeline, filled up to "now", with the peak marked.
    const int bar_x = 150;
    const int bar_w = 160;
    const int bar_y = 120;
    fb_.fillRect(bar_x, bar_y, bar_w, 3, COLOR_GRID);
    const int done = static_cast<int>(bar_w * elapsed / span);
    fb_.fillRect(bar_x, bar_y, std::max(0, std::min(bar_w, done)), 3,
                 COLOR_SPECTRUM);
    const int peak = static_cast<int>(bar_w * (pass.tca - pass.aos) / span);
    fb_.fillRect(bar_x + std::max(0, std::min(bar_w - 1, peak)), bar_y - 1, 1,
                 5, COLOR_YELLOW);
    const int now_x = bar_x + std::max(0, std::min(bar_w - 1, done));
    fb_.fillRect(now_x, bar_y - 2, 1, 7, COLOR_WHITE);
    drawText(bar_x, bar_y + 7, "AOS", COLOR_TEXT_DIM);
    drawText(bar_x + bar_w - 3 * 7, bar_y + 7, "LOS", COLOR_TEXT_DIM);

    drawText(150, h - 12, "ENTER list  H help", COLOR_TEXT_DIM);
}

void SatPage::renderHelp() {
    const int w = fb_.getWidth();
    const int h = fb_.getHeight();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            fb_.blendPixel(x, y, COLOR_BLACK, 0.45f);
        }
    }

    const int panel_w = 260;
    const int panel_h = 118;
    const int px = (w - panel_w) / 2;
    const int py = (h - panel_h) / 2;
    drawRoundedPanel(px, py, panel_w, panel_h, 9, COLOR_DIALOG_BG, 0.86f);

    const char* title = "SAT KEYS";
    drawText(px + (panel_w - static_cast<int>(std::strlen(title)) * 7) / 2,
             py + 8, title, COLOR_YELLOW);

    static const char* const keys[] = {
        "UP/DOWN", "ENTER", "S", "TAB", "FN+P", "HOLD ESC", "H",
    };
    static const char* const actions[] = {
        "SELECT SATELLITE", "LIST / SKY VIEW", "UPDATE TLE (WI-FI)",
        "MENU", "SCREENSHOT", "EXIT", "CLOSE",
    };
    const int row_y = py + 26;
    const int row_step = 11;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        const int y = row_y + static_cast<int>(i) * row_step;
        drawText(px + 14, y, keys[i], COLOR_YELLOW);
        drawText(px + 108, y, actions[i], COLOR_TEXT_BRIGHT);
    }
}

bool SatPage::handleInput(AppKeyCode key) {
    if (help_) {
        if (key == APPKEY_H || key == APPKEY_ESC) {
            help_ = false;
            dirty_ = true;
            return true;
        }
        return true;
    }

    const int count = static_cast<int>(catalog_.satellites.size());
    switch (key) {
        case APPKEY_DOWN:
            if (count > 0) {
                selected_ = (selected_ + 1) % count;
                dirty_ = true;
            }
            return true;
        case APPKEY_UP:
            if (count > 0) {
                selected_ = (selected_ + count - 1) % count;
                dirty_ = true;
            }
            return true;
        case APPKEY_ENTER:
            view_ = view_ == View::List ? View::Sky : View::List;
            dirty_ = true;
            return true;
        case APPKEY_S:
            startFetch();
            dirty_ = true;
            return true;
        case APPKEY_H:
            help_ = true;
            dirty_ = true;
            return true;
        case APPKEY_ESC:
            return false;  // PageManager opens the page menu
        default:
            return false;
    }
}
