#ifndef HARMONY_REMOTE_UI_H
#define HARMONY_REMOTE_UI_H

#include "remote_state.h"
#include "remote_link.h"

#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Screen layout below the status bar, shared by drawing and touch handling */
#define UI_CONTENT_Y      38
#define ACT_PAGE_SIZE     5   /* activity cards per page */
#define ACT_CARD_H        50
#define ACT_CARD_GAP      4
#define ACT_GRID_COLS     2   /* the grid home layout: tiles per row */
#define ACT_GRID_ROWS     3
#define ACT_TILE_H        86
/* Above Original's footer the grid's tiles are 4 px shorter, so three whole rows fill the space
   between the header and the footer: 3 * 82 + 2 * 4 = 254 */
#define ACT_FOOTER_TILE_H     82
#define ACT_FOOTER_GRID_PITCH (ACT_FOOTER_TILE_H + ACT_CARD_GAP) /* one row and the gap below it */
#define LIST_PAGE_SIZE    7   /* command and device rows per page */
#define LIST_ROW_H        34
#define LIST_ROW_GAP      5
#define SETTINGS_HEADING_Y 42 /* heading of a Settings page, below the status bar */
#define SETTINGS_LIST_Y   66
#define SETTINGS_ACTION_H      49
#define SETTINGS_ACTION_GAP    10
#define SETTINGS_BOTTOM_Y      (FB_HEIGHT - SETTINGS_ACTION_H - 8)
#define HDR_GEAR_W        34  /* touch width of the gear at the left of the status bar */
#define HDR_BADGE_Y       18  /* warnings and the hit region below the signal */
#define HDR_STATUS_Y      19  /* lower row of USB / timer / update icons */
#define ACT_KEY_LONG_MS   800 /* Activities key held this long opens the menu */
#define TILE_LONG_PRESS_MS ACT_KEY_LONG_MS /* a touch held this long on the running tile asks to restart it */
#define NAV_HOLD_REPEAT_MS 150 /* a held rocker moves the selection again this often */

/* Status bar elements that can be tapped; x < 0 when not shown */
typedef struct {
    int update_x, update_w;
    int nav_x, nav_w;
    int link_x, link_w;   /* signal or disconnected mark, beside the gear */
    int badge_x, badge_w; /* translated warning below the signal, else -1 and 0 */
    int battery_x, usb_x, sleep_x;
    int clock_y;          /* lift clock and battery when secondary icons are present */
    link_quality_t link;
} header_layout_t;

void show_notice(const char *msg, int duration_ms);
/* Visual feedback only: actual hit testing and activation stay in remote_input. */
bool ui_key_focus(void);
void ui_scrim(void);
void ui_local_key_used(void);
bool ui_local_focus(void);
void ui_clear_panel(void);
void ui_empty(const char *title, const char *hint, const char *detail);
/* The press highlight waits this long with the finger still before it shows */
#define UI_PRESS_DELAY_MS 100
void ui_press_begin(void);
void ui_press_cancel(void);
/* ms until an armed press should show (0: now), -1 when none is waiting */
int ui_press_wait_ms(uint64_t now_ms);
/* Shows an armed press once its delay has passed (asks for a frame) */
void ui_press_tick(uint64_t now_ms);
/* A tap lifting before the delay: show its press now so the release ink can fade it.
 * Returns whether a frame is needed. */
bool ui_press_show_for_tap(void);
bool ui_press_was_drawn(void);
bool ui_pressed(int x, int y, int w, int h);
/* Overlay renderers already hold their own locks, so skip modal checks. */
bool ui_panel_pressed(int x, int y, int w, int h);
void ui_panel_heading(const char *title);
/* The detail heading is also a way back, leaving all command rows available. */
void ui_back_heading(const char *title, int width);
/* Edge-lit surface for a single active target on an otherwise flat list. */
void ui_highlight(int x, int y, int w, int h, uint16_t tint, bool pressed);
void ui_confirm_key(int x, int y, int w, int h);
void ui_key(int x, int y, int w, int h, bool focused, bool pressed);
void ui_cell(int x, int y, int w, int h, bool focused, bool pressed);
void ui_row(int x, int y, int w, int h, bool focused, bool pressed, bool divider);
const font_aa_t *ui_display_font(void);
const font_aa_t *ui_device_font(void);
void ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font,
              uint16_t color, bool center);
/* Coordinates of the status title and the moving page marker. */
typedef struct {
    int right, bottom; /* title fade area, mirrored about the LCD centre */
    int x, y, pitch, pages;
    int position;  /* 256 units per page, including a partially completed drag */
} ui_heading_t;
ui_heading_t ui_heading(void);
void ui_blend_heading(const uint16_t *from, const uint16_t *to, ui_heading_t a, ui_heading_t b, int progress);
void render_adjacent_page(ui_view_t page);
void render_frame(void);
void render_screen(void);
void render_header(void);
/* The send light (remote_link.h): a dot right of the signal bars, centred on them, green while
 * a command goes to the Hub, red when the Hub did not acknowledge it, not drawn otherwise.
 * header_margin() keeps its gap and width out of the space the centred title may use. */
#define SEND_DOT_SIZE    5
#define SEND_DOT_GAP     4  /* from the tallest bar */
#define SEND_DOT_Y       13 /* the bars span rows 10-21 */
#define SEND_DOT_RESERVE (SEND_DOT_GAP + SEND_DOT_SIZE)
/* Two greens, the one with more contrast against the status bar behind the dot: the light one
 * on dark and coloured bars (Original's green too), the dark one on Light's white bar */
#define SEND_GREEN_LIGHT 0x5FF3 /* #5CFF9D */
#define SEND_GREEN_DARK  0x03C6 /* #007A33 */
uint16_t ui_send_green(const uint16_t *under, int n);
int ui_send_dot_x(const header_layout_t *l);
/* Draws the send light when its state changed: only the dot's rectangle, or a whole frame when
 * something covers the status bar. Called from the UI loop. */
void ui_send_indicator_tick(uint64_t now_ms);
bool ui_footer_visible(void);
void render_stock_footer(void);
void stock_go_home(void);
void stock_label(int x,int y,int w,int h,const char *label,uint16_t color);
bool stock_footer_tap(int x, int y);
#define STOCK_FOOTER_Y 292
#define STOCK_ICON_X 13
#define STOCK_ICON_SIZE 44
#define STOCK_ICON_TOP ((STOCK_ROW_PITCH - STOCK_ICON_SIZE) / 2)
#define STOCK_ROW_PITCH 72
#define HOME_FOOTER_DOTS_H 12 /* the carousel's page dots, between its card and the footer */

static inline bool footer_gesture_area(int x, int y) {
    return x >= FB_WIDTH / 3 && x < 2 * FB_WIDTH / 3 &&
           y >= STOCK_FOOTER_Y && y < FB_HEIGHT;
}

static inline int ui_content_bottom(void) {
    return g_theme.footer_navigation ? STOCK_FOOTER_Y : FB_HEIGHT;
}
void header_layout(header_layout_t *l);
/* The status bar clock: "21:05" on the 24-hour clock, "9:05" on the 12-hour one. No AM/PM, so it
 * never needs more than the "00:00" slot header_layout keeps for it. */
void format_clock(const struct tm *tm, char *out, size_t out_sz);
/* A whole hour for the Theme page: "22:00" on the 24-hour clock, "10 PM" on the 12-hour one */
void format_hour(int hour, char *out, size_t out_sz);
/* The active page gets a longer stroke within a fixed, centred track. */
#define PAGE_DOT_SIZE  4
#define PAGE_DOT_PITCH 10
#define PAGE_MARK_W    18
#define PAGE_MARK_H    4
void ui_page_marks(int x, int y, int pages, int pitch, int position, bool more_left, bool more_right);
/* Number of reachable primary pages and the current zero-based stop.
 * Overlays such as Help and the Sleep Timer suppress the track. */
int activity_pages(int *current);
int ui_top_nav_pages(ui_view_t *out, int max, int *cur_idx);
int ui_row_size_extra(void);
int ui_row_icon_size(int size, int row_h, int room);
int ui_row_icon_size_beside(int size, int row_h, const char *text, const font_aa_t *font, int w);
int ui_tile_h(int w, int h);
bool ui_draw_tile(int x, int y, int w, int h, const char *icon, const char *caption, uint16_t colour);
int ui_screen_btn_row_h(void);
int ui_list_row_h(void);
int ui_list_row_pitch(void);
int ui_list_page_size(void);
/* Start of the centred track, or -1 if there is no room. */
int page_dots_x(const header_layout_t *l, int pages);
/* The name of the page shown, for the middle of the status bar like the stock "ACTIVITIES" and
 * "DEVICES" headers: NULL on screens without one and over Help or the Sleep Timer */
const char *ui_page_title(void);
/* Top row of the page dots: below the page title when there is one, else in the status bar's middle */
int page_dots_y(bool titled);
#define PAGE_TITLE_Y 3
void render_key_hint(void);
void render_charging_page(void);
void render_link_panel(void);
bool ui_link_panel_dismiss(void);
void render_page_indicator(int page, int pages);
/* The first page of the browser can be drawn without opening it. */
void render_device_list(bool preview);
void render_device_parent(void);
/* The home layout: the Settings choice, or the theme's when it is "theme". Drawing
   and touch handling place activities with these. */
bool home_layout_is_grid(void);
bool home_layout_is_carousel(void);
/* The home layout in use, after the user's choice and the theme's: HOME_LAYOUT_LIST, _GRID or _CAROUSEL */
int home_layout(void);
const char *home_layout_name(void);
/* Footer navigation scrolls list rows and grid tiles continuously above the footer; the
   carousel still pages sideways */
bool home_scrolls_continuously(void);
/* Activities in one row of the continuous home: two grid tiles, otherwise one */
int home_row_items(void);
/* The bottom of the home page's content, above the page dots and any footer */
int home_page_bottom(void);
/* Shows the running activity's page in the carousel */
void home_select_running(void);
int activity_page_size(void);
/* Position of a visible home mark in framebuffer coordinates. */
bool home_icon_origin(const char *id, int *cx, int *cy, int *size);
void activity_slot_rect(int slot, int *x, int *y, int *w, int *h);
/* The activity on the current home page under (x, y), or -1 */
int home_activity_at(int x, int y);
/* On the running activity's carousel card, the device row at y (an index into g_rf_devices), or -1 */
int home_card_device_at(int y);
void render_sync_overlay(void);
void ui_status_title(const char *title);
void ui_progress(int y, int percent, uint16_t color);
enum { SWITCH_ICON_Y = 46, SWITCH_ICON_SIZE = 70, SWITCH_LABEL_Y = 114, SWITCH_LABEL_H = 58 };
void render_switching_view(void);

void render_activities_screen(void);
/* The reported state of the command a button or row sends (RF_MSG_UI_STATE), drawn over the
 * card at x, y, w, h: on, an amber strip along the left edge, an amber dot in the top right
 * corner, and the level ("45%") left of the dot when show_level and one is known; off, a hollow
 * dot; unknown, nothing. Returns the width the mark takes at the right edge (0 for none). */
int ui_draw_state_mark(int x, int y, int w, int h, uint8_t state, uint8_t level, bool show_level);
void render_devices_screen(void);
int screen_btns_hit(int x, int y, int scroll);
void screen_btns_item_y(int idx, int *top_rel, int *bot_rel, int *total_h);
int screen_btns_nearest_row(int px);
bool execute_confirmable_btn(uint8_t ctype, int filtered_idx);
void screen_btn_touch_down(int x, int y, uint64_t now_ms);
void screen_btn_touch_move(int x, int y);
bool screen_btn_held(void);
/* A screen button is held (for at most a minute): as gestures_key_held() */
bool screen_btn_keeps_awake(void);
void screen_btn_touch_tick(uint64_t now_ms);
bool screen_btn_touch_up(void);
/* A Home Assistant slider's track inside a command row (remote_ui_devices.c). It starts far enough
 * from the left edge that the knob at 0 % can be taken there too, not the page's Back. */
#define HA_BACK_EDGE 40       /* a touch that starts this near the left edge is the page's: Back */
#define HA_TRACK_H 18
#define HA_KNOB 28
#define HA_TRACK_X (HA_BACK_EDGE + HA_KNOB / 2)
#define HA_TRACK_W (FB_WIDTH - 8 - 12 - HA_TRACK_X)
/* A thermostat's target has a "-" and a "+" button instead of a track: a touch left or right of its
 * middle, HA_TEMP_SIDE wide */
#define HA_TEMP_SIDE 76
#define HA_TEMP_BTN_W 56
#define HA_TEMP_BTN_H 46
/* A drag along a Home Assistant slider (remote_ui_devices.c): down arms it, move returns true once the
 * touch is the slider's (no page swipe or list scroll then), up sends the value and returns true */
void ha_slider_touch_down(int x, int y);
bool ha_slider_touch_move(int x, int y);
bool ha_slider_touch_up(int x);
void ha_slider_touch_cancel(void); /* the touch ended with the screen off: nothing goes out */
/* Returns true if the given button/row is currently held down, writing the repeat pulse count. */
bool screen_btn_is_held(uint8_t ctype, int idx, bool is_browser, unsigned *pulse_out);
/* Draws a crisp held-state border and pulsing repeat dots inside a button/row rectangle. */
void ui_draw_hold_feedback(int x, int y, int w, int h, unsigned pulse);
void ui_draw_hold_dots(int right_x, int cy, unsigned pulse);
void render_favorites_screen(void);
bool favorites_open(void);
bool favorites_is_for(const char *act_id);
int favorites_row_pitch(void);
int favorites_item_at(int x, int y, int scroll);
void favorites_item_y(int idx, int *top_rel, int *bot_rel, int *total_h);
void favorites_press(int n);
bool render_activity_hero(void);
const rf_activity_t *rf_activity_by_id(const char *id);
/* An activity's large icon, name, state line and devices, x pixels from the left, with its
   device rows ending at bottom */
bool ui_activity_mark(int cx, int y, int size, const char *icon);
void ui_playing_mark(int x, int cy, uint16_t tint);
void draw_activity_card(const rf_activity_t *act, int x, int bottom, const char *state, uint16_t state_color);
/* The device (an index into g_rf_devices) on the card's row at screen y, or -1 */
int activity_card_device_at(const rf_activity_t *act, int bottom, int y);
void render_device_browser_view(void);

/* Number pad (remote_ui_numpad.c): the page right of the running activity's commands. A key
 * goes to the Hub as the hard key Number0..Number9, NumberPlus ("-") or NumberEnter, which the
 * activity's key map turns into a command. */
#define NUMPAD_KEYS 12
void render_numpad_screen(void);
/* Opens the number pad of the running activity; false when no activity runs */
bool numpad_open(void);
/* true when the pad was opened for activity act_id (a report of that activity keeps it up) */
bool numpad_is_for(const char *act_id);
/* The key at screen (x, y), or -1 */
int numpad_key_at(int x, int y);
/* A press and a release of key n, sent to the Hub, or the activity switch or Help it is bound to
 * (remote_key_tap()); a touch adds the Vibration pulse itself */
void numpad_press(int n);
/* The RF key code of key n (rf_keymap.c map_button_code() names it), 0 for none */
uint16_t numpad_key_code(int n);

/* Gesture screen (remote_ui_gestures.c): pulled up from the running activity's commands by the
 * handle at their bottom. A swipe up, down, left or right, or a tap, goes to the Hub as the key
 * SwipeUp, SwipeDown, SwipeLeft, SwipeRight or Tap of the activity's key map. */
enum { GESTURE_UP, GESTURE_DOWN, GESTURE_LEFT, GESTURE_RIGHT, GESTURE_TAP, GESTURE_COUNT };
#define GESTURE_PULL_H 14 /* the handle below the last row of the activity screen (it ends at 306) */
void render_gestures_screen(void);
/* The handle at the bottom of the activity screen (drawn while gestures_available()) */
void render_gestures_pull_handle(void);
/* An activity runs and touch is on: the activity screen has the handle */
bool gestures_available(void);
/* Opens the gesture screen of the running activity; false when gestures_available() is false */
bool gestures_open(void);
/* true when the screen was opened for activity act_id (a report of that activity keeps it up) */
bool gestures_is_for(const char *act_id);
/* The RF key code of gesture g (rf_proto.h RF_KEY_SWIPE_UP..RF_KEY_TAP), 0 for none */
uint16_t gesture_key_code(int g);
/* The swipe a finger that moved (dx, dy) makes (GESTURE_UP..GESTURE_RIGHT), -1 while it is shorter
 * than gestures_threshold() pixels */
int gestures_direction(int dx, int dy);
int gestures_threshold(void);
/* (x, y) is on the activity screen's handle */
bool gestures_pull_handle_at(int x, int y);
/* The bottom of the activity screen's content: above the handle while it is drawn */
int activity_screen_bottom(void);
/* The main loop gives each touch here first: true when the gesture code takes it (a touch on the
 * gesture screen below the status bar, or on the activity screen's handle); its moves and its end
 * then come here too and nowhere else. gestures_touch_up() also releases a key a swipe holds. */
bool gestures_touch_down(int x, int y);
bool gestures_touch_move(int x, int y);
bool gestures_touch_up(int x, int y);
bool gestures_touch_active(void);
/* A swipe's key is held (for at most a minute): the screen stays on and the remote does not
 * suspend, as for a held hard key (remote_power.c remote_suspend_blocked()) */
bool gestures_key_held(void);
/* The finger lifted while the screen was off, or its touch woke the screen: a held swipe key is
 * released, the touch ends */
void gestures_screen_off_lift(void);

void render_settings_screen(void);
void render_settings_categories(void);
settings_subview_t settings_parent(int *row);
void render_settings_parent(void);
void ui_open_pairing_screen(void);
void render_pairing_screen(void);
void render_not_paired_screen(void);

int activity_list_count(void);
/* The pending switch's or power off's prompt: "Press <the Select key> to confirm" when a key armed
 * it, else "Tap again to confirm" */
const char *activity_confirm_prompt(void);
int browser_item_count(void);
int device_list_count(void);
bool device_browser_in_sub(void);
/* The command index of the Home Assistant select whose options the device page shows, or -1 */
int browser_options_cmd(void);
int browser_geom_key(void);
int device_list_parent_row(void);
int device_list_parent_scroll(void);
const rf_dev_cmd_t *browser_cmd(int n);
/* How many rows the row n takes: a Home Assistant slider two, one tall card */
int browser_row_span(int n);
/* Device browser rows per page, and where they start: inside a device, below its heading */
int browser_row_height(void);
int browser_page_size(void);
int browser_list_y(void);
void open_device_browser(void);
/* Opens a device's commands from an activity card; Back returns to the card */
void open_device_from_card(int dev);
ui_view_t device_browser_parent(void);
void device_browser_back(void);
void device_browser_settle(void);
/* One screen back, for the Back key and a left-to-right swipe; false when there is nowhere to go */
bool ui_go_back(void);
void device_browser_move(int delta);
void device_browser_activate(int n);
bool device_browser_ok_confirm(void);
void device_browser_activate_at(int n, int x);

void trigger_activity_switch(const char *target_id, const char *target_name);
void trigger_activity_switch_external(const char *id, const char *name);
/* An activity change from the Hub (another remote, the web UI, an automation) moves the remote
 * to the activity's screen only while it shows the home or an activity screen (or the out-of-date
 * "Not paired" page); elsewhere
 * (Settings, pairing, the device browser) the page stays and the new activity is there when the
 * user goes back. A switch started on this remote always ends on its screen. */
bool remote_view_follows_hub(void);
/* The screen for a switch that just ended (Hub confirmed it, or the progress bar ran out) */
void remote_show_switch_target(void);
/* The screen for an activity the Hub reports as already running (catch-up after a wake, a query
 * reply), when the remote is on a view that follows the Hub */
void remote_follow_hub_activity(const char *act_id);
void request_activity_switch_with_confirm(int act_idx);
/* A tap on an activity's tile: the switch above (the running activity opens). A long press on the
 * running activity's tile asks to restart it (#534); a tap on the same tile, or OK, within 4 s
 * confirms (the row shows the prompt) */
void request_activity_tap(int act_idx, bool long_press);
/* The pending tile confirmation is the running activity's restart */
bool activity_confirm_is_restart(void);
/* Restart the running activity id (RF_ACT_REQ_RESTART): its start sequence again, no switch */
void trigger_activity_restart(const char *id, const char *name);
/* Off while no activity runs (#534): the Hub sends the discrete power offs again */
void trigger_power_off_resend(void);
/* Clears any pending activity-switch confirmation prompt and notice */
void ui_clear_activity_confirm(void);
/* Opens the running activity's command screen (VIEW_DEVICES); false when powered off */
bool ui_open_running_activity(void);
void execute_active_dev_cmd(int idx);
void execute_settings_action(int idx);
bool settings_go_back(void);
#define PAIR_ACTION_H SETTINGS_ACTION_H
int pair_opt_y(int idx);
int pair_opt_count(void);
void execute_pairing_menu_opt(int idx);
int get_settings_sub_count(void);
/* The Settings categories: six, and Apps (SETTINGS_CATEGORY_APPS) while apps are installed, so
 * a remote driven by its hard keys only (touch and the capacitive keys off) reaches them */
#define SETTINGS_CATEGORY_APPS 6
#define SETTINGS_CATEGORY_MAX  7
int settings_category_count(void);
/* The item of the current Settings page at (x,y), -1 = none. The drawing and the
 * touch handling share the row geometry, so a tap selects the row it lands on. */
int settings_item_at(int x, int y);
void settings_open_theme_picker(int row);
int settings_theme_picker_row(void);
const char *settings_theme_choice(int idx);
#define SETTINGS_PICKER_PAGE 8
/* Keep the drawn order, actions and return focus in agreement. */
enum {
    SETTINGS_DISPLAY_BRIGHTNESS, SETTINGS_DISPLAY_TIMEOUT, SETTINGS_DISPLAY_KEYS,
    SETTINGS_DISPLAY_FONT, SETTINGS_DISPLAY_LAYOUT, SETTINGS_DISPLAY_THEME,
    SETTINGS_DISPLAY_SNAP_ROWS, SETTINGS_DISPLAY_COUNT
};
enum {
    SETTINGS_COLOUR, SETTINGS_AUTO, SETTINGS_DAY, SETTINGS_NIGHT,
    SETTINGS_NIGHT_START, SETTINGS_NIGHT_END, SETTINGS_ICON_PRIORITY,
    SETTINGS_THEME_COUNT
};
enum {
    SETTINGS_POWER_TILT, SETTINGS_POWER_CLEAN_WAKE, SETTINGS_POWER_STANDBY,
    SETTINGS_POWER_BATTERY, SETTINGS_POWER_BATTERY_DISPLAY, SETTINGS_POWER_SUSPEND_ITEM,
    SETTINGS_POWER_COUNT
};
enum {
    SETTINGS_SYSTEM_HUB, SETTINGS_SYSTEM_DEBUG, SETTINGS_SYSTEM_CLOCK, SETTINGS_SYSTEM_IR_LEARN,
    SETTINGS_SYSTEM_REBOOT, SETTINGS_SYSTEM_RESET, SETTINGS_SYSTEM_COUNT
};

/* Settings > System > Learn infrared (remote_ui_ir_learn.c) */
typedef enum {
    IR_LEARN_IDLE = 0,
    IR_LEARN_LISTEN,      /* waiting for the first press */
    IR_LEARN_AGAIN,       /* heard one (or more that differ): press the same key again */
    IR_LEARN_RESULT,      /* two presses matched */
    IR_LEARN_SAVING,
    IR_LEARN_SAVED,       /* in the Hub's inbox */
    IR_LEARN_SAVED_LATER, /* kept on the remote: goes to the Hub when it is back */
    IR_LEARN_TIMEOUT,     /* no press in 30 s */
    IR_LEARN_FAILED       /* the receiver or the save failed */
} ir_learn_stage_t;

typedef struct {
    ir_learn_stage_t stage;
    int presses, weak, no_receiver, seconds_left;
    uint32_t carrier_hz;
    unsigned frames, length_ms;
} ir_learn_info_t;

void ui_ir_learn_open(void);
void ui_ir_learn_close(void);
ir_learn_stage_t ui_ir_learn_stage(void);
void ui_ir_learn_info(ir_learn_info_t *info);
int ui_ir_learn_button_count(void);
void ui_ir_learn_action(int idx);
void ui_ir_learn_tick(uint64_t now_ms);

/* Status bar menu (remote_ui_menu.c): opened from the gear or a long press of the Activities key */
int ui_menu_item_count(void);
void ui_menu_open(void);
void ui_menu_close(void);
void render_menu(void);
bool ui_menu_handle_key(int code);
void ui_menu_handle_tap(int x, int y);
bool ui_key_hint_dismiss(void);
bool ui_charging_page_active(void);
bool ui_charging_page_dismiss(void);

/* Help (remote_ui_help.c): repairs the running activity, started from the menu */
void ui_help_start(void);
void ui_help_close(void);
bool ui_help_active(void);
void ui_help_on_status(const rf_frame_t *f);
void ui_help_on_fix_status(const rf_frame_t *f); /* the list of single fixes and their results */
void ui_help_tick(uint64_t now);
void ui_help_screen_off(void); /* closes the list of single fixes */
void render_help(void);
bool ui_help_handle_key(int code);
void ui_help_handle_tap(int x, int y);

/* The step a running switch is at (remote_ui_steps.c, RF_MSG_STEP_STATE), on the switch screen.
 * reset: another switch begins. render draws from the progress bar down and returns false while the
 * Hub has sent no step of this switch: the screen shows its own estimate then. ended: the switch is
 * over, a step that failed is named in a notice. */
void ui_steps_reset(void);
void ui_steps_on_frame(const rf_frame_t *f);
bool ui_steps_render(void);
void ui_steps_ended(void);
/* The name of the device a step or a single fix is about, from the pushed device list; "" when it
 * is not there. The id is the one of its frame, 8 bytes at most. */
const char *remote_step_device_name(const char *id);

/* Sleep Timer (remote_ui_sleep.c, issue #338): opened by a screen button or a key bound to the
 * Hub's sleep timer; the durations and Cancel, the pick goes to the Hub */
void ui_sleep_open(void);
void ui_sleep_close(void);
bool ui_sleep_active(void);
void ui_sleep_on_status(const rf_frame_t *f);
void ui_sleep_tick(uint64_t now);
void render_sleep(void);
bool ui_sleep_handle_key(int code);
void ui_sleep_handle_tap(int x, int y);
/* A timer runs on the Hub (as it last said, until the end it gave): the status bar icon */
bool ui_sleep_timer_running(void);
/* The renderer: the screen in a given state, without the Hub */
void ui_sleep_preview(bool active, int minutes_left, int sel);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_REMOTE_UI_H */
