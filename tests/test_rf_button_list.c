/* rf_build_button_list(): what the config push sends a remote in activity mode (#96) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rf_button_list.h"
#include "rf_proto.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static rf_button_entry_t g_out[RF_BUTTON_LIST_MAX + 8];

/* A slot map from a JSON string: the activities object under "activities", as the config push
 * passes the map (a string that already names "activities" is kept as it is) */
static cJSON *acts(const char *json) {
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        printf("bad JSON in test\n");
        exit(2);
    }
    if (cJSON_GetObjectItemCaseSensitive(root, "activities")) return root;
    cJSON *map = cJSON_CreateObject();
    cJSON_AddItemToObject(map, "activities", root);
    return map;
}

/* An older flat map: no "activities" object, the activities are its top-level entries */
static cJSON *flat(const char *json) {
    cJSON *root = cJSON_Parse(json);
    if (!root) {
        printf("bad JSON in test\n");
        exit(2);
    }
    return root;
}

/* an activity with n hard keys mapped to device commands, plus extra members */
static char *hard_activity(const char *id, int n, const char *extra) {
    static char buf[16384];
    int w = snprintf(buf, sizeof(buf), "\"%s\":{", id);
    for (int i = 0; i < n; i++) {
        w += snprintf(buf + w, sizeof(buf) - (size_t)w, "%s\"Key%02d\":{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"3\",\"command\":\"C%d\"}",
                      i ? "," : "", i, i);
    }
    if (extra && extra[0]) w += snprintf(buf + w, sizeof(buf) - (size_t)w, "%s%s", n ? "," : "", extra);
    snprintf(buf + w, sizeof(buf) - (size_t)w, "}");
    return buf;
}

static void test_issue96(void) {
    printf("#96: an activity with many hard keys, on-screen buttons for Off / Idle\n");
    char json[20000];
    snprintf(json, sizeof(json), "{%s,\"-1\":{\"screen_buttons\":[{\"label\":\"A\"},{\"label\":\"B\"},{\"label\":\"C\"},{\"label\":\"D\"},{\"label\":\"E\"}]}}",
             hard_activity("1", 50, "\"PwrOff\":{\"type\":\"command\",\"action\":\"activity_stop\"}"));
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 6, "5 idle buttons and the PwrOff stop key, none of the 50 device-command keys (%d entries)", n);
    CHECK(n == 6 && g_out[0].ctype == 0x00 && g_out[0].atype == 0x03 && strcmp(g_out[0].label, "PwrOff") == 0 && g_out[0].idx == 50,
          "PwrOff first, as a stop key (its position in the activity's map, %d)", n == 6 ? g_out[0].idx : -1);
    int idle = n == 6;
    for (int i = 1; i < 6 && i < n; i++) {
        if (g_out[i].ctype != 0x01 || strcmp(g_out[i].ctx, "-1") != 0 || g_out[i].idx != i - 1) idle = 0;
    }
    CHECK(idle, "then the idle on-screen buttons, under \"-1\", indexed 0..4");
    cJSON_Delete(a);
}

static void test_triggers_with_screen_buttons(void) {
    printf("Start/stop keys of an activity that also has on-screen buttons\n");
    cJSON *a = acts("{\"-1\":{\"screen_buttons\":[{\"label\":\"Netflix\"}],"
                    "\"Menu\":{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"2\",\"command\":\"Home\"},"
                    "\"Red\":{\"type\":\"command\",\"action\":\"activity_start\",\"activityId\":\"11\"}},"
                    "\"11\":{\"screen_buttons\":[{\"label\":\"Guide\"}]}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 4, "two on-screen buttons, the start key, the PwrOff fallback (%d entries)", n);
    CHECK(n == 4 && g_out[0].atype == 0x02 && strcmp(g_out[0].ctx, "11") == 0 && strcmp(g_out[0].label, "Red") == 0,
          "the start key is sent although the activity has on-screen buttons, targeting activity 11");
    CHECK(n == 4 && g_out[1].atype == 0x03 && strcmp(g_out[1].label, "PwrOff") == 0 && strcmp(g_out[1].ctx, "-1") == 0,
          "no PwrOff in the map: the fallback stop key is added");
    CHECK(n == 4 && strcmp(g_out[2].label, "Netflix") == 0 && strcmp(g_out[3].label, "Guide") == 0 && strcmp(g_out[3].ctx, "11") == 0,
          "then the on-screen buttons of both activities, in map order");
    cJSON_Delete(a);
}

static void test_cap(void) {
    printf("The limit (%d)\n", RF_BUTTON_LIST_MAX);
    size_t cap = 400 * 24 + 4096;
    char *json = (char *)malloc(cap);
    int w = snprintf(json, cap, "{\"10\":{\"screen_buttons\":[");
    for (int i = 0; i < 300; i++) w += snprintf(json + w, cap - (size_t)w, "%s{\"label\":\"B%d\"}", i ? "," : "", i);
    snprintf(json + w, cap - (size_t)w, "],\"PwrOff\":{\"action\":\"activity_stop\"}}}");
    cJSON *a = acts(json);
    free(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    int all_screen = 1;
    for (int i = 0; i < n; i++) if (g_out[i].ctype != 0x01) all_screen = 0;
    int screen = 0;
    for (int i = 0; i < n; i++) if (g_out[i].ctype == 0x01) screen++;
    (void)all_screen;
    CHECK(n == RF_BUTTON_LIST_MAX && screen == RF_BUTTON_LIST_MAX - 1 && g_out[0].atype == 0x03 && strcmp(g_out[0].label, "PwrOff") == 0,
          "300 on-screen buttons: %d of them fit, the PwrOff stop key keeps its place (%d entries)", RF_BUTTON_LIST_MAX - 1, n);
    n = rf_build_button_list(a, g_out, 3, 0, 0);
    CHECK(n == 3 && g_out[0].atype == 0x03, "max is honoured, the stop key still in (%d entries)", n);
    cJSON_Delete(a);
    CHECK(RF_BUTTON_LIST_MAX <= 255, "the limit fits the one-byte entry index");
}

static void test_many_triggers(void) {
    printf("More start/stop keys than the remote keeps\n");
    char json[8192];
    int w = snprintf(json, sizeof(json), "{\"10\":{");
    for (int i = 0; i < 20; i++) w += snprintf(json + w, sizeof(json) - (size_t)w, "%s\"K%d\":{\"action\":\"activity_start\",\"activityId\":\"11\"}", i ? "," : "", i);
    snprintf(json + w, sizeof(json) - (size_t)w, ",\"screen_buttons\":[{\"label\":\"X\"}]}}");
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == RF_BUTTON_TRIGGERS_MAX + 2, "%d start keys sent, plus the PwrOff fallback and the on-screen button (%d entries)", RF_BUTTON_TRIGGERS_MAX, n);
    cJSON_Delete(a);
}

static void test_keymap_spellings(void) {
    printf("The action and target spellings the Hub's key map accepts (rf_keymap.c)\n");
    cJSON *a = acts("{\"10\":{\"Red\":{\"type\":\"command\",\"action\":\"activity_start\",\"targetActivity\":\"11\"},"
                    "\"Music\":{\"type\":\"command\",\"action\":\"change_activity\",\"activityId\":\"12\"},"
                    "\"Green\":{\"type\":\"command\",\"action\":\"activity_start\",\"deviceId\":\"13\"},"
                    "\"PowerOffActivity\":{\"type\":\"command\",\"action\":\"poweroff\"}}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 4, "three start keys and one stop key (%d entries)", n);
    CHECK(n >= 1 && g_out[0].atype == 0x02 && strcmp(g_out[0].label, "Red") == 0 && strcmp(g_out[0].ctx, "11") == 0,
          "targetActivity: Red starts activity 11 (entry: %s -> %s)", n >= 1 ? g_out[0].label : "-", n >= 1 ? g_out[0].ctx : "-");
    CHECK(n >= 2 && g_out[1].atype == 0x02 && strcmp(g_out[1].label, "Music") == 0 && strcmp(g_out[1].ctx, "12") == 0,
          "change_activity: Music starts activity 12");
    CHECK(n >= 3 && g_out[2].atype == 0x02 && strcmp(g_out[2].label, "Green") == 0 && strcmp(g_out[2].ctx, "13") == 0,
          "deviceId as the last target spelling: Green starts activity 13");
    CHECK(n >= 4 && g_out[3].atype == 0x03 && strncmp(g_out[3].label, "PowerOffActivity", sizeof(g_out[3].label) - 1) == 0 && strcmp(g_out[3].ctx, "-1") == 0,
          "poweroff: PowerOffActivity (label cut to %zu characters) is a stop key", sizeof(g_out[3].label) - 1);
    cJSON_Delete(a);
}

static void test_empty(void) {
    printf("No map\n");
    int n = rf_build_button_list(NULL, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 1 && strcmp(g_out[0].label, "PwrOff") == 0 && g_out[0].atype == 0x03, "only the PwrOff stop key");
    CHECK(rf_build_button_list(NULL, g_out, 0, 0, 0) == 0, "max 0: nothing");
}

static void test_help_keys(void) {
    printf("Hard keys mapped to Help\n");
    const char *json = "{\"10\":{\"Info\":{\"type\":\"help\",\"action\":\"help\"},"
                       "\"Guide\":{\"type\":\"help\"}}}";
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(n == 3 && g_out[0].atype == 0x04 && strcmp(g_out[0].ctx, "10") == 0 && strcmp(g_out[0].label, "Info") == 0,
          "remote with Help keys: Info is a Help key of activity 10");
    CHECK(n == 3 && g_out[1].atype == 0x04 && strcmp(g_out[1].label, "Guide") == 0,
          "type without action: Guide is a Help key too");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 1 && g_out[0].atype == 0x03, "older remote: no Help keys, only the PwrOff stop key (%d entries)", n);
    cJSON_Delete(a);
}

static void test_device_screen_buttons(void) {
    printf("#386: per-device screen_buttons override pushed device command list\n");
    cJSON *map = flat("{\"devices\":{"
                      "\"10\":{\"screen_buttons\":["
                        "{\"label\":\"Power\",\"deviceId\":\"10\",\"command\":\"PowerToggle\"},"
                        "{\"label\":\"\",\"deviceId\":\"10\",\"command\":\"InputHdmi1\"},"
                        "{\"deviceId\":\"10\",\"command\":\"\"}"
                      "]},"
                      "\"11\":{\"screen_buttons\":[]},"
                      "\"12\":{\"VolumeUp\":{\"type\":\"command\"}}"
                      "}}");
    cJSON *raw = flat("[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},\"Mute\"]");
    int from_sbtns = 0;

    const cJSON *list = rf_resolve_device_cmd_list(map, "10", raw, &from_sbtns);
    CHECK(from_sbtns == 1 && cJSON_GetArraySize(list) == 3,
          "dev 10 uses screen_buttons (3 entries, from_sbtns=%d)", from_sbtns);
    CHECK(strcmp(rf_device_cmd_label(cJSON_GetArrayItem(list, 0), from_sbtns), "Power") == 0,
          "dev 10[0] uses custom label");
    CHECK(strcmp(rf_device_cmd_label(cJSON_GetArrayItem(list, 1), from_sbtns), "InputHdmi1") == 0,
          "dev 10[1] empty label falls back to command");
    CHECK(strcmp(rf_device_cmd_label(cJSON_GetArrayItem(list, 2), from_sbtns), "Button") == 0,
          "dev 10[2] empty label and command falls back to Button");

    list = rf_resolve_device_cmd_list(map, "11", raw, &from_sbtns);
    CHECK(from_sbtns == 1 && cJSON_GetArraySize(list) == 0,
          "dev 11 empty screen_buttons stays empty instead of falling back to raw");

    list = rf_resolve_device_cmd_list(map, "12", raw, &from_sbtns);
    CHECK(from_sbtns == 0 && list == raw && cJSON_GetArraySize(list) == 3,
          "dev 12 without screen_buttons falls back to raw commands");
    CHECK(strcmp(rf_device_cmd_label(cJSON_GetArrayItem(list, 2), from_sbtns), "Mute") == 0,
          "raw string command label preserved");

    cJSON_Delete(raw);
    cJSON_Delete(map);
}

static int has_trigger(int n, const char *label, uint8_t atype) {
    for (int i = 0; i < n; i++)
        if (g_out[i].ctype == 0x00 && g_out[i].atype == atype && strcmp(g_out[i].label, label) == 0) return 1;
    return 0;
}

static void test_key_bound_otherwise(void) {
    printf("A key one activity binds to an activity start and another to a command (#355 review)\n");
    /* Activity 1: SwipeLeft, Number1 and Red start activity 2; activity 3 binds the three to
     * commands. The remote matches its start keys by name in every activity: these stay on the Hub. */
    cJSON *a = acts("{\"-1\":{\"Green\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Blue\":{\"action\":\"activity_stop\"}},"
                    "\"1\":{\"SwipeLeft\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Number1\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Green\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Blue\":{\"action\":\"activity_stop\"}},"
                    "\"3\":{\"SwipeLeft\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"Rewind\"},"
                    "\"number1\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"1\"},"
                    "\"Red\":{\"action\":\"activity_start\",\"activityId\":\"5\"},"
                    "\"Green\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                    "\"Blue\":{\"action\":\"activity_stop\"}}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "SwipeLeft", 0x02), "a gesture key bound to a command in another activity is not sent");
    CHECK(!has_trigger(n, "Number1", 0x02), "nor a pad key (the other activity spells it number1)");
    CHECK(!has_trigger(n, "Red", 0x02), "nor a key that starts another activity elsewhere");
    CHECK(has_trigger(n, "Green", 0x02), "a key that Off / Idle and both activities bind to the same start is sent");
    CHECK(has_trigger(n, "Blue", 0x03), "a stop key bound the same way there is sent");
    cJSON_Delete(a);
}

static void test_key_bound_by_layer(void) {
    printf("A key a layer binds otherwise stays on the Hub (#355 third review)\n");
    /* The layers come first in the Hub's lookup (rf_keymap.c), and any of them may be on when
     * the key is pressed: the remote cannot know, so the key stays on the Hub. */
    const char *json =
        "{\"activities\":{"
        "\"-1\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
        "\"Green\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
        "\"Blue\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
        "\"1\":{\"Menu\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"Home\"}}},"
        "\"layers\":{"
        "\"1\":{\"Red\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"Rewind\"}},"
        "\"amp\":{\"Green\":{\"action\":\"activity_start\",\"activityId\":\"2\"},\"Blue\":{}}}}";
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "Red", 0x02), "a layer binds the key to a command: it is not sent");
    CHECK(has_trigger(n, "Green", 0x02), "a layer binding the same start changes nothing: it is sent");
    CHECK(!has_trigger(n, "Blue", 0x02), "a layer binding the key to nothing: it is not sent");
    cJSON_Delete(a);

    /* An older map has its activities at the top level, next to "layers", which is no activity */
    a = flat("{\"-1\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
             "\"layers\":{\"amp\":{\"Red\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"Rewind\"}}}}");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "Red", 0x02), "flat map: the layer is no activity and keeps the key on the Hub");
    cJSON_Delete(a);
}

static void test_flat_map_screen_buttons(void) {
    printf("An older flat map keeps its screen buttons on the Hub (#355 fourth review)\n");
    /* The Hub's screen-button lookups read only "activities" (rf_keymap.c), so the buttons of a
     * flat map would reach the remote and do nothing: only the start key is sent. */
    cJSON *a = flat("{\"-1\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
                    "\"1\":{\"screen_buttons\":[{\"label\":\"Netflix\"}]},"
                    "\"2\":{\"screen_buttons\":[{\"label\":\"Guide\"}]}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    int buttons = 0;
    for (int i = 0; i < n; i++) if (g_out[i].ctype == 0x01) buttons++;
    CHECK(has_trigger(n, "Red", 0x02), "the flat map's start key is still sent");
    CHECK(buttons == 0, "its on-screen buttons are not (the Hub reads only \"activities\")");
    cJSON_Delete(a);
}

static void test_flat_map_sections_are_no_activities(void) {
    printf("An older flat map: \"devices\" and \"layers\" are no activities (#355 fourth review)\n");
    /* fallback_activity_obj() skips them, so the one activity that binds anything is the fallback */
    cJSON *a = flat("{\"1\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
                    "\"devices\":{\"1\":{\"name\":\"TV\"}},"
                    "\"layers\":{}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(has_trigger(n, "Red", 0x02),
          "the only activity next to \"devices\" and \"layers\" is the fallback: Red is sent");
    cJSON_Delete(a);
}

static void test_key_unbound_elsewhere(void) {
    printf("A start key that an activity leaves unbound (#355 second review)\n");
    /* Activity 1 binds SwipeLeft and Number1 to "start activity 2", activity 3 other keys only.
     * In activity 3 the Hub maps the raw key with the fallback entry, which has none: nothing. */
    const char *one = "\"1\":{\"SwipeLeft\":{\"action\":\"activity_start\",\"activityId\":\"2\"},"
                      "\"Number1\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
                      "\"3\":{\"Menu\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"Home\"}}";
    char json[1024];
    snprintf(json, sizeof(json), "{%s}", one);
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "SwipeLeft", 0x02) && !has_trigger(n, "Number1", 0x02),
          "no fallback entry: the keys bound in activity 1 only stay on the Hub");
    cJSON_Delete(a);

    a = acts("{\"1\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},"
             "\"3\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}}}");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "Red", 0x02),
          "the same start in every activity, but not in the fallback entry: not sent either");
    cJSON_Delete(a);

    snprintf(json, sizeof(json), "{\"-1\":{\"Number1\":{\"action\":\"device_cmd\",\"deviceId\":\"4\",\"command\":\"1\"}},%s}", one);
    a = acts(json);
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(!has_trigger(n, "SwipeLeft", 0x02) && !has_trigger(n, "Number1", 0x02),
          "Off / Idle without the swipe and with the pad key on a command: both stay on the Hub");
    cJSON_Delete(a);

    snprintf(json, sizeof(json), "{\"-1\":{\"SwipeLeft\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},%s}", one);
    a = acts(json);
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    int once = 0;
    for (int i = 0; i < n; i++) if (strcmp(g_out[i].label, "SwipeLeft") == 0) once++;
    CHECK(has_trigger(n, "SwipeLeft", 0x02) && once == 1 && !has_trigger(n, "Number1", 0x02),
          "Off / Idle binds the swipe the same way: it is sent, once; the pad key is not");
    cJSON_Delete(a);

    snprintf(json, sizeof(json), "{\"default\":{\"SwipeLeft\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},%s}", one);
    a = acts(json);
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(has_trigger(n, "SwipeLeft", 0x02) && !has_trigger(n, "Number1", 0x02),
          "\"default\" is the fallback entry when Off / Idle has none: the swipe is sent");
    cJSON_Delete(a);

    a = acts("{\"7\":{\"Red\":{\"action\":\"activity_start\",\"activityId\":\"2\"}},\"8\":{}}");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1, 0);
    CHECK(has_trigger(n, "Red", 0x02), "the map's only activity that binds anything is the fallback: its start key is sent");
    cJSON_Delete(a);
}

static void test_sleep_menu(void) {
    printf("Sleep Timer: a hard key and an on-screen button without minutes open the remote's screen (#338)\n");
    const char *json = "{\"10\":{\"Red\":{\"action\":\"sleep_timer\"},"
                       "\"Green\":{\"action\":\"sleep_timer\",\"minutes\":30},"
                       "\"screen_buttons\":[{\"label\":\"Sleep Timer\",\"action\":\"sleep_timer\"},"
                       "{\"label\":\"Sleep 60\",\"action\":\"sleep_timer\",\"minutes\":60},"
                       "{\"label\":\"TV\",\"deviceId\":\"1\",\"command\":\"LiveTV\"}]}}";
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 1);
    /* Red (menu key), PwrOff (no PwrOff mapping), then the three screen buttons */
    CHECK(n == 5, "remote with the Sleep Timer screen: 5 entries (%d)", n);
    CHECK(n == 5 && g_out[0].atype == RF_ATYPE_SLEEP_MENU && g_out[0].ctype == 0x00 &&
          strcmp(g_out[0].label, "Red") == 0 && strcmp(g_out[0].ctx, "10") == 0,
          "the key without minutes is a Sleep Timer key of activity 10");
    CHECK(n == 5 && g_out[2].ctype == 0x01 && g_out[2].atype == RF_ATYPE_SLEEP_MENU &&
          strcmp(g_out[2].label, "Sleep Timer") == 0, "the screen button without minutes opens the screen");
    CHECK(n == 5 && g_out[3].atype == 0x01, "a screen button with minutes is a plain button (the Hub runs it)");
    CHECK(n == 5 && g_out[4].atype == 0x01, "a device command screen button is plain");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 0);
    CHECK(n == 4 && g_out[0].atype == 0x03, "older remote: no Sleep Timer key, only the PwrOff stop key first (%d)", n);
    CHECK(n == 4 && g_out[1].atype == 0x01 && g_out[2].atype == 0x01 && g_out[3].atype == 0x01,
          "older remote: every screen button is plain");
    cJSON_Delete(a);
}

static void test_sleep_menu_fallback(void) {
    printf("Sleep Timer key in the fallback layout: one entry per activity that does not map the key\n");
    /* "default" maps Red to the screen; activity 10 maps Red itself, 20 maps other keys, 30 has
       no map of its own */
    const char *json = "{\"default\":{\"Red\":{\"action\":\"sleep_timer\"}},"
                       "\"10\":{\"Red\":{\"deviceId\":\"1\",\"command\":\"Red\"}},"
                       "\"20\":{\"Blue\":{\"deviceId\":\"1\",\"command\":\"Blue\"}}}";
    cJSON *a = acts(json);
    const char *ids[] = { "10", "20", "30" };
    int n = rf_build_button_list_ex(a, g_out, RF_BUTTON_LIST_MAX, 0, 1, ids, 3);
    int k20 = 0, k30 = 0, k10 = 0, kdef = 0;
    for (int i = 0; i < n; i++) {
        if (g_out[i].atype != RF_ATYPE_SLEEP_MENU) continue;
        if (strcmp(g_out[i].ctx, "10") == 0) k10++;
        if (strcmp(g_out[i].ctx, "20") == 0) k20++;
        if (strcmp(g_out[i].ctx, "30") == 0) k30++;
        if (strcmp(g_out[i].ctx, "default") == 0) kdef++;
    }
    CHECK(k20 == 1 && k30 == 1, "activities 20 and 30 get the Red key (%d, %d)", k20, k30);
    CHECK(k10 == 0, "activity 10 maps Red itself: no Sleep Timer key there");
    CHECK(kdef == 0, "no entry for the layout itself, which the remote never matches");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0, 1);
    CHECK(n >= 1 && g_out[0].atype == RF_ATYPE_SLEEP_MENU && strcmp(g_out[0].ctx, "default") == 0,
          "without the activity list the layout's own context stays");
    cJSON_Delete(a);
}

static void test_sleep_menu_fallback_room(void) {
    printf("Sleep Timer key in the fallback layout listed first: the activity start keys all stay\n");
    /* "-1" with the Sleep key first, then 15 keys that each start one of RF_MAX_ACTIVITIES
       activities (a start key is sent from the fallback entry only) */
    char json[8192];
    int len = snprintf(json, sizeof(json), "{\"-1\":{\"Red\":{\"action\":\"sleep_timer\"}");
    const char *ids[RF_MAX_ACTIVITIES];
    char idbuf[RF_MAX_ACTIVITIES][8];
    for (int i = 0; i < RF_MAX_ACTIVITIES; i++) {
        snprintf(idbuf[i], sizeof(idbuf[i]), "%d", 100 + i);
        ids[i] = idbuf[i];
        if (i < RF_BUTTON_TRIGGERS_MAX) {
            len += snprintf(json + len, sizeof(json) - len,
                            ",\"Num%d\":{\"action\":\"activity_start\",\"activityId\":\"%d\"}", i, 101 + i);
        }
    }
    snprintf(json + len, sizeof(json) - len, "}}");
    cJSON *a = acts(json);
    int n = rf_build_button_list_ex(a, g_out, RF_BUTTON_LIST_MAX, 0, 1, ids, RF_MAX_ACTIVITIES);
    int starts = 0, sleeps = 0, stops = 0;
    for (int i = 0; i < n; i++) {
        if (g_out[i].ctype != 0x00) continue;
        if (g_out[i].atype == 0x02) starts++;
        if (g_out[i].atype == RF_ATYPE_SLEEP_MENU) sleeps++;
        if (g_out[i].atype == 0x03) stops++;
    }
    CHECK(starts == RF_BUTTON_TRIGGERS_MAX, "every one of the %d start keys is sent (%d)", RF_BUTTON_TRIGGERS_MAX, starts);
    CHECK(stops == 1, "and the PwrOff stop key (%d)", stops);
    CHECK(sleeps == RF_MAX_ACTIVITIES, "the Sleep key reaches all %d activities (%d)", RF_MAX_ACTIVITIES, sleeps);
    CHECK(n >= RF_BUTTON_TRIGGERS_MAX + RF_MAX_ACTIVITIES && g_out[RF_BUTTON_TRIGGERS_MAX + RF_MAX_ACTIVITIES - 1].atype == RF_ATYPE_SLEEP_MENU &&
          strcmp(g_out[RF_BUTTON_TRIGGERS_MAX + RF_MAX_ACTIVITIES - 1].ctx, ids[RF_MAX_ACTIVITIES - 1]) == 0,
          "the last Sleep entry is for the %dth activity", RF_MAX_ACTIVITIES);
    CHECK(n >= 1 && g_out[0].atype == 0x02, "start keys come first, the Sleep entries after them");
    cJSON_Delete(a);
}

static void test_visual_improvements(void) {
    printf("Visual improvements: screen_buttons widths/flags, favorites gating, RF_MAX_DEVICES=32\n");
    cJSON *a = acts("{\"10\":{"
                    "\"numpadDevice\":\"7\","
                    "\"favoritesEnabled\":true,"
                    "\"favoritesIconOnly\":true,"
                    "\"screen_buttons\":["
                    "{\"label\":\"Netflix\",\"icon\":\"app\",\"width\":50,\"iconOnly\":true,\"confirm\":true},"
                    "{\"label\":\"Guide\",\"width\":33},"
                    "{\"label\":\"Menu\",\"width\":100}"
                    "],"
                    "\"favorites\":["
                    "{\"label\":\"CNN\",\"icon\":\"cnn\",\"confirm\":true},"
                    "{\"label\":\"ESPN\"}"
                    "]},"
                    "\"20\":{"
                    "\"favoritesEnabled\":false,"
                    "\"favorites\":[{\"label\":\"Hidden\"}]"
                    "}}");
    int n_nofav = rf_build_button_list_opts(a, g_out, RF_BUTTON_LIST_MAX, 0, 0, 0, NULL, 0);
    int sbtns = 0, favs = 0;
    for (int i = 0; i < n_nofav; i++) {
        if (g_out[i].ctype == RF_CTYPE_SCREEN_BTN) sbtns++;
        if (g_out[i].ctype == RF_CTYPE_FAVORITE) favs++;
    }
    CHECK(sbtns == 3 && favs == 0, "favorites_cap=0 suppresses RF_CTYPE_FAVORITE entries");
    CHECK(g_out[1].ctype == RF_CTYPE_SCREEN_BTN && g_out[1].width == RF_BTN_WIDTH_HALF &&
          g_out[1].icon_only == 1 && g_out[1].confirm == 1,
          "screen button 0 carries width=50(HALF), icon_only=1, confirm=1");
    CHECK(g_out[2].width == RF_BTN_WIDTH_THIRD && g_out[3].width == RF_BTN_WIDTH_FULL,
          "widths 33(THIRD) and 100(FULL) decoded accurately");

    int n_fav = rf_build_button_list_opts(a, g_out, RF_BUTTON_LIST_MAX, 0, 0, 1, NULL, 0);
    favs = 0;
    const rf_button_entry_t *f0 = NULL, *f1 = NULL;
    for (int i = 0; i < n_fav; i++) {
        if (g_out[i].ctype == RF_CTYPE_FAVORITE) {
            if (favs == 0) f0 = &g_out[i];
            else if (favs == 1) f1 = &g_out[i];
            favs++;
        }
    }
    CHECK(favs == 2, "favorites_cap=1 emits favorites only for activities with favoritesEnabled=true (%d)", favs);
    CHECK(f0 && strcmp(f0->ctx, "10") == 0 && strcmp(f0->label, "CNN") == 0 &&
          f0->width == RF_BTN_WIDTH_THIRD && f0->icon_only == 1 && f0->confirm == 1,
          "favorite 0 carries CTYPE_FAVORITE, THIRD width, iconOnly and confirm");
    CHECK(f1 && strcmp(f1->label, "ESPN") == 0 && f1->icon_only == 1 && f1->confirm == 0,
          "activity favoritesIconOnly applies across favorites without explicit confirm");
    CHECK(RF_MAX_DEVICES == 32, "RF_MAX_DEVICES raised to 32");
    CHECK(rf_button_name_to_code("Number5") == 0x22 && rf_button_name_to_code("Ha1") == 0x0FF2,
          "rf_button_name_to_code maps Number5 and Ha1 OK button");
    cJSON_Delete(a);
}

/* Favourites share the list with the on-screen buttons: six activities with 30 on-screen buttons
 * and 48 favourites each are 468 entries. Every on-screen button gets in (and the start/stop
 * key); favourites fill only the room that is left, and none of them pushes a button out. */
static void test_favorites_after_every_on_screen_button(void) {
    cJSON *root = cJSON_CreateObject();
    for (int a = 0; a < 6; a++) {
        cJSON *act = cJSON_CreateObject();
        cJSON *sb = cJSON_AddArrayToObject(act, "screen_buttons");
        cJSON *fv = cJSON_AddArrayToObject(act, "favorites");
        char lbl[16];
        for (int i = 0; i < 30; i++) {
            cJSON *b = cJSON_CreateObject();
            snprintf(lbl, sizeof(lbl), "B%d", i);
            cJSON_AddStringToObject(b, "label", lbl);
            cJSON_AddItemToArray(sb, b);
        }
        for (int i = 0; i < 48; i++) {
            cJSON *b = cJSON_CreateObject();
            snprintf(lbl, sizeof(lbl), "F%d", i);
            cJSON_AddStringToObject(b, "label", lbl);
            cJSON_AddItemToArray(fv, b);
        }
        cJSON_AddBoolToObject(act, "favoritesEnabled", 1);
        char id[8];
        snprintf(id, sizeof(id), "%d", 40 + a);
        cJSON_AddItemToObject(root, id, act);
    }
    cJSON *map = cJSON_CreateObject();
    cJSON_AddItemToObject(map, "activities", root);
    int n = rf_build_button_list_opts(map, g_out, RF_BUTTON_LIST_MAX, 0, 0, 1, NULL, 0);
    int screen = 0, favs = 0, last_screen = -1, first_fav = -1;
    for (int i = 0; i < n; i++) {
        if (g_out[i].ctype == RF_CTYPE_SCREEN_BTN) { screen++; last_screen = i; }
        if (g_out[i].ctype == RF_CTYPE_FAVORITE) { favs++; if (first_fav < 0) first_fav = i; }
    }
    CHECK(n == RF_BUTTON_LIST_MAX && screen == 180 && favs == RF_BUTTON_LIST_MAX - 1 - 180,
          "all 180 on-screen buttons, then %d favourites in the room left (%d entries)", favs, n);
    CHECK(first_fav > last_screen, "every favourite after every on-screen button");
    int n2 = rf_build_button_list_opts(map, g_out, RF_BUTTON_LIST_MAX, 0, 0, 0, NULL, 0);
    CHECK(n2 == 181, "without the capability no favourite at all (%d entries)", n2);
    cJSON_Delete(map);
}

int main(void) {
    test_visual_improvements();
    test_help_keys();
    test_sleep_menu();
    test_sleep_menu_fallback();
    test_sleep_menu_fallback_room();
    test_issue96();
    test_triggers_with_screen_buttons();
    test_cap();
    test_many_triggers();
    test_keymap_spellings();
    test_empty();
    test_device_screen_buttons();
    test_key_bound_otherwise();
    test_key_bound_by_layer();
    test_flat_map_screen_buttons();
    test_flat_map_sections_are_no_activities();
    test_key_unbound_elsewhere();
    test_favorites_after_every_on_screen_button();
    if (failures) {
        printf("test_rf_button_list: %d FAILED\n", failures);
        return 1;
    }
    printf("test_rf_button_list: all passed\n");
    return 0;
}
