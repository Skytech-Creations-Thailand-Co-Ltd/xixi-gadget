#ifndef OG_PROTOCOL_H
#define OG_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OG_PROTOCOL_VERSION 1u
#define OG_FRAME_HEADER_SIZE 12u
#define OG_FRAME_MAX_PAYLOAD 4096u

typedef enum {
    OG_FRAME_HELLO = 1,
    OG_FRAME_AUTH_CHALLENGE = 2,
    OG_FRAME_AUTH_RESPONSE = 3,
    OG_FRAME_READY = 4,
    OG_FRAME_PTT_DOWN = 16,
    OG_FRAME_AUDIO_INPUT = 17,
    OG_FRAME_PTT_UP = 18,
    OG_FRAME_TRANSCRIPT_PARTIAL = 19,
    OG_FRAME_TRANSCRIPT_FINAL = 20,
    OG_FRAME_TURN_BEGIN = 21,
    OG_FRAME_TEXT_DELTA = 22,
    OG_FRAME_AUDIO_OUTPUT = 23,
    OG_FRAME_TURN_END = 24,
    OG_FRAME_CANCEL = 25,
    OG_FRAME_STATUS = 32,
    OG_FRAME_PING = 33,
    OG_FRAME_PONG = 34,
} og_frame_kind_t;

typedef struct {
    uint8_t version;
    uint8_t kind;
    uint16_t flags;
    uint32_t sequence;
    uint16_t payload_length;
    const uint8_t *payload;
} og_frame_view_t;

/* Decode a network-order frame header and validate the complete buffer. */
int og_frame_decode(const uint8_t *buffer, size_t buffer_length,
                    og_frame_view_t *frame);

/* Encode one header. Payload bytes are appended by the caller. */
int og_frame_encode_header(uint8_t *buffer, size_t buffer_capacity,
                           uint8_t kind, uint16_t flags, uint32_t sequence,
                           uint16_t payload_length);

#ifdef __cplusplus
}
#endif

#endif /* OG_PROTOCOL_H */
