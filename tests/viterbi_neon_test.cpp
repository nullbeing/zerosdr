// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
// The NEON Viterbi path must match the portable one bit for bit. On targets
// without NEON both runs use the portable code, so the test passes trivially.
#include "viterbi.h"

#include <cstdio>
#include <random>
#include <vector>

int main() {
    std::mt19937 rng(1234);
    for (const int bits : {768, 3072, 6144, 12288}) {
        Viterbi decoder(static_cast<int16_t>(bits));
        const size_t count = static_cast<size_t>(bits + 6) * 4;
        for (int round = 0; round < 40; ++round) {
            std::vector<softbit_t> soft(count);
            // Rounds alternate between noise and a clean-ish structured stream.
            for (auto& value : soft)
                value = round % 3 == 0 ? static_cast<softbit_t>(static_cast<int>(rng() % 255) - 127)
                                       : static_cast<softbit_t>((rng() & 1 ? 127 : -127) - static_cast<int>(rng() % 40));
            std::vector<uint8_t> fast(bits), portable(bits);
            Viterbi::forceGeneric = false;
            decoder.deconvolve(soft.data(), fast.data());
            Viterbi::forceGeneric = true;
            decoder.deconvolve(soft.data(), portable.data());
            Viterbi::forceGeneric = false;
            if (fast != portable) {
                std::fprintf(stderr, "Viterbi mismatch: %d bits, round %d\n", bits, round);
                return 1;
            }
        }
    }
    std::puts("Viterbi NEON and portable paths agree");
    return 0;
}
