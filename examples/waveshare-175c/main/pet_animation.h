#pragma once

#include <math.h>
#include <stdint.h>
#include <stdbool.h>

// Included by pet_view.h after the frame decoder and LVGL widget globals.
#define PET_VIEW_COLS         8u   /* frames per sheet row                   */
#define PET_VIEW_ROWS         18u   /* sheet rows                            */
#define PET_VIEW_STATES       6u   /* pet states                            */
#define PET_VIEW_PLAY_REPEAT  3u   /* preview repeats before falling to idle*/
#define PET_VIEW_HIDDEN_POLL  100u /* poll period while hidden (ms)         */
#define PET_VIEW_MIN_PERIOD   1u   /* never busy-spin the timer             */

typedef struct {
    uint8_t         frames;    /* frames used by the row (<= 8)            */
    uint16_t        ms;        /* nominal frame duration (ms)              */
    uint16_t        last_ms;   /* duration of the row's last frame (ms)    */
    const uint16_t *durations; /* explicit per-frame durations, or NULL    */
} pet_view_row_t;

/* row 0 idle: 1680, 660, 660, 840, 840, 1920 (last frame is the idle gap) */
static const uint16_t pet_view_idle_durations[6] = { 1680, 660, 660, 840, 840, 1920 };

static const pet_view_row_t pet_view_rows[PET_VIEW_ROWS] = {
    { 6,  660, 1920, pet_view_idle_durations }, /* 0 idle    */
    { 8,  120,  220, NULL },                  /* 1 right   */
    { 8,  120,  220, NULL },                  /* 2 left    */
    { 4,  140,  280, NULL },                  /* 3 talk    */
    { 5,  140,  280, NULL },                  /* 4 jump    */
    { 8,  140,  240, NULL },                  /* 5 failed  */
    { 6,  150,  260, NULL },                  /* 6 hear    */
    { 6,  120,  220, NULL },                  /* 7 connect */
    { 6,  150,  280, NULL },                  /* 8 think   */
    {8,150,200,NULL},{8,150,200,NULL},
    {8,130,340,NULL},{8,250,500,NULL},{8,570,920,NULL},
    {8,130,350,NULL},{8,130,330,NULL},{6,140,300,NULL},{1,2900,2900,NULL},
};

/* state -> row: idle, speaking, listening, thinking, failed, reconnecting */
static const uint8_t pet_view_state_rows[PET_VIEW_STATES] = { 0, 3, 6, 8, 5, 7 };

/* running animation */
static bool pet_view_looking;
static uint8_t  pet_view_anim_row;     /* row being animated                 */
static uint8_t  pet_view_anim_col;     /* column inside that row             */
static uint8_t  pet_view_anim_rep;     /* completed repeats of the row       */
static bool     pet_view_anim_loop;    /* repeat the row forever             */
static uint32_t pet_view_anim_due;     /* ideal tick of the next callback    */

/* dwell time of one frame of a row */
static inline uint16_t pet_view_frame_duration(uint8_t row, uint8_t col)
{
    const pet_view_row_t *r = &pet_view_rows[row];

    if (r->durations != NULL) {
        return r->durations[col];
    }
    if ((uint8_t)(col + 1u) >= r->frames) {
        return r->last_ms;
    }
    return r->ms;
}

/* re-arm the timer so that the next callback lands on the ideal tick */
static inline void pet_view_arm(uint32_t due, uint32_t now)
{
    lv_timer_t *t = pet_view_timer;
    if (t == NULL) {
        return;
    }

    uint32_t period = ((int32_t)(due - now) > 0) ? (due - now) : 0u;
    if (period < PET_VIEW_MIN_PERIOD) {
        period = PET_VIEW_MIN_PERIOD;
    }
    lv_timer_set_period(t, period);
    lv_timer_reset(t);
}

/* show one frame and schedule the end of its slot */
static unsigned power_frame;
static inline void pet_view_present(uint8_t row, uint8_t col, uint32_t slot)
{
    pet_view_frame = row==17?134+power_frame:(int)row * (int)PET_VIEW_COLS + (int)col;

    pet_view_show_frame();
    uint32_t t1 = lv_tick_get();

    /* The slot of this frame ends at slot + dwell. The decode time spent
     * in pet_view_show_frame is absorbed by the period below, so the frame
     * cadence does not drift and the next frame lands on time. */
    uint32_t due = slot + pet_view_frame_duration(row, col);
    pet_view_anim_due = due;

    pet_view_arm(due, t1);
}

/* start a row from its first frame */
static inline void pet_view_start_row(uint8_t row, bool loop)
{
    pet_view_looking = false;
    if (pet_view_timer) lv_timer_resume(pet_view_timer);
    pet_view_anim_row     = row;
    pet_view_anim_col     = 0u;
    pet_view_anim_rep     = 0u;
    pet_view_anim_loop    = loop;
    pet_view_anim_due     = 0u;

    pet_view_present(pet_view_anim_row, 0u, lv_tick_get());
}

static inline void pet_view_timer_cb(lv_timer_t *timer)
{
    (void)timer;

    lv_timer_t *t = (timer != NULL) ? timer : pet_view_timer;
    if (t == NULL) {
        return;
    }

    /* paused while the widget is hidden: keep the frame, keep polling */
    if (pet_view_img != NULL) {
        lv_obj_t *parent = lv_obj_get_parent(pet_view_img);
        if ((parent != NULL) && lv_obj_is_hidden(parent)) {
            pet_view_anim_due = 0;
            lv_timer_set_period(t, PET_VIEW_HIDDEN_POLL);
            lv_timer_reset(t);
            return;
        }
    }

    uint8_t row = pet_view_anim_row;
    const pet_view_row_t *r = &pet_view_rows[row];
    uint8_t col = (uint8_t)(pet_view_anim_col + 1u);
    uint8_t rep = pet_view_anim_rep;
    bool    finished = false;

    if (col >= r->frames) {
        col = 0u;
        rep = (uint8_t)(rep + 1u);
        if (!pet_view_anim_loop && rep >= (flight_size ? 1u : PET_VIEW_PLAY_REPEAT)) {
            finished = true;   /* preview done -> idle */
        }
    }

    uint32_t slot = pet_view_anim_due;
    if (slot == 0u) {
        slot = lv_tick_get();
    }

    if (finished) {
        pet_view_anim_row     = pet_view_state_rows[0];
        pet_view_anim_col     = 0u;
        pet_view_anim_rep     = 0u;
        pet_view_anim_loop    = true;


        row = pet_view_anim_row;
        col = 0u;
        rep = 0u;
        slot = lv_tick_get();
    } else {
        pet_view_anim_col = col;
        pet_view_anim_rep = rep;
    }

    /* stay on the ideal grid; resync instead of bursting when we overran */
    uint32_t now = lv_tick_get();
    if ((int32_t)(now - slot) >= pet_view_frame_duration(row, col)) {
        slot = now;
    }

    pet_view_present(row, col, slot);
}

/* Select the pet state. Returns the state in effect.
 * A state is a level, not a trigger: the state animation runs until a
 * different state is selected, and re-selecting the current state is
 * ignored (no restart). */
static inline unsigned pet_view_state(unsigned state)
{
    if (state >= PET_VIEW_STATES) {
        return pet_view_st;                          /* unknown state: ignore */
    }
    if (state == pet_view_st) {
        return pet_view_st;                          /* repeated state: ignore */
    }

    pet_view_st = state;
    pet_view_start_row(pet_view_state_rows[state], state != 4u);
    return pet_view_st;
}

/* Preview a single row. Returns the row being animated.
 * With loop == false the row repeats 3 times and then falls back to the
 * idle animation; with loop == true the row repeats indefinitely. */
static inline unsigned pet_view_play(unsigned row, bool loop)
{
    if (row >= PET_VIEW_ROWS || (row>=11 && !extra_active())) {
        return pet_view_anim_row;                   /* unknown row: ignore */
    }

    pet_view_start_row((uint8_t)row, loop);
    return pet_view_anim_row;
}

static inline void pet_view_look(int x, int y)
{
    if (!pet_view_timer) return;
    lv_timer_pause(pet_view_timer);
    pet_view_looking = true;
    // Neutral gaze in column six; 16 clockwise headings starting at noon.
    int sector = (int)lroundf(atan2f((float)x, (float)-y) * (8.0f / 3.14159265f));
    pet_view_frame = x*x + y*y < 144 ? 6u : 72u + ((sector + 16) % 16);
    pet_view_show_frame();
}

static inline void pet_view_end_look(void)
{
    if (pet_view_looking) pet_view_start_row(0, true);
}
