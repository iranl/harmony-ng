#ifndef REMOTE_CLOCK_TOUCH_H
#define REMOTE_CLOCK_TOUCH_H
#include <stdbool.h>
#include <linux/input.h>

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
/* Main-input-thread state only. Swallow the entire wake contact, including the
 * release report. A timeout would let a long-held finger activate a command. */
typedef struct {
    bool swallowing;
    bool released;
} remote_clock_touch_t;

static inline bool remote_clock_touch_filter(remote_clock_touch_t *gate,
        const struct input_event *ev, bool screen_on, bool enabled,
        bool touch_enabled, bool *wake) {
    *wake = false;
    /* The two capacitive navigation keys share event2; never swallow their events. */
    if (ev->type == EV_KEY && ev->code != BTN_TOUCH) return false;
    bool contact = (ev->type == EV_KEY && ev->code == BTN_TOUCH && ev->value > 0) ||
        (ev->type == EV_ABS &&
         ((ev->code == ABS_PRESSURE && ev->value > 0) ||
          ev->code == ABS_X || ev->code == ABS_Y ||
          ev->code == ABS_MT_POSITION_X || ev->code == ABS_MT_POSITION_Y ||
          (ev->code == ABS_MT_TRACKING_ID && ev->value >= 0)));
    if (!gate->swallowing && enabled && touch_enabled && !screen_on && contact) {
        gate->swallowing = true;
        gate->released = false;
        *wake = true;
    }
    if (!gate->swallowing) return false;
    if ((ev->type == EV_KEY && ev->code == BTN_TOUCH && ev->value > 0) ||
        (ev->type == EV_ABS && ev->code == ABS_PRESSURE && ev->value > 0) ||
        (ev->type == EV_ABS && ev->code == ABS_MT_TRACKING_ID && ev->value >= 0)) {
        gate->released = false;
    }
    if ((ev->type == EV_KEY && ev->code == BTN_TOUCH && ev->value == 0) ||
        (ev->type == EV_ABS && ev->code == ABS_PRESSURE && ev->value == 0) ||
        (ev->type == EV_ABS && ev->code == ABS_MT_TRACKING_ID && ev->value < 0)) {
        gate->released = true;
    }
    if (ev->type == EV_SYN && ev->code == SYN_REPORT && gate->released) {
        gate->swallowing = false;
        gate->released = false;
    }
    return true;
}
#endif
