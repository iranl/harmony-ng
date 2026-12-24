/*
 * test_rf_keymap_sleep.c - The "sleep_timer" action of a remote key and of an activity's screen
 * button (issue #338): the press asks hub_daemon for POST /api/sleep-timer {"minutes": N}, the
 * holds and the release ask for nothing more, 0 cancels, no minutes is the remote's menu, a key bound to a device
 * command still sends that command, and a screen button bound to a device command is left to
 * get_remote_screen_button().
 *
 * The map and the current activity are private files: fopen() is wrapped
 * (-Wl,--wrap=fopen) and redirected for the paths rf_keymap.c reads. No key channel listens on
 * the test's socket path, so requests go out over http_post_local(), which the test records.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

#include "rf_keymap.h"

int g_log_level = 3; /* hub_log.h: every line, as rf_keymap.c logs with RF_LOG */

volatile bool g_running = true;
uint64_t get_monotonic_ms(void) { return 0; }
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
/* a paired screen remote: the map stays cached until the test invalidates it */
bool rf_slot_keeps_pushed_map(uint8_t slot) { (void)slot; return true; }
bool is_smart_keyboard_slot(uint8_t slot) { (void)slot; return false; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }

static char s_dir[64];
static char s_map_path[128];
static char s_act_path[128];
static char s_sock_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && strcmp(path, "/data/harmony/remote_slot1_map.json") == 0) return __real_fopen(s_map_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 ||
                 strcmp(path, "/data/harmony/current_activity") == 0)) return __real_fopen(s_act_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

static char s_sleep_body[128];
static int s_sleep_posts;
static int s_cmd_posts;   /* device commands (/api/ir-send); key events are not counted */

int http_post_local(int port, const char *path, const char *body) {
    (void)port;
    if (path && strcmp(path, "/api/sleep-timer") == 0) {
        snprintf(s_sleep_body, sizeof(s_sleep_body), "%s", body ? body : "");
        s_sleep_posts++;
    } else if (path && strcmp(path, "/api/ir-send") == 0) {
        s_cmd_posts++;
    }
    return 200;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static int failures;

/* A screen button posts from a short-lived thread: wait for it */
static void wait_posts(int n) {
    for (int i = 0; i < 200 && __atomic_load_n(&s_sleep_posts, __ATOMIC_SEQ_CST) < n; i++) usleep(5000);
    usleep(20000);
}

static void reset_counts(void) {
    s_sleep_posts = s_cmd_posts = 0;
    s_sleep_body[0] = '\0';
}

static void expect(int ok, const char *what) {
    printf("[%s] %s (sleep posts=%d body=%s, command sends=%d)\n", ok ? "+" : "-", what,
           s_sleep_posts, s_sleep_body, s_cmd_posts);
    if (!ok) failures++;
}

static void use_map(const char *map) {
    write_file(s_map_path, map);
    write_file(s_act_path, "10\n");
    rf_keymap_invalidate_map(1);
}

int main(void) {
    printf("[*] test_rf_keymap_sleep\n");
    snprintf(s_dir, sizeof(s_dir), "/tmp/hng_keymap_sleep.XXXXXX");
    if (!mkdtemp(s_dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/no_key_channel.sock", s_dir);
    g_rf_key_sock_path = s_sock_path;

    use_map("{\"activities\":{\"10\":{"
            "\"Red\":{\"action\":\"sleep_timer\",\"minutes\":30},"
            "\"Green\":{\"action\":\"sleep_timer\"},"
            "\"Blue\":{\"action\":\"sleep_timer\",\"minutes\":0},"
            "\"Menu\":{\"action\":\"sleep_timer\",\"minutes\":\"45\"},"
            "\"Record\":{\"action\":\"sleep_timer\",\"minutes\":30.5},"
            "\"Info\":{\"action\":\"sleep_timer\",\"minutes\":null},"
            "\"Guide\":{\"action\":\"sleep_timer\",\"minutes\":\"abc\"},"
            "\"Exit\":{\"action\":\"sleep_timer\",\"minutes\":500},"
            "\"Back\":{\"action\":\"sleep_timer\",\"minutes\":\"30.0\"},"
            "\"Yellow\":{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"1\",\"command\":\"Up\"},"
            "\"screen_buttons\":["
            "{\"label\":\"Sleep 60\",\"icon\":\"footermenu_sleeptimer.png\",\"action\":\"sleep_timer\",\"minutes\":60},"
            "{\"label\":\"TV\",\"deviceId\":\"1\",\"command\":\"LiveTV\"},"
            "{\"label\":\"Sleep Timer\",\"action\":\"sleep_timer\"},"
            "{\"label\":\"Sleep bad\",\"action\":\"sleep_timer\",\"minutes\":null}"
            "]}}}");

    reset_counts();
    dispatch_remote_button(1, "Red", "press", NULL);
    expect(s_sleep_posts == 1 && strcmp(s_sleep_body, "{\"minutes\":30}") == 0, "a key bound to 30 minutes starts it on the press");
    reset_counts();
    dispatch_remote_button(1, "Red", "hold", NULL);
    dispatch_remote_button(1, "Red", "release", NULL);
    expect(s_sleep_posts == 0 && s_cmd_posts == 0, "its holds and its release ask for nothing more");

    reset_counts();
    dispatch_remote_button(1, "Green", "press", NULL);
    expect(s_sleep_posts == 0 && s_cmd_posts == 0, "without minutes the key is the remote's menu: nothing on the Hub");
    reset_counts();
    dispatch_remote_button(1, "Blue", "press", NULL);
    expect(s_sleep_posts == 1 && strcmp(s_sleep_body, "{\"minutes\":0}") == 0, "minutes 0 cancel");

    reset_counts();
    dispatch_remote_button(1, "Menu", "press", NULL);
    expect(s_sleep_posts == 1 && strcmp(s_sleep_body, "{\"minutes\":45}") == 0, "minutes as a string \"45\" start 45, as the HTTP API takes them");
    reset_counts();
    dispatch_remote_button(1, "Record", "press", NULL);
    expect(s_sleep_posts == 0, "30.5, which the HTTP API refuses (400): the menu, not 30 and not a cancel");
    reset_counts();
    dispatch_remote_button(1, "Info", "press", NULL);
    dispatch_remote_button(1, "Guide", "press", NULL);
    dispatch_remote_button(1, "Exit", "press", NULL);
    dispatch_remote_button(1, "Back", "press", NULL);
    expect(s_sleep_posts == 0, "minutes null, \"abc\", 500 or \"30.0\" (all refused by the HTTP API): the menu, never a cancel");

    reset_counts();
    dispatch_remote_button(1, "Yellow", "press", NULL);
    expect(s_sleep_posts == 0 && s_cmd_posts == 1, "a device command key still sends its command");

    reset_counts();
    bool handled = rf_keymap_screen_button_action(1, "10", 0);
    wait_posts(1);
    expect(handled && s_sleep_posts == 1 && strcmp(s_sleep_body, "{\"minutes\":60}") == 0, "a screen button bound to 60 minutes starts it");
    reset_counts();
    handled = rf_keymap_screen_button_action(1, "10", 1);
    wait_posts(1);
    expect(!handled && s_sleep_posts == 0, "a device command screen button is not an action");
    char dev[64], cmd[64];
    expect(get_remote_screen_button(1, "10", 1, dev, sizeof(dev), cmd, sizeof(cmd)) &&
           strcmp(dev, "1") == 0 && strcmp(cmd, "LiveTV") == 0, "and get_remote_screen_button() still finds its command");
    reset_counts();
    handled = rf_keymap_screen_button_action(1, "10", 2);
    wait_posts(1);
    expect(handled && s_sleep_posts == 0, "a menu screen button pressed on an older remote: handled, nothing sent");
    reset_counts();
    handled = rf_keymap_screen_button_action(1, "10", 3);
    wait_posts(1);
    expect(handled && s_sleep_posts == 0, "a screen button with minutes null is the menu: nothing sent, no cancel");
    reset_counts();
    handled = rf_keymap_screen_button_action(1, "10", 7);
    expect(!handled && s_sleep_posts == 0, "a button index the map does not have");
    handled = rf_keymap_screen_button_action(1, "99", 0);
    expect(!handled && s_sleep_posts == 0, "an activity the map does not have");

    /* the device whose state the remote shows (rf_receiver.c) */
    char vol[64];
    expect(!rf_keymap_volume_device(1, "10", vol, sizeof(vol)) && !vol[0], "VolumeUp not bound: no volume device");
    use_map("{\"activities\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"4\",\"command\":\"VolumeUp\"}},"
            "\"11\":{\"VolumeUp\":{\"action\":\"sleep_timer\",\"minutes\":5}},"
            "\"12\":{\"Red\":{\"deviceId\":\"4\",\"command\":\"Red\"}},"
            "\"13\":{\"VolumeUp\":{\"action\":\"activity_start\",\"deviceId\":\"4\",\"command\":\"VolumeUp\"}},"
            "\"-1\":{\"VolumeUp\":{\"action\":\"device_cmd\",\"deviceId\":\"7\",\"command\":\"VolumeUp\"}}},"
            "\"layers\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"6\",\"command\":\"VolumeUp\"}}}}");
    expect(rf_keymap_volume_device(1, "10", vol, sizeof(vol)) && strcmp(vol, "4") == 0, "the volume device is the activity's own binding");
    expect(!rf_keymap_volume_device(1, "11", vol, sizeof(vol)), "VolumeUp bound to something else than a device command: none");
    expect(rf_keymap_volume_device(1, "12", vol, sizeof(vol)) && strcmp(vol, "7") == 0, "an activity without the key: the fallback's");
    expect(!rf_keymap_volume_device(1, "13", vol, sizeof(vol)), "another action that names a device: none");
    expect(rf_keymap_layer_set(1, 1, NULL) == RF_API_OK && rf_keymap_volume_device(1, "10", vol, sizeof(vol)) && strcmp(vol, "6") == 0,
           "the key layer comes first");
    expect(rf_keymap_layer_set(1, 0, NULL) == RF_API_OK && rf_keymap_volume_device(1, "10", vol, sizeof(vol)) && strcmp(vol, "4") == 0,
           "and with the layer off the activity's own binding is back");

    unlink(s_map_path);
    unlink(s_act_path);
    rmdir(s_dir);
    if (failures) {
        printf("[-] test_rf_keymap_sleep: %d failure(s)\n", failures);
        return 1;
    }
    printf("[+] test_rf_keymap_sleep: all passed\n");
    return 0;
}
