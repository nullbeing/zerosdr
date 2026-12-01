// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#pragma once

#include "dab/dab_channels.h"

#include <memory>

class SDRController;

namespace dab {

struct Station {
    uint32_t frequency_hz;
    uint32_t service_id;
    uint16_t ensemble_id;
    std::string name;
    std::string ensemble;
    bool dab_plus;
};

class Receiver {
public:
    enum class State { Idle, Scanning, Tuning, Playing, ScanComplete, Error };

    explicit Receiver(SDRController& sdr);
    ~Receiver();

    void scan(std::vector<Channel> channels);
    void play(const Station& station);
    void stop();
    void update();

    State state() const;
    const std::string& error() const;
    const std::vector<Station>& results() const;
    const Channel& channel() const;
    size_t scanIndex() const;
    size_t scanSize() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dab
