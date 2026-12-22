#include "pages/drones_page.h"

#include "app_config.h"
#include "ui/ui_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace {

using remoteid::Drone;
using remoteid::Position;

constexpr int kWidth = 320;
constexpr int kHeight = 170;
constexpr int kStatusY = 156;
constexpr int kCharW = 7;
constexpr int kMapCx = 78;
constexpr int kMapCy = 78;
constexpr int kMapR = 68;
constexpr int kListX = 158;
constexpr int kRowH = 25;
constexpr int kRows = 6;

constexpr float kRenderInterval = 0.1f;
// Location messages repeat every second.
constexpr double kStaleSeconds = 15.0;

struct Colors {
    uint16_t background, panel, bright, dim, grid, accent, alert, selection;
};

Colors colors() {
    if (ui::retro()) {
        return {0xFD80, 0xE4C0, 0x28C0, 0x7A80, 0xC420, 0x28C0, 0xA200, 0xE4C0};
    }
    return {COLOR_BG_DARK, COLOR_DIALOG_BG, COLOR_TEXT_BRIGHT, COLOR_TEXT_DIM,
            COLOR_GRID, COLOR_YELLOW, COLOR_RED, 0x2945};
}

int textWidth(const std::string& text) {
    return static_cast<int>(text.size()) * kCharW;
}

double seconds() {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string format(const char* pattern, double value) {
    char text[40];
    std::snprintf(text, sizeof(text), pattern, value);
    return text;
}

std::string metersText(double meters) {
    if (meters < 1000.0) return format("%.0fM", meters);
    return format(meters < 9950.0 ? "%.1fKM" : "%.0fKM", meters / 1000.0);
}

std::string ageText(double age) {
    return age < 60.0 ? format("%.0fS", std::floor(age))
                      : format("%.0fMIN", std::floor(age / 60.0));
}

std::string positionText(const Position& p) {
    char text[40];
    std::snprintf(text, sizeof(text), "%.5f %.5f", p.latitude, p.longitude);
    return text;
}

// Broadcast height if there is one, else altitude above the ellipsoid.
std::string heightText(const Drone& d) {
    if (!std::isnan(d.height_m)) return format("H %.0fM", d.height_m);
    if (!std::isnan(d.altitude_m)) return format("ALT %.0fM", d.altitude_m);
    return "";
}

const char* sourceName(remoteid::Source source) {
    switch (source) {
        case remoteid::Source::WifiBeacon: return "WI-FI";
        case remoteid::Source::WifiNan: return "NAN";
        default: return "BLUETOOTH";
    }
}

const char* statusName(remoteid::FlightStatus status) {
    switch (status) {
        case remoteid::FlightStatus::Ground: return "ON GROUND";
        case remoteid::FlightStatus::Airborne: return "AIRBORNE";
        case remoteid::FlightStatus::Emergency: return "EMERGENCY";
        case remoteid::FlightStatus::Failure: return "REMOTE ID FAILURE";
        default: return "NOT DECLARED";
    }
}

}  // namespace

DronesPage::DronesPage(Framebuffer& fb, SDRController& sdr)
    : fb_(fb), sdr_(sdr), ui_(fb) {}

DronesPage::~DronesPage() { cleanup(); }

bool DronesPage::init() { return true; }

void DronesPage::cleanup() {
    receiver_.stop();
    bluetooth_.stop();
}

void DronesPage::loadConfig() {
    const auto& data = AppConfig::instance().data();
    const auto drones = data.find("drones");
    if (drones != data.end() && drones->is_object()) {
        const auto port = drones->find("port");
        if (port != drones->end() && port->is_string()) {
            port_ = port->get<std::string>();
        }
        const auto bluetooth = drones->find("bluetooth");
        if (bluetooth != drones->end() && bluetooth->is_boolean()) {
            use_bluetooth_ = bluetooth->get<bool>();
        }
    }
    station_ = Position{};
    const auto adsb = data.find("adsb");
    if (adsb != data.end() && adsb->is_object()) {
        const auto lat = adsb->find("observer_latitude");
        const auto lon = adsb->find("observer_longitude");
        if (lat != adsb->end() && lon != adsb->end() && lat->is_number() &&
            lon->is_number()) {
            station_.latitude = lat->get<double>();
            station_.longitude = lon->get<double>();
            station_.valid =
                station_.latitude != 0.0 || station_.longitude != 0.0;
        }
    }
}

void DronesPage::saveConfig() const {
    auto& data = AppConfig::instance().data();
    if (!data.contains("drones") || !data["drones"].is_object()) {
        data["drones"] = nlohmann::json::object();
    }
    data["drones"]["port"] = port_;
    data["drones"]["bluetooth"] = use_bluetooth_;
    AppConfig::instance().save();
}

void DronesPage::toast(const std::string& text) {
    toast_ = text;
    toast_until_ = Clock::now() + std::chrono::milliseconds(1500);
}

void DronesPage::toggleBluetooth() {
    use_bluetooth_ = !use_bluetooth_;
    if (use_bluetooth_) {
        bluetooth_.start();
    } else {
        bluetooth_.stop();
    }
    saveConfig();
    toast(use_bluetooth_ ? "BLUETOOTH ON" : "BLUETOOTH OFF");
}

void DronesPage::onEnter() {
    std::cout << "DronesPage: Entering" << std::endl;
    // This page does not use the RTL-SDR; do not leave it streaming.
    if (sdr_.isCapturing()) sdr_.stopCapture();
    loadConfig();
    help_visible_ = false;
    details_ = false;
    receiver_.start(port_);
    if (use_bluetooth_) bluetooth_.start();
}

void DronesPage::onExit() {
    std::cout << "DronesPage: Exiting" << std::endl;
    receiver_.stop();
    bluetooth_.stop();
}

std::vector<unsigned> DronesPage::order() const {
    std::vector<unsigned> keys;
    for (const auto& entry : store_.drones()) keys.push_back(entry.first);
    return keys;
}

const Drone* DronesPage::selected() const {
    const auto it = store_.drones().find(selected_);
    return it == store_.drones().end() ? nullptr : &it->second;
}

void DronesPage::moveSelection(int direction) {
    const auto keys = order();
    if (keys.empty()) return;
    const auto it = std::find(keys.begin(), keys.end(), selected_);
    const int index = static_cast<int>(it - keys.begin()) + direction;
    selected_ = keys[static_cast<size_t>(
        std::clamp(index, 0, static_cast<int>(keys.size()) - 1))];
}

bool DronesPage::handleInput(AppKeyCode key) {
    if (help_visible_) {
        if (key == APPKEY_H || key == APPKEY_ESC) help_visible_ = false;
        return true;
    }
    switch (key) {
        case APPKEY_UP:
            moveSelection(-1);
            return true;
        case APPKEY_DOWN:
            moveSelection(1);
            return true;
        case APPKEY_ENTER:
            details_ = !details_ && selected() != nullptr;
            return true;
        case APPKEY_ESC:
            if (!details_) return false;
            details_ = false;
            return true;
        case APPKEY_BACKSPACE:
            store_.clear();
            details_ = false;
            return true;
        case APPKEY_BW:  // the B key
            toggleBluetooth();
            return true;
        case APPKEY_H:
            help_visible_ = true;
            return true;
        default:
            return false;
    }
}

void DronesPage::onVolumeChanged(int percent) {
    toast(percent >= 0 ? "VOL " + std::to_string(percent) + "%" : "NO VOL");
}

void DronesPage::update(float delta_time) {
    render_accum_ += delta_time;
    if (render_accum_ < kRenderInterval) return;
    render_accum_ = 0.0f;

    const double now = seconds();
    for (const auto& report : receiver_.takeReports()) store_.apply(report, now);
    for (const auto& report : bluetooth_.takeReports()) store_.apply(report, now);
    store_.expire(now);
    if (!selected()) {
        // Also after two entries turned out to be the same drone.
        selected_ = store_.drones().empty() ? 0 : store_.drones().begin()->first;
        if (selected_ == 0) details_ = false;
    }
    draw(receiver_.status(), now);
}

void DronesPage::draw(const remoteid::Status& status, double now) {
    fb_.clear(colors().background);
    const Drone* drone = selected();
    if (details_ && drone) {
        drawDetails(*drone, now);
    } else {
        drawMap(now);
        const bool listening =
            status.state == remoteid::State::Receiving ||
            bluetooth_.status().state ==
                remoteid::BluetoothScanner::State::Scanning;
        if (!store_.drones().empty()) {
            drawList(now);
        } else if (listening) {
            drawEmptyList(status);
        }
        if (!listening) drawNoSignal(status);
    }
    drawStatusBar(status);
    if (help_visible_) drawHelp();
    fb_.update();
}

bool DronesPage::mapCenter(Position& center) const {
    // Without an own position, look at things from the selected drone's pilot.
    const Drone* drone = selected();
    if (station_.valid) {
        center = station_;
    } else if (drone && drone->pilot.valid) {
        center = drone->pilot;
    } else if (drone) {
        center = drone->position;
    }
    return center.valid;
}

void DronesPage::drawMap(double now) {
    const Colors c = colors();
    const auto circle = [&](int r) {
        constexpr int kSteps = 72;
        for (int i = 0; i < kSteps; ++i) {
            const double a = i * 2.0 * M_PI / kSteps;
            const double b = (i + 1) * 2.0 * M_PI / kSteps;
            fb_.drawLine(kMapCx + static_cast<int>(std::lround(r * std::sin(a))),
                         kMapCy - static_cast<int>(std::lround(r * std::cos(a))),
                         kMapCx + static_cast<int>(std::lround(r * std::sin(b))),
                         kMapCy - static_cast<int>(std::lround(r * std::cos(b))),
                         c.grid);
        }
    };
    circle(kMapR);
    circle(kMapR / 2);
    ui_.drawText(kMapCx - kCharW / 2, 1, "N", c.dim);
    fb_.fillRect(kMapCx - 3, kMapCy, 7, 1, c.dim);
    fb_.fillRect(kMapCx, kMapCy - 3, 1, 7, c.dim);

    Position center;
    if (!mapCenter(center)) return;

    // Smallest range that shows every current drone and its pilot. Positions
    // can be forged, so far ones must not shrink the map; they sit on the rim.
    static const double kRanges[] = {100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    double farthest = 0.0;
    const auto extend = [&](const Position& p) {
        const double meters = p.valid ? distanceMeters(center, p) : 0.0;
        if (meters <= 20000.0) farthest = std::max(farthest, meters);
    };
    for (const auto& entry : store_.drones()) {
        if (now - entry.second.last_seen > kStaleSeconds &&
            entry.first != selected_) {
            continue;
        }
        extend(entry.second.position);
        extend(entry.second.pilot);
    }
    double range = kRanges[0];
    for (double candidate : kRanges) {
        range = candidate;
        if (candidate >= farthest) break;
    }
    ui_.drawText(2, 146, metersText(range).c_str(), c.dim);
    if (!station_.valid) ui_.drawText(2, 2, "PILOT", c.dim);

    const auto place = [&](const Position& p) {
        const double r =
            std::min(1.0, distanceMeters(center, p) / range) * kMapR;
        const double a = bearingDegrees(center, p) * M_PI / 180.0;
        return std::pair<int, int>(
            kMapCx + static_cast<int>(std::lround(r * std::sin(a))),
            kMapCy - static_cast<int>(std::lround(r * std::cos(a))));
    };
    for (const auto& entry : store_.drones()) {
        const Drone& d = entry.second;
        if (!d.position.valid) continue;
        const bool is_selected = entry.first == selected_;
        const bool stale = now - d.last_seen > kStaleSeconds;
        const auto [x, y] = place(d.position);
        if (is_selected && d.pilot.valid) {
            const auto [px, py] = place(d.pilot);
            fb_.drawLine(px, py, x, y, c.grid);
            fb_.drawRect(px - 2, py - 2, 5, 5, c.bright);
        }
        const uint16_t color =
            d.status == remoteid::FlightStatus::Emergency ? c.alert
            : stale ? c.dim
                    : is_selected ? c.accent : c.bright;
        fb_.fillRect(x - 2, y - 2, 5, 5, color);
        if (is_selected) fb_.drawRect(x - 5, y - 5, 11, 11, color);
        if (!std::isnan(d.heading_deg) && d.speed_ms > 0.5f) {
            const double a = d.heading_deg * M_PI / 180.0;
            fb_.drawLine(x, y, x + static_cast<int>(std::lround(11 * std::sin(a))),
                         y - static_cast<int>(std::lround(11 * std::cos(a))),
                         color);
        }
    }
}

std::string DronesPage::distanceText(const Drone& drone) const {
    if (!station_.valid || !drone.position.valid) return "";
    return metersText(distanceMeters(station_, drone.position));
}

void DronesPage::drawEmptyList(const remoteid::Status& status) {
    const Colors c = colors();
    const int x = kListX + 4;
    ui_.drawText(x, 50, "NO DRONES HEARD", c.bright);
    ui_.drawText(x, 66, "LISTENING FOR", c.dim);
    ui_.drawText(x, 77, "REMOTE ID...", c.dim);
    if (status.state == remoteid::State::Receiving) return;
    // Many drones only use Wi-Fi, so an empty list says little here.
    ui_.drawText(x, 99, "BLUETOOTH ONLY", c.alert);
    ui_.drawText(x, 110, status.state == remoteid::State::Error
                             ? status.error.substr(0, 22).c_str()
                             : "WI-FI NEEDS AN ESP32",
                 c.dim);
}

void DronesPage::drawList(double now) {
    const Colors c = colors();
    const auto keys = order();
    const int index = static_cast<int>(
        std::find(keys.begin(), keys.end(), selected_) - keys.begin());
    const int first = std::max(0, index - kRows + 1);
    for (int row = 0; row < kRows; ++row) {
        const size_t i = static_cast<size_t>(first + row);
        if (i >= keys.size()) break;
        const Drone& d = store_.drones().at(keys[i]);
        const int y = 2 + row * kRowH;
        const double age = now - d.last_seen;
        const bool stale = age > kStaleSeconds;
        if (keys[i] == selected_) {
            fb_.fillRect(kListX, y, kWidth - kListX, kRowH - 1, c.selection);
            fb_.fillRect(kListX, y, 2, kRowH - 1, c.accent);
        }
        ui_.drawText(kListX + 5, y + 3, d.name().substr(0, 22).c_str(),
                     stale ? c.dim : c.bright);

        std::string line;
        const auto add = [&](const std::string& part) {
            if (part.empty()) return;
            if (!line.empty()) line += "  ";
            line += part;
        };
        const bool emergency = d.status == remoteid::FlightStatus::Emergency;
        if (stale) {
            add(ageText(age) + " AGO");
        } else if (emergency) {
            add("EMERGENCY");
        }
        add(distanceText(d));
        if (!d.position.valid) {
            add("NO POSITION");
        } else if (!stale && !emergency) {
            add(d.status == remoteid::FlightStatus::Ground ? "GROUND"
                                                           : heightText(d));
            if (!std::isnan(d.speed_ms)) {
                add(format("%.0fM/S", d.speed_ms));
            }
        }
        ui_.drawText(kListX + 5, y + 14, line.substr(0, 22).c_str(),
                     emergency && !stale ? c.alert : c.dim);
    }
}

void DronesPage::drawDetails(const Drone& d, double now) {
    const Colors c = colors();
    ui_.drawText(4, 3, d.name().c_str(), c.accent);
    std::string type = remoteid::uaTypeName(d.ua_type);
    if (!d.eu_class.empty()) type += " " + d.eu_class;
    ui_.drawText(kWidth - 4 - textWidth(type), 3, type.c_str(), c.bright);
    fb_.fillRect(0, 14, kWidth, 1, c.grid);

    int y = 19;
    const auto row = [&](const char* label, const std::string& value,
                         bool alert = false) {
        ui_.drawText(4, y, label, c.dim);
        ui_.drawText(78, y, value.empty() ? "-" : value.substr(0, 34).c_str(),
                     alert ? c.alert : c.bright);
        y += 12;
    };
    row("STATUS", statusName(d.status),
        d.status == remoteid::FlightStatus::Emergency);
    row("POSITION", d.position.valid ? positionText(d.position) : "");

    std::string height;
    if (!std::isnan(d.height_m)) {
        height = format("%.0fM ", d.height_m) +
                 (d.height_over_ground ? "ABOVE GROUND" : "ABOVE TAKEOFF");
    }
    if (!std::isnan(d.altitude_m)) {
        height += (height.empty() ? "" : "  ") + format("ALT %.0fM", d.altitude_m);
    }
    row("HEIGHT", height);

    std::string motion;
    if (!std::isnan(d.speed_ms)) motion = format("%.1fM/S", d.speed_ms);
    if (!std::isnan(d.heading_deg)) motion += format("  %.0f DEG", d.heading_deg);
    if (!std::isnan(d.climb_ms)) motion += format("  CLIMB %+.1f", d.climb_ms);
    row("MOTION", motion);

    std::string from_you;
    if (!station_.valid) {
        from_you = "SET POSITION ON ADSB PAGE";
    } else if (d.position.valid) {
        from_you = distanceText(d) +
                   format("  BEARING %.0f", bearingDegrees(station_, d.position));
    }
    row("FROM YOU", from_you);

    row(d.pilot_is_takeoff ? "TAKEOFF" : "PILOT",
        d.pilot.valid ? positionText(d.pilot) : "");
    row("OPERATOR", d.operator_id);
    row("REG.", d.registration);
    row("TEXT", d.text);
    std::string radio = sourceName(d.source);
    if (d.channel > 0) radio += " CH" + std::to_string(d.channel);
    if (d.rssi != 0) radio += format("  %.0fDBM", d.rssi);
    row("RADIO", radio + "  " + d.mac);
    row("LAST", ageText(now - d.last_seen) + " AGO, " +
                    std::to_string(d.reports) + " MESSAGES");
}

void DronesPage::drawPanel(int x, int y, int w, int h,
                           const std::string& title) {
    const Colors c = colors();
    fb_.fillRect(x, y, w, h, c.panel);
    fb_.drawRect(x, y, w, h, ui::retro() ? c.bright : COLOR_DIALOG_BORDER);
    ui_.drawText(x + (w - textWidth(title)) / 2, y + 6, title.c_str(), c.accent);
}

void DronesPage::drawNoSignal(const remoteid::Status& status) {
    const Colors c = colors();
    std::string title = "CONNECTING...";
    std::string detail = status.port;
    std::string hint;
    if (status.state == remoteid::State::Searching) {
        title = "RECEIVER NOT FOUND";
        detail = "CONNECT AN ESP32 (WROOM) OVER USB";
        hint = "NEEDS THE REMOTE-ID-RECEIVER FIRMWARE";
    } else if (status.state == remoteid::State::Error) {
        title = "RECEIVER ERROR";
        detail = status.error;
        hint = status.port + "  RETRYING...";
    }
    const auto bluetooth = bluetooth_.status();
    std::string second = "BLUETOOTH OFF, PRESS B";
    if (bluetooth.state == remoteid::BluetoothScanner::State::Error) {
        second = bluetooth.error;
    } else if (bluetooth.state == remoteid::BluetoothScanner::State::Starting) {
        second = "STARTING BLUETOOTH...";
    }
    drawPanel(20, 50, kWidth - 40, 63, title);
    ui_.drawText((kWidth - textWidth(second)) / 2, 99, second.c_str(), c.bright);
    ui_.drawText((kWidth - textWidth(detail)) / 2, 71, detail.c_str(), c.bright);
    ui_.drawText((kWidth - textWidth(hint)) / 2, 85, hint.c_str(),
                 ui::retro() ? c.dim : c.bright);
}

void DronesPage::drawStatusBar(const remoteid::Status& status) {
    const bool retro = ui::retro();
    const uint16_t text = retro ? 0xFD80 : COLOR_TEXT_BRIGHT;
    fb_.fillRect(0, kStatusY, kWidth, kHeight - kStatusY,
                 retro ? 0x28C0 : COLOR_STATUSBAR);
    const int y = kStatusY + 3;
    ui_.drawText(2, y, ("DRONES " + std::to_string(store_.drones().size())).c_str(),
                 text);
    std::string right;
    if (Clock::now() < toast_until_) {
        right = toast_;
    } else {
        // Counts everything heard, so a silent list is not mistaken for a
        // dead receiver.
        right = status.state == remoteid::State::Receiving
                    ? "WI-FI " + std::to_string(status.info.wifi_frames) +
                          " BLE " + std::to_string(status.info.ble_adverts)
                    : "NO ESP32";
        const auto bluetooth = bluetooth_.status();
        switch (bluetooth.state) {
            case remoteid::BluetoothScanner::State::Scanning:
                right += "  BT " + std::to_string(bluetooth.adverts);
                break;
            case remoteid::BluetoothScanner::State::Off:
                right += "  BT OFF";
                break;
            case remoteid::BluetoothScanner::State::Error:
                right += "  BT ERROR";
                break;
            case remoteid::BluetoothScanner::State::Starting:
                right += "  BT ...";
                break;
        }
    }
    ui_.drawText(kWidth - 2 - textWidth(right), y, right.c_str(), text);
}

void DronesPage::drawHelp() {
    static const char* const rows[][2] = {
        {"UP/DOWN", "SELECT DRONE"},
        {"ENTER", "DETAILS / BACK"},
        {"B", "BLUETOOTH ON / OFF"},
        {"BACKSPACE", "CLEAR LIST"},
        {"TAB", "MENU"},
        {"HOLD ESC", "EXIT"},
        {"H", "CLOSE"},
    };
    const Colors c = colors();
    drawPanel(20, 10, kWidth - 40, 138, "DRONE REMOTE ID HELP");
    int y = 34;
    for (const auto& row : rows) {
        ui_.drawText(30, y, row[0], c.accent);
        ui_.drawText(112, y, row[1], c.bright);
        y += 11;
    }
    ui_.drawText(30, y + 6, "DATA IS NOT AUTHENTICATED AND CAN BE", c.dim);
    ui_.drawText(30, y + 17, "FORGED. MANY DRONES SEND NOTHING.", c.dim);
}
