# welle.io decoder

The decoder sources come from [welle.io v2.7](https://github.com/AlbrechtL/welle.io/tree/v2.7)
at `512558d1f8ac4c524d3c63e97510ea36c1bd7a70`. This subset contains the
DAB receiver backend and its FFT, utility and Reed–Solomon code. ZeroSDR
provides the RTL-SDR input, audio output and controls. `CMakeLists.txt` is
specific to ZeroSDR.

See `AUTHORS`, `COPYING`, the file headers and `src/libs/fec/LICENSE` for
attribution and license terms.

## Local modifications

Changes against upstream v2.7, made for the Cortex-A53 in the Cardputer Zero:

- `ofdm-processor.*`: the 16 MB frequency-shift lookup table is replaced by a
  running phasor (the table missed the cache on nearly every sample); AArch64
  NEON runs four phasors in parallel. The signal level average is folded in per
  block.
- `viterbi.*`: AArch64 NEON implementation of the 64-state butterfly update,
  bit exact with the portable code (`tests/viterbi_neon_test.cpp`).
- `ofdm-decoder.cpp`: AArch64 NEON soft-bit scaling that replaces a per-carrier
  division by a reciprocal estimate.
- `freq-interleaver.h`: exposes the permutation table.
- `CMakeLists.txt`: builds with `-O3 -fcx-limited-range`.
