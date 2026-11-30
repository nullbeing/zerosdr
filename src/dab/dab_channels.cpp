// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
#include "dab/dab_channels.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <string_view>

namespace dab {

const std::vector<Channel>& scanChannels() {
    static const std::vector<Channel> channels = [] {
        std::vector<Channel> plan;
        const auto band = [&](const std::string& prefix, int first, const auto& bases,
                              int blocks, uint32_t spacing_khz) {
            int number = first;
            for (const uint32_t base : bases) {
                const std::string stem = prefix + std::to_string(number++);
                for (int block = 0; block < blocks; ++block) {
                    plan.push_back({stem + static_cast<char>('A' + block),
                                    (base + block * spacing_khz) * 1000});
                }
            }
        };

        // ETSI TS 103 461 Annex E and the GE06 offset blocks.
        const uint32_t international[] = {174928, 181936, 188928, 195936,
                                          202928, 209936, 216928, 223936};
        band("", 5, international, 4, 1712);
        const uint32_t block13[] = {230784, 232496, 234208, 235776, 237488, 239200};
        for (int i = 0; i < 6; ++i) {
            plan.push_back({std::string("13") + static_cast<char>('A' + i), block13[i] * 1000});
        }
        plan.insert(plan.end(), {{"10N", 210096000}, {"11N", 217088000}, {"12N", 224096000}});

        const uint32_t china[] = {168160, 176720, 184160, 192720, 200160, 208720, 216432};
        band("CN", 6, china, 4, 1712);
        plan.insert(plan.end(), {{"CN6N", 175008000}, {"CN8N", 191008000}, {"CN10N", 207008000}});

        const uint32_t korea[] = {175280, 181280, 187280, 193280, 199280, 205280, 211280};
        band("KR", 7, korea, 3, 1728);

        std::stable_sort(plan.begin(), plan.end(), [](const Channel& a, const Channel& b) {
            return a.frequency_hz < b.frequency_hz;
        });
        plan.erase(std::unique(plan.begin(), plan.end(), [](const Channel& a, const Channel& b) {
            return a.frequency_hz == b.frequency_hz;
        }), plan.end());
        return plan;
    }();
    return channels;
}

std::string channelLabel(uint32_t frequency_hz) {
    const auto& plan = scanChannels();
    const auto it = std::lower_bound(plan.begin(), plan.end(), frequency_hz,
        [](const Channel& channel, uint32_t hz) { return channel.frequency_hz < hz; });
    return it != plan.end() && it->frequency_hz == frequency_hz ? it->name : formatMHz(frequency_hz);
}

std::string formatMHz(uint32_t frequency_hz) {
    char result[24];
    if (frequency_hz % 1000 == 0) {
        std::snprintf(result, sizeof(result), "%u.%03u", frequency_hz / 1000000,
                      frequency_hz / 1000 % 1000);
    } else {
        std::snprintf(result, sizeof(result), "%u.%06u", frequency_hz / 1000000,
                      frequency_hz % 1000000);
    }
    return result;
}

uint32_t parseMHz(const std::string& text) {
    const auto parse = [](std::string_view digits, uint32_t& value) {
        if (digits.empty()) return false;
        const auto end = digits.data() + digits.size();
        const auto result = std::from_chars(digits.data(), end, value);
        return result.ec == std::errc{} && result.ptr == end;
    };
    const size_t dot = text.find('.');
    const std::string_view input(text);
    uint32_t mhz = 0;
    uint32_t fraction = 0;
    if (!parse(input.substr(0, dot), mhz) || mhz > 1766) return 0;
    if (dot != std::string::npos) {
        const auto digits = input.substr(dot + 1);
        if (digits.size() > 6 || !parse(digits, fraction)) return 0;
        for (size_t i = digits.size(); i < 6; ++i) fraction *= 10;
    }
    const uint32_t hz = mhz * 1000000 + fraction;
    return hz >= 24000000 && hz <= 1766000000 ? hz : 0;
}

}  // namespace dab
