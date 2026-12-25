#ifndef ESP_SDR_PROTOCOL_H
#define ESP_SDR_PROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Wire format of the ESP-SDR firmware (https://github.com/ESPARGOS/esp-sdr),
// on-chip spectrum mode. No I/O here, so it can be tested offline.
namespace espsdr {

// One entry of the SPECINFO? reply.
struct Profile {
    uint32_t rate_hz = 0;
    unsigned rate_code = 0;
    unsigned bins = 0;
    unsigned stride = 1;
    unsigned units_per_frame = 1;
};

struct SpectrumFrame {
    uint32_t sequence = 0;
    uint32_t pairs = 0;   // IQ samples spanned by the frame
    unsigned ffts = 0;    // FFTs merged into the frame
    unsigned step = 2;    // power codes per dB
    std::vector<uint8_t> codes;  // natural FFT order, as sent
};

uint32_t crc32(const uint8_t* data, size_t size);

// Returns an empty list when the reply is malformed.
std::vector<Profile> parseSpecInfo(const std::string& line);

// Power codes -> dBFS, ordered from the lowest to the highest frequency. The
// firmware sends (I, -Q), so its spectrum is mirrored; this undoes that. The
// three bins around the LO are bridged from their neighbours.
std::vector<float> toDbfs(const SpectrumFrame& frame);

// Incremental decoder for the binary stream that follows a SPEC reply.
class StreamDecoder {
public:
    void reset();
    // Appends complete frames to `frames`. Stops at the SPECEND report.
    void feed(const uint8_t* data, size_t size,
              std::vector<SpectrumFrame>& frames);
    // The sender went quiet: give up on a truncated frame and look for the
    // next record in the bytes already received.
    void skipPartial(std::vector<SpectrumFrame>& frames);

    bool ended() const { return ended_; }
    // First field of the SPECEND report; 0 is a normal stop.
    int endStatus() const { return end_status_; }
    uint64_t crcErrors() const { return crc_errors_; }

private:
    void parse(std::vector<SpectrumFrame>& frames);

    std::vector<uint8_t> buffer_;
    bool ended_ = false;
    int end_status_ = 0;
    uint64_t crc_errors_ = 0;
};

}  // namespace espsdr

#endif  // ESP_SDR_PROTOCOL_H
