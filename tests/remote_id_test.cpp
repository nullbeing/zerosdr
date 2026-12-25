// Drone Remote ID test: the receiver firmware's frame parser, the decoder, the
// drone list, and the serial driver on a pseudo terminal. The frames come from
// the reference encoder (opendroneid-core-c), with made-up contents.
#include "esp/remote_id.h"
#include "esp/remote_id_receiver.h"
#include "rid_extract.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <pty.h>
#include <string>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace remoteid;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
            std::exit(1);                                                   \
        }                                                                   \
    } while (0)

namespace {

const char kBeacon[] =
    "80000000FFFFFFFFFFFF0200000000010200000000010000223462F004000000640020"
    "0400045445535401018CDD9EFA0BBC0D07F219060212544553543053455249414C3030"
    "303030303030310000000222544553545245472E343200000000000000000000000000"
    "12272309F9EB32A4F8140C3A1B9808AD0870080000100E00003200526F6F6620737572"
    "7665790000000000000000000000004205C010A5F800373A1B0100000000000012F807"
    "00000000005200544553544F50455241544F523031000000000000000000";
const char kNan[] =
    "D0000000516F9A010000020000000001506F9A0100FF00000409506F9A1303A4008869"
    "199D92090100109A07F219060212544553543053455249414C30303030303030303100"
    "00000222544553545245472E34320000000000000000000000000012272309F9EB32A4"
    "F8140C3A1B9808AD0870080000100E00003200526F6F66207375727665790000000000"
    "000000000000004205C010A5F800373A1B0100000000000012F8070000000000520054"
    "4553544F50455241544F5230310000000000000000000E040001000207";
const char kSync[] =
    "80000000FFFFFFFFFFFF020000000001506F9A0100FF0000973462F004000000000220"
    "04DD22506F9A13000200FEEA010D00020000000001EAFE00000000000206008869199D"
    "9209";
const char kBasic[] =
    "0212544553543053455249414C303030303030303031000000";
const char kLoc[] =
    "12245A28F9EB32A4F8140C3A1B9808AD0870080000100E0000";
const char kSystem[] =
    "4205C010A5F800373A1B0100000000000012F8070000000000";
const char kUnknownLoc[] =
    "1203B5FF7E0000000000000000000000000000000000000000";

std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(uint8_t(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

std::string hex(const std::vector<uint8_t>& data) {
    std::string out;
    char text[3];
    for (uint8_t b : data) {
        std::snprintf(text, sizeof(text), "%02X", b);
        out += text;
    }
    return out;
}

std::string sealed(const std::string& body) {
    uint8_t sum = 0;
    for (char c : body) sum ^= uint8_t(c);
    char tail[4];
    std::snprintf(tail, sizeof(tail), "*%02X", sum);
    return body + tail;
}

bool near(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

std::vector<uint8_t> extract(const std::vector<uint8_t>& frame, char source) {
    const uint8_t* payload = nullptr;
    size_t size = 0;
    const char got = rid_from_wifi(frame.data(), frame.size(), &payload, &size);
    CHECK(got == source);
    if (!got) return {};
    CHECK(payload >= frame.data() && payload + size <= frame.data() + frame.size());
    return std::vector<uint8_t>(payload, payload + size);
}

std::vector<uint8_t> advert(const std::vector<uint8_t>& message) {
    std::vector<uint8_t> data = {0x1E, 0x16, 0xFA, 0xFF, 0x0D, 0x07};
    data.insert(data.end(), message.begin(), message.end());
    return data;
}

Report report(const char* mac, const std::vector<uint8_t>& payload) {
    Report r;
    r.mac = mac;
    r.rssi = -60;
    r.payload = payload;
    return r;
}

std::vector<uint8_t> withSerial(char last) {
    auto m = bytes(kBasic);
    m[21] = uint8_t(last);
    return m;
}

void testFirmwareParser() {
    const auto pack = extract(bytes(kBeacon), 'W');
    CHECK(pack.size() == 3 + 6 * 25);
    CHECK(extract(bytes(kNan), 'N') == pack);
    CHECK(extract(bytes(kSync), 0).empty());

    const uint8_t* payload = nullptr;
    size_t size = 0;
    const auto ble = advert(bytes(kBasic));
    CHECK(rid_from_ble(ble.data(), ble.size(), &payload, &size) == 'B');
    CHECK(std::vector<uint8_t>(payload, payload + size) == bytes(kBasic));
    auto other = ble;
    other[4] = 0x0C;
    CHECK(rid_from_ble(other.data(), other.size(), &payload, &size) == 0);

    // Damaged and cut frames must never point outside the frame. The exact
    // copy on the heap lets AddressSanitizer see any over-read.
    unsigned seed = 1;
    for (const auto& source : {bytes(kBeacon), bytes(kNan), ble}) {
        for (size_t cut = 0; cut <= source.size(); ++cut) {
            for (int variant = 0; variant < 40; ++variant) {
                std::vector<uint8_t> f(source.begin(),
                                       source.begin() + std::ptrdiff_t(cut));
                f.shrink_to_fit();
                if (variant > 0 && !f.empty()) {
                    seed = seed * 1103515245u + 12345u;
                    f[(seed >> 8) % f.size()] = uint8_t(seed >> 20);
                }
                for (const bool wifi : {true, false}) {
                    payload = nullptr;
                    const char got =
                        wifi ? rid_from_wifi(f.data(), f.size(), &payload, &size)
                             : rid_from_ble(f.data(), f.size(), &payload, &size);
                    if (!got) continue;
                    CHECK(size >= 25 && size <= RID_MAX_PAYLOAD);
                    CHECK(payload + size <= f.data() + f.size());
                    DroneStore store;
                    store.apply(report("020000000001", {payload, payload + size}), 0);
                }
            }
        }
    }
}

void testDecode() {
    DroneStore store;
    store.apply(report("020000000001", extract(bytes(kBeacon), 'W')), 5.0);
    CHECK(store.drones().size() == 1);
    const Drone& d = store.drones().begin()->second;
    CHECK(d.serial == "TEST0SERIAL000000001" && d.name() == d.serial);
    CHECK(d.registration == "TESTREG.42");
    CHECK(d.operator_id == "TESTOPERATOR01" && d.text == "Roof survey");
    CHECK(std::string(uaTypeName(d.ua_type)) == "MULTIROTOR");
    CHECK(d.eu_class == "C1" && d.status == FlightStatus::Airborne);
    CHECK(d.position.valid && near(d.position.latitude, -12.3456789, 2e-7));
    CHECK(near(d.position.longitude, 45.6789012, 2e-7));
    CHECK(near(d.heading_deg, 215, 0.01) && near(d.speed_ms, 70.5, 0.01));
    CHECK(near(d.climb_ms, -3.5, 0.01) && near(d.altitude_m, 110.5, 0.01));
    CHECK(near(d.height_m, 80, 0.01) && d.height_over_ground);
    CHECK(d.pilot.valid && !d.pilot_is_takeoff);
    CHECK(near(d.pilot.latitude, -12.34, 2e-7));
    CHECK(near(d.pilot.longitude, 45.68, 2e-7));

    store.apply(report("020000000001", bytes(kUnknownLoc)), 6.0);
    CHECK(d.position.valid && d.last_position == 5.0 && d.last_seen == 6.0);
    CHECK(std::isnan(d.heading_deg) && std::isnan(d.speed_ms));
    CHECK(std::isnan(d.climb_ms) && std::isnan(d.altitude_m));
    CHECK(std::isnan(d.height_m) && d.status == FlightStatus::Undeclared);
}

void testDroneIdentity() {
    DroneStore store;
    // Bluetooth: the location arrives before the ID.
    store.apply(report("0A0000000001", bytes(kLoc)), 1.0);
    CHECK(store.drones().begin()->second.name() == "MAC 0A0000000001");
    store.apply(report("0A0000000001", bytes(kBasic)), 2.0);
    CHECK(store.drones().size() == 1);

    // The same drone from a second address becomes one entry.
    store.apply(report("0B0000000002", bytes(kSystem)), 3.0);
    CHECK(store.drones().size() == 2);
    store.apply(report("0B0000000002", bytes(kBasic)), 4.0);
    CHECK(store.drones().size() == 1);
    const Drone& d = store.drones().begin()->second;
    CHECK(d.position.valid && d.pilot.valid && d.reports == 4);
    store.apply(report("0B0000000002", bytes(kLoc)), 5.0);
    CHECK(store.drones().size() == 1 && d.reports == 5);

    // An address that announces another serial is another drone.
    store.apply(report("0A0000000001", withSerial('2')), 6.0);
    CHECK(store.drones().size() == 2);

    store.expire(5.5 + DroneStore::kKeepSeconds);
    CHECK(store.drones().size() == 1);
    store.apply(report("0B0000000002", bytes(kLoc)), 700.0);
    CHECK(store.drones().size() == 2);

    // A flood of forged drones stays bounded.
    for (int i = 0; i < 500; ++i) {
        char mac[13];
        std::snprintf(mac, sizeof(mac), "%012X", i + 100);
        store.apply(report(mac, bytes(kLoc)), 701.0 + i);
    }
    CHECK(store.drones().size() == DroneStore::kMaxDrones);
}

void testLines() {
    Report r;
    ReceiverInfo info;
    CHECK(parseLine(sealed("RIDRX,1,42,1000,2000,6"), r, info) == LineType::Info);
    CHECK(info.version == 1 && info.uptime_s == 42 && info.channel == 6);
    CHECK(info.wifi_frames == 1000 && info.ble_adverts == 2000);

    const std::string body = "RID,N,020000000001,-71,6," + std::string(kBasic);
    CHECK(parseLine(sealed(body), r, info) == LineType::Report);
    CHECK(r.source == Source::WifiNan && r.mac == "020000000001");
    CHECK(r.rssi == -71 && r.channel == 6 && hex(r.payload) == kBasic);

    std::string damaged = sealed(body);
    damaged[40] ^= 1;
    CHECK(parseLine(damaged, r, info) == LineType::Invalid);
    for (const char* bad :
         {"", "RID", "RID,X,020000000001,-71,6,00", "RID,N,02,-71,6,00",
          "RID,N,020000000001,x,6,00", "RID,N,020000000001,-71,6,0",
          "RIDRX,1", "$GPRMC,1,2,3"}) {
        CHECK(parseLine(sealed(bad), r, info) == LineType::Invalid);
    }
    CHECK(parseLine("*", r, info) == LineType::Invalid);
}

void testGeometry() {
    const Position a{true, 10.0, 20.0};
    CHECK(near(distanceMeters(a, {true, 10.01, 20.0}), 1112, 1));
    CHECK(near(bearingDegrees(a, {true, 10.0, 20.01}), 90, 0.1));
    CHECK(near(bearingDegrees(a, {true, 10.0, 19.99}), 270, 0.1));
}

template <typename Condition>
bool waitFor(Condition condition, int ms = 3000) {
    for (int i = 0; i < ms / 10; ++i) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

void testReceiver() {
    int master = -1;
    int slave = -1;
    char name[128];
    CHECK(openpty(&master, &slave, name, nullptr, nullptr) == 0);
    termios tio{};
    tcgetattr(slave, &tio);
    cfmakeraw(&tio);
    tcsetattr(slave, TCSANOW, &tio);
    const auto send = [&](const std::string& text) {
        CHECK(write(master, text.data(), text.size()) == ssize_t(text.size()));
    };

    Receiver receiver;
    receiver.start(name);
    CHECK(waitFor([&] { return receiver.status().state == State::Connecting; }));
    const std::string line =
        sealed("RID,B,020000000001,-50,0," + std::string(kBasic)) + "\n";
    send(std::string(3000, 'x') + "\n");
    send(sealed("RIDRX,1,1,5,6,6") + "\r\n" + line.substr(0, 20));
    CHECK(waitFor([&] { return receiver.status().state == State::Receiving; }));
    CHECK(receiver.status().info.ble_adverts == 6);
    CHECK(receiver.takeReports().empty());
    send(line.substr(20) + line);
    std::vector<Report> reports;
    CHECK(waitFor([&] {
        for (auto& r : receiver.takeReports()) reports.push_back(r);
        return reports.size() == 2;
    }));
    CHECK(hex(reports[0].payload) == kBasic);

    // Silence is an error; the driver recovers on its own.
    CHECK(waitFor([&] { return receiver.status().state == State::Error; }, 6000));
    CHECK(receiver.status().error == "BOARD STOPPED SENDING");
    CHECK(waitFor([&] {
        send(sealed("RIDRX,1,9,5,6,6") + "\n");
        return receiver.status().state == State::Receiving;
    }));

    close(slave);
    close(master);
    CHECK(waitFor([&] { return receiver.status().state == State::Error; }));
    const auto begin = std::chrono::steady_clock::now();
    receiver.stop();
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(500));
}

}  // namespace

int main() {
    testFirmwareParser();
    testDecode();
    testDroneIdentity();
    testLines();
    testGeometry();
    testReceiver();
    std::puts("remote_id_test: all checks passed");
}
