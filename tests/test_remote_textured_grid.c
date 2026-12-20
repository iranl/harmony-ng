#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "remote/remote_config.h"
#include "remote/remote_fb.h"
#include "remote/remote_state.h"
#include "remote/remote_theme.h"
#include "remote/remote_ui.h"
#include "remote/remote_ui_scroll.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../tools/remote_render/stb_image_write.h"

static void fixture_path(char *path, size_t len, const char *name) {
    int n = snprintf(path, len, "%s/data/themes/test-grid/%s", g_fs_root, name);
    assert(n >= 0 && (size_t)n < len);
}

static void write_theme(int icon_offset) {
    char path[256];
    fixture_path(path, sizeof(path), "theme.json");
    FILE *file = fopen(path, "w");
    assert(file);
    fprintf(file, "{\"layout\":\"grid\", \"wallpaper\":\"none\", \"grid_style\":\"textured\","
            "\"grid_icon_offset_y\":%d, \"grid_wide_icons\":[\"1\"], \"grid_labels\":{\"1\":\"Label\"}}",
            icon_offset);
    assert(fclose(file) == 0);
}

static void write_test_png(const char *name, int w, int h, int channel, bool overlay) {
    char path[256];
    fixture_path(path, sizeof(path), name);
    unsigned char *pixels = calloc((size_t)w * h, 4);
    assert(pixels);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned char *p = pixels + (y * w + x) * 4;
            p[channel] = 255;
            p[3] = overlay ? (y == 1 ? 255 : 0) : (x > 0 ? 255 : 0);
        }
    }
    assert(stbi_write_png(path, w, h, 4, pixels, w * 4));
    free(pixels);
}

static uint16_t pixel(int x, int y) {
    return g_backbuffer[y * FB_WIDTH + x];
}

static int green_y(int x, int top) {
    for (int y = top; y < top + ACT_TILE_H; y++) {
        if (pixel(x, y) == 0x07e0) return y;
    }
    return -1;
}

int main(void) {
    char root[] = "/tmp/hng-textured-grid-XXXXXX";
    const char *dirs[] = {"", "grid", "activities", "devices", "custom"};
    const char *files[] = {"theme.json", "grid/tile.png", "grid/tile_active_overlay.png",
                           "activities/1.png", "devices/2.png", "custom/32768.png"};
    char path[256], resolved[128];
    assert(mkdtemp(root));
    g_fs_root = root;
    snprintf(path, sizeof(path), "%s/data", root);
    assert(mkdir(path, 0700) == 0);
    snprintf(path, sizeof(path), "%s/data/themes", root);
    assert(mkdir(path, 0700) == 0);
    for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); i++) {
        fixture_path(path, sizeof(path), dirs[i]);
        assert(mkdir(path, 0700) == 0);
    }

    g_current_view = VIEW_ACTIVITIES;
    g_home_layout = HOME_LAYOUT_GRID;
    g_pairing_state = 2;
    g_has_hub_config = true;
    g_initial_sync_received = true;
    g_key_hint_pending = false;
    g_touch_enabled = true;
    g_font_size = RF_FONT_NORMAL;
    g_rf_activity_count = 1;
    strcpy(g_rf_activities[0].id, "1");
    strcpy(g_rf_activities[0].name, "Activity");
    g_confirm_pending_idx = -1;
    int x, y, w, h;
    activity_slot_rect(0, &x, &y, &w, &h);

    write_theme(13);
    theme_load("test-grid");
    assert(g_theme.textured_grid && g_theme.grid_icon_offset_y == 0);
    assert(strcmp(theme_grid_label("1", "Activity"), "Label") == 0);
    assert(!theme_item_icon("activities", "../test-grid", resolved, sizeof(resolved)));
    build_activity_list();
    render_frame();
    assert(pixel(x + 4, y + h + 1) == g_theme.pal.divider); /* fallback cell, no tile image yet */

    write_test_png("grid/tile.png", w, h, 2, false);
    write_test_png("grid/tile_active_overlay.png", w, h, 0, true);
    write_test_png("activities/1.png", 12, 6, 1, false);
    write_test_png("devices/2.png", 12, 6, 1, false);
    write_test_png("custom/32768.png", 12, 6, 1, false);
    theme_load("test-grid");
    build_activity_list();
    assert(strcmp(g_activities[0].icon_path, "/data/themes/test-grid/activities/1.png") == 0);
    assert(resolve_device_icon(0, "", "Device", "2", resolved, sizeof(resolved)));
    assert(strcmp(resolved, "/data/themes/test-grid/devices/2.png") == 0);
    const char *custom = theme_stock_path("/data/assets/custom/32768.png", resolved, sizeof(resolved));
    assert(strcmp(custom, "/data/themes/test-grid/custom/32768.png") == 0);
    render_frame();
    assert(pixel(x, y + 1) == g_bg_wallpaper[(y + 1) * FB_WIDTH + x]); /* transparent tile corner */
    assert(pixel(x + 16, y + 1) == 0x001f); /* idle blue tile */
    int original_y = green_y(x + w / 2, y);
    assert(original_y >= y);

    write_theme(11);
    theme_load("test-grid");
    render_frame();
    int moved = green_y(x + w / 2, y) - original_y;
    assert(g_theme.grid_icon_offset_y == 11 && moved > 0 && moved <= 11);
    uint16_t centre = pixel(x + w / 2, y + h / 2);
    strcpy(g_active_activity_id, "1");
    render_frame();
    assert(pixel(x + 16, y + 1) == 0xf800); /* red overlay */
    assert(pixel(x + w / 2, y + h / 2) == centre); /* transparent interior */
    g_confirm_pending_idx = 0;
    render_frame();
    assert(pixel(x + 16, y + 1) == RGB_YELLOW); /* confirmation wins */

    /* A day/night textured theme keeps its tiles under footer navigation, in the same place */
    g_theme.footer_navigation = true;
    list_scroll_to(0);
    render_frame();
    assert(home_scrolls_continuously() && pixel(x + 16, y + 1) == RGB_YELLOW);
    g_confirm_pending_idx = -1;
    render_frame();
    /* Under bilinear resize from 86 -> 82 px, the thin red border blends slightly with the blue tile */
    uint16_t edge = pixel(x + 16, y + 1);
    assert((edge >> 11) > 25 && (edge & 0x1f) < 5 && pixel(x + w / 2, y + h / 2) == centre);
    assert(pixel(4, STOCK_FOOTER_Y + 1) == g_theme.pal.header);
    assert(home_activity_at(x + w / 2, y + h / 2) == 0);
    g_theme.footer_navigation = false;
    g_confirm_pending_idx = 0;

    /* Per-item artwork and filename overrides both compete with synced uploads. */
    snprintf(path, sizeof(path), "%s/data/assets", root);
    assert(mkdir(path, 0700) == 0);
    snprintf(path, sizeof(path), "%s/data/assets/custom", root);
    assert(mkdir(path, 0700) == 0);
    const char *uploads[] = {"activity_1.png", "device_2.png", "32768.png"};
    for (size_t i = 0; i < sizeof(uploads) / sizeof(*uploads); i++) {
        snprintf(path, sizeof(path), "%s/data/assets/custom/%s", root, uploads[i]);
        assert(stbi_write_png(path, 1, 1, 3, (const unsigned char[]){255, 0, 0}, 3));
    }
    build_activity_list();
    assert(strcmp(g_activities[0].icon_path, "/data/assets/custom/activity_1.png") == 0);
    assert(resolve_device_icon(0, "", "Device", "2", resolved, sizeof(resolved)));
    assert(strcmp(resolved, "/data/assets/custom/device_2.png") == 0);
    assert(strcmp(theme_stock_path("/data/assets/custom/32768.png", resolved, sizeof(resolved)),
                  "/data/assets/custom/32768.png") == 0);
    snprintf(path, sizeof(path), "%s/data/assets/custom/activity_1.png", root);
    assert(unlink(path) == 0);
    g_rf_activities[0].icon_id = 32768;
    build_activity_list();
    assert(strcmp(g_activities[0].icon_path, "/data/assets/custom/32768.png") == 0);
    assert(resolve_device_icon(32768, "", "Device", "2", resolved, sizeof(resolved)));
    assert(strcmp(resolved, "/data/assets/custom/32768.png") == 0);

    g_prefer_theme_icons = true;
    build_activity_list();
    assert(strcmp(g_activities[0].icon_path, "/data/themes/test-grid/activities/1.png") == 0);
    assert(resolve_device_icon(32768, "", "Device", "2", resolved, sizeof(resolved)));
    assert(strcmp(resolved, "/data/themes/test-grid/devices/2.png") == 0);
    resolve_activity_icon_for_id("3", 32768, "", "Activity", resolved, sizeof(resolved));
    assert(strcmp(resolved, "/data/assets/custom/32768.png") == 0);
    assert(resolve_device_icon(32768, "", "Device", "3", resolved, sizeof(resolved)));
    assert(strcmp(resolved, "/data/assets/custom/32768.png") == 0);
    assert(strcmp(theme_stock_path(resolved, path, sizeof(path)),
                  "/data/themes/test-grid/custom/32768.png") == 0);

    for (size_t i = 1; i < sizeof(uploads) / sizeof(*uploads); i++) {
        snprintf(path, sizeof(path), "%s/data/assets/custom/%s", root, uploads[i]);
        assert(unlink(path) == 0);
    }
    snprintf(path, sizeof(path), "%s/data/assets/custom", root);
    assert(rmdir(path) == 0);
    snprintf(path, sizeof(path), "%s/data/assets", root);
    assert(rmdir(path) == 0);

    theme_load("classic");
    assert(!g_theme.textured_grid && !g_theme.grid_active_overlay && g_theme.grid_icon_offset_y == 0);
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
        fixture_path(path, sizeof(path), files[i]);
        assert(unlink(path) == 0);
    }
    for (size_t i = sizeof(dirs) / sizeof(*dirs); i > 0; i--) {
        fixture_path(path, sizeof(path), dirs[i - 1]);
        assert(rmdir(path) == 0);
    }
    snprintf(path, sizeof(path), "%s/data/themes", root);
    assert(rmdir(path) == 0);
    snprintf(path, sizeof(path), "%s/data", root);
    assert(rmdir(path) == 0);
    assert(rmdir(root) == 0);
    puts("PASS: textured tile fallback, per-ID art, synced icon priority, icon placement, alpha overlay and confirmation");
    return 0;
}
