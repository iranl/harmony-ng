#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>

#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_ui.h"
#include "remote/remote_ui_scroll.h"
#include "remote/remote_transition.h"
#include "remote/remote_fb.h"
#include "remote/remote_battery.h"
#include "remote/remote_input.h"
#include "remote/remote_power.h"
#include "remote/remote_rf.h"
#include "remote/remote_rf_sync.h"

static void tap(int x, int y) {
    g_touch_down_x = x;
    g_touch_down_y = y;
    handle_screen_touch_tap(x, y);
}

/* Send one custom icon over RF the way the Hub does: ICON_START with the raw id bytes
 * (id_len bytes copied into payload[5..24], no terminator added), chunks of 22 bytes, ICON_END
 * with the CRC16 of the data. */
static void send_icon(const char *id, size_t id_len, const uint8_t *data, size_t n, uint8_t seq) {
    rf_frame_t rf;
    uint8_t p[25] = {0};
    uint16_t chunks = (uint16_t)((n + 21) / 22);
    p[0] = 0;
    p[1] = (uint8_t)(n & 0xFF);
    p[2] = (uint8_t)(n >> 8);
    p[3] = (uint8_t)(chunks & 0xFF);
    p[4] = (uint8_t)(chunks >> 8);
    memcpy(&p[5], id, id_len > 20 ? 20 : id_len);
    rf_build_frame(&rf, 1, RF_MSG_ICON_START, seq++, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    for (uint16_t c = 0; c < chunks; c++) {
        size_t off = (size_t)c * 22;
        uint8_t len = (uint8_t)(n - off > 22 ? 22 : n - off);
        memset(p, 0, sizeof(p));
        p[0] = (uint8_t)(c & 0xFF);
        p[1] = (uint8_t)(c >> 8);
        p[2] = len;
        memcpy(&p[3], data + off, len);
        rf_build_frame(&rf, 1, RF_MSG_ICON_CHUNK, seq++, 0, p, (uint8_t)(3 + len));
        handle_hub_frame_remote(&rf);
    }
    uint16_t crc = rf_crc16(data, n);
    memset(p, 0, sizeof(p));
    p[0] = (uint8_t)(crc & 0xFF);
    p[1] = (uint8_t)(crc >> 8);
    rf_build_frame(&rf, 1, RF_MSG_ICON_END, seq, RF_FLAG_ACK_REQ, p, 2);
    handle_hub_frame_remote(&rf);
}

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static void text_fit(void) {
    char line[64], next[64];
    const font_aa_t *f = &g_font_main;
    int w = fb_text_width_aa("AVR-X1800H", f);
    assert(fb_split_text(line, next, sizeof(line), "Denon AVR-X1800H", f, w, false) == 2);
    assert(!strcmp(line, "Denon") && !strcmp(next, "AVR-X1800H"));
    assert(fb_split_text(line, next, sizeof(line), "Audio/Video", f, fb_text_width_aa("Audio/", f), false) == 2);
    assert(!strcmp(line, "Audio/") && !strcmp(next, "Video"));
    assert(fb_split_text(line, next, sizeof(line), "HDMI2", f, w, false) == 1);
    assert(!strcmp(line, "HDMI2"));
    /* A label ending in real dots is still a complete label. */
    w = fb_text_width_aa("Joining...", f);
    assert(fb_split_text(line, next, sizeof(line), "WiFi Joining...", f, w, false) == 2);
    assert(!strcmp(next, "Joining..."));
    const char *raw = "\xd7\x91\xd7\x91\xd7\x91\xd7\x91";
    w = fb_text_width_aa("\xd7\x91\xd7\x91", f);
    assert(fb_split_text(line, next, sizeof(line), raw, f, w, true) == 2);
    assert(strlen(line) == 4 && !strcmp(next, raw + 4));
    /* Small buffers, a missing UTF-8 continuation and a width below one glyph. */
    for (size_t n = 1; n <= sizeof(line); n++) {
        for (int i = 0; i < 80; i++) {
            const char *text = i % 2 ? "Subtitles" : "TV / \xd7\x91\xd7";
            fb_split_text(line, next, n, text, f, i, true);
            assert(strlen(line) < n && strlen(next) < n);
            assert(fb_text_width_aa(line, f) <= i && fb_text_width_aa(next, f) <= i);
        }
    }
    puts("[+] Remote labels: intact models, punctuation, dots, RTL and small buffers");
}

/* An older Hub leaves the request for the list of single fixes without an answer: Help goes on to
   re-sending everything (the list: test_remote_steps.c) */
static void hub_has_no_fixes(void) {
    uint64_t now = get_monotonic_ms();
    for (int i = 1; i <= 3; i++) ui_help_tick(now + (uint64_t)i * 700);
}

int main(void) {
    printf("[*] Running Headless Remote UI Engine Mock Test...\n");

    /* 1. Allocate virtual framebuffer memory */
    g_fb_size = FB_SIZE;
    g_fb_mem = (uint16_t *)calloc(1, FB_SIZE);
    assert(g_fb_mem != NULL);

    /* Clip once without writing beyond the visible intersection, even for extreme
       off-screen coordinates whose sums would overflow a signed int. */
    memset(g_backbuffer, 0, sizeof(g_backbuffer));
    fb_clip_rows(2, 4);
    fb_fill_rect(-2, 1, 5, 4, 0x1234);
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 6; x++)
            assert(g_backbuffer[y * FB_WIDTH + x] ==
                   ((y >= 2 && y < 4 && x < 3) ? 0x1234 : 0));
    fb_fill_rect(INT_MAX, INT_MAX, INT_MAX, INT_MAX, 0xffff);
    fb_fill_rect(INT_MIN, INT_MIN, INT_MAX, INT_MAX, 0xffff);
    fb_fill_rect(0, 2, -1, 1, 0xffff);
    assert(g_backbuffer[2 * FB_WIDTH] == 0x1234);
    assert(g_backbuffer[2 * FB_WIDTH + 3] == 0);
    fb_clip_reset();

    text_fit();
    memset(g_backbuffer, 0, sizeof(g_backbuffer));
    fb_clip_rows(31, 35);
    fb_light(20, 32, 80, 40, 0xffff, 32);
    fb_light(INT_MIN, INT_MAX, 640, 640, 0xffff, 32);
    fb_light(0, 0, 0, INT_MAX, 0xffff, 32);
    assert(g_backbuffer[32 * FB_WIDTH + 20] == 0xffff);
    for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++)
        if (i / FB_WIDTH < 31 || i / FB_WIDTH >= 35) assert(!g_backbuffer[i]);
    fb_clip_reset();

    /* Compare the optimized fill to a per-pixel coverage reference. */
    unsigned int fill_seed = 0x12345678u;
    for (int sample = 0; sample < 512; sample++) {
        int v[4];
        for (int k = 0; k < 4; k++) {
            fill_seed = fill_seed * 1664525u + 1013904223u;
            v[k] = (int)((fill_seed >> 8) % 700) - 200;
        }
        memset(g_backbuffer, 0, sizeof(g_backbuffer));
        fb_clip_rows(7, 301);
        fb_fill_rect(v[0], v[1], v[2], v[3], 0x5aa5);
        for (int y = 0; y < FB_HEIGHT; y++)
            for (int x = 0; x < FB_WIDTH; x++) {
                bool covered = v[2] > 0 && v[3] > 0 && x >= v[0] &&
                    (int64_t)x < (int64_t)v[0] + v[2] && y >= v[1] &&
                    (int64_t)y < (int64_t)v[1] + v[3] && y >= 7 && y < 301;
                assert(g_backbuffer[y * FB_WIDTH + x] == (covered ? 0x5aa5 : 0));
            }
    }
    fb_clip_reset();

    /* Initialize wallpaper & font */
    load_wallpaper_asset();

    /* 2. Setup mock activities */
    g_activity_count = 3;
    strncpy(g_activities[0].id, "1001", sizeof(g_activities[0].id));
    strncpy(g_activities[0].name, "Watch Apple TV", sizeof(g_activities[0].name));
    strncpy(g_activities[0].type_str, "VirtualTelevisionN", sizeof(g_activities[0].type_str));

    strncpy(g_activities[1].id, "1002", sizeof(g_activities[1].id));
    strncpy(g_activities[1].name, "Play PlayStation", sizeof(g_activities[1].name));
    strncpy(g_activities[1].type_str, "VirtualGameConsole", sizeof(g_activities[1].type_str));

    strncpy(g_activities[2].id, "1003", sizeof(g_activities[2].id));
    strncpy(g_activities[2].name, "Listen to Music", sizeof(g_activities[2].name));
    strncpy(g_activities[2].type_str, "VirtualAudioSystem", sizeof(g_activities[2].type_str));

    g_current_view = VIEW_ACTIVITIES;
    g_screen_on = true;
    g_touch_enabled = true;
    g_rf_link_connected = true;
    g_confirm_activity = false;
    g_key_hint_pending = false;

    /* 3. Render screen and verify buffer modified */
    printf("[-] Testing initial activities rendering...\n");
    render_screen();

    /* Verify non-zero pixels written */
    int non_zero = 0;
    for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) {
        if (g_fb_mem[i] != 0) non_zero++;
    }
    assert(non_zero > 1000);
    printf("[+] Render produced %d active pixels\n", non_zero);

    /* 4. Status bar: the gear opens the menu, and a tap outside it closes the menu without acting.
          The bottom keys drive the screen only without touch, which the NAV indicator shows */
    printf("[-] Testing status bar menu and NAV indicator...\n");
    tap(10, 20);
    assert(g_menu_open);
    tap(200, 200);
    assert(!g_menu_open);
    assert(!g_is_switching_activity);
    header_layout_t hl;
    header_layout(&hl);
    assert(hl.nav_x < 0);
    assert(hl.link_x >= HDR_GEAR_W && hl.link_x + hl.link_w < FB_WIDTH / 2);
    tap(hl.link_x + 7, 12);
    assert(g_link_panel_open && !g_menu_open);
    tap(120, 160);
    assert(!g_link_panel_open);
    bool old_update = g_update_config_available;
    g_update_config_available = true;
    header_layout(&hl);
    assert(hl.update_x >= hl.battery_x - 4);
    tap(hl.update_x + 7, 8); /* clock */
    assert(g_current_view == VIEW_ACTIVITIES);
    tap(hl.update_x + 7, 26);
    assert(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_UPDATE);
    g_current_view = VIEW_ACTIVITIES;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    g_update_config_available = old_update;
    g_selected_activity = 0;
    handle_navigation_key(74, 1); /* rocker down */
    assert(g_selected_activity == 0);
    g_touch_enabled = false;
    header_layout(&hl);
    assert(hl.nav_x == -1); /* Persistent NAV indicator dropped to keep top bar compact */
    handle_navigation_key(74, 1);
    assert(g_selected_activity == 1);
    g_touch_enabled = true;
    g_selected_activity = 0;
    printf("[+] Gear opened and closed the menu; bottom keys drive the screen only without touch\n");

    /* 5. Test Activity Selection Tap (x=120, y=80 -> Card 0) */
    printf("[-] Testing activity card selection tap...\n");
    tap(120, 80);
    assert(g_is_switching_activity == true);
    assert(strcmp(g_switching_target_name, "Watch Apple TV") == 0);
    printf("[+] Activity selection triggered switch to '%s'\n", g_switching_target_name);

    /* Simulate switch completion */
    g_is_switching_activity = false;
    strncpy(g_active_activity_id, "1001", sizeof(g_active_activity_id));
    strncpy(g_active_activity_name, "Watch Apple TV", sizeof(g_active_activity_name));

    /* Selecting the running activity opens its screen instead of switching again */
    g_current_view = VIEW_ACTIVITIES;
    tap(120, 80);
    assert(!g_is_switching_activity);
    assert(g_current_view == VIEW_DEVICES);
    printf("[+] Selecting the running activity opened its screen\n");

    /* 6. Test Settings Navigation */
    printf("[-] Testing settings view and language cycling...\n");
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    render_screen();

    remote_lang_t orig_lang = g_language;
    remote_lang_cycle();
    assert(g_language != orig_lang);
    printf("[+] Language cycled from %s to %s\n", remote_lang_code(orig_lang), remote_lang_code(g_language));

    /* 7. Test Brightness and sysfs backlight write */
    set_backlight_level(4);
    FILE *fbl = fopen("/sys/class/backlight/ap3156_backlight/brightness", "r");
    assert(fbl != NULL);
    char bl_buf[16] = {0};
    assert(fgets(bl_buf, sizeof(bl_buf), fbl) != NULL);
    int bl_val = atoi(bl_buf);
    assert(bl_val == 24); /* level 4 * 6 = 24 */
    fclose(fbl);
    printf("[+] Backlight level 4 scaled and written to sysfs: %d\n", bl_val);

    /* 8. Test Transition Timing Sequence (build_combined_activity_sequence) */
    printf("[-] Testing activity switch transition timing calculation...\n");
    g_rf_step_count = 0;
    /* -1 (PowerOff) stopSequence: 2 steps before Switched, then Switched + 20s tail + step */
    strncpy(g_rf_steps[g_rf_step_count].act_id, "-1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0x80;
    g_rf_steps[g_rf_step_count].delay_ms = 2250;
    strncpy(g_rf_steps[g_rf_step_count++].name, "PowerOn", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "-1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0x81;
    g_rf_steps[g_rf_step_count].delay_ms = 250;
    strncpy(g_rf_steps[g_rf_step_count++].name, "PowerOn", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "-1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0x82;
    g_rf_steps[g_rf_step_count].delay_ms = 20250;
    strncpy(g_rf_steps[g_rf_step_count++].name, "Switched", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "-1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0x83;
    g_rf_steps[g_rf_step_count].delay_ms = 250;
    strncpy(g_rf_steps[g_rf_step_count++].name, "PowerOn", 15);

    /* 1 (ShieldTV): startSequence has no Switched step */
    strncpy(g_rf_steps[g_rf_step_count].act_id, "1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0;
    g_rf_steps[g_rf_step_count].delay_ms = 300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "Play", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 1;
    g_rf_steps[g_rf_step_count].delay_ms = 5300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "PowerOn", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "1", 11);
    g_rf_steps[g_rf_step_count].step_idx = 2;
    g_rf_steps[g_rf_step_count].delay_ms = 300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "InputHdmi4", 15);

    /* 2 (PS5): startSequence has Switched step followed by 20s tail and deferred step */
    strncpy(g_rf_steps[g_rf_step_count].act_id, "2", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0;
    g_rf_steps[g_rf_step_count].delay_ms = 300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "Rewind", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "2", 11);
    g_rf_steps[g_rf_step_count].step_idx = 1;
    g_rf_steps[g_rf_step_count].delay_ms = 5300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "PowerOn", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "2", 11);
    g_rf_steps[g_rf_step_count].step_idx = 2;
    g_rf_steps[g_rf_step_count].delay_ms = 300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "InputHdmi2", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "2", 11);
    g_rf_steps[g_rf_step_count].step_idx = 3;
    g_rf_steps[g_rf_step_count].delay_ms = 20300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "Switched", 15);

    strncpy(g_rf_steps[g_rf_step_count].act_id, "2", 11);
    g_rf_steps[g_rf_step_count].step_idx = 4;
    g_rf_steps[g_rf_step_count].delay_ms = 300;
    strncpy(g_rf_steps[g_rf_step_count++].name, "InputHdmi2", 15);

    /* Test A: Switch PowerOff (-1) -> ShieldTV (1) [no Switched in 1 -> count until last step] */
    rf_act_step_t test_steps[32];
    uint32_t total_a = 0;
    int count_a = build_combined_activity_sequence("-1", "1", test_steps, 32, &total_a);
    assert(count_a == 6);
    assert(total_a == 8400); /* 2250 + 250 + 300 + 5300 + 300 = 8400 ms */
    assert(strcmp(test_steps[5].name, "Activity switched") == 0);
    assert(test_steps[5].delay_ms == 0);
    printf("[+] Switch -1 -> 1 timing verified: %ums across %d steps\n", total_a, count_a);

    /* Test B: Switch PowerOff (-1) -> PS5 (2) [Switched in 2 -> count until Switched step] */
    uint32_t total_b = 0;
    int count_b = build_combined_activity_sequence("-1", "2", test_steps, 32, &total_b);
    assert(count_b == 6);
    assert(total_b == 8400); /* 2250 + 250 + 300 + 5300 + 300 = 8400 ms (excludes 20.3s tail) */
    assert(strcmp(test_steps[5].name, "Activity switched") == 0);
    assert(test_steps[5].delay_ms == 0);
    printf("[+] Switch -1 -> 2 timing verified: %ums across %d steps\n", total_b, count_b);

    /* Test C: a switch shorter than 1.5 s shows for 2 s (an older Hub sends no Warmup step) */
    strncpy(g_rf_steps[g_rf_step_count].act_id, "3", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0;
    g_rf_steps[g_rf_step_count].delay_ms = 800;
    strncpy(g_rf_steps[g_rf_step_count++].name, "InputHdmi3", 15);
    uint32_t total_c = 0;
    build_combined_activity_sequence("", "3", test_steps, 32, &total_c);
    assert(total_c == 2000);
    printf("[+] Short switch raised to %ums\n", total_c);

    /* Test D: one Warmup step, the longest of the devices the leaving activity does not use */
    strncpy(g_rf_steps[g_rf_step_count].act_id, "4", 11);
    g_rf_steps[g_rf_step_count].step_idx = 0;
    g_rf_steps[g_rf_step_count].delay_ms = 9000;
    g_rf_steps[g_rf_step_count].warm_dev = 1; /* device 0 */
    strncpy(g_rf_steps[g_rf_step_count++].name, "Warmup", 15);
    strncpy(g_rf_steps[g_rf_step_count].act_id, "4", 11);
    g_rf_steps[g_rf_step_count].step_idx = 1;
    g_rf_steps[g_rf_step_count].delay_ms = 3000;
    g_rf_steps[g_rf_step_count].warm_dev = 2; /* device 1 */
    strncpy(g_rf_steps[g_rf_step_count++].name, "Warmup", 15);
    strncpy(g_rf_steps[g_rf_step_count].act_id, "4", 11);
    g_rf_steps[g_rf_step_count].step_idx = 2;
    g_rf_steps[g_rf_step_count].delay_ms = 2000;
    strncpy(g_rf_steps[g_rf_step_count++].name, "InputHdmi1", 15);
    int saved_act_count = g_rf_activity_count;
    rf_activity_t saved_act = g_rf_activities[0];
    g_rf_activity_count = 1;
    snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "5");
    g_rf_activities[0].dev_count = 1;
    g_rf_activities[0].devs[0] = 0; /* activity 5 uses device 0: it is on already */
    uint32_t total_d = 0;
    int count_d = build_combined_activity_sequence("", "4", test_steps, 32, &total_d);
    assert(count_d == 3 && strcmp(test_steps[0].name, "Warmup") == 0 && test_steps[0].delay_ms == 9000);
    assert(total_d == 11000);
    build_combined_activity_sequence("5", "4", test_steps, 32, &total_d);
    assert(strcmp(test_steps[1].name, "Warmup") == 0 && test_steps[1].delay_ms == 3000); /* after "Stop old act" */
    assert(total_d == 1500 + 3000 + 2000);
    g_rf_activities[0].devs[0] = 1; /* now both devices are off before the switch */
    g_rf_activities[0].dev_count = 0;
    build_combined_activity_sequence("5", "4", test_steps, 32, &total_d);
    assert(total_d == 1500 + 9000 + 2000);
    g_rf_activities[0] = saved_act;
    g_rf_activity_count = saved_act_count;
    printf("[+] Warmup kept only for devices that are off before the switch\n");

    /* 9. A device name longer than its list chunk arrives whole in RF_MSG_NAME_TAIL_CHUNK frames */
    const char *long_name = "Marantz AV Receiver in the Living Room!"; /* 39 bytes: chunk 16 + tails 22 + 1 */
    assert(strlen(long_name) == RF_NAME_SIZE - 1);
    rf_frame_t rf;
    uint8_t p[25] = {0};
    p[0] = 2; p[1] = 3; p[2] = 15; /* index, count, icon type */
    memcpy(&p[3], "6", 1);
    memcpy(&p[7], long_name, 16);
    rf_build_frame(&rf, 1, RF_MSG_DEVICE_LIST_CHUNK, 1, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    assert(strcmp(g_rf_devices[2].name, "Marantz AV Recei") == 0);
    for (size_t off = 16; off < strlen(long_name); off += 22) {
        memset(p, 0, sizeof(p));
        p[0] = 1; p[1] = 2; p[2] = (uint8_t)off;
        strncpy((char *)&p[3], long_name + off, 22);
        rf_build_frame(&rf, 1, RF_MSG_NAME_TAIL_CHUNK, (uint8_t)(2 + off), RF_FLAG_ACK_REQ, p, 25);
        handle_hub_frame_remote(&rf);
        handle_hub_frame_remote(&rf); /* a resent frame must not repeat the text */
    }
    assert(strcmp(g_rf_devices[2].name, long_name) == 0);
    printf("[+] Long device name assembled: %s\n", g_rf_devices[2].name);

    /* 10. RF link quality: the lower of link reports and Hub replies sets the bars */
    const uint64_t T = 1000000;
    link_quality_t lq;
    g_rf_link_connected = true;
    link_reset();
    link_quality(T, &lq);
    assert(lq.state == LINK_OK && lq.bars == 4 && lq.status_pct == -1 && lq.reply_pct == -1);
    for (int i = 0; i < 30; i++) {
        uint64_t t = T - 25000 + i * 800;
        link_note_status(true, t);
        link_note_query((uint8_t)(200 + i), t);
        /* Replies carry the low 4 bits of the query's sequence number */
        if (i % 5 < 3) link_note_reply((uint8_t)((200 + i) & 0x0F), t + 300); /* 60 % answered in time */
        else link_note_reply((uint8_t)((200 + i) & 0x0F), t + 1500);          /* too late to count */
    }
    link_note_query(99, T - 200); /* not yet due, unanswered: not counted */
    link_quality(T, &lq);
    assert(lq.status_pct == 100 && lq.reply_pct == 60);
    assert(lq.state == LINK_OK && lq.bars == 2);

    /* Link up but no reply for 10 s: the Hub is silent. On a link that is mostly lost, the
       missing replies are the radio's fault, so it shows one bar instead */
    link_reset();
    for (int i = 0; i < 30; i++) {
        link_note_status(true, T - 25000 + i * 800);
        link_note_query((uint8_t)i, T - 25000 + i * 800);
    }
    link_quality(T, &lq);
    assert(lq.state == LINK_HUB_SILENT);
    link_reset();
    for (int i = 0; i < 30; i++) {
        link_note_status(i % 2 == 0, T - 25000 + i * 800);
        link_note_query((uint8_t)i, T - 25000 + i * 800);
    }
    link_quality(T, &lq);
    assert(lq.state == LINK_OK && lq.bars == 1);
    g_rf_link_connected = false;
    link_quality(T, &lq);
    assert(lq.state == LINK_NO_HUB);
    g_is_syncing_config = false; /* the device list chunk above started a sync */
    header_layout(&hl);
    assert(hl.badge_w > 0 && hl.badge_x + hl.badge_w < FB_WIDTH / 2);
    tap(FB_WIDTH / 2, 26);
    assert(!g_link_panel_open);
    tap(hl.badge_x + hl.badge_w - 1, 26);
    assert(g_link_panel_open);
    tap(120, 160);
    assert(!g_link_panel_open);
    printf("[+] Link quality: bars from the weaker measure, late replies ignored, silent Hub detected\n");

    /* 11. Help: listed in the menu only while an activity runs; follows the Hub's
       status frames, ignores repeats and frames after it closed */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    g_current_view = VIEW_ACTIVITIES;
    ui_menu_open();
    ui_menu_handle_key(28);
    assert(!ui_help_active() && g_current_view == VIEW_SETTINGS);

    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1001");
    g_current_view = VIEW_ACTIVITIES;
    ui_menu_open();
    ui_menu_handle_key(28);
    assert(ui_help_active());
    hub_has_no_fixes();
    memset(p, 0, sizeof(p));
    p[0] = RF_HELP_STARTED;
    rf_build_frame(&rf, 1, RF_MSG_HELP_STATUS, 1, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    p[0] = RF_HELP_QUESTION; p[1] = 0; p[2] = 2;
    memcpy(&p[3], "6", 1);
    memcpy(&p[11], "Marantz AV Rec", 14);
    rf_build_frame(&rf, 1, RF_MSG_HELP_STATUS, 2, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    handle_hub_frame_remote(&rf); /* resent: still the first question */
    tap(FB_WIDTH - 20, FB_HEIGHT - 50); /* No */
    assert(ui_help_active());           /* waits for the second question */
    p[1] = 1;
    memcpy(&p[3], "9", 1);
    rf_build_frame(&rf, 1, RF_MSG_HELP_STATUS, 3, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    ui_help_handle_key(28);             /* Yes: the last answer shows the summary */
    assert(ui_help_active());
    ui_help_tick(get_monotonic_ms() + 3001);
    assert(!ui_help_active() && g_current_view == VIEW_DEVICES);
    p[0] = RF_HELP_STARTED;
    rf_build_frame(&rf, 1, RF_MSG_HELP_STATUS, 4, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    assert(!ui_help_active());

    ui_help_start();
    hub_has_no_fixes();
    p[0] = RF_HELP_BUSY;
    rf_build_frame(&rf, 1, RF_MSG_HELP_STATUS, 5, RF_FLAG_ACK_REQ, p, 25);
    handle_hub_frame_remote(&rf);
    tap(FB_WIDTH / 2, FB_HEIGHT / 2);   /* a tap closes the summary */
    assert(!ui_help_active());
    printf("[+] Help: menu item only while an activity runs, questions answered, late frames ignored\n");

    /* 11b. Sleep Timer (issue #338): opens only while an activity runs, asks the Hub for the
       state, a picked duration or Cancel follows the Hub's answer, closes after the
       confirmation, Back, the back button and a swipe to the right close it, late frames are
       ignored; the status bar icon follows the state the Hub sends, asked or not */
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
    ui_sleep_open();
    assert(!ui_sleep_active());
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1001");
    g_current_view = VIEW_DEVICES;
    ui_sleep_open();
    assert(ui_sleep_active());
    /* The Hub's answer echoes the request it answers (RF_SLEEP_REPLY); unasked state has none */
#define SLEEP_ST(code, left, echo, seq) do { memset(p, 0, sizeof(p)); p[0] = (code); p[1] = (uint8_t)(left); \
        if ((echo) >= 0) { p[3] = RF_SLEEP_REPLY; p[4] = (uint8_t)((echo) & 0xFF); p[5] = (uint8_t)(((echo) >> 8) & 0xFF); } \
        rf_build_frame(&rf, 1, RF_MSG_SLEEP_STATUS, (seq), RF_FLAG_ACK_REQ, p, 6); } while (0)
    SLEEP_ST(RF_SLEEP_OFF, 0, RF_SLEEP_QUERY, 6);
    handle_hub_frame_remote(&rf);
    tap(140, UI_CONTENT_Y + 70 + 10);   /* the "30 min" button, right of the first row */
    assert(ui_sleep_active());          /* waits for the Hub */
    SLEEP_ST(RF_SLEEP_ON, 30, 30, 7);
    handle_hub_frame_remote(&rf);
    assert(ui_sleep_active());          /* the confirmation shows */
    assert(ui_sleep_timer_running());   /* and the status bar icon */
    ui_sleep_tick(get_monotonic_ms() + 1501);
    assert(!ui_sleep_active() && g_current_view == VIEW_DEVICES);
    handle_hub_frame_remote(&rf);       /* a late frame */
    assert(!ui_sleep_active());

    ui_sleep_open();
    SLEEP_ST(RF_SLEEP_ON, 28, RF_SLEEP_QUERY, 8);
    handle_hub_frame_remote(&rf);
    ui_sleep_handle_key(108);           /* down from 1 h: 2 h */
    ui_sleep_handle_key(108);           /* 4 h */
    ui_sleep_handle_key(108);           /* Cancel timer */
    ui_sleep_handle_key(28);            /* OK */
    /* the Hub's unasked state, retried for a remote that was asleep, lands first: not the answer */
    SLEEP_ST(RF_SLEEP_ON, 90, -1, 9);
    handle_hub_frame_remote(&rf);
    ui_sleep_tick(get_monotonic_ms() + 1600);
    assert(ui_sleep_active());          /* still waiting: no "Off in 90 min" confirmation that closes */
    SLEEP_ST(RF_SLEEP_ON, 90, 60, 10);  /* the answer to some other request: not this one either */
    handle_hub_frame_remote(&rf);
    ui_sleep_tick(get_monotonic_ms() + 1700);
    assert(ui_sleep_active());
    SLEEP_ST(RF_SLEEP_OFF, 0, 0, 11);   /* the answer to Cancel */
    handle_hub_frame_remote(&rf);
    tap(FB_WIDTH / 2, FB_HEIGHT / 2);   /* a tap closes the confirmation */
    assert(!ui_sleep_active());
    assert(!ui_sleep_timer_running());  /* no icon after the cancel */

    /* The state the Hub sends unasked (a timer set from the web UI, its end): the icon */
    header_layout_t shl;
    SLEEP_ST(RF_SLEEP_ON, 45, -1, 12);
    handle_hub_frame_remote(&rf);
    assert(!ui_sleep_active() && ui_sleep_timer_running());
    header_layout(&shl);
    assert(shl.sleep_x >= shl.battery_x - 4 && shl.sleep_x > shl.link_x);
    SLEEP_ST(RF_SLEEP_OFF, 0, -1, 13);
    handle_hub_frame_remote(&rf);
    assert(!ui_sleep_timer_running());
    header_layout(&shl);
    assert(shl.sleep_x < 0);

    /* The back button at the left of the title, and a swipe to the right */
    ui_sleep_open();
    SLEEP_ST(RF_SLEEP_OFF, 0, RF_SLEEP_QUERY, 14);
    handle_hub_frame_remote(&rf);
    tap(20, UI_CONTENT_Y + 16);
    assert(!ui_sleep_active() && g_current_view == VIEW_DEVICES);
    ui_sleep_open();
    handle_hub_frame_remote(&rf);
    g_touch_down_x = 30;
    g_touch_down_y = FB_HEIGHT / 2;
    handle_screen_touch_tap(200, FB_HEIGHT / 2);
    assert(!ui_sleep_active());

    /* Opened from a hard key over another view: closing goes back there, not to Devices */
    g_current_view = VIEW_ACTIVITIES;
    ui_sleep_open();
    SLEEP_ST(RF_SLEEP_OFF, 0, RF_SLEEP_QUERY, 15);
    handle_hub_frame_remote(&rf);
    ui_sleep_handle_key(158);
    assert(!ui_sleep_active() && g_current_view == VIEW_ACTIVITIES);
    g_current_view = VIEW_DEVICES;

    ui_sleep_open();
    SLEEP_ST(RF_SLEEP_NO_ACTIVITY, 0, RF_SLEEP_QUERY, 16);
    handle_hub_frame_remote(&rf);
    assert(ui_sleep_active());          /* the error stays until Back */
    ui_sleep_handle_key(158);
    assert(!ui_sleep_active());

    /* The Hub left the activity the screen showed: the pick is refused and says so */
    ui_sleep_open();
    SLEEP_ST(RF_SLEEP_OFF, 0, RF_SLEEP_QUERY, 17);
    handle_hub_frame_remote(&rf);
    tap(140, UI_CONTENT_Y + 70 + 10);   /* 30 min */
    SLEEP_ST(RF_SLEEP_OTHER_ACTIVITY, 0, 30, 18);
    handle_hub_frame_remote(&rf);
    ui_sleep_tick(get_monotonic_ms() + 1600);
    assert(ui_sleep_active() && !ui_sleep_timer_running());
    ui_sleep_handle_key(158);
    assert(!ui_sleep_active());
#undef SLEEP_ST
    ui_sleep_open();
    ui_sleep_tick(get_monotonic_ms() + 2001);
    ui_sleep_tick(get_monotonic_ms() + 4002);
    ui_sleep_tick(get_monotonic_ms() + 6003); /* three requests unanswered: the error */
    assert(ui_sleep_active());
    ui_sleep_close();
    assert(!ui_sleep_active());
    printf("[+] Sleep Timer: only while an activity runs, a pick and Cancel follow the Hub's answer (not its unasked state), errors stay until Back, back button, swipe, back to the view it opened over, status bar icon\n");

    /* 12. Drag scrolling of the home pages */
    g_activity_count = 13;
    for (int i = 0; i < g_activity_count; i++) {
        snprintf(g_activities[i].id, sizeof(g_activities[i].id), "%d", 30001 + i);
        snprintf(g_activities[i].name, sizeof(g_activities[i].name), "Activity %d", i + 1);
    }
    g_current_view = VIEW_ACTIVITIES;
    g_home_layout = HOME_LAYOUT_LIST;
    g_touch_enabled = true;
    g_menu_open = g_key_hint_pending = g_link_panel_open = false;
    g_confirm_pending_idx = -1;
    g_selected_activity = 0;
    uint64_t ms = 1000000;
    #define SETTLE() do { for (int f = 0; f < 40 && home_scroll_settling(); f++) { ms += 28; home_scroll_tick(ms); } } while (0)

    /* Dragged past a third of a page: the next page settles in */
    home_scroll_touch_down(120, 250, ms);
    for (int y = 240; y >= 120; y -= 20) { ms += 40; home_scroll_touch_move(120, y, ms); }
    assert(home_scroll_offset() == -130 && home_scroll_active());
    ms += 40;
    assert(home_scroll_touch_up(120, 120, ms));
    SETTLE();
    assert(!home_scroll_active() && home_scroll_offset() == 0 && g_selected_activity == 5);

    /* A short fast flick moves a page too */
    home_scroll_touch_down(120, 250, ms);
    ms += 10; home_scroll_touch_move(120, 225, ms);
    ms += 10; home_scroll_touch_move(120, 200, ms);
    ms += 10;
    assert(home_scroll_touch_up(120, 200, ms));
    SETTLE();
    assert(g_selected_activity == 10);

    /* A short slow drag settles back on the same page */
    home_scroll_touch_down(120, 150, ms);
    for (int y = 160; y <= 200; y += 10) { ms += 100; home_scroll_touch_move(120, y, ms); }
    ms += 100;
    assert(home_scroll_touch_up(120, 200, ms));
    SETTLE();
    assert(g_selected_activity == 10 && home_scroll_offset() == 0);

    /* Past the last page the page moves a third as far, then settles back */
    home_scroll_touch_down(120, 250, ms);
    ms += 40; home_scroll_touch_move(120, 100, ms);
    assert(home_scroll_offset() == -50);
    ms += 40;
    home_scroll_touch_up(120, 100, ms);
    SETTLE();
    assert(g_selected_activity == 10);

    /* A tap is not a drag */
    home_scroll_touch_down(120, 150, ms);
    ms += 50; home_scroll_touch_move(120, 155, ms);
    assert(!home_scroll_touch_up(120, 155, ms) && !home_scroll_active());

    /* The status bar doesn't start a drag */
    home_scroll_touch_down(120, 10, ms);
    ms += 40; home_scroll_touch_move(120, 200, ms);
    assert(!home_scroll_active() && !home_scroll_touch_up(120, 200, ms));

    /* The carousel: one activity per page, dragged sideways */
    g_home_layout = HOME_LAYOUT_CAROUSEL;
    g_selected_activity = 0;
    assert(activity_page_size() == 1);
    home_scroll_touch_down(200, 150, ms);
    ms += 40; home_scroll_touch_move(150, 155, ms);
    ms += 40; home_scroll_touch_move(100, 155, ms);
    assert(home_scroll_offset() == -100);
    ms += 40;
    assert(home_scroll_touch_up(100, 155, ms));
    SETTLE();
    assert(g_selected_activity == 1);

    /* A vertical drag doesn't move the carousel */
    home_scroll_touch_down(120, 100, ms);
    ms += 40; home_scroll_touch_move(125, 200, ms);
    assert(!home_scroll_active() && !home_scroll_touch_up(125, 200, ms));

    /* A key moving to the neighbour slides the new page in from the side it lies on */
    g_selected_activity = 2;
    home_scroll_slide_from(1, ms);
    assert(home_scroll_settling() && home_scroll_offset() == FB_WIDTH);
    uint64_t slide_start = ms;
    SETTLE();
    assert(home_scroll_offset() == 0 && g_selected_activity == 2 && ms - slide_start <= 200 + 2 * 28);
    g_home_layout = HOME_LAYOUT_LIST;
    #undef SETTLE
    printf("[+] Home drag scrolling: drag, flick, snap back, edge resistance, taps, carousel\n");

    /* 12b. Swipes routed through home_scroll_touch_* before handle_screen_touch_tap(), as touch_released() does */
    {
        int saved_act_count = g_activity_count;
        char saved_active[sizeof(g_active_activity_id)];
        snprintf(saved_active, sizeof(saved_active), "%s", g_active_activity_id);
        int saved_pairing = g_pairing_state;
        bool saved_link = g_rf_link_connected;
        uint8_t saved_addr[4];
        memcpy(saved_addr, g_paired_hub_addr, sizeof(saved_addr));

        g_activity_count = 3;
        snprintf(g_activities[0].id, sizeof(g_activities[0].id), "1001");
        snprintf(g_activities[1].id, sizeof(g_activities[1].id), "1002");
        snprintf(g_activities[2].id, sizeof(g_activities[2].id), "1003");
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "1001");
        g_selected_activity = 0;

        /* List layout: horizontal swipe is not taken by vertical home_scroll, so it opens commands */
        g_home_layout = HOME_LAYOUT_LIST;
        g_current_view = VIEW_ACTIVITIES;
        g_touch_down_x = 200; g_touch_down_y = 150;
        home_scroll_touch_down(200, 150, ms);
        ms += 20; home_scroll_touch_move(130, 150, ms);
        ms += 20; home_scroll_touch_move(60, 150, ms);
        ms += 20;
        if (!home_scroll_touch_up(60, 150, ms)) handle_screen_touch_tap(60, 150);
        assert(g_current_view == VIEW_DEVICES);

        /* Carousel with >1 activities: horizontal swipe pages between activities and does not enter commands */
        g_home_layout = HOME_LAYOUT_CAROUSEL;
        g_current_view = VIEW_ACTIVITIES;
        g_selected_activity = 2; /* last page */
        g_touch_down_x = 200; g_touch_down_y = 150;
        home_scroll_touch_down(200, 150, ms);
        ms += 40; home_scroll_touch_move(130, 150, ms);
        ms += 40; home_scroll_touch_move(60, 150, ms);
        ms += 40;
        assert(home_scroll_touch_up(60, 150, ms));
        home_scroll_cancel();
        assert(g_current_view == VIEW_ACTIVITIES);

        /* Carousel with 1 activity: home_scroll does not activate, so swipe opens commands */
        g_activity_count = 1;
        g_selected_activity = 0;
        g_touch_down_x = 200; g_touch_down_y = 150;
        home_scroll_touch_down(200, 150, ms);
        ms += 20; home_scroll_touch_move(60, 150, ms);
        ms += 20;
        assert(!home_scroll_touch_up(60, 150, ms));
        handle_screen_touch_tap(60, 150);
        assert(g_current_view == VIEW_DEVICES);

        /* Unpaired VIEW_NOT_PAIRED <-> VIEW_SETTINGS */
        g_pairing_state = 0;
        memset(g_paired_hub_addr, 0, sizeof(g_paired_hub_addr));
        g_rf_link_connected = false;
        g_current_view = VIEW_NOT_PAIRED;
        g_touch_down_x = 200; g_touch_down_y = 150;
        handle_screen_touch_tap(60, 150);
        assert(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_CATEGORIES);
        if (!is_remote_paired()) {
            g_touch_down_x = 60; g_touch_down_y = 150;
            handle_screen_touch_tap(200, 150);
            assert(g_current_view == VIEW_NOT_PAIRED);
        }

        g_theme.footer_navigation = true;
        g_current_view = VIEW_NOT_PAIRED;
        assert(!ui_footer_visible());
        g_touch_down_x = 200; g_touch_down_y = 150;
        handle_screen_touch_tap(60, 150);
        assert(g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_CATEGORIES);
        g_theme.footer_navigation = false;
        g_pairing_state = saved_pairing;
        g_rf_link_connected = saved_link;
        memcpy(g_paired_hub_addr, saved_addr, sizeof(saved_addr));
        g_home_layout = HOME_LAYOUT_LIST;
        g_activity_count = saved_act_count;
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "%s", saved_active);
        g_current_view = VIEW_ACTIVITIES;
        printf("[+] Home-scroll + swipe dispatch: list opens commands, multi-card carousel pages, 1-card carousel opens commands\n");
    }

    /* 13. Screen transitions */
    {
        g_is_switching_activity = g_is_syncing_config = g_is_ota_updating = false;
        g_menu_open = g_key_hint_pending = g_link_panel_open = false;
        g_current_view = VIEW_ACTIVITIES;
        screen_place_t home = screen_place();
        g_current_view = VIEW_DEVICES;
        screen_place_t activity = screen_place();
        g_current_view = VIEW_SETTINGS; g_settings_subview = SETTINGS_VIEW_CATEGORIES;
        screen_place_t categories = screen_place();
        g_settings_subview = SETTINGS_VIEW_DISPLAY;
        screen_place_t display = screen_place();
        g_settings_subview = SETTINGS_VIEW_REBOOT;
        screen_place_t reboot = screen_place();
        g_current_view = VIEW_DEVICE_BROWSER; g_browse_dev = -1;
        screen_place_t devices = screen_place();
        g_browse_dev = 0;
        screen_place_t device = screen_place();
        assert(transition_between(home, activity) == TRANSITION_PUSH);
        assert(transition_between(activity, home) == TRANSITION_POP);
        assert(transition_between(categories, display) == TRANSITION_PUSH);
        assert(transition_between(reboot, display) == TRANSITION_POP);
        assert(transition_between(devices, device) == TRANSITION_PUSH);
        assert(transition_between(home, categories) == TRANSITION_FADE);
        assert(transition_between(activity, devices) == TRANSITION_FADE);
        assert(transition_between(home, home) == TRANSITION_NONE);
        g_link_panel_open = true;
        assert(transition_between(home, screen_place()) == TRANSITION_NONE);
        g_link_panel_open = false;

        /* A slide halfway: the page underneath travels one third as far as the new page;
           the status bar is the new screen's */
        static uint16_t from[FB_WIDTH * FB_HEIGHT], to[FB_WIDTH * FB_HEIGHT], out[FB_WIDTH * FB_HEIGHT];
        for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) { from[i] = (uint16_t)(i % FB_WIDTH); to[i] = (uint16_t)(0x8000 | (i % FB_WIDTH)); }
        transition_compose(TRANSITION_PUSH, from, to, out, 128);
        assert(out[10 * FB_WIDTH + 5] == to[10 * FB_WIDTH + 5]);
        assert(out[200 * FB_WIDTH + 0] == from[200 * FB_WIDTH + 40]);
        assert(out[200 * FB_WIDTH + 120] == to[200 * FB_WIDTH + 0]);
        transition_compose(TRANSITION_POP, from, to, out, 128);
        assert(out[200 * FB_WIDTH + 0] == to[200 * FB_WIDTH + 40]);
        assert(out[200 * FB_WIDTH + 120] == from[200 * FB_WIDTH + 0]);
        for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) { from[i] = 0x0000; to[i] = 0xFFFF; }
        transition_compose(TRANSITION_FADE, from, to, out, 256);
        assert(out[200 * FB_WIDTH] == 0xFFFF);
        transition_compose(TRANSITION_FADE, from, to, out, 0);
        assert(out[200 * FB_WIDTH] == 0x0000);
        transition_compose(TRANSITION_FADE, from, to, out, 128);
        assert(out[200 * FB_WIDTH] == ((15 << 11) | (31 << 5) | 15));
        printf("[+] Transitions: slides deeper and back, crossfades across\n");
    }

    /* 14. Going back without Back rows */
    {
        /* Back goes up one level; Settings pages have no Back rows */
        g_pairing_state = 2; /* paired: the categories go back to home, not the pairing prompt */
        g_current_view = VIEW_SETTINGS; g_settings_subview = SETTINGS_VIEW_DISPLAY;
        assert(get_settings_sub_count() == SETTINGS_DISPLAY_COUNT);
        int old_size = g_font_size;
        execute_settings_action(SETTINGS_DISPLAY_FONT);
        assert(g_font_size == (old_size + 1) % 3);
        execute_settings_action(SETTINGS_DISPLAY_FONT);
        execute_settings_action(SETTINGS_DISPLAY_FONT);
        assert(g_font_size == old_size);
        /* Row Height is row 5 of Activities: each tap makes list rows and screen buttons taller, then back */
        g_settings_subview = SETTINGS_VIEW_ACTIVITIES;
        assert(get_settings_sub_count() == 6);
        {
            int list_h = ui_list_row_h(), btn_h = ui_screen_btn_row_h();
            assert(g_row_size == ROW_SIZE_NORMAL);
            execute_settings_action(5);
            assert(g_row_size == ROW_SIZE_LARGE && ui_list_row_h() == list_h + 8 && ui_screen_btn_row_h() == btn_h + 8);
            execute_settings_action(5);
            assert(g_row_size == ROW_SIZE_XLARGE && ui_list_row_h() == list_h + 16 && ui_screen_btn_row_h() == btn_h + 16);
            assert(ui_list_page_size() >= 3);
            execute_settings_action(5);
            assert(g_row_size == ROW_SIZE_NORMAL && ui_list_row_h() == list_h);
        }
        /* Clean Wake now lives with the other wake controls. */
        g_settings_subview = SETTINGS_VIEW_POWER;
        assert(!g_clean_wake);
        execute_settings_action(SETTINGS_POWER_CLEAN_WAKE);
        assert(g_clean_wake);
        execute_settings_action(SETTINGS_POWER_CLEAN_WAKE);
        assert(!g_clean_wake);
        /* Snap to rows: off by default, a tap toggles and saves it */
        g_settings_subview = SETTINGS_VIEW_DISPLAY;
        assert(!g_snap_rows);
        execute_settings_action(SETTINGS_DISPLAY_SNAP_ROWS);
        assert(g_snap_rows);
        execute_settings_action(SETTINGS_DISPLAY_SNAP_ROWS);
        assert(!g_snap_rows);
        /* The theme schedule is the one editor for the shared night hours. */
        execute_settings_action(SETTINGS_DISPLAY_THEME);
        assert(g_settings_subview == SETTINGS_VIEW_THEME_SCHEDULE);
        g_night_start_hour = 23; g_night_end_hour = 8;
        execute_settings_action(SETTINGS_NIGHT_START);
        assert(g_night_start_hour == 0 && g_night_end_hour == 8);
        execute_settings_action(SETTINGS_NIGHT_END);
        assert(g_night_start_hour == 0 && g_night_end_hour == 9);
        g_night_end_hour = 23;
        execute_settings_action(SETTINGS_NIGHT_END);
        assert(g_night_end_hour == 0);
        g_night_start_hour = 21; g_night_end_hour = 8;
        assert(ui_go_back() && g_settings_subview == SETTINGS_VIEW_DISPLAY && g_selected_sub_item == SETTINGS_DISPLAY_THEME);
        assert(ui_go_back() && g_settings_subview == SETTINGS_VIEW_CATEGORIES && g_selected_category == 1);
        assert(ui_go_back() && g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1);
        g_current_view = VIEW_ACTIVITIES;
        assert(!ui_go_back());
        g_current_view = VIEW_DEVICES;
        assert(ui_go_back() && g_current_view == VIEW_ACTIVITIES);
        g_rf_device_count = 1;
        snprintf(g_rf_devices[0].name, sizeof(g_rf_devices[0].name), "Marantz");
        g_rf_dev_cmd_count = 2;
        g_rf_dev_cmds[0].dev_idx = g_rf_dev_cmds[1].dev_idx = 0;
        open_device_browser();
        device_browser_activate(0);
        assert(g_browse_dev == 0 && g_browse_sel == 0 && browser_item_count() == 2 && browser_cmd(0) == &g_rf_dev_cmds[0]);
        assert(ui_go_back() && g_browse_dev == -1);
        device_browser_activate(0);
        tap(21, UI_CONTENT_Y + 14);
        assert(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == -1);
        g_current_view = VIEW_SETTINGS;
        g_settings_subview = SETTINGS_VIEW_DISPLAY;
        tap(90, UI_CONTENT_Y + 14);
        assert(g_settings_subview == SETTINGS_VIEW_CATEGORIES && g_selected_category == 1);
        open_device_browser();
        printf("[+] Back: one level up by swipe, heading or key, no Back rows\n");
    }

    /* 15. Free-scrolling lists and device rows on the running activity's card */
    {
        uint64_t ms = 2000000;
        #define SETTLE() do { for (int f = 0; f < 60 && list_scroll_settling(); f++) { ms += 28; list_scroll_tick(ms); } } while (0)
        /* as many devices as the remote can hold (g_rf_devices has MAX_RF_DEVICES entries) */
        g_rf_device_count = MAX_RF_DEVICES;
        g_rf_dev_cmd_count = 0;
        for (int i = 0; i < MAX_RF_DEVICES; i++) snprintf(g_rf_devices[i].name, sizeof(g_rf_devices[i].name), "Device %d", i + 1);
        open_device_browser();
        list_geom_t g;
        assert(list_geometry(&g) && g.rows == 7 && g.count == MAX_RF_DEVICES && list_scroll_offset() == 0);
        int max = (MAX_RF_DEVICES - 7) * LIST_ROW_PITCH;
        assert(g.row_pitch == LIST_ROW_PITCH && g.total_h - g.view_h == max);

        /* A slow drag moves the list with the finger and comes to rest with a row at the top */
        list_scroll_touch_down(120, 250, ms);
        for (int y = 240; y >= 150; y -= 10) { ms += 100; list_scroll_touch_move(120, y, ms); }
        assert(list_scroll_offset() == 100 && list_scroll_active());
        ms += 100;
        assert(list_scroll_touch_up(120, 150, ms));
        SETTLE();
        int at = list_scroll_offset();
        assert(!list_scroll_active() && at > 0 && at < max && at % LIST_ROW_PITCH == 0);
        assert(list_row_at(UI_CONTENT_Y + 5) == at / LIST_ROW_PITCH && list_row_at(10) == -1);

        /* A tap opens the row under the finger, wherever the list is scrolled */
        tap(120, UI_CONTENT_Y + LIST_ROW_PITCH + 5);
        assert(g_browse_dev == at / LIST_ROW_PITCH + 1);
        assert(ui_go_back() && g_browse_dev == -1 && g_browse_sel == at / LIST_ROW_PITCH + 1);

        /* A fling carries on past several pages and stops at the last row */
        list_scroll_touch_down(120, 250, ms);
        ms += 10; list_scroll_touch_move(120, 205, ms);
        ms += 10; list_scroll_touch_move(120, 160, ms);
        ms += 10;
        assert(list_scroll_touch_up(120, 160, ms));
        SETTLE();
        assert(list_scroll_offset() == max);

        /* Past the last row the list moves a third as far, then returns */
        list_scroll_touch_down(120, 250, ms);
        ms += 40; list_scroll_touch_move(120, 160, ms);
        assert(list_scroll_offset() == max + 30);
        ms += 40;
        list_scroll_touch_up(120, 160, ms);
        SETTLE();
        assert(list_scroll_offset() == max);

        /* A touch during a fling stops it; its release is not a tap */
        list_scroll_touch_down(120, 100, ms);
        ms += 10; list_scroll_touch_move(120, 140, ms);
        ms += 10; list_scroll_touch_move(120, 180, ms);
        ms += 10; list_scroll_touch_up(120, 180, ms);
        ms += 100; list_scroll_tick(ms);
        assert(list_scroll_settling());
        list_scroll_touch_down(120, 150, ms);
        assert(!list_scroll_settling());
        assert(list_scroll_touch_up(120, 150, ms + 50));
        SETTLE();
        assert(list_scroll_offset() % LIST_ROW_PITCH == 0);

        /* Keys scroll the selection into view: a wrap from the last row jumps, a step slides */
        g_browse_sel = MAX_RF_DEVICES - 2;
        device_browser_move(1);
        list_scroll_reveal(ms);
        SETTLE();
        assert(g_browse_sel == MAX_RF_DEVICES - 1 && list_scroll_offset() == max);
        device_browser_move(1);
        list_scroll_reveal(ms);
        assert(g_browse_sel == 0 && list_scroll_offset() == 0 && !list_scroll_settling());
        for (int i = 0; i < 7; i++) { device_browser_move(1); list_scroll_reveal(ms); }
        assert(g_browse_sel == 7 && list_scroll_settling());
        SETTLE();
        assert(list_scroll_offset() == LIST_ROW_PITCH);

        /* A list that fits doesn't scroll */
        g_rf_device_count = 3;
        open_device_browser();
        list_scroll_touch_down(120, 250, ms);
        ms += 40; list_scroll_touch_move(120, 100, ms);
        assert(!list_scroll_active() && !list_scroll_touch_up(120, 100, ms));
        #undef SETTLE

        /* The running activity's card: a device row opens that device, Back returns to the card */
        g_rf_activity_count = 1;
        snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "40001");
        g_rf_activities[0].dev_count = 2;
        g_rf_activities[0].devs[0] = 2;
        g_rf_activities[0].devs[1] = 1;
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "40001");
        g_current_view = VIEW_DEVICES;
        assert(get_active_dev_cmd_count() == 0);
        int ry = FB_HEIGHT - 8 - 2 * 40;
        assert(activity_card_device_at(&g_rf_activities[0], FB_HEIGHT, ry - 1) == -1);
        assert(activity_card_device_at(&g_rf_activities[0], FB_HEIGHT, ry) == 2);
        assert(activity_card_device_at(&g_rf_activities[0], FB_HEIGHT, ry + 39) == 2);
        assert(activity_card_device_at(&g_rf_activities[0], FB_HEIGHT, ry + 40) == 1);
        assert(activity_card_device_at(&g_rf_activities[0], FB_HEIGHT, ry + 80) == -1);
        tap(120, ry + 40 + 5);
        assert(g_current_view == VIEW_DEVICE_BROWSER && g_browse_dev == 1);
        assert(ui_go_back() && g_current_view == VIEW_DEVICES && g_browse_dev == -1);

        /* The home hit tests the Web UI's screen preview shares with the tap handler */
        g_current_view = VIEW_ACTIVITIES;
        g_home_layout = HOME_LAYOUT_LIST;
        g_selected_activity = 5; /* the second page */
        assert(home_activity_at(120, UI_CONTENT_Y + 2 * (ACT_CARD_H + ACT_CARD_GAP) + 5) == 7);
        assert(home_activity_at(120, 10) == -1);
        g_home_layout = HOME_LAYOUT_GRID;
        g_selected_activity = 0;
        assert(home_activity_at(200, UI_CONTENT_Y + ACT_TILE_H + ACT_CARD_GAP + 5) == 3);
        g_home_layout = HOME_LAYOUT_CAROUSEL;
        snprintf(g_activities[0].id, sizeof(g_activities[0].id), "40001");
        g_selected_activity = 0;
        int cry = UI_CONTENT_Y + HOME_PAGE_PITCH - 8 - 2 * 40;
        assert(home_card_device_at(cry + 5) == 2 && home_card_device_at(cry - 5) == -1);
        assert(home_activity_at(120, cry - 5) == 0);
        g_selected_activity = 1; /* not the running activity: its card has no device taps */
        assert(home_card_device_at(cry + 5) == -1);
        g_home_layout = HOME_LAYOUT_LIST;
        printf("[+] Lists: drag, fling, edge resistance, catch, key reveal; card device rows open the device\n");
    }

    /* 15. Physical Button Navigation */
    {
        printf("[-] Testing physical button navigation...\n");
        g_touch_enabled = true;
        g_physical_nav_enabled = false;
        g_current_view = VIEW_ACTIVITIES;
        g_selected_activity = 0;

        /* When physical nav disabled and touch enabled, navigation keys are ignored in VIEW_ACTIVITIES */
        handle_navigation_key(74, 1); /* RockerDown */
        assert(g_selected_activity == 0);

        /* Enable physical navigation */
        g_physical_nav_enabled = true;
        g_home_layout = HOME_LAYOUT_CAROUSEL;
        assert(home_layout() == HOME_LAYOUT_LIST); /* Forces list layout */

        /* Header has no nav badge when touch is enabled, even with physical nav on */
        header_layout_t hl;
        header_layout(&hl);
        assert(hl.nav_x == -1);

        /* RockerDown moves selected activity down */
        handle_navigation_key(74, 1); /* RockerDown */
        assert(g_selected_activity == 1);

        /* RockerUp moves selected activity up */
        handle_navigation_key(78, 1); /* RockerUp */
        assert(g_selected_activity == 0);

        /* Ha4 (code=203) Next tab cycles to VIEW_DEVICES */
        handle_navigation_key(203, 1);
        assert(g_current_view == VIEW_DEVICES);

        /* Ha2 (code=149) Prev tab cycles back to VIEW_ACTIVITIES */
        handle_navigation_key(149, 1);
        assert(g_current_view == VIEW_ACTIVITIES);

        /* Open device browser and test Ha3 (code=202) Back */
        open_device_browser();
        assert(g_current_view == VIEW_DEVICE_BROWSER);
        handle_navigation_key(202, 1); /* Ha3 Back: Next tab's pages backwards, the number pad first */
        assert(g_current_view == VIEW_NUMPAD);
        handle_navigation_key(202, 1); /* then the activity's commands */
        assert(g_current_view == VIEW_DEVICES);
        handle_navigation_key(202, 1); /* Ha3 Back again to home */
        assert(g_current_view == VIEW_ACTIVITIES);

        /* Reset state */
        g_physical_nav_enabled = false;
        g_home_layout = HOME_LAYOUT_LIST;
        printf("[+] Physical button navigation verified!\n");
    }

    {
        /* Deep standby: on battery "at once" suspends 2 s after the blank (as stock); powered
         * (cradle, USB, charging) it never suspends, so the Hub can wake, control and update it */
        int saved_ds = g_deep_standby_min;
        remote_battery_info_t saved_bi = g_battery_info;
        g_is_syncing_config = false;
        g_is_ota_updating = false;
        g_suspend_hold_until_ms = 0;
        g_deep_standby_min = -1;
        strcpy(g_battery_info.powersource, "battery");
        g_battery_info.charging = 0;
        assert(!remote_should_suspend(1, 100000));            /* key release and its ACK first */
        assert(remote_should_suspend(2, 100000));             /* then at once */
        strcpy(g_battery_info.powersource, "cradle");
        assert(!remote_should_suspend(3600, 100000));         /* docked: never */
        strcpy(g_battery_info.powersource, "usb");
        assert(!remote_should_suspend(3600, 100000));         /* on USB: never */
        strcpy(g_battery_info.powersource, "battery");
        g_battery_info.charging = 1;
        assert(!remote_should_suspend(3600, 100000));         /* charging: never */
        g_battery_info.charging = 0;
        g_is_syncing_config = true;
        assert(!remote_should_suspend(3600, 100000));         /* a config sync finishes first */
        g_is_syncing_config = false;
        g_is_ota_updating = true;
        assert(!remote_should_suspend(3600, 100000));         /* an RF update finishes first */
        g_is_ota_updating = false;
        g_suspend_hold_until_ms = 108000;                    /* an alarm wake: report first */
        assert(!remote_should_suspend(3600, 100000));
        remote_power_report_sent();                           /* the report went out */
        assert(g_suspend_hold_until_ms <= get_monotonic_ms() + 800);
        g_suspend_hold_until_ms = 0;
        g_deep_standby_min = 0;
        assert(!remote_should_suspend(86400, 100000));        /* never */
        g_deep_standby_min = 15;
        assert(!remote_should_suspend(899, 100000) && remote_should_suspend(900, 100000));
        g_deep_standby_min = saved_ds;
        g_battery_info = saved_bi;
        printf("[+] Deep standby: at once on battery after 2 s, never when docked, on USB or charging, not during sync, update or an alarm hold\n");
    }

    {
        /* Suspend to RAM: CLOCK_MONOTONIC stops, so the time suspended comes from the wall clock
         * (remote_suspend_gap_ms) and get_boot_ms() counts it */
        assert(remote_suspend_gap_ms(1000, 1000, 3601000, 1500) == 3599500); /* 1 h asleep */
        assert(remote_suspend_gap_ms(5000, 1000, 4000, 1500) == 0);          /* wall clock set back */
        assert(remote_suspend_gap_ms(1000, 1000, 1400, 1500) == 0);          /* no suspend */
        assert(remote_suspend_gap_ms(1000, 1000, 1000 + 15ULL * 24 * 3600 * 1000, 1500) == 0); /* a jump */
        uint64_t saved_susp = g_suspended_ms;
        uint64_t b0 = get_boot_ms();
        g_suspended_ms += 3600000;
        assert(get_boot_ms() - b0 >= 3600000 && get_boot_ms() - b0 < 3601000);

        /* The battery across a suspend (mocked PMIC files: volts in vbat, power source) */
        bool saved_screen = g_screen_on;
        uint64_t saved_blank = s_last_blank_time_ms;
        FILE *f;
#define SET_SYSFS(path, val) do { f = fopen(path, "w"); assert(f); fputs(val, f); fclose(f); } while (0)
#define PMIC "/sys/bus/i2c/devices/1-0048/tps6507x-juniper/"
        /* the mock keeps these files between runs and test_mock_hardware reads them first:
         * saved here and written back at the end */
        static const char *const pmic_files[3] = { PMIC "vbat", PMIC "powersource", PMIC "charger" };
        char pmic_saved[3][32];
        for (int i = 0; i < 3; i++) {
            pmic_saved[i][0] = '\0';
            f = fopen(pmic_files[i], "r");
            if (f) {
                if (!fgets(pmic_saved[i], sizeof(pmic_saved[i]), f)) pmic_saved[i][0] = '\0';
                fclose(f);
            }
        }
        SET_SYSFS(PMIC "powersource", "battery\n");
        SET_SYSFS(PMIC "charger", "0\n");
        /* rested at 3.90 V before going to sleep */
        g_screen_on = false;
        s_last_blank_time_ms = get_boot_ms() - 60000;
        SET_SYSFS(PMIC "vbat", "3.900\n");
        remote_power_resumed(0);            /* fresh samples, no rest from this one */
        read_remote_battery();
        assert(g_battery_info.percent == remote_battery_pct_of_mv(3900));
        /* the blank, then an hour suspended: the cell drained to 3.70 V. The first reading after
         * the alarm wake is rested and sets the percentage; before, the monotonic blank time was a
         * few seconds, so it counted as under load and the percentage stayed where it was */
        s_last_blank_time_ms = get_boot_ms();
        g_suspended_ms += 3600000;
        SET_SYSFS(PMIC "vbat", "3.700\n");
        g_batt_report.requested = false;
        remote_power_resumed(3600000);
        assert(g_batt_report.requested);    /* the alarm wake reports before it sleeps again */
        read_remote_battery();
        assert(g_battery_info.percent == remote_battery_pct_of_mv(3700));
        assert(remote_battery_report_due(&g_batt_report, get_boot_ms(), g_battery_info.percent, false, false));
        assert(!remote_battery_report_due(&g_batt_report, get_boot_ms(), g_battery_info.percent, false, false));
        /* a button wake after half an hour: the screen is on before the first reading, which
         * is still a rested one */
        g_screen_on = true;
        g_suspended_ms += 1800000;
        SET_SYSFS(PMIC "vbat", "3.650\n");
        remote_power_resumed(1800000);
        read_remote_battery();
        assert(g_battery_info.percent == remote_battery_pct_of_mv(3650));
        /* a short suspend (under 30 s) with the screen on: the sag of a wake is not taken for
         * the battery, the percentage falls by one point at most */
        int before = g_battery_info.percent;
        g_suspended_ms += 10000;
        SET_SYSFS(PMIC "vbat", "3.450\n");
        remote_power_resumed(10000);
        read_remote_battery();
        assert(g_battery_info.percent >= before - 1);
        for (int i = 0; i < 3; i++) {
            if (pmic_saved[i][0]) SET_SYSFS(pmic_files[i], pmic_saved[i]);
        }
#undef SET_SYSFS
#undef PMIC
        g_screen_on = saved_screen;
        s_last_blank_time_ms = saved_blank;
        g_suspended_ms = saved_susp;
        printf("[+] Suspend: the time asleep counts, a resume reads a rested battery and requests a report\n");
    }

    {
        /* A blank and a wake leave the processor frequency alone: the kernel's I2C driver resets
         * its controller on every change, which stopped two remotes dead (remote_power.c). The
         * mock keeps every cpufreq node in one file. */
        FILE *f;
        char governor[32] = "";
        bool saved_screen = g_screen_on;
        uint64_t saved_blank = s_last_blank_time_ms;
        f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "w");
        assert(f);
        fputs("performance\n", f);
        fclose(f);
        fb_set_blank(true);
        fb_set_blank(false);
        f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r");
        assert(f && fgets(governor, sizeof(governor), f));
        fclose(f);
        assert(strcmp(governor, "performance\n") == 0);
        if (!saved_screen) fb_set_blank(true);
        g_screen_on = saved_screen;
        s_last_blank_time_ms = saved_blank;
        printf("[+] A screen blank and wake do not change the processor frequency\n");
    }

    /* Custom icons over RF: the id becomes part of file names, so only [A-Za-z0-9_-] (1..19)
     * passes, and the file is copied without a shell. */
    {
        int rc = system("rm -rf /tmp/harmony_mock/data/assets /tmp/harmony_mock/data/etc /tmp/hng_m; "
                        "mkdir -p /tmp/harmony_mock/data/assets/custom /tmp/harmony_mock/data/etc");
        assert(rc == 0);
        uint8_t png[50];
        for (size_t i = 0; i < sizeof(png); i++) png[i] = (uint8_t)(i * 7 + 1);

        send_icon("42", 3, png, sizeof(png), 10);
        FILE *ic = fopen("/data/assets/custom/activity_42.png", "rb");
        assert(ic);
        uint8_t back[64];
        assert(fread(back, 1, sizeof(back), ic) == sizeof(png) && memcmp(back, png, sizeof(png)) == 0);
        fclose(ic);
        assert(file_exists("/data/assets/custom/42.png"));
        assert(!file_exists("/data/assets/custom/42.png.tmp"));
        printf("[+] Custom icon with a plain id saved (activity_42.png and 42.png)\n");

        /* Contrasting category glyphs preserve alpha, coloured art and cache reuse. */
        static const unsigned char tint_white[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,14,73,68,65,84,120,156,99,248,15,4,12,64,0,0,25,239,3,253,108,200,148,8,0,0,0,0,73,69,78,68,174,66,96,130};
        static const unsigned char tint_red[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,15,73,68,65,84,120,156,99,248,207,192,0,68,12,12,0,12,252,1,255,92,253,20,149,0,0,0,0,73,69,78,68,174,66,96,130};
        static const unsigned char tint_edge[] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,18,73,68,65,84,120,156,99,248,244,229,199,255,39,159,126,218,0,0,33,164,6,233,6,56,176,217,0,0,0,0,73,69,78,68,174,66,96,130};
        const unsigned char *tint_data[] = {tint_white, tint_red, tint_edge};
        size_t tint_sizes[] = {sizeof(tint_white), sizeof(tint_red), sizeof(tint_edge)};
        for (int n = 0; n < 3; n++) {
            char path[80]; snprintf(path, sizeof(path), "/data/assets/custom/tint-%d.png", n);
            FILE *f = fopen(path, "wb"); assert(f);
            assert(fwrite(tint_data[n], 1, tint_sizes[n], f) == tint_sizes[n]); fclose(f);
            fb_clip_reset(); fb_fill_rect(0, 0, 2, 1, 0x1234);
            int decodes, scales; fb_png_work_take(&decodes, &scales);
            assert(blit_png_file_tinted(0, 0, 2, 1, path, 0x18e3));
            assert(g_backbuffer[0] == (n == 1 ? 0xf800 : 0x18e3));
            assert(g_backbuffer[1] == (n == 2 ? 0x11cf : 0x1234));
            fb_png_work_take(&decodes, &scales); assert(decodes == 1 && scales == 1);
            assert(blit_png_file_tinted(0, 0, 2, 1, path, 0x18e3));
            fb_png_work_take(&decodes, &scales); assert(decodes == 0 && scales == 0);
        }
        printf("[+] Category tint preserves alpha and colour and reuses its cache\n");
        /* Two activities can share a keyword while their distributed files stay distinct.
           The same resolver is used by the home list, hero and switching views. */
        send_icon("43", 3, png, sizeof(png), 11);
        char one[128], two[128], fallback[128];
        resolve_activity_icon_for_id("42", 0, "watchtv", "TV one", one, sizeof(one));
        resolve_activity_icon_for_id("43", 0, "watchtv", "TV two", two, sizeof(two));
        assert(strcmp(one, "/data/assets/custom/activity_42.png") == 0);
        assert(strcmp(two, "/data/assets/custom/activity_43.png") == 0);
        resolve_activity_icon_for_id("missing", 0, "watchtv", "TV", one, sizeof(one));
        resolve_activity_icon(0, "watchtv", "TV", fallback, sizeof(fallback));
        assert(strcmp(one, fallback) == 0);
        resolve_activity_icon_for_id("../42", 0, "watchtv", "TV", one, sizeof(one));
        assert(strcmp(one, fallback) == 0);
        /* A missing per-activity file retains an explicitly chosen custom image. */
        resolve_activity_icon_for_id("missing", 0, "42", "TV", one, sizeof(one));
        assert(strcmp(one, "/data/assets/custom/activity_42.png") == 0);
        theme_load("classic");
        resolve_activity_icon_for_id("42", 0, "watchtv", "TV", one, sizeof(one));
        assert(strcmp(one, "/data/assets/custom/activity_42.png") == 0);
        printf("[+] Activity-specific icons and fallbacks survive a theme reload\n");

        /* Classic draws the stock Switch art for the console only, not for a device or an
           activity named "... Switch ..." (#809), and the name is kept rather than read as the
           keyword */
        char console[128], other[128], kw[32];
        assert(resolve_device_icon(0, NULL, "Switch", NULL, console, sizeof(console)));
        assert(strstr(console, "switch.png") || strstr(console, "9D24EB35"));
        assert(resolve_device_icon(0, NULL, "Nintendo Switch", NULL, other, sizeof(other)));
        assert(strcmp(other, console) == 0);
        assert(resolve_device_icon(0, NULL, "HDMI Switch", NULL, other, sizeof(other)));
        assert(strcmp(other, console) != 0);
        resolve_activity_icon(0, NULL, "Switch", console, sizeof(console));
        assert(strstr(console, "switch.png") || strstr(console, "9D24EB35"));
        resolve_activity_icon(0, NULL, "HDMI Switch", other, sizeof(other));
        assert(strcmp(other, console) != 0);
        map_icon_type_to_str(0, "HDMI Switch", kw, sizeof(kw));
        assert(strcmp(kw, "HDMI Switch") == 0);
        map_icon_type_to_str(0, "Nintendo Switch", kw, sizeof(kw));
        assert(strcmp(kw, "switch") == 0);
        printf("[+] Only the console gets the Switch art\n");

        FILE *bad_icon = fopen("/data/assets/custom/activity_broken.png", "wb");
        assert(bad_icon);
        fputs("not a PNG", bad_icon);
        fclose(bad_icon);
        resolve_activity_icon_for_id("broken", 0, "watchtv", "TV", one, sizeof(one));
        assert(!blit_png_file(0, 0, 40, 40, one));
        printf("[+] Malformed per-activity artwork is rejected by the image loader\n");

        const char *shell_id = ";touch /tmp/hng_m;#"; /* 19 characters, as in the advisory */
        send_icon(shell_id, strlen(shell_id) + 1, png, sizeof(png), 30);
        assert(!file_exists("/tmp/hng_m"));
        assert(g_icon_rx_file == NULL);
        printf("[+] Icon id with shell characters refused, nothing run\n");

        send_icon("../../etc/x", 12, png, sizeof(png), 40);
        assert(!file_exists("/tmp/harmony_mock/data/etc/x.png") && !file_exists("/data/etc/x.png"));
        assert(g_icon_rx_file == NULL);
        printf("[+] Icon id with a path refused, nothing written outside assets/custom\n");

        send_icon("ABCDEFGHIJKLMNOPQRST", 20, png, sizeof(png), 50); /* 20 bytes, no terminator */
        assert(g_icon_rx_file == NULL && !file_exists("/data/assets/custom/ABCDEFGHIJKLMNOPQRST.png"));
        send_icon("", 1, png, sizeof(png), 60);
        assert(g_icon_rx_file == NULL);
        printf("[+] Icon id without a terminator in the frame, or empty, refused\n");

        /* A text ID does not match activities without custom artwork. A synced numeric
           icon is picked up by the same resolver that runs on a theme change. */
        {
            int sa = g_activity_count, sr = g_rf_activity_count;
            bool paired_config = g_has_hub_config;
            activity_item_t a0 = g_activities[0];
            rf_activity_t r0 = g_rf_activities[0];
            g_has_hub_config = true;
            g_activity_count = 1;
            g_rf_activity_count = 1;
            snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "7");
            g_rf_activities[0].icon_id = 0;
            send_icon("abc", 4, png, sizeof(png), 80);
            assert(strcmp(g_activities[0].icon_path, "/data/assets/custom/abc.png") != 0);
            g_rf_activities[0].icon_id = 42420;
            send_icon("42420", 6, png, sizeof(png), 90);
            assert(strcmp(g_activities[0].icon_path, "/data/assets/custom/42420.png") == 0);
            g_activities[0] = a0;
            g_rf_activities[0] = r0;
            g_activity_count = sa;
            g_rf_activity_count = sr;
            g_has_hub_config = paired_config;
            printf("[+] Icon sync re-resolves numeric custom indices without treating text IDs as numbers\n");
        }

        static uint8_t big[RF_ICON_MAX_BYTES + 44];
        memset(big, 0x5A, sizeof(big));
        send_icon("big", 4, big, sizeof(big), 70);
        assert(g_icon_rx_file == NULL && !file_exists("/data/assets/custom/big.png"));
        assert(!file_exists("/tmp/custom_icon_rx.tmp"));
        printf("[+] Icon larger than %d bytes dropped while receiving\n", RF_ICON_MAX_BYTES);
        rc = system("rm -rf /tmp/harmony_mock/data/assets /tmp/harmony_mock/data/etc /tmp/hng_m");
        (void)rc;
    }

    /* Glass rows tint only the clipped portion of a scrolling card. */
    {
        mkdir("/data/themes", 0755);
        mkdir("/data/themes/glass", 0755);
        FILE *manifest = fopen("/data/themes/glass/theme.json", "w");
        assert(manifest);
        fputs("{\"rows\":\"glass\"}", manifest);
        fclose(manifest);
        apply_theme("glass");
        assert(g_theme.glass_rows && !g_theme.flat_rows);
        memset(g_backbuffer, 0, sizeof(g_backbuffer));
        fb_clip_rows(40, 50);
        fb_glass_card(-4, 35, 48, 30, 0xffff);
        fb_clip_reset();
        assert(g_backbuffer[39 * FB_WIDTH] == 0);
        assert(g_backbuffer[45 * FB_WIDTH] == fb_mix(0, 0xffff, 19));
        assert(g_backbuffer[45 * FB_WIDTH + 44] == 0);
        assert(g_backbuffer[50 * FB_WIDTH] == 0);
        apply_theme("classic");
        assert(!g_theme.glass_rows);
    }

    /* Original interface: the same geometry drives rendering, hit testing and scrolling.
       No RF command is needed to navigate an already active activity. */
    {
        mkdir("/data/themes", 0755);
        mkdir("/data/themes/example", 0755);
        g_theme_auto = false;
        const char *options[] = {
            "{\"navigation\":true,\"rows\":[],\"keypad\":\"unknown\"}",
            "{\"rows\":\"flat\"}",
            "{\"keypad\":\"telephone\",\"footer_center\":\"help\"}",
            "{\"navigation\":\"footer\",\"footer_center\":\"unknown\"}",
            "{\"navigation\":\"footer\",\"rows\":\"flat\",\"keypad\":\"telephone\",\"footer_center\":\"help\"}"
        };
        for (int i = 0; i < 5; ++i) {
            apply_theme("classic");
            FILE *manifest = fopen("/data/themes/example/theme.json", "w");
            assert(manifest);
            fputs(options[i], manifest);
            fclose(manifest);
            apply_theme("example");
            assert(g_theme.footer_help == (i == 4));
            assert(g_theme.flat_rows == (i == 1 || i == 4));
            assert(g_theme.telephone_keypad == (i == 2 || i == 4));
            assert(g_theme.footer_navigation == (i >= 3));
            assert((numpad_key_at(40, 270) == -1) == g_theme.telephone_keypad);
            if (i == 1) {
                for (int size = 0; size <= RF_FONT_XLARGE; size++) {
                    theme_apply_font_size(size);
                    int h = ui_list_row_h();
                    memset(g_backbuffer, 0, sizeof(g_backbuffer));
                    stock_label(10, 60, 100, h, "Very long device name", RGB_WHITE);
                    for (int y = 40; y < 60 + h + 20; y++) {
                        if (y >= 60 && y < 60 + h - 1) continue;
                        for (int x = 0; x < FB_WIDTH; x++) assert(!g_backbuffer[y * FB_WIDTH + x]);
                    }
                }
                theme_apply_font_size(g_font_size);
            }
            if (i >= 3) assert(numpad_key_at(120, STOCK_FOOTER_Y) == -1);
        }
        mkdir("/data/themes/scheduled", 0755);
        FILE *scheduled = fopen("/data/themes/scheduled/theme.json", "w");
        assert(scheduled);
        fputs("{\"layout\":\"carousel\",\"grid_style\":\"textured\"}", scheduled);
        fclose(scheduled);
        snprintf(g_theme_day, sizeof(g_theme_day), "scheduled");
        snprintf(g_theme_night, sizeof(g_theme_night), "scheduled");
        g_screen_on = g_theme_auto = true;
        theme_schedule_tick(time(NULL));
        assert(!strcmp(g_theme.name, "scheduled") && !g_theme.flat_rows);
        assert(g_theme.layout == THEME_LAYOUT_LIST);
        assert(g_theme.footer_navigation && g_theme.telephone_keypad);
        assert(g_theme.footer_help);
        assert(g_theme.textured_grid); /* the scheduled theme's tiles, with the manual footer */
        g_theme_auto = false;
        apply_theme("scheduled");
        assert(!g_theme.footer_navigation && !g_theme.telephone_keypad);
        apply_theme("example");
        g_screen_on=true;g_touch_enabled=true;g_cap_buttons_enabled=true;
        g_pairing_state=2;g_initial_sync_received=true;g_rf_link_connected=true;
        g_is_switching_activity=g_is_syncing_config=g_is_ota_updating=false;
        g_menu_open=g_key_hint_pending=g_link_panel_open=false;
        g_confirm_pending_idx=-1;g_notice_until_ms=0;
        g_activity_count=7;g_selected_activity=0;
        for(int i=0;i<7;i++) {
            snprintf(g_activities[i].id,sizeof(g_activities[i].id),"%d",100+i);
            snprintf(g_activities[i].name,sizeof(g_activities[i].name),"Activity %d",i);
        }
        snprintf(g_active_activity_id,sizeof(g_active_activity_id),"101");
        g_current_view=VIEW_ACTIVITIES;list_scroll_to(0);
        assert(!gestures_available() && !gestures_open());
        assert(gestures_touch_down(120, 306));
        assert(gestures_touch_move(120, 160));
        assert(gestures_touch_up(120, 306) && !ui_help_active());
        gestures_touch_woke();
        assert(gestures_touch_down(120, 306));
        assert(gestures_touch_up(120, 306) && !ui_help_active());
        assert(gestures_touch_down(120, 306));
        strcpy(g_active_activity_id, "102");
        assert(gestures_touch_up(120, 306) && !ui_help_active());
        strcpy(g_active_activity_id, "-1");
        assert(gestures_touch_down(120, 306));
        assert(gestures_touch_up(120, 306) && !ui_help_active());
        strcpy(g_active_activity_id, "101");
        assert(gestures_touch_down(120, 306));
        assert(gestures_touch_up(120, 306) && ui_help_active());
        ui_help_close();
        g_current_view = VIEW_ACTIVITIES;
        g_theme.footer_help = false;
        assert(gestures_available());
        printf("[+] Footer Help tap, swipe cancellation, wake and activity guards passed\n");
        assert(home_layout()==HOME_LAYOUT_LIST);
        g_rf_link_connected = false;
        render_header();
        header_layout_t header;
        header_layout(&header);
        assert(header.link.state == LINK_NO_HUB);
        uint16_t lost_ink = (RGB_HEADER & 0x07e0) < 0x0400 ? fb_mix(RGB_RED, RGB_WHITE, 9) : RGB_RED;
        bool saw_lost = false;
        for (int y = 3; y < 16 && !saw_lost; y++) {
            for (int x = header.link_x; x < header.link_x + header.link_w; x++) {
                if (g_backbuffer[y * FB_WIDTH + x] == lost_ink) { saw_lost = true; break; }
            }
        }
        assert(saw_lost);
        link_reset();
        g_rf_link_connected = true;
        uint64_t link_now = get_monotonic_ms();
        for (int q = 0; q < 8; q++) {
            link_note_query((uint8_t)q, link_now - 2000 - (uint64_t)q * 800);
        }
        render_header();
        header_layout(&header);
        assert(header.link.state == LINK_HUB_SILENT);
        bool saw_silent = false;
        for (int y = 3; y < 16 && !saw_silent; y++) {
            for (int x = header.link_x; x < header.link_x + header.link_w; x++) {
                if (g_backbuffer[y * FB_WIDTH + x] == RGB_YELLOW) { saw_silent = true; break; }
            }
        }
        assert(saw_silent);
        link_reset();
        bool physical = g_physical_nav_enabled;
        g_physical_nav_enabled = true;
        render_activities_screen();
        assert(g_backbuffer[42 * FB_WIDTH] == RGB_WHITE);
        handle_navigation_key(74, 1);
        render_activities_screen();
        assert(g_selected_activity == 1 && g_backbuffer[114 * FB_WIDTH] == RGB_WHITE);
        g_physical_nav_enabled = physical;
        g_selected_activity = 0;
        assert(home_activity_at(60,38)==0);
        assert(home_activity_at(60,109)==0);
        assert(home_activity_at(60,110)==1);
        assert(home_activity_at(60,291)==3);
        assert(home_activity_at(60,292)==-1);
        g_confirm_key_count = 0;
        g_confirm_pending_rf_code = 0;
        tap(120,146);
        assert(g_current_view == VIEW_DEVICES && !g_is_switching_activity);
        stock_go_home();
        g_touch_down_x = 61; g_touch_down_y = 146;
        handle_screen_touch_tap(54,146); /* finger drift onto the power tile */
        assert(g_current_view == VIEW_DEVICES && !g_is_switching_activity);
        stock_go_home();
        list_scroll_to(53);
        tap(35,93);
        assert(g_is_switching_activity && !strcmp(g_switching_target_id,"-1"));
        g_is_switching_activity = false;
        stock_go_home();
        {   /* The footer Grid has no power icon: a tap where the List's would be opens the running tile */
            int saved_layout = g_home_layout;
            char saved_active[sizeof(g_active_activity_id)];
            strcpy(saved_active, g_active_activity_id);
            g_home_layout = HOME_LAYOUT_GRID;
            strcpy(g_active_activity_id, g_activities[0].id);
            stock_go_home();
            assert(home_activity_at(35,70) == 0);
            tap(35,70);
            assert(!g_is_switching_activity && g_current_view == VIEW_DEVICES && !g_confirm_pending_rf_code);
            g_home_layout = saved_layout;
            strcpy(g_active_activity_id, saved_active);
            stock_go_home();
        }
        g_confirm_key_count = 1;
        g_confirm_keys[0].code = 0x01EC;
        g_confirm_keys[0].off = false;
        strcpy(g_confirm_keys[0].ctx, "101");
        tap(35,146);
        assert(!g_is_switching_activity && g_confirm_pending_rf_code == CONFIRM_TILE_OFF);
        const int row_pixel = (UI_CONTENT_Y + STOCK_ROW_PITCH + 5) * FB_WIDTH + 220;
        uint16_t saved_accent = g_theme.pal.accent;
        g_theme.pal.accent = 0xf81f;
        render_frame();
        assert(g_backbuffer[row_pixel] == g_theme.pal.warning_bg);
        assert(g_backbuffer[137 * FB_WIDTH + 35] == g_theme.pal.accent);
        g_theme.pal.accent = saved_accent;
        handle_navigation_key(158, 1);
        render_frame();
        assert(!g_is_switching_activity && !g_confirm_pending_rf_code);
        assert(g_backbuffer[row_pixel] != g_theme.pal.warning_bg);
        tap(35,146);
        g_confirm_pending_rf_deadline_ms = get_monotonic_ms();
        render_frame();
        assert(g_backbuffer[row_pixel] != g_theme.pal.warning_bg);
        tap(35,146);
        assert(!g_is_switching_activity && power_tile_pending(get_monotonic_ms()));
        tap(35,146);
        assert(g_is_switching_activity && !strcmp(g_switching_target_id,"-1"));
        g_is_switching_activity = false;
        stock_go_home();
        g_physical_nav_enabled = true;
        int saved_trigger_count = g_act_trigger_count;
        activity_trigger_btn_t saved_trigger = g_act_triggers[0];
        g_act_trigger_count = 1;
        g_act_triggers[0].atype = 1;
        g_act_triggers[0].rf_key_code = 0x01ec;
        strcpy(g_act_triggers[0].target_act_id, "100");
        tap(35,146);
        assert(g_confirm_pending_rf_code < 0);
        handle_navigation_key(148,1);
        assert(g_is_switching_activity && !strcmp(g_switching_target_id,"-1"));
        g_is_switching_activity = false;
        stock_go_home();
        tap(35,146);
        assert(g_confirm_pending_rf_code < 0);
        strcpy(g_active_activity_id,"100");
        handle_navigation_key(148,1);
        assert(!g_is_switching_activity && !g_confirm_pending_rf_code);
        strcpy(g_active_activity_id,"101");
        g_act_triggers[0] = saved_trigger;
        g_act_trigger_count = saved_trigger_count;
        g_physical_nav_enabled = physical;
        g_confirm_key_count = 0;
        stock_go_home();
        tap(35,74);
        assert(g_is_switching_activity && !strcmp(g_switching_target_id,"100"));
        g_is_switching_activity = false;
        stock_go_home();
        printf("[+] Original active power, label, drift, scroll offset, confirmation and idle icon passed\n");
        list_scroll_to(53);assert(home_activity_at(60,60)==1);
        list_scroll_touch_down(80,210,1000);
        assert(list_scroll_touch_move(80,150,1040));
        assert(list_scroll_touch_up(80,130,1060));
        assert(list_scroll_active());
        list_scroll_tick(3000);
        assert(list_scroll_offset()>53);
        assert(!home_scroll_active());
        list_scroll_to(53);ui_menu_open();list_scroll_to(40);ui_menu_close();
        assert(list_scroll_offset()==53);
        stock_go_home();assert(list_scroll_offset()==0);
        /* Footer navigation keeps the chosen layout: grid rows scroll continuously above the
           footer, and the carousel pages sideways with its card and dots above it */
        g_home_layout = HOME_LAYOUT_GRID;
        assert(home_layout() == HOME_LAYOUT_GRID && home_scrolls_continuously());
        list_scroll_to(0);
        assert(home_activity_at(20, UI_CONTENT_Y) == 0);
        assert(home_activity_at(200, UI_CONTENT_Y + 5) == 1);
        assert(home_activity_at(200, UI_CONTENT_Y + ACT_FOOTER_GRID_PITCH + 5) == 3);
        assert(home_activity_at(60, STOCK_FOOTER_Y - 1) == 4);
        assert(home_activity_at(60, STOCK_FOOTER_Y) == -1);
        assert(home_activity_at(2, UI_CONTENT_Y + 5) == -1);
        /* Three whole rows fill the space: the third ends exactly at the footer */
        memset(g_backbuffer, 0, sizeof(g_backbuffer));
        render_activities_screen();
        bool third_row_bottom = false;
        for (int x = 6; x < 118 && !third_row_bottom; x++)
            third_row_bottom = g_backbuffer[(STOCK_FOOTER_Y - 1) * FB_WIDTH + x] != 0;
        assert(third_row_bottom);
        int grid_max = 4 * ACT_FOOTER_GRID_PITCH - ACT_CARD_GAP - (STOCK_FOOTER_Y - UI_CONTENT_Y);
        assert(grid_max % ACT_FOOTER_GRID_PITCH == 0); /* the end of the list is whole rows too */
        list_scroll_to(1000);
        assert(list_scroll_offset() == grid_max);
        assert(home_activity_at(60, 250) == 6 && home_activity_at(200, 250) == -1);
        memset(g_backbuffer, 0, sizeof(g_backbuffer));
        render_activities_screen();
        for (int y = STOCK_FOOTER_Y; y < FB_HEIGHT; y++)
            for (int x = 0; x < FB_WIDTH; x++) assert(!g_backbuffer[y * FB_WIDTH + x]);
        bool drew_tile = false;
        for (int x = 6; x < 118 && !drew_tile; x++) drew_tile = g_backbuffer[(STOCK_FOOTER_Y - 40) * FB_WIDTH + x] != 0;
        assert(drew_tile);
        assert(grid_max == ACT_FOOTER_GRID_PITCH); /* 7 activities: one row below the first screen */
        list_scroll_to(0);
        g_selected_activity = 5;
        g_touch_enabled = false;
        handle_navigation_key(74, 1);
        list_scroll_tick(get_monotonic_ms() + 1000);
        assert(g_selected_activity == 6 && list_scroll_offset() == grid_max);
        g_touch_enabled = true;
        g_selected_activity = 5;
        list_scroll_to(0);
        list_geom_t opened;
        assert(list_geometry(&opened) && opened.key == 202);
        list_scroll_set_drag(0); /* opens afresh on the selection: row 2, shown whole */
        assert(list_scroll_offset() == 0 &&
               2 * ACT_FOOTER_GRID_PITCH + ACT_FOOTER_TILE_H <= STOCK_FOOTER_Y - UI_CONTENT_Y);
        g_selected_activity = 6;
        list_scroll_set_drag(0); /* row 3 opens on the screen holding it: whole rows */
        assert(list_scroll_offset() == grid_max);
        g_selected_activity = 0;
        list_scroll_to(50); ui_menu_open(); list_scroll_to(40); ui_menu_close();
        assert(list_scroll_offset() == 50);
        /* A slow drag comes to rest where it was let go, unless Snap to rows is on, when it
           comes to rest on the nearest row */
        for (int snap = 0; snap < 2; snap++) {
            g_snap_rows = snap;
            for (int drag = 40; drag <= 50; drag += 10) {
                list_scroll_to(0);
                uint64_t t = 20000 + (uint64_t)(snap * 100 + drag) * 1000;
                list_scroll_touch_down(120, 200, t);
                list_scroll_touch_move(120, 200 - drag, t + 100);
                list_scroll_touch_up(120, 200 - drag, t + 400);
                list_scroll_tick(t + 5000);
                int expect = !snap ? drag : (drag < ACT_FOOTER_GRID_PITCH / 2 ? 0 : ACT_FOOTER_GRID_PITCH);
                assert(list_scroll_offset() == expect);
            }
        }
        g_snap_rows = false;
        /* The footer list keeps upstream's free scrolling even with Snap to rows on */
        g_home_layout = HOME_LAYOUT_LIST;
        g_snap_rows = true;
        list_scroll_to(0);
        list_scroll_touch_down(120, 200, 40000);
        list_scroll_touch_move(120, 160, 40100);
        list_scroll_touch_up(120, 160, 40400);
        list_scroll_tick(45000);
        assert(list_scroll_offset() == 40);
        g_snap_rows = false;
        g_home_layout = HOME_LAYOUT_GRID;
        /* A theme's footer_opacity shows the wallpaper through the footer, never the tiles */
        g_theme.footer_opacity = 50;
        g_has_wallpaper = true;
        for (int i = 0; i < FB_WIDTH * FB_HEIGHT; i++) g_bg_wallpaper[i] = 0x001f; /* blue */
        uint16_t footer_c = g_theme.pal.header;
        list_scroll_to(40); /* a row passes under the footer */
        render_frame();
        uint16_t got = g_backbuffer[(STOCK_FOOTER_Y + 2) * FB_WIDTH + 60];
        int a = 50 * 256 / 100;
        uint16_t want = (uint16_t)((((((footer_c >> 11) & 31) * a) >> 8) << 11) |
                                   (((((footer_c >> 5) & 63) * a) >> 8) << 5) |
                                   (((footer_c & 31) * a + 31 * (256 - a)) >> 8));
        assert(got == want);
        g_theme.footer_opacity = 100;
        render_frame();
        assert(g_backbuffer[(STOCK_FOOTER_Y + 2) * FB_WIDTH + 60] == footer_c);
        g_has_wallpaper = false;
        list_scroll_to(0);
        g_home_layout = HOME_LAYOUT_CAROUSEL;
        assert(!home_scrolls_continuously() && home_page_bottom() + HOME_FOOTER_DOTS_H == STOCK_FOOTER_Y);
        stock_go_home();
        assert(g_selected_activity == 1);
        memset(g_backbuffer, 0, sizeof(g_backbuffer));
        render_activities_screen();
        for (int y = STOCK_FOOTER_Y; y < FB_HEIGHT; y++)
            for (int x = 0; x < FB_WIDTH; x++) assert(!g_backbuffer[y * FB_WIDTH + x]);
        home_scroll_touch_down(200, 150, 5000);
        assert(home_scroll_touch_move(110, 150, 5040));
        home_scroll_cancel();
        g_home_layout = HOME_LAYOUT_LIST;
        g_selected_activity = 0;
        stock_go_home();
        static uint16_t old_frame[FB_WIDTH*FB_HEIGHT],new_frame[FB_WIDTH*FB_HEIGHT],mixed[FB_WIDTH*FB_HEIGHT];
        for(int i=0;i<FB_WIDTH*FB_HEIGHT;i++){old_frame[i]=i%65535;new_frame[i]=65535-i%65535;}
        transition_t slides[]={TRANSITION_MENU_UP,TRANSITION_MENU_DOWN};
        for(int i=0;i<2;i++) {
            transition_compose(slides[i],old_frame,new_frame,mixed,0);
            assert(!memcmp(mixed,old_frame,sizeof(mixed)));
            transition_compose(slides[i],old_frame,new_frame,mixed,256);
            assert(!memcmp(mixed,new_frame,sizeof(mixed)));
            transition_compose(slides[i],old_frame,new_frame,mixed,128);
        }
        request_activity_switch_with_confirm(1);
        assert(g_current_view==VIEW_DEVICES && !g_is_switching_activity);
        g_numpad_enabled=true;g_rf_activity_count=0;
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view==VIEW_NUMPAD);
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view == VIEW_NUMPAD); /* Original stops here. */
        g_touch_down_x=30;g_touch_down_y=150;handle_screen_touch_tap(200,150);
        assert(g_current_view==VIEW_DEVICES);
        g_touch_down_x=30;g_touch_down_y=150;handle_screen_touch_tap(200,150);
        assert(g_current_view==VIEW_ACTIVITIES);
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view==VIEW_DEVICES);

        assert(ui_go_back() && g_current_view==VIEW_ACTIVITIES);
        /* Favorites stays reachable without adding it to the stock-style swipe sequence. */
        g_has_hub_config=true;g_rf_activity_count=1;g_rf_button_count=1;
        snprintf(g_rf_activities[0].id,sizeof(g_rf_activities[0].id),"101");
        g_rf_activities[0].ui_flags=RF_ACT_FLAG_FAVORITES_ENABLED | RF_ACT_FLAG_NUMPAD_DISABLED;
        snprintf(g_rf_buttons[0].context_id,sizeof(g_rf_buttons[0].context_id),"101");
        g_rf_buttons[0].context_type=RF_CTYPE_FAVORITE;
        assert(ui_menu_item_count()==6);
        list_scroll_to(53);
        g_confirm_pending_idx = 2;
        g_confirm_pending_deadline_ms = get_monotonic_ms() + 4000;
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view == VIEW_DEVICES && g_confirm_pending_idx == -1);
        assert(g_confirm_pending_deadline_ms == 0 && list_scroll_offset() == 0);
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view == VIEW_DEVICES); /* No pad: Favorites is in the menu. */
        stock_go_home();
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
        g_touch_down_x=200;g_touch_down_y=150;handle_screen_touch_tap(30,150);
        assert(g_current_view == VIEW_ACTIVITIES && !g_is_switching_activity);
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "101");
        ui_menu_open();list_scroll_to(42);
        ui_menu_handle_tap(80,300);
        assert(g_current_view==VIEW_FAVORITES);
        g_rf_activity_count=0;g_rf_button_count=0;
        stock_go_home();
        assert(stock_footer_tap(220,306) && g_menu_open);
        render_menu();
        assert(g_backbuffer[42 * FB_WIDTH] == RGB_WHITE);
        assert(ui_menu_handle_key(108) && g_menu_sel == 1);
        render_menu();
        assert(g_backbuffer[42 * FB_WIDTH] != RGB_WHITE);
        assert(g_backbuffer[96 * FB_WIDTH] == RGB_WHITE);
        screen_place_t menu=screen_place();
        ui_menu_handle_tap(220,12);assert(!g_menu_open && g_current_view==VIEW_ACTIVITIES);
        assert(transition_between(screen_place(),menu)==TRANSITION_MENU_UP);
        assert(transition_between(menu,screen_place())==TRANSITION_MENU_DOWN);
        g_confirm_pending_idx = 2;
        g_confirm_pending_deadline_ms = get_monotonic_ms() + 4000;
        assert(stock_footer_tap(20,306) && g_current_view==VIEW_DEVICE_BROWSER);
        assert(g_confirm_pending_idx == -1 && g_confirm_pending_deadline_ms == 0);
        int page;
        assert(ui_top_nav_pages(NULL, 0, &page) > 1 && page == -1);
        assert(ui_go_back() && g_current_view == VIEW_ACTIVITIES);
        assert(stock_footer_tap(20,306) && g_current_view == VIEW_DEVICE_BROWSER);
        assert(stock_footer_tap(20,306) && g_current_view==VIEW_ACTIVITIES);
        assert(ui_menu_item_count() == 5);
        snprintf(g_active_activity_id, sizeof(g_active_activity_id), "-1");
        assert(ui_menu_item_count() == 4);
        ui_menu_open();
        ui_menu_handle_tap(80,110);assert(g_current_view==VIEW_SETTINGS);
        stock_go_home();
        g_current_view=VIEW_NUMPAD;
        assert(numpad_key_at(40,45)==0);
        assert(numpad_key_at(120,250)==10);
        assert(numpad_key_at(40,250)==-1 && numpad_key_at(200,250)==-1);
        assert(numpad_key_at(120,300)==-1);
        assert(numpad_key_code(10)==0x27);
        handle_navigation_key(102,1);assert(g_current_view==VIEW_ACTIVITIES);
        assert(ui_top_nav_pages(NULL,0,NULL)<=3);
        list_scroll_to(53);
        tap(180, FB_HEIGHT + 5);
        assert(g_current_view == VIEW_ACTIVITIES && list_scroll_offset() == 0);
        g_settings_subview = SETTINGS_VIEW_TOUCH;
        g_home_key_activities = true;
        execute_settings_action(4);
        assert(!home_opens_activities() && g_home_key_activities);
        g_theme.footer_navigation = false;
        g_original_home_activities = true;
        load_settings_conf();
        assert(g_theme.footer_navigation && !home_opens_activities() && g_home_key_activities);
        handle_navigation_key(102, 1);
        assert(g_current_view == VIEW_DEVICE_BROWSER);
        g_current_view = VIEW_ACTIVITIES;
        tap(180, FB_HEIGHT + 5);
        assert(g_current_view == VIEW_DEVICE_BROWSER);
        execute_settings_action(4);
        assert(home_opens_activities());
        g_activity_count = 0;
        g_current_view = VIEW_ACTIVITIES;
        handle_navigation_key(102, 1);
        assert(g_current_view == VIEW_DEVICE_BROWSER);
        g_current_view = VIEW_ACTIVITIES;
        tap(180, FB_HEIGHT + 5);
        assert(g_current_view == VIEW_DEVICE_BROWSER);
        apply_theme("classic");
        assert(!g_theme.footer_navigation);
        printf("[+] Original UI geometry, scrolling, footer, menu, Home, digits and persistence passed\n");
    }
    /* A local opt-in affects both reports of the capacitive house key, not AV keys. */
    g_pairing_state = 2; g_initial_sync_received = true;
    g_screen_on = g_touch_enabled = g_cap_buttons_enabled = true;
    g_is_switching_activity = g_is_syncing_config = g_is_ota_updating = false;
    g_menu_open = g_key_hint_pending = g_link_panel_open = false;
    g_activity_count = 3;
    g_home_key_activities = false;
    g_current_view = VIEW_ACTIVITIES;
    tap(180, FB_HEIGHT + 5);
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    g_current_view = VIEW_ACTIVITIES;
    handle_navigation_key(102, 1);
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    g_home_layout = HOME_LAYOUT_CAROUSEL;
    g_physical_nav_enabled = false;
    snprintf(g_activities[1].id, sizeof(g_activities[1].id), "522");
    snprintf(g_active_activity_id, sizeof(g_active_activity_id), "522");
    g_home_key_activities = true;
    g_selected_activity = 0;
    handle_navigation_key(102, 1);
    assert(g_current_view == VIEW_ACTIVITIES && g_selected_activity == 1);
    for (int x = FB_WIDTH / 4; x < FB_WIDTH; x += FB_WIDTH / 2) {
        g_current_view = VIEW_DEVICE_BROWSER;
        g_selected_activity = 0;
        tap(x, FB_HEIGHT + 5);
        assert(g_current_view == VIEW_ACTIVITIES && g_selected_activity == 1);
    }
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    handle_navigation_key(149, 1); /* Prev Tab still reaches all devices. */
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    g_cap_buttons_enabled = false;
    g_current_view = VIEW_DEVICE_BROWSER;
    handle_navigation_key(102, 1);
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    g_cap_buttons_enabled = true;
    g_activity_count = 0;
    g_current_view = VIEW_ACTIVITIES;
    handle_navigation_key(102, 1);
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    g_current_view = VIEW_ACTIVITIES;
    tap(180, FB_HEIGHT + 5);
    assert(g_current_view == VIEW_DEVICE_BROWSER);
    save_settings_conf();
    g_home_key_activities = false;
    load_settings_conf();
    assert(g_home_key_activities);
    g_settings_subview = SETTINGS_VIEW_TOUCH;
    execute_settings_action(4);
    assert(!g_home_key_activities);
    g_home_key_activities = true;
    load_settings_conf(); /* The row itself must have saved the explicit zero. */
    assert(!g_home_key_activities);
    printf("[+] Home destination preference, both input paths, disabled keys and persistence passed\n");

    /* Cancelling does not touch RF state. Two taps or two OK presses
     * at the original position must never accept a destructive prompt. */
    g_current_view = VIEW_PAIRING;
    g_screen_on = g_touch_enabled = true;
    g_pairing_state = 2;
    g_unpair_confirm_active = false;
    g_selected_pair_opt = 0;
    int cy = pair_opt_y(0) + PAIR_ACTION_H / 2;
    tap(120, cy);
    assert(g_unpair_confirm_active && g_selected_pair_opt == 1);
    assert(pair_opt_y(0) + PAIR_ACTION_H <= cy && pair_opt_y(1) + PAIR_ACTION_H / 2 == cy);
    tap(120, cy);
    assert(!g_unpair_confirm_active && g_selected_pair_opt == 0 && g_pairing_state == 2);
    handle_navigation_key(148, 1);
    assert(g_unpair_confirm_active && g_selected_pair_opt == 1);
    handle_navigation_key(148, 1);
    assert(!g_unpair_confirm_active && g_selected_pair_opt == 0 && g_pairing_state == 2);
    puts("[+] Unpair defaults to Cancel on touch and hardware OK");

    free(g_fb_mem);
    printf("\n[+] ALL HEADLESS REMOTE UI CHECKS PASSED!\n");
    return 0;
}
