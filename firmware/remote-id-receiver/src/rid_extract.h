// Finds Open Drone ID data (ASTM F3411 / EN 4709-002) in received frames.
// Plain C without ESP-IDF, so the ZeroSDR host tests can use it too.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One 25-byte message, or a pack: 3 bytes plus up to nine messages.
#define RID_MESSAGE_SIZE 25
#define RID_MAX_PAYLOAD (3 + 9 * RID_MESSAGE_SIZE)

// 802.11 management frame without FCS. Returns 'W' (beacon or probe
// response) or 'N' (NAN action frame) and points *payload at the message or
// pack; 0 when the frame carries no Remote ID.
char rid_from_wifi(const uint8_t *frame, size_t size, const uint8_t **payload, size_t *payload_size);

// Bluetooth LE legacy advertising data. Returns 'B' or 0.
char rid_from_ble(const uint8_t *data, size_t size, const uint8_t **payload, size_t *payload_size);

#ifdef __cplusplus
}
#endif
