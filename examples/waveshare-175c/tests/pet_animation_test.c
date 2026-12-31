// Host test: cc pet_animation_test.c -lm -o /tmp/test_pet && /tmp/test_pet
#include <math.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef int lv_obj_t;
typedef int lv_timer_t;
static unsigned pet_view_frame, pet_view_st, now, delay;
static int t, o;
static int *pet_view_timer=&t,*pet_view_img=&o;
#define lv_obj_get_parent(i) (i)
#define lv_obj_is_hidden(i) (*(i))
#define lv_timer_resume(t) ((void)0)
#define lv_timer_pause(t) ((void)0)
#define lv_timer_reset(t) ((void)0)
#define lv_timer_set_period(t,p) (delay=(p))
static unsigned lv_tick_get(void){return now;}
#define pet_view_show_frame() (now+=7)
static unsigned flight_size;
static bool extra_active(void) { return false; }
#include "../main/pet_animation.h"

int main(void)
{
    const unsigned lens[] = {6,8,8,4,5,8,6,6,6};
    const unsigned durations[] = {6600,1060,1060,700,840,1220,1010,820,1030};
    const unsigned idle[] = {1680,660,660,840,840,1920};
    for (unsigned row = 0; row < 9; row++) {
        now = UINT32_MAX - 299;
        unsigned start = now;
        pet_view_play(row, false);
        for (unsigned n = 0; n < 3; n++) {
            for (unsigned j = 0; j < lens[row]; j++) {
                assert(pet_view_frame == 8 * row + j);
                if (!row) assert(delay + 7 == idle[j]);
                now += delay;
                pet_view_timer_cb(&t);
            }
            assert(now - start == durations[row] * (n + 1) + 7);
        }
        assert(pet_view_frame == 0);
    }
    for (unsigned k = 0; k < 16; k++) {
        float a = k * 3.14159265f / 8;
        pet_view_look(lroundf(60 * sinf(a)), -lroundf(60 * cosf(a)));
        assert(pet_view_frame == 72 + k);
    }
    pet_view_look(0, 0);
    assert(pet_view_frame == 6);
    pet_view_end_look();
    assert(!pet_view_frame);
    pet_view_state(5); // Antenna is reserved for reconnecting.
    assert(pet_view_frame == 56);
    pet_view_state(2); // Listening
    assert(pet_view_frame == 48);
    pet_view_state(3); // Thinking and buffering
    assert(pet_view_frame == 64);
    now += delay;
    pet_view_timer_cb(&t);
    pet_view_state(3);
    assert(pet_view_frame == 65);
    o = 1;
    now += 5000;
    pet_view_timer_cb(&t);
    assert(pet_view_frame == 65);
    o = 0;
    now += delay;
    pet_view_timer_cb(&t);
    assert(pet_view_frame == 66 && delay == 143);
    pet_view_state(1);
    assert(pet_view_frame == 24);
    pet_view_state(0);
    assert(pet_view_frame == 0);
    puts("9 tracks x 3, rollover, 17 gaze poses, state and resume OK");
}
