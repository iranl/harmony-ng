/*
 * test_rf_keymap_api.c - A client acting as a remote slot (docs/API.md 4.12 and 4.13):
 * rf_keymap_api_key(), rf_keymap_api_favorite(), rf_keymap_api_favorites() and
 * rf_keymap_api_keys() look a key or favorite up as the slot's remote would (the running
 * activity, then "-1", "default" or the only activity, the layer, numpadDevice and
 * numpadDisabled), run the press only, and hand a device command back instead of sending it.
 * A key that runs nothing is "unbound" and nothing is sent.
 *
 * The maps, the current activity and the switch state are private files: fopen() is wrapped
 * (-Wl,--wrap=fopen). No key channel listens on the test's socket path, so anything hub_rf
 * sends itself goes out over http_post_local(), which the test records.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

#include "rf_keymap.h"
int g_log_level = 3;

volatile bool g_running = true;
/* the test's clock: 0 unless a check moves it (the 2 s a held key stays fresh) */
static uint64_t s_now_ms;
uint64_t get_monotonic_ms(void) { return s_now_ms; }
void mark_remote_slot_active(uint8_t slot) { (void)slot; }
bool is_companion_slot(uint8_t slot) { (void)slot; return false; }
/* slot 3 has no remote paired (its map reloads when the file changes); the others keep a pushed map */
bool rf_slot_keeps_pushed_map(uint8_t slot) { return slot != 3; }
bool is_smart_keyboard_slot(uint8_t slot) { (void)slot; return false; }
void rf_note_slot_family(uint8_t slot, remote_model_t family) { (void)slot; (void)family; }

static char s_dir[64];
static char s_map_path[128];  /* slot 1 */
static char s_map3_path[128]; /* slot 3; slot 2 has no map */
static char s_act_path[128];
static char s_state_path[128];
static char s_switches_path[128];
static char s_target_path[128];
static char s_sock_path[128];
static char s_devs_path[128];

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
    if (path && strcmp(path, "/data/harmony/remote_slot1_map.json") == 0) return __real_fopen(s_map_path, mode);
    if (path && strcmp(path, "/data/harmony/remote_slot3_map.json") == 0) return __real_fopen(s_map3_path, mode);
    if (path && (strcmp(path, "/tmp/current_activity") == 0 ||
                 strcmp(path, "/data/harmony/current_activity") == 0)) return __real_fopen(s_act_path, mode);
    if (path && strcmp(path, "/tmp/activity_state") == 0) return __real_fopen(s_state_path, mode);
    if (path && strcmp(path, "/tmp/activity_target") == 0) return __real_fopen(s_target_path, mode);
    if (path && strcmp(path, "/tmp/activity_switches") == 0) return __real_fopen(s_switches_path, mode);
    if (path && strcmp(path, "/data/harmony/config/devices.json") == 0) return __real_fopen(s_devs_path, mode);
    if (path && strncmp(path, "/data/", 6) == 0) return NULL;
    return __real_fopen(path, mode);
}

/* Everything hub_rf asks hub_daemon for: "<path> <body>" of the last request, and the count */
static char s_last_post[384];
static int s_posts;
static char s_last_irsend[384]; /* the last command sent (a remote's key) */

int http_post_local(int port, const char *path, const char *body) {
    (void)port;
    if (path && strcmp(path, "/api/ir-send") == 0) snprintf(s_last_irsend, sizeof(s_last_irsend), "%s", body ? body : "");
    snprintf(s_last_post, sizeof(s_last_post), "%s %s", path ? path : "", body ? body : "");
    s_posts++;
    return 200;
}

static void write_file(const char *path, const char *text) {
    FILE *f = __real_fopen(path, "w");
    if (!f) { perror(path); exit(1); }
    fputs(text, f);
    fclose(f);
}

static int failures;

static void expect(int ok, const char *what) {
    printf("[%s] %s\n", ok ? "+" : "-", what);
    if (!ok) failures++;
}

static void set_map(const char *map, const char *current) {
    write_file(s_map_path, map);
    write_file(s_act_path, current);
    rf_keymap_invalidate_map(1);
}

/* A key through the API on slot: want_reason, and for a command its device and command, which
 * must come back without anything sent (hub_daemon sends it) */
static void check_key(const char *what, uint8_t slot, const char *key, rf_api_reason_t want_reason,
                      const char *want_dev, const char *want_cmd) {
    rf_key_result_t r;
    s_posts = 0;
    s_last_post[0] = '\0';
    rf_api_reason_t got = rf_keymap_api_key(slot, key, "tap", &r);
    int ok = (got == want_reason) && s_posts == 0;
    if (want_cmd) ok = ok && r.kind == RF_KEY_COMMAND && strcmp(r.dev, want_dev) == 0 && strcmp(r.cmd, want_cmd) == 0;
    else if (want_reason != RF_API_OK) ok = ok && r.kind == RF_KEY_NONE && !r.dev[0] && !r.cmd[0];
    printf("[%s] %s (reason=%s kind=%s dev=%s cmd=%s posts=%d %s)\n", ok ? "+" : "-", what, rf_api_reason_str(got),
           rf_key_kind_str(r.kind), r.dev, r.cmd, s_posts, s_last_post);
    if (!ok) failures++;
}

/* A key whose binding is not a device command: its kind comes back and hub_rf asks hub_daemon
 * for nothing (hub_daemon runs it: hub_rf never calls back into it during the request) */
static void check_kind(const char *what, const char *key, const char *action, rf_api_reason_t want_reason,
                       rf_key_kind_t want_kind, rf_key_result_t *out) {
    s_posts = 0;
    s_last_post[0] = '\0';
    rf_api_reason_t got = rf_keymap_api_key(1, key, action, out);
    int ok = got == want_reason && out->kind == want_kind && s_posts == 0;
    printf("[%s] %s (reason=%s kind=%s posts=%d %s)\n", ok ? "+" : "-", what, rf_api_reason_str(got),
           rf_key_kind_str(out->kind), s_posts, s_last_post);
    if (!ok) failures++;
}

static void check_fav(const char *what, const char *label, rf_api_reason_t want_reason, const char *want_dev,
                      const char *want_cmd) {
    rf_key_result_t r;
    s_posts = 0;
    rf_api_reason_t got = rf_keymap_api_favorite(1, label, &r);
    int ok = (got == want_reason) && s_posts == 0;
    if (want_cmd) ok = ok && r.kind == RF_KEY_COMMAND && strcmp(r.dev, want_dev) == 0 && strcmp(r.cmd, want_cmd) == 0;
    printf("[%s] %s (reason=%s dev=%s cmd=%s posts=%d)\n", ok ? "+" : "-", what, rf_api_reason_str(got), r.dev, r.cmd,
           s_posts);
    if (!ok) failures++;
}

static int keys_have(const cJSON *keys, const char *name) {
    const cJSON *k = NULL;
    cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(keys, "keys")) {
        if (cJSON_IsString(k) && strcmp(k->valuestring, name) == 0) return 1;
    }
    return 0;
}

#define BTN(dev, cmd) "{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"" dev "\",\"command\":\"" cmd "\"}"

int main(void) {
    printf("[*] test_rf_keymap_api\n");
    snprintf(s_dir, sizeof(s_dir), "/tmp/hng_keymap_api.XXXXXX");
    if (!mkdtemp(s_dir)) { perror("mkdtemp"); return 1; }
    snprintf(s_map_path, sizeof(s_map_path), "%s/map1.json", s_dir);
    snprintf(s_map3_path, sizeof(s_map3_path), "%s/map3.json", s_dir);
    snprintf(s_act_path, sizeof(s_act_path), "%s/current_activity", s_dir);
    snprintf(s_state_path, sizeof(s_state_path), "%s/activity_state", s_dir);
    snprintf(s_switches_path, sizeof(s_switches_path), "%s/activity_switches", s_dir);
    snprintf(s_target_path, sizeof(s_target_path), "%s/activity_target", s_dir);
    snprintf(s_sock_path, sizeof(s_sock_path), "%s/no_key_channel.sock", s_dir);
    snprintf(s_devs_path, sizeof(s_devs_path), "%s/devices.json", s_dir);
    g_rf_key_sock_path = s_sock_path;
    write_file(s_devs_path, "{\"devices\":[{\"id\":\"42\",\"commands\":[{\"name\":\"5\"},{\"name\":\"Dash\"}]},"
                            "{\"id\":\"43\",\"commands\":[{\"name\":\"5\"}]}]}");
    rf_keymap_invalidate_devices_cache();

    /* 1. Requests the lookup refuses before reading anything */
    rf_key_result_t r;
    expect(rf_keymap_api_key(0, "VolumeUp", "tap", &r) == RF_API_INVALID_SLOT, "slot 0: invalid_slot");
    expect(rf_keymap_api_key(MAX_PAIRED_REMOTES + 1, "VolumeUp", "tap", &r) == RF_API_INVALID_SLOT,
           "slot past the last one: invalid_slot");
    expect(rf_keymap_api_favorite(0, "BBC", &r) == RF_API_INVALID_SLOT, "favorite on slot 0: invalid_slot");
    rf_api_reason_t why = RF_API_OK;
    expect(rf_keymap_api_keys(0, &why) == NULL && why == RF_API_INVALID_SLOT, "key list of slot 0: invalid_slot");
    expect(rf_keymap_api_favorites(0, NULL, &why) == NULL && why == RF_API_INVALID_SLOT,
           "favorite list of slot 0: invalid_slot");
    expect(rf_keymap_api_key(1, "Volume Up", "tap", &r) == RF_API_BAD_REQUEST, "a key name with a space: bad_request");
    expect(rf_keymap_api_key(1, "#F:0:10", "tap", &r) == RF_API_BAD_REQUEST,
           "a screen button's held-key name: bad_request");
    expect(rf_keymap_api_key(1, "", "tap", &r) == RF_API_BAD_REQUEST, "an empty key name: bad_request");
    expect(rf_keymap_api_key(1, "VolumeUp", "long", &r) == RF_API_BAD_REQUEST, "action \"long\": bad_request");
    expect(rf_keymap_api_favorite(1, "", &r) == RF_API_BAD_REQUEST, "an empty favorite label: bad_request");

    /* 2. A slot without a map */
    write_file(s_act_path, "10\n");
    check_key("slot 2 has no map: no_map, nothing sent", 2, "VolumeUp", RF_API_NO_MAP, NULL, NULL);
    expect(rf_keymap_api_favorite(2, "BBC", &r) == RF_API_NO_MAP, "favorite on slot 2: no_map");
    expect(rf_keymap_api_keys(2, &why) == NULL && why == RF_API_NO_MAP, "key list of slot 2: no_map");
    expect(rf_keymap_api_favorites(2, NULL, &why) == NULL && why == RF_API_NO_MAP, "favorite list of slot 2: no_map");

    /* 3. The fallback chain: the activity's own binding, then "-1", then "default", then the only
       activity; several activities and none of those: unbound, nothing sent */
    const char *two_acts =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\",\"commandId\":\"c1\","
                              "\"transport\":\"ip\",\"plugin\":\"p1\"}},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "}"
        "},\"devices\":{}}";
    set_map(two_acts, "10\n");
    s_posts = 0;
    expect(rf_keymap_api_key(1, "VolumeUp", "tap", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.dev, "1") == 0 && strcmp(r.cmd, "VolUp") == 0 && strcmp(r.cmd_id, "c1") == 0 &&
           strcmp(r.tr, "ip") == 0 && strcmp(r.plug, "p1") == 0 && s_posts == 0,
           "own binding: the command, its commandId, transport and plugin, handed back and not sent");
    set_map(two_acts, "20\n");
    check_key("several activities, key unmapped in the running one: unbound", 1, "VolumeUp", RF_API_UNBOUND, NULL, NULL);
    set_map(two_acts, "-1\n");
    check_key("several activities, nothing running: no_activity", 1, "VolumeUp", RF_API_NO_ACTIVITY, NULL, NULL);
    check_key("an unknown key name with nothing running: no_activity", 1, "NoSuchKey", RF_API_NO_ACTIVITY, NULL, NULL);
    set_map(two_acts, "20\n");
    check_key("an unknown key name: unbound", 1, "NoSuchKey", RF_API_UNBOUND, NULL, NULL);
    /* Alexa's next track on a channel activity: ChannelUp first, SkipForward only after unbound */
    check_key("ChannelUp the activity does not bind: unbound, so the client may try SkipForward", 1, "ChannelUp",
              RF_API_UNBOUND, NULL, NULL);

    const char *with_off =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "},"
        "\"-1\":{\"VolumeUp\":" BTN("3", "OffVolUp") "}"
        "}}";
    set_map(with_off, "20\n");
    check_key("\"-1\" for a key the running activity does not map", 1, "VolumeUp", RF_API_OK, "3", "OffVolUp");
    set_map(with_off, "-1\n");
    check_key("\"-1\" with nothing running", 1, "VolumeUp", RF_API_OK, "3", "OffVolUp");
    set_map(with_off, "10\n");
    check_key("the running activity's binding before \"-1\"", 1, "VolumeUp", RF_API_OK, "1", "VolUp");
    const char *with_default =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "},"
        "\"20\":{\"DirectionUp\":" BTN("2", "Up") "},"
        "\"default\":{\"VolumeUp\":" BTN("4", "DefVolUp") "}"
        "}}";
    set_map(with_default, "20\n");
    check_key("\"default\" for a key the running activity does not map", 1, "VolumeUp", RF_API_OK, "4", "DefVolUp");
    const char *one_act = "{\"activities\":{\"10\":{\"VolumeUp\":" BTN("1", "VolUp") "}}}";
    set_map(one_act, "77\n");
    check_key("a map with one activity: its binding", 1, "VolumeUp", RF_API_OK, "1", "VolUp");

    /* 4. The number keys: numpadDevice, an explicit binding before it, numpadDisabled */
    const char *np_map =
        "{\"activities\":{"
        "\"10\":{\"numpadDevice\":\"42\",\"Number1\":" BTN("9", "Override1") "},"
        "\"20\":{\"numpadDevice\":\"43\",\"numpadDisabled\":true},"
        "\"30\":{}"
        "}}";
    set_map(np_map, "10\n");
    check_key("numpadDevice: Number5 to its command \"5\"", 1, "Number5", RF_API_OK, "42", "5");
    check_key("numpadDevice: NumberPlus to its \"Dash\"", 1, "NumberPlus", RF_API_OK, "42", "Dash");
    check_key("an explicit Number1 before numpadDevice", 1, "Number1", RF_API_OK, "9", "Override1");
    check_key("numpadDevice without that command: unbound", 1, "Number7", RF_API_UNBOUND, NULL, NULL);
    set_map(np_map, "20\n");
    check_key("numpadDisabled: Number5 unbound, nothing sent", 1, "Number5", RF_API_UNBOUND, NULL, NULL);
    /* a channel number is sent as its digits, one key each: "105" */
    set_map(np_map, "10\n");
    write_file(s_devs_path, "{\"devices\":[{\"id\":\"42\",\"commands\":[{\"name\":\"0\"},{\"name\":\"1\"},"
                            "{\"name\":\"5\"}]}]}");
    rf_keymap_invalidate_devices_cache();
    const char *digits[] = { "Number1", "Number0", "Number5" };
    const char *want_digit[] = { "Override1", "0", "5" };
    int digits_ok = 1;
    for (int i = 0; i < 3; i++) {
        s_posts = 0;
        if (rf_keymap_api_key(1, digits[i], "tap", &r) != RF_API_OK || r.kind != RF_KEY_COMMAND ||
            strcmp(r.cmd, want_digit[i]) != 0 || s_posts != 0) digits_ok = 0;
    }
    expect(digits_ok, "\"105\" as Number1, Number0, Number5: each digit resolved as its key");

    /* 5. The layer: a layer_toggle key through the API turns it, the layer's keys come first */
    char lact0[32], lname0[24];
    const char *layer_map =
        "{\"activities\":{"
        "\"1\":{\"DirectionUp\":" BTN("2", "Up") ",\"Select\":" BTN("2", "Select") ","
               "\"Guide\":{\"action\":\"layer_toggle\",\"on\":{\"deviceId\":\"3\",\"command\":\"Green\"},"
                                                  "\"off\":{\"deviceId\":\"3\",\"command\":\"Blue\"}},"
               "\"Menu\":{\"action\":\"layer_toggle\"},"
               "\"Red\":{\"action\":\"layer_toggle\",\"layer\":\"nope\"},"
               "\"Yellow\":{\"action\":\"layer_toggle\",\"layer\":\"movies\"}},"
        "\"2\":{}"
        "},\"layers\":{\"1\":{\"DirectionUp\":" BTN("3", "DirectionUp") ",\"Back\":" BTN("3", "Return") "},"
        "\"movies\":{\"Back\":" BTN("3", "Stop") "}}}";
    set_map(layer_map, "1\n");
    check_key("layer off: the activity's arrow", 1, "DirectionUp", RF_API_OK, "2", "Up");
    check_key("layer off: a key only the layer binds is unbound", 1, "Back", RF_API_UNBOUND, NULL, NULL);
    cJSON *keys = rf_keymap_api_keys(1, &why);
    expect(keys && !keys_have(keys, "Back") && keys_have(keys, "Guide") &&
           cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(keys, "layer")),
           "key list with the layer off: no Back, layer null");
    expect(keys && keys_have(keys, "Yellow") && !keys_have(keys, "Red"),
           "a key naming a layer the map has is listed, one naming a layer it lacks is not");
    cJSON_Delete(keys);
    check_key("a key naming a layer the map lacks: unbound, as the list says", 1, "Red", RF_API_UNBOUND, NULL, NULL);
    expect(rf_keymap_layer_active(1, lact0, sizeof(lact0), lname0, sizeof(lname0)) == 0, "and no layer turned on");
    check_key("Guide turns the layer on and hands back its on command", 1, "Guide", RF_API_OK, "3", "Green");
    char lact[32], lname[24];
    expect(rf_keymap_layer_active(1, lact, sizeof(lact), lname, sizeof(lname)) == 1, "the layer is on");
    check_key("layer on: the layer's arrow", 1, "DirectionUp", RF_API_OK, "3", "DirectionUp");
    check_key("layer on: a key only the layer binds", 1, "Back", RF_API_OK, "3", "Return");
    check_key("layer on: a key the layer lacks is the activity's", 1, "Select", RF_API_OK, "2", "Select");
    keys = rf_keymap_api_keys(1, &why);
    expect(keys && keys_have(keys, "Back") && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(keys, "layer")),
           "key list with the layer on: Back, and the layer named");
    cJSON_Delete(keys);
    check_key("Guide again: the off command, layer off", 1, "Guide", RF_API_OK, "3", "Blue");
    expect(rf_keymap_layer_active(1, lact, sizeof(lact), lname, sizeof(lname)) == 0, "the layer is off");
    s_posts = 0;
    expect(rf_keymap_api_key(1, "Menu", "tap", &r) == RF_API_OK && r.kind == RF_KEY_LAYER && s_posts == 0,
           "a layer_toggle with no command: kind layer, nothing sent");
    rf_keymap_layer_set(1, 0, NULL);

    /* 5b. A layer key while an activity switch is under way: bound (listed), but the layer does not
       turn yet. ok with kind none, not unbound: a client falls back on another key after unbound */
    write_file(s_state_path, "starting\n");
    write_file(s_target_path, "2\n");
    keys = rf_keymap_api_keys(1, &why);
    expect(keys && keys_have(keys, "Guide"), "during a switch the key list still has the layer key Guide");
    cJSON_Delete(keys);
    s_posts = 0;
    rf_api_reason_t sw = rf_keymap_api_key(1, "Guide", "tap", &r);
    printf("    (Guide during a switch: reason=%s kind=%s dev=%s cmd=%s)\n", rf_api_reason_str(sw), rf_key_kind_str(r.kind),
           r.dev, r.cmd);
    expect(sw == RF_API_OK && r.kind == RF_KEY_NONE && !r.dev[0] && !r.cmd[0] && s_posts == 0,
           "Guide during a switch: ok, kind none, nothing sent (not unbound)");
    expect(rf_keymap_layer_active(1, lact, sizeof(lact), lname, sizeof(lname)) == 0, "and the layer stays off");
    sw = rf_keymap_api_key(1, "Menu", "press", &r);
    expect(sw == RF_API_OK && r.kind == RF_KEY_NONE, "a layer key's press during a switch: ok, kind none");
    rf_keymap_api_key(1, "Menu", "release", &r);
    write_file(s_state_path, "running\n");
    unlink(s_target_path);
    check_key("the switch done: Guide turns the layer on", 1, "Guide", RF_API_OK, "3", "Green");
    rf_keymap_layer_set(1, 0, NULL);

    /* 6. Keys that are not a device command: their kind comes back, nothing is asked for */
    const char *kinds_map =
        "{\"activities\":{"
        "\"10\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"20\"},"
                "\"Blue\":{\"action\":\"activity_stop\"},"
                "\"Info\":{\"type\":\"help\"},"
                "\"Yellow\":{\"action\":\"sleep_timer\",\"minutes\":30},"
                "\"Green\":{\"action\":\"sleep_timer\"}},"
        "\"20\":{},"
        "\"-1\":{\"Info\":{\"type\":\"help\"},\"Blue\":{\"action\":\"activity_stop\"},"
                "\"Exit\":{\"action\":\"layer_toggle\"}}"
        "}}";
    set_map(kinds_map, "10\n");
    keys = rf_keymap_api_keys(1, &why);
    expect(keys && keys_have(keys, "Exit"), "an activity runs: the \"-1\" layer key Exit is listed");
    cJSON_Delete(keys);
    check_kind("activity_start: kind and activity, not started here", "Red", "tap", RF_API_OK, RF_KEY_ACTIVITY_START, &r);
    expect(strcmp(r.activity, "20") == 0, "and the result names it");
    check_kind("activity_stop: kind, not stopped here", "Blue", "tap", RF_API_OK, RF_KEY_ACTIVITY_STOP, &r);
    check_kind("help: kind, not asked here", "Info", "tap", RF_API_OK, RF_KEY_HELP, &r);
    check_kind("sleep_timer 30: kind, not set here", "Yellow", "tap", RF_API_OK, RF_KEY_SLEEP_TIMER, &r);
    expect(r.sleep_minutes == 30, "and the result has its minutes");
    check_key("sleep_timer without minutes (the remote's screen): unbound", 1, "Green", RF_API_UNBOUND, NULL, NULL);
    check_kind("PowerOffActivity with no binding: stop", "PowerOffActivity", "tap", RF_API_OK, RF_KEY_ACTIVITY_STOP, &r);
    set_map(kinds_map, "-1\n");
    check_kind("nothing running: PowerOffActivity has nothing to stop (no_activity)", "PowerOffActivity", "tap",
               RF_API_NO_ACTIVITY, RF_KEY_NONE, &r);
    check_kind("nothing running: a \"-1\" Help binding has nothing to repair (no_activity)", "Info", "tap",
               RF_API_NO_ACTIVITY, RF_KEY_NONE, &r);
    check_kind("nothing running: a \"-1\" stop binding (no_activity)", "Blue", "tap", RF_API_NO_ACTIVITY, RF_KEY_NONE, &r);
    check_kind("nothing running: a \"-1\" layer key (no_activity)", "Exit", "tap", RF_API_NO_ACTIVITY, RF_KEY_NONE, &r);
    keys = rf_keymap_api_keys(1, &why);
    expect(keys && !keys_have(keys, "Info") && !keys_have(keys, "Blue") && !keys_have(keys, "PowerOffActivity") &&
           !keys_have(keys, "Exit"),
           "and the key list with nothing running has none of them");
    cJSON_Delete(keys);

    /* 6b. Press, hold, release: a hold or release acts on the key a press left held, and only
       then; without one it runs nothing and refuses nothing */
    set_map(one_act, "10\n");
    check_kind("a release with nothing held: ok, nothing", "VolumeUp", "release", RF_API_OK, RF_KEY_NONE, &r);
    check_kind("a hold with nothing held: ok, nothing", "VolumeUp", "hold", RF_API_OK, RF_KEY_NONE, &r);
    check_kind("an unbound key's release: ok, nothing (not unbound)", "ChannelUp", "release", RF_API_OK, RF_KEY_NONE, &r);
    check_key("press: the command", 1, "VolumeUp", RF_API_OK, "1", "VolUp");
    s_posts = 0;
    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "VolUp") == 0, "press: held");
    expect(rf_keymap_api_key(1, "VolumeUp", "hold", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "VolUp") == 0, "hold: the held command again");
    expect(rf_keymap_api_key(1, "VolumeUp", "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "VolUp") == 0 && s_posts == 0, "release: the held command's release, nothing sent here");
    check_kind("a second release: nothing held any more", "VolumeUp", "release", RF_API_OK, RF_KEY_NONE, &r);
    set_map(kinds_map, "10\n");
    check_kind("press of an activity key: its kind", "Red", "press", RF_API_OK, RF_KEY_ACTIVITY_START, &r);
    check_kind("its release: nothing (the start is not asked twice)", "Red", "release", RF_API_OK, RF_KEY_NONE, &r);
    check_kind("an activity key's hold after its press: nothing", "Red", "press", RF_API_OK, RF_KEY_ACTIVITY_START, &r);
    check_kind("  (the hold)", "Red", "hold", RF_API_OK, RF_KEY_NONE, &r);

    /* 6c. A late release (more than 2 s after the last press or hold): it still sends the release
       of the command the press stored, with its commandId, transport, plugin and value, even after
       the activity changed, up to 10 s (HW_HOLD_MAX_MS) after the press or its last hold; an older
       one sends nothing (hub_btstack released the key by itself, and a Bluetooth release would end
       another key held by then). A late hold repeats nothing, nor does any hold after it until the
       next press, and it leaves the press for its release. */
    const char *late_map =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\",\"commandId\":\"c7\",\"transport\":\"bt\","
                              "\"plugin\":\"p7\",\"value\":5},"
                "\"Red\":{\"action\":\"activity_start\",\"activityId\":\"20\"}},"
        "\"20\":{\"VolumeUp\":" BTN("2", "OtherVolUp") "}"
        "}}";
#define LATE_FIELDS(r) (strcmp((r).dev, "1") == 0 && strcmp((r).cmd, "VolUp") == 0 && strcmp((r).cmd_id, "c7") == 0 && \
                        strcmp((r).tr, "bt") == 0 && strcmp((r).plug, "p7") == 0 && strcmp((r).value, "5") == 0)
    set_map(late_map, "10\n");
    s_now_ms = 100000;
    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND && LATE_FIELDS(r),
           "late: press at t");
    s_now_ms += 2500;
    s_posts = 0;
    expect(rf_keymap_api_key(1, "VolumeUp", "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           LATE_FIELDS(r) && s_posts == 0,
           "a release 2.5 s after the press: the held command's release, commandId, transport, plugin, value");
    check_kind("and the press is over: a second release, nothing", "VolumeUp", "release", RF_API_OK, RF_KEY_NONE, &r);

    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK && strcmp(r.cmd, "VolUp") == 0,
           "late: press in activity 10");
    write_file(s_act_path, "20\n");
    s_now_ms += 2500;
    expect(rf_keymap_api_key(1, "VolumeUp", "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND && LATE_FIELDS(r),
           "activity 20 by the late release: the command the press stored, all its fields, not 20's binding");
    write_file(s_act_path, "10\n");

    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK && strcmp(r.cmd, "VolUp") == 0, "late: press");
    s_now_ms += 1500;
    expect(rf_keymap_api_key(1, "VolumeUp", "hold", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND,
           "a hold 1.5 s after the press repeats the command");
    s_now_ms += 2500;
    check_kind("a hold 2.5 s after the last hold: nothing", "VolumeUp", "hold", RF_API_OK, RF_KEY_NONE, &r);
    s_now_ms += 1000;
    check_kind("nor a hold 1 s after that late hold: the repeats are over until the next press", "VolumeUp", "hold",
               RF_API_OK, RF_KEY_NONE, &r);
    expect(rf_keymap_api_key(1, "VolumeUp", "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND && LATE_FIELDS(r),
           "the release after late holds: the command's release");

    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK, "bound: press");
    s_now_ms += 9000;
    expect(rf_keymap_api_key(1, "VolumeUp", "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND && LATE_FIELDS(r),
           "a release 9 s after the press: the command's release");
    expect(rf_keymap_api_key(1, "VolumeUp", "press", &r) == RF_API_OK, "bound: press again");
    s_now_ms += 11000;
    check_kind("a release 11 s after the press (past HW_HOLD_MAX_MS): nothing", "VolumeUp", "release", RF_API_OK,
               RF_KEY_NONE, &r);
    expect(!r.dev[0] && !r.cmd[0], "and no command handed back");
    check_kind("and the press is forgotten: a second release, nothing", "VolumeUp", "release", RF_API_OK, RF_KEY_NONE, &r);

    check_kind("press of an activity key", "Red", "press", RF_API_OK, RF_KEY_ACTIVITY_START, &r);
    s_now_ms += 2500;
    check_kind("its late release: nothing (the press sent no command)", "Red", "release", RF_API_OK, RF_KEY_NONE, &r);
    s_now_ms = 0;

    /* 6d. A long key name (the API takes up to 63 bytes): its press is held under the whole name,
       so its hold and release find it (a 31-byte field cut it, and the release found nothing) */
#define LONG_KEY "ZoomToTheWidestPictureModeOfTheScreenNow"
#define LONGEST_KEY "Key456789012345678901234567890123456789012345678901234567890123"
    set_map("{\"activities\":{\"10\":{\"" LONG_KEY "\":" BTN("1", "Zoom") ",\"" LONGEST_KEY "\":" BTN("1", "Max") "}}}",
            "10\n");
    expect(strlen(LONG_KEY) == 40 && strlen(LONGEST_KEY) == 63, "(the names are 40 and 63 bytes)");
    expect(rf_keymap_api_key(1, LONG_KEY, "press", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "Zoom") == 0, "a 40-byte key name: press");
    expect(rf_keymap_api_key(1, LONG_KEY, "hold", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "Zoom") == 0, "its hold repeats the command");
    expect(rf_keymap_api_key(1, LONG_KEY, "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "Zoom") == 0, "its release sends the command's release");
    expect(rf_keymap_api_key(1, LONGEST_KEY, "press", &r) == RF_API_OK && strcmp(r.cmd, "Max") == 0 &&
           rf_keymap_api_key(1, LONGEST_KEY, "release", &r) == RF_API_OK && r.kind == RF_KEY_COMMAND &&
           strcmp(r.cmd, "Max") == 0, "a 63-byte name (the longest): press and release");
    expect(rf_keymap_api_key(1, LONGEST_KEY "4", "tap", &r) == RF_API_BAD_REQUEST, "a 64-byte name: bad_request");

    /* 7. Only the press: a longPress or doublePress is never run */
    const char *stages_map =
        "{\"activities\":{"
        "\"10\":{\"Exit\":{\"longPress\":" BTN("5", "LongExit") "},"
                "\"Back\":{\"deviceId\":\"5\",\"command\":\"Back\",\"longPress\":" BTN("5", "Home") ","
                          "\"doublePress\":" BTN("5", "Menu") "}},"
        "\"20\":{}"
        "}}";
    set_map(stages_map, "10\n");
    check_key("a key with only a longPress: unbound, its long command not sent", 1, "Exit", RF_API_UNBOUND, NULL, NULL);
    check_key("a key with a press, longPress and doublePress: the press", 1, "Back", RF_API_OK, "5", "Back");

    /* 8. Favorites: by label, ASCII case ignored, the first of two equal labels; only the running
       activity's own list (no fallback) */
    const char *fav_map =
        "{\"activities\":{"
        "\"10\":{\"favoritesEnabled\":true,\"favorites\":["
                 "{\"label\":\"BBC One\",\"icon\":\"bbc.png\",\"deviceId\":\"7\",\"command\":\"Ch101\"},"
                 "{\"label\":\"bbc one\",\"deviceId\":\"7\",\"command\":\"Ch999\"},"
                 "{\"label\":\"Netflix\",\"action\":\"activity_start\",\"activityId\":\"20\"},"
                 "{\"label\":\"Empty\"}]},"
        "\"20\":{\"favorites\":[{\"label\":\"Arte\",\"deviceId\":\"8\",\"command\":\"Ch7\"}]},"
        "\"-1\":{\"favorites\":[{\"label\":\"OffFav\",\"deviceId\":\"9\",\"command\":\"X\"}]}"
        "}}";
    set_map(fav_map, "10\n");
    check_fav("favorite by its label", "BBC One", RF_API_OK, "7", "Ch101");
    check_fav("case ignored, and the first of two equal labels", "BBC ONE", RF_API_OK, "7", "Ch101");
    check_fav("a label the running activity does not have: unknown_favorite", "Arte", RF_API_UNKNOWN_FAVORITE, NULL, NULL);
    check_fav("no fallback to \"-1\"'s favorites", "OffFav", RF_API_UNKNOWN_FAVORITE, NULL, NULL);
    check_fav("a favorite that runs nothing: unbound", "Empty", RF_API_UNBOUND, NULL, NULL);
    s_posts = 0;
    expect(rf_keymap_api_favorite(1, "netflix", &r) == RF_API_OK && r.kind == RF_KEY_ACTIVITY_START &&
           strcmp(r.activity, "20") == 0 && s_posts == 0,
           "a favorite that starts an activity: kind activity_start, not started here");
    set_map(fav_map, "-1\n");
    check_fav("nothing running: no_activity", "BBC One", RF_API_NO_ACTIVITY, NULL, NULL);
    /* a favorite that toggles a layer, during an activity switch: ok, kind none (as a key) */
    set_map("{\"activities\":{\"10\":{\"favorites\":[{\"label\":\"Layer\",\"action\":\"layer_toggle\"}]},\"20\":{}},"
            "\"layers\":{\"10\":{}}}", "10\n");
    write_file(s_state_path, "starting\n");
    write_file(s_target_path, "20\n");
    s_posts = 0;
    expect(rf_keymap_api_favorite(1, "Layer", &r) == RF_API_OK && r.kind == RF_KEY_NONE && s_posts == 0,
           "a layer favorite during a switch: ok, kind none (not unbound)");
    write_file(s_state_path, "running\n");
    unlink(s_target_path);
    expect(rf_keymap_api_favorite(1, "Layer", &r) == RF_API_OK && r.kind == RF_KEY_LAYER,
           "the switch done: the layer favorite turns the layer");
    rf_keymap_layer_set(1, 0, NULL);

    set_map(fav_map, "10\n");
    cJSON *favs = rf_keymap_api_favorites(1, NULL, &why);
    cJSON *list = favs ? cJSON_GetObjectItemCaseSensitive(favs, "favorites") : NULL;
    cJSON *f0 = cJSON_GetArrayItem(list, 0);
    expect(favs && why == RF_API_OK && cJSON_GetArraySize(list) == 4 &&
           strcmp(cJSON_GetObjectItemCaseSensitive(favs, "activity")->valuestring, "10") == 0 &&
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(favs, "enabled")) &&
           strcmp(cJSON_GetObjectItemCaseSensitive(f0, "label")->valuestring, "BBC One") == 0 &&
           strcmp(cJSON_GetObjectItemCaseSensitive(f0, "icon")->valuestring, "bbc.png") == 0 &&
           strcmp(cJSON_GetObjectItemCaseSensitive(f0, "command")->valuestring, "Ch101") == 0,
           "favorite list of the running activity: activity, enabled, the four in order");
    cJSON_Delete(favs);
    favs = rf_keymap_api_favorites(1, "20", &why);
    list = favs ? cJSON_GetObjectItemCaseSensitive(favs, "favorites") : NULL;
    expect(favs && cJSON_GetArraySize(list) == 1 && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(favs, "enabled")),
           "favorite list of another activity (activity=20): its one, not enabled on the remote");
    cJSON_Delete(favs);
    favs = rf_keymap_api_favorites(1, "55", &why);
    list = favs ? cJSON_GetObjectItemCaseSensitive(favs, "favorites") : NULL;
    expect(favs && cJSON_IsArray(list) && cJSON_GetArraySize(list) == 0, "an activity with no favorites: an empty list");
    cJSON_Delete(favs);
    set_map(fav_map, "-1\n");
    expect(rf_keymap_api_favorites(1, NULL, &why) == NULL && why == RF_API_NO_ACTIVITY,
           "favorite list with nothing running: no_activity");

    /* 9. The key list: what a press would run now, sorted */
    const char *list_map =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":" BTN("1", "VolUp") ",\"Mute\":{},\"Exit\":{\"longPress\":" BTN("5", "L") "},"
                "\"PowerOffActivity\":{\"longPress\":" BTN("5", "LongOff") "},"
                "\"numpadDevice\":\"42\",\"Red\":{\"action\":\"activity_start\",\"activityId\":\"20\"}},"
        "\"20\":{},"
        "\"-1\":{\"ChannelUp\":" BTN("2", "ChUp") ",\"VolumeUp\":" BTN("2", "OffVol") "}"
        "}}";
    set_map(list_map, "10\n");
    keys = rf_keymap_api_keys(1, &why);
    cJSON *karr = keys ? cJSON_GetObjectItemCaseSensitive(keys, "keys") : NULL;
    int sorted = 1;
    for (int i = 1; i < cJSON_GetArraySize(karr); i++) {
        if (strcmp(cJSON_GetArrayItem(karr, i - 1)->valuestring, cJSON_GetArrayItem(karr, i)->valuestring) >= 0) sorted = 0;
    }
    expect(keys && why == RF_API_OK && keys_have(keys, "VolumeUp") && keys_have(keys, "ChannelUp") &&
           keys_have(keys, "Red") && keys_have(keys, "Number5") && keys_have(keys, "PowerOffActivity") /* long only */ &&
           !keys_have(keys, "Mute") && !keys_have(keys, "Exit") && !keys_have(keys, "Number7") &&
           !keys_have(keys, "numpadDevice") && sorted,
           "key list: own, fallback, numpad and Off keys; no empty, long-only or unknown-digit key; sorted");
    cJSON_Delete(keys);

    /* 9b. The key list with detail: each listed key's binding, in the fields of the key's answer
       (POST /api/activity-key), with longPress and doublePress; only the listed keys */
    const char *detail_map =
        "{\"activities\":{"
        "\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolUp\",\"commandId\":\"c1\",\"transport\":\"ip\","
                              "\"plugin\":\"p1\",\"value\":5,"
                              "\"longPress\":{\"action\":\"sleep_timer\",\"minutes\":15},"
                              "\"doublePress\":{\"action\":\"sleep_timer\"}},"
                "\"Red\":{\"action\":\"activity_start\",\"activityId\":\"20\"},"
                "\"Blue\":{\"action\":\"poweroff\"},"
                "\"Info\":{\"type\":\"help\"},"
                "\"Yellow\":{\"action\":\"sleep_timer\",\"minutes\":30},"
                "\"Guide\":{\"action\":\"layer_toggle\",\"layer\":\"movies\","
                           "\"on\":{\"deviceId\":\"3\",\"command\":\"Green\"},\"off\":{\"deviceId\":\"3\",\"command\":\"Blue\"}},"
                "\"Menu\":{\"action\":\"layer_toggle\"},"
                "\"PowerOffActivity\":{\"longPress\":" BTN("5", "LongOff") "},"
                "\"Mute\":{\"longPress\":" BTN("5", "L") "},"
                "\"numpadDevice\":\"42\"},"
        "\"20\":{\"VolumeUp\":" BTN("2", "Vol20") ",\"Back\":" BTN("2", "Back20") "},"
        "\"-1\":{\"ChannelUp\":" BTN("2", "ChUp") "}"
        "},\"layers\":{\"movies\":{\"Back\":" BTN("3", "Stop") "}}}";
    write_file(s_devs_path, "{\"devices\":[{\"id\":\"42\",\"commands\":[{\"name\":\"5\"}]}]}");
    rf_keymap_invalidate_devices_cache();
    set_map(detail_map, "10\n");
    keys = rf_keymap_api_keys_ex(1, NULL, 1, &why);
    cJSON *bnd = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
    char *ktxt = keys ? cJSON_PrintUnformatted(keys) : NULL;
    printf("    (detail: %s)\n", ktxt ? ktxt : "NULL");
    free(ktxt);
    #define BK(k) cJSON_GetObjectItemCaseSensitive(bnd, k)
    #define BS(o, f) (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(o, f)) ? cJSON_GetObjectItemCaseSensitive(o, f)->valuestring : "")
    #define BN(o, f) (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(o, f)) ? cJSON_GetObjectItemCaseSensitive(o, f)->valueint : -99)
    expect(keys && cJSON_IsObject(bnd) && cJSON_GetArraySize(bnd) == cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(keys, "keys")),
           "detail: one binding for each listed key");
    cJSON *bv = BK("VolumeUp");
    expect(strcmp(BS(bv, "kind"), "command") == 0 && strcmp(BS(bv, "deviceId"), "1") == 0 &&
           strcmp(BS(bv, "command"), "VolUp") == 0 && strcmp(BS(bv, "commandId"), "c1") == 0 &&
           strcmp(BS(bv, "transport"), "ip") == 0 && strcmp(BS(bv, "plugin"), "p1") == 0 && BN(bv, "value") == 5,
           "detail: a command with commandId, transport, plugin and value");
    cJSON *lp = cJSON_GetObjectItemCaseSensitive(bv, "longPress");
    expect(strcmp(BS(lp, "kind"), "sleep_timer") == 0 && BN(lp, "minutes") == 15 &&
           !cJSON_GetObjectItemCaseSensitive(bv, "doublePress"),
           "detail: its longPress nested; a doublePress that runs nothing (sleep_timer without minutes) left out");
    expect(strcmp(BS(BK("Red"), "kind"), "activity_start") == 0 && strcmp(BS(BK("Red"), "activity"), "20") == 0,
           "detail: activity_start and its activity");
    expect(strcmp(BS(BK("Blue"), "kind"), "activity_stop") == 0, "detail: poweroff is activity_stop");
    expect(strcmp(BS(BK("Info"), "kind"), "help") == 0, "detail: help");
    expect(strcmp(BS(BK("Yellow"), "kind"), "sleep_timer") == 0 && BN(BK("Yellow"), "minutes") == 30,
           "detail: sleep_timer and its minutes");
    expect(strcmp(BS(BK("Guide"), "kind"), "layer") == 0 && strcmp(BS(BK("Guide"), "layer"), "movies") == 0 &&
           strcmp(BS(BK("Guide"), "deviceId"), "3") == 0 && strcmp(BS(BK("Guide"), "command"), "Green") == 0,
           "detail: a layer_toggle is layer, with its layer and the on command (layer off)");
    expect(strcmp(BS(BK("Menu"), "kind"), "layer") == 0 && !cJSON_GetObjectItemCaseSensitive(BK("Menu"), "command") &&
           !cJSON_GetObjectItemCaseSensitive(BK("Menu"), "layer"),
           "detail: a layer_toggle with no layer and no command: kind layer only");
    cJSON *off = BK("PowerOffActivity");
    expect(strcmp(BS(off, "kind"), "activity_stop") == 0 &&
           strcmp(BS(cJSON_GetObjectItemCaseSensitive(off, "longPress"), "command"), "LongOff") == 0,
           "detail: Off bound to a long press only: activity_stop, and the longPress");
    expect(!BK("Mute") && strcmp(BS(BK("ChannelUp"), "command"), "ChUp") == 0,
           "detail: a key with a long press only is not listed; a \"-1\" key is");
    expect(strcmp(BS(BK("Number5"), "kind"), "command") == 0 && strcmp(BS(BK("Number5"), "deviceId"), "42") == 0 &&
           strcmp(BS(BK("Number5"), "command"), "5") == 0 && !BK("Number7"),
           "detail: a number key through numpadDevice");
    s_posts = 0;
    expect(rf_keymap_layer_active(1, lact, sizeof(lact), lname, sizeof(lname)) == 0 && s_posts == 0,
           "detail turns no layer and asks for nothing");
    cJSON_Delete(keys);
    keys = rf_keymap_api_keys_ex(1, NULL, 0, &why);
    expect(keys && !cJSON_GetObjectItemCaseSensitive(keys, "bindings"), "without detail: no bindings");
    cJSON_Delete(keys);

    /* the layer on: the layer's keys, and the layer key's binding names the off command */
    check_key("Guide turns the movies layer on", 1, "Guide", RF_API_OK, "3", "Green");
    keys = rf_keymap_api_keys_ex(1, NULL, 1, &why);
    bnd = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
    expect(strcmp(BS(BK("Back"), "command"), "Stop") == 0 && strcmp(BS(BK("Guide"), "command"), "Blue") == 0 &&
           strcmp(BS(keys, "layer"), "movies") == 0,
           "detail with the layer on: the layer's Back, and Guide's off command");
    cJSON_Delete(keys);

    /* another activity (activity=20): its keys as they would be once it runs, no layer, and the
       running activity's layer stays on */
    keys = rf_keymap_api_keys_ex(1, "20", 1, &why);
    bnd = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
    expect(keys && strcmp(BS(keys, "activity"), "20") == 0 &&
           cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(keys, "layer")) &&
           strcmp(BS(BK("VolumeUp"), "command"), "Vol20") == 0 && strcmp(BS(BK("Back"), "command"), "Back20") == 0 &&
           strcmp(BS(BK("ChannelUp"), "command"), "ChUp") == 0 && !BK("Red") &&
           strcmp(BS(BK("PowerOffActivity"), "kind"), "activity_stop") == 0,
           "activity=20: its own keys, the \"-1\" ones and Off, layer null");
    cJSON_Delete(keys);
    expect(rf_keymap_layer_active(1, lact, sizeof(lact), lname, sizeof(lname)) == 1 && strcmp(lname, "movies") == 0,
           "and the running activity's layer is still on");
    keys = rf_keymap_api_keys_ex(1, "10", 0, &why);
    expect(keys && strcmp(BS(keys, "layer"), "movies") == 0 && keys_have(keys, "Back"),
           "activity= the running one: as without it (the layer on)");
    cJSON_Delete(keys);
    rf_keymap_layer_set(1, 0, NULL);
    set_map(detail_map, "-1\n");
    keys = rf_keymap_api_keys_ex(1, "20", 1, &why);
    bnd = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
    expect(keys && strcmp(BS(keys, "activity"), "20") == 0 && strcmp(BS(BK("VolumeUp"), "command"), "Vol20") == 0 &&
           BK("PowerOffActivity"),
           "nothing running, activity=20: the keys it would have");
    cJSON_Delete(keys);
    keys = rf_keymap_api_keys_ex(1, NULL, 1, &why);
    bnd = keys ? cJSON_GetObjectItemCaseSensitive(keys, "bindings") : NULL;
    expect(keys && strcmp(BS(keys, "activity"), "-1") == 0 && strcmp(BS(BK("ChannelUp"), "command"), "ChUp") == 0 &&
           !BK("PowerOffActivity") && !BK("VolumeUp"),
           "nothing running: the \"-1\" keys only, no Off");
    cJSON_Delete(keys);
    #undef BK
    #undef BS
    #undef BN

    /* 10. A slot with no remote paired reloads its map when the file changes; a paired one keeps
       the pushed map until the next push */
    write_file(s_act_path, "10\n");
    write_file(s_map3_path, one_act);
    rf_keymap_invalidate_map(3);
    check_key("slot 3 (no remote): its map", 3, "VolumeUp", RF_API_OK, "1", "VolUp");
    write_file(s_map3_path, "{\"activities\":{\"10\":{\"VolumeUp\":" BTN("6", "NewVol") "}}}");
    check_key("slot 3: a map saved since is read without a push", 3, "VolumeUp", RF_API_OK, "6", "NewVol");
    /* a press held on slot 3, then its map removed: the release still sends the stored command
       (it needs no map), and only a key with nothing held is no_map */
    expect(rf_keymap_api_key(3, "VolumeUp", "press", &r) == RF_API_OK && strcmp(r.cmd, "NewVol") == 0, "slot 3: press");
    unlink(s_map3_path);
    rf_api_reason_t nm = rf_keymap_api_key(3, "VolumeUp", "release", &r);
    printf("    (release after the map went: reason=%s kind=%s cmd=%s)\n", rf_api_reason_str(nm), rf_key_kind_str(r.kind), r.cmd);
    expect(nm == RF_API_OK && r.kind == RF_KEY_COMMAND && strcmp(r.dev, "6") == 0 && strcmp(r.cmd, "NewVol") == 0,
           "slot 3, map removed since the press: the release sends the stored command");
    expect(rf_keymap_api_key(3, "VolumeUp", "release", &r) == RF_API_NO_MAP, "a release with nothing held and no map: no_map");
    write_file(s_map3_path, one_act);
    set_map(one_act, "10\n");
    check_key("slot 1 (a paired remote): its map", 1, "VolumeUp", RF_API_OK, "1", "VolUp");
    write_file(s_map_path, "{\"activities\":{\"10\":{\"VolumeUp\":" BTN("6", "NewVol") "}}}");
    check_key("slot 1: keeps the pushed map until the next push", 1, "VolumeUp", RF_API_OK, "1", "VolUp");

    /* 11. The remote's own key path is unchanged: it sends the command itself */
    rf_keymap_invalidate_map(1);
    s_last_irsend[0] = '\0';
    dispatch_remote_button(1, "VolumeUp", "press", NULL);
    expect(strstr(s_last_irsend, "\"deviceId\":\"6\",\"command\":\"NewVol\"") != NULL,
           "a remote's key still sends its command (/api/ir-send)");

    unlink(s_devs_path);
    unlink(s_map_path);
    unlink(s_map3_path);
    unlink(s_act_path);
    unlink(s_state_path);
    unlink(s_switches_path);
    unlink(s_target_path);
    rmdir(s_dir);
    if (failures) {
        printf("[-] test_rf_keymap_api: %d check(s) failed\n", failures);
        return 1;
    }
    printf("[+] test_rf_keymap_api passed\n");
    return 0;
}
