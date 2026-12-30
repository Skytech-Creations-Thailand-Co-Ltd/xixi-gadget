// cc -std=c11 -Wall -Werror tests/power_keys_test.c -o /tmp/power-keys && /tmp/power-keys
#include "../main/power_keys.h"
#include <assert.h>

static power_keys_t keys;
static int64_t now;

static unsigned sample(bool power, bool function, int polls)
{
    unsigned events = 0;
    while (polls--) {
        unsigned edge = power_keys_step(&keys, power, function, now);
        assert(!(events & edge));
        events |= edge;
        now += 30000;
    }
    return events;
}

int main(void)
{
    // Holding power through wake must never trigger sleep again on release.
    assert(!sample(true, false, 90));
    assert(!sample(false, false, 5));
    assert(!sample(true, false, 1));
    assert(!sample(false, false, 4));
    assert(!sample(true, false, 6));
    assert(sample(false, false, 3) == KEY_TOGGLE);
    assert(!sample(true, false, 67));
    assert(sample(false, false, 3) == KEY_SLEEP);
    // Long PTT holds and overlapping presses cannot invoke a power action.
    assert(sample(false, true, 104) == KEY_PTT_DOWN);
    assert(sample(false, false, 3) == KEY_PTT_UP);
    assert(!sample(true, false, 4));
    assert(sample(true, true, 80) == KEY_PTT_DOWN);
    assert(sample(false, false, 3) == KEY_PTT_UP);
    // Two taps wait for the third press, and never record.
    assert(!sample(false, true, 4));
    assert(!sample(false, false, 4));
    assert(!sample(false, true, 4));
    assert(!sample(false, false, 4));
    assert(sample(false, false, 14) == KEY_SETTINGS);
    for (int full=0;full<2;full++) {
        for (int i=0;i<2;i++) {
            assert(!sample(false,true,4));
            assert(!sample(false,false,4));
        }
        assert(!sample(false,true,168)); // 4.98 s after debounce
        if (full) {
            assert(sample(false,true,1)==KEY_MEETING);
            assert(!sample(false,true,80));
        }
        assert(!sample(false,false,20));
    }
    // A single tap expires. Holding the next press is ordinary PTT.
    assert(!sample(false, true, 3));
    assert(!sample(false, false, 15));
    assert(!sample(false, true, 3));
    assert(!sample(false, false, 4));
    assert(sample(false, true, 10) == KEY_PTT_DOWN);
    assert(sample(false, false, 4) == KEY_PTT_UP);
    keys = (power_keys_t){0};
    assert(!sample(false, true, 30));
    assert(!sample(false, false, 4));
    return 0;
}
