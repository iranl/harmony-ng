#ifndef REMOTE_CLOCK_TOUCH_H
#define REMOTE_CLOCK_TOUCH_H
#include "remote_touch_wake.h"

/* Position reports and orphan releases are not a new deliberate contact. */
static inline bool remote_saver_idle_input(const struct input_event *ev) {
    if (ev->type == EV_KEY) return ev->value != 1;
    if (ev->type != EV_ABS) return false;
    switch (ev->code) {
    case ABS_X: case ABS_Y: case ABS_MT_POSITION_X: case ABS_MT_POSITION_Y:
        return true;
    case ABS_PRESSURE: return ev->value <= 0;
    case ABS_MT_TRACKING_ID: return ev->value < 0;
    default: return false;
    }
}
#endif
