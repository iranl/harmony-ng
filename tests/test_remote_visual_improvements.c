/*
 * test_remote_visual_improvements.c - Covers all new RF remote visual & functional improvements:
 * 1. Font size scaling (Normal / Large / X-Large) preserving unscaled status bar font
 * 2. Top-bar navigation dots on all primary pages + dropped persistent NAV icon
 * 3. Resizable float-left screen buttons (100%, 50%, 33%) + hit-testing + per-button confirm
 * 4. Global & per-activity number pad enable/disable + Ha1 OK key execution
 * 5. Favorites 3x4 grid view, >12 scrolling, iconOnly, Ha1 OK selection & confirm
 * 6. Max 32 devices including multi-chunk RF_MSG_ACT_DEVICES_CHUNK (>22 continuation)
 * 7. Per-command confirm isolation (touchscreen-only g_confirm_activity vs RF_MSG_CONFIRM_KEY)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#include "remote/remote_state.h"
#include "remote/remote_ha.h"
#include "remote/remote_ui.h"
#include "remote/remote_input.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_transition.h"
#include "remote/remote_config.h"
#include "remote/remote_fb.h"
#include "remote/remote_theme.h"
#include "remote/remote_ui_scroll.h"
#include "rf_proto.h"

static int s_rx_fd = -1;
static int s_failures = 0;
static int s_icon_w = 0, s_icon_y = 0, s_icon_h = 0;
static char s_icon_by = 0; /* what drew the last icon: 'p' plain, 'f' faded, 'l' logo */
static void icon_drawn(char by, int y, int w, int h) {
    s_icon_by = by;
    s_icon_y = y;
    s_icon_w = w;
    s_icon_h = h;
}

bool __real_blit_png_file(int x, int y, int w, int h, const char *path);
bool __wrap_blit_png_file(int x, int y, int w, int h, const char *path) {
    icon_drawn('p', y, w, h);
    return __real_blit_png_file(x, y, w, h, path);
}

bool __real_blit_png_file_faded(int x, int y, int w, int h, const char *path);
bool __wrap_blit_png_file_faded(int x, int y, int w, int h, const char *path) {
    icon_drawn('f', y, w, h);
    return __real_blit_png_file_faded(x, y, w, h, path);
}

bool __real_blit_png_logo(int x, int y, int w, int h, const char *path, bool fit, bool outline);
bool __wrap_blit_png_logo(int x, int y, int w, int h, const char *path, bool fit, bool outline) {
    icon_drawn('l', y, w, h);
    return __real_blit_png_logo(x, y, w, h, path, fit, outline);
}

static int s_name_x = 0, s_name_w = 0; /* where the name of the first device was written, and its room */
void __real_ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font, uint16_t color, bool center);
void __wrap_ui_label(int x, int y, int w, int h, const char *text, const font_aa_t *font, uint16_t color, bool center) {
    if (text == g_rf_devices[0].name) {
        s_name_x = x;
        s_name_w = w;
    }
    __real_ui_label(x, y, w, h, text, font, color, center);
}

#define CHECK(cond, msg) do { \
    if (cond) printf("  [ok] %s\n", msg); \
    else { printf("  [FAIL] %s\n", msg); s_failures++; } \
} while (0)

typedef struct { uint16_t key; uint8_t state; } key_frame_t;
typedef struct { uint8_t flags; uint8_t idx; char ctx[11]; } btn_press_t;

static int drain_rf(key_frame_t *kf, int max_kf, btn_press_t *bp, int max_bp) {
    uint8_t f[32];
    int n_total = 0, nkf = 0, nbp = 0;
    while (read(s_rx_fd, f, sizeof(f)) == (ssize_t)sizeof(f)) {
        uint8_t type = f[5];
        if (type == RF_MSG_BUTTON_PRESS && kf && nkf < max_kf) {
            kf[nkf++] = (key_frame_t){ (uint16_t)((f[7] << 8) | f[8]), f[9] };
        } else if (type == RF_MSG_DEVICE_CMD_REQUEST && bp && nbp < max_bp) {
            memcpy(bp[nbp].ctx, &f[7], 10);
            bp[nbp].ctx[10] = '\0';
            bp[nbp].idx = f[17];
            bp[nbp].flags = f[30];
            nbp++;
        }
        n_total++;
    }
    return bp ? nbp : nkf;
}

/* Where the list on screen comes to rest after a slow drag of px pixels from its top */
static int rest_after_drag(int px) {
    uint64_t ms = 1000000;
    list_scroll_to(0);
    list_scroll_touch_down(40, 250, ms);
    for (int i = 1; i <= 10; i++) list_scroll_touch_move(40, 250 - px * i / 10, ms += 40);
    for (int i = 0; i < 10; i++) list_scroll_touch_move(40, 250 - px, ms += 40);
    list_scroll_touch_up(40, 250 - px, ms += 40);
    list_scroll_tick(ms + 5000);
    return list_scroll_offset();
}

static void add_sbtn(const char *ctx, const char *label, uint8_t idx, uint8_t width, uint8_t icon_only, uint8_t confirm, uint16_t icon_id) {
    rf_button_t *b = &g_rf_buttons[g_rf_button_count++];
    memset(b, 0, sizeof(*b));
    snprintf(b->context_id, sizeof(b->context_id), "%s", ctx);
    snprintf(b->label, sizeof(b->label), "%s", label);
    b->context_type = RF_CTYPE_SCREEN_BTN;
    b->action_type = 0x01;
    b->btn_index = idx;
    b->width = width;
    b->icon_only = icon_only;
    b->confirm = confirm;
    b->icon_id = icon_id;
}

static void add_fav(const char *ctx, const char *label, uint8_t idx, uint8_t icon_only, uint8_t confirm, uint16_t icon_id) {
    rf_button_t *b = &g_rf_buttons[g_rf_button_count++];
    memset(b, 0, sizeof(*b));
    snprintf(b->context_id, sizeof(b->context_id), "%s", ctx);
    snprintf(b->label, sizeof(b->label), "%s", label);
    b->context_type = RF_CTYPE_FAVORITE;
    b->action_type = 0x01;
    b->btn_index = idx;
    b->width = RF_BTN_WIDTH_THIRD;
    b->icon_only = icon_only;
    b->confirm = confirm;
    b->icon_id = icon_id;
}

static void send_act_devices_chunk(uint8_t act_idx, bool continuation, uint8_t count, const uint8_t *devs) {
    rf_frame_t f;
    memset(&f, 0, sizeof(f));
    f.msg_type = RF_MSG_ACT_DEVICES_CHUNK;
    f.payload[0] = act_idx;
    f.payload[1] = 1;
    f.payload[2] = count | (continuation ? 0x80 : 0x00);
    for (int i = 0; i < count && i < 22; i++) f.payload[3 + i] = devs[i];
    handle_hub_frame_remote(&f);
}

static int s_row_h = 0; /* the rows of the list browser_icon() drew */
/* Draws the device browser from its top; the size of the last icon drawn, 0 for none or one not in the middle of the first row */
static int browser_icon(int dev, int ha_level) {
    list_geom_t g;
    g_browse_dev = dev;
    g_browse_ha = ha_level;
    g_browse_ha_group = g_browse_sel = 0;
    list_scroll_to(0);
    s_icon_w = s_icon_by = 0;
    render_device_browser_view();
    if (!list_geometry(&g) || s_icon_h != s_icon_w) return 0;
    s_row_h = g.row_pitch - LIST_ROW_GAP;
    return s_icon_y == g.y + (s_row_h - s_icon_h) / 2 ? s_icon_w : 0;
}

/* The device list (page false) or the page of its first device */
static int device_icon_drawn(bool page) {
    return browser_icon(page ? 0 : -1, 0);
}

/* What a 32 px icon is with Row Height X-Large in the list drawn last */
static int tall_row_icon(void) {
    return s_row_h - 6 < 48 ? s_row_h - 6 : 48;
}

/* The first device as a light of Home Assistant that is off */
static void ha_light_off(void) {
    uint8_t dev[25] = {0}, group[25] = { RF_HA_TEXT_GROUP }, state[25] = { '7', 0, 0, 0, 1, 0 }, bridge[25] = { 1 };
    int light = rf_ha_icon_index("light");
    memcpy(&group[5], "light", 5);
    bridge[1 + 2 * light] = 0x01;
    bridge[2 + 2 * light] = 0x80;
    remote_ha_device_frame(dev);
    remote_ha_text_frame(group);
    remote_ha_state_frame(state);
    remote_ha_bridge_frame(bridge);
}

/* Row Height grows the icons of the device list and of a device's page */
static void test_device_icons(void) {
    rf_device_t dev = g_rf_devices[0];
    int devs = g_rf_device_count, cmds = g_rf_dev_cmd_count;
    rf_dev_cmd_t cmd = g_rf_dev_cmds[0];
    ui_view_t view = g_current_view;
    g_rf_device_count = g_rf_dev_cmd_count = 1;
    g_current_view = VIEW_DEVICE_BROWSER;
    char *name = g_rf_devices[0].name, *label = g_rf_dev_cmds[0].name;
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "7");
    snprintf(name, sizeof(g_rf_devices[0].name), "TV");
    g_rf_devices[0].icon_id = 0x8001;
    g_rf_dev_cmds[0] = (rf_dev_cmd_t){ .icon_id = 0x8001, .name = "HDMI" };
    CHECK(device_icon_drawn(false) == 32 && s_name_x == 49 && device_icon_drawn(true) == 20,
          "Row Height Normal keeps the icons of the device list and of a device's page");
    for (g_row_size = ROW_SIZE_LARGE; g_row_size <= ROW_SIZE_XLARGE; g_row_size++) {
        int icon = device_icon_drawn(false), room = ui_list_row_h() - 6;
        CHECK(icon > 32 && icon <= room && s_name_x == 49 + icon - 32,
              "with a larger Row Height the icon of the device list is larger, in the middle of its row, and keeps its distance to the name");
        CHECK(device_icon_drawn(true) == 20 + ui_row_size_extra(), "... and so is the icon of a command");
        g_rf_dev_cmds[0].flags = RF_BTN_FLAG_ICON_ONLY;
        CHECK(device_icon_drawn(true) == 20 + ui_row_size_extra(), "... and an icon without its name");
        snprintf(label, sizeof(g_rf_dev_cmds[0].name), "WWWWWWWWWWWWWWWWWWWW");
        CHECK(device_icon_drawn(true) == 20 + ui_row_size_extra(), "... also when the name it leaves out is long");
        snprintf(label, sizeof(g_rf_dev_cmds[0].name), "HDMI");
        g_rf_dev_cmds[0].flags = 0;

        /* names that get longer px by px: the last character is that much wider */
        glyph_aa_t *last = (glyph_aa_t *)&g_font_main.glyphs['~' - 32], *last_dev = (glyph_aa_t *)&ui_device_font()->glyphs['~' - 32];
        int adv = last->adv, big = icon, least = icon, normal_w = FB_WIDTH - 22 - 49;
        bool keeps_room = true, between = false;
        /* a smaller type to fall back to, as the themes have */
        const font_aa_t *base = g_theme.font_main_base;
        font_aa_t small = *base;
        glyph_aa_t narrow[95];
        for (int c = 0; c < 95; c++) narrow[c] = (glyph_aa_t){ .w = 4, .h = 8, .adv = 5 };
        small.height = 8;
        small.glyphs = narrow;
        g_theme.font_main_base = &small;
        for (int words = 1; words <= 2; words++) {
            snprintf(name, sizeof(g_rf_devices[0].name), words == 1 ? "WWWWWWWWWW~" : "WWWWW WWWW~");
            least = big;
            for (int px = 1; px < 120; px++) {
                last_dev->adv = px;
                int tw = fb_text_width_aa(name, ui_device_font());
                icon = device_icon_drawn(false);
                if (tw <= normal_w && s_name_w < tw) keeps_room = false;
                if (icon < least) least = icon;
                if (icon > 32 && icon < big) between = true;
            }
            CHECK(keeps_room && least == 32 && big > least,
                  words == 1 ? "a larger icon does not make a long device name smaller: next to it it is smaller, down to 32 px"
                             : "... nor does it break the name onto a second line");
        }
        CHECK(between, "... but no smaller than the name needs");
        last_dev->adv = adv;
        g_theme.font_main_base = base;
        snprintf(name, sizeof(g_rf_devices[0].name), "WWWWWWWWWW WWWWWWWWWW");
        CHECK(device_icon_drawn(false) == big, "a name that has the same two lines either way gets the large icon");
        char first[128], second[128];
        snprintf(name, sizeof(g_rf_devices[0].name), "Samsung HW-Q990CDX Soundbar");
        icon = device_icon_drawn(false);
        fb_split_text(first, second, sizeof(first), name, ui_device_font(), s_name_w, false);
        CHECK(icon > 32 && !strcmp(first, "Samsung HW-Q990CDX") && !strcmp(second, "Soundbar"),
              "a larger icon does not break a name inside its model number");
        snprintf(name, sizeof(g_rf_devices[0].name), "%.39s", "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW");
        CHECK(device_icon_drawn(false) == 32, "a name too long for its row in any type keeps the 32 px icon");
        snprintf(name, sizeof(g_rf_devices[0].name), "TV");

        big = 20 + ui_row_size_extra();
        least = big;
        bool left_out = false;
        snprintf(label, sizeof(g_rf_dev_cmds[0].name), "WWWWWWWWWW~");
        for (int px = 1; px < 120; px++) {
            last->adv = px;
            icon = device_icon_drawn(true);
            left_out = !s_icon_by;
            if (s_icon_by && icon < least) least = icon;
        }
        CHECK(least == 20 && left_out, "next to a long command name the icon is smaller, down to 20 px, then left out");
        last_dev->adv = last->adv = adv;
        snprintf(label, sizeof(g_rf_dev_cmds[0].name), "HDMI");
    }
    g_row_size = ROW_SIZE_XLARGE;
    bool footer = g_theme.footer_navigation;
    g_theme.footer_navigation = true;
    CHECK(device_icon_drawn(false) == 32 && device_icon_drawn(true) == 20, "the Original themes keep their icons");
    g_theme.footer_navigation = footer;

    ha_light_off();
    CHECK(browser_icon(-1, 0) == tall_row_icon() && s_icon_by == 'l', "the image of the Home Assistant row grows with the row");
    CHECK(browser_icon(-1, 1) == tall_row_icon() && s_icon_by == 'p', "... and the icon of a Home Assistant group");
    CHECK(browser_icon(-1, 2) == tall_row_icon() && s_icon_by == 'f', "... and the icon of a Home Assistant device that is off");
    remote_ha_clear();
    g_ha_bridge = -1;
    g_row_size = ROW_SIZE_NORMAL;
    g_rf_devices[0] = dev;
    g_rf_dev_cmds[0] = cmd;
    g_rf_device_count = devs;
    g_rf_dev_cmd_count = cmds;
    g_current_view = view;
    g_browse_dev = -1;
    g_browse_ha = 0;
}

static void tap_at(int x, int y) {
    g_touch_down_x = x;
    g_touch_down_y = y;
    handle_screen_touch_tap(x, y);
}

int main(void) {
    printf("[*] test_remote_visual_improvements\n");
    int p[2];
    if (pipe(p) != 0) { perror("pipe"); return 1; }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    fcntl(p[1], F_SETFL, O_NONBLOCK);
    s_rx_fd = p[0];
    g_rf_fd = p[1];
    g_fb_mem = (uint16_t *)calloc(1, FB_SIZE);
    g_screen_on = true;
    g_touch_enabled = true;
    g_physical_nav_enabled = false;
    g_key_hint_pending = false;
    g_rf_link_connected = true;
    g_pairing_state = 2;
    g_has_hub_config = true;
    g_config_version = 5;

    /* 1. Theme font scaling */
    font_aa_t *base = (font_aa_t *)calloc(1, sizeof(font_aa_t));
    glyph_aa_t *glyphs = (glyph_aa_t *)calloc(95, sizeof(glyph_aa_t));
    uint8_t *alpha = (uint8_t *)calloc(95 * 10 * 8, 1);
    base->height = 10;
    base->ascent = 8;
    for (int i = 0; i < 95; i++) {
        glyphs[i].w = 8;
        glyphs[i].h = 10;
        glyphs[i].adv = 9;
        glyphs[i].offset = (uint16_t)(i * 80);
    }
    base->glyphs = glyphs;
    base->alpha_data = alpha;
    g_theme.font_main = base;
    g_theme.font_main_base = base;
    g_theme.font_title = base;
    g_theme.font_title_base = base;

    theme_apply_font_size(RF_FONT_NORMAL);
    int h_norm = g_theme.font_main->height;
    theme_apply_font_size(RF_FONT_LARGE);
    int h_large = g_theme.font_main->height;
    theme_apply_font_size(RF_FONT_XLARGE);
    int h_xl = g_theme.font_main->height;
    CHECK(h_norm == 10 && h_large > h_norm && h_xl > h_large && g_theme.font_main_base->height == 10,
          "font scaling increases Large & X-Large glyph heights while preserving base clock font");
    theme_apply_font_size(RF_FONT_NORMAL);

    /* 2. Top-bar navigation dots across all views + no persistent NAV badge */
    g_rf_activity_count = 1;
    memset(&g_rf_activities[0], 0, sizeof(g_rf_activities[0]));
    snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "1001");
    snprintf(g_rf_activities[0].name, sizeof(g_rf_activities[0].name), "Watch TV");
    g_rf_activities[0].ui_flags = 0;
    build_activity_list();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1001");
    snprintf(g_active_activity_name, sizeof(g_active_activity_name), "Watch TV");

    g_touch_enabled = false;
    header_layout_t hl;
    header_layout(&hl);
    CHECK(hl.nav_x == -1 && hl.nav_w == 0, "persistent top-bar NAV badge omitted when touch disabled");
    g_touch_enabled = true;

    ui_view_t pages[8];
    int cur = -1;
    g_current_view = VIEW_ACTIVITIES;
    int npages = ui_top_nav_pages(pages, 8, &cur);
    CHECK(npages == 5 && cur == 0 && pages[0] == VIEW_ACTIVITIES && pages[1] == VIEW_DEVICES &&
          pages[2] == VIEW_NUMPAD && pages[3] == VIEW_DEVICE_BROWSER && pages[4] == VIEW_SETTINGS,
          "all 5 primary views have navigation dots when running activity has numpad on and favorites off");
    g_current_view = VIEW_SETTINGS;
    ui_top_nav_pages(pages, 8, &cur);
    CHECK(cur == 4, "VIEW_SETTINGS selects the last navigation dot");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_current_view = VIEW_ACTIVITIES;
    npages = ui_top_nav_pages(pages, 8, &cur);
    CHECK(npages == 3 && cur == 0 && pages[0] == VIEW_ACTIVITIES &&
          pages[1] == VIEW_DEVICE_BROWSER && pages[2] == VIEW_SETTINGS,
          "when powered off with activities configured, activities, devices and settings have navigation dots");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "1001");

    /* 3. Float-left resizable screen buttons + hit-testing */
    g_rf_button_count = 0;
    add_sbtn("1001", "LeftHalf", 0, RF_BTN_WIDTH_HALF, 0, 0, 0);
    add_sbtn("1001", "RightHalf", 1, RF_BTN_WIDTH_HALF, 0, 0, 0);
    add_sbtn("1001", "ThirdA", 2, RF_BTN_WIDTH_THIRD, 0, 0, 0);
    add_sbtn("1001", "ThirdB", 3, RF_BTN_WIDTH_THIRD, 1, 0, 1);
    add_sbtn("1001", "ThirdC", 4, RF_BTN_WIDTH_THIRD, 0, 0, 0x8001);
    add_sbtn("1001", "FullConfirm", 5, RF_BTN_WIDTH_FULL, 0, 1, 0);

    g_current_view = VIEW_DEVICES;
    int t0, b0, t1, b1, t2, b2, t5;
    screen_btns_item_y(0, &t0, &b0, NULL);
    screen_btns_item_y(1, &t1, &b1, NULL);
    screen_btns_item_y(2, &t2, &b2, NULL);
    screen_btns_item_y(5, &t5, NULL, NULL);
    CHECK(t0 == t1 && b0 == b1 && t2 > t0 && t5 > t2,
          "50%+50% buttons share row 0, 33%x3 share row 1, and 100% button sits on row 2");
    CHECK(screen_btns_hit(50, UI_CONTENT_Y + t0 + 5, 0) == 0 &&
          screen_btns_hit(180, UI_CONTENT_Y + t0 + 5, 0) == 1 &&
          screen_btns_hit(35, UI_CONTENT_Y + t2 + 5, 0) == 2 &&
          screen_btns_hit(120, UI_CONTENT_Y + t2 + 5, 0) == 3 &&
          screen_btns_hit(205, UI_CONTENT_Y + t2 + 5, 0) == 4 &&
          screen_btns_hit(120, UI_CONTENT_Y + t5 + 5, 0) == 5,
          "screen_btns_hit distinguishes 50%, 33% columns and 100% full rows");

    /* Row Height grows the 33% buttons and their icons, not only the space around them */
    const int third_w = (FB_WIDTH - 20 - 2 * 6) / 3;
    int normal_h = b2 - t2, normal_icon, b5;
    render_devices_screen();
    normal_icon = s_icon_w;
    CHECK(normal_h == ui_screen_btn_row_h() && normal_icon == 20, "Row Height Normal keeps the 33% buttons as they were");
    for (g_row_size = ROW_SIZE_LARGE; g_row_size <= ROW_SIZE_XLARGE; g_row_size++) {
        screen_btns_item_y(0, &t0, &b0, NULL);
        screen_btns_item_y(2, &t2, &b2, NULL);
        screen_btns_item_y(5, &t5, &b5, NULL);
        CHECK(b2 - t2 >= third_w, "with a larger Row Height a 33% button is at least as tall as it is wide");
        CHECK(b0 - t0 == ui_screen_btn_row_h() && b5 - t5 == ui_screen_btn_row_h(),
              "the 50% and 100% buttons keep the height Row Height gives them");
        CHECK(t5 == b2 + 6 && screen_btns_hit(35, UI_CONTENT_Y + b2 - 2, 0) == 2,
              "the next row starts below the tall buttons, and a tap at their lower edge counts");
        s_icon_w = 0;
        render_devices_screen();
        CHECK(s_icon_w >= 36, "with a larger Row Height the icon of a 33% button is larger");
    }
    g_row_size = ROW_SIZE_NORMAL;
    screen_btns_item_y(5, &t5, NULL, NULL);

    /* A list of tall tiles rests with a row at the top, not at the height the row has at Normal */
    int saved_buttons = g_rf_button_count;
    for (int i = 6; i < 30; i++) add_sbtn("1001", "Tile", i, RF_BTN_WIDTH_THIRD, 0, 0, 0);
    for (g_row_size = ROW_SIZE_NORMAL; g_row_size <= ROW_SIZE_XLARGE; g_row_size++) {
        int row2 = 0;
        screen_btns_item_y(2, &row2, NULL, NULL);
        CHECK(rest_after_drag(row2 - 11) == row2, "the screen buttons come to rest with a row at the top");
        screen_btns_item_y(5, &row2, NULL, NULL);
        CHECK(rest_after_drag(row2 - 11) == row2, "also with a row of another height above it");
    }
    g_row_size = ROW_SIZE_NORMAL;
    g_rf_button_count = saved_buttons;
    list_scroll_to(0);

    /* Confirmable screen button requires second tap within 4s */
    btn_press_t bp[8];
    drain_rf(NULL, 0, bp, 8);
    g_confirm_pending_btn_idx = -1;
    tap_at(120, UI_CONTENT_Y + t5 + 5);
    int nbp = drain_rf(NULL, 0, bp, 8);
    CHECK(nbp == 0 && g_confirm_pending_btn_idx == 5 && g_confirm_pending_btn_ctype == RF_CTYPE_SCREEN_BTN,
          "screen button with confirm=1 prompts instead of sending on first tap");
    tap_at(120, UI_CONTENT_Y + t5 + 5);
    nbp = drain_rf(NULL, 0, bp, 8);
    CHECK(nbp == 1 && (bp[0].flags & RF_CMD_FLAG_FAVORITE) == 0 && bp[0].idx == 5 && g_confirm_pending_btn_idx == -1,
          "second tap on confirmed screen button dispatches RF_MSG_DEVICE_CMD_REQUEST");

    /* 4. Global & per-activity number pad disable + Ha1 OK key execution */
    g_rf_activities[0].ui_flags = RF_ACT_FLAG_NUMPAD_DISABLED;
    CHECK(!activity_numpad_enabled() && !numpad_open(), "per-activity RF_ACT_FLAG_NUMPAD_DISABLED blocks numpad");
    g_rf_activities[0].ui_flags = 0;
    g_numpad_enabled = false;
    CHECK(!activity_numpad_enabled() && !numpad_open(), "global g_numpad_enabled=false blocks numpad");
    g_numpad_enabled = true;
    CHECK(activity_numpad_enabled() && numpad_open() && g_current_view == VIEW_NUMPAD,
          "re-enabling numpad opens VIEW_NUMPAD");

    g_physical_nav_enabled = true;
    g_numpad_sel = 4; /* "5" -> RF key 0x22 */
    key_frame_t kf[8];
    drain_rf(kf, 8, NULL, 0);
    handle_navigation_key(148, 1); /* Ha1 / OK (KEY_PROG1 = 148) */
    int nkf = drain_rf(kf, 8, NULL, 0);
    CHECK(nkf >= 1 && kf[0].key == 0x22, "Ha1 physical OK key on numpad triggers selected digit (Number5)");

    /* 5. Favorites 3x4 grid, >12 scrolling, iconOnly, Ha1 OK navigation & confirm */
    for (int i = 0; i < 15; i++) {
        char lbl[16];
        snprintf(lbl, sizeof(lbl), "Ch%d", i + 1);
        add_fav("1001", lbl, (uint8_t)i, 0, (i == 13) ? 1 : 0, (uint16_t)(i + 1));
    }
    g_rf_activities[0].ui_flags = RF_ACT_FLAG_FAVORITES_ENABLED | RF_ACT_FLAG_FAVORITES_ICON_ONLY;
    CHECK(activity_favorites_enabled() && activity_favorites_icon_only(),
          "favorites enabled & icon-only flags active when favorites present");
    npages = ui_top_nav_pages(pages, 8, NULL);
    CHECK(npages == 6 && pages[3] == VIEW_FAVORITES, "VIEW_FAVORITES inserted into top-bar page dots");
    CHECK(favorites_open() && g_current_view == VIEW_FAVORITES, "favorites_open enters VIEW_FAVORITES");
    drain_rf(NULL, 0, bp, 8);
    int saved_dc = g_rf_device_count;
    if (g_rf_device_count < 1) g_rf_device_count = 1;
    g_browse_dev = 0;
    g_touch_down_x = 200;
    g_touch_down_y = 150;
    handle_screen_touch_tap(60, 150);
    CHECK(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1 && drain_rf(NULL, 0, bp, 8) == 0,
          "a right-to-left swipe on VIEW_FAVORITES opens the Device Browser with no RF command sent");
    static const ui_view_t back[] = { VIEW_DEVICE_BROWSER, VIEW_FAVORITES, VIEW_NUMPAD, VIEW_DEVICES, VIEW_ACTIVITIES };
    for (int key = 0; key < 2; key++) {
        bool in_order = true;
        g_touch_enabled = !key;
        g_current_view = VIEW_SETTINGS;
        g_settings_subview = SETTINGS_VIEW_CATEGORIES;
        for (size_t i = 0; i < sizeof(back) / sizeof(back[0]); i++) {
            g_touch_down_x = 60;
            g_touch_down_y = 150;
            if (key) handle_navigation_key(158, 1); /* KEY_BACK */
            else handle_screen_touch_tap(200, 150);
            if (g_current_view != back[i]) in_order = false;
        }
        CHECK(in_order, key ? "Back goes from Settings to home one page at a time"
                            : "left-to-right swipes go from Settings to home one page at a time");
    }
    g_touch_enabled = true;

    /* Going back into the favourites and the pad records the activity they belong to, so a report of
     * the same activity keeps them up */
    memset(&g_rf_activities[1], 0, sizeof(g_rf_activities[1]));
    snprintf(g_rf_activities[1].id, sizeof(g_rf_activities[1].id), "1002");
    g_rf_activities[1].ui_flags = RF_ACT_FLAG_FAVORITES_ENABLED;
    g_rf_activity_count = 2;
    int saved_btns = g_rf_button_count;
    add_fav("1002", "Two", 0, 0, 0, 1);
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1002");
    open_device_browser();
    CHECK(!favorites_is_for("1002") && !numpad_is_for("1002"), "no page of activity 1002 shown yet");
    CHECK(ui_go_back() && g_current_view == VIEW_FAVORITES && favorites_is_for("1002"),
          "back into the favourites opens them for the running activity");
    remote_follow_hub_activity("1002");
    CHECK(g_current_view == VIEW_FAVORITES, "they stay up when the Hub reports the same activity");
    g_rf_button_count = saved_btns; /* without favourites the pad is next */
    open_device_browser();
    CHECK(ui_go_back() && g_current_view == VIEW_NUMPAD && numpad_is_for("1002"),
          "back into the pad opens it for the running activity");
    remote_follow_hub_activity("1002");
    CHECK(g_current_view == VIEW_NUMPAD, "it stays up when the Hub reports the same activity");
    g_rf_activity_count = 1;

    /* Powered off: Settings, Device Browser, activities, and no further */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    CHECK(ui_go_back() && g_current_view == VIEW_DEVICE_BROWSER && ui_go_back() &&
          g_current_view == VIEW_ACTIVITIES && !ui_go_back() && g_current_view == VIEW_ACTIVITIES,
          "powered off, back goes from Settings over the Device Browser to the activity list");

    /* Without activities the Device Browser is the first page */
    int saved_acts = g_activity_count;
    g_activity_count = 0;
    open_device_browser();
    CHECK(!ui_go_back() && g_current_view == VIEW_DEVICE_BROWSER, "back does nothing on the first page");
    g_activity_count = saved_acts;

    /* A page the list does not have goes to the first one (unpaired: no Device Browser) */
    bool saved_link = g_rf_link_connected;
    int saved_pairing = g_pairing_state;
    uint8_t saved_addr[sizeof(g_paired_hub_addr)];
    memcpy(saved_addr, g_paired_hub_addr, sizeof(saved_addr));
    g_rf_link_connected = false;
    g_pairing_state = 0;
    memset(g_paired_hub_addr, 0, sizeof(g_paired_hub_addr));
    CHECK(!is_remote_paired(), "unpaired");
    g_current_view = VIEW_DEVICE_BROWSER;
    g_browse_dev = -1;
    CHECK(ui_go_back() && g_current_view == VIEW_NOT_PAIRED, "a page missing from the list is no dead end");
    memcpy(g_paired_hub_addr, saved_addr, sizeof(saved_addr));
    g_pairing_state = saved_pairing;
    g_rf_link_connected = saved_link;
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1001");
    g_rf_device_count = saved_dc;
    favorites_open();

    /* Item 0 top-left, Item 13 on row 4 (requires scrolling past row 0..3) */
    CHECK(favorites_item_at(40, 75, 0) == 0 && favorites_item_at(120, 75, 0) == 1 && favorites_item_at(200, 75, 0) == 2,
          "favorites 3x4 grid hit-testing maps 3 columns cleanly");
    int ft13 = 0;
    favorites_item_y(13, &ft13, NULL, NULL);
    CHECK(ft13 > 0 && favorites_item_at(120, 66 + 10, ft13) == 13,
          ">12 favorites scroll down cleanly to row 4 item 13");

    /* Row Height: the favorites are the same tiles as the 33% screen buttons */
    for (int i = 0; i < g_rf_button_count; i++)
        if (g_rf_buttons[i].context_type == RF_CTYPE_FAVORITE) g_rf_buttons[i].icon_id = 0x8001;
    for (g_row_size = ROW_SIZE_LARGE; g_row_size <= ROW_SIZE_XLARGE; g_row_size++) {
        int top = 0, bot = 0, next = 0, all = 0;
        list_geom_t geom;
        favorites_item_y(0, &top, &bot, &all);
        favorites_item_y(3, &next, NULL, NULL);
        CHECK(bot - top == third_w + (g_row_size == ROW_SIZE_LARGE ? 8 : 16) && next == bot + 6,
              "with a larger Row Height a favorite is as tall as a 33% screen button, the next row below it");
        CHECK(favorites_item_at(40, 66 + bot - 2, 0) == 0 && favorites_item_at(40, 66 + next + 2, 0) == 3,
              "a tap at the lower edge of a tall favorite counts for it");
        CHECK(list_geometry(&geom) && geom.row_pitch == next && geom.total_h == all && rest_after_drag(next - 11) == next,
              "the favorites come to rest with a row of tall tiles at the top");
        s_icon_w = 0;
        g_rf_activities[0].ui_flags = RF_ACT_FLAG_FAVORITES_ENABLED;
        render_favorites_screen();
        CHECK(s_icon_w >= 36, "with a larger Row Height the icon of a favorite is larger");
        g_rf_activities[0].ui_flags |= RF_ACT_FLAG_FAVORITES_ICON_ONLY;
    }
    g_row_size = ROW_SIZE_NORMAL;
    favorites_item_y(0, NULL, &ft13, NULL);
    CHECK(ft13 == 57, "Row Height Normal keeps the favorites as they were");

    /* Physical nav Ha1 OK on confirm-flagged favorite #13 requires 2 presses */
    g_fav_sel = 13;
    g_confirm_pending_btn_idx = -1;
    drain_rf(NULL, 0, bp, 8);
    handle_navigation_key(148, 1); /* Ha1 press 1 -> prompt */
    nbp = drain_rf(NULL, 0, bp, 8);
    CHECK(nbp == 0 && g_confirm_pending_btn_idx == 13 && g_confirm_pending_btn_ctype == RF_CTYPE_FAVORITE,
          "Ha1 OK on confirm-flagged favorite enters pending confirm");
    handle_navigation_key(148, 1); /* Ha1 press 2 -> send */
    nbp = drain_rf(NULL, 0, bp, 8);
    CHECK(nbp == 1 && (bp[0].flags & RF_CMD_FLAG_FAVORITE) != 0 && bp[0].idx == 13,
          "second Ha1 OK confirms & dispatches RF_CTYPE_FAVORITE #13");

    /* 6. Max 32 devices & RF_MSG_ACT_DEVICES_CHUNK continuation chunk */
    g_rf_device_count = 32;
    g_rf_activity_count = 1;
    g_rf_activities[0].dev_count = 0;
    uint8_t chunk1[22], chunk2[8];
    for (int i = 0; i < 22; i++) chunk1[i] = (uint8_t)i;
    for (int i = 0; i < 8; i++) chunk2[i] = (uint8_t)(22 + i);
    send_act_devices_chunk(0, false, 22, chunk1);
    send_act_devices_chunk(0, true, 8, chunk2);
    CHECK(MAX_RF_DEVICES == 32 && g_rf_activities[0].dev_count == 30 &&
          g_rf_activities[0].devs[0] == 0 && g_rf_activities[0].devs[21] == 21 && g_rf_activities[0].devs[29] == 29,
          "activity holds 30 devices across initial + continuation RF_MSG_ACT_DEVICES_CHUNK (limit 32)");

    /* 7. RF_MSG_ACT_FLAGS & RF_MSG_CONFIRM_KEY RF decoder handling */
    rf_frame_t ff;
    memset(&ff, 0, sizeof(ff));
    ff.msg_type = RF_MSG_ACT_FLAGS;
    snprintf((char *)&ff.payload[0], 13, "1001");
    ff.payload[12] = RF_ACT_FLAG_NUMPAD_DISABLED | RF_ACT_FLAG_FAVORITES_ENABLED;
    handle_hub_frame_remote(&ff);
    CHECK(g_rf_activities[0].ui_flags == (RF_ACT_FLAG_NUMPAD_DISABLED | RF_ACT_FLAG_FAVORITES_ENABLED),
          "RF_MSG_ACT_FLAGS updates activity ui_flags cleanly");

    memset(&ff, 0, sizeof(ff));
    ff.msg_type = RF_MSG_CONFIRM_KEY;
    ff.payload[0] = 1;
    snprintf((char *)&ff.payload[1], 11, "1001");
    ff.payload[11] = 0x10; /* VolumeUp */
    ff.payload[12] = 0x00;
    g_confirm_key_count = 0;
    handle_hub_frame_remote(&ff);
    CHECK(g_confirm_key_count == 1 && rf_key_requires_confirm(0x10) && !rf_key_requires_confirm(0x11),
          "RF_MSG_CONFIRM_KEY registers context-scoped key confirm requirement");

    /* The fallback ("-1") covers every activity without an entry of its own for the code;
     * RF_CONFIRM_KEY_OFF overrides it; a device page ("d:<id>") counts only while the remote
     * browses that device, and there no activity entry does (except for activity keys) */
    memset(&ff, 0, sizeof(ff));
    ff.msg_type = RF_MSG_CONFIRM_KEY;
    ff.payload[0] = 2;
    snprintf((char *)&ff.payload[1], 10, "-1");
    ff.payload[11] = 0x11;
    snprintf((char *)&ff.payload[13], 10, "1001");
    ff.payload[22] = RF_CONFIRM_KEY_OFF;
    ff.payload[23] = 0x12;
    handle_hub_frame_remote(&ff);
    memset(&ff, 0, sizeof(ff));
    ff.msg_type = RF_MSG_CONFIRM_KEY;
    ff.payload[0] = 2;
    snprintf((char *)&ff.payload[1], 10, "-1");
    ff.payload[11] = 0x12;
    snprintf((char *)&ff.payload[13], 10, "d:7");
    ff.payload[23] = 0x13;
    handle_hub_frame_remote(&ff);
    CHECK(g_confirm_key_count == 5 && rf_key_requires_confirm(0x11) && !rf_key_requires_confirm(0x12),
          "the fallback's confirm applies in an activity, its RF_CONFIRM_KEY_OFF entry overrides it");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "2002");
    CHECK(rf_key_requires_confirm(0x12) && !rf_key_requires_confirm(0x10) && !rf_key_requires_confirm(0x13),
          "another activity: the fallback's confirm, not 1001's own");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "1001");
    ui_view_t saved_view = g_current_view;
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "%s", "7");
    g_browse_dev = 0;
    g_current_view = VIEW_DEVICE_BROWSER;
    CHECK(rf_key_requires_confirm(0x13) && !rf_key_requires_confirm(0x10) && !rf_key_requires_confirm(0x11) &&
          rf_activity_key_requires_confirm(0x10),
          "browsing device 7: its page's confirm only; activity keys keep the activity's");
    g_current_view = saved_view;
    g_browse_dev = -1;

    test_device_icons();

    /* The RF_CONFIRM_KEY_OFF entry survives the remote's saved file: after a save and a load,
     * 0x12 still asks in 2002 (the fallback's) and not in 1001 (its "off" entry) */
    save_rf_config();
    memset(g_confirm_keys, 0, sizeof(g_confirm_keys));
    g_confirm_key_count = 0;
    load_rf_config();
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "2002");
    int asks_2002 = rf_key_requires_confirm(0x12);
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "1001");
    CHECK(g_confirm_key_count == 5 && asks_2002 && !rf_key_requires_confirm(0x12) && rf_key_requires_confirm(0x11),
          "after save and load: RF_CONFIRM_KEY_OFF still overrides the fallback's confirm in 1001");

    /* 8. The favourites grid during a config sync: kept for a report of its own activity, left
     * for a report of another (its taps would act there); and its place among the home pages,
     * after the number pad (the transition between them slides) */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", "1001");
    g_rf_activities[0].ui_flags = RF_ACT_FLAG_FAVORITES_ENABLED;
    CHECK(favorites_open() && g_current_view == VIEW_FAVORITES, "favourites grid open before the sync");
    screen_place_t fav_place = screen_place();
    g_current_view = VIEW_NUMPAD;
    screen_place_t pad_place = screen_place();
    g_current_view = VIEW_ACTIVITIES;
    screen_place_t home_place = screen_place();
    g_current_view = VIEW_FAVORITES;
    fav_place.overlay = pad_place.overlay = false; /* the places alone, not this test's other state */
    CHECK(fav_place.section == home_place.section && fav_place.depth == pad_place.depth + 1 &&
          transition_between(pad_place, fav_place) == TRANSITION_PUSH &&
          transition_between(fav_place, pad_place) == TRANSITION_POP,
          "VIEW_FAVORITES: a home page after the number pad (slides in, slides back)");
    g_initial_sync_received = true;
    g_is_syncing_config = true;
    rf_frame_t sf;
    uint8_t sp[25] = {0};
    memcpy(sp, "1001", 4);
    memcpy(&sp[12], "Watch TV", 8);
    sp[24] = RF_ACT_SYNC_COMPLETE;
    rf_build_frame(&sf, 1, RF_MSG_ACTIVITY_SYNC, 0x31, 0, sp, 25);
    handle_hub_frame_remote(&sf);
    CHECK(g_current_view == VIEW_FAVORITES, "during a sync a report of the same activity keeps the favourites grid");
    memset(sp, 0, sizeof(sp));
    memcpy(sp, "2002", 4);
    memcpy(&sp[12], "Radio", 5);
    sp[24] = RF_ACT_SYNC_COMPLETE;
    rf_build_frame(&sf, 1, RF_MSG_ACTIVITY_SYNC, 0x32, 0, sp, 25);
    handle_hub_frame_remote(&sf);
    CHECK(g_current_view != VIEW_FAVORITES && strcmp(g_active_activity_id, "2002") == 0,
          "during a sync a report of another activity leaves the favourites grid");
    g_is_syncing_config = false;
    drain_rf(NULL, 0, bp, 8);

    printf("%s: %d failure(s)\n", s_failures ? "FAIL" : "PASS", s_failures);
    return s_failures ? 1 : 0;
}
