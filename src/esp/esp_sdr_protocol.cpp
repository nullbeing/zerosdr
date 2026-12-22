#include "esp/esp_sdr_protocol.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace espsdr {
namespace {

constexpr size_t kHeaderSize = 28;
constexpr size_t kCrcSize = 4;
constexpr size_t kTagSize = 8;  // strlen("SPECEND ")
constexpr size_t kMaxEndLine = 256;
// Maps 10*log10(power) of the firmware's normalized FFT to dBFS, for any size.
constexpr float kFullScaleDb = 84.3f;

uint16_t le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

uint32_t crc32(const uint8_t* data, size_t size) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::vector<Profile> parseSpecInfo(const std::string& line) {
    std::vector<Profile> result;
    const size_t brace = line.find('{');
    if (brace == std::string::npos) return result;
    const auto json = nlohmann::json::parse(line.substr(brace), nullptr, false);
    if (!json.is_object()) return result;
    const auto profiles = json.find("profiles");
    if (profiles == json.end() || !profiles->is_array()) return result;
    for (const auto& entry : *profiles) {
        if (!entry.is_array() || entry.size() < 5) continue;
        bool valid = true;
        for (size_t i = 0; i < 5; ++i) {
            valid = valid && entry[i].is_number_unsigned();
        }
        if (!valid) continue;
        Profile p;
        p.rate_hz = entry[0].get<uint32_t>();
        p.rate_code = entry[1].get<unsigned>();
        p.bins = entry[2].get<unsigned>();
        p.stride = entry[3].get<unsigned>();
        p.units_per_frame = entry[4].get<unsigned>();
        if (p.rate_hz && p.bins && p.stride && p.units_per_frame) {
            result.push_back(p);
        }
    }
    return result;
}

std::vector<float> toDbfs(const SpectrumFrame& frame) {
    const size_t n = frame.codes.size();
    std::vector<float> out(n);
    if (n < 8 || frame.step == 0) return out;
    for (size_t j = 0; j < n; ++j) {
        const uint8_t code = frame.codes[(n / 2 + n - j) % n];
        out[j] = static_cast<float>(code) / static_cast<float>(frame.step) -
                 kFullScaleDb;
    }
    const size_t c = n / 2;
    const float bridge = 0.5f * (out[c - 2] + out[c + 2]);
    out[c - 1] = out[c] = out[c + 1] = bridge;
    return out;
}

void StreamDecoder::reset() {
    buffer_.clear();
    ended_ = false;
    end_status_ = 0;
}

void StreamDecoder::feed(const uint8_t* data, size_t size,
                         std::vector<SpectrumFrame>& frames) {
    if (ended_) return;
    buffer_.insert(buffer_.end(), data, data + size);
    parse(frames);
}

void StreamDecoder::skipPartial(std::vector<SpectrumFrame>& frames) {
    if (ended_ || buffer_.empty()) return;
    buffer_.erase(buffer_.begin());
    parse(frames);
}

void StreamDecoder::parse(std::vector<SpectrumFrame>& frames) {
    size_t pos = 0;
    while (!ended_ && buffer_.size() - pos >= kTagSize) {
        const uint8_t* p = buffer_.data() + pos;
        const size_t left = buffer_.size() - pos;

        if (std::memcmp(p, "SPC1", 4) == 0) {
            if (left < kHeaderSize) break;
            const unsigned log2 = p[26];
            const unsigned step = p[27];
            if (log2 < 6 || log2 > 12 || step == 0) {
                ++pos;
                continue;
            }
            const size_t bins = size_t{1} << log2;
            const size_t body = kHeaderSize + bins;
            if (left < body + kCrcSize) break;
            if (crc32(p, body) != le32(p + body)) {
                ++crc_errors_;
                ++pos;
                continue;
            }
            SpectrumFrame frame;
            frame.sequence = le32(p + 4);
            frame.pairs = le32(p + 16);
            frame.ffts = le16(p + 20);
            frame.step = step;
            frame.codes.assign(p + kHeaderSize, p + body);
            frames.push_back(std::move(frame));
            pos += body + kCrcSize;
        } else if (std::memcmp(p, "SPECEND ", kTagSize) == 0) {
            const uint8_t* end = std::find(p, p + left, uint8_t{'\n'});
            if (end == p + left) {
                if (left < kMaxEndLine) break;
                ++pos;
                continue;
            }
            const std::string report(p + kTagSize, end);
            end_status_ = std::atoi(report.c_str());
            ended_ = true;
            pos += static_cast<size_t>(end - p) + 1;
        } else {
            ++pos;
        }
    }
    buffer_.erase(buffer_.begin(),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(pos));
}

}  // namespace espsdr
