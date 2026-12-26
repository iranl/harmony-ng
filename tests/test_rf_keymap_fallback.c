/*
 * test_rf_keymap_fallback.c - Which activity's mapping a remote key uses when the current
 * activity does not map it (or no activity runs): the map's "-1" object, then "default", then
 * the only activity of a map that has exactly one. With several activities and neither "-1" nor
 * "default", the key is not sent (it used to take the first activity in the file). On the page of
 * a device a key is that device's, but for the home control keys (Ha1 to Ha4, the rocker): one the
 * page has no use for acts as outside the page.
 *
 * The map and the current activity are private files: fopen() is wrapped
 * (-Wl,--wrap=fopen) and redirected for the three paths rf_keymap.c reads. No key channel
 * listens on the test's socket path, so a mapped command goes out over http_post_local(),
 * which the test records.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

#include "rf_keymap.h"
int g_log_level = 3; /* hub_log.h: every line, as before the levels */

volatile bool g_running = true;
static uint64_t s_now_ms;
uint64_t get_monotonic_ms(void) { return s_now_ms; }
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
static char s_devs_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && (strcmp(path, "/data/harmony/remote_slot1_map.json") == 0 ||
                 strcmp(path, "/data/harmony/remote_slot2_map.json") == 0)) return __real_fopen(s_map_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 ||
                 strcmp(path, "/data/harmony/current_activity") == 0)) return __real_fopen(s_act_path, mode);
    if (path && strcmp(path, "/data/harmony/config/devices.json") == 0) return __real_fopen(s_devs_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL; /* nothing else from the device */
    return __real_fopen(path, mode);
}

static char s_last_send[256];
static int s_sends;
static int s_stops;

int http_post_local(int port, const char *path, const char *body) {
    (void)port;
    if (path && strcmp(path, "/api/poweroff") == 0) s_stops++;
    if (path && (strcmp(path, "/api/ir-send") == 0 || strcmp(path, "/api/activity") == 0 ||
                 strcmp(path, "/api/activity/help") == 0) && body) {
        snprintf(s_last_send, sizeof(s_last_send), "%s", body);
        s_sends++;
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

/* Presses key on slot 1 with the given map and current activity, page the device whose page the
 * remote has open (NULL: none). want_cmd NULL = nothing sent. */
static void check_on(const char *page, const char *what, const char *map, const char *current, const char *key,
                     const char *want_dev, const char *want_cmd) {
    write_file(s_map_path, map);
    write_file(s_act_path, current);
    rf_keymap_invalidate_map(1);
    s_sends = 0;
    s_last_send[0] = '\0';
    dispatch_remote_button(1, key, "press", page);

    int ok;
    if (!want_cmd) {
        ok = (s_sends == 0);
    } else {
        char want[160];
        snprintf(want, sizeof(want), "\"deviceId\":\"%s\",\"command\":\"%s\"", want_dev, want_cmd);
        ok = (s_sends == 1 && strstr(s_last_send, want) != NULL);
    }
    printf("[%s] %s (sends=%d %s)\n", ok ? "+" : "-", what, s_sends, s_last_send);
    if (!ok) failures++;
}

static void check(const char *what, const char *map, const char *current, const char *key,
                  const char *want_dev, const char *want_cmd) {
    check_on(NULL, what, map, current, key, want_dev, want_cmd);
}

/* Sends action of the slot's key and expects one command to dev with that action (dev NULL: nothing) */
static void step_on(uint8_t slot, const char *what, const char *key, const char *action, const char *page,
                    const char *dev, const char *cmd, const char *sent_action) {
    char want[160], want_act[48];
    s_sends = 0;
    s_last_send[0] = '\0';
    if (key) dispatch_remote_button(slot, key, action, page);
    else rf_keymap_tick_disambig();
    snprintf(want, sizeof(want), "\"deviceId\":\"%s\",\"command\":\"%s\"", dev ? dev : "", cmd ? cmd : "");
    snprintf(want_act, sizeof(want_act), "\"action\":\"%s\"", sent_action ? sent_action : "");
    int ok = dev ? (s_sends == 1 && strstr(s_last_send, want) && strstr(s_last_send, want_act)) : s_sends == 0;
    printf("[%s] %s (sends=%d %s)\n", ok ? "+" : "-", what, s_sends, s_last_send);
    if (!ok) failures++;
}

static void step(const char *what, const char *key, const char *action, const char *page,
                 const char *dev, const char *cmd, const char *sent_action) {
    step_on(1, what, key, action, page, dev, cmd, sent_action);
}

#define BTN(dev, cmd) "{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"" dev "\",\"command\":\"" cmd "\"}"

int main(void) {
    printf("[*] test_rf_keymap_fallback\n");
    snprintf(s_dir, sizeof(s_dir), "/tmp/hng_keymap_fb.XXXXXX");
    if (!mkdtemp(s_dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/no_key_channel.sock", s_dir);
    snprintf(s_devs_path, sizeof(s_devs_path), "%s/devices.json", s_dir);
    g_rf_key_sock_path = s_sock_path;

    /* Two activities, no "-1" or "default": a key only the first one maps */
    const char *two_acts =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "}"
        "},\"devices\":{}}";
    check("own mapping of the current activity", two_acts, "20\n", "DirectionUp", "2", "Up");
    check("several activities, key unmapped in the current one: not sent", two_acts, "20\n", "VolumeUp", NULL, NULL);
    check("several activities, nothing running: not sent", two_acts, "-1\n", "VolumeUp", NULL, NULL);

    /* "-1" and "default" still come first */
    const char *with_off =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "},"
        "\"-1\":{\"VolumeUp\":" BTN("3", "OffVolUp") "}"
        "}}";
    check("\"-1\" object used for an unmapped key", with_off, "20\n", "VolumeUp", "3", "OffVolUp");
    check("\"-1\" object used with nothing running", with_off, "-1\n", "VolumeUp", "3", "OffVolUp");
    const char *with_default =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "},"
        "\"default\":{\"VolumeUp\":" BTN("4", "DefVolUp") "}"
        "}}";
    check("\"default\" object used for an unmapped key", with_default, "20\n", "VolumeUp", "4", "DefVolUp");

    /* An activity key bound only in one activity's entry (a Companion's WatchTV key): with
       several activities it no longer starts anything from Off */
    const char *start_key =
        "{\"activities\":{"
        "\"10\":{\"WatchTVActivity\":{\"action\":\"activity_start\",\"activityId\":\"10\"}},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "}"
        "}}";
    write_file(s_map_path, start_key);
    write_file(s_act_path, "-1\n");
    rf_keymap_invalidate_map(1);
    s_sends = 0;
    dispatch_remote_button(1, "WatchTVActivity", "press", NULL);
    printf("[%s] activity key bound in one of several activities, from Off: nothing started (sends=%d)\n",
           s_sends == 0 ? "+" : "-", s_sends);
    if (s_sends != 0) failures++;
    const char *start_key_off =
        "{\"activities\":{"
        "\"10\":{},\"20\":{},"
        "\"-1\":{\"WatchTVActivity\":{\"action\":\"activity_start\",\"activityId\":\"10\"}}"
        "}}";
    write_file(s_map_path, start_key_off);
    rf_keymap_invalidate_map(1);
    s_sends = 0;
    s_last_send[0] = '\0';
    dispatch_remote_button(1, "WatchTVActivity", "press", NULL);
    bool started = (s_sends == 1 && strstr(s_last_send, "\"activity\":\"10\"") != NULL);
    printf("[%s] the same key in the \"-1\" entry starts the activity from Off (%s)\n", started ? "+" : "-", s_last_send);
    if (!started) failures++;

    /* An empty entry (an activity whose last key was removed) is not an activity entry */
    const char *one_and_empty =
        "{\"activities\":{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},\"20\":{}}}";
    check("one activity plus an empty entry: the activity's mapping", one_and_empty, "20\n", "VolumeUp", "1", "VolUp");
    check("one activity plus an empty entry, nothing running: its mapping", one_and_empty, "-1\n", "VolumeUp", "1", "VolUp");

    /* A map with one activity keeps the old fallback */
    const char *one_act =
        "{\"activities\":{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "}},\"devices\":{\"1\":{}}}";
    check("single activity, nothing running: its mapping", one_act, "-1\n", "VolumeUp", "1", "VolUp");
    check("single activity, other current activity: its mapping", one_act, "77\n", "VolumeUp", "1", "VolUp");

    /* A map without an "activities" object: "devices" is not an activity */
    const char *flat_one =
        "{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},\"devices\":{\"1\":{}}}";
    check("flat map, one activity next to \"devices\": its mapping", flat_one, "-1\n", "VolumeUp", "1", "VolUp");
    const char *flat_two =
        "{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},\"20\":{\"DirectionUp\":" BTN("2", "Up") "},\"devices\":{\"1\":{}}}";
    check("flat map, two activities: not sent", flat_two, "-1\n", "VolumeUp", NULL, NULL);
    /* nor is "layers" (the key layers, rf_keymap.h) */
    const char *flat_layers =
        "{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},\"devices\":{\"1\":{}},"
        "\"layers\":{\"amp\":{\"DirectionUp\":" BTN("5", "Up") "}}}";
    check("flat map, one activity next to \"devices\" and \"layers\": its mapping", flat_layers, "-1\n", "VolumeUp", "1", "VolUp");
    check("and a key only a layer binds is not sent", flat_layers, "-1\n", "DirectionUp", NULL, NULL);

    /* A key mapped to Help (a remote without the Help screen sends the raw key) */
    write_file(s_map_path, "{\"activities\":{\"10\":{\"Info\":{\"type\":\"help\"}},\"20\":{}}}");
    write_file(s_act_path, "10\n");
    rf_keymap_invalidate_map(1);
    s_sends = 0;
    dispatch_remote_button(1, "Info", "press", NULL);
    printf("[%s] key mapped to Help: Help runs for the activity (sends=%d)\n", s_sends == 1 ? "+" : "-", s_sends);
    if (s_sends != 1) failures++;

    /* Per-activity numpadDevice fallback routes unmapped Number5/NumberPlus/NumberEnter to that device */
    write_file(s_devs_path, "{\"devices\":[{\"id\":\"42\",\"commands\":[{\"name\":\"5\"},{\"name\":\"Dash\"},{\"name\":\"Enter\"}]}]}");
    rf_keymap_invalidate_devices_cache();
    const char *np_map = "{\"activities\":{\"10\":{\"numpadDevice\":\"42\",\"Number1\":" BTN("9", "Override1") "},\"20\":{}}}";
    check("numpadDevice auto-routes unmapped Number5 to alias \"5\"", np_map, "10\n", "Number5", "42", "5");
    check("numpadDevice auto-routes unmapped NumberPlus to \"Dash\"", np_map, "10\n", "NumberPlus", "42", "Dash");
    check("numpadDevice auto-routes unmapped NumberEnter to \"Enter\"", np_map, "10\n", "NumberEnter", "42", "Enter");
    check("explicit per-key Number1 mapping overrides numpadDevice", np_map, "10\n", "Number1", "9", "Override1");

    /* The device page's binding of a number key keeps its commandId, transport and plugin */
    const char *np_ref_map = "{\"activities\":{\"10\":{\"numpadDevice\":\"42\"}},\"devices\":{\"42\":{\"Number5\":"
                             "{\"command\":\"Five\",\"commandId\":\"c5\",\"transport\":\"ip\",\"plugin\":\"p1\"}}}}";
    check("numpadDevice: the device page's Number5 binding", np_ref_map, "10\n", "Number5", "42", "Five");
    int ref_ok = strstr(s_last_send, "\"commandId\":\"c5\"") && strstr(s_last_send, "\"transport\":\"ip\"") &&
                 strstr(s_last_send, "\"plugin\":\"p1\"");
    printf("[%s] numpadDevice: commandId, transport and plugin of the binding sent\n", ref_ok ? "+" : "-");
    if (!ref_ok) failures++;

    /* A numpadDevice that is no longer a device: the fallback's Number keys apply */
    const char *np_gone_map = "{\"activities\":{\"-1\":{\"Number5\":" BTN("9", "Five9") "},"
                              "\"10\":{\"numpadDevice\":\"77\"}}}";
    check("numpadDevice of a deleted device: the fallback's Number5", np_gone_map, "10\n", "Number5", "9", "Five9");

    /* An activity entry that holds only navigation keys (as the migration of the old Physical Button
     * Nav switch writes for every activity) or the order of its devices keeps the fallback's number
     * pad; one that names its own numpadDisabled does not */
    const char *np_nav_map = "{\"activities\":{\"-1\":{\"numpadDevice\":\"42\"},"
                             "\"10\":{\"navKeys\":{\"up\":\"RockerUp\"}},"
                             "\"20\":{\"navKeys\":{\"up\":\"RockerUp\"},\"numpadDisabled\":true},"
                             "\"30\":{\"VolumeUp\":" BTN("9", "VolumeUp") "},"
                             "\"40\":{\"deviceOrder\":[\"42\",\"9\"]},"
                             "\"50\":{\"navKeys\":{\"up\":\"RockerUp\"},\"deviceOrder\":[\"42\"]}}}";
    check("an entry with only navKeys: the fallback's numpadDevice", np_nav_map, "10\n", "Number5", "42", "5");
    check("an entry with only a deviceOrder: the fallback's numpadDevice", np_nav_map, "40\n", "Number5", "42", "5");
    check("an entry with navKeys and a deviceOrder: the fallback's numpadDevice", np_nav_map, "50\n", "Number5", "42", "5");
    check("an entry with its own numpadDisabled: no number pad", np_nav_map, "20\n", "Number5", NULL, NULL);
    check("an entry with a binding of its own (VolumeUp only): no number pad, as before navKeys", np_nav_map,
          "30\n", "Number5", NULL, NULL);

    /* The home control keys on a device's page. Device 5 is a lamp with no command of their names,
     * 6 has one named RockerUp */
    write_file(s_devs_path, "{\"devices\":[{\"id\":\"5\",\"commands\":[{\"name\":\"PowerToggle\"}]},"
                            "{\"id\":\"6\",\"commands\":[{\"name\":\"RockerUp\"}]},"
                            "{\"id\":\"7\",\"commands\":[]}]}");
    rf_keymap_invalidate_devices_cache();
    const char *home =
        "{\"activities\":{"
        "\"-1\":{\"Ha1\":" BTN("8", "Off1") ",\"Ha2\":" BTN("8", "Off2") ",\"RockerUp\":" BTN("8", "Brighter") ",\"RockerDown\":" BTN("8", "Darker") ","
        "\"VolumeUp\":" BTN("9", "VolUp") ","
        "\"Ha3\":{\"deviceId\":\"8\",\"command\":\"Garage\",\"confirm\":true}},"
        "\"10\":{\"Ha1\":" BTN("8", "Movie1") "},\"20\":{}},"
        "\"devices\":{\"5\":{\"VolumeDown\":" BTN("5", "Dim") "},"
        "\"7\":{\"Ha1\":" BTN("7", "Own1") ",\"Ha2\":{}}}}";
    check_on("5", "home key on a page without it, nothing running: the \"-1\" mapping", home, "-1\n", "Ha1", "8", "Off1");
    check_on("5", "home key on a page without it: the running activity's mapping", home, "10\n", "Ha1", "8", "Movie1");
    check_on("5", "home key the activity does not map: the \"-1\" mapping", home, "10\n", "Ha2", "8", "Off2");
    check_on("5", "the rocker too", home, "-1\n", "RockerUp", "8", "Brighter");
    check_on("5", "both ways", home, "-1\n", "RockerDown", "8", "Darker");
    check_on("5", "a home key with no mapping at all: nothing", home, "-1\n", "Ha4", NULL, NULL);
    check_on("5", "any other key stays the page's: nothing", home, "-1\n", "VolumeUp", NULL, NULL);
    check_on("7", "the page's own entry of a home key comes first", home, "10\n", "Ha1", "7", "Own1");
    check_on("7", "an empty entry of the page keeps the key quiet there", home, "-1\n", "Ha2", NULL, NULL);
    check_on("6", "a command of the device with the key's name comes first", home, "-1\n", "RockerUp", "6", "RockerUp");
    check_on("5", "a home key with confirm: nothing, the remote did not ask", home, "-1\n", "Ha3", NULL, NULL);
    check("the same key outside a page is sent", home, "-1\n", "Ha3", "8", "Garage");
    dispatch_remote_button(1, "Ha3", "release", NULL);

    /* What the press decided holds until the release, whatever page is open by then */
    check_on("5", "press on the lamp's page", home, "-1\n", "Ha1", "8", "Off1");
    step("its release after opening a page with its own entry", "Ha1", "release", "7", "8", "Off1", "release");
    check_on("7", "press on the page with its own entry", home, "-1\n", "Ha1", "7", "Own1");
    step("its release on the same page", "Ha1", "release", "7", "7", "Own1", "release");
    step("the next press on the lamp's page is decided anew", "Ha1", "press", "5", "8", "Off1", "press");
    step("and released", "Ha1", "release", "5", "8", "Off1", "release");

    step("a hold whose press was lost is decided anew", "Ha1", "hold", "7", "7", "Own1", "hold");
    step("its release", "Ha1", "release", "7", "7", "Own1", "release");
    step("on another page too", "Ha1", "hold", "5", "8", "Off1", "hold");
    step("its release", "Ha1", "release", "5", "8", "Off1", "release");
    step("the rocker on the lamp's page", "RockerUp", "press", "5", "8", "Brighter", "press");
    step("released on the page of a device with a command of its name", "RockerUp", "release", "6", "8", "Brighter",
         "release");

    /* Two remotes: each key press is its own */
    rf_keymap_invalidate_map(2);
    step_on(2, "the second remote's rocker, a command of the page's device", "RockerUp", "press", "6", "6", "RockerUp", "press");
    step_on(1, "the first remote's rocker on the lamp's page", "RockerUp", "press", "5", "8", "Brighter", "press");
    step_on(2, "the second's release goes to its own page's device", "RockerUp", "release", "6", "6", "RockerUp", "release");
    step_on(1, "and the first's to the lamp", "RockerUp", "release", "5", "8", "Brighter", "release");
    step_on(2, "the second remote's press on the page with its own entry", "Ha1", "press", "7", "7", "Own1", "press");
    step_on(1, "the first remote's press on the lamp's page", "Ha1", "press", "5", "8", "Off1", "press");
    step_on(2, "the second's release is its own press's", "Ha1", "release", "7", "7", "Own1", "release");
    step_on(1, "and so is the first's", "Ha1", "release", "5", "8", "Off1", "release");

    /* A page's entry of a home key runs as it is stored, the short press too. Device 6 is the
     * page; its RockerUp has a command of the key's name */
    const char *stored =
        "{\"activities\":{\"-1\":{\"Ha1\":" BTN("8", "Mute") "}},\"devices\":{\"6\":{"
        "\"Ha1\":" BTN("8", "VolumeUp") ","
        "\"Ha2\":{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"8\",\"command\":\"Mute\","
        "\"longPressMs\":400,\"longPress\":" BTN("6", "Input") "},"
        "\"Ha3\":{\"command\":\"PowerToggle\"},"
        "\"Ha4\":{\"type\":\"change_activity\",\"action\":\"activity_start\",\"activityId\":\"10\"},"
        "\"RockerUp\":{\"type\":\"none\",\"action\":\"none\"},"
        "\"RockerDown\":{\"type\":\"power_off\",\"action\":\"activity_stop\","
        "\"longPressMs\":400,\"longPress\":" BTN("8", "Darker") "},"
        "\"VolumeUp\":" BTN("8", "VolumeUp") "}}}";
    check_on("6", "another device's command goes to that device", stored, "-1\n", "Ha1", "8", "VolumeUp");
    step("held on the page", "Ha1", "hold", "6", "8", "VolumeUp", "hold");
    step("released after another page was opened", "Ha1", "release", "5", "8", "VolumeUp", "release");
    check_on("6", "pressed again", stored, "-1\n", "Ha1", "8", "VolumeUp");
    write_file(s_map_path, "{\"activities\":{},\"devices\":{\"6\":{\"Ha1\":" BTN("8", "Mute") "}}}");
    rf_keymap_invalidate_map(1);
    step("the map was saved meanwhile: the release is still the press's", "Ha1", "release", "6", "8", "VolumeUp", "release");
    check_on("6", "an entry that names no device is the page's", stored, "-1\n", "Ha3", "6", "PowerToggle");
    step("its release after the page was left", "Ha3", "release", NULL, "6", "PowerToggle", "release");
    check_on("6", "None keeps the key quiet over the device's command of its name", stored, "-1\n", "RockerUp", NULL, NULL);
    step("its hold too", "RockerUp", "hold", "6", NULL, NULL, NULL);
    step("and its release", "RockerUp", "release", "6", NULL, NULL, NULL);
    check_on("6", "any other key's press goes to the page's device", stored, "-1\n", "VolumeUp", "6", "VolumeUp");
    s_sends = 0;
    dispatch_remote_button(1, "Ha4", "press", "6");
    int starts = s_sends == 1 && strstr(s_last_send, "\"activity\":\"10\"");
    dispatch_remote_button(1, "Ha4", "hold", "6");
    dispatch_remote_button(1, "Ha4", "release", "6");
    starts = starts && s_sends == 1;
    printf("[%s] an activity is started, once (sends=%d %s)\n", starts ? "+" : "-", s_sends, s_last_send);
    if (!starts) failures++;
    s_now_ms = 5000;
    step("another device's command with a long press: waits", "Ha2", "press", "6", NULL, NULL, NULL);
    s_now_ms = 5100;
    step("let go early: the press, to its own device", "Ha2", "release", "6", "8", "Mute", "tap");
    s_now_ms = 6000;
    step("pressed again", "Ha2", "press", "6", NULL, NULL, NULL);
    s_now_ms = 6410;
    step("held: the long press, to its own", NULL, NULL, NULL, "6", "Input", "press");
    step("and its release", "Ha2", "release", "6", "6", "Input", "release");
    s_now_ms = 7000;
    step("stop activity with a long press: waits", "RockerDown", "press", "6", NULL, NULL, NULL);
    s_now_ms = 7100;
    int early = s_stops;
    step("let go early: no command", "RockerDown", "release", "6", NULL, NULL, NULL);
    int stops = early == 0 && s_stops == 1;
    printf("[%s] the activity is stopped, once (stops=%d)\n", stops ? "+" : "-", s_stops);
    if (!stops) failures++;

    /* A long press */
    write_file(s_map_path, "{\"activities\":{\"-1\":{\"Ha3\":{\"deviceId\":\"8\",\"command\":\"Short\",\"longPressMs\":400,"
                           "\"longPress\":" BTN("8", "Long") "}}},\"devices\":{\"5\":{}}}");
    rf_keymap_invalidate_map(1);
    s_now_ms = 10000;
    step("home key with a long press on a page: waits", "Ha3", "press", "5", NULL, NULL, NULL);
    s_now_ms = 10410;
    step("held: the long press", NULL, NULL, NULL, "8", "Long", "press");
    step("and its release", "Ha3", "release", "5", "8", "Long", "release");
    s_now_ms = 11000;
    step("pressed again", "Ha3", "press", "5", NULL, NULL, NULL);
    s_now_ms = 11100;
    step("let go early: the short press", "Ha3", "release", "5", "8", "Short", "tap");

    unlink(s_devs_path);
    unlink(s_map_path);
    unlink(s_act_path);
    rmdir(s_dir);
    if (failures) {
        printf("[-] test_rf_keymap_fallback: %d check(s) failed\n", failures);
        return 1;
    }
    printf("[+] test_rf_keymap_fallback passed\n");
    return 0;
}
