#include "rid_extract.h"

#include <string.h>

#define MAC_HEADER 24

// Checks a message or message pack and trims trailing bytes.
static int valid_payload(const uint8_t *p, size_t size, size_t *used) {
    if (size < RID_MESSAGE_SIZE) return 0;
    if ((p[0] >> 4) != 0xF) {
        *used = RID_MESSAGE_SIZE;
        return 1;
    }
    size_t count = p[2];
    size_t need = 3 + count * RID_MESSAGE_SIZE;
    if (p[1] != RID_MESSAGE_SIZE || count == 0 || count > 9 || size < need) return 0;
    *used = need;
    return 1;
}

static char from_elements(const uint8_t *p, size_t size, const uint8_t **payload, size_t *payload_size) {
    static const uint8_t oui[4] = {0xFA, 0x0B, 0xBC, 0x0D};
    while (size >= 2) {
        size_t len = p[1];
        if (len + 2 > size) return 0;
        // OUI and type, message counter, then the data.
        if (p[0] == 221 && len > 5 && !memcmp(p + 2, oui, 4) && valid_payload(p + 7, len - 5, payload_size)) {
            *payload = p + 7;
            return 'W';
        }
        p += len + 2;
        size -= len + 2;
    }
    return 0;
}

static char from_nan(const uint8_t *p, size_t size, const uint8_t **payload, size_t *payload_size) {
    // Public action, vendor specific, Wi-Fi Alliance, NAN service discovery.
    static const uint8_t header[6] = {0x04, 0x09, 0x50, 0x6F, 0x9A, 0x13};
    // Hash of "org.opendroneid.remoteid".
    static const uint8_t service[6] = {0x88, 0x69, 0x19, 0x9D, 0x92, 0x09};
    if (size < sizeof(header) || memcmp(p, header, sizeof(header))) return 0;
    p += sizeof(header);
    size -= sizeof(header);
    while (size >= 3) {
        size_t len = p[1] | (size_t)p[2] << 8;
        if (len + 3 > size) return 0;
        // Service descriptor: ID, two instance IDs, control, info length,
        // then the info: message counter and data.
        if (p[0] == 0x03 && len > 11 && !memcmp(p + 3, service, 6)) {
            size_t info = p[12];
            if (info > 1 && info + 10 <= len && valid_payload(p + 14, info - 1, payload_size)) {
                *payload = p + 14;
                return 'N';
            }
        }
        p += len + 3;
        size -= len + 3;
    }
    return 0;
}

char rid_from_wifi(const uint8_t *frame, size_t size, const uint8_t **payload, size_t *payload_size) {
    if (size < MAC_HEADER) return 0;
    const uint8_t *body = frame + MAC_HEADER;
    size -= MAC_HEADER;
    switch (frame[0]) {
    case 0x80: // beacon
    case 0x50: // probe response
        // Timestamp, interval and capabilities precede the elements.
        return size < 12 ? 0 : from_elements(body + 12, size - 12, payload, payload_size);
    case 0xD0: // action
        return from_nan(body, size, payload, payload_size);
    default:
        return 0;
    }
}

char rid_from_ble(const uint8_t *data, size_t size, const uint8_t **payload, size_t *payload_size) {
    while (size >= 2) {
        size_t len = data[0];
        if (len == 0 || len + 1 > size) return 0;
        // Service data, UUID 0xFFFA, application code 0x0D, message counter.
        if (data[1] == 0x16 && len >= 5 + RID_MESSAGE_SIZE && data[2] == 0xFA && data[3] == 0xFF &&
            data[4] == 0x0D && valid_payload(data + 6, len - 5, payload_size)) {
            *payload = data + 6;
            return 'B';
        }
        data += len + 1;
        size -= len + 1;
    }
    return 0;
}
