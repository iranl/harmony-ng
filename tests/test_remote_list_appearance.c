#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "remote/remote_state.h"
#include "remote/remote_fb.h"
#include "remote/remote_ui.h"
#include "remote/remote_config.h"

static int allocations;
void *__real_malloc(size_t);
void *__wrap_malloc(size_t size) { allocations++; return __real_malloc(size); }
static int drawn;
static int expected_height;
static uint16_t expected_color;
void __wrap_fb_draw_text_aa(int x, int y, const char *s, uint16_t color, const font_aa_t *font) {
    if (strcmp(s, g_current_view == VIEW_DEVICE_BROWSER ? "Volume Up" : "VolumeUp")) return;
    assert(x >= 0 && x + fb_text_width_aa(s, font) <= FB_WIDTH);
    assert(y >= UI_CONTENT_Y && y + font->height <= FB_HEIGHT);
    assert(font->height == expected_height);
    assert(color == expected_color);
    drawn++;
}
bool __wrap_resolve_button_icon(const char *key, const char *label, char *path, size_t size) {
    (void)key; (void)label; (void)path; (void)size;
    return false;
}
int main(void) {
    g_fb_mem = calloc(1, FB_SIZE); assert(g_fb_mem);
    g_fb_size = FB_SIZE; g_rf_fd = -1;
    assert(g_list_text_size == 0 && g_list_text_color == 0);
    assert(fb_list_font(&g_font_main) == &g_font_main);
    assert(fb_list_font(&g_font_title) == &g_font_title);
    assert(fb_list_color(0x18e3) == 0x18e3);
    assert(fb_list_color(RGB_CYAN) == RGB_CYAN);
    for (int theme = 0; theme < 12; theme++) {
        theme_load("classic");
        for (int size = 1; size <= 3; size++) {
            static const int heights[] = {0, 13, 19, 23};
            g_list_text_size = size; theme_apply_list_text_size();
            int before = allocations;
            assert(fb_list_font(&g_font_main)->height == heights[size]);
            assert(fb_list_font(&g_font_title)->height == heights[size]);
            assert(allocations == before); /* reads in layout/input never allocate */
            assert(ui_list_row_h() >= heights[size] + 19);
            assert(ui_screen_btn_row_h() >= heights[size] + 25);
        }
    }
    g_settings_subview = SETTINGS_VIEW_DISPLAY;
    assert(get_settings_sub_count() == SETTINGS_DISPLAY_COUNT);
    execute_settings_action(SETTINGS_DISPLAY_FONT);
    assert(g_settings_subview == SETTINGS_VIEW_TEXT_APPEARANCE && get_settings_sub_count() == 5);
    g_current_view = VIEW_SETTINGS;
    for (int font = 0; font < 3; font++) {
        theme_apply_font_size(font);
        for (int row = 0; row < 5; row++) {
            int pixels = 0;
            for (int y = SETTINGS_LIST_Y; y < 318; y++) pixels += settings_item_at(120, y) == row;
            assert(pixels > g_font_main.height);
        }
        render_settings_screen();
    }
    assert(ui_go_back());
    assert(g_settings_subview == SETTINGS_VIEW_DISPLAY && g_selected_sub_item == SETTINGS_DISPLAY_FONT);
    execute_settings_action(SETTINGS_DISPLAY_FONT);
    g_list_text_size = g_list_text_color = 0;
    execute_settings_action(1); execute_settings_action(2);
    g_list_text_size = g_list_text_color = 0;
    load_settings_conf();
    assert(g_list_text_size == 1 && g_list_text_color == 1);
    assert(fb_list_color(RGB_CYAN) == 0xffff);
    /* Simulate a cold start: the writer saves theme before list_text_size.
     * Drop cached fonts before loading, so a warm cache cannot hide the bug. */
    for (int size = 1; size <= 3; size++) {
        static const int heights[] = {0, 13, 19, 23};
        g_list_text_size = size;
        save_settings_conf();
        g_list_text_size = 0;
        theme_load("classic");
        assert(fb_list_font(&g_font_main) == &g_font_main);
        load_settings_conf();
        assert(g_list_text_size == size);
        assert(fb_list_font(&g_font_main)->height == heights[size]);
        assert(fb_list_font(&g_font_title)->height == heights[size]);
    }
    /* Each language has translated rows and values; identifiers stay aligned. */
    for (int lang = 0; lang < REMOTE_LANG_COUNT; lang++) {
        g_language = lang;
        assert(strlen(tr(STR_LIST_TEXT_SIZE)) && strlen(tr(STR_LIST_TEXT_COLOR)));
        for (int size = 0; size < 4; size++) for (int color = 0; color < 9; color++) {
            g_list_text_size = size; theme_apply_list_text_size(); g_list_text_color = color;
            assert(strlen(fb_list_size_label()) && strlen(fb_list_color_label()));
        }
    }
    g_rf_device_count = 1;
    strcpy(g_rf_devices[0].id, "18");
    strcpy(g_rf_devices[0].name, "Receiver");
    store_rf_dev_cmd(0, 0, "VolumeUp");
    g_rf_button_count = 1;
    strcpy(g_rf_buttons[0].context_id, "1");
    g_rf_buttons[0].context_type = RF_CTYPE_SCREEN_BTN;
    strcpy(g_rf_buttons[0].label, "VolumeUp");
    strcpy(g_active_activity_id, "1");
    g_has_hub_config = true;
    g_browse_dev = 0; g_browse_sel = 0; g_selected_device_cmd = 0;
    for (int flat = 0; flat < 2; flat++) {
        g_theme.flat_rows = flat;
        for (int size = 0; size < 4; size++) for (int color = 0; color < 9; color++) {
            g_list_text_size = size; theme_apply_list_text_size(); g_list_text_color = color;
            expected_height = fb_list_font(flat ? &g_font_title : &g_font_main)->height;
            expected_color = fb_list_color(RGB_WHITE);
            drawn = 0; g_current_view = VIEW_DEVICE_BROWSER;
            render_device_browser_view(); assert(drawn == 1);
            expected_color = fb_list_color(RGB_WHITE);
            drawn = 0; g_current_view = VIEW_DEVICES;
            render_devices_screen(); assert(drawn == 1);
        }
    }
    g_settings_subview = SETTINGS_VIEW_TEXT_APPEARANCE;
    g_list_text_bold = 0;
    execute_settings_action(4);
    assert(g_list_text_bold == 1);
    g_list_text_bold = 0; load_settings_conf(); assert(g_list_text_bold == 1);
    execute_settings_action(4); assert(g_list_text_bold == 0);
    FILE *f = fopen(SETTINGS_CONFIG_FILE, "w"); assert(f);
    fputs("list_text_size=99\nlist_text_color=-2\n", f); fclose(f);
    load_settings_conf(); assert(g_list_text_size == 0 && g_list_text_color == 0);
    free(g_fb_mem);
    puts("PASS: theme defaults, font cache reload, 144 list renders, seven languages, settings and invalid input");
}
