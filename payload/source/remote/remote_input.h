#ifndef HARMONY_REMOTE_INPUT_H
#define HARMONY_REMOTE_INPUT_H

#include "remote_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* While a key that goes to the Hub is down, a hold frame follows the press after this long and
 * then at this rate (the stock remote's timing) */
#define KEY_HOLD_INTERVAL_MS 300

extern uint16_t g_held_rf_code;
extern pthread_mutex_t g_repeat_mutex;
extern pthread_cond_t g_repeat_cond;
/* Snapshot of a currently held physical key (false if none is held). */
bool remote_held_key_info(uint16_t *code_out, uint64_t *held_ms_out, unsigned *ticks_out);

int find_touchscreen_fd(void);
void handle_screen_touch_tap(int x, int y);
/* A pulse of g_haptic_ms (the Vibration setting; none at 0): on-screen
   buttons that send a command and the capacitive keys */
void remote_haptic_tap(void);
uint16_t linux_to_harmony_rf_key(int code);
#define PAIR_COMBO_HOLD_MS 3000

/* A fresh physical OK press confirms a pending touchscreen activity
 * switch or power-off tile. True means the key was consumed locally. */
bool remote_confirm_touchscreen_ok(int code, int value);

void handle_navigation_key(int code, int value);
void pair_combo_key_event(int code, int value);
bool pair_combo_active(void);
bool pair_combo_check(uint64_t now_ms);
void *key_repeat_thread(void *arg);
/* Release of a key whose press went out over RF: clears the held key and sends the release.
 * Returns false (and does nothing) when the key is not the held one. */
bool remote_release_held_rf_key(int code);
/* A hard key, or the capacitive Activities / Devices key, is down now (asked from the kernel, so
 * a release that was never read cannot leave it set). A key down for more than
 * KEY_HELD_AWAKE_MAX_MS no longer counts: a key pressed in a sofa cushion must not drain the
 * battery. */
bool remote_key_held(void);
/* A key release was read: the next hold counts from its own press, not from an earlier hold
 * that no idle check saw end */
void remote_key_held_reset(void);
/* The kernel says this hard key is down now */
bool remote_hard_key_down(int code);

/* A key that starts or stops an activity, or opens Help or the Sleep Timer, in the button list the
 * Hub pushed (atype 0x02 to 0x04, RF_ATYPE_SLEEP_MENU); NULL when the Hub maps the key. A Help or
 * Sleep Timer key counts in its own activity only. */
const activity_trigger_btn_t *remote_key_trigger(uint16_t rf_code);
/* The press of such a key: Help, the Sleep Timer, or the switch, with the Confirm activity question when it is on
 * (a second press of the same key within 4 s, or OK, confirms) */
void remote_key_trigger_press(const activity_trigger_btn_t *trig, uint16_t rf_code);
/* A key going down and up on the remote, from a hard key, the number pad or the gesture screen:
 * a trigger acts on the press, any other key goes to the Hub. remote_key_down() returns true when
 * the key went to the Hub and is now held (hold frames follow until remote_key_up()). */
bool remote_key_down(uint16_t rf_code);
void remote_key_up(uint16_t rf_code);
/* A press and a release at once (a tap): the Hub sends the command once */
void remote_key_tap(uint16_t rf_code);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_INPUT_H */
