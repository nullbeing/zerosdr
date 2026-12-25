# welle.io decoder

The decoder sources come from [welle.io](https://github.com/AlbrechtL/welle.io)
`master` at `13563f4c` (December 2026, the 3.0 development line). This subset
contains the DAB receiver backend (`src/backend`), its FFT and utility code
(`src/various`), the Reed–Solomon code (`src/libs/fec`) and the input interface
header (`src/input/virtual_input.h`). ZeroSDR provides the RTL-SDR input, audio
output and controls. `CMakeLists.txt` is specific to ZeroSDR.

The sources are unmodified. Earlier ZeroSDR changes (the frequency-shift phasor,
NEON/SSE2 Viterbi and soft-bit scaling) are in upstream now, so the vendored
copy is a plain import and can be updated by copying the same directories.

Differences in how ZeroSDR builds them: `-O3 -fcx-limited-range` in
`CMakeLists.txt` (avoids libgcc's NaN-checking complex multiply), FAAD2 as the
AAC decoder, and only the files listed in `CMakeLists.txt`.

See `AUTHORS`, `COPYING`, the file headers and `src/libs/fec/LICENSE` for
attribution and license terms.
