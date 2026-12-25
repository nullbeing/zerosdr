#ifndef REMOTE_ID_H
#define REMOTE_ID_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Open Drone ID (ASTM F3411 / EN 4709-002) decoding and the list of drones
// heard. Input is the text protocol of firmware/remote-id-receiver.
namespace remoteid {

enum class Source { WifiBeacon, WifiNan, Bluetooth };

// One received broadcast.
struct Report {
    Source source = Source::Bluetooth;
    std::string mac;  // 12 hex digits
    int rssi = 0;
    int channel = 0;  // Wi-Fi channel, 0 for Bluetooth
    std::vector<uint8_t> payload;
};

// The receiver's once-per-second status line.
struct ReceiverInfo {
    int version = 0;
    unsigned uptime_s = 0;
    unsigned wifi_frames = 0;
    unsigned ble_adverts = 0;
    int channel = 0;
};

enum class LineType { Invalid, Info, Report };
LineType parseLine(const std::string& line, Report& report, ReceiverInfo& info);

enum class FlightStatus { Undeclared, Ground, Airborne, Emergency, Failure };

struct Position {
    bool valid = false;
    double latitude = 0.0;
    double longitude = 0.0;
};

struct Drone {
    std::string mac;  // latest sender address
    Source source = Source::Bluetooth;
    int rssi = 0;
    int channel = 0;
    unsigned reports = 0;
    double last_seen = 0.0;
    double last_position = 0.0;

    std::string serial;
    std::string registration;
    std::string session;  // UTM or session ID, as hex
    int ua_type = 0;
    std::string eu_class;  // "C0".."C6"

    FlightStatus status = FlightStatus::Undeclared;
    Position position;
    // NaN when not reported.
    float heading_deg;
    float speed_ms;
    float climb_ms;
    float altitude_m;  // WGS84
    float height_m;
    bool height_over_ground = false;  // otherwise above takeoff

    Position pilot;
    bool pilot_is_takeoff = false;
    std::string operator_id;
    std::string text;

    Drone();
    // Best available name: serial, registration, session or MAC.
    std::string name() const;
};

const char* uaTypeName(int type);

class DroneStore {
public:
    static constexpr double kKeepSeconds = 600.0;
    static constexpr size_t kMaxDrones = 50;

    // `now` is any monotonic clock in seconds.
    void apply(const Report& report, double now);
    void expire(double now);
    void clear();

    // Keyed by a number that stays with the drone while it is listed.
    const std::map<unsigned, Drone>& drones() const { return drones_; }

private:
    Drone& resolve(const Report& report,
                   const std::vector<const uint8_t*>& messages, double now);

    std::map<unsigned, Drone> drones_;
    std::map<std::string, unsigned> by_mac_;
    unsigned next_key_ = 1;
};

double distanceMeters(const Position& a, const Position& b);
double bearingDegrees(const Position& from, const Position& to);

}  // namespace remoteid

#endif  // REMOTE_ID_H
