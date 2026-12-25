#include "esp/remote_id.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace remoteid {
namespace {

constexpr size_t kMessageSize = 25;
constexpr size_t kIdSize = 20;
constexpr size_t kTextSize = 23;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadius = 6371008.8;

enum MessageType { kBasicId = 0, kLocation = 1, kSelfId = 3, kSystem = 4,
                   kOperatorId = 5, kPack = 15 };
enum IdType { kSerial = 1, kRegistration = 2 };

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseHex(const std::string& text, std::vector<uint8_t>& out) {
    if (text.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = hexDigit(text[i]);
        const int lo = hexDigit(text[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>(hi << 4 | lo));
    }
    return true;
}

bool parseInt(const std::string& text, long min, long max, long& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtol(text.c_str(), &end, 10);
    return *end == '\0' && out >= min && out <= max;
}

std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> fields(1);
    for (char c : text) {
        if (c == ',') {
            fields.emplace_back();
        } else {
            fields.back() += c;
        }
    }
    return fields;
}

// Fixed-size text field; anyone can send these, so keep printable ASCII only.
std::string readText(const uint8_t* p, size_t size) {
    std::string text;
    for (size_t i = 0; i < size && p[i] != 0; ++i) {
        text += p[i] >= 32 && p[i] < 127 ? static_cast<char>(p[i]) : '?';
    }
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text;
}

std::string readHex(const uint8_t* p, size_t size) {
    while (size > 0 && p[size - 1] == 0) --size;
    std::string text;
    char byte[3];
    for (size_t i = 0; i < size; ++i) {
        std::snprintf(byte, sizeof(byte), "%02X", p[i]);
        text += byte;
    }
    return text;
}

unsigned u16(const uint8_t* p) { return p[0] | p[1] << 8; }

int32_t i32(const uint8_t* p) {
    return static_cast<int32_t>(static_cast<uint32_t>(p[0]) |
                                static_cast<uint32_t>(p[1]) << 8 |
                                static_cast<uint32_t>(p[2]) << 16 |
                                static_cast<uint32_t>(p[3]) << 24);
}

Position readPosition(const uint8_t* p) {
    Position position;
    position.latitude = i32(p) / 1e7;
    position.longitude = i32(p + 4) / 1e7;
    // 0/0 means unknown.
    position.valid = (i32(p) != 0 || i32(p + 4) != 0) &&
                     std::fabs(position.latitude) <= 90.0 &&
                     std::fabs(position.longitude) <= 180.0;
    return position;
}

// Half meters above -1000 m, which itself means unknown.
float readAltitude(const uint8_t* p) {
    const unsigned raw = u16(p);
    return raw == 0 ? kNaN : raw * 0.5f - 1000.0f;
}

std::string* idField(Drone& drone, int type) {
    if (type == 0) return nullptr;
    if (type == kSerial) return &drone.serial;
    if (type == kRegistration) return &drone.registration;
    return &drone.session;
}

std::string readId(const uint8_t* m) {
    const int type = m[1] >> 4;
    return type == kSerial || type == kRegistration ? readText(m + 2, kIdSize)
                                                    : readHex(m + 2, kIdSize);
}

void decode(const uint8_t* m, Drone& d, double now) {
    switch (m[0] >> 4) {
        case kBasicId:
            if (std::string* field = idField(d, m[1] >> 4)) {
                const std::string id = readId(m);
                if (!id.empty()) *field = id;
            }
            if (m[1] & 0x0F) d.ua_type = m[1] & 0x0F;
            break;
        case kLocation: {
            const int status = m[1] >> 4;
            d.status = status <= 4 ? static_cast<FlightStatus>(status)
                                   : FlightStatus::Undeclared;
            const Position position = readPosition(m + 5);
            if (position.valid) {
                d.position = position;
                d.last_position = now;
            }
            const int heading = m[2] + (m[1] & 2 ? 180 : 0);
            d.heading_deg = heading <= 360 ? heading % 360 : kNaN;
            const bool fast = m[1] & 1;
            const float speed =
                fast ? m[3] * 0.75f + 255 * 0.25f : m[3] * 0.25f;
            d.speed_ms = speed < 255.0f ? speed : kNaN;
            const float climb = static_cast<int8_t>(m[4]) * 0.5f;
            d.climb_ms = std::fabs(climb) <= 62.0f ? climb : kNaN;
            d.altitude_m = readAltitude(m + 15);
            d.height_m = readAltitude(m + 17);
            d.height_over_ground = m[1] & 4;
            break;
        }
        case kSelfId:
            d.text = readText(m + 2, kTextSize);
            break;
        case kSystem: {
            const Position pilot = readPosition(m + 2);
            if (pilot.valid) {
                d.pilot = pilot;
                d.pilot_is_takeoff = (m[1] & 3) == 0;
            }
            const int eu_class = m[17] & 0x0F;
            if (((m[1] >> 2) & 7) == 1 && eu_class >= 1 && eu_class <= 7) {
                d.eu_class = "C" + std::to_string(eu_class - 1);
            }
            break;
        }
        case kOperatorId:
            d.operator_id = readText(m + 2, kIdSize);
            break;
        default:
            break;  // authentication data is not evaluated
    }
}

std::vector<const uint8_t*> splitMessages(const std::vector<uint8_t>& p) {
    std::vector<const uint8_t*> messages;
    if (p.size() < kMessageSize) return messages;
    if ((p[0] >> 4) != kPack) {
        messages.push_back(p.data());
        return messages;
    }
    if (p[1] != kMessageSize || p[2] > 9 ||
        p.size() < 3 + p[2] * kMessageSize) {
        return messages;
    }
    for (size_t i = 0; i < p[2]; ++i) {
        messages.push_back(p.data() + 3 + i * kMessageSize);
    }
    return messages;
}

// Adds what `from` knows and `to` does not.
void merge(Drone& to, const Drone& from) {
    const auto text = [](std::string& a, const std::string& b) {
        if (a.empty()) a = b;
    };
    text(to.serial, from.serial);
    text(to.registration, from.registration);
    text(to.session, from.session);
    text(to.eu_class, from.eu_class);
    text(to.operator_id, from.operator_id);
    text(to.text, from.text);
    if (to.ua_type == 0) to.ua_type = from.ua_type;
    if (!to.pilot.valid) {
        to.pilot = from.pilot;
        to.pilot_is_takeoff = from.pilot_is_takeoff;
    }
    if (from.position.valid && from.last_position > to.last_position) {
        to.position = from.position;
        to.last_position = from.last_position;
        to.status = from.status;
        to.heading_deg = from.heading_deg;
        to.speed_ms = from.speed_ms;
        to.climb_ms = from.climb_ms;
        to.altitude_m = from.altitude_m;
        to.height_m = from.height_m;
        to.height_over_ground = from.height_over_ground;
    }
    to.reports += from.reports;
}

}  // namespace

LineType parseLine(const std::string& line, Report& report,
                   ReceiverInfo& info) {
    const size_t star = line.rfind('*');
    std::vector<uint8_t> sum;
    if (star == std::string::npos || !parseHex(line.substr(star + 1), sum) ||
        sum.size() != 1) {
        return LineType::Invalid;
    }
    uint8_t expected = 0;
    for (size_t i = 0; i < star; ++i) expected ^= static_cast<uint8_t>(line[i]);
    if (expected != sum[0]) return LineType::Invalid;

    const std::vector<std::string> f = split(line.substr(0, star));
    constexpr long kMax = std::numeric_limits<int32_t>::max();
    if (f[0] == "RIDRX" && f.size() >= 6) {
        long version = 0;
        long channel = 0;
        if (!parseInt(f[1], 1, kMax, version) ||
            !parseInt(f[5], 0, 14, channel)) {
            return LineType::Invalid;
        }
        info.version = static_cast<int>(version);
        info.uptime_s = static_cast<unsigned>(std::strtoul(f[2].c_str(), nullptr, 10));
        info.wifi_frames = static_cast<unsigned>(std::strtoul(f[3].c_str(), nullptr, 10));
        info.ble_adverts = static_cast<unsigned>(std::strtoul(f[4].c_str(), nullptr, 10));
        info.channel = static_cast<int>(channel);
        return LineType::Info;
    }
    if (f[0] == "RID" && f.size() == 6 && f[1].size() == 1) {
        switch (f[1][0]) {
            case 'W': report.source = Source::WifiBeacon; break;
            case 'N': report.source = Source::WifiNan; break;
            case 'B': report.source = Source::Bluetooth; break;
            default: return LineType::Invalid;
        }
        std::vector<uint8_t> mac;
        long rssi = 0;
        long channel = 0;
        if (!parseHex(f[2], mac) || mac.size() != 6 ||
            !parseInt(f[3], -128, 127, rssi) || !parseInt(f[4], 0, 14, channel) ||
            !parseHex(f[5], report.payload)) {
            return LineType::Invalid;
        }
        report.mac = f[2];
        report.rssi = static_cast<int>(rssi);
        report.channel = static_cast<int>(channel);
        return LineType::Report;
    }
    return LineType::Invalid;
}

Drone::Drone()
    : heading_deg(kNaN), speed_ms(kNaN), climb_ms(kNaN), altitude_m(kNaN),
      height_m(kNaN) {}

std::string Drone::name() const {
    if (!serial.empty()) return serial;
    if (!registration.empty()) return registration;
    if (!session.empty()) return session.substr(0, 16);
    return "MAC " + mac;
}

const char* uaTypeName(int type) {
    static const char* const names[] = {
        "UNKNOWN",   "AEROPLANE",    "MULTIROTOR",      "GYROPLANE",
        "HYBRID LIFT", "ORNITHOPTER", "GLIDER",         "KITE",
        "FREE BALLOON", "CAPTIVE BALLOON", "AIRSHIP",   "PARACHUTE",
        "ROCKET",    "TETHERED",     "GROUND OBSTACLE", "OTHER"};
    return names[type >= 0 && type <= 15 ? type : 0];
}

Drone& DroneStore::resolve(const Report& report,
                           const std::vector<const uint8_t*>& messages,
                           double now) {
    const auto known = by_mac_.find(report.mac);
    unsigned key = known != by_mac_.end() ? known->second : 0;

    // A drone may send from several addresses (Wi-Fi and Bluetooth) or change
    // them, so its ID decides and the address only links messages without one.
    for (const uint8_t* m : messages) {
        if ((m[0] >> 4) != kBasicId) continue;
        const std::string id = readId(m);
        if (id.empty() || (m[1] >> 4) == 0) continue;
        unsigned owner = 0;
        for (auto& entry : drones_) {
            if (*idField(entry.second, m[1] >> 4) == id) owner = entry.first;
        }
        if (owner != 0 && owner != key) {
            // Fold in what this address sent before it told its ID.
            const auto old = drones_.find(key);
            if (old != drones_.end() && idField(old->second, m[1] >> 4)->empty()) {
                merge(drones_[owner], old->second);
                drones_.erase(old);
                for (auto& alias : by_mac_) {
                    if (alias.second == key) alias.second = owner;
                }
            }
            key = owner;
        } else if (owner == 0 && key != 0 &&
                   !idField(drones_[key], m[1] >> 4)->empty()) {
            key = 0;  // the address now belongs to another drone
        }
    }

    if (key == 0) {
        if (drones_.size() >= kMaxDrones) {
            const auto oldest = std::min_element(
                drones_.begin(), drones_.end(), [](const auto& a, const auto& b) {
                    return a.second.last_seen < b.second.last_seen;
                });
            oldest->second.last_seen = now - kKeepSeconds - 1.0;
            expire(now);
        }
        key = next_key_++;
    }
    by_mac_[report.mac] = key;
    return drones_[key];
}

void DroneStore::apply(const Report& report, double now) {
    const auto messages = splitMessages(report.payload);
    if (messages.empty()) return;
    Drone& drone = resolve(report, messages, now);
    drone.mac = report.mac;
    drone.source = report.source;
    drone.rssi = report.rssi;
    drone.channel = report.channel;
    drone.last_seen = now;
    ++drone.reports;
    for (const uint8_t* m : messages) decode(m, drone, now);
}

void DroneStore::expire(double now) {
    for (auto it = drones_.begin(); it != drones_.end();) {
        it = now - it->second.last_seen > kKeepSeconds ? drones_.erase(it)
                                                       : std::next(it);
    }
    for (auto it = by_mac_.begin(); it != by_mac_.end();) {
        it = drones_.count(it->second) ? std::next(it) : by_mac_.erase(it);
    }
}

void DroneStore::clear() {
    drones_.clear();
    by_mac_.clear();
}

double distanceMeters(const Position& a, const Position& b) {
    const double rad = kPi / 180.0;
    const double dlat = (b.latitude - a.latitude) * rad / 2.0;
    const double dlon = (b.longitude - a.longitude) * rad / 2.0;
    const double h = std::sin(dlat) * std::sin(dlat) +
                     std::cos(a.latitude * rad) * std::cos(b.latitude * rad) *
                         std::sin(dlon) * std::sin(dlon);
    return 2.0 * kEarthRadius * std::asin(std::min(1.0, std::sqrt(h)));
}

double bearingDegrees(const Position& from, const Position& to) {
    const double rad = kPi / 180.0;
    const double dlon = (to.longitude - from.longitude) * rad;
    const double y = std::sin(dlon) * std::cos(to.latitude * rad);
    const double x =
        std::cos(from.latitude * rad) * std::sin(to.latitude * rad) -
        std::sin(from.latitude * rad) * std::cos(to.latitude * rad) *
            std::cos(dlon);
    const double degrees = std::atan2(y, x) / rad;
    return degrees < 0.0 ? degrees + 360.0 : degrees;
}

}  // namespace remoteid
