// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dab {

struct Channel {
    std::string name;
    uint32_t frequency_hz;
};

const std::vector<Channel>& scanChannels();
std::string channelLabel(uint32_t frequency_hz);
std::string formatMHz(uint32_t frequency_hz);
uint32_t parseMHz(const std::string& text);

}  // namespace dab
