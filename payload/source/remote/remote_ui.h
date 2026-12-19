#ifndef HARMONY_REMOTE_UI_H
#define HARMONY_REMOTE_UI_H

#include "remote_state.h"
#include "remote_link.h"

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
#define HDR_GEAR_W        34  /* touch width of the gear at the left of the status bar */
#define ACT_KEY_LONG_MS   800 /* Activities key held this long opens the menu */
#define NAV_HOLD_REPEAT_MS 150 /* a held rocker moves the selection again this often */

/* Status bar elements that can be tapped; x < 0 when not shown */
typedef struct {
    int update_x, update_w;
    int nav_x, nav_w;
    int link_x, link_w;
    int sleep_x;          /* the sleep timer icon while a timer runs, else -1 */
    link_quality_t link;
} header_layout_t;

void show_notice(const char *msg, int duration_ms);
void render_frame(void);
void render_screen(void);
void render_header(void);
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
/* Page dots in the middle of the status bar: the pages of the running activity a swipe moves
 * between (its commands, then its number pad), as the carousel home's dots */
#define PAGE_DOT_SIZE  6
#define PAGE_DOT_PITCH 10
/* How many such pages there are (0 on any other screen, over Help or the Sleep Timer, or with no
 * activity running) and, in *current, the one shown (0 the commands, 1 the number pad) */
int activity_pages(int *current);
int ui_top_nav_pages(ui_view_t *out, int max, int *cur_idx);
int ui_screen_btn_row_h(void);
int ui_list_row_h(void);
int ui_list_row_pitch(void);
int ui_list_page_size(void);
/* Where the first dot goes, -1 when the status bar has no room left for them */
int page_dots_x(const header_layout_t *l, int pages);
void render_activity_page_dots(const header_layout_t *l);
void render_key_hint(void);
void render_charging_page(void);
void render_link_panel(void);
bool ui_link_panel_dismiss(void);
void render_page_indicator(int page, int pages);
/* The scrollbar of the list on screen (remote_ui_scroll.h), when it has more rows than fit */
void render_list_scrollbar(void);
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
void activity_slot_rect(int slot, int *x, int *y, int *w, int *h);
/* The activity on the current home page under (x, y), or -1 */
int home_activity_at(int x, int y);
/* On the running activity's carousel card, the device row at y (an index into g_rf_devices), or -1 */
int home_card_device_at(int y);
void render_sync_overlay(void);
void render_switching_view(void);

void render_activities_screen(void);
void render_devices_screen(void);
int screen_btns_hit(int x, int y, int scroll);
void screen_btns_item_y(int idx, int *top_rel, int *bot_rel, int *total_h);
bool execute_confirmable_btn(uint8_t ctype, int filtered_idx);
void screen_btn_touch_down(int x, int y, uint64_t now_ms);
void screen_btn_touch_move(int x, int y);
void screen_btn_touch_tick(uint64_t now_ms);
bool screen_btn_touch_up(void);
void render_favorites_screen(void);
bool favorites_open(void);
bool favorites_is_for(const char *act_id);
int favorites_item_at(int x, int y, int scroll);
void favorites_item_y(int idx, int *top_rel, int *bot_rel, int *total_h);
void favorites_press(int n);
bool render_activity_hero(void);
const rf_activity_t *rf_activity_by_id(const char *id);
/* An activity's large icon, name, state line and devices, x pixels from the left, with its
   device rows ending at bottom */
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
/* The main loop saw a touch wake the screen: on the gesture screen's pad that touch sends nothing */
void gestures_touch_woke(void);
/* The finger lifted while the screen was off: a held swipe key is released, the touch ends */
void gestures_screen_off_lift(void);

void render_settings_screen(void);
void ui_open_pairing_screen(void);
void render_pairing_screen(void);
void render_not_paired_screen(void);

int activity_list_count(void);
int browser_item_count(void);
const rf_dev_cmd_t *browser_cmd(int n);
/* Device browser rows per page, and where they start: inside a device, below its heading */
int browser_page_size(void);
int browser_list_y(void);
void open_device_browser(void);
/* Opens a device's commands from an activity card; Back returns to the card */
void open_device_from_card(int dev);
void device_browser_back(void);
/* One screen back, for the Back key and a left-to-right swipe; false when there is nowhere to go */
bool ui_go_back(void);
void device_browser_move(int delta);
void device_browser_activate(int n);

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
/* Clears any pending activity-switch confirmation prompt and notice */
void ui_clear_activity_confirm(void);
/* Opens the running activity's command screen (VIEW_DEVICES); false when powered off */
bool ui_open_running_activity(void);
void execute_active_dev_cmd(int idx);
void execute_settings_action(int idx);
int pair_opt_count(void);
void execute_pairing_menu_opt(int idx);
int get_settings_sub_count(void);
/* The item of the current Settings page drawn at screen row y, -1 = none. The drawing and the
 * touch handling share the row geometry, so a tap selects the row it lands on. */
int settings_item_at(int y);
/* The Power page item that opens the Suspend page: Cancel, Back and the end of the countdown
 * return to it */
#define SETTINGS_POWER_SUSPEND_ITEM 4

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
void ui_help_tick(uint64_t now);
void render_help(void);
bool ui_help_handle_key(int code);
void ui_help_handle_tap(int x, int y);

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
