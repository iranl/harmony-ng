#include "remote_state.h"

/* UI Views & Remote Modes */
ui_view_t g_current_view = VIEW_ACTIVITIES;
settings_subview_t g_settings_subview = SETTINGS_VIEW_CATEGORIES;
bool g_no_screen_mode = false;
int g_log_level = LOG_LEVEL_INFO;

/* RF Link & Pairing State */
volatile bool g_rf_link_connected = false;
volatile int g_pairing_state = 0; /* 0=idle, 1=pairing, 2=paired, 3=failed */
uint8_t g_paired_hub_addr[4] = {0};
uint8_t g_remote_own_addr[4] = {0};
bool g_unpair_confirm_active = false;

/* Hub & OTA Update Notification State */
bool g_update_config_available = false;
bool g_update_ota_available = false;
uint8_t g_hub_config_version = 0;
char g_hub_ota_version[16] = "";

/* Activities & Devices */
activity_item_t g_activities[MAX_ACTIVITIES];
int g_activity_count = 0;
int g_selected_activity = 0;
char g_active_activity_id[32] = "-1";
char g_active_activity_name[48] = "PowerOff";
bool g_initial_sync_received = false;

int g_selected_device_cmd = 0;
int g_numpad_sel = 0;
int g_fav_sel = 0;
rf_activity_t g_rf_activities[MAX_RF_ACTIVITIES];
int g_rf_activity_count = 0;
rf_device_t g_rf_devices[MAX_RF_DEVICES];
int g_rf_device_count = 0;
rf_dev_cmd_t g_rf_dev_cmds[MAX_RF_DEV_CMDS];
int g_rf_dev_cmd_count = 0;
int g_browse_dev = -1;
int g_browse_sel = 0;
/* Home Assistant devices in the device browser (remote_ui_devices.c): 0 the device list, 1 the
   Home Assistant groups, 2 the devices of group g_browse_ha_group */
int g_browse_ha = 0;
int g_browse_ha_group = 0;
bool g_ha_group_by_area = false; /* groups by the device's area, else by its group (the domain) */

/* Store or replace a command; a retried chunk must not add a duplicate */
void store_rf_dev_cmd(uint8_t dev_idx, uint8_t cmd_idx, const char *name) {
    int i = 0;
    while (i < g_rf_dev_cmd_count &&
           (g_rf_dev_cmds[i].dev_idx != dev_idx || g_rf_dev_cmds[i].cmd_idx != cmd_idx)) i++;
    if (i >= MAX_RF_DEV_CMDS) return;
    g_rf_dev_cmds[i].dev_idx = dev_idx;
    g_rf_dev_cmds[i].cmd_idx = cmd_idx;
    g_rf_dev_cmds[i].icon_id = 0;
    g_rf_dev_cmds[i].flags = 0;
    strncpy(g_rf_dev_cmds[i].name, name, sizeof(g_rf_dev_cmds[0].name) - 1);
    g_rf_dev_cmds[i].name[sizeof(g_rf_dev_cmds[0].name) - 1] = '\0';
    g_rf_dev_cmds[i].ui_state = RF_UI_STATE_UNKNOWN; /* a new name: its state comes with RF_MSG_UI_STATE */
    g_rf_dev_cmds[i].ui_level = RF_UI_LEVEL_NONE;
    if (i == g_rf_dev_cmd_count) g_rf_dev_cmd_count++;
}
rf_button_t g_rf_buttons[MAX_RF_BUTTONS];
int g_rf_button_count = 0;
rf_act_step_t g_rf_steps[MAX_RF_STEPS];
int g_rf_step_count = 0;

uint8_t g_config_version = 0;
uint8_t g_remote_slot = 0x01;
bool g_has_hub_config = false;
uint8_t g_tx_seq = 0;

/* Activity switching lock overlay state */
volatile bool g_is_switching_activity = false;
char g_switching_target_id[16] = "-1";
char g_switching_target_name[48] = "PowerOff";
uint64_t g_switching_start_ms = 0;
uint32_t g_switching_total_ms = 3500;
volatile bool g_switch_hub_started = false;
volatile uint64_t g_switch_hub_heard_ms = 0;

/* Config Synchronization & RF OTA Lock overlay states */
volatile bool g_is_syncing_config = false;
uint64_t g_sync_start_ms = 0;
uint64_t g_sync_last_packet_ms = 0;
uint64_t g_sync_failed_ms = 0;
int g_sync_chunk_count = 0;
int g_sync_total = 0;
pthread_mutex_t g_sync_lock = PTHREAD_MUTEX_INITIALIZER;

volatile bool g_is_ota_updating = false;
uint64_t g_ota_start_ms = 0;
volatile uint64_t g_ota_last_packet_ms = 0;
uint32_t g_ota_total_bytes = 0;
uint32_t g_ota_received_bytes = 0;
uint16_t g_ota_total_chunks = 0;
uint16_t g_ota_received_chunks = 0;
FILE *g_ota_file = NULL;
pthread_mutex_t g_ota_lock = PTHREAD_MUTEX_INITIALIZER;

FILE *g_icon_rx_file = NULL;
uint32_t g_icon_rx_bytes = 0;
uint32_t g_icon_rx_tot_bytes = 0;
uint16_t g_icon_rx_chunks = 0;
uint8_t g_icon_rx_type = 0;
char g_icon_rx_id[32] = {0};

/* Settings & Navigation */
int g_selected_category = 0;
int g_selected_sub_item = 0;
int g_factory_reset_stage = 0;
uint64_t g_suspend_countdown_start_ms = 0;
int g_selected_pair_opt = 0;
bool g_touch_enabled = true;
bool g_physical_nav_enabled = false;
bool g_nav_keys_per_activity = false;
bool g_nav_key_input = false;
bool g_confirm_by_key = false;
uint16_t g_off_nav_keys[RF_NAV_ROLE_COUNT];
bool g_cap_buttons_enabled = true;
bool g_original_home_activities = true;
bool g_home_key_activities = false;
int g_haptic_ms = 0;   /* the Vibration setting: pulse length in ms (0 off, 20, 40 or 80) */
int g_touch_sensitivity = 2;   /* 1 = Low, 2 = Normal, 3 = High */
uint64_t g_last_switch_completed_ms = 0;
char g_last_switch_target_id[16] = "";

activity_trigger_btn_t g_act_triggers[MAX_ACT_TRIGGERS];
int g_act_trigger_count = 0;

bool g_gyro_enabled = true;
int g_deep_standby_min = -1;   /* -1 = at once (2 s after the screen blanks, as stock), 15, 30, 60, 120, 240, 0 = never */
int g_btn_backlight_mode = 2;  /* 0 = OFF, 1 = ON, 2 = NIGHT_SCHEDULE */
int g_battery_display = BATTERY_DISPLAY_ICON;
int g_clock_format = CLOCK_FORMAT_24H;
bool g_clean_wake = false;     /* keeps the panel powered while the screen is off (see fb_set_blank) */
bool g_theme_auto = false;
bool g_prefer_theme_icons = false;
bool g_snap_rows = false;
/* load_settings_conf() picks the day and night defaults from the themes installed */
char g_theme_day[32] = "colourful", g_theme_night[32] = "classic", g_theme_manual[32] = "colourful";
int g_night_start_hour = 22;   /* 10 PM */
int g_night_end_hour = 7;      /* 7 AM */
int g_timeout_seconds = 10;
int g_brightness_val = 2; /* 1..5 */
bool g_confirm_activity = true;
int g_home_layout = HOME_LAYOUT_THEME;
int g_activity_order = ACTIVITY_ORDER_YOURS;
int g_font_size = RF_FONT_NORMAL;
int g_row_size = ROW_SIZE_NORMAL;
bool g_numpad_enabled = true;
bool g_key_ack_enabled = false;
rf_confirm_key_t g_confirm_keys[MAX_CONFIRM_KEYS];
int g_confirm_key_count = 0;
int g_confirm_pending_idx = -1;
bool g_confirm_restart = false;
uint64_t g_confirm_pending_deadline_ms = 0;
int g_confirm_pending_rf_code = 0;
uint64_t g_confirm_pending_rf_deadline_ms = 0;
uint8_t g_confirm_pending_btn_ctype = 0;
int g_confirm_pending_btn_idx = -1;
uint64_t g_confirm_pending_btn_deadline_ms = 0;
bool g_settings_dirty = false;

remote_battery_info_t g_battery_info = { 100, 0, 4100, "battery" };
bool g_screen_on = true;
bool g_usb_connected = false;   /* Dynamic physical USB cable detection */

volatile bool g_screen_dirty = true;
char g_notice_msg[64] = {0};
uint64_t g_notice_until_ms = 0;
volatile uint32_t g_charging_page_until_ms = 0;

uint64_t g_act_key_down_ms = 0;
bool g_act_key_long_fired = false;
bool g_menu_open = false;
int g_menu_sel = 0;
bool g_key_hint_pending = true;
bool g_link_panel_open = false;

volatile bool g_running = true;
int g_fb_fd = -1;
uint16_t *g_fb_mem = NULL;
size_t g_fb_size = FB_SIZE;
int g_btn_fd = -1;
int g_touch_fd = -1;
int g_gyro_fd = -1;
int g_rf_fd = -1;
int g_rf_open_errno = 0;
time_t g_last_activity_time = 0;
uint64_t s_last_blank_time_ms = 0;
pthread_mutex_t g_render_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_rf_write_mutex = PTHREAD_MUTEX_INITIALIZER;
uint8_t g_rf_pm = RF_PM_ACTIVE;

int g_touch_cur_x = 0;
int g_touch_cur_y = 0;
int g_touch_down_x = 0;
int g_touch_down_y = 0;
bool g_touch_is_down = false;
bool g_touch_need_down_latch = false;
uint64_t g_touch_down_ms = 0;

uint64_t s_last_wake_ms = 0;
uint64_t s_last_reconnect_ms = 0;
volatile uint64_t g_last_hub_frame_ms = 0;

/* Power Debug Logging */
#define POWER_LOG_TMP "/tmp/power_debug.log"
static pthread_mutex_t g_power_log_mutex = PTHREAD_MUTEX_INITIALIZER;
bool g_debug_logging = false;

uint64_t get_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* CLOCK_MONOTONIC stops while the remote is suspended to RAM, and this kernel (2.6.37) has no
 * CLOCK_BOOTTIME (2.6.39). The time spent suspended is measured on the wall clock around each
 * suspend (the kernel restores it from the MSP430 RTC on resume) and added here. */
volatile uint64_t g_suspended_ms = 0;

uint64_t get_boot_ms(void) {
    return get_monotonic_ms() + g_suspended_ms;
}

uint64_t get_wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

uint64_t remote_suspend_gap_ms(uint64_t wall_before, uint64_t mono_before, uint64_t wall_after, uint64_t mono_after) {
    if (wall_after < wall_before || mono_after < mono_before) return 0; /* clock set backwards: unknown */
    uint64_t wall = wall_after - wall_before;
    uint64_t mono = mono_after - mono_before;
    if (wall <= mono) return 0;
    uint64_t gap = wall - mono;
    if (gap > REMOTE_SUSPEND_GAP_MAX_MS) return 0; /* a clock jump (time sync), not a suspend */
    return gap;
}

uint64_t get_monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

const char *g_fs_root = "";

#define STOCK_ASSET_DIR "/opt/luadraws/appscommon/asset/"

const char *remote_fs_path(const char *path, char *buf, size_t len) {
    if (!g_fs_root[0] || !path || path[0] != '/') return path;
    snprintf(buf, len, "%s%s", g_fs_root, path);
    /* The Hub serves the stock assets as one flat directory (/api/icons/archive) */
    if (access(buf, R_OK) != 0 && strncmp(path, STOCK_ASSET_DIR, strlen(STOCK_ASSET_DIR)) == 0) {
        snprintf(buf, len, "%s" STOCK_ASSET_DIR "%s", g_fs_root, strrchr(path, '/') + 1);
    }
    return buf;
}

bool is_remote_paired(void) {
    if (g_rf_link_connected) return true;
    if (g_pairing_state == 2) return true;
    if (g_paired_hub_addr[0] || g_paired_hub_addr[1] || g_paired_hub_addr[2] || g_paired_hub_addr[3]) return true;
    if (access(RF_CONFIG_FILE, F_OK) == 0) return true;
    return false;
}


void log_remote_debug(const char *fmt, ...) {
    if (!g_debug_logging) return;
    pthread_mutex_lock(&g_power_log_mutex);
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char time_buf[32] = {0};
    if (tm) {
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm);
    } else {
        snprintf(time_buf, sizeof(time_buf), "epoch=%ld", (long)now);
    }

    char msg[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    printf("[DBG %s] %s", time_buf, msg);
    fflush(stdout);

    FILE *ftmp = fopen(POWER_LOG_TMP, "a");
    if (ftmp) {
        fprintf(ftmp, "[%s] %s", time_buf, msg);
        fclose(ftmp);
    }
    pthread_mutex_unlock(&g_power_log_mutex);
}

bool has_configured_activities(void) {
    for (int i = 0; i < g_activity_count; i++) {
        if (strcmp(g_activities[i].id, "-1") != 0 && g_activities[i].id[0] != '\0') {
            return true;
        }
    }
    return false;
}

static char tile_activity[sizeof(g_active_activity_id)];

bool power_tile_pending(uint64_t now) {
    return g_confirm_pending_rf_code == CONFIRM_TILE_OFF &&
           now < g_confirm_pending_rf_deadline_ms &&
           !strcmp(tile_activity, g_active_activity_id);
}

void power_tile_arm(uint64_t deadline) {
    snprintf(tile_activity, sizeof(tile_activity), "%s", g_active_activity_id);
    g_confirm_pending_rf_code = CONFIRM_TILE_OFF;
    g_confirm_pending_rf_deadline_ms = deadline;
}

bool remote_activity_running(void) {
    return g_active_activity_id[0] && strcmp(g_active_activity_id, "-1") != 0;
}

static const rf_activity_t *active_rf_act(void) {
    if (!remote_activity_running()) return NULL;
    for (int i = 0; i < g_rf_activity_count; i++) {
        if (strcmp(g_rf_activities[i].id, g_active_activity_id) == 0) return &g_rf_activities[i];
    }
    return NULL;
}

bool rf_activity_key_requires_confirm(uint16_t rf_code) {
    if (!rf_code) return false;
    const char *ctx = (g_active_activity_id[0]) ? g_active_activity_id : "-1";
    /* the activity's own entry for the code, else the fallback's ("-1"): the Hub sends the
     * fallback's keys once, not in every activity */
    int fallback = 0;
    for (int i = 0; i < g_confirm_key_count; i++) {
        if (g_confirm_keys[i].code != rf_code) continue;
        if (strcmp(g_confirm_keys[i].ctx, ctx) == 0) return !g_confirm_keys[i].off;
        if (strcmp(g_confirm_keys[i].ctx, "-1") == 0 && !g_confirm_keys[i].off) fallback = 1;
    }
    return fallback;
}

bool rf_key_requires_confirm(uint16_t rf_code) {
    if (!rf_code) return false;
    /* While the remote browses a device its keys send that device's commands (rf_send_button_event()
     * names the device): only that device's entries ("d:<id>") count, no activity's */
    if (g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev >= 0 && g_browse_dev < g_rf_device_count) {
        char ctx[10];
        snprintf(ctx, sizeof(ctx), "d:%s", g_rf_devices[g_browse_dev].id);
        for (int i = 0; i < g_confirm_key_count; i++) {
            if (g_confirm_keys[i].code == rf_code && strcmp(g_confirm_keys[i].ctx, ctx) == 0)
                return !g_confirm_keys[i].off;
        }
        return false;
    }
    return rf_activity_key_requires_confirm(rf_code);
}

bool activity_numpad_enabled(void) {
    if (!g_numpad_enabled || !remote_activity_running()) return false;
    const rf_activity_t *a = active_rf_act();
    return !(a && (a->ui_flags & RF_ACT_FLAG_NUMPAD_DISABLED));
}

/* The context's own navigation keys: NULL when the old switch or nothing gives the keys */
static const uint16_t *context_nav_keys(void) {
    if (!g_nav_keys_per_activity) return NULL;
    if (!remote_activity_running()) return g_off_nav_keys;
    const rf_activity_t *a = active_rf_act();
    return a ? a->nav_keys : NULL;
}

static uint16_t context_nav_key(int role) {
    if (g_physical_nav_enabled) return rf_nav_legacy_key(role);
    const uint16_t *keys = context_nav_keys();
    return keys ? keys[role] : 0;
}

/* The views where the keys always drive the screen: without touch nothing else can */
static bool nav_keys_fall_back(void) {
    return !g_touch_enabled || g_current_view == VIEW_SETTINGS || g_current_view == VIEW_PAIRING;
}

uint16_t nav_role_key(int role) {
    if (role < 0 || role >= RF_NAV_ROLE_COUNT) return 0;
    uint16_t code = context_nav_key(role);
    if (code || !nav_keys_fall_back()) return code;
    code = rf_nav_legacy_key(role);
    for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
        if (r != role && context_nav_key(r) == code) return 0;
    }
    return code;
}

int nav_role_of_key(uint16_t rf_code) {
    if (!rf_code) return -1;
    for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
        if (nav_role_key(r) == rf_code) return r;
    }
    /* no role has the Back key (one that had it returned above) */
    if (rf_code == 0x0225 && nav_keys_fall_back()) return RF_NAV_ROLE_BACK;
    return -1;
}

bool nav_keys_active(void) {
    for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) {
        if (context_nav_key(r)) return true;
    }
    return false;
}

bool nav_keys_lock_list(void) {
    return g_physical_nav_enabled || g_nav_keys_per_activity;
}

const char *nav_key_label(uint16_t rf_code) {
    switch (rf_code) {
        case 0x0052: return "Up";
        case 0x0051: return "Down";
        case 0x0050: return "Left";
        case 0x004F: return "Right";
        case 0x0058: return "OK";
        case 0x0225: return "Back";
        case 0x0224: return "Prev";
        case 0x0065: return "Menu";
        case 0x0094: return "Exit";
        case 0x01FF: return "Info";
        case 0x008D: return "Guide";
        case 0x009A: return "DVR";
        case 0x00E9: return "Vol +";
        case 0x00EA: return "Vol -";
        case 0x00E2: return "Mute";
        case 0x009C: return "Ch +";
        case 0x009D: return "Ch -";
        case 0x00B0: return "Play";
        case 0x00B1: return "Pause";
        case 0x00B2: return "Rec";
        case 0x00B3: return "FFwd";
        case 0x00B4: return "Rew";
        case 0x00B7: return "Stop";
        case 0x01F7: return "Red";
        case 0x01F6: return "Green";
        case 0x01F5: return "Yellow";
        case 0x01F4: return "Blue";
        case 0x0FF2: return "Light On";
        case 0x0FF3: return "Light Off";
        case 0x0FF4: return "Plug On";
        case 0x0FF5: return "Plug Off";
        case 0x0FF0: return "Dimmer +";
        case 0x0FF1: return "Dimmer -";
        default: return rf_short_button_name(rf_code);
    }
}

uint8_t activity_start_page(void) {
    const rf_activity_t *a = active_rf_act();
    return a ? (uint8_t)(a->ui_flags & RF_ACT_START_PAGE_MASK) : RF_ACT_START_COMMANDS;
}

bool activity_favorites_enabled(void) {
    const rf_activity_t *a = active_rf_act();
    if (!a) return false;
    return (a->ui_flags & RF_ACT_FLAG_FAVORITES_ENABLED) != 0 && get_active_btn_count(RF_CTYPE_FAVORITE) > 0;
}

bool activity_favorites_icon_only(void) {
    const rf_activity_t *a = active_rf_act();
    return a && (a->ui_flags & RF_ACT_FLAG_FAVORITES_ICON_ONLY) != 0;
}

int get_active_btn_count(uint8_t ctype) {
    if (!g_has_hub_config || g_rf_button_count == 0) {
        return 0;
    }
    const char *target_ctx = g_active_activity_id;
    int count = 0;
    for (int i = 0; i < g_rf_button_count; i++) {
        if (g_rf_buttons[i].context_type != ctype) continue;
        if (strcmp(g_rf_buttons[i].context_id, target_ctx) == 0) count++;
    }
    return count;
}

int get_active_btn_item(uint8_t ctype, int filtered_idx, char *out_label, size_t label_len, uint8_t *out_btn_index, uint8_t *out_atype, char *out_icon, size_t icon_len, uint16_t *out_icon_id, uint8_t *out_width, uint8_t *out_icon_only, uint8_t *out_confirm) {
    if (!g_has_hub_config || g_rf_button_count == 0) {
        return -1;
    }
    const char *target_ctx = g_active_activity_id;
    int cur = 0;
    for (int i = 0; i < g_rf_button_count; i++) {
        if (g_rf_buttons[i].context_type != ctype) continue;
        if (strcmp(g_rf_buttons[i].context_id, target_ctx) == 0) {
            if (cur == filtered_idx) {
                if (out_label && label_len > 0) {
                    strncpy(out_label, g_rf_buttons[i].label, label_len - 1);
                    out_label[label_len - 1] = '\0';
                }
                if (out_btn_index) *out_btn_index = g_rf_buttons[i].btn_index;
                if (out_atype) *out_atype = g_rf_buttons[i].action_type;
                if (out_icon && icon_len > 0) {
                    strncpy(out_icon, g_rf_buttons[i].icon_key, icon_len - 1);
                    out_icon[icon_len - 1] = '\0';
                }
                if (out_icon_id) *out_icon_id = g_rf_buttons[i].icon_id;
                if (out_width) *out_width = g_rf_buttons[i].width;
                if (out_icon_only) *out_icon_only = g_rf_buttons[i].icon_only;
                if (out_confirm) *out_confirm = g_rf_buttons[i].confirm;
                return 0;
            }
            cur++;
        }
    }
    return -1;
}

uint8_t get_active_btn_ui_state(uint8_t ctype, int filtered_idx, uint8_t *out_level) {
    if (out_level) *out_level = RF_UI_LEVEL_NONE;
    if (!g_has_hub_config || g_rf_button_count == 0) return RF_UI_STATE_UNKNOWN;
    int cur = 0;
    for (int i = 0; i < g_rf_button_count; i++) {
        if (g_rf_buttons[i].context_type != ctype) continue;
        if (strcmp(g_rf_buttons[i].context_id, g_active_activity_id) != 0) continue;
        if (cur++ != filtered_idx) continue;
        if (out_level) *out_level = g_rf_buttons[i].ui_level;
        return g_rf_buttons[i].ui_state;
    }
    return RF_UI_STATE_UNKNOWN;
}

int apply_ui_state(const uint8_t *payload, uint8_t len) {
    if (!payload || len < 2) return -1;
    uint8_t n = payload[1];
    if (n > RF_UI_STATE_ITEMS_MAX || 2 + n * RF_UI_STATE_ITEM_LEN > len) return -1;
    if (!g_has_hub_config || payload[0] != g_config_version) return -1; /* indexes of another config */
    for (int k = 0; k < n; k++) {
        const uint8_t *it = &payload[2 + k * RF_UI_STATE_ITEM_LEN];
        uint8_t st = it[3] <= RF_UI_STATE_ON ? it[3] : RF_UI_STATE_UNKNOWN;
        uint8_t lv = it[4] <= 100 ? it[4] : RF_UI_LEVEL_NONE;
        if (it[0] == RF_UI_KIND_BUTTON) {
            if (it[1] < g_rf_button_count) {
                g_rf_buttons[it[1]].ui_state = st;
                g_rf_buttons[it[1]].ui_level = lv;
            }
        } else if (it[0] == RF_UI_KIND_DEV_CMD) {
            for (int i = 0; i < g_rf_dev_cmd_count; i++) {
                if (g_rf_dev_cmds[i].dev_idx == it[1] && g_rf_dev_cmds[i].cmd_idx == it[2]) {
                    g_rf_dev_cmds[i].ui_state = st;
                    g_rf_dev_cmds[i].ui_level = lv;
                    break;
                }
            }
        }
    }
    return 0;
}

int get_active_dev_cmd_count(void) {
    return get_active_btn_count(RF_CTYPE_SCREEN_BTN);
}

int get_active_dev_cmd_item(int filtered_idx, char *out_label, size_t label_len, uint8_t *out_btn_index, uint8_t *out_atype, char *out_icon, size_t icon_len, uint16_t *out_icon_id) {
    return get_active_btn_item(RF_CTYPE_SCREEN_BTN, filtered_idx, out_label, label_len, out_btn_index, out_atype, out_icon, icon_len, out_icon_id, NULL, NULL, NULL);
}

bool remote_log_rotate(const char *path, long max_bytes) {
    struct stat out, cur;
    fflush(stdout);
    fflush(stderr);
    if (fstat(STDOUT_FILENO, &out) != 0 || !S_ISREG(out.st_mode) || out.st_size <= max_bytes) return false;
    /* Only when stdout is that very file (not a console, not another file) */
    if (stat(path, &cur) != 0 || cur.st_dev != out.st_dev || cur.st_ino != out.st_ino) return false;
    struct stat err;
    bool err_same = fstat(STDERR_FILENO, &err) == 0 && err.st_dev == out.st_dev && err.st_ino == out.st_ino;
    char old[256];
    if (snprintf(old, sizeof(old), "%s.1", path) >= (int)sizeof(old) || rename(path, old) != 0) return false;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    dup2(fd, STDOUT_FILENO);
    if (err_same) dup2(fd, STDERR_FILENO);
    if (fd > STDERR_FILENO) close(fd);
    printf("[*] Log over %ld bytes: the previous part is in %s\n", max_bytes, old);
    return true;
}
