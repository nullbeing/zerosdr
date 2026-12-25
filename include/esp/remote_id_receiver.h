#ifndef REMOTE_ID_RECEIVER_H
#define REMOTE_ID_RECEIVER_H

#include "esp/remote_id.h"

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace remoteid {

enum class State { Searching, Connecting, Receiving, Error };

struct Status {
    State state = State::Searching;
    std::string port;
    std::string error;  // set in State::Error
    ReceiverInfo info;
};

// Serial link to an ESP32 running firmware/remote-id-receiver. A worker
// thread tries the USB serial ports until one answers and reconnects after an
// unplug. It never writes to a port.
class Receiver {
public:
    ~Receiver() { stop(); }

    // USB serial adapters that may carry the receiver, in name order.
    static std::vector<std::string> findPorts();

    // An empty port means auto-detect.
    void start(const std::string& port);
    void stop();

    Status status() const;
    // Everything received since the last call.
    std::vector<Report> takeReports();

private:
    void run();
    bool sleepFor(int ms);  // false when stopping
    bool stopping() const;
    void listen(const std::string& port);
    void setState(State state, const std::string& port,
                  const std::string& error = "");

    std::string forced_port_;
    std::thread thread_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    Status status_;
    std::vector<Report> reports_;
};

}  // namespace remoteid

#endif  // REMOTE_ID_RECEIVER_H
