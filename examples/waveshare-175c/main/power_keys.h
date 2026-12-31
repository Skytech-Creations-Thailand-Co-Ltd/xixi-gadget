#pragma once

/*
 * power_keys.h -- power / PTT key state machine for the xixi sleep board.
 *
 * Pure C, no dependencies beyond <stdint.h> and <stdbool.h>, so the same
 * header is used by the firmware and by the host unit test.
 *
 * Usage:
 *
 *     power_keys_t keys = {0};
 *     ...
 *     unsigned ev = power_keys_step(&keys, power_down, ptt_down, now_us);
 *     if (ev & KEY_TOGGLE) { ... }
 *
 * The state machine is polled every 30 ms.  A level has to be stable for
 * 30 ms before it is accepted, so a bouncing key cannot produce a spurious
 * event.
 *
 * Upper key (power):
 *   - released in less than 2 s  -> KEY_TOGGLE (reported on release)
 *   - held for 2 s or more       -> KEY_SLEEP  (reported on release)
 *
 * Lower key (PTT):
 *   - double tap -> settings, third press held 3 s -> meeting, hold -> PTT. The lower key never
 *     toggles or sleeps the device, it only reports edges.
 *
 * A key that is already down when the state is initialised -- a hold at boot
 * or at wake -- is ignored until it has been released, so a held key can
 * never toggle or sleep the device on its own.
 *
 * A power action is suppressed when the PTT key is used while the power key
 * is held, so talking to the device can never toggle or sleep it.
 *
 * power_keys_step() returns the OR of the KEY_* bits below.
 */

#include <stdbool.h>
#include <stdint.h>

/* Events reported by power_keys_step(). */
#define KEY_CARE (1u << 6)
#define KEY_MEETING (1u << 5)
#define KEY_SETTINGS (1u << 4)
#define KEY_TOGGLE   (1u << 0) /* power released in less than 2 s   */
#define KEY_SLEEP    (1u << 1) /* power released after 2 s or more  */
#define KEY_PTT_DOWN (1u << 2) /* PTT pressed                      */
#define KEY_PTT_UP   (1u << 3) /* PTT released                     */

/* A level has to be stable this long before it is accepted. */
#define POWER_KEYS_DEBOUNCE_US   30000LL
/* A power press held at least this long puts the device to sleep. */
#define POWER_KEYS_SLEEP_HOLD_US 2000000LL
#define MEETING_HOLD_US 3000000LL
#define TAP_WINDOW_US 420000LL
#define PTT_HOLD_US 330000LL

/*
 * All zero is a valid, freshly initialised state:
 *
 *     power_keys_t keys = {0};
 *
 * The zero state means "nothing sampled yet": the first accepted level of a
 * key is only the baseline, it is not reported as an event.
 */
typedef struct {
    /* upper key: raw sampling and debounce */
    bool    power_raw;       /* last sampled level                   */
    bool    power_have_raw;  /* a level has been sampled yet          */
    bool    power_stable;    /* accepted level, true = pressed       */
    bool    power_have_level;/* an accepted level exists yet         */
    int64_t power_change_us; /* when the sampled level last changed  */
    /* upper key: behaviour */
    bool    power_armed;     /* a released level was seen: presses count */
    bool    power_counted;   /* a counted press is in progress        */
    int64_t power_down_us;   /* when the counted press started        */
    /* lower key: raw sampling and debounce */
    bool    ptt_raw;
    bool    ptt_have_raw;
    bool    ptt_stable;      /* accepted level, true = pressed       */
    bool    ptt_have_level;
    int64_t ptt_change_us;
    /* lower key: behaviour */
    bool    ptt_armed;       /* a released level was seen: presses count */
    int64_t press_at, tap_until;
    bool pressed, second, third, consumed;
    int64_t double_until;
    bool    ptt_down;        /* a KEY_PTT_DOWN has been reported      */
    /* both keys */
    bool    ptt_overlap;     /* PTT used while a counted power press was held */
} power_keys_t;

/*
 * Debounce one key.  Returns true when the accepted level changed, i.e. when
 * the caller has to look at *stable.  A level is accepted once it has been
 * sampled continuously for POWER_KEYS_DEBOUNCE_US.
 */
static inline bool power_keys_debounce(bool *raw, bool *have_raw, bool *stable,
                                       bool *have_level, int64_t *change_us,
                                       bool level, int64_t now_us)
{
    if (!*have_raw) {
        *raw = level;
        *have_raw = true;
        *change_us = now_us;
        return false;
    }
    if (level != *raw) {
        *raw = level;
        *change_us = now_us;
        return false; /* change seen, not accepted yet */
    }
    if (now_us - *change_us < POWER_KEYS_DEBOUNCE_US) {
        return false; /* not stable long enough yet */
    }
    if (*have_level && *stable == *raw) {
        return false; /* nothing changed */
    }
    *stable = *raw;
    *have_level = true;
    return true;
}

/*
 * Advance the key state machine by one poll.  power and ptt are the current
 * logical levels of the two keys, now_us is a monotonic microsecond stamp.
 * Returns the OR of the KEY_* bits that became true during this poll.
 */
static inline unsigned power_keys_step(power_keys_t *k, bool power, bool ptt,
                                        int64_t now_us)
{
    unsigned events = 0u;

    if(k->tap_until && now_us>k->tap_until &&
       !(ptt && k->ptt_raw && k->ptt_change_us<=k->tap_until)){
        k->tap_until=0;
        if(!power && !k->power_stable)events|=KEY_CARE;
    }
    // Leave a short window after the second release for a third press.
    if (k->double_until && now_us > k->double_until &&
        !(ptt && k->ptt_raw && k->ptt_change_us <= k->double_until)) {
        k->double_until=0;
        events |= KEY_SETTINGS;
    }
    /* The lower key is evaluated first: a PTT event that matures in the same
     * poll as a power release still overlaps the power press and suppresses
     * the power action. */
    if (power_keys_debounce(&k->ptt_raw, &k->ptt_have_raw, &k->ptt_stable,
                            &k->ptt_have_level, &k->ptt_change_us, ptt, now_us)) {
        if (k->ptt_stable) {
            /* pressed */
            if (k->ptt_armed) {
                k->pressed = true;
                k->press_at = now_us;
                k->third = k->double_until && k->ptt_change_us <= k->double_until;
                // Include the stable debounce interval in the advertised hold.
                if (k->third) k->press_at=k->ptt_change_us;
                k->double_until=0;
                k->consumed=false;
                k->second = k->tap_until && k->ptt_change_us <= k->tap_until;
                k->tap_until = 0;
            }
            if (k->power_counted) {
                k->ptt_overlap = true;
            }
        } else {
            /* released */
            if (k->ptt_down) {
                events |= KEY_PTT_UP;
                k->ptt_down = false;
            }
            else if (k->pressed && !k->third && !k->power_stable) {
                if (k->second) k->double_until = now_us + TAP_WINDOW_US;
                else k->tap_until = now_us + TAP_WINDOW_US;
            }
            k->pressed = false;
            k->ptt_armed = true;
        }
    }

    if (k->pressed && k->third) {
        if (power || k->power_stable) k->consumed=true;
        if (!k->consumed && ptt && now_us-k->press_at >= MEETING_HOLD_US) {
            k->consumed=true;
            events |= KEY_MEETING;
        }
    } else if (k->pressed && !k->ptt_down && ptt && now_us - k->press_at >= PTT_HOLD_US) {
        k->ptt_down = true;
        events |= KEY_PTT_DOWN;
    }

    /* The upper key turns into an action on release: a short press toggles,
     * a press of 2 s or more sleeps. */
    if (power_keys_debounce(&k->power_raw, &k->power_have_raw, &k->power_stable,
                            &k->power_have_level, &k->power_change_us, power,
                            now_us)) {
        if (k->power_stable) {
            /* pressed */
            if (k->power_armed) {
                k->power_counted = true;
                k->power_down_us = now_us;
                k->ptt_overlap = k->ptt_stable; /* PTT already held */
            } else {
                /* held at boot or wake: ignored until it is released */
                k->power_counted = false;
                k->ptt_overlap = false;
            }
        } else {
            /* released */
            if (k->power_counted && !k->ptt_overlap) {
                int64_t held_us = now_us - k->power_down_us;
                events |= (held_us >= POWER_KEYS_SLEEP_HOLD_US) ? KEY_SLEEP
                                                                 : KEY_TOGGLE;
            }
            k->power_counted = false;
            k->ptt_overlap = false;
            k->power_armed = true; /* released: later presses count */
        }
    }

    return events;
}

static inline unsigned meeting_countdown(const power_keys_t *k, int64_t now_us)
{
    if (!k->pressed || !k->third || k->consumed) return 0;
    int64_t left=MEETING_HOLD_US-(now_us-k->press_at);
    return left>0 ? (unsigned)((left+999999)/1000000) : 0;
}
