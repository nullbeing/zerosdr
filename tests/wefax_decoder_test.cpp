#include "wefax/wefax_decoder.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFs = 48000.0;
constexpr int kWidth = 1810;   // IOC 576
constexpr int kImageLines = 30;

struct FaxSignal {
    std::vector<int16_t> samples;
    std::vector<uint8_t> pattern;  // kWidth * kImageLines

    void addTone(double hz, double seconds, double amplitude = 0.35) {
        const size_t count = static_cast<size_t>(kFs * seconds);
        for (size_t i = 0; i < count; ++i) {
            phase_ += 2.0 * kPi * hz / kFs;
            samples.push_back(static_cast<int16_t>(
                std::lround(amplitude * 32767.0 * std::cos(phase_))));
        }
    }

    void addLine(bool white_pulse) {
        const size_t count = static_cast<size_t>(kFs * 0.5);
        const size_t pulse = count * 25 / 1000;  // 2.5 %
        for (size_t i = 0; i < count; ++i) {
            const bool white = white_pulse && i < pulse;
            const double hz = white ? 2300.0 : 1500.0;
            phase_ += 2.0 * kPi * hz / kFs;
            samples.push_back(static_cast<int16_t>(
                std::lround(0.35 * 32767.0 * std::cos(phase_))));
        }
    }

    // Diagonal stripes, so a line or column offset is easy to detect.
    void addImage() {
        const size_t count = static_cast<size_t>(kFs * 0.5);
        pattern.assign(static_cast<size_t>(kWidth) * kImageLines, 0);
        for (int y = 0; y < kImageLines; ++y) {
            for (size_t i = 0; i < count; ++i) {
                const int x = static_cast<int>(i * kWidth / count);
                const bool white = (((x + y * 30) / 60) % 2) == 0;
                pattern[static_cast<size_t>(y) * kWidth + x] = white ? 255 : 0;
                const double hz = white ? 2300.0 : 1500.0;
                phase_ += 2.0 * kPi * hz / kFs;
                samples.push_back(static_cast<int16_t>(
                    std::lround(0.35 * 32767.0 * std::cos(phase_))));
            }
        }
    }

    void addSolid(double hz, double seconds) {
        const size_t count = static_cast<size_t>(kFs * seconds);
        for (size_t i = 0; i < count; ++i) {
            phase_ += 2.0 * kPi * hz / kFs;
            samples.push_back(static_cast<int16_t>(
                std::lround(0.35 * 32767.0 * std::cos(phase_))));
        }
    }

    double phase_ = 0.0;
};

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

}  // namespace

int main() {
    FaxSignal signal;
    signal.addTone(300.0, 5.0);          // APT start
    for (int i = 0; i < 20; ++i) {       // phasing lines
        signal.addLine(true);
    }
    signal.addSolid(2300.0, 0.5);        // end-of-phasing white line
    signal.addImage();
    signal.addTone(450.0, 3.0);          // APT stop

    wefax::Decoder decoder;
    wefax::Config config;
    check(decoder.init(config), "init");

    // Feed in 20 ms chunks like the audio thread.
    const size_t chunk = 960;
    for (size_t offset = 0; offset < signal.samples.size(); offset += chunk) {
        const size_t count =
            std::min(chunk, signal.samples.size() - offset);
        decoder.process(signal.samples.data() + offset, count);
    }

    check(decoder.width() == kWidth, "width");
    check(decoder.height() >= kImageLines - 3 &&
              decoder.height() <= kImageLines + 3,
          "image line count");
    check(decoder.hasImage(), "has image");
    std::printf("state=%s lines=%d video=%.2f start=%.2f stop=%.2f\n",
                decoder.stateName(), decoder.height(), decoder.video(),
                decoder.startTone(), decoder.stopTone());

    // Compare the decoded picture with the transmitted pattern, allowing the
    // line phase to slip by a row or two.
    const uint8_t* pixels = decoder.pixels();
    const int rows = std::min(decoder.height(), kImageLines);
    int best_match = 0;
    for (int shift = 0; shift <= 2 && rows - shift > 4; ++shift) {
        int match = 0;
        int total = 0;
        for (int y = shift; y < rows; ++y) {
            const size_t row = static_cast<size_t>(y - shift) * kWidth;
            for (int x = 20; x < kWidth - 20; x += 20) {
                const bool expected =
                    signal.pattern[row + static_cast<size_t>(x)] > 128;
                const bool got =
                    pixels[static_cast<size_t>(y) * kWidth +
                           static_cast<size_t>(x)] > 128;
                if (expected == got) ++match;
                ++total;
            }
        }
        if (total > 0) best_match = std::max(best_match, match * 100 / total);
    }
    std::printf("best pixel match %d%%\n", best_match);
    check(best_match > 85, "decoded image matches the pattern");

    if (failures != 0) {
        std::printf("wefax_decoder_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("wefax_decoder_test: ok\n");
    return 0;
}
