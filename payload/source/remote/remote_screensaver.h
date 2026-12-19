#ifndef REMOTE_SCREENSAVER_H
#define REMOTE_SCREENSAVER_H
#include <stdbool.h>
#include <time.h>
extern int g_saver_enabled, g_saver_style, g_saver_delay, g_saver_dim;
/* Call on main before starting workers; tick also belongs to main. */
bool remote_saver_init_resume(void);
int remote_saver_resume_fd(void);
bool remote_saver_request_resume(const char *reason);
bool remote_saver_active(void);
bool remote_saver_holds_display(void);
int remote_saver_dim_level(void);
bool remote_saver_due(time_t now);
void remote_saver_tick(time_t now);
/* Immediate on main; other threads queue a main-loop request. */
void remote_saver_dismiss(void);
bool remote_saver_preview(time_t now);
bool remote_saver_motion_wake(time_t now);
const char *remote_saver_style_name(void);
void remote_saver_render(time_t now);
#endif
