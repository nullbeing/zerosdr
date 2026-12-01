#!/bin/sh
# Copyright 2026 Josef H.B. Schneider <git@netpage.dk>
# Cross-build ZeroSDR + dab_bench for aarch64 inside the zerosdr-cross image.
# usage (repo root): wslc run --rm -v "<repo>:/src" -w /src zerosdr-cross sh tools/cross/build.sh [extra cmake args]
set -e
B=/tmp/build-arm64
cmake -S . -B $B -DCMAKE_TOOLCHAIN_FILE=tools/cross/toolchain-aarch64.cmake \
  -DCMAKE_PREFIX_PATH=/usr/lib/aarch64-linux-gnu "$@"
cmake --build $B --parallel 8
mkdir -p out
aarch64-linux-gnu-g++ -std=c++17 -O2 -pthread -Iinclude -DDABLIN_AAC_FAAD2 \
  -Ivendor/welle/src/backend -Ivendor/welle/src/input -Ivendor/welle/src/various \
  -I/usr/include/aarch64-linux-gnu -I/usr/include \
  tools/dab_bench/dab_bench.cpp src/dab/dab_channels.cpp src/dab/dab_receiver.cpp \
  src/sdr_controller.cpp src/audio_output.cpp \
  $B/vendor/welle/libwelle_dab.a -L/usr/lib/aarch64-linux-gnu -lasound -lfftw3f -lfaad -lmpg123 -o out/dab_bench
cp $B/zerosdr out/
for t in $B/*_test; do cp $t out/; done
ls -la out
