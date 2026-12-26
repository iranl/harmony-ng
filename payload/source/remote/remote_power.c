#include "remote_ir.h"
#include "remote_power.h"
#include "remote_input.h"
#include "remote_transition.h"
#include "remote_fb.h"
#include "remote_rf.h"
#include "remote_config.h"
#include "remote_ui.h"
#include "timezone_db.h"
#include "remote_battery.h"
#include "remote_flightlog.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/input.h>
#include <linux/watchdog.h>

volatile sig_atomic_t g_wake_requested = 0;
volatile sig_atomic_t g_deep_sleep_requested = 0;
char g_timezone_str[64] = TZ_DEFAULT_POSIX;

void expand_timezone(const char *in, char *out, size_t out_sz) {
    timezone_expand_prefix(in, out, out_sz);
}

void set_msp430_rtc(uint32_t epoch_sec) {
    FILE *f = fopen("/sys/bus/i2c/devices/1-0034/time", "w");
    if (!f) return;
    fprintf(f, "%u\n", epoch_sec);
    fclose(f);
}

void remote_set_clock(time_t epoch) {
    struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
    settimeofday(&tv, NULL);
    g_last_activity_time = time(NULL);
}

void sync_time_from_rtc(void) {
    FILE *ftz = fopen("/etc/TZ", "r");
    if (ftz) {
        char tz[64] = {0};
        if (fgets(tz, sizeof(tz), ftz)) {
            char *nl = strchr(tz, '\n'); if (nl) *nl = '\0';
            char *cr = strchr(tz, '\r'); if (cr) *cr = '\0';
            if (tz[0]) {
                expand_timezone(tz, g_timezone_str, sizeof(g_timezone_str));
            }
        }
        fclose(ftz);
    }
    char tz_tmp[64] = {0};
    expand_timezone(g_timezone_str, tz_tmp, sizeof(tz_tmp));
    strncpy(g_timezone_str, tz_tmp, sizeof(g_timezone_str) - 1);
    g_timezone_str[sizeof(g_timezone_str) - 1] = '\0';
    setenv("TZ", g_timezone_str, 1);
    tzset();

    FILE *f = fopen("/sys/bus/i2c/devices/1-0034/time", "r");
    if (!f) return;
    uint32_t epoch_sec = 0;
    if (fscanf(f, "%u", &epoch_sec) == 1 && epoch_sec > 1577836800) {
        remote_set_clock((time_t)epoch_sec);
        printf("[+] Synchronized system time from MSP430 RTC: %u (TZ=%s)\n", epoch_sec, g_timezone_str);
    }
    fclose(f);
}

static int backlight_raw(int level) {
    int val = level * 6; /* 1..5 maps to 6..30 */
    if (val > 31) val = 31;
    if (val < 0) val = 0;
    return val;
}

static void write_backlight_raw(int raw) {
    int fd = open(BACKLIGHT_SYSFS, O_WRONLY);
    if (fd >= 0) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d\n", raw);
        write(fd, buf, strlen(buf));
        close(fd);
    }
}

/* ---- Backlight fades ----
 * The screen used to light at full level the moment it was unblanked, before the first frame: a
 * panel that was powered down at the blank (Clean Wake off, the default) is reset by the kernel at
 * the unblank and shows white (the panel is normally white while it is not driven) until the
 * controller has started and the first frame has been scanned out. Now a wake keeps the backlight
 * at 0 until a frame has been shown (and, for a panel powered up again, until the controller has
 * settled), then fades it up; the idle blank fades it down first (fb_fade_out_and_blank()).
 *
 * A thread of its own does the steps, so neither the key path nor drawing waits for a fade. The
 * AP3156 takes 32 levels (0..31); each write is one short pulse command with no reset, so a step
 * does not flicker. The level follows the square of the time: the eye sees a duty cycle roughly
 * as its square root, so the fade looks even. */
#define BL_STEP_MS        10
#define BL_FRAME_SETTLE_MS 30  /* two refreshes (about 70 Hz) after a frame is panned to */
/* A powered-up panel, from the start of the unblank: the ILI9341 needs up to 120 ms after sleep
 * out, which comes about 10 ms into it. The 6.18 panel driver (harmony_ili9340.c) waits that long
 * itself before the unblank returns, so nothing is left to wait then; a kernel built before it did
 * returns at once. */
#define BL_PANEL_SETTLE_MS 130
#define BL_FIRST_FRAME_MAX_MS 400 /* no frame by then (nothing draws): fade in anyway */

static pthread_mutex_t s_bl_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_bl_cond = PTHREAD_COND_INITIALIZER;
static bool s_bl_thread_started = false;
static int s_bl_raw = 0;            /* the level last written (0..31) */
static int s_bl_target = 0;         /* where the fade in progress or due goes */
static int s_bl_fade_ms = 0;
static uint64_t s_bl_gen = 0;       /* bumped by every request: a fade in progress stops at a new one */
static uint64_t s_bl_done_gen = 0;  /* the request the thread finished last */
static bool s_bl_wait_frame = false;    /* a wake: dark until a frame is shown */
static bool s_bl_frame_shown = false;
static uint64_t s_bl_not_before_ms = 0; /* a powered-up panel: dark until then at least */
volatile bool g_screen_fading_out = false;

static void *backlight_thread(void *arg) {
    (void)arg;
    pthread_mutex_lock(&s_bl_lock);
    for (;;) {
        while (s_bl_done_gen == s_bl_gen) pthread_cond_wait(&s_bl_cond, &s_bl_lock);
        uint64_t gen = s_bl_gen;
        if (s_bl_wait_frame) {
            /* Dark until a frame is shown (or the wait gives up), then until it has been scanned
             * out and a powered-up panel has settled. A new request ends the wait. */
            uint64_t give_up = get_monotonic_ms() + BL_FIRST_FRAME_MAX_MS;
            while (gen == s_bl_gen && !s_bl_frame_shown && get_monotonic_ms() < give_up) {
                pthread_mutex_unlock(&s_bl_lock);
                usleep(BL_STEP_MS * 1000);
                pthread_mutex_lock(&s_bl_lock);
            }
            if (gen != s_bl_gen) continue;
            uint64_t start = get_monotonic_ms() + BL_FRAME_SETTLE_MS;
            if (start < s_bl_not_before_ms) start = s_bl_not_before_ms;
            while (gen == s_bl_gen && get_monotonic_ms() < start) {
                pthread_mutex_unlock(&s_bl_lock);
                usleep(BL_STEP_MS * 1000);
                pthread_mutex_lock(&s_bl_lock);
            }
            if (gen != s_bl_gen) continue;
            s_bl_wait_frame = false;
        }
        int from = s_bl_raw, to = s_bl_target, ms = s_bl_fade_ms;
        uint64_t t0 = get_monotonic_ms();
        for (;;) {
            uint64_t el = get_monotonic_ms() - t0;
            int val = to;
            if (ms > 0 && el < (uint64_t)ms) {
                /* up: from + (to - from) * t^2, rounded down; down: to + (from - to) * (1 - t)^2,
                 * rounded up. Either way the level reaches the target at the end of the fade. */
                double t = (double)el / ms;
                if (to > from) {
                    val = from + (int)((to - from) * t * t);
                } else {
                    double d = (from - to) * (1.0 - t) * (1.0 - t);
                    int di = (int)d;
                    val = to + (d > di ? di + 1 : di);
                }
            }
            if (val == 0 && to > 0) val = 1; /* up from dark: the first part of the curve is below 1 */
            if (val != s_bl_raw) {
                s_bl_raw = val;
                write_backlight_raw(val); /* under the lock: set_backlight_level() can't cross it */
            }
            if (val == to || gen != s_bl_gen) break;
            pthread_mutex_unlock(&s_bl_lock);
            usleep(BL_STEP_MS * 1000);
            pthread_mutex_lock(&s_bl_lock);
            if (gen != s_bl_gen) break;
        }
        if (gen == s_bl_gen) s_bl_done_gen = gen;
        pthread_cond_broadcast(&s_bl_cond);
    }
    return NULL;
}

/* With s_bl_lock held: a level at once, with nothing left for the thread to do */
static void backlight_set_locked(int raw) {
    s_bl_gen++;                 /* a fade in progress stops */
    s_bl_done_gen = s_bl_gen;   /* and nothing is due */
    s_bl_wait_frame = false;
    s_bl_target = raw;
    s_bl_raw = raw;
    write_backlight_raw(raw);   /* under the lock, so a fade step can't land after it */
}

/* With s_bl_lock held: a new request for the thread. Without a thread (it could not be started;
 * the next request tries again) the level is set at once: a wake must never stay dark. */
static void backlight_request_locked(int raw, int ms, bool wait_frame) {
    if (!s_bl_thread_started) {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 64 * 1024);
        if (pthread_create(&th, &attr, backlight_thread, NULL) == 0) s_bl_thread_started = true;
        pthread_attr_destroy(&attr);
    }
    if (!s_bl_thread_started) {
        backlight_set_locked(raw);
        return;
    }
    s_bl_target = raw;
    s_bl_fade_ms = ms;
    s_bl_wait_frame = wait_frame;
    if (wait_frame) s_bl_frame_shown = false;
    s_bl_gen++;
    pthread_cond_broadcast(&s_bl_cond);
}

void set_backlight_level(int level) {
    pthread_mutex_lock(&s_bl_lock);
    backlight_set_locked(backlight_raw(level));
    pthread_mutex_unlock(&s_bl_lock);
}

void backlight_fade_to(int level, int ms) {
    pthread_mutex_lock(&s_bl_lock);
    backlight_request_locked(backlight_raw(level), ms, false);
    pthread_mutex_unlock(&s_bl_lock);
}

/* A wake: dark until the first frame is shown (and a panel powered up at panel_on_ms, 0 = it was
 * not, has settled), then a fade up */
static void backlight_wake_fade_in(int level, uint64_t panel_on_ms) {
    pthread_mutex_lock(&s_bl_lock);
    s_bl_not_before_ms = panel_on_ms ? panel_on_ms + BL_PANEL_SETTLE_MS : 0;
    backlight_request_locked(backlight_raw(level), BL_FADE_IN_MS, true);
    pthread_mutex_unlock(&s_bl_lock);
}

void backlight_frame_shown(void) {
    pthread_mutex_lock(&s_bl_lock);
    if (s_bl_wait_frame && !s_bl_frame_shown) {
        s_bl_frame_shown = true;
        pthread_cond_broadcast(&s_bl_cond);
    }
    pthread_mutex_unlock(&s_bl_lock);
}

int backlight_current_raw(void) {
    pthread_mutex_lock(&s_bl_lock);
    int raw = s_bl_raw;
    pthread_mutex_unlock(&s_bl_lock);
    return raw;
}

bool is_remote_docked(void) {
    return (strcmp(g_battery_info.powersource, "cradle") == 0 ||
            strcmp(g_battery_info.powersource, "usb") == 0 ||
            g_battery_info.charging);
}

/* Pickup wake stays on with the remote on a PC's USB port (it is used there); on the cradle or a
 * wall charger (USB charge port) the remote is put down, so the accelerometer does not wake it */
bool remote_gyro_wake_allowed(void) {
    const char *ps = g_battery_info.powersource;
    return strcmp(ps, "cradle") != 0 && strcmp(ps, "wall_adapter") != 0 && strcmp(ps, "usb_charge") != 0;
}

bool remote_on_external_power(void) {
    char psrc[16] = {0};
    FILE *fp = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource", "r");
    if (!fp) return false; /* unknown: restart in place, which works on any power source */
    if (fscanf(fp, "%15s", psrc) != 1) psrc[0] = '\0';
    fclose(fp);
    return strcmp(psrc, "cradle") == 0 || strcmp(psrc, "usb") == 0 ||
           strcmp(psrc, "wall_adapter") == 0 || strcmp(psrc, "usb_charge") == 0;
}

void get_cpu_freq_status(char *out, size_t max_len) {
    char cur_freq[32] = "N/A";
    char gov[32] = "N/A";
    FILE *fc = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "r");
    if (fc) {
        if (fscanf(fc, "%31s", cur_freq) != 1) strncpy(cur_freq, "err", sizeof(cur_freq) - 1);
        fclose(fc);
    }
    FILE *fg = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r");
    if (fg) {
        if (fscanf(fg, "%31s", gov) != 1) strncpy(gov, "err", sizeof(gov) - 1);
        fclose(fg);
    }
    snprintf(out, max_len, "gov=%.16s, cur=%.16s", gov, cur_freq);
}

/* The processor frequency is never changed (it used to drop to 96 MHz while the screen was off).
 * The stock kernel's I2C driver hooks every frequency change: i2c_davinci_cpufreq_transition()
 * puts the I2C controller in reset and recomputes its clock, and the wait that should let a
 * running transfer finish first does not wait (its completion is only ever completed, so it is a
 * counter that is never zero). A frequency change can therefore cut a transfer on the bus the
 * MSP430 keypad controller, the PMIC, the touch controller and the accelerometer share. On two
 * remotes that ended with the remote dark and dead to keys and USB until the battery was pulled,
 * at the first screen blank after a wake from suspend. The stock firmware never writes cpufreq;
 * the kernel default is the performance governor. */

bool is_night_time(void) {
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    if (!tm) return false;
    int h = tm->tm_hour;
    if (g_night_start_hour > g_night_end_hour) {
        return (h >= g_night_start_hour || h < g_night_end_hour);
    } else {
        return (h >= g_night_start_hour && h < g_night_end_hour);
    }
}

/* By default the screen blank powers the panel down (FB_BLANK_POWERDOWN), which stops the display
 * controller's DMA (docs/REMOTE_BATTERY_OPTIMIZATION.md). The kernel initialises the panel again
 * at the unblank (dmesg: "ili9341 : lcd module id"), and until it has settled and the first frame
 * has been scanned out it shows white or noise. The backlight used to be lit right at the unblank,
 * which showed that as a white flash at every wake; now it stays dark through it and fades up
 * after the first frame (backlight_wake_fade_in()). With the Clean Wake setting on, only the
 * backlight goes off and the panel stays powered. A powered-down panel is unblanked at the next
 * wake; at the first wake of a run in any case, as an earlier run (or an older build) may have
 * left it powered down. */
static bool s_panel_powered_down = true;

void fb_set_blank(bool blank) {
    if (blank) ui_help_screen_off();
    /* A pan must finish before panel power changes, and the first frame must
     * see the wake fade armed. Never hold this lock over RF or battery I/O. */
    pthread_mutex_lock(&g_render_mutex);
    if (blank) transition_reset(); /* the frame before sleep isn't one to slide away from */
    bool was_on = g_screen_on;
    uint64_t panel_on_ms = 0; /* when the unblank of a powered-down panel started */
    if (blank) {
        /* Dark before the panel goes down: a kernel that restores the backlight at the unblank
         * then restores 0, and the wake lights it (backlight_wake_fade_in()) */
        set_backlight_level(0);
    }
    if (blank && !g_clean_wake) {
        /* Both ways here, unlike the unblank below: nobody waits for a blank, so a second call
         * that does nothing costs nothing */
        if (g_fb_fd >= 0) {
            ioctl(g_fb_fd, FBIOBLANK, FB_BLANK_POWERDOWN);
        }
        int fd = open(FB_BLANK_SYSFS, O_WRONLY);
        if (fd >= 0) {
            write(fd, "4\n", 2);
            close(fd);
        }
        s_panel_powered_down = true;
    } else if (!blank && s_panel_powered_down) {
        set_backlight_level(0); /* the panel is white until it has settled (at a start the logo was lit) */
        panel_on_ms = get_monotonic_ms();
        /* The sysfs file does the same as the ioctl, and a second unblank waits for one more
         * refresh: only when the ioctl did not work */
        if (g_fb_fd < 0 || ioctl(g_fb_fd, FBIOBLANK, FB_BLANK_UNBLANK) != 0) {
            int fd = open(FB_BLANK_SYSFS, O_WRONLY);
            if (fd >= 0) {
                write(fd, "0\n", 2);
                close(fd);
            }
        }
        s_panel_powered_down = false;
    }
    g_screen_on = !blank;
    uint64_t now_ms = get_boot_ms(); /* the blank time counts a suspend (get_boot_ms) */

    if (g_screen_on) {
        s_last_wake_ms = now_ms;
        uint64_t sleep_sec = s_last_blank_time_ms > 0 ? (now_ms - s_last_blank_time_ms) / 1000 : 0;
        if (!was_on || panel_on_ms) {
            /* dark until the first frame is up, then a fade: no white flash at the wake */
            backlight_wake_fade_in(g_brightness_val, panel_on_ms);
        } else {
            set_backlight_level(g_brightness_val); /* already lit: a new level, or the same again */
        }
        pthread_mutex_unlock(&g_render_mutex);
        read_remote_battery();
        rf_wake_and_reconnect();
        g_screen_dirty = true;
        flightlog_event("SCREEN_ON", "off_s=%llu", (unsigned long long)sleep_sec);
        log_power_debug("=== WAKING FROM STANDBY (Screen Active) ===\n");
        log_power_debug("  Slept for: %llu seconds | Backlight: %d | Battery: %dmV, %d%% (%s, chg=%d)\n",
                        (unsigned long long)sleep_sec, g_brightness_val,
                        g_battery_info.voltage_mv, g_battery_info.percent,
                        g_battery_info.powersource, g_battery_info.charging);
    } else {
        s_last_blank_time_ms = now_ms;
        pthread_mutex_unlock(&g_render_mutex);
        if (g_gyro_fd >= 0) {
            struct input_event ev[16];
            while (read(g_gyro_fd, ev, sizeof(ev)) > 0) {}
        }
        read_remote_battery();
        flightlog_mark("SCREEN_OFF");
        bool usb_plug = (strcmp(g_battery_info.powersource, "usb") == 0);
        log_power_debug("=== ENTERING STANDBY (Screen Blank) ===\n");
        log_power_debug("  panel %s, bl=0 | USB cable=%d | Battery: %dmV, %d%% (%s, chg=%d)\n",
                        s_panel_powered_down ? "powered down" : "powered", usb_plug,
                        g_battery_info.voltage_mv, g_battery_info.percent,
                        g_battery_info.powersource, g_battery_info.charging);
    }
    int lfd = open(BTN_LED_SYSFS, O_WRONLY);
    if (lfd >= 0) {
        bool turn_on = !blank;
        if (turn_on) {
            if (g_btn_backlight_mode == 0) turn_on = false;
            else if (g_btn_backlight_mode == 1) turn_on = true;
            else if (g_btn_backlight_mode == 2) turn_on = is_night_time();
        }
        write(lfd, turn_on ? "255\n" : "0\n", turn_on ? 4 : 2);
        close(lfd);
    }
}

bool fb_fade_out_and_blank(void) {
    time_t activity = g_last_activity_time;
    g_screen_fading_out = true;
    backlight_fade_to(0, BL_FADE_OUT_MS);
    uint64_t give_up = get_monotonic_ms() + BL_FADE_OUT_MS + 300;
    for (;;) {
        usleep(BL_STEP_MS * 1000);
        /* A touch, a key or a wake request during the fade: back up, no blank */
        if (g_last_activity_time != activity || g_wake_requested || !g_screen_on || remote_suspend_blocked()) {
            g_screen_fading_out = false;
            if (g_screen_on) backlight_fade_to(g_brightness_val, BL_FADE_BACK_MS);
            log_power_debug("[*] Screen fade-out stopped by activity\n");
            return false;
        }
        if (backlight_current_raw() == 0 || get_monotonic_ms() >= give_up) break;
    }
    fb_set_blank(true);
    g_screen_fading_out = false;
    return true;
}

/* Read USB connection state from the PMIC sysfs node. Returns true if powersource
 * was read and sets *connected; returns false when the node is unreadable. */
bool read_usb_hardware_connected(bool *connected) {
    FILE *fp = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource", "r");
    if (fp) {
        char psrc[16] = {0};
        if (fscanf(fp, "%15s", psrc) == 1) {
            fclose(fp);
            strncpy(g_battery_info.powersource, psrc, sizeof(g_battery_info.powersource) - 1);
            if (connected) {
                *connected = (strcmp(psrc, "usb") == 0);
            }
            return true;
        }
        fclose(fp);
    }
    return false;
}

bool is_usb_hardware_connected(void) {
    bool connected = false;
    if (read_usb_hardware_connected(&connected)) {
        return connected;
    }
    return g_usb_connected;
}

#define BATT_SAMPLE_COUNT 16
static uint16_t s_batt_samples[BATT_SAMPLE_COUNT];
static int s_batt_sample_idx = 0;
static int s_batt_sample_num = 0;
static uint64_t s_last_batt_sample_ms = 0;
static uint8_t s_filtered_pct = 0xFF;
static remote_batt_filter_t s_batt_filter = { 0xFF, 0 };

time_t ui_wall_time(void) {
    return time(NULL);
}

/* Set by a resume after a suspend longer than REMOTE_BATT_REST_MS: the cell rested all that
 * time, so the next reading is a rested one even if the screen is already on */
static bool s_resume_rested = false;

/* The filter state above is read and written by the main loop, the power thread and the RF thread
 * (each calls read_remote_battery): one reading at a time */
static pthread_mutex_t s_batt_lock = PTHREAD_MUTEX_INITIALIZER;

/* The state for the next run (remote_battery.h); only once restore_remote_battery() ran */
static bool s_batt_state_kept = false;
const char *g_batt_state_file = REMOTE_BATT_STATE_FILE;

static void keep_batt_state(void) {
    static uint8_t s_pct = 0xFF;
    static int s_offset_mv = 0;
    static uint64_t s_saved_ms = 0;
    uint64_t now_ms = get_monotonic_ms();
    if (!s_batt_state_kept || (s_batt_filter.pct == s_pct && s_batt_filter.chg_offset_mv == s_offset_mv &&
                               now_ms - s_saved_ms < REMOTE_BATT_STATE_SAVE_MS))
        return;
    s_pct = s_batt_filter.pct;
    s_offset_mv = s_batt_filter.chg_offset_mv;
    s_saved_ms = now_ms;
    remote_battery_state_save(&s_batt_filter, g_batt_state_file, now_ms);
}

static void read_remote_battery_locked(void) {
    uint64_t now_ms = get_boot_ms(); /* rest, drop and debounce times count a suspend */

    if (s_last_batt_sample_ms > 0 && (now_ms - s_last_batt_sample_ms < 1000) && s_batt_sample_num > 0) {
        return;
    }
    s_last_batt_sample_ms = now_ms;

    /* The PMIC's battery voltage in volts ("4.188"): one Li-ion cell, as the stock remote reads
     * it (juniper/init.lua: default "3.80", low battery below 3.55 V). It used to be multiplied
     * by 2000, which reported twice the cell voltage (8376 mV for 4.188 V). */
    FILE *fv = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/vbat", "r");
    float v = 0.0f;
    uint16_t raw_mv = g_battery_info.voltage_mv;
    if (fv) {
        if (fscanf(fv, "%f", &v) == 1) {
            if (v > 0.5f && v < 6.0f) raw_mv = (uint16_t)(v * 1000.0f + 0.5f);  /* volts (the PMIC) */
            else if (v > 500.0f && v < 6000.0f) raw_mv = (uint16_t)(v + 0.5f);  /* millivolts (the test mock) */
        }
        fclose(fv);
    }

    int is_charging = 0;
    FILE *fc = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/charger", "r");
    int chg = 0;
    if (fc) {
        if (fscanf(fc, "%d", &chg) == 1) {
            is_charging = (chg > 0) ? 1 : 0;
        }
        fclose(fc);
    }

    FILE *fp = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource", "r");
    char psrc[16] = {0};
    if (fp) {
        if (fscanf(fp, "%15s", psrc) == 1) {
            strncpy(g_battery_info.powersource, psrc, sizeof(g_battery_info.powersource) - 1);
            if (strcmp(psrc, "cradle") == 0 || strcmp(psrc, "usb") == 0) {
                is_charging = 1;
            } else if (strcmp(psrc, "battery") == 0) {
                is_charging = 0;
            }
        }
        fclose(fp);
    }
    /* Debounced: lifting the remote off the cradle or setting it down flips the charger and
     * power source readings several times within seconds (remote_battery.h) */
    if (s_filtered_pct == 0xFF) remote_battery_filter_init(&s_batt_filter);
    bool chg_transition = false;
    is_charging = remote_battery_charging(&s_batt_filter, is_charging != 0, now_ms, &chg_transition) ? 1 : 0;
    g_battery_info.charging = is_charging;

    if (s_batt_sample_num == 0 || chg_transition) {
        for (int i = 0; i < BATT_SAMPLE_COUNT; i++) {
            s_batt_samples[i] = raw_mv;
        }
        s_batt_sample_num = BATT_SAMPLE_COUNT;
        s_batt_sample_idx = 0;
    } else {
        s_batt_samples[s_batt_sample_idx] = raw_mv;
        s_batt_sample_idx = (s_batt_sample_idx + 1) % BATT_SAMPLE_COUNT;
    }

    uint32_t sum = 0;
    for (int i = 0; i < BATT_SAMPLE_COUNT; i++) {
        sum += s_batt_samples[i];
    }
    uint16_t avg_mv = (uint16_t)(sum / BATT_SAMPLE_COUNT);
    g_battery_info.voltage_mv = avg_mv;

    /* Rested = the screen has been off long enough for the cell to recover from the load
     * (remote_battery.h); the percentage follows the rested voltage and only creeps down under
     * load, so a wake no longer walks it down 2 points at a time */
    bool rested = (!g_screen_on && s_last_blank_time_ms > 0 &&
                   now_ms - s_last_blank_time_ms >= REMOTE_BATT_REST_MS) || s_resume_rested;
    s_resume_rested = false;
    s_filtered_pct = remote_battery_filter_step(&s_batt_filter, g_battery_info.voltage_mv, is_charging,
                                               chg_transition, rested, now_ms);
    g_battery_info.percent = s_filtered_pct;
    keep_batt_state();
}

void restore_remote_battery(void) {
    pthread_mutex_lock(&s_batt_lock);
    remote_battery_filter_init(&s_batt_filter);
    if (remote_battery_state_load(&s_batt_filter, g_batt_state_file, get_monotonic_ms())) {
        s_batt_filter.last_drop_ms = get_boot_ms(); /* the slow drop counts from here */
        s_filtered_pct = s_batt_filter.pct;
        printf("[+] Battery: going on from %u%% of the run before\n", (unsigned)s_filtered_pct);
    }
    s_batt_state_kept = true;
    pthread_mutex_unlock(&s_batt_lock);
}

void read_remote_battery(void) {
    pthread_mutex_lock(&s_batt_lock);
    read_remote_battery_locked();
    pthread_mutex_unlock(&s_batt_lock);
}

void stop_usbeth_and_dropbear(void) {
    log_power_debug("[*] Stopping USB Ethernet and Dropbear synchronously...\n");
    system("killall -9 dropbear dropbearmulti usbhid 2>/dev/null; "
           "/usr/bin/usbeth stop 2>/dev/null; "
           "rmmod g_ether 2>/dev/null; "
           "ifconfig usb0 down 2>/dev/null; "
           "chmod -x /usr/bin/usbhid 2>/dev/null; "
           "killall -9 usbhid 2>/dev/null; true");
    log_power_debug("[+] USB Ethernet stopped and Dropbear killed.\n");
}

void start_usbeth_and_dropbear(void) {
    log_power_debug("[*] Starting USB Ethernet and Dropbear...\n");
    system("chmod -x /usr/bin/usbhid 2>/dev/null; killall -9 usbhid 2>/dev/null; "
           /* Linux 6.18: usb_gadget.sh start is safe to repeat, and it starts udhcpd only when
            * none serves the interface. It runs before system() returns, so the main loop's own
            * stop cannot run in the middle of it. A usb0 left from before would otherwise skip
            * the whole start, the DHCP server included, while dropbear below still came back.
            * tests/test_remote_usb_start_cmd.py runs this command. */
           "if [ -x /etc/usb_gadget.sh ]; then /etc/usb_gadget.sh start >/dev/null 2>&1; "
           "elif [ ! -d /sys/class/net/usb0 ]; then /usr/bin/usbeth start 2>/dev/null & fi; "
           "if ! pidof dropbear >/dev/null 2>&1 && ! pidof dropbearmulti >/dev/null 2>&1; then "
           /* the Linux 6.18 root file system (it has /etc/usb_gadget.sh) ships its own dropbear */
           "if [ -x /etc/usb_gadget.sh ]; then /usr/sbin/dropbear -R -p 22 2>/dev/null & else "
           "/data/dropbear -R -p 0.0.0.0:22 2>/dev/null || /data/dropbear -R -B 2>/dev/null || true & fi; fi");
    log_power_debug("[+] USB Ethernet and Dropbear started.\n");
}

uint64_t g_suspend_hold_until_ms = 0;

bool remote_deep_standby_due(uint64_t standby_s) {
    if (g_deep_standby_min == 0) return false;
    if (g_deep_standby_min < 0) return standby_s >= REMOTE_SUSPEND_AT_ONCE_S;
    return standby_s >= (uint64_t)g_deep_standby_min * 60;
}

/* The stock firmware also holds the screen on while pairing is open or an activity starts: a
 * remote that sleeps stops its pairing requests, and wakes into a locked switch overlay */
bool remote_suspend_blocked(void) {
    return g_pairing_state == 1 || g_is_switching_activity || g_is_syncing_config || g_is_ota_updating ||
           remote_key_held() || gestures_key_held() || screen_btn_keeps_awake() || remote_ir_busy();
}

bool remote_should_suspend(uint64_t standby_s, uint64_t now_ms) {
    if (is_remote_docked()) return false;
    if (strcmp(g_battery_info.powersource, "battery") != 0) return false;
    if (remote_suspend_blocked()) return false;
    if (now_ms < g_suspend_hold_until_ms) return false;
    return remote_deep_standby_due(standby_s);
}

void remote_power_report_sent(void) {
    uint64_t now = get_monotonic_ms();
    if (g_suspend_hold_until_ms > now + 800) g_suspend_hold_until_ms = now + 800; /* time for the ACK */
}

void remote_flightlog_context(char *buf, size_t buf_sz) {
    uint64_t now = get_monotonic_ms();
    uint64_t last = g_last_hub_frame_ms; /* stamped by the RF thread, may be newer than now */
    char hub[24] = "-";
    if (last > 0) {
        uint64_t age = now >= last ? now - last : 0;
        snprintf(hub, sizeof(hub), "%llu.%llus", (unsigned long long)(age / 1000),
                 (unsigned long long)((age % 1000) / 100));
    }
    snprintf(buf, buf_sz, "batt=%umV %u%% %s chg=%u scr=%d act=%s sw=%d sync=%d ota=%d link=%d hubrx=%s",
             (unsigned)g_battery_info.voltage_mv, (unsigned)g_battery_info.percent,
             g_battery_info.powersource[0] ? g_battery_info.powersource : "?", (unsigned)g_battery_info.charging,
             g_screen_on ? 1 : 0, g_active_activity_id[0] ? g_active_activity_id : "-",
             g_is_switching_activity ? 1 : 0, g_is_syncing_config ? 1 : 0, g_is_ota_updating ? 1 : 0,
             g_rf_link_connected ? 1 : 0, hub);
}

void enter_kernel_suspend(void) {
    flush_activity_usage();
    read_remote_battery();
    if (strcmp(g_battery_info.powersource, "battery") != 0) {
        return;
    }
    if (g_usb_connected) {
        g_usb_connected = false;
        stop_usbeth_and_dropbear();
    }

    /* On flash before the kernel is asked to sleep: if the remote never comes back, this is the
     * last record and the next start reports it (remote_flightlog.h) */
    flightlog_event(FLIGHTLOG_EV_SUSPEND_ENTER, "state=%s wakeup_s=3600", REMOTE_SLEEP_STATE);

    int lfd = open(BTN_LED_SYSFS, O_WRONLY);
    if (lfd >= 0) {
        write(lfd, "0\n", 2);
        close(lfd);
    }
    remote_wdt_close();

    int mfd = open("/sys/bus/i2c/devices/1-0034/wakeup", O_WRONLY);
    if (mfd >= 0) {
        write(mfd, "3600\n", 5);
        close(mfd);
    }

    log_power_debug("[*] Entering kernel suspend (echo %s > /sys/power/state)...\n", REMOTE_SLEEP_STATE);
    uint64_t wall_before = get_wall_ms(), mono_before = get_monotonic_ms();
    int fd = open("/sys/power/state", O_WRONLY);
    if (fd >= 0) {
        ssize_t w = write(fd, REMOTE_SLEEP_STATE "\n", sizeof(REMOTE_SLEEP_STATE "\n") - 1);
        int write_errno = errno;
        close(fd);
        if (w < 0) {
            log_power_debug("[-] Kernel suspend returned error: %s\n", strerror(write_errno));
            remote_wdt_init();
            flightlog_event(FLIGHTLOG_EV_SUSPEND_RETURN, "rc=error errno=%d (%s) awake_ms=%llu", write_errno,
                            strerror(write_errno), (unsigned long long)(get_monotonic_ms() - mono_before));
            flightlog_kernel();
            // cppcheck-suppress invalidFunctionArg ; the C library takes a second and more
            usleep(5000000);
            return;
        }
    }
    uint64_t mono_after = get_monotonic_ms();
    uint64_t gap_ms = remote_suspend_gap_ms(wall_before, mono_before, get_wall_ms(), mono_after);
    g_suspended_ms += gap_ms;
    log_power_debug("[*] Resumed from kernel suspend after %llu s\n", (unsigned long long)(gap_ms / 1000));
    remote_wdt_init();
    remote_power_resumed(gap_ms);

    char wev[32] = "unreadable";
    FILE *fev = fopen("/sys/bus/i2c/devices/1-0034/wakeup_event", "r");
    if (fev) {
        if (fscanf(fev, "%31s", wev) == 1) {
            log_power_debug("[*] Kernel resume wakeup_event: %s\n", wev);
            if (strcmp(wev, "alarm") != 0) {
                g_wake_requested = 1;
            } else {
                /* the hourly alarm: stay up to link and report the battery, then suspend again */
                g_suspend_hold_until_ms = get_monotonic_ms() + REMOTE_ALARM_WAKE_HOLD_MS;
            }
        }
        fclose(fev);
    } else {
        g_wake_requested = 1;
    }

    /* slept_ms is measured on the wall clock; awake_ms is the time the write itself took on the
     * monotonic clock, which stops while the processor sleeps: the way in plus the way out */
    read_remote_battery();
    flightlog_event(FLIGHTLOG_EV_SUSPEND_RETURN, "rc=%s slept_ms=%llu awake_ms=%llu wakeup_event=%s",
                    fd >= 0 ? "ok" : "open_failed", (unsigned long long)gap_ms,
                    (unsigned long long)(mono_after - mono_before), wev);
    flightlog_kernel();

    rf_wake_and_reconnect();
}

void remote_power_resumed(uint64_t suspended_ms) {
    /* The samples in the average are from before the suspend: start it from the next reading */
    pthread_mutex_lock(&s_batt_lock);
    s_batt_sample_num = 0;
    s_last_batt_sample_ms = 0;
    if (suspended_ms >= REMOTE_BATT_REST_MS) s_resume_rested = true;
    pthread_mutex_unlock(&s_batt_lock);
    /* CLOCK_MONOTONIC did not see the suspend, and the RF link may not have looked down to the
     * main loop: report the battery once the link is up (alarm wakes stay up until it went out) */
    remote_battery_request_report(&g_batt_report);
}

void trigger_manual_suspend_to_ram(void) {
    if (remote_suspend_blocked()) {
        show_notice(tr(STR_DETAIL_BUSY_SUSPEND_AFTER_THE_TRANSFER), 2500);
        render_screen();
        return;
    }
    read_remote_battery();
    if (strcmp(g_battery_info.powersource, "usb") == 0) {
        show_notice(tr(STR_DETAIL_UNPLUG_USB_FIRST), 2500);
        render_screen();
        return;
    }
    printf("[*] Manual Suspend to RAM initiated from Settings\n");
    show_notice(tr(STR_DETAIL_SUSPENDING_SYSTEM), 1200);
    render_screen();
    usleep(400000);
    fb_set_blank(true);
    enter_kernel_suspend();
}

void sig_wake_handler(int sig) {
    (void)sig;
    g_wake_requested = 1;
}

/* The suspend sequence takes locks, writes files and starts helpers: it is not something a
 * signal handler may run (the signal can arrive while the interrupted thread holds one of those
 * locks). The handler only asks; the power thread does it. */
void sig_deep_sleep_handler(int sig) {
    (void)sig;
    g_deep_sleep_requested = 1;
}

static void forced_deep_standby(void) {
    if (remote_suspend_blocked()) {
        printf("[*] Deep standby (SIGUSR2) not started: a pairing, switch, sync or update is running, or a key is held\n");
        return;
    }
    fb_set_blank(true);
    uint64_t now_ms = get_boot_ms();
    s_last_blank_time_ms = (now_ms > 2000000) ? (now_ms - 2000000) : 1;
    log_power_debug("[*] Forcing IMMEDIATE Deep Standby via SIGUSR2\n");
    enter_kernel_suspend();
}

/* Checked again right before a suspend that the power thread decided on: the screen-off test
 * at the top of its loop is some milliseconds old by then, and a key that is waking the screen
 * at that moment (reset_idle_timer() stamps the input before the slow unblank) must not be
 * followed by a suspend */
static bool still_idle_for_suspend(void) {
    if (g_screen_on || g_wake_requested) return false;
    if (g_timeout_seconds > 0 && time(NULL) - g_last_activity_time <= g_timeout_seconds) return false;
    return true;
}

#define CHARGING_PAGE_MS 4000

void *power_manager(void *arg) {
    (void)arg;
    uint64_t last_standby_heartbeat_ms = 0;
    static char s_last_dock_psrc[16] = "";
    static uint64_t s_last_dock_wake_ms = 0;
    uint64_t last_flight_heartbeat_ms = get_boot_ms();

    while (g_running) {
        remote_wdt_ping();
        if (g_deep_sleep_requested) {
            g_deep_sleep_requested = 0;
            forced_deep_standby();
        }
        /* A record every 5 minutes awake (a resume counts the time asleep, so one follows it too):
         * the battery over time, and how long before a halt the remote was still running */
        uint64_t hb_now_ms = get_boot_ms();
        if (hb_now_ms - last_flight_heartbeat_ms >= 300000) {
            last_flight_heartbeat_ms = hb_now_ms;
            flightlog_mark("HEARTBEAT");
        }
        /* Check power source switch (battery <-> usb <-> cradle) */
        FILE *fpsrc = fopen("/sys/bus/i2c/devices/1-0048/tps6507x-juniper/powersource", "r");
        if (fpsrc) {
            char psrc[16] = {0};
            if (fscanf(fpsrc, "%15s", psrc) == 1) {
                if (s_last_dock_psrc[0] == '\0') {
                    strncpy(s_last_dock_psrc, psrc, sizeof(s_last_dock_psrc) - 1);
                }
                if (strcmp(s_last_dock_psrc, psrc) != 0) {
                    uint64_t now_ms = get_monotonic_ms();
                    if (now_ms - s_last_dock_wake_ms > 1500) {
                        s_last_dock_wake_ms = now_ms;
                        log_power_debug("[*] Power source transition (%s -> %s), waking display\n",
                                        s_last_dock_psrc, psrc);
                        flightlog_event("POWER", "source=%s->%s", s_last_dock_psrc, psrc);
                        if (strcmp(s_last_dock_psrc, "battery") == 0)
                            g_charging_page_until_ms = (uint32_t)(now_ms + CHARGING_PAGE_MS) | 1; /* 0 means off */
                        g_screen_dirty = true; /* the header's battery changes even when the screen is on */
                        strncpy(s_last_dock_psrc, psrc, sizeof(s_last_dock_psrc) - 1);
                        pthread_mutex_lock(&s_batt_lock);
                        s_last_batt_sample_ms = 0; /* read now, not up to 1 s later */
                        read_remote_battery_locked();
                        pthread_mutex_unlock(&s_batt_lock);
                        g_wake_requested = 1;
                    } else {
                        g_screen_dirty = true; /* no second wake, but the Restart remote page shows the source */
                        strncpy(s_last_dock_psrc, psrc, sizeof(s_last_dock_psrc) - 1);
                    }
                }
            }
            fclose(fpsrc);
        }

        if (!g_screen_on) {
            bool is_docked = is_remote_docked();
            uint64_t now_ms = get_monotonic_ms();  /* holds */
            uint64_t boot_ms = get_boot_ms();      /* time since the blank, suspends included */
            uint64_t standby_s = (s_last_blank_time_ms > 0) ? (boot_ms - s_last_blank_time_ms) / 1000 : 0;

            if (is_docked) {
                usleep(300000);
            } else {
                read_remote_battery();
                if (g_is_syncing_config || g_is_ota_updating) {
                    usleep(500000); /* a transfer that started with the screen off: suspend after it */
                } else if (now_ms < g_suspend_hold_until_ms) {
                    usleep(200000); /* awake after an alarm until the battery report went out */
                } else if (remote_deep_standby_due(standby_s)) {
                    if (remote_should_suspend(standby_s, now_ms) && still_idle_for_suspend()) {
                        log_power_debug("[*] Standby time %llus reached deep standby (%s), suspending to RAM...\n",
                                        (unsigned long long)standby_s, g_deep_standby_min < 0 ? "at once" : "timeout");
                        enter_kernel_suspend();
                        usleep(100000);
                    } else {
                        usleep(500000);
                    }
                } else {
                    /* Light Standby: stay in Linux userspace, CPU idle in WFI, touch/gyro active */
                    usleep(200000);
                }
            }

            if (boot_ms - last_standby_heartbeat_ms >= 300000) {
                last_standby_heartbeat_ms = boot_ms;
                read_remote_battery();
                char cstat[96];
                get_cpu_freq_status(cstat, sizeof(cstat));
                uint64_t elapsed_s = s_last_blank_time_ms > 0 ? (boot_ms - s_last_blank_time_ms) / 1000 : 0;
                log_power_debug("[HEARTBEAT in STANDBY] Slept %llus | Batt: %dmV, %d%%, %s (chg=%d) | CPU: %s\n",
                                (unsigned long long)elapsed_s,
                                g_battery_info.voltage_mv, g_battery_info.percent,
                                g_battery_info.powersource, g_battery_info.charging, cstat);
            }
        } else {
            usleep(200000);
            last_standby_heartbeat_ms = 0;
        }
        if (g_wake_requested) {
            g_wake_requested = 0;
            reset_idle_timer();
        }
        if (g_timeout_seconds > 0 && g_screen_on) {
            time_t now = time(NULL);
            if (now - g_last_activity_time > g_timeout_seconds) {
                /* Blanking suspends a battery-powered remote, which would kill the transfer, stop
                 * the pairing requests, hide the switch overlay or cut a held key's repeats */
                if (remote_suspend_blocked()) {
                    reset_idle_timer();
                } else {
                    printf("[*] Idle timeout reached (%ds), blanking display\n", g_timeout_seconds);
                    if (fb_fade_out_and_blank()) flush_activity_usage();
                }
            }
        }
    }
    return NULL;
}

/* A wake holds g_render_mutex through the unblank (150 ms with the 6.18 panel driver) and only then
 * sets g_screen_on. A second thread that wakes the screen meanwhile waits for it here: waking it
 * once more would light the panel before the first frame, and re-sync the radio behind a key. */
static bool lit_by_another_thread(void) {
    pthread_mutex_lock(&g_render_mutex);
    bool on = g_screen_on;
    pthread_mutex_unlock(&g_render_mutex);
    return on;
}

void reset_idle_timer(void) {
    g_last_activity_time = time(NULL);
    if (!g_screen_on && !lit_by_another_thread()) {
        fb_set_blank(false); /* re-syncs the radio too */
        render_screen();
    }
}

/* A hard key pressed while the screen is off goes to the Hub before the screen is lit: the unblank
 * (display, backlight, battery reading, flight recorder) and the first frame
 * take far longer than the key, and all of it used to run before the key was sent.
 * remote_key_wake_radio() is the part the key needs: the idle timer and the radio. The caller
 * then handles the key and calls remote_key_wake_screen(). */
void remote_key_wake_radio(void) {
    g_last_activity_time = time(NULL);
    /* The screen still counts as off while the key is handled: the power thread must not start a
     * suspend under it */
    uint64_t now = get_monotonic_ms();
    if (g_suspend_hold_until_ms < now + REMOTE_KEY_WAKE_HOLD_MS) g_suspend_hold_until_ms = now + REMOTE_KEY_WAKE_HOLD_MS;
    rf_wake_for_key();
}

void remote_key_wake_screen(void) {
    if (g_screen_on || lit_by_another_thread()) return; /* or the key itself did (a navigation key) */
    fb_set_blank(false);     /* its radio re-sync is skipped: the one for the key is a moment old */
    g_screen_dirty = true;   /* drawn by the main loop, after the key events that are waiting */
}

static void write_sysfs_int(const char *path, int value) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%d\n", value);
    if (write(fd, buf, n) < 0) {}
    close(fd);
}

/* As stock: the sensor runs only while tilt wake is on and is powered down otherwise */
void init_gyro_interrupt(void) {
    int rate = g_gyro_enabled ? GYRO_DATA_RATE_ON : 0;
    write_sysfs_int(GYRO_DATA_RATE_SYS, rate);
    write_sysfs_int(GYRO_INT1_THRESHOLD_SYS, GYRO_INT1_THRESHOLD);
    write_sysfs_int(GYRO_INT1_DURATION_SYS, GYRO_INT1_DURATION);
    printf("[+] Accelerometer INT1 configured (data_rate=0x%02x, thresh=%d, dur=%d)\n",
           rate, GYRO_INT1_THRESHOLD, GYRO_INT1_DURATION);
}

/* The watchdog is opened, fed and closed from the main loop, the power manager thread and the
 * RF thread (enter_kernel_suspend runs on all three). The driver allows one open: without the
 * lock two threads could both open it after a resume, the second (EBUSY, -1) overwrite the fd
 * of the first, and the device stay open with nobody feeding it until the board resets. */
static pthread_mutex_t s_wdt_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_wdt_fd = -1;
static uint64_t s_last_wdt_ping_ms = 0;

#define REMOTE_WDT_TIMEOUT_S 60

static void remote_wdt_ping_locked(void) {
    if (s_wdt_fd >= 0) {
        uint64_t now_ms = get_monotonic_ms();
        if (s_last_wdt_ping_ms == 0 || (now_ms - s_last_wdt_ping_ms >= 5000)) {
            write(s_wdt_fd, "\0", 1);
            s_last_wdt_ping_ms = now_ms;
        }
    }
}

void remote_wdt_init(void) {
    pthread_mutex_lock(&s_wdt_lock);
    if (s_wdt_fd < 0) {
        /* O_CLOEXEC: dropbear and the other helpers started with system() must not inherit the
         * watchdog. A child holding it keeps the device open after remote_ui stops, so nothing
         * else can open it to feed it and the board resets when the timeout runs out. */
        int fd = open("/dev/watchdog", O_WRONLY | O_CLOEXEC);
        if (fd >= 0) {
            s_wdt_fd = fd;
            /* The remote's DaVinci driver resets after 10 s without a write and ignores
             * WDIOC_SETTIMEOUT; remote_wdt_ping writes every 5 s. Ask for more anyway and log the
             * timeout the driver reports. */
            int timeout = REMOTE_WDT_TIMEOUT_S;
            if (ioctl(s_wdt_fd, WDIOC_SETTIMEOUT, &timeout) != 0) {
                timeout = 0;
                if (ioctl(s_wdt_fd, WDIOC_GETTIMEOUT, &timeout) != 0) timeout = 0;
            }
            if (timeout > 0) {
                printf("[+] Hardware watchdog (/dev/watchdog) armed with %ds timeout\n", timeout);
            } else {
                printf("[+] Hardware watchdog (/dev/watchdog) armed (driver default timeout)\n");
            }
            remote_wdt_ping_locked();
        } else {
            printf("[!] Hardware watchdog not armed: open(/dev/watchdog) failed: %s\n", strerror(errno));
        }
    }
    pthread_mutex_unlock(&s_wdt_lock);
}

void remote_wdt_ping(void) {
    pthread_mutex_lock(&s_wdt_lock);
    remote_wdt_ping_locked();
    pthread_mutex_unlock(&s_wdt_lock);
}

void remote_hardware_cleanup(void) {
    flush_activity_usage();
    printf("[+] Cleaning up hardware resources...\n");
    remote_wdt_close();
    if (g_touch_fd >= 0) { ioctl(g_touch_fd, EVIOCGRAB, 0); close(g_touch_fd); g_touch_fd = -1; }
    if (g_gyro_fd >= 0)  { ioctl(g_gyro_fd, EVIOCGRAB, 0);  close(g_gyro_fd);  g_gyro_fd = -1; }
    if (g_rf_fd >= 0)    { close(g_rf_fd); g_rf_fd = -1; }
    if (g_btn_fd >= 0)   { close(g_btn_fd); g_btn_fd = -1; }
    if (g_fb_mem)        { munmap(g_fb_mem, g_fb_size); g_fb_mem = NULL; }
    if (g_fb_fd >= 0)    { close(g_fb_fd); g_fb_fd = -1; }
}

void remote_wdt_close(void) {
    pthread_mutex_lock(&s_wdt_lock);
    if (s_wdt_fd >= 0) {
        close(s_wdt_fd);
        s_wdt_fd = -1;
        s_last_wdt_ping_ms = 0;
    }
    pthread_mutex_unlock(&s_wdt_lock);
}

