#include "esp/bluetooth_scanner.h"

#include <gio/gio.h>

#include <cstring>
#include <memory>
#include <stdexcept>

namespace remoteid {
namespace {

constexpr char kBluez[] = "org.bluez";
constexpr char kAdapter[] = "org.bluez.Adapter1";
constexpr char kDevice[] = "org.bluez.Device1";
constexpr char kProperties[] = "org.freedesktop.DBus.Properties";
constexpr char kObjectManager[] = "org.freedesktop.DBus.ObjectManager";
// ASTM F3411: service data for UUID 0xFFFA starting with application code
// 0x0D and a message counter.
constexpr char kRemoteIdUuid[] = "0000fffa-0000-1000-8000-00805f9b34fb";
constexpr size_t kMessageSize = 25;
constexpr int kCallTimeoutMs = 5000;
constexpr int kRetrySeconds = 3;
constexpr size_t kMaxQueued = 1000;

struct Unref {
    void operator()(GVariant* v) const { g_variant_unref(v); }
    void operator()(GDBusConnection* c) const {
        // Closing also ends our discovery session in BlueZ.
        g_dbus_connection_close_sync(c, nullptr, nullptr);
        g_object_unref(c);
    }
};
using Variant = std::unique_ptr<GVariant, Unref>;
using Connection = std::unique_ptr<GDBusConnection, Unref>;

// "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF" -> "AABBCCDDEEFF"
std::string macFromPath(const std::string& path) {
    const size_t start = path.rfind("/dev_");
    std::string mac;
    if (start == std::string::npos) return mac;
    for (size_t i = start + 5; i < path.size(); ++i) {
        if (path[i] != '_') mac += path[i];
    }
    return mac.size() == 12 ? mac : "";
}

Variant call(GDBusConnection* bus, GCancellable* cancel, const char* path,
             const char* interface, const char* method, GVariant* arguments,
             const char* failure) {
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(
        bus, kBluez, path, interface, method, arguments, nullptr,
        G_DBUS_CALL_FLAGS_NONE, kCallTimeoutMs, cancel, &error);
    if (!reply) {
        g_error_free(error);
        throw std::runtime_error(failure);
    }
    return Variant(reply);
}

gboolean onTimeout(gpointer done) {
    *static_cast<bool*>(done) = true;
    return G_SOURCE_REMOVE;
}

}  // namespace

// Callbacks run on the worker thread, from session()'s main context.
struct BluetoothScanner::Signals {
    static void propertiesChanged(GDBusConnection*, const gchar*,
                                  const gchar* path, const gchar*, const gchar*,
                                  GVariant* parameters, gpointer self_pointer) {
        auto* self = static_cast<BluetoothScanner*>(self_pointer);
        if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(sa{sv}as)"))) return;
        const char* interface = nullptr;
        GVariant* changed = nullptr;
        g_variant_get(parameters, "(&s@a{sv}as)", &interface, &changed, nullptr);
        const Variant owner(changed);
        if (std::strcmp(interface, kDevice) == 0) {
            self->onDevice(path, changed);
        } else if (std::strcmp(interface, kAdapter) == 0 &&
                   self->adapter_ == path) {
            gboolean powered = TRUE;
            if (g_variant_lookup(changed, "Powered", "b", &powered) && !powered) {
                self->lost_ = "BLUETOOTH IS OFF";
            }
        }
    }

    static void interfacesAdded(GDBusConnection*, const gchar*, const gchar*,
                                const gchar*, const gchar*,
                                GVariant* parameters, gpointer self_pointer) {
        auto* self = static_cast<BluetoothScanner*>(self_pointer);
        if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(oa{sa{sv}})"))) return;
        const char* path = nullptr;
        GVariant* interfaces = nullptr;
        g_variant_get(parameters, "(&o@a{sa{sv}})", &path, &interfaces);
        const Variant owner(interfaces);
        const Variant device(g_variant_lookup_value(interfaces, kDevice,
                                                    G_VARIANT_TYPE_VARDICT));
        if (device) self->onDevice(path, device.get());
    }

    static void interfacesRemoved(GDBusConnection*, const gchar*, const gchar*,
                                  const gchar*, const gchar*,
                                  GVariant* parameters, gpointer self_pointer) {
        auto* self = static_cast<BluetoothScanner*>(self_pointer);
        if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(oas)"))) return;
        const char* path = nullptr;
        g_variant_get(parameters, "(&oas)", &path, nullptr);
        self->rssi_.erase(path);
        if (self->adapter_ == path) self->lost_ = "BLUETOOTH ADAPTER LOST";
    }

    static void ownerChanged(GDBusConnection*, const gchar*, const gchar*,
                             const gchar*, const gchar*, GVariant*,
                             gpointer self_pointer) {
        static_cast<BluetoothScanner*>(self_pointer)->lost_ =
            "BLUETOOTH SERVICE LOST";
    }

    static void closed(GDBusConnection*, gboolean, GError*,
                       gpointer self_pointer) {
        static_cast<BluetoothScanner*>(self_pointer)->lost_ =
            "SYSTEM BUS LOST";
    }
};

void BluetoothScanner::start() {
    stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = Status{};
        status_.state = State::Starting;
        reports_.clear();
    }
    context_ = g_main_context_new();
    cancel_ = g_cancellable_new();
    run_ = true;
    thread_ = std::thread(&BluetoothScanner::run, this);
}

void BluetoothScanner::stop() {
    if (!thread_.joinable()) return;
    run_ = false;
    g_cancellable_cancel(cancel_);
    g_main_context_wakeup(context_);
    thread_.join();
    g_object_unref(cancel_);
    g_main_context_unref(context_);
    cancel_ = nullptr;
    context_ = nullptr;
    setState(State::Off);
}

BluetoothScanner::Status BluetoothScanner::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

std::vector<Report> BluetoothScanner::takeReports() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Report> out;
    out.swap(reports_);
    return out;
}

void BluetoothScanner::setState(State state, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
    status_.error = error;
}

void BluetoothScanner::run() {
    g_main_context_push_thread_default(context_);
    while (run_) {
        try {
            session();
        } catch (const std::exception& e) {
            if (run_) setState(State::Error, e.what());
        }
        rssi_.clear();
        // Wait, but let stop() interrupt.
        bool done = false;
        GSource* timer = g_timeout_source_new_seconds(kRetrySeconds);
        g_source_set_callback(timer, onTimeout, &done, nullptr);
        g_source_attach(timer, context_);
        while (run_ && !done) g_main_context_iteration(context_, TRUE);
        g_source_destroy(timer);
        g_source_unref(timer);
    }
    g_main_context_pop_thread_default(context_);
}

void BluetoothScanner::session() {
    // A connection of our own, so that closing it cleans up everything.
    gchar* address =
        g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, cancel_, nullptr);
    if (!address) throw std::runtime_error("NO SYSTEM BUS");
    const Connection bus(g_dbus_connection_new_for_address_sync(
        address,
        static_cast<GDBusConnectionFlags>(
            G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
            G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, cancel_, nullptr));
    g_free(address);
    if (!bus) throw std::runtime_error("NO SYSTEM BUS");

    adapter_.clear();
    bool powered = false;
    {
        const Variant reply =
            call(bus.get(), cancel_, "/", kObjectManager, "GetManagedObjects",
                 nullptr, "NO BLUETOOTH SERVICE");
        if (!g_variant_is_of_type(reply.get(),
                                  G_VARIANT_TYPE("(a{oa{sa{sv}}})"))) {
            throw std::runtime_error("NO BLUETOOTH SERVICE");
        }
        const Variant objects(g_variant_get_child_value(reply.get(), 0));
        GVariantIter iter;
        g_variant_iter_init(&iter, objects.get());
        const char* path = nullptr;
        GVariant* interfaces = nullptr;
        while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &interfaces)) {
            const Variant owner(interfaces);
            const Variant adapter(g_variant_lookup_value(
                interfaces, kAdapter, G_VARIANT_TYPE_VARDICT));
            if (!adapter) continue;
            gboolean on = FALSE;
            g_variant_lookup(adapter.get(), "Powered", "b", &on);
            // The first adapter, or a later one if only that is on.
            if (adapter_.empty() || (on && !powered)) {
                adapter_ = path;
                powered = on;
            }
        }
    }
    if (adapter_.empty()) throw std::runtime_error("NO BLUETOOTH ADAPTER");
    if (!powered) throw std::runtime_error("BLUETOOTH IS OFF");

    lost_.clear();
    const auto subscribe = [&](const char* sender, const char* interface,
                               const char* signal, const char* arg0,
                               GDBusSignalCallback callback) {
        g_dbus_connection_signal_subscribe(bus.get(), sender, interface, signal,
                                           nullptr, arg0,
                                           G_DBUS_SIGNAL_FLAGS_NONE, callback,
                                           this, nullptr);
    };
    subscribe(kBluez, kProperties, "PropertiesChanged", kDevice,
              Signals::propertiesChanged);
    subscribe(kBluez, kProperties, "PropertiesChanged", kAdapter,
              Signals::propertiesChanged);
    subscribe(kBluez, kObjectManager, "InterfacesAdded", nullptr,
              Signals::interfacesAdded);
    subscribe(kBluez, kObjectManager, "InterfacesRemoved", nullptr,
              Signals::interfacesRemoved);
    subscribe("org.freedesktop.DBus", "org.freedesktop.DBus",
              "NameOwnerChanged", kBluez, Signals::ownerChanged);
    g_signal_connect(bus.get(), "closed", G_CALLBACK(Signals::closed), this);

    // Remote ID repeats from the same address, so duplicates are wanted.
    GVariantBuilder filter;
    g_variant_builder_init(&filter, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&filter, "{sv}", "Transport", g_variant_new_string("le"));
    g_variant_builder_add(&filter, "{sv}", "DuplicateData", g_variant_new_boolean(TRUE));
    call(bus.get(), cancel_, adapter_.c_str(), kAdapter, "SetDiscoveryFilter",
         g_variant_new("(a{sv})", &filter), "BLUETOOTH SCAN REFUSED");
    call(bus.get(), cancel_, adapter_.c_str(), kAdapter, "StartDiscovery",
         nullptr, "BLUETOOTH SCAN REFUSED");
    setState(State::Scanning);

    while (run_ && lost_.empty()) g_main_context_iteration(context_, TRUE);
    g_signal_handlers_disconnect_by_data(bus.get(), this);
    if (run_) throw std::runtime_error(lost_);
}

void BluetoothScanner::onDevice(const std::string& path, GVariant* properties) {
    gint16 rssi = 0;
    const bool has_rssi = g_variant_lookup(properties, "RSSI", "n", &rssi);
    if (has_rssi) rssi_[path] = rssi;
    const Variant services(g_variant_lookup_value(
        properties, "ServiceData", G_VARIANT_TYPE_VARDICT));
    // Connecting or renaming a device changes neither.
    if (!has_rssi && !services) return;

    std::lock_guard<std::mutex> lock(mutex_);
    ++status_.adverts;
    if (!services) return;
    const Variant data(g_variant_lookup_value(services.get(), kRemoteIdUuid,
                                              G_VARIANT_TYPE_BYTESTRING));
    if (!data) return;
    gsize size = 0;
    const auto* bytes = static_cast<const uint8_t*>(
        g_variant_get_fixed_array(data.get(), &size, 1));
    if (size < 2 + kMessageSize || bytes[0] != 0x0D) return;
    Report report;
    report.source = Source::Bluetooth;
    report.mac = macFromPath(path);
    if (report.mac.empty() || reports_.size() >= kMaxQueued) return;
    const auto known = rssi_.find(path);
    if (known != rssi_.end()) report.rssi = known->second;
    report.payload.assign(bytes + 2, bytes + size);
    reports_.push_back(std::move(report));
}

}  // namespace remoteid
