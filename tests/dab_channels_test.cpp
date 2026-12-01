// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
// Channel plan helpers: formatting, parsing and block labels.
#include "dab/dab_channels.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void expectEq(const char* what, const std::string& got, const std::string& want) {
    if (got == want) return;
    std::printf("FAIL %s: got '%s' want '%s'\n", what, got.c_str(), want.c_str());
    ++failures;
}

void expectEq(const char* what, uint32_t got, uint32_t want) {
    if (got == want) return;
    std::printf("FAIL %s: got %u want %u\n", what, got, want);
    ++failures;
}

}  // namespace

int main() {
    expectEq("format 227.360", dab::formatMHz(227360000u), std::string("227.360"));
    expectEq("format 174.928", dab::formatMHz(174928000u), std::string("174.928"));
    expectEq("format fractional", dab::formatMHz(1234567u), std::string("1.234567"));

    expectEq("parse 227.360", dab::parseMHz("227.360"), 227360000u);
    expectEq("parse whole", dab::parseMHz("174"), 174000000u);
    expectEq("parse 1.5", dab::parseMHz("1.5"), 0u);          // below 24 MHz
    expectEq("parse too high", dab::parseMHz("1767"), 0u);
    expectEq("parse empty", dab::parseMHz(""), 0u);
    expectEq("parse junk", dab::parseMHz("12C"), 0u);
    expectEq("parse too precise", dab::parseMHz("227.3600001"), 0u);

    // Round trip on the block centres.
    for (const auto& channel : dab::scanChannels()) {
        expectEq("round trip", dab::parseMHz(dab::formatMHz(channel.frequency_hz)),
                 channel.frequency_hz);
    }

    expectEq("label 5A", dab::channelLabel(174928000u), std::string("5A"));
    expectEq("label unknown", dab::channelLabel(123456789u), std::string("123.456789"));

    if (failures == 0) std::printf("dab_channels_test: OK (%zu channels)\n",
                                   dab::scanChannels().size());
    return failures == 0 ? 0 : 1;
}
