#include "remote_input.h"
#include "remote_plugin_app.h"
#include "remote_fb.h"
#include "remote_power.h"
#include "remote_config.h"
#include "remote_rf.h"
#include "remote_ui.h"
#include "remote_transition.h"
#include "remote_ui_scroll.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <linux/input.h>

uint16_t g_held_rf_code = 0;
static uint64_t s_held_rf_since_ms = 0;
static unsigned s_held_rf_ticks = 0;
pthread_mutex_t g_repeat_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_repeat_cond = PTHREAD_COND_INITIALIZER;

bool remote_held_key_info(uint16_t *code_out, uint64_t *held_ms_out, unsigned *ticks_out) {
    uint16_t code;
    uint64_t since;
    unsigned ticks;
    pthread_mutex_lock(&g_repeat_mutex);
    code = g_held_rf_code;
    since = s_held_rf_since_ms;
    ticks = s_held_rf_ticks;
    pthread_mutex_unlock(&g_repeat_mutex);
    if (code == 0) return false;
    if (code_out) *code_out = code;
    if (held_ms_out) {
        uint64_t now = get_monotonic_ms();
        *held_ms_out = (since && now >= since) ? (now - since) : 0;
    }
    if (ticks_out) *ticks_out = ticks;
    return true;
}

uint16_t linux_to_harmony_rf_key(int code) {
    switch (code) {
        /* Activities & Power */
        case 116: return 0x01EC; /* KEY_POWER -> PowerOffActivity */

        /* Navigation */
        case 103: return 0x0052; /* KEY_UP -> DirectionUp */
        case 108: return 0x0051; /* KEY_DOWN -> DirectionDown */
        case 105: return 0x0050; /* KEY_LEFT -> DirectionLeft */
        case 106: return 0x004F; /* KEY_RIGHT -> DirectionRight */
        case 352:
        case 28:  return 0x0058; /* KEY_OK / ENTER -> Select */
        case 174: return 0x0094; /* KEY_EXIT -> Exit */
        case 158: return 0x0225; /* KEY_BACK -> Back */
        case 139:
        case 127: return 0x0065; /* KEY_MENU / COMPOSE -> Menu */
        case 358: return 0x01FF; /* KEY_INFO -> Info */
        case 395: return 0x008D; /* KEY_LIST -> Guide */
        case 389: return 0x009A; /* KEY_ORIGINAL -> Dvr */

        /* Volume & Channel */
        case 115: return 0x00E9; /* KEY_VOLUMEUP -> VolumeUp */
        case 114: return 0x00EA; /* KEY_VOLUMEDOWN -> VolumeDown */
        case 113: return 0x00E2; /* KEY_MUTE -> VolumeMute */
        case 402: return 0x009C; /* KEY_CHANNELUP -> ChannelUp */
        case 403: return 0x009D; /* KEY_CHANNELDOWN -> ChannelDown */
        case 412: return 0x0224; /* KEY_PREVIOUS -> PrevChannel */

        /* Transport / Playback */
        case 207: return 0x00B0; /* KEY_PLAY -> Play */
        case 119: return 0x00B1; /* KEY_PAUSE -> Pause */
        case 167: return 0x00B2; /* KEY_RECORD -> Record */
        case 159: return 0x00B3; /* KEY_FORWARD -> FastForward */
        case 168: return 0x00B4; /* KEY_REWIND -> Rewind */
        case 128: return 0x00B7; /* KEY_STOP -> Stop */

        /* Color Buttons */
        case 398: return 0x01F7; /* KEY_RED -> Red */
        case 399: return 0x01F6; /* KEY_GREEN -> Green */
        case 400: return 0x01F5; /* KEY_YELLOW -> Yellow */
        case 401: return 0x01F4; /* KEY_BLUE -> Blue */

        /* Home Automation */
        case 148: return 0x0FF2; /* KEY_PROG1 -> Light On */
        case 149: return 0x0FF3; /* KEY_PROG2 -> Light Off */
        case 202: return 0x0FF4; /* KEY_PROG3 -> Plug On */
        case 203: return 0x0FF5; /* KEY_PROG4 -> Plug Off */
        case 78:  return 0x0FF0; /* KEY_KPPLUS -> RockerUp */
        case 74:  return 0x0FF1; /* KEY_KPMINUS -> RockerDown */

        default:  return 0;
    }
}

bool remote_release_held_rf_key(int code) {
    uint16_t rf_code = linux_to_harmony_rf_key(code);
    if (rf_code == 0) return false;
    bool held = false;
    pthread_mutex_lock(&g_repeat_mutex);
    if (g_held_rf_code == rf_code) {
        g_held_rf_code = 0; /* stops the hold repeats */
        s_held_rf_since_ms = 0;
        s_held_rf_ticks = 0;
        held = true;
    }
    pthread_mutex_unlock(&g_repeat_mutex);
    if (held) {
        rf_send_button_event(rf_code, 0);
        g_screen_dirty = true;
    }
    return held;
}

const activity_trigger_btn_t *remote_key_trigger(uint16_t rf_code) {
    for (int t = 0; t < g_act_trigger_count; t++) {
        /* A Help or Sleep Timer key counts in its own activity; elsewhere the Hub maps the key */
        if ((g_act_triggers[t].atype == 0x04 || g_act_triggers[t].atype == RF_ATYPE_SLEEP_MENU) &&
            strcmp(g_act_triggers[t].target_act_id, g_active_activity_id) != 0) continue;
        if ((g_act_triggers[t].rf_key_code != 0 && g_act_triggers[t].rf_key_code == rf_code) ||
            strcasecmp(g_act_triggers[t].button_name, rf_short_button_name(rf_code)) == 0) {
            return &g_act_triggers[t];
        }
    }
    return NULL;
}

static uint16_t s_suppressed_up_code = 0;

/* activity: the key acts on activities (a trigger), so the browsed device's confirm keys do not count */
static bool confirm_rf_key_if_needed(uint16_t rf_code, bool activity) {
    if (!(activity ? rf_activity_key_requires_confirm(rf_code) : rf_key_requires_confirm(rf_code))) return true;
    uint64_t now = get_monotonic_ms();
    if (g_confirm_pending_rf_code == (int)rf_code && now < g_confirm_pending_rf_deadline_ms) {
        g_confirm_pending_rf_code = 0;
        g_confirm_pending_rf_deadline_ms = 0;
        show_notice(NULL, 0);
        return true;
    }
    g_confirm_pending_rf_code = (int)rf_code;
    g_confirm_pending_rf_deadline_ms = now + 4000;
    s_suppressed_up_code = rf_code;
    show_notice(tr(STR_PRESS_AGAIN_TO_CONFIRM), 4000);
    render_screen();
    return false;
}

/* Off while no activity runs: the first press arms, a second press of the same key (or OK) within
 * 4 s confirms, whatever the key's own confirm rule */
static bool confirm_off_resend(uint16_t rf_code) {
    uint64_t now = get_monotonic_ms();
    if (g_confirm_pending_rf_code == (int)rf_code && now < g_confirm_pending_rf_deadline_ms) {
        g_confirm_pending_rf_code = 0;
        g_confirm_pending_rf_deadline_ms = 0;
        show_notice(NULL, 0);
        return true;
    }
    g_confirm_pending_rf_code = (int)rf_code;
    g_confirm_pending_rf_deadline_ms = now + 4000;
    s_suppressed_up_code = rf_code;
    show_notice(tr(STR_PRESS_AGAIN_TO_RESEND_OFF), 4000);
    render_screen();
    return false;
}

void remote_key_trigger_press(const activity_trigger_btn_t *trig, uint16_t rf_code) {
    if (trig->atype == 0x04) {
        ui_help_start();
        g_screen_dirty = true;
        return;
    }
    if (trig->atype == RF_ATYPE_SLEEP_MENU) {
        ui_sleep_open();
        g_screen_dirty = true;
        return;
    }
    const char *target_id = trig->atype == 0x03 ? "-1" : trig->target_act_id;
    if (strcmp(g_active_activity_id, target_id) == 0) {
        if (strcmp(target_id, "-1") == 0) {
            /* Off while off (#534): a second press within 4 s asks the Hub to send the power
             * offs again (a missed infrared power off can be retried) */
            if (confirm_off_resend(rf_code)) trigger_power_off_resend();
            return;
        }
        show_notice("Activity already active", 2000);
        g_screen_dirty = true;
        return;
    }

    if (!confirm_rf_key_if_needed(rf_code, true)) return;

    const char *target_name = "PowerOff";
    if (strcmp(target_id, "-1") != 0) {
        for (int a = 0; a < g_activity_count; a++) {
            if (strcmp(g_activities[a].id, target_id) == 0) {
                target_name = g_activities[a].name;
                break;
            }
        }
    }
    trigger_activity_switch(target_id, target_name);
}

bool remote_key_down(uint16_t rf_code) {
    const activity_trigger_btn_t *trig = remote_key_trigger(rf_code);
    if (trig) {
        remote_key_trigger_press(trig, rf_code);
        return false;
    }
    if (!confirm_rf_key_if_needed(rf_code, false)) return false;
    s_suppressed_up_code = 0;
    rf_send_button_event(rf_code, 1);
    pthread_mutex_lock(&g_repeat_mutex);
    g_held_rf_code = rf_code;
    s_held_rf_since_ms = get_monotonic_ms();
    s_held_rf_ticks = 0;
    pthread_cond_signal(&g_repeat_cond);
    pthread_mutex_unlock(&g_repeat_mutex);
    return true;
}

void remote_key_up(uint16_t rf_code) {
    if (s_suppressed_up_code == rf_code) {
        s_suppressed_up_code = 0;
        return;
    }
    pthread_mutex_lock(&g_repeat_mutex);
    if (g_held_rf_code == rf_code) {
        g_held_rf_code = 0;
        s_held_rf_since_ms = 0;
        s_held_rf_ticks = 0;
    }
    pthread_mutex_unlock(&g_repeat_mutex);
    rf_send_button_event(rf_code, 0);
    g_screen_dirty = true;
}

void remote_key_tap(uint16_t rf_code) {
    const activity_trigger_btn_t *trig = remote_key_trigger(rf_code);
    if (trig) {
        remote_key_trigger_press(trig, rf_code);
        return;
    }
    if (!confirm_rf_key_if_needed(rf_code, false)) return;
    /* The key goes down and up at once: the Hub sends the command once and repeats nothing */
    rf_send_button_event(rf_code, 1);
    rf_send_button_event(rf_code, 0);
}

#define KEY_HELD_AWAKE_MAX_MS (5 * 60 * 1000)
/* A held key's hold frames end after this, in every power state: a key jammed in a cushion
 * must not have the Hub repeat volume up for as long as it stays awake */
#define KEY_REPEAT_MAX_MS (60 * 1000)

static bool fd_keys_down(int fd, int only_a, int only_b) {
    if (fd < 0) return false;
    unsigned char bits[KEY_MAX / 8 + 1];
    memset(bits, 0, sizeof(bits));
    if (ioctl(fd, EVIOCGKEY(sizeof(bits)), bits) < 0) return false;
    if (only_a >= 0) return (bits[only_a / 8] & (1 << (only_a % 8))) || (bits[only_b / 8] & (1 << (only_b % 8)));
    for (size_t i = 0; i < sizeof(bits); i++)
        if (bits[i]) return true;
    return false;
}

static uint64_t s_held_since_ms; /* 0: no key down at the last look */

void remote_key_held_reset(void) {
    s_held_since_ms = 0;
}

bool remote_hard_key_down(int code) {
    return fd_keys_down(g_btn_fd, code, code);
}

bool remote_key_held(void) {
    /* The touch device also reports BTN_TOUCH: only its two capacitive keys count */
    bool down = fd_keys_down(g_btn_fd, -1, -1) || fd_keys_down(g_touch_fd, 102, 364);
    uint64_t now = get_monotonic_ms();
    if (!down) {
        s_held_since_ms = 0;
        return false;
    }
    if (s_held_since_ms == 0) s_held_since_ms = now;
    return now - s_held_since_ms <= KEY_HELD_AWAKE_MAX_MS;
}

/* Whether the press of key that began at since_ms still holds it. A second press of the same key is
 * another press: with the code alone, fast presses of Volume Up looked like one held key. */
static bool same_press_held(uint16_t key, uint64_t since_ms, bool tick) {
    pthread_mutex_lock(&g_repeat_mutex);
    bool same = g_held_rf_code == key && s_held_rf_since_ms == since_ms;
    if (same && tick) s_held_rf_ticks++;
    pthread_mutex_unlock(&g_repeat_mutex);
    return same;
}

void *key_repeat_thread(void *arg) {
    (void)arg;
    while (g_running) {
        pthread_mutex_lock(&g_repeat_mutex);
        while (g_held_rf_code == 0 && g_running) {
            pthread_cond_wait(&g_repeat_cond, &g_repeat_mutex);
        }
        if (!g_running) {
            pthread_mutex_unlock(&g_repeat_mutex);
            break;
        }
        uint16_t key = g_held_rf_code;
        uint64_t since = s_held_rf_since_ms;
        pthread_mutex_unlock(&g_repeat_mutex);

        /* The hold is the Hub's sign that the key is still down: sent KEY_HOLD_INTERVAL_MS
         * after the press and then at that rate, as the stock remote does. The Hub repeats a
         * held infrared command by itself and only needs these to go on; they were sent after
         * 450 ms and then every 150 ms, when each one was one more send of the command.
         * Counted from this press: the thread may still have slept through the one before it. */
        uint64_t slept = get_monotonic_ms() - since;
        if (slept < KEY_HOLD_INTERVAL_MS) usleep((useconds_t)(KEY_HOLD_INTERVAL_MS - slept) * 1000);

        uint64_t held_since = get_monotonic_ms();
        while (g_running && same_press_held(key, since, false)) {
            if (get_monotonic_ms() - held_since > KEY_REPEAT_MAX_MS) {
                printf("[!] Key 0x%04X held for %d s: no more hold frames until it is released\n",
                       key, KEY_REPEAT_MAX_MS / 1000);
                /* wait for the release (or another key) without sending */
                while (g_running && same_press_held(key, since, false)) usleep(KEY_HOLD_INTERVAL_MS * 1000);
                break;
            }
            if (!same_press_held(key, since, true)) break;
            g_screen_dirty = true;
            rf_send_button_event(key, 2);
            usleep(KEY_HOLD_INTERVAL_MS * 1000);
        }
    }
    return NULL;
}

/* The Synaptics Clearpad reports the touches and the capacitive Home / Favorites keys.
 * Pass 1 looks for it by name as the stock UI does (luadraws scans event0..4): the remote also
 * registers a "TPS6507x Touchscreen" that never reports anything, so a loose "touch" match on
 * the first pass could open the wrong device and leave touch and both keys dead. */
int find_touchscreen_fd(void) {
    const char *candidates[] = {
        "/dev/input/event2",
        "/dev/input/event3",
        "/dev/input/touchscreen0",
        "/dev/input/event1",
        "/dev/input/event0",
        "/dev/input/event4"
    };
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
            int fd = open(candidates[i], O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            char name[128] = {0};
            if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0) {
                bool clearpad = strstr(name, "Clearpad") || strstr(name, "clearpad");
                bool touch = strstr(name, "touch") || strstr(name, "Touch");
                if (clearpad || (pass == 1 && touch && !strstr(name, "TPS6507x"))) {
                    printf("[+] Discovered touchscreen at %s: %s (fd=%d)\n", candidates[i], name, fd);
                    return fd;
                }
            }
            close(fd);
        }
    }
    return open(TOUCH_EVENT_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

/* The Vibration setting gives a pulse where a press has no feel of its own: an on-screen button
 * that sends a command (an activity, a device or activity command) and the two capacitive keys
 * below the display. Menus, swipes and the hard keys give none, except when a long press fires:
 * the Hub recognises it and says so (RF_MSG_KEY_FEEDBACK, remote_rf_sync.c).
 *
 * The DRV2605 driver takes a command byte: 3 drives the motor for the next two bytes in ms
 * (little endian, real-time playback at full scale), which the driver stops with a timer, so
 * the write returns at once. Its effect library commands (1, 2) do not move this remote's
 * LRA motor. */
#define HAPTIC_CMD_TIMED 3

void remote_haptic_tap(void) {
    if (g_haptic_ms <= 0) return;
    int fd = open(HAPTIC_DEV, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    const uint8_t cmd[3] = { HAPTIC_CMD_TIMED, (uint8_t)(g_haptic_ms & 0xFF), (uint8_t)((g_haptic_ms >> 8) & 0xFF) };
    if (write(fd, cmd, sizeof(cmd)) != (ssize_t)sizeof(cmd)) { /* no motor: nothing to do */ }
    close(fd);
}

static void tile_clear(void) {
    g_confirm_pending_rf_code = 0;
    g_confirm_pending_rf_deadline_ms = 0;
    show_notice(NULL, 0);
}

static void tile_off(bool from_ok) {
    uint64_t now = get_monotonic_ms();
    bool pending = power_tile_pending(now);
    tile_clear();
    if (g_current_view != VIEW_ACTIVITIES || !g_theme.footer_navigation ||
        !remote_activity_running() || (from_ok && !pending)) return;
    if (!pending && rf_activity_key_requires_confirm(linux_to_harmony_rf_key(116))) {
        power_tile_arm(now + 4000);
        g_confirm_by_key = false; /* only a tap arms it */
        show_notice(tr(STR_TAP_AGAIN_TO_CONFIRM), 4000);
        render_screen();
        return;
    }
    trigger_activity_switch("-1", "PowerOff");
}

static bool stock_power_hit(int idx, int x, int y) {
    /* Only the footer List draws the running row's power icon; Grid and Carousel tiles have none. */
    if (!home_scrolls_continuously() || home_layout_is_grid()) return false;
    int top = UI_CONTENT_Y + idx * STOCK_ROW_PITCH - list_scroll_offset() + STOCK_ICON_TOP;
    return x >= STOCK_ICON_X && x < STOCK_ICON_X + STOCK_ICON_SIZE &&
           y >= UI_CONTENT_Y && y < STOCK_FOOTER_Y && y >= top && y < top + STOCK_ICON_SIZE;
}

void handle_screen_touch_tap(int x, int y) {
    reset_idle_timer();
    if (!g_screen_on) {
        fb_set_blank(false);
        render_screen();
        return;
    }
    if (!g_touch_enabled) return;
    if (g_is_switching_activity || g_is_syncing_config || g_is_ota_updating) return;

    printf("[*] Touch tap: screen x=%d, y=%d (down at %d, %d)\n", x, y, g_touch_down_x, g_touch_down_y);

    int h_thresh = (g_touch_sensitivity == 1) ? 48 : ((g_touch_sensitivity == 3) ? 28 : 38);
    int v_thresh = (g_touch_sensitivity == 1) ? 36 : ((g_touch_sensitivity == 3) ? 22 : 28);
    int tap_slop = touch_tap_slop();

    int dx = x - g_touch_down_x;
    int dy = y - g_touch_down_y;
    bool is_tap = (abs(dx) <= tap_slop && abs(dy) <= tap_slop);

    if (ui_charging_page_dismiss()) return;
    if (ui_key_hint_dismiss()) return;
    if (ui_link_panel_dismiss()) return;
    if (ui_help_active()) {
        if (is_tap) ui_help_handle_tap(x, y);
        return;
    }
    if (ui_apps_active()) {
        if (is_tap) ui_apps_handle_tap(x, y);
        return;
    }
    if (ui_sleep_active()) {
        if (is_tap) ui_sleep_handle_tap(x, y);
        else if (dx >= h_thresh && dx >= (abs(dy) * 3 / 2)) { /* left to right goes back, as elsewhere */
            ui_sleep_close();
            render_screen();
        }
        return;
    }
    if (g_menu_open) {
        if (is_tap) ui_menu_handle_tap(x, y);
        else { ui_menu_close(); render_screen(); }
        return;
    }

    if (is_tap && y < UI_CONTENT_Y) {
        header_layout_t l;
        pthread_mutex_lock(&g_render_mutex); /* measures text with the theme fonts, which a theme change frees */
        header_layout(&l);
        pthread_mutex_unlock(&g_render_mutex);
        if (!ui_footer_visible() && x < HDR_GEAR_W) {
            ui_menu_open();
            render_screen();
        } else if (x < l.link_x + l.link_w + (l.badge_x < 0 ? SEND_DOT_RESERVE + 3 : 4) || /* the send light too */
                   (l.badge_x >= 0 && y >= HDR_BADGE_Y && x < l.badge_x + l.badge_w + 3)) {
            g_link_panel_open = true;
            render_screen();
        } else if (l.update_x >= 0 && y >= HDR_STATUS_Y - 3 && x >= l.update_x - 4 && x < l.update_x + l.update_w + 4) {
            printf("[*] Touch tap on update badge -> jump to UPDATE & SYNC\n");
            g_current_view = VIEW_SETTINGS;
            g_settings_subview = SETTINGS_VIEW_UPDATE;
            g_selected_sub_item = 0;
            render_screen();
        }
        return;
    }

    if (g_theme.footer_navigation && is_tap && stock_footer_tap(x, y)) {
        render_screen();
        return;
    }
    /* Left to right goes back along the primary pages, right to left advances
     * (activities -> commands -> number pad -> favorites -> device browser -> settings) */
    if (!is_tap && abs(dx) >= h_thresh && abs(dx) >= (abs(dy) * 3 / 2) && y < FB_HEIGHT) {
        if (dx > 0 && ui_go_back()) render_screen();
        else if (dx < 0) {
            bool changed = false;
            if (g_theme.footer_navigation && g_current_view != VIEW_NOT_PAIRED) {
                /* Original uses the footer and menu for pages beyond the keypad. */
                if (g_current_view == VIEW_ACTIVITIES) changed = ui_open_running_activity();
                else if (g_current_view == VIEW_DEVICES) changed = numpad_open();
            } else if (g_current_view == VIEW_ACTIVITIES) {
                if (!ui_open_running_activity()) {
                    open_device_browser();
                }
                changed = true;
            } else if (g_current_view == VIEW_DEVICES) {
                if (!numpad_open() && !favorites_open()) open_device_browser();
                changed = true;
            } else if (g_current_view == VIEW_NUMPAD) {
                if (!favorites_open()) open_device_browser();
                changed = true;
            } else if (g_current_view == VIEW_FAVORITES) {
                open_device_browser();
                changed = true;
            } else if ((g_current_view == VIEW_DEVICE_BROWSER && !device_browser_in_sub()) ||
                       g_current_view == VIEW_NOT_PAIRED) {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                g_selected_sub_item = 0;
                changed = true;
            }
            if (changed) {
                transition_hint_forward();
                render_screen();
            }
        }
        return;
    }

    if (!is_tap && abs(dy) >= v_thresh && abs(dy) >= (abs(dx) * 3 / 2)) {
        if (g_current_view == VIEW_SETTINGS) ui_local_key_used();
        if (g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_THEME_PICKER) {
            int first = (g_selected_sub_item / SETTINGS_PICKER_PAGE + (dy < 0 ? 1 : -1)) * SETTINGS_PICKER_PAGE;
            if (first >= 0 && first < get_settings_sub_count()) {
                g_selected_sub_item = first;
                render_screen();
            }
            return;
        }
        if (dy < 0) {
            printf("[*] Swipe Up (dy=%d) -> next page\n", dy);
            if (g_current_view == VIEW_ACTIVITIES) {
                int page_size = activity_page_size();
                int cur_page = g_selected_activity / page_size;
                if ((cur_page + 1) * page_size < activity_list_count()) g_selected_activity = (cur_page + 1) * page_size;
                else if (activity_list_count() > 0) g_selected_activity = activity_list_count() - 1;
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) {
                    g_selected_category = (g_selected_category + 1) % settings_category_count();
                } else {
                    int count = get_settings_sub_count();
                    if (count > 0) g_selected_sub_item = (g_selected_sub_item + 1) % count;
                }
            } else if (g_current_view == VIEW_PAIRING) {
                g_selected_pair_opt = (g_selected_pair_opt + 1) % pair_opt_count();
            }
        } else {
            printf("[*] Swipe Down (dy=%d) -> prev page\n", dy);
            if (g_current_view == VIEW_ACTIVITIES) {
                int page_size = activity_page_size();
                int cur_page = g_selected_activity / page_size;
                if (cur_page > 0) g_selected_activity = (cur_page - 1) * page_size;
                else g_selected_activity = 0;
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) {
                    g_selected_category = (g_selected_category + settings_category_count() - 1) % settings_category_count();
                } else {
                    int count = get_settings_sub_count();
                    if (count > 0) g_selected_sub_item = (g_selected_sub_item + count - 1) % count;
                }
            } else if (g_current_view == VIEW_PAIRING) {
                g_selected_pair_opt = (g_selected_pair_opt + pair_opt_count() - 1) % pair_opt_count();
            }
        }
        render_screen();
        return;
    }

    /* Capacitive Activities and Devices keys below the display, on remotes that report them as touch.
     * With the capacitive keys off they do nothing, no pulse either, as on the key device
     * (handle_navigation_key()) */
    if (y >= FB_HEIGHT) {
        if (!g_cap_buttons_enabled) return;
        remote_haptic_tap();
        g_confirm_pending_rf_code = 0;
        if (!is_remote_paired()) {
            show_notice("Remote not paired - pair first", 2500);
            return;
        }
        if ((x < FB_WIDTH / 2 || home_opens_activities()) && has_configured_activities()) {
            printf("[*] Capacitive tap: Activities (x=%d, y=%d)\n", x, y);
            if (g_theme.footer_navigation) stock_go_home();
            else {
                home_select_running();
                g_current_view = VIEW_ACTIVITIES;
            }
        } else {
            printf("[*] Capacitive tap: Devices (x=%d, y=%d)\n", x, y);
            open_device_browser();
        }
        render_screen();
        return;
    }

    if (!is_tap) return;

    /* A finger rolling off the gear or first command must not go Back. */
    if (y >= UI_CONTENT_Y && y < SETTINGS_LIST_Y &&
        ((g_current_view == VIEW_SETTINGS && g_settings_subview != SETTINGS_VIEW_CATEGORIES) ||
         (g_current_view == VIEW_DEVICE_BROWSER && device_browser_in_sub()))) {
        if (g_touch_down_y < UI_CONTENT_Y || g_touch_down_y >= SETTINGS_LIST_Y) return;
        if (ui_go_back())
            render_screen();
        return;
    }

    if (g_current_view == VIEW_ACTIVITIES) {
        /* On the running activity's carousel card, a device row opens that device's commands */
        int dev = home_card_device_at(y);
        if (dev >= 0) {
            open_device_from_card(dev);
            render_screen();
            return;
        }
        int idx = home_activity_at(x, y);
        if (idx >= 0) {
            g_selected_activity = idx;
            printf("[*] Touch selected Activity: %s (id=%s)\n", g_activities[idx].name, g_activities[idx].id);
            remote_haptic_tap();
            /* Both ends of the tap must be inside the running activity's icon. */
            if (g_theme.footer_navigation && !strcmp(g_active_activity_id, g_activities[idx].id) &&
                stock_power_hit(idx, x, y) && stock_power_hit(idx, g_touch_down_x, g_touch_down_y)) {
                g_confirm_pending_idx = -1;
                g_confirm_restart = false;
                tile_off(false);
                return;
            }
            if (g_confirm_pending_rf_code == CONFIRM_TILE_OFF) tile_clear();
            /* held: the tap ends at release, so the press length is known here */
            bool long_press = g_touch_down_ms > 0 && get_monotonic_ms() - g_touch_down_ms >= TILE_LONG_PRESS_MS;
            request_activity_tap(idx, long_press);
            return;
        }
    } else if (g_current_view == VIEW_DEVICE_BROWSER) {
        int row = list_item_at(x, y);
        if (row >= 0) {
            device_browser_activate_at(row, x);
            render_screen();
        }
        return;
    } else if (receiver_strip_hit(x, y) && receiver_strip_hit(g_touch_down_x, g_touch_down_y)) {
        for (int i = 0; i < g_rf_device_count; i++) {
            if (!receiver_row_is(g_rf_devices[i].id)) continue;
            remote_haptic_tap();
            open_device_from_card(i);
            render_screen();
            break;
        }
        return;
    } else if (g_current_view == VIEW_DEVICES) {
        int row = list_item_at(x, y);
        if (row >= 0) {
            g_selected_device_cmd = row;
            remote_haptic_tap();
            execute_active_dev_cmd(row);
            render_screen();
        } else if (get_active_dev_cmd_count() <= 0) {
            /* The hero card: a device row opens that device's commands */
            const rf_activity_t *act = rf_activity_by_id(g_active_activity_id);
            int dev = act ? activity_card_device_at(act, activity_screen_bottom(), y) : -1;
            if (dev >= 0) {
                open_device_from_card(dev);
                render_screen();
            }
        }
        return;
    } else if (g_current_view == VIEW_NUMPAD) {
        int key = numpad_key_at(x, y);
        if (key >= 0) {
            remote_haptic_tap();
            numpad_press(key);
            render_screen();
        }
        return;
    } else if (g_current_view == VIEW_FAVORITES) {
        int item = list_item_at(x, y);
        if (item >= 0) {
            remote_haptic_tap();
            favorites_press(item);
            render_screen();
        }
        return;
    } else if (g_current_view == VIEW_SETTINGS) {
        /* The rows as the page draws them (settings_item_at) */
        int i = settings_item_at(x, y);
        if (i >= 0) {
            if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) g_selected_category = i;
            else g_selected_sub_item = i;
            execute_settings_action(i);
            render_screen();
            return;
        }
    } else if (g_current_view == VIEW_PAIRING) {
        for (int i = 0; i < pair_opt_count(); i++) {
            int cy = pair_opt_y(i);
            if (y >= cy && y < cy + PAIR_ACTION_H) {
                g_selected_pair_opt = i;
                execute_pairing_menu_opt(i);
                return;
            }
        }
    } else if (g_current_view == VIEW_NOT_PAIRED) {
        if (y >= 190 && y <= 265 && x >= 16 && x <= FB_WIDTH - 16) {
            printf("[*] Touch tap 'PAIR TO HUB' -> switch to VIEW_PAIRING\n");
            ui_open_pairing_screen();
            render_screen();
            return;
        }
    }
}

static void nav_step(int code);

void handle_navigation_key(int code, int value) {
    if (value == 1 && g_cap_buttons_enabled && (code == 102 || code == 364)) remote_haptic_tap();
    if (value == 1) { /* the Activities and Devices keys leave Help, the Sleep Timer and an app */
        ui_help_close();
        ui_sleep_close();
        ui_apps_close();
        remote_plugin_app_leave();
    }
    if (code == 364 && value == 0) {
        bool short_press = g_act_key_down_ms > 0 && !g_act_key_long_fired;
        g_act_key_down_ms = 0;
        if (!short_press || !g_cap_buttons_enabled) return;
        if (g_is_switching_activity || g_is_syncing_config || g_is_ota_updating) return;
        if (!is_remote_paired()) {
            show_notice("Remote not paired - pair first", 2500);
            return;
        }
        printf("[*] Capacitive key pressed: Activities (code=364)\n");
        ui_menu_close();
        if (has_configured_activities()) {
            g_current_view = VIEW_ACTIVITIES;
            home_select_running();
        }
        else open_device_browser();
        render_screen();
        return;
    }
    if (value != 1 && value != 2) return;
    reset_idle_timer();

    if (g_confirm_pending_idx >= 0 || g_confirm_pending_rf_code != 0 || g_confirm_pending_btn_idx >= 0 || g_unpair_confirm_active) {
        if (code == 158 || code == 202 || code == 149 || code == 203 || (g_cap_buttons_enabled && (code == 364 || code == 102))) {
            printf("[*] Confirm cancelled by back/nav key (code=%d)\n", code);
            g_confirm_pending_idx = -1;
            g_confirm_pending_deadline_ms = 0;
            g_confirm_restart = false;
            g_confirm_pending_rf_code = 0;
            g_confirm_pending_rf_deadline_ms = 0;
            g_confirm_pending_btn_ctype = 0;
            g_confirm_pending_btn_idx = -1;
            g_confirm_pending_btn_deadline_ms = 0;
            if (g_unpair_confirm_active) g_selected_pair_opt = 0;
            g_unpair_confirm_active = false;
            show_notice(NULL, 0);
            render_screen();
            return;
        }
    }

    /* Activities key: a short press opens the home screen when released; holding it for
       ACT_KEY_LONG_MS opens the menu (the main loop watches the hold) */
    if (code == 364) {
        if (!g_cap_buttons_enabled) return;
        if (value == 1) {
            if (ui_charging_page_dismiss() || ui_key_hint_dismiss()) return;
            g_act_key_down_ms = get_monotonic_ms();
            g_act_key_long_fired = false;
        }
        return;
    }
    if (code == 102) {
        if (!g_cap_buttons_enabled || value != 1) return;
        if (ui_charging_page_dismiss() || ui_key_hint_dismiss()) return;
        if (g_is_switching_activity || g_is_syncing_config || g_is_ota_updating) return;
        if (!is_remote_paired()) {
            show_notice("Remote not paired - pair first", 2500);
            return;
        }
        ui_menu_close();
        bool activities = home_opens_activities() && has_configured_activities();
        printf("[*] Capacitive key pressed: %s (code=102)\n", activities ? "Activities" : "Devices");
        if (activities && g_theme.footer_navigation) {
            stock_go_home();
        } else if (activities) {
            g_current_view = VIEW_ACTIVITIES;
            home_select_running();
        } else {
            open_device_browser();
        }
        render_screen();
        return;
    }

    if (g_is_switching_activity || g_is_syncing_config || g_is_ota_updating) return;

    if (!nav_keys_active() && g_touch_enabled && g_current_view != VIEW_SETTINGS && g_current_view != VIEW_PAIRING) {
        return;
    }

    ui_local_key_used();
    g_nav_key_input = true;
    nav_step(code);
    g_nav_key_input = false;
}

/* One step of the screen's key navigation (the old Physical Button Nav codes: 78 up, 74 down,
 * 149 and 202 the previous tab, 203 the next, 148 select, 158 back) */
static void nav_step(int code) {
    switch (code) {
        case 78:  /* KEY_KPPLUS (RockerUp) */
            if (g_current_view == VIEW_DEVICES) {
                int count = get_active_dev_cmd_count();
                if (count > 0) g_selected_device_cmd = (g_selected_device_cmd > 0) ? g_selected_device_cmd - 1 : count - 1;
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_ACTIVITIES) {
                int count = activity_list_count(), old_page = g_selected_activity / activity_page_size();
                if (count > 0) g_selected_activity = (g_selected_activity > 0) ? g_selected_activity - 1 : count - 1;
                if (home_scrolls_continuously()) list_scroll_reveal(get_monotonic_ms());
                else if (home_layout_is_carousel()) home_scroll_slide_from(old_page, get_monotonic_ms());
            } else if (g_current_view == VIEW_DEVICE_BROWSER) {
                device_browser_move(-1);
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_NUMPAD) {
                do { g_numpad_sel = (g_numpad_sel + NUMPAD_KEYS - 1) % NUMPAD_KEYS; }
                while(g_theme.telephone_keypad && (g_numpad_sel==9 || g_numpad_sel==11));
            } else if (g_current_view == VIEW_FAVORITES) {
                int count = get_active_btn_count(RF_CTYPE_FAVORITE);
                if (count > 0) g_fav_sel = (g_fav_sel > 0) ? g_fav_sel - 1 : count - 1;
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) {
                    g_selected_category = (g_selected_category + settings_category_count() - 1) % settings_category_count();
                } else {
                    int count = get_settings_sub_count();
                    if (count > 0) g_selected_sub_item = (g_selected_sub_item + count - 1) % count;
                }
            } else if (g_current_view == VIEW_PAIRING) {
                if (g_selected_pair_opt > 0) g_selected_pair_opt--;
                else g_selected_pair_opt = pair_opt_count() - 1;
            }
            render_screen();
            break;

        case 74:  /* KEY_KPMINUS (RockerDown) */
            if (g_current_view == VIEW_DEVICES) {
                int count = get_active_dev_cmd_count();
                if (count > 0) g_selected_device_cmd = (g_selected_device_cmd < count - 1) ? g_selected_device_cmd + 1 : 0;
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_ACTIVITIES) {
                int count = activity_list_count(), old_page = g_selected_activity / activity_page_size();
                if (count > 0) g_selected_activity = (g_selected_activity < count - 1) ? g_selected_activity + 1 : 0;
                if (home_scrolls_continuously()) list_scroll_reveal(get_monotonic_ms());
                else if (home_layout_is_carousel()) home_scroll_slide_from(old_page, get_monotonic_ms());
            } else if (g_current_view == VIEW_DEVICE_BROWSER) {
                device_browser_move(1);
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_NUMPAD) {
                do { g_numpad_sel = (g_numpad_sel + 1) % NUMPAD_KEYS; }
                while(g_theme.telephone_keypad && (g_numpad_sel==9 || g_numpad_sel==11));
            } else if (g_current_view == VIEW_FAVORITES) {
                int count = get_active_btn_count(RF_CTYPE_FAVORITE);
                if (count > 0) g_fav_sel = (g_fav_sel < count - 1) ? g_fav_sel + 1 : 0;
                list_scroll_reveal(get_monotonic_ms());
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) {
                    g_selected_category = (g_selected_category + 1) % settings_category_count();
                } else {
                    int count = get_settings_sub_count();
                    if (count > 0) g_selected_sub_item = (g_selected_sub_item + 1) % count;
                }
            } else if (g_current_view == VIEW_PAIRING) {
                if (g_selected_pair_opt < pair_opt_count() - 1) g_selected_pair_opt++;
                else g_selected_pair_opt = 0;
            }
            render_screen();
            break;

        case 149: /* KEY_PROG2 (Prev Tab / Ha2) */
        case 202: /* KEY_PROG3 (Ha3 - identical to Ha2) */
            if ((g_current_view == VIEW_SETTINGS || g_current_view == VIEW_PAIRING) && g_settings_dirty) {
                g_settings_dirty = false;
            }
            if (!is_remote_paired()) {
                if (g_current_view == VIEW_PAIRING) {
                    g_current_view = VIEW_SETTINGS;
                    g_settings_subview = SETTINGS_VIEW_SYSTEM;
                    g_selected_sub_item = 0;
                } else if (g_current_view == VIEW_SETTINGS) {
                    if (g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
                        ui_go_back();
                    } else {
                        g_current_view = VIEW_NOT_PAIRED;
                    }
                } else if (g_current_view == VIEW_NOT_PAIRED) {
                    g_current_view = VIEW_SETTINGS;
                    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                }
                render_screen();
                break;
            }
            if (g_current_view == VIEW_DEVICE_BROWSER) {
                if (device_browser_in_sub()) {
                    device_browser_back();
                } else if (!favorites_open() && !numpad_open()) {
                    if (remote_activity_running()) {
                        g_current_view = VIEW_DEVICES;
                    } else if (has_configured_activities()) {
                        g_current_view = VIEW_ACTIVITIES;
                    } else {
                        g_current_view = VIEW_SETTINGS;
                        g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                        g_selected_sub_item = 0;
                    }
                }
            } else if (g_current_view == VIEW_PAIRING) {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_SYSTEM;
                g_selected_sub_item = 0;
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
                    ui_go_back();
                } else {
                    open_device_browser();
                }
            } else if (g_current_view == VIEW_FAVORITES) {
                if (!numpad_open()) g_current_view = VIEW_DEVICES;
            } else if (g_current_view == VIEW_NUMPAD || g_current_view == VIEW_GESTURES) {
                /* the gesture screen is pulled up from the activity's commands: back down to them */
                g_current_view = VIEW_DEVICES;
            } else if (g_current_view == VIEW_DEVICES) {
                g_current_view = VIEW_ACTIVITIES;
            } else if (g_current_view == VIEW_ACTIVITIES) {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_CATEGORIES;
            }
            render_screen();
            break;

        case 203: /* KEY_PROG4 (Next Tab) */
            if ((g_current_view == VIEW_SETTINGS || g_current_view == VIEW_PAIRING) && g_settings_dirty) {
                g_settings_dirty = false;
            }
            if (!is_remote_paired()) {
                if (g_current_view == VIEW_PAIRING) {
                    g_current_view = VIEW_SETTINGS;
                    g_settings_subview = SETTINGS_VIEW_SYSTEM;
                    g_selected_sub_item = 0;
                } else if (g_current_view == VIEW_NOT_PAIRED) {
                    g_current_view = VIEW_SETTINGS;
                    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                } else if (g_current_view == VIEW_SETTINGS) {
                    if (g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
                        g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                        g_factory_reset_stage = 0;
                        g_suspend_countdown_start_ms = 0;
                    } else {
                        g_current_view = VIEW_NOT_PAIRED;
                    }
                }
                render_screen();
                break;
            }
            if (g_current_view == VIEW_PAIRING) {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_SYSTEM;
                g_selected_sub_item = 0;
            } else if (g_current_view == VIEW_ACTIVITIES) {
                if (!ui_open_running_activity()) open_device_browser();
            } else if (g_current_view == VIEW_DEVICES || g_current_view == VIEW_GESTURES) {
                if (!numpad_open() && !favorites_open()) open_device_browser();
            } else if (g_current_view == VIEW_NUMPAD) {
                if (!favorites_open()) open_device_browser();
            } else if (g_current_view == VIEW_FAVORITES) {
                open_device_browser();
            } else if (g_current_view == VIEW_DEVICE_BROWSER) {
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_CATEGORIES;
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview != SETTINGS_VIEW_CATEGORIES) {
                    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
                    g_factory_reset_stage = 0;
                    g_suspend_countdown_start_ms = 0;
                } else {
                    if (has_configured_activities()) g_current_view = VIEW_ACTIVITIES;
                    else open_device_browser();
                }
            }
            render_screen();
            break;

        case 148: /* KEY_PROG1 (Select / OK) */
            if (g_confirm_pending_rf_code == CONFIRM_TILE_OFF) {
                tile_off(true);
                return;
            }
            if (g_confirm_pending_rf_code != 0 && get_monotonic_ms() < g_confirm_pending_rf_deadline_ms) {
                int pending_rf = g_confirm_pending_rf_code;
                g_confirm_pending_rf_code = 0;
                g_confirm_pending_rf_deadline_ms = 0;
                show_notice(NULL, 0);
                activity_trigger_btn_t *matched_trig = NULL;
                for (int t = 0; t < g_act_trigger_count; t++) {
                    /* Help and the Sleep Timer need no confirmation */
                    if (g_act_triggers[t].atype == 0x04 || g_act_triggers[t].atype == RF_ATYPE_SLEEP_MENU) continue;
                    if ((g_act_triggers[t].rf_key_code != 0 && g_act_triggers[t].rf_key_code == pending_rf) ||
                        strcasecmp(g_act_triggers[t].button_name, rf_short_button_name(pending_rf)) == 0) {
                        matched_trig = &g_act_triggers[t];
                        break;
                    }
                }
                if (matched_trig) {
                    const char *target_id = matched_trig->target_act_id;
                    if (matched_trig->atype == 0x03) target_id = "-1";
                    if (strcmp(target_id, "-1") == 0 && strcmp(g_active_activity_id, "-1") == 0) {
                        trigger_power_off_resend(); /* Off while off (#534) */
                        break;
                    }
                    const char *target_name = "PowerOff";
                    if (strcmp(target_id, "-1") != 0) {
                        for (int a = 0; a < g_activity_count; a++) {
                            if (strcmp(g_activities[a].id, target_id) == 0) {
                                target_name = g_activities[a].name;
                                break;
                            }
                        }
                    }
                    trigger_activity_switch(target_id, target_name);
                    render_screen();
                    break;
                }
                /* OK confirms any other pending key too (number pad, hard key, gesture): it
                 * sends that key, never OK's own action on the selection */
                s_suppressed_up_code = 0;
                rf_send_button_event((uint16_t)pending_rf, 1);
                rf_send_button_event((uint16_t)pending_rf, 0);
                render_screen();
                break;
            }
            if (g_confirm_pending_idx >= 0 && g_confirm_pending_idx < g_activity_count &&
                get_monotonic_ms() < g_confirm_pending_deadline_ms) {
                int idx = g_confirm_pending_idx;
                bool restart = activity_confirm_is_restart();
                g_confirm_pending_idx = -1;
                g_confirm_pending_deadline_ms = 0;
                g_confirm_restart = false;
                show_notice(NULL, 0);
                if (restart) trigger_activity_restart(g_activities[idx].id, g_activities[idx].name);
                else trigger_activity_switch(g_activities[idx].id, g_activities[idx].name);
                render_screen();
                break;
            }
            if (g_current_view == VIEW_ACTIVITIES) {
                if (g_selected_activity >= 0 && g_selected_activity < g_activity_count) {
                    request_activity_switch_with_confirm(g_selected_activity);
                }
            } else if (g_current_view == VIEW_DEVICE_BROWSER) {
                device_browser_activate(g_browse_sel);
                render_screen();
            } else if (g_current_view == VIEW_DEVICES) {
                execute_active_dev_cmd(g_selected_device_cmd);
                render_screen();
            } else if (g_current_view == VIEW_NUMPAD) {
                numpad_press(g_numpad_sel);
                render_screen();
            } else if (g_current_view == VIEW_FAVORITES) {
                favorites_press(g_fav_sel);
                render_screen();
            } else if (g_current_view == VIEW_SETTINGS) {
                if (g_settings_subview == SETTINGS_VIEW_CATEGORIES) {
                    execute_settings_action(g_selected_category);
                } else {
                    execute_settings_action(g_selected_sub_item);
                }
                render_screen();
            } else if (g_current_view == VIEW_PAIRING) {
                execute_pairing_menu_opt(g_selected_pair_opt);
            } else if (g_current_view == VIEW_NOT_PAIRED) {
                ui_open_pairing_screen();
                render_screen();
            }
            break;

        case 158: /* KEY_BACK */
            if (g_current_view == VIEW_NOT_PAIRED) break;
            if (g_current_view == VIEW_ACTIVITIES) {
                /* With touch off, Back on the home screen opens Settings */
                g_current_view = VIEW_SETTINGS;
                g_settings_subview = SETTINGS_VIEW_CATEGORIES;
            } else {
                ui_go_back();
            }
            render_screen();
            break;
        default:
            break;
    }
}

/* Multi-second hold of Exit (174) + Menu (127) enters pairing mode when unpaired */
static bool s_pair_exit_down = false;
static bool s_pair_menu_down = false;
static uint64_t s_pair_combo_down_ms = 0;
static bool s_pair_combo_fired = false;

/* The "Remote not paired" screen names the combo, so there it always works: is_remote_paired() can
 * still say yes (a radio event that looks like a link). Elsewhere only an unpaired remote pairs. */
static bool pair_combo_allowed(void) {
    return g_pairing_state != 1 && (g_current_view == VIEW_NOT_PAIRED || !is_remote_paired());
}

void pair_combo_key_event(int code, int value) {
    if (code == 174) {
        s_pair_exit_down = (value != 0);
    } else if (code == 127) {
        s_pair_menu_down = (value != 0);
    } else {
        return;
    }

    if (!s_pair_exit_down || !s_pair_menu_down) {
        s_pair_combo_down_ms = 0;
        if (!s_pair_exit_down && !s_pair_menu_down) {
            s_pair_combo_fired = false;
        }
        return;
    }

    if (value == 1 && !s_pair_combo_fired && pair_combo_allowed()) {
        s_pair_combo_down_ms = get_monotonic_ms();
    }
}

bool pair_combo_active(void) {
    return s_pair_combo_down_ms > 0 && !s_pair_combo_fired;
}

bool pair_combo_check(uint64_t now_ms) {
    if (s_pair_combo_down_ms == 0 || s_pair_combo_fired) return false;
    if (!pair_combo_allowed()) {
        s_pair_combo_down_ms = 0;
        return false;
    }
    if (g_btn_fd >= 0 && (!remote_hard_key_down(174) || !remote_hard_key_down(127))) {
        s_pair_exit_down = remote_hard_key_down(174);
        s_pair_menu_down = remote_hard_key_down(127);
        s_pair_combo_down_ms = 0;
        return false;
    }
    if (now_ms - s_pair_combo_down_ms < PAIR_COMBO_HOLD_MS) return false;

    s_pair_combo_fired = true;
    s_pair_combo_down_ms = 0;
    printf("[*] Exit + Menu held %d ms while unpaired: starting RF pairing...\n", PAIR_COMBO_HOLD_MS);
    ui_open_pairing_screen();
    rf_start_pairing();
    render_screen();
    return true;
}
