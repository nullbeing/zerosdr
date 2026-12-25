// Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
// The SIMD Viterbi path (NEON on AArch64, SSE2 on x86-64) must decide exactly
// like the portable one. Both run on the same soft bits and the decisions, the
// path metrics and the decoded bits are compared. Without a SIMD path the test
// only checks that the portable code is self-consistent.
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <sstream>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <thread>
#include <complex>
#include <iostream>
#include <fstream>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <cstdint>
#define private public
#include "viterbi.h"
#undef private

static bool run(Viterbi& decoder, const std::vector<softbit_t>& soft, int bits,
                std::vector<uint8_t>& out, bool simd, std::vector<uint32_t>& decisions,
                std::vector<COMPUTETYPE>& metrics) {
    decoder.init_viterbi(&decoder.vp, 0);
    for (size_t i = 0; i < soft.size(); ++i) {
        int v = soft[i] + 127;
        decoder.symbols[i] = static_cast<COMPUTETYPE>(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    const int16_t steps = static_cast<int16_t>(bits + 6);
    if (simd) {
#if defined(__ARM_NEON) && defined(__aarch64__)
        decoder.update_viterbi_blk_NEON(&decoder.vp, decoder.symbols, steps);
#elif defined(__SSE2__)
        decoder.update_viterbi_blk_SSE2(&decoder.vp, decoder.symbols, steps);
#else
        decoder.update_viterbi_blk_GENERIC(&decoder.vp, decoder.symbols, steps);
#endif
    } else {
        decoder.update_viterbi_blk_GENERIC(&decoder.vp, decoder.symbols, steps);
    }
    decisions.assign(reinterpret_cast<uint32_t*>(decoder.vp.decisions),
                     reinterpret_cast<uint32_t*>(decoder.vp.decisions) + steps * 2);
    metrics.assign(decoder.vp.old_metrics->t, decoder.vp.old_metrics->t + NUMSTATES);
    decoder.chainback_viterbi(&decoder.vp, decoder.data, bits, 0);
    out.resize(bits);
    for (int i = 0; i < bits; ++i)
        out[i] = (decoder.data[i >> 3] >> (7 - (i & 7))) & 1;
    return true;
}

int main() {
    std::mt19937 rng(1234);
    long compared = 0;
    for (const int bits : {768, 3072, 6144, 12288}) {
        Viterbi decoder(static_cast<int16_t>(bits));
        const size_t count = static_cast<size_t>(bits + 6) * 4;
        for (int round = 0; round < 60; ++round) {
            std::vector<softbit_t> soft(count);
            for (auto& value : soft) {
                switch (round % 4) {
                case 0: value = static_cast<softbit_t>(static_cast<int>(rng() % 255) - 127); break;
                case 1: value = (rng() & 1) ? 127 : -127; break;
                case 2: value = static_cast<softbit_t>((rng() & 1 ? 127 : -127) - static_cast<int>(rng() % 40)); break;
                default: value = static_cast<softbit_t>(static_cast<int>(rng() % 21) - 10); break;
                }
            }
            std::vector<uint8_t> a, b;
            std::vector<uint32_t> da, db;
            std::vector<COMPUTETYPE> ma, mb;
            run(decoder, soft, bits, a, true, da, ma);
            run(decoder, soft, bits, b, false, db, mb);
            if (a != b || da != db || ma != mb) {
                std::fprintf(stderr, "Viterbi mismatch: %d bits, round %d (%s)\n", bits, round,
                             a != b ? "bits" : da != db ? "decisions" : "metrics");
                return 1;
            }
            compared += bits;
        }
    }
    std::printf("Viterbi SIMD and portable paths agree on %ld bits\n", compared);
    return 0;
}
