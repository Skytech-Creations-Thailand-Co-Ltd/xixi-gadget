#include "og_protocol.h"

#include <string.h>

#define OG_MAGIC_0 ((uint8_t)'O')
#define OG_MAGIC_1 ((uint8_t)'G')

static uint16_t read_u16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_u16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

int og_frame_decode(const uint8_t *buffer, size_t buffer_length,
                    og_frame_view_t *frame) {
    if (buffer == NULL || frame == NULL || buffer_length < OG_FRAME_HEADER_SIZE) {
        return -1;
    }
    if (buffer[0] != OG_MAGIC_0 || buffer[1] != OG_MAGIC_1 ||
        buffer[2] != OG_PROTOCOL_VERSION) {
        return -2;
    }
    const uint16_t payload_length = read_u16(buffer + 10);
    if (payload_length > OG_FRAME_MAX_PAYLOAD ||
        buffer_length != OG_FRAME_HEADER_SIZE + payload_length) {
        return -3;
    }
    frame->version = buffer[2];
    frame->kind = buffer[3];
    frame->flags = read_u16(buffer + 4);
    frame->sequence = read_u32(buffer + 6);
    frame->payload_length = payload_length;
    frame->payload = buffer + OG_FRAME_HEADER_SIZE;
    return 0;
}

int og_frame_encode_header(uint8_t *buffer, size_t buffer_capacity,
                           uint8_t kind, uint16_t flags, uint32_t sequence,
                           uint16_t payload_length) {
    if (buffer == NULL || buffer_capacity < OG_FRAME_HEADER_SIZE || kind == 0 ||
        payload_length > OG_FRAME_MAX_PAYLOAD) {
        return -1;
    }
    buffer[0] = OG_MAGIC_0;
    buffer[1] = OG_MAGIC_1;
    buffer[2] = OG_PROTOCOL_VERSION;
    buffer[3] = kind;
    write_u16(buffer + 4, flags);
    write_u32(buffer + 6, sequence);
    write_u16(buffer + 10, payload_length);
    return 0;
}
