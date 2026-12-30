#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

// Caller serializes GAP and touchscreen access. Peer is identity type + address.
typedef struct {
    uint8_t peer[7];
    int64_t expires;
    bool approved;
} repair_t;
static inline void repair_reset(repair_t *r) { *r=(repair_t){0}; }
static inline bool repair_pending(repair_t *r, int64_t now) {
    return now < r->expires && !r->approved;
}
static inline bool repair_confirm(repair_t *r, int64_t now) {
    if (!repair_pending(r,now)) return false;
    r->approved=true;
    r->expires=now+60000000LL;
    return true;
}
static inline bool repair_request(repair_t *r, const uint8_t peer[7], int64_t now) {
    if (now>=r->expires) {
        memcpy(r->peer,peer,7);
        r->approved=false;
        r->expires=now+60000000LL;
        return false;
    }
    if (!r->approved || memcmp(r->peer,peer,7)) return false;
    repair_reset(r);
    return true;
}
