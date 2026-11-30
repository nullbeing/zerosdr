# welle.io decoder

The decoder sources come from [welle.io v2.7](https://github.com/AlbrechtL/welle.io/tree/v2.7)
at `512558d1f8ac4c524d3c63e97510ea36c1bd7a70`. This subset contains the
DAB receiver backend and its FFT, utility and Reed–Solomon code. ZeroSDR
provides the RTL-SDR input, audio output and controls. `CMakeLists.txt` is
specific to ZeroSDR.

See `AUTHORS`, `COPYING`, the file headers and `src/libs/fec/LICENSE` for
attribution and license terms.
