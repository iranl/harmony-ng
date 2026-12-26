#ifndef HARMONY_HUB_LED_H
#define HARMONY_HUB_LED_H

/* Front light of the Hub, driven by the Pimento input driver. Writing a value
 * selects a colour or a blink pattern; the driver does the blinking.
 *
 * A value holds one mode for each colour: red in bits 0-1 and green in bits 2-3.
 * Red and green on together show amber. When both flash at the same rate they
 * flash out of phase, so the light alternates red and green and never flashes
 * amber. When the two modes differ and neither is off, a fast flash turns off
 * and a slow flash turns solid: HUB_LED(HUB_LED_SLOW, HUB_LED_SOLID) shows amber
 * and HUB_LED(HUB_LED_FAST, HUB_LED_SOLID) green. That rule comes from trying all
 * 16 values on a Hub, so only the ten states named below are used. */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The three paths: tests/hub_harness.py builds with its own */
#ifndef HUB_LED_SYSFS
#define HUB_LED_SYSFS "/sys/class/input/input0/led"
#endif
#ifndef HUB_LED_BUSY_FILE
#define HUB_LED_BUSY_FILE "/tmp/hub_led_busy"
#endif
/* Pairing and OTA own the LED temporarily; ignore a stale flag older than 5 minutes. */
#define HUB_LED_BUSY_STALE_SEC 300

/* A colour's mode */
#define HUB_LED_UNLIT 0
#define HUB_LED_SOLID 1
#define HUB_LED_FAST  2   /* fast flash */
#define HUB_LED_SLOW  3   /* slow flash */

#define HUB_LED(red, green) ((red) | ((green) << 2))

#define HUB_LED_OFF        HUB_LED(HUB_LED_UNLIT, HUB_LED_UNLIT)  /* 0 */
#define HUB_LED_RED        HUB_LED(HUB_LED_SOLID, HUB_LED_UNLIT)  /* 1 */
#define HUB_LED_RED_FAST   HUB_LED(HUB_LED_FAST, HUB_LED_UNLIT)   /* 2 */
#define HUB_LED_RED_SLOW   HUB_LED(HUB_LED_SLOW, HUB_LED_UNLIT)   /* 3 */
#define HUB_LED_GREEN      HUB_LED(HUB_LED_UNLIT, HUB_LED_SOLID)  /* 4 */
#define HUB_LED_AMBER      HUB_LED(HUB_LED_SOLID, HUB_LED_SOLID)  /* 5 */
#define HUB_LED_GREEN_FAST HUB_LED(HUB_LED_UNLIT, HUB_LED_FAST)   /* 8 */
#define HUB_LED_ALT_FAST   HUB_LED(HUB_LED_FAST, HUB_LED_FAST)    /* 10: red and green alternating, very fast */
#define HUB_LED_GREEN_SLOW HUB_LED(HUB_LED_UNLIT, HUB_LED_SLOW)   /* 12 */
#define HUB_LED_ALT_SLOW   HUB_LED(HUB_LED_SLOW, HUB_LED_SLOW)    /* 15: red and green alternating, slow */

/* What each state means (docs/HUB_LED.md is the table people read; keep the two the same).
 * The light is dark from power on until rc.sh loads the driver: a new root file system that
 * init writes at that point, and a factory reset's erase, happen in the dark. */
#define HUB_LED_STARTING      HUB_LED_GREEN_SLOW /* rc.sh: the system starts, until hub_daemon runs */
#define HUB_LED_WRITING       HUB_LED_ALT_FAST   /* flash is written (update, install, deploy): do not unplug */
#define HUB_LED_WORKING       HUB_LED_ALT_SLOW   /* an install prepares (services stopped), a remote's OTA */
#define HUB_LED_PAIRING       HUB_LED_GREEN_FAST /* a remote pairs */
#define HUB_LED_FAILED        HUB_LED_RED_SLOW   /* failed: pairing (5 s), or no Hub service started (rescue) */
#define HUB_LED_FACTORY_RESET HUB_LED_RED_FAST   /* Pair button held at power on: the data is erased */

/* The light hub_daemon shows when nothing else owns it: the led_mode colour, or off in the night
 * window. hub_rf and update.sh put this back after they used the light (led_mode when missing). */
#ifndef HUB_LED_STEADY_FILE
#define HUB_LED_STEADY_FILE "/tmp/hub_led_steady"
#endif

#define HUB_LED_DEFAULT_MODE "green"

/* Maps a led_mode setting to a driver value. led_mode is a solid colour or off;
 * the flashing states belong to Hub events. "always_on" was the default before
 * the light had a colour setting, so it maps to the default colour, as do the
 * old flashing values. */
static inline int hub_led_mode_value(const char *mode) {
    if (!mode || !mode[0]) return HUB_LED_GREEN;
    if (strcasecmp(mode, "off") == 0 || strcasecmp(mode, "always_off") == 0) return HUB_LED_OFF;
    if (strcasecmp(mode, "red") == 0) return HUB_LED_RED;
    if (strcasecmp(mode, "amber") == 0 || strcasecmp(mode, "orange") == 0) return HUB_LED_AMBER;
    return HUB_LED_GREEN;
}

/* The name of a led_mode as the app and Home Assistant show it: green, amber, red or off (the
 * old names, always_on and always_off among them, as hub_led_mode_value() reads them) */
static inline const char *hub_led_mode_name(const char *mode) {
    switch (hub_led_mode_value(mode)) {
    case HUB_LED_OFF: return "off";
    case HUB_LED_RED: return "red";
    case HUB_LED_AMBER: return "amber";
    default: return "green";
    }
}

/* "HH:MM" (00:00 to 23:59) as minutes after midnight, -1 for anything else */
static inline int hub_led_hhmm(const char *t) {
    if (!t || strlen(t) != 5 || t[2] != ':') return -1;
    for (int i = 0; i < 5; i++) {
        if (i != 2 && (t[i] < '0' || t[i] > '9')) return -1;
    }
    int h = (t[0] - '0') * 10 + (t[1] - '0'), m = (t[3] - '0') * 10 + (t[4] - '0');
    return h < 24 && m < 60 ? h * 60 + m : -1;
}

/* now (minutes after midnight) is in the night window from start to end: it may pass midnight
 * (22:00 to 07:00); the start minute is in it, the end minute is not; start == end: never */
static inline int hub_led_in_window(int start, int end, int now) {
    if (start < 0 || end < 0 || start == end) return 0;
    return start < end ? now >= start && now < end : now >= start || now < end;
}

/* The steady light hub_daemon last chose (HUB_LED_STEADY_FILE), -1 when there is none */
static inline int hub_led_steady_read(void) {
    char buf[8] = { 0 };
    int fd = open(HUB_LED_STEADY_FILE, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0 || buf[0] < '0' || buf[0] > '9') return -1;
    int v = buf[0] - '0';
    if (buf[1] >= '0' && buf[1] <= '9') v = v * 10 + (buf[1] - '0');
    return v <= 15 ? v : -1;
}

static inline void hub_led_write(int value) {
    int fd = open(HUB_LED_SYSFS, O_WRONLY);
    if (fd < 0) return;
    char buf[8];
    int n = snprintf(buf, sizeof(buf), "%d\n", value);
    ssize_t w = write(fd, buf, (size_t)n);
    (void)w;
    close(fd);
}

static inline int hub_led_busy_active(void) {
    struct stat st;
    if (stat(HUB_LED_BUSY_FILE, &st) != 0) return 0;
    time_t now = time(NULL);
    if (now > st.st_mtime && (now - st.st_mtime) > HUB_LED_BUSY_STALE_SEC) return 0;
    return 1;
}

/* Configured steady Hub LED mode (hub_led.h value), opt-in ack flag, and dark ack blink. */
void hub_led_set_base_mode(int value, int ack_enabled);
void hub_led_pulse_ack(void);

/* hub_daemon (hub_led_night.c): the led_mode colour and the night window from the settings,
 * applied now; hub_led_tick() follows the clock into and out of the window. */
void hub_led_configure(const char *mode, int ack, int night_enabled, const char *night_start, const char *night_end);
void hub_led_tick(void);
/* 1 while the night window keeps the light off */
int hub_led_night_now(void);

#endif /* HARMONY_HUB_LED_H */
