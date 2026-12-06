#include "../wali_uart_protocol.h"

#include <assert.h>
#include <stdio.h>

static int feed(wali_parser_t* parser, wali_frame_t* frame, const uint8_t* bytes, size_t count) {
    int valid = 0;
    for (size_t i = 0; i < count; ++i) {
        valid += wali_parser_feed(parser, bytes[i], frame);
    }
    return valid;
}

int main(void) {
    uint8_t network[WALI_NET_STATUS_SIZE] = {0};
    wali_put_u32(network, 0x89abcdef);
    assert(wali_net_status_valid(network, sizeof(network))); // disconnected, no old IP
    network[4] = WALI_NET_STA;
    assert(!wali_net_status_valid(network, sizeof(network))); // unspecified IP
    network[5] = 192; network[6] = 168; network[7] = 31; network[8] = 216;
    assert(wali_net_status_valid(network, sizeof(network)));
    network[4] = WALI_NET_AP;
    assert(wali_net_status_valid(network, sizeof(network)));
    network[4] = 3;
    assert(!wali_net_status_valid(network, sizeof(network)));
    network[4] = WALI_NET_OFFLINE;
    assert(!wali_net_status_valid(network, sizeof(network))); // disconnect must clear IP
    network[4] = WALI_NET_STA;
    assert(!wali_net_status_valid(network, sizeof(network) - 1));
    assert(!wali_net_status_valid(NULL, sizeof(network)));
    uint8_t network_encoded[WALI_FRAME_MAX_SIZE];
    size_t network_count = wali_encode(network_encoded, sizeof(network_encoded),
        WALI_MSG_NET_STATUS, 0x4321, network, sizeof(network));
    wali_parser_t network_parser = {0};
    wali_frame_t network_frame = {0};
    assert(feed(&network_parser, &network_frame, network_encoded, network_count) == 1);
    assert(network_frame.seq == 0x4321 && network_frame.type == WALI_MSG_NET_STATUS);
    assert(wali_get_u32(network_frame.payload) == 0x89abcdef);
    assert(network_frame.payload[8] == 216 && wali_net_status_valid(network_frame.payload, network_frame.length));
    network_encoded[13] ^= 1;
    assert(feed(&network_parser, &network_frame, network_encoded, network_count) == 0);
    // Legacy heartbeat ACK is still four bytes; the next optional message is independent.
    uint8_t heartbeat[4] = {0};
    wali_put_u32(heartbeat, 0x89abcdef);
    size_t legacy_count = wali_encode(network_encoded, sizeof(network_encoded),
        WALI_MSG_HEARTBEAT_ACK, 0x4321, heartbeat, sizeof(heartbeat));
    assert(feed(&network_parser, &network_frame, network_encoded, legacy_count) == 1);
    assert(network_frame.type == WALI_MSG_HEARTBEAT_ACK && network_frame.length == 4);

    uint8_t payload[] = {7, 0, 0, 0};
    uint8_t encoded[WALI_FRAME_MAX_SIZE];
    size_t count =
        wali_encode(encoded, sizeof(encoded), WALI_MSG_EYE_SET, 0x1234, payload, sizeof(payload));
    assert(count == 14);
    assert(encoded[0] == 'W' && encoded[1] == 'L');
    assert(encoded[4] == 0x34 && encoded[5] == 0x12);
    assert(encoded[6] == 4 && encoded[7] == 0);

    wali_parser_t parser = {0};
    wali_frame_t frame = {0};
    assert(feed(&parser, &frame, encoded, count) == 1);
    assert(frame.type == WALI_MSG_EYE_SET && frame.seq == 0x1234);
    assert(frame.length == 4 && frame.payload[0] == 7);

    encoded[8] ^= 1;
    assert(feed(&parser, &frame, encoded, count) == 0);  // CRC rejection
    encoded[8] ^= 1;
    assert(feed(&parser, &frame, encoded, count) == 1);  // recovery

    encoded[6] = WALI_FRAME_MAX_PAYLOAD + 1;
    assert(feed(&parser, &frame, encoded, count) == 0);  // invalid length
    encoded[6] = 4;
    assert(feed(&parser, &frame, encoded, count) == 1);

    encoded[2] = 2;
    assert(feed(&parser, &frame, encoded, count) == 0);  // version mismatch
    encoded[2] = WALI_FRAME_VERSION;
    assert(feed(&parser, &frame, encoded, count) == 1);

    assert(wali_encode(encoded, sizeof(encoded), WALI_MSG_EYE_SET, 0, payload,
                       WALI_FRAME_MAX_PAYLOAD + 1) == 0);

    uint8_t maximum[WALI_FRAME_MAX_PAYLOAD] = {0};
    count = wali_encode(encoded, sizeof(encoded), WALI_MSG_EYE_SET, 9, maximum, sizeof(maximum));
    assert(count == WALI_FRAME_MAX_SIZE);
    uint8_t noise[] = {0, 'W', 'W', 'L', 0};
    assert(feed(&parser, &frame, noise, sizeof(noise)) == 0);
    assert(feed(&parser, &frame, encoded, count) == 1);
    assert(frame.length == WALI_FRAME_MAX_PAYLOAD);
    puts("wali_uart_protocol: OK");
    return 0;
}
