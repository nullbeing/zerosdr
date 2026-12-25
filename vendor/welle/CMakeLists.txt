find_path(FFTW_INCLUDE_DIR fftw3.h)
find_path(FAAD_INCLUDE_DIR neaacdec.h)
find_path(MPG123_INCLUDE_DIR mpg123.h)
find_library(FFTW_LIBRARY fftw3f)
find_library(FAAD_LIBRARY faad)
find_library(MPG123_LIBRARY mpg123)
if(NOT FFTW_INCLUDE_DIR OR NOT FAAD_INCLUDE_DIR OR NOT MPG123_INCLUDE_DIR OR
   NOT FFTW_LIBRARY OR NOT FAAD_LIBRARY OR NOT MPG123_LIBRARY)
    message(FATAL_ERROR "DAB/DAB+ requires libfftw3-dev, libfaad-dev and libmpg123-dev")
endif()

add_library(welle_dab STATIC
    src/backend/charsets.cpp
    src/backend/coarse-frequency.cpp
    src/backend/dab-audio.cpp
    src/backend/dab-constants.cpp
    src/backend/dab_decoder.cpp
    src/backend/dabplus_decoder.cpp
    src/backend/decoder_adapter.cpp
    src/backend/eep-protection.cpp
    src/backend/ensemble_wait.cpp
    src/backend/fib-processor.cpp
    src/backend/fic-handler.cpp
    src/backend/freq-interleaver.cpp
    src/backend/frequency-shifter.cpp
    src/backend/mot-carousel.cpp
    src/backend/mot_manager.cpp
    src/backend/mp2_scf_crc.cpp
    src/backend/msc-handler.cpp
    src/backend/ofdm-decoder.cpp
    src/backend/ofdm-processor.cpp
    src/backend/packet-decoder.cpp
    src/backend/pad_decoder.cpp
    src/backend/phasereference.cpp
    src/backend/phasetable.cpp
    src/backend/protTables.cpp
    src/backend/radio-receiver.cpp
    src/backend/spi-decoder.cpp
    src/backend/tii-decoder.cpp
    src/backend/tools.cpp
    src/backend/uep-protection.cpp
    src/backend/viterbi.cpp
    src/libs/fec/decode_rs_char.c
    src/libs/fec/encode_rs_char.c
    src/libs/fec/init_rs_char.c
    src/various/fft.cpp
    src/various/profiling.cpp
)
target_compile_definitions(welle_dab PUBLIC DABLIN_AAC_FAAD2)
# The DSP code is dominated by std::complex<float> multiplies. Without
# -fcx-limited-range every one of them calls libgcc's NaN-checking __mulsc3.
# Samples are bounded 8-bit IQ, so the plain formula is exact enough.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(welle_dab PRIVATE -O3 -fcx-limited-range)
endif()
target_include_directories(welle_dab SYSTEM PUBLIC src/backend src/input src/various
    "${FFTW_INCLUDE_DIR}" "${FAAD_INCLUDE_DIR}" "${MPG123_INCLUDE_DIR}")
target_include_directories(welle_dab PRIVATE src src/libs/fec)
target_link_libraries(welle_dab PRIVATE
    "${FFTW_LIBRARY}" "${FAAD_LIBRARY}" "${MPG123_LIBRARY}" Threads::Threads)
