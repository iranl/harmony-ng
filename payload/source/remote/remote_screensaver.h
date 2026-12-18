#ifndef REMOTE_SCREENSAVER_H
#define REMOTE_SCREENSAVER_H
#include <stdbool.h>
#include <time.h>
#include <linux/input.h>
extern int g_saver_enabled, g_saver_style, g_saver_delay, g_saver_dim;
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
bool remote_saver_init_resume(void);
int remote_saver_resume_fd(void);
bool remote_saver_request_resume(const char *reason);
bool remote_saver_active(void);
bool remote_saver_holds_display(void);
int remote_saver_dim_level(void);
bool remote_saver_due(time_t now);
void remote_saver_tick(time_t now);
void remote_saver_dismiss(void);
bool remote_saver_preview(time_t now);
bool remote_saver_motion_wake(time_t now);
const char *remote_saver_style_name(void);
void remote_saver_render(time_t now);
#endif
