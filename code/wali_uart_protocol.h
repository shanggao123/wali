#ifndef WALI_UART_PROTOCOL_H_
#define WALI_UART_PROTOCOL_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Shared by the mainboard and the ESP32-S3-CAM subboard. All multibyte fields
// and the CRC are little-endian. CRC-16/CCITT-FALSE covers header and payload.
#define WALI_FRAME_MAGIC_0 0x57
#define WALI_FRAME_MAGIC_1 0x4c
#define WALI_FRAME_VERSION 1
#define WALI_FRAME_HEADER_SIZE 8
#define WALI_FRAME_MAX_PAYLOAD 16
#define WALI_FRAME_MAX_SIZE (WALI_FRAME_HEADER_SIZE + WALI_FRAME_MAX_PAYLOAD + 2)

enum {
    WALI_MSG_HEARTBEAT = 1,
    WALI_MSG_HEARTBEAT_ACK = 2,
    WALI_MSG_EYE_SET = 3,
    WALI_MSG_ACK = 4,
    WALI_MSG_NET_STATUS = 5,
};

// Optional message after the unchanged heartbeat ACK: session LE32, mode U8,
// then four IPv4 octets in dotted-address order. Old peers ignore this type.
enum { WALI_NET_OFFLINE = 0, WALI_NET_STA = 1, WALI_NET_AP = 2 };
#define WALI_NET_STATUS_SIZE 9
static inline int wali_net_status_valid(const uint8_t* payload, uint16_t length) {
    if (!payload || length != WALI_NET_STATUS_SIZE || payload[4] > WALI_NET_AP)
        return 0;
    if (payload[4] == WALI_NET_OFFLINE)
        return (payload[5] | payload[6] | payload[7] | payload[8]) == 0;
    return payload[5] != 0 && payload[5] < 224;
}

enum {
    WALI_ACK_OK = 0,
    WALI_ACK_BAD_REQUEST = 1,
};

typedef struct {
    uint8_t type;
    uint16_t seq;
    uint16_t length;
    uint8_t payload[WALI_FRAME_MAX_PAYLOAD];
} wali_frame_t;

typedef struct {
    uint8_t bytes[WALI_FRAME_MAX_SIZE];
    uint8_t count;
} wali_parser_t;

static inline void wali_put_u16(uint8_t* dst, uint16_t value) {
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static inline uint16_t wali_get_u16(const uint8_t* src) {
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8);
}

static inline void wali_put_u32(uint8_t* dst, uint32_t value) {
    wali_put_u16(dst, (uint16_t)value);
    wali_put_u16(dst + 2, (uint16_t)(value >> 16));
}

static inline uint32_t wali_get_u32(const uint8_t* src) {
    return (uint32_t)wali_get_u16(src) | ((uint32_t)wali_get_u16(src + 2) << 16);
}

static inline uint16_t wali_crc16(const uint8_t* bytes, size_t length) {
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < length; ++i) {
        crc ^= (uint16_t)bytes[i] << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

// Returns encoded byte count, or zero if the frame cannot fit.
static inline size_t wali_encode(uint8_t* dst, size_t capacity, uint8_t type, uint16_t seq,
                                 const uint8_t* payload, uint16_t length) {
    const size_t total = WALI_FRAME_HEADER_SIZE + length + 2;
    if (length > WALI_FRAME_MAX_PAYLOAD || capacity < total || (length != 0 && payload == NULL)) {
        return 0;
    }
    dst[0] = WALI_FRAME_MAGIC_0;
    dst[1] = WALI_FRAME_MAGIC_1;
    dst[2] = WALI_FRAME_VERSION;
    dst[3] = type;
    wali_put_u16(dst + 4, seq);
    wali_put_u16(dst + 6, length);
    if (length != 0) {
        memcpy(dst + WALI_FRAME_HEADER_SIZE, payload, length);
    }
    wali_put_u16(dst + total - 2, wali_crc16(dst, total - 2));
    return total;
}

// Feed one byte. Returns one only for a fully validated frame.
static inline int wali_parser_feed(wali_parser_t* parser, uint8_t byte, wali_frame_t* frame) {
    if (parser->count == WALI_FRAME_MAX_SIZE) {
        parser->count = 0;
    }
    parser->bytes[parser->count++] = byte;
    while (parser->count != 0) {
        if (parser->bytes[0] != WALI_FRAME_MAGIC_0 ||
            (parser->count >= 2 && parser->bytes[1] != WALI_FRAME_MAGIC_1) ||
            (parser->count >= 3 && parser->bytes[2] != WALI_FRAME_VERSION)) {
            memmove(parser->bytes, parser->bytes + 1, --parser->count);
            continue;
        }
        if (parser->count < WALI_FRAME_HEADER_SIZE) {
            return 0;
        }
        const uint16_t length = wali_get_u16(parser->bytes + 6);
        if (length > WALI_FRAME_MAX_PAYLOAD) {
            memmove(parser->bytes, parser->bytes + 1, --parser->count);
            continue;
        }
        const size_t total = WALI_FRAME_HEADER_SIZE + length + 2;
        if (parser->count < total) {
            return 0;
        }
        if (wali_get_u16(parser->bytes + total - 2) != wali_crc16(parser->bytes, total - 2)) {
            memmove(parser->bytes, parser->bytes + 1, --parser->count);
            continue;
        }
        frame->type = parser->bytes[3];
        frame->seq = wali_get_u16(parser->bytes + 4);
        frame->length = length;
        if (length != 0) {
            memcpy(frame->payload, parser->bytes + WALI_FRAME_HEADER_SIZE, length);
        }
        parser->count = 0;
        return 1;
    }
    return 0;
}

#endif  // WALI_UART_PROTOCOL_H_
