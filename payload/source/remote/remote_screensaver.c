#include "remote_state.h"
#include "remote_screensaver.h"
#include "remote_power.h"
#include "remote_fb.h"
#include "remote_transition.h"
#include <signal.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include "remote_font_clock.h"

/* No RF requests, file writes, animations or battery-percentage modifications. */
int g_saver_enabled = 0;
int g_saver_style = 1;
int g_saver_delay = 30;
int g_saver_dim = 1;
static volatile sig_atomic_t s_active;
static volatile sig_atomic_t s_preview;
static volatile sig_atomic_t s_lift;
static int s_resume_pipe[2] = {-1, -1};
/* Registered by main before worker threads start, even if pipe setup fails. */
static pthread_t s_ui_thread;
static bool s_ui_thread_set;
static pthread_mutex_t s_dismiss_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_dismiss_requested;
enum { SAVER_RESUME = 1, SAVER_DISMISS = 2 };

bool remote_saver_init_resume(void) {
    if (!s_ui_thread_set) {
        s_ui_thread = pthread_self();
        s_ui_thread_set = true;
    }
    if (s_resume_pipe[0] >= 0) return true;
    if (pipe(s_resume_pipe) != 0) return false;
    for (int i = 0; i < 2; i++) {
        if (fcntl(s_resume_pipe[i], F_SETFL, O_NONBLOCK) < 0 ||
            fcntl(s_resume_pipe[i], F_SETFD, FD_CLOEXEC) < 0) {
            close(s_resume_pipe[0]); close(s_resume_pipe[1]);
            s_resume_pipe[0] = s_resume_pipe[1] = -1;
            return false;
        }
    }
    return true;
}

int remote_saver_resume_fd(void) { return s_resume_pipe[0]; }

bool remote_saver_request_resume(const char *reason) {
    /* MSP430 reports "none" for wake sources it does not classify, including
     * the observed lift wake. Do not treat key/touch/alarm/lowbatt as a lift. */
    if (!reason || (strcmp(reason, "none") != 0 && strcmp(reason, "gyro") != 0 &&
                   strcmp(reason, "motion") != 0)) return false;
    if (!g_saver_enabled || !g_gyro_enabled || g_no_screen_mode ||
        g_screen_on || remote_suspend_blocked() || remote_on_external_power() ||
        s_resume_pipe[1] < 0) return false;
    char request = SAVER_RESUME;
    return write(s_resume_pipe[1], &request, 1) == 1;
}

static time_t s_minute = -1, s_checked = -1;

bool remote_saver_active(void) { return s_active != 0; }
bool remote_saver_holds_display(void) {
    return s_active && (s_preview || s_lift || remote_on_external_power());
}
int remote_saver_dim_level(void) {
    int normal = g_brightness_val > 0 ? g_brightness_val : 1;
    return g_saver_dim < normal ? g_saver_dim : normal;
}

bool remote_saver_due(time_t now) {
    return g_saver_enabled && !g_no_screen_mode && !g_wake_requested &&
           !g_touch_is_down && !remote_suspend_blocked() &&
           now >= g_last_activity_time && now - g_last_activity_time > g_saver_delay &&
           remote_on_external_power();
}

static bool take_dismiss_request(void) {
    pthread_mutex_lock(&s_dismiss_lock);
    bool requested = s_dismiss_requested;
    s_dismiss_requested = false;
    pthread_mutex_unlock(&s_dismiss_lock);
    return requested;
}

static void dismiss_clock(void) {
    if (!s_active) return;
    printf("[*] SCREENSAVER dismissed (lift=%d preview=%d)\n", s_lift, s_preview);
    s_active = 0;
    s_preview = false;
    s_lift = false;
    g_last_activity_time = time(NULL);
    transition_reset();
    if (g_screen_on) set_backlight_level(g_brightness_val);
    remote_refresh_button_backlight();
    g_screen_dirty = true;
}

void remote_saver_dismiss(void) {
    if (s_ui_thread_set && pthread_equal(pthread_self(), s_ui_thread)) {
        /* Local input remains immediate, including the first-touch gate. */
        take_dismiss_request();
        dismiss_clock();
        return;
    }
    /* RF/power callers only post a request. Never touch render/backlight state
     * here. The flag survives a full/unavailable pipe; main polls it each tick. */
    pthread_mutex_lock(&s_dismiss_lock);
    s_dismiss_requested = true;
    pthread_mutex_unlock(&s_dismiss_lock);
    if (s_resume_pipe[1] >= 0) {
        char request = SAVER_DISMISS;
        (void)write(s_resume_pipe[1], &request, 1);
    }
}

static void start_clock(time_t now, bool preview) {
    s_preview = preview;
    s_lift = false;
    s_active = 1;
    s_minute = now / 60;
    g_charging_page_until_ms = 0;
    transition_reset();
    if (!g_screen_on) fb_set_blank(false);
    else set_backlight_level(remote_saver_dim_level());
    remote_refresh_button_backlight();
    g_screen_dirty = true;
}

bool remote_saver_preview(time_t now) {
    if (g_no_screen_mode || remote_suspend_blocked()) return false;
    start_clock(now, true);
    return true;
}

bool remote_saver_motion_wake(time_t now) {
    if (!g_saver_enabled || !g_gyro_enabled || g_no_screen_mode ||
        g_screen_on || remote_suspend_blocked() || remote_on_external_power()) return false;
    g_last_activity_time = now;
    start_clock(now, false);
    s_lift = true;
    printf("[*] SCREENSAVER lift clock started\n");
    return true;
}

void remote_saver_tick(time_t now) {
    /* The pipe wakes select immediately after kernel resume; all clock drawing
     * stays on the main UI thread, before a generic wake can show the home view. */
    char requests[32];
    bool resumed = false;
    if (s_resume_pipe[0] >= 0) {
        ssize_t count;
        while ((count = read(s_resume_pipe[0], requests, sizeof(requests))) > 0) {
            for (ssize_t i = 0; i < count; i++)
                if (requests[i] == SAVER_RESUME) resumed = true;
        }
    }
    /* User-facing notices win over a queued lift and the once-a-second gate.
     * Do not immediately reactivate the clock after consuming a dismiss. */
    if (take_dismiss_request()) {
        dismiss_clock();
        return;
    }
    if (resumed && !g_screen_on) {
        if (remote_saver_motion_wake(now))
            printf("[*] SCREENSAVER kernel resume clock started\n");
        else reset_idle_timer();
    }

    /* Main loop owns activation; check the power source once a second, fail closed. */
    if (s_checked == now) return;
    s_checked = now;
    if (s_active) {
        if (s_lift && g_timeout_seconds > 0 && now >= g_last_activity_time &&
            now - g_last_activity_time > g_timeout_seconds) {
            printf("[*] SCREENSAVER lift timeout\n");
            remote_saver_dismiss();
            fb_set_blank(true);
            return;
        }
        if ((!g_saver_enabled && !s_preview) || g_no_screen_mode ||
            remote_suspend_blocked() || (!s_preview && !s_lift && !remote_on_external_power())) {
            remote_saver_dismiss();
            return;
        }
        if (now / 60 != s_minute) {
            s_minute = now / 60;
            g_screen_dirty = true;
        }
    } else if (remote_saver_due(now)) {
        start_clock(now, false);
    }
}

const char *remote_saver_style_name(void) {
    int i = g_saver_style >= 1 && g_saver_style <= 7 ? g_saver_style - 1 : 0;
    return tr((remote_str_id_t)(STR_SAVER_STYLE_0 + i));
}

static void centered(const char *s, int y, uint16_t c, const font_aa_t *font) {
    char fit[128];
    fb_fit_text_aa(fit, sizeof(fit), s, font, FB_WIDTH - 20);
    fb_draw_text_aa((FB_WIDTH - fb_text_width_aa(fit, font)) / 2, y, fit, c, font);
}

static void line(int x, int y, int x1, int y1, uint16_t c) {
    int dx = abs(x1-x), sx = x<x1 ? 1 : -1, dy = -abs(y1-y), sy = y<y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        fb_fill_rect(x,y,2,2,c);
        if (x==x1 && y==y1) break;
        int e = 2*err;
        if (e>=dy) { err+=dy; x+=sx; }
        if (e<=dx) { err+=dx; y+=sy; }
    }
}

static void segment_digit(int x, int y, int digit, uint16_t color) {
    static const unsigned mask[] = {0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
    static const int bars[7][4] = {{4,0,26,4},{30,4,4,24},{30,34,4,24},
        {4,58,26,4},{0,34,4,24},{0,4,4,24},{4,29,26,4}};
    for(int i=0;i<7;i++) if(mask[digit] & (1u<<i))
        fb_fill_rect(x+bars[i][0],y+bars[i][1],bars[i][2],bars[i][3],color);
}

static void tile_number(int x, int value, uint16_t ink) {
    char s[16];snprintf(s,sizeof(s),"%02d",value);
    fb_fill_rect(x,87,96,88,0x10a2);
    fb_draw_text_aa(x+(96-fb_text_width_aa(s,&clock_font_58))/2,102,s,ink,&clock_font_58);
}

void remote_saver_render(time_t now) {
    struct tm t;
    fb_fill_rect(0,0,FB_WIDTH,FB_HEIGHT,0);
    if (!localtime_r(&now,&t)) return;
    const char *day_name = tr((remote_str_id_t)(STR_SAVER_DAY_0 + t.tm_wday));
    const char *month_name = tr((remote_str_id_t)(STR_SAVER_MONTH_0 + t.tm_mon));
    char clock[32], date[96];
    snprintf(clock,sizeof(clock),"%02d:%02d",t.tm_hour,t.tm_min);
    snprintf(date,sizeof(date),"%d %s %d",t.tm_mday,month_name,t.tm_year+1900);
    uint16_t ink = g_saver_style == 4 ? 0x8b89 : 0x8430;
    uint16_t muted = 0x630c;
    /* Subdued plug/charging symbol: also present when externally powered at full charge. */
    fb_draw_rect(204,14,22,11,muted); fb_fill_rect(226,17,2,5,muted);
    if (remote_on_external_power()) {
        line(216,16,212,20,muted);line(212,20,217,20,muted);line(217,20,213,24,muted);
    }
    int day_y = 200, date_y = 229;
    if (g_saver_style == 2) {
        char part[16];
        snprintf(part,sizeof(part),"%02d",t.tm_hour);centered(part,48,ink,&clock_font_76);
        snprintf(part,sizeof(part),"%02d",t.tm_min);centered(part,123,ink,&clock_font_76);
        day_y=224;date_y=251;
    } else if (g_saver_style == 3) {
        const double pi=3.14159265358979323846;
        for(int i=0;i<60;i++) {
            double a=i*pi/30.0;
            int radius=i%5==0?66:71;
            line(120+(int)(radius*sin(a)),119-(int)(radius*cos(a)),
                 120+(int)(75*sin(a)),119-(int)(75*cos(a)),muted);
        }
        double minute=t.tm_min*pi/30.0, hour=(t.tm_hour%12+t.tm_min/60.0)*pi/6.0;
        line(120,119,120+(int)(58*sin(minute)),119-(int)(58*cos(minute)),ink);
        line(120,119,120+(int)(39*sin(hour)),119-(int)(39*cos(hour)),ink);
        fb_fill_rect(117,116,7,7,ink);
        centered(clock,202,ink,&g_font_main);day_y=237;date_y=264;
    } else if (g_saver_style == 5) {
        segment_digit(20,110,t.tm_hour/10,ink);segment_digit(62,110,t.tm_hour%10,ink);
        segment_digit(136,110,t.tm_min/10,ink);segment_digit(178,110,t.tm_min%10,ink);
        fb_fill_rect(116,124,5,5,ink);fb_fill_rect(116,149,5,5,ink);
        fb_fill_rect(30,187,180,1,muted);
        day_y=214;date_y=243;
    } else if (g_saver_style == 6) {
        centered(clock,38,ink,&clock_font_58);
        fb_fill_rect(30,108,180,1,muted);
        char day[16], year[16];snprintf(day,sizeof(day),"%d",t.tm_mday);
        snprintf(year,sizeof(year),"%d",t.tm_year+1900);
        centered(day,119,ink,&clock_font_76);
        centered(month_name,203,ink,&g_font_main);
        centered(year,235,muted,&g_font_main);
        fb_fill_rect(30,262,180,1,muted);
        centered(day_name,278,ink,&g_font_main);
        return;
    } else if (g_saver_style == 7) {
        tile_number(15,t.tm_hour,ink);tile_number(129,t.tm_min,ink);
        fb_fill_rect(117,120,5,5,ink);fb_fill_rect(117,142,5,5,ink);
        fb_draw_rect(101,203,38,31,muted);fb_fill_rect(101,212,38,2,muted);
        fb_fill_rect(108,199,2,8,muted);fb_fill_rect(130,199,2,8,muted);
        for(int yy=0;yy<2;yy++)for(int xx=0;xx<3;xx++)fb_fill_rect(109+xx*8,218+yy*7,3,3,muted);
        day_y=254;date_y=282;
    } else {
        centered(clock,106,ink,&clock_font_58);
        if (g_saver_style==4) fb_fill_rect(30,183,180,1,ink);
    }
    centered(day_name,day_y,ink,&g_font_main);
    centered(date,date_y,muted,&g_font_main);
}
