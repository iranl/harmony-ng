#ifndef HARMONY_REMOTE_POWER_H
#define HARMONY_REMOTE_POWER_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

extern volatile sig_atomic_t g_wake_requested;
extern char g_timezone_str[64];

void set_backlight_level(int level);
bool is_remote_docked(void);
bool remote_gyro_wake_allowed(void);
/* The power source read now (cradle, a computer's USB port or a wall charger), for the reboot
 * decision: is_remote_docked() also counts the debounced charging flag, which stays set for
 * seconds after the remote leaves the cradle, and a reboot on battery switches the remote off */
bool remote_on_external_power(void);
/* Sets the wall clock (TIME_SYNC from the Hub, the RTC at start) and restarts the screen idle
 * timer with it: that timer runs on the wall clock, so a step would blank the screen at once or
 * keep it on for as long as the step */
void remote_set_clock(time_t epoch);
/* A pairing, an activity switch, a config sync or an RF update is running, or a key is held
 * (remote_key_held(), a swipe's key: gestures_key_held(), or a screen button:
 * screen_btn_keeps_awake()): no suspend (from any path) and no idle blank while it does */
bool remote_suspend_blocked(void);
/* SIGUSR2 asks for an immediate deep standby; the power thread does it */
extern volatile sig_atomic_t g_deep_sleep_requested;
void get_cpu_freq_status(char *out, size_t max_len);
bool is_night_time(void);
void fb_set_blank(bool blank);
/* Screen fades: a wake (fb_set_blank(false) with the screen off) keeps the backlight dark until
 * the first frame is shown, then fades it up over BL_FADE_IN_MS; the idle blank fades it down over
 * BL_FADE_OUT_MS first. set_backlight_level() is immediate and stops a fade in progress. */
#define BL_FADE_IN_MS   120
#define BL_FADE_OUT_MS  500
#define BL_FADE_BACK_MS 150 /* activity during the fade down: back up this fast */
/* Fades the backlight to a level (1..5, 0 = dark) on the backlight thread; returns at once */
void backlight_fade_to(int level, int ms);
/* A frame has been shown (fb_present()): a wake's fade up may start */
void backlight_frame_shown(void);
/* The level last written to the backlight (0..31) */
int backlight_current_raw(void);
/* The idle blank: fades the backlight down, then blanks. Activity during the fade (a touch, a
 * key, a wake request) stops it and fades back up: returns false, the screen stays on */
bool fb_fade_out_and_blank(void);
/* Set while fb_fade_out_and_blank() fades: a touch then only keeps the screen on */
extern volatile bool g_screen_fading_out;
bool read_usb_hardware_connected(bool *connected);
bool is_usb_hardware_connected(void);
void read_remote_battery(void);
/* At the start, before the first reading: go on from the percentage of the run before */
void restore_remote_battery(void);
extern const char *g_batt_state_file; /* REMOTE_BATT_STATE_FILE; a test sets its own */
time_t ui_wall_time(void);
void stop_usbeth_and_dropbear(void);
void start_usbeth_and_dropbear(void);
void enter_kernel_suspend(void);
/* What a deep standby writes to /sys/power/state */
#define REMOTE_SLEEP_STATE "mem"
/* The state every flight recorder line ends with (remote_flightlog.h): battery, screen, activity,
 * what is in progress, RF link and the age of the last Hub frame */
void remote_flightlog_context(char *buf, size_t buf_sz);
/* Deep standby (suspend to RAM, on battery) is due after the screen has been off this long:
 * the deep_standby setting, -1 = at once (2 s, time for a key release and its ACK), 0 = never */
#define REMOTE_SUSPEND_AT_ONCE_S 2
bool remote_deep_standby_due(uint64_t standby_s);
/* The whole suspend decision with the screen off: never when docked, on USB or charging (the
 * remote stays reachable for RF wake, config pushes and RF updates), never while
 * remote_suspend_blocked() or an alarm-wake hold, and only on battery once deep standby is due */
bool remote_should_suspend(uint64_t standby_s, uint64_t now_ms);
/* After an alarm wake the remote stays up until it has reported its battery (or this long),
 * then suspends again: without it a sleeping remote never reported */
#define REMOTE_ALARM_WAKE_HOLD_MS 8000ULL
extern uint64_t g_suspend_hold_until_ms;
/* A hard key pressed with the screen off: radio first (remote_key_wake_radio), then the caller
 * handles the key, then the screen (remote_key_wake_screen). No suspend starts for this long
 * after the key, although the screen is still off while the key is handled. */
#define REMOTE_KEY_WAKE_HOLD_MS 1000ULL
void remote_key_wake_radio(void);
void remote_key_wake_screen(void);
/* Called after a battery report went out: an alarm-wake hold can end now */
void remote_power_report_sent(void);
/* After a resume from suspend to RAM that lasted suspended_ms: fresh battery samples, the next
 * reading counts as rested when the suspend was long enough, and a battery report is requested */
void remote_power_resumed(uint64_t suspended_ms);
void trigger_manual_suspend_to_ram(void);
void *power_manager(void *arg);
void set_msp430_rtc(uint32_t epoch_sec);
void sync_time_from_rtc(void);
void expand_timezone(const char *in, char *out, size_t out_sz);
void sig_wake_handler(int sig);
void sig_deep_sleep_handler(int sig);
void init_gyro_interrupt(void);
void remote_wdt_init(void);
void remote_wdt_ping(void);
void remote_wdt_close(void);
/* Saves the usage counts, closes the watchdog and releases the input, RF and framebuffer
 * devices: before the process ends or restarts itself */
void remote_hardware_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_POWER_H */
