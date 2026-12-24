#include "hub_led.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "atomic_file.h"
#include "hub_mqtt.h"

/* The Hub's steady light in hub_daemon (docs/HUB_LED.md): the led_mode colour, or off while the
 * night window of the settings (led_night_*) is on. Written to the light unless pairing, an OTA or
 * an update owns it (HUB_LED_BUSY_FILE), and always to HUB_LED_STEADY_FILE, which those put back
 * when they are done. The window needs a set clock: before hub_sntp set it, the light stays on. */

#define CLOCK_SET_AFTER 1704067200 /* 2024-01-01: an earlier clock was never set */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_mode[32] = HUB_LED_DEFAULT_MODE;
static int s_ack = 0;
static int s_night_on = 0, s_start = -1, s_end = -1;
static int s_shown = -1;   /* the steady value last applied */
static int s_night = 0;    /* whether the window held it off then */
static time_t s_last_check = 0;

/* The value for now, and whether the night window decides it. Under s_lock. */
static int steady_locked(int *night) {
    int value = hub_led_mode_value(s_mode);
    *night = 0;
    time_t now = time(NULL);
    if (s_night_on && now > CLOCK_SET_AFTER) {
        struct tm lt;
        tzset(); /* apply_hub_settings sets TZ */
        if (localtime_r(&now, &lt) && hub_led_in_window(s_start, s_end, lt.tm_hour * 60 + lt.tm_min)) {
            *night = 1;
            value = HUB_LED_OFF;
        }
    }
    return value;
}

/* Applies the value for now; force: also when it did not change (a new setting). Under s_lock
 * from the choice to the write, so a settings save and the tick cannot write out of order. */
static void apply(int force) {
    pthread_mutex_lock(&s_lock);
    int night = 0;
    int value = steady_locked(&night);
    int changed = value != s_shown || night != s_night;
    if (changed || force) {
        s_shown = value;
        s_night = night;
        hub_led_set_base_mode(value, s_ack);
        char line[8];
        snprintf(line, sizeof(line), "%d\n", value);
        /* only where the light is (not on a PC running the host tests) */
        if (access(HUB_LED_SYSFS, W_OK) == 0) atomic_file_write_str(HUB_LED_STEADY_FILE, line);
        if (!hub_led_busy_active()) hub_led_write(value);
    }
    pthread_mutex_unlock(&s_lock);
    if (changed || force) hub_mqtt_publish_led();
}

void hub_led_configure(const char *mode, int ack, int night_enabled, const char *night_start, const char *night_end) {
    pthread_mutex_lock(&s_lock);
    snprintf(s_mode, sizeof(s_mode), "%s", mode && mode[0] ? mode : HUB_LED_DEFAULT_MODE);
    s_ack = ack ? 1 : 0;
    s_start = hub_led_hhmm(night_start);
    s_end = hub_led_hhmm(night_end);
    s_night_on = night_enabled && s_start >= 0 && s_end >= 0 && s_start != s_end;
    pthread_mutex_unlock(&s_lock);
    apply(1);
}

void hub_led_tick(void) {
    time_t now = time(NULL);
    if (now >= s_last_check && now - s_last_check < 15) return; /* the window moves by the minute */
    s_last_check = now;
    apply(0);
}

int hub_led_night_now(void) {
    pthread_mutex_lock(&s_lock);
    int night = s_night;
    pthread_mutex_unlock(&s_lock);
    return night;
}
