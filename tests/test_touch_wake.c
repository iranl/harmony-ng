#include <assert.h>
#include <stdio.h>
#include "remote/remote_touch_wake.h"
static remote_touch_wake_t gate;
static bool screen, enabled = true, touch = true;
static int wakes;
static bool event(int type, int code, int value) {
    struct input_event ev = { .type = type, .code = code, .value = value };
    bool wake;
    bool swallowed = remote_touch_wake_filter(&gate, &ev, screen, enabled, touch, &wake);
    if (wake) { wakes++; screen = true; }
    return swallowed;
}
static void fresh(void) {
    gate = (remote_touch_wake_t){0}; screen = false; enabled = touch = true; wakes = 0;
}
int main(void) {
    /* Coordinates can arrive before BTN_TOUCH; swallow all frames until release. */
    fresh();
    assert(event(EV_ABS, ABS_X, 100));
    assert(event(EV_ABS, ABS_Y, 150));
    assert(event(EV_KEY, BTN_TOUCH, 1));
    assert(event(EV_ABS, ABS_PRESSURE, 20));
    assert(event(EV_SYN, SYN_REPORT, 0));
    for (int i = 0; i < 10000; i++) {
        assert(event(EV_ABS, ABS_X, i % 240));
        assert(event(EV_SYN, SYN_REPORT, 0));
    }
    assert(wakes == 1);
    /* Capacitive keys remain independent, even during the swallowed touch. */
    assert(!event(EV_KEY, KEY_HOME, 1));
    assert(!event(EV_KEY, KEY_HOME, 0));
    assert(!event(EV_KEY, KEY_FAVORITES, 1));
    assert(!event(EV_KEY, KEY_FAVORITES, 0));
    assert(event(EV_KEY, BTN_TOUCH, 0));
    assert(event(EV_ABS, ABS_PRESSURE, 0));
    assert(event(EV_SYN, SYN_REPORT, 0));
    assert(!gate.swallowing);
    assert(!event(EV_KEY, BTN_TOUCH, 1));
    assert(!event(EV_ABS, ABS_X, 50));
    assert(!event(EV_SYN, SYN_REPORT, 0));
    assert(!event(EV_KEY, BTN_TOUCH, 0));
    /* Pressure-only device and repeated blank/wake cycles. */
    for (int i = 0; i < 100; i++) {
        screen = false;
        assert(event(EV_ABS, ABS_PRESSURE, 10));
        assert(event(EV_SYN, SYN_REPORT, 0));
        assert(event(EV_ABS, ABS_PRESSURE, 0));
        assert(event(EV_SYN, SYN_REPORT, 0));
        assert(!event(EV_ABS, ABS_PRESSURE, 10));
    }
    /* BTN-only and MT reports also finish at SYN_REPORT, not mid-report. */
    fresh(); assert(event(EV_KEY, BTN_TOUCH, 1));
    assert(event(EV_KEY, BTN_TOUCH, 0));
    assert(event(EV_SYN, SYN_REPORT, 0));
    assert(!event(EV_KEY, BTN_TOUCH, 1));
    fresh(); assert(event(EV_ABS, ABS_MT_TRACKING_ID, 4));
    assert(event(EV_ABS, ABS_MT_POSITION_X, 40));
    assert(event(EV_ABS, ABS_MT_TRACKING_ID, -1));
    assert(event(EV_SYN, SYN_REPORT, 0));
    assert(!event(EV_ABS, ABS_MT_TRACKING_ID, 5));
    /* Initial zero pressure before the down event does not end the wake contact. */
    fresh(); assert(event(EV_ABS, ABS_X, 40));
    assert(event(EV_ABS, ABS_PRESSURE, 0));
    assert(event(EV_KEY, BTN_TOUCH, 1));
    assert(event(EV_SYN, SYN_REPORT, 0)); assert(gate.swallowing);
    assert(event(EV_KEY, BTN_TOUCH, 0));
    assert(event(EV_SYN, SYN_REPORT, 0)); assert(!gate.swallowing);
    /* A lost release must not prevent the next contact from waking the screen. */
    fresh(); assert(event(EV_KEY, BTN_TOUCH, 1));
    screen = false;
    assert(event(EV_ABS, ABS_X, 42)); assert(wakes == 2 && screen);
    assert(event(EV_KEY, BTN_TOUCH, 0));
    assert(event(EV_SYN, SYN_REPORT, 0)); assert(!gate.swallowing);
    assert(!event(EV_KEY, BTN_TOUCH, 1));
    /* Option off, touchscreen disabled, and an already-awake screen pass through. */
    fresh(); enabled = false;
    assert(!event(EV_KEY, BTN_TOUCH, 1)); assert(wakes == 0);
    fresh(); touch = false;
    assert(!event(EV_ABS, ABS_X, 30)); assert(wakes == 0);
    fresh(); screen = true;
    assert(!event(EV_KEY, BTN_TOUCH, 1)); assert(wakes == 0);
    /* A capacitive wake must not arm the touchscreen gate. */
    fresh(); assert(!event(EV_KEY, KEY_HOME, 1)); assert(!gate.swallowing);
    /* Incomplete/dropped reports must not release the guard prematurely. */
    fresh(); assert(event(EV_KEY, BTN_TOUCH, 1));
    assert(event(EV_SYN, SYN_DROPPED, 0));
    assert(event(EV_SYN, SYN_REPORT, 0)); assert(gate.swallowing);
    assert(event(EV_KEY, BTN_TOUCH, 0));
    assert(event(EV_SYN, SYN_REPORT, 0)); assert(!gate.swallowing);
    puts("PASS: wake contact, hold/drag, release report, next touch, cap keys, pressure/BTN/MT, repeated wakes, option off and dropped reports");
}
