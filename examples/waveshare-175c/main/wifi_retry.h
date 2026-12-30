#pragma once
#include <stdint.h>

/* Call with a monotonic clock. Reset on success or any profile edit. */
#define WIFI_RETRY_MAX_PROFILES 8
#define WIFI_RETRY_MIN_GAP_MS 1000

typedef struct {
    int started, round_start, next_index, attempts, rounds_done;
    int64_t next_allowed_ms;
} wifi_retry_t;

static inline void wifi_retry_reset(wifi_retry_t *r) {
    if (r) *r = (wifi_retry_t){0};
}

static inline int64_t wifi_retry_round_gap_ms(int rounds_done) {
    const int gaps[] = {5000, 10000, 20000, 30000};
    return gaps[rounds_done <= 0 ? 0 : rounds_done >= 3 ? 3 : rounds_done];
}

static inline int wifi_retry_next(wifi_retry_t *r, int count, int preferred, int64_t now_ms) {
    if (!r || count < 1 || count > WIFI_RETRY_MAX_PROFILES || now_ms < r->next_allowed_ms)
        return -1;
    if (!r->started || r->round_start >= count || r->next_index >= count) {
        r->started = 1;
        r->round_start = preferred >= 0 && preferred < count ? preferred : 0;
        r->next_index = r->round_start;
        r->attempts = 0;
    }
    int index = r->next_index;
    r->next_index = (index + 1) % count;
    if (++r->attempts >= count) {
        r->attempts = 0;
        r->next_index = r->round_start;
        r->next_allowed_ms = now_ms + wifi_retry_round_gap_ms(r->rounds_done);
        if (r->rounds_done < 3) ++r->rounds_done;
    } else {
        r->next_allowed_ms = now_ms + WIFI_RETRY_MIN_GAP_MS;
    }
    return index;
}
