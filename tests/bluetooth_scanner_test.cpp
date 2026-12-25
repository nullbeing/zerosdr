// Bluetooth scanner test against a simulated BlueZ on a private message bus.
// Needs dbus-daemon, but no Bluetooth hardware.
#include "esp/bluetooth_scanner.h"

#include <gio/gio.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using remoteid::BluetoothScanner;
using State = remoteid::BluetoothScanner::State;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
            std::exit(1);                                                   \
        }                                                                   \
    } while (0)

namespace {

const char kUuid[] = "0000fffa-0000-1000-8000-00805f9b34fb";
const char kDevicePath[] = "/org/bluez/hci0/dev_0A_00_00_00_00_01";

const char kXml[] =
    "<node><interface name='org.freedesktop.DBus.ObjectManager'>"
    "<method name='GetManagedObjects'><arg type='a{oa{sa{sv}}}' direction='out'/>"
    "</method></interface>"
    "<interface name='org.bluez.Adapter1'>"
    "<method name='SetDiscoveryFilter'><arg type='a{sv}' direction='in'/></method>"
    "<method name='StartDiscovery'/></interface></node>";

template <typename Condition>
bool waitFor(Condition condition, int ms = 5000) {
    for (int i = 0; i < ms / 10; ++i) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// A Bluetooth service with one adapter, served from its own thread.
class FakeBluez {
public:
    FakeBluez(bool adapter, bool powered) : adapter_(adapter), powered_(powered) {
        context_ = g_main_context_new();
        thread_ = std::thread([this] { serve(); });
        CHECK(waitFor([this] { return ready_.load(); }));
    }
    ~FakeBluez() {
        run_ = false;
        g_main_context_wakeup(context_);
        thread_.join();
        g_main_context_unref(context_);
    }

    void changed(const char* path, const char* interface, GVariant* properties) {
        g_dbus_connection_emit_signal(
            bus_, nullptr, path, "org.freedesktop.DBus.Properties",
            "PropertiesChanged",
            g_variant_new("(s@a{sv}@as)", interface, properties,
                          g_variant_new_strv(nullptr, 0)),
            nullptr);
    }
    void added(const char* path, GVariant* properties) {
        GVariantBuilder interfaces;
        g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
        g_variant_builder_add(&interfaces, "{s@a{sv}}", "org.bluez.Device1",
                              properties);
        g_dbus_connection_emit_signal(
            bus_, nullptr, "/", "org.freedesktop.DBus.ObjectManager",
            "InterfacesAdded", g_variant_new("(oa{sa{sv}})", path, &interfaces),
            nullptr);
    }

    std::atomic<bool> filtered{false};
    std::atomic<int> starts{0};

private:
    static void onCall(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                       const gchar* method, GVariant* arguments,
                       GDBusMethodInvocation* invocation, gpointer pointer) {
        auto* self = static_cast<FakeBluez*>(pointer);
        const std::string name = method;
        if (name == "GetManagedObjects") {
            GVariantBuilder objects;
            g_variant_builder_init(&objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
            if (self->adapter_) {
                GVariantBuilder interfaces, properties;
                g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
                g_variant_builder_add(&properties, "{sv}", "Powered",
                                      g_variant_new_boolean(self->powered_));
                g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
                g_variant_builder_add(&interfaces, "{sa{sv}}",
                                      "org.bluez.Adapter1", &properties);
                g_variant_builder_add(&objects, "{oa{sa{sv}}}",
                                      "/org/bluez/hci0", &interfaces);
            }
            g_dbus_method_invocation_return_value(
                invocation, g_variant_new("(a{oa{sa{sv}}})", &objects));
            return;
        }
        if (name == "SetDiscoveryFilter") {
            GVariant* filter = g_variant_get_child_value(arguments, 0);
            const char* transport = "";
            gboolean duplicates = FALSE;
            g_variant_lookup(filter, "Transport", "&s", &transport);
            g_variant_lookup(filter, "DuplicateData", "b", &duplicates);
            self->filtered = std::string(transport) == "le" && duplicates;
            g_variant_unref(filter);
        } else {
            ++self->starts;
        }
        g_dbus_method_invocation_return_value(invocation, nullptr);
    }

    void serve() {
        g_main_context_push_thread_default(context_);
        bus_ = g_dbus_connection_new_for_address_sync(
            std::getenv("DBUS_SYSTEM_BUS_ADDRESS"),
            static_cast<GDBusConnectionFlags>(
                G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
            nullptr, nullptr, nullptr);
        CHECK(bus_);
        GDBusNodeInfo* node = g_dbus_node_info_new_for_xml(kXml, nullptr);
        CHECK(node);
        static const GDBusInterfaceVTable table = {onCall, nullptr, nullptr, {}};
        CHECK(g_dbus_connection_register_object(bus_, "/", node->interfaces[0],
                                                &table, this, nullptr, nullptr));
        CHECK(g_dbus_connection_register_object(bus_, "/org/bluez/hci0",
                                                node->interfaces[1], &table, this,
                                                nullptr, nullptr));
        GVariant* reply = g_dbus_connection_call_sync(
            bus_, "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "RequestName",
            g_variant_new("(su)", "org.bluez", 4u), nullptr,
            G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
        CHECK(reply);
        g_variant_unref(reply);
        ready_ = true;
        while (run_) g_main_context_iteration(context_, TRUE);
        g_dbus_connection_close_sync(bus_, nullptr, nullptr);
        g_object_unref(bus_);
        g_dbus_node_info_unref(node);
        g_main_context_pop_thread_default(context_);
    }

    const bool adapter_;
    const bool powered_;
    GMainContext* context_ = nullptr;
    GDBusConnection* bus_ = nullptr;
    std::atomic<bool> run_{true};
    std::atomic<bool> ready_{false};
    std::thread thread_;
};

// rssi 0 leaves the property out, an empty payload the service data.
GVariant* device(int rssi, const char* uuid, const std::vector<uint8_t>& data) {
    GVariantBuilder properties;
    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
    if (rssi != 0) {
        g_variant_builder_add(&properties, "{sv}", "RSSI",
                              g_variant_new_int16(gint16(rssi)));
    }
    if (!data.empty()) {
        GVariantBuilder services;
        g_variant_builder_init(&services, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&services, "{sv}", uuid,
                              g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,
                                                        data.data(), data.size(), 1));
        g_variant_builder_add(&properties, "{sv}", "ServiceData",
                              g_variant_builder_end(&services));
    }
    return g_variant_builder_end(&properties);
}

std::vector<uint8_t> serviceData(uint8_t application = 0x0D, size_t size = 25) {
    std::vector<uint8_t> data = {application, 7, 0x02, 0x12};
    for (char c : std::string("TESTDRONE1")) data.push_back(uint8_t(c));
    data.resize(2 + size);
    return data;
}

bool failsWith(BluetoothScanner& scanner, const std::string& error) {
    return waitFor([&] {
        const auto status = scanner.status();
        return status.state == State::Error && status.error == error;
    });
}

void testScan() {
    BluetoothScanner scanner;
    CHECK(scanner.status().state == State::Off);
    scanner.start();
    CHECK(failsWith(scanner, "NO BLUETOOTH SERVICE"));

    {
        // The scanner recovers by itself once the service is there.
        FakeBluez bluez(true, true);
        CHECK(waitFor([&] { return scanner.status().state == State::Scanning; }));
        CHECK(bluez.filtered && bluez.starts == 1);

        bluez.added(kDevicePath, device(-60, kUuid, serviceData()));
        bluez.changed(kDevicePath, "org.bluez.Device1", device(-70, kUuid, {}));
        bluez.changed(kDevicePath, "org.bluez.Device1", device(0, kUuid, serviceData()));
        // Other services, other applications, cut and mistyped data.
        const char other[] = "0000feaa-0000-1000-8000-00805f9b34fb";
        bluez.changed(kDevicePath, "org.bluez.Device1", device(-50, other, serviceData()));
        bluez.changed(kDevicePath, "org.bluez.Device1", device(-50, kUuid, serviceData(0x0C)));
        bluez.changed(kDevicePath, "org.bluez.Device1", device(-50, kUuid, serviceData(0x0D, 24)));
        bluez.changed("/org/bluez/hci0/other", "org.bluez.Device1", device(-50, kUuid, serviceData()));
        bluez.changed(kDevicePath, "org.bluez.Device1",
                      g_variant_new_parsed("@a{sv} {'ServiceData': <'text'>, 'RSSI': <'x'>}"));
        bluez.changed(kDevicePath, "org.bluez.Device1",
                      g_variant_new_parsed("@a{sv} {'Connected': <true>}"));
        CHECK(waitFor([&] { return scanner.status().adverts == 7; }));
        const auto reports = scanner.takeReports();
        CHECK(reports.size() == 2 && scanner.takeReports().empty());
        CHECK(reports[0].mac == "0A0000000001" && reports[0].rssi == -60);
        CHECK(reports[1].rssi == -70 && reports[1].channel == 0);
        CHECK(reports[0].source == remoteid::Source::Bluetooth);
        CHECK(reports[0].payload.size() == 25);
        remoteid::DroneStore store;
        store.apply(reports[0], 1.0);
        CHECK(store.drones().begin()->second.serial == "TESTDRONE1");

        bluez.changed("/org/bluez/hci0", "org.bluez.Adapter1",
                      g_variant_new_parsed("@a{sv} {'Powered': <false>}"));
        CHECK(failsWith(scanner, "BLUETOOTH IS OFF"));
        CHECK(waitFor([&] { return scanner.status().state == State::Scanning; }));
    }
    CHECK(failsWith(scanner, "BLUETOOTH SERVICE LOST") ||
          scanner.status().error == "NO BLUETOOTH SERVICE");
    const auto begin = std::chrono::steady_clock::now();
    scanner.stop();
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(500));
    CHECK(scanner.status().state == State::Off);
}

void testAdapterMissingOrOff() {
    for (const bool adapter : {false, true}) {
        FakeBluez bluez(adapter, false);
        BluetoothScanner scanner;
        scanner.start();
        CHECK(failsWith(scanner, adapter ? "BLUETOOTH IS OFF" : "NO BLUETOOTH ADAPTER"));
        CHECK(bluez.starts == 0);
    }
    for (int i = 0; i < 20; ++i) {  // stop at any point of the start
        BluetoothScanner scanner;
        scanner.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(i));
    }
}

}  // namespace

int main() {
    gchar* daemon = g_find_program_in_path("dbus-daemon");
    if (!daemon) {
        std::puts("bluetooth_scanner_test: SKIPPED, dbus-daemon not installed");
        return 0;
    }
    g_free(daemon);
    GTestDBus* bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    setenv("DBUS_SYSTEM_BUS_ADDRESS", g_test_dbus_get_bus_address(bus), 1);
    testScan();
    testAdapterMissingOrOff();
    g_test_dbus_down(bus);
    g_object_unref(bus);
    std::puts("bluetooth_scanner_test: all checks passed");
}
