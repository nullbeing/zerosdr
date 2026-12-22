#ifndef BLUETOOTH_SCANNER_H
#define BLUETOOTH_SCANNER_H

#include "esp/remote_id.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

typedef struct _GMainContext GMainContext;
typedef struct _GCancellable GCancellable;
typedef struct _GDBusConnection GDBusConnection;
typedef struct _GVariant GVariant;

namespace remoteid {

// Receives Remote ID with the machine's own Bluetooth adapter through BlueZ,
// next to the ESP32 receiver. Needs no privileges. It hears Bluetooth legacy
// advertising only, never Wi-Fi. The adapter is used as it is: a switched-off
// one stays off.
class BluetoothScanner {
public:
    enum class State { Off, Starting, Scanning, Error };

    struct Status {
        State state = State::Off;
        std::string error;     // set in State::Error
        unsigned adverts = 0;  // device updates since start()
    };

    ~BluetoothScanner() { stop(); }

    void start();
    void stop();

    Status status() const;
    // Everything received since the last call.
    std::vector<Report> takeReports();

private:
    struct Signals;

    void run();
    void session();
    void setState(State state, const std::string& error = "");
    void onDevice(const std::string& path, GVariant* properties);

    std::thread thread_;
    std::atomic<bool> run_{false};
    GMainContext* context_ = nullptr;
    GCancellable* cancel_ = nullptr;

    // Worker thread only.
    std::string adapter_;
    std::string lost_;  // why the running scan ended
    std::map<std::string, int> rssi_;  // by device path

    mutable std::mutex mutex_;
    Status status_;
    std::vector<Report> reports_;
};

}  // namespace remoteid

#endif  // BLUETOOTH_SCANNER_H
