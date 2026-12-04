/* rf_build_button_list(): what the config push sends a remote in activity mode (#96) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rf_button_list.h"
#include "rf_proto.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  [PASS] "); } else { printf("  [FAIL] "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static rf_button_entry_t g_out[RF_BUTTON_LIST_MAX + 8];

/* {"activities": ...} built from a JSON string */
static cJSON *acts(const char *json) {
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
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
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
    cJSON *a = acts("{\"10\":{\"screen_buttons\":[{\"label\":\"Netflix\"}],"
                    "\"Menu\":{\"type\":\"command\",\"action\":\"device_cmd\",\"deviceId\":\"2\",\"command\":\"Home\"},"
                    "\"Red\":{\"type\":\"command\",\"action\":\"activity_start\",\"activityId\":\"11\"}},"
                    "\"11\":{\"screen_buttons\":[{\"label\":\"Guide\"}]}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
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
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
    int all_screen = 1;
    for (int i = 0; i < n; i++) if (g_out[i].ctype != 0x01) all_screen = 0;
    int screen = 0;
    for (int i = 0; i < n; i++) if (g_out[i].ctype == 0x01) screen++;
    (void)all_screen;
    CHECK(n == RF_BUTTON_LIST_MAX && screen == RF_BUTTON_LIST_MAX - 1 && g_out[0].atype == 0x03 && strcmp(g_out[0].label, "PwrOff") == 0,
          "300 on-screen buttons: %d of them fit, the PwrOff stop key keeps its place (%d entries)", RF_BUTTON_LIST_MAX - 1, n);
    n = rf_build_button_list(a, g_out, 3, 0);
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
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
    CHECK(n == RF_BUTTON_TRIGGERS_MAX + 2, "%d start keys sent, plus the PwrOff fallback and the on-screen button (%d entries)", RF_BUTTON_TRIGGERS_MAX, n);
    cJSON_Delete(a);
}

static void test_keymap_spellings(void) {
    printf("The action and target spellings the Hub's key map accepts (rf_keymap.c)\n");
    cJSON *a = acts("{\"10\":{\"Red\":{\"type\":\"command\",\"action\":\"activity_start\",\"targetActivity\":\"11\"},"
                    "\"Music\":{\"type\":\"command\",\"action\":\"change_activity\",\"activityId\":\"12\"},"
                    "\"Green\":{\"type\":\"command\",\"action\":\"activity_start\",\"deviceId\":\"13\"},"
                    "\"PowerOffActivity\":{\"type\":\"command\",\"action\":\"poweroff\"}}}");
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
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
    int n = rf_build_button_list(NULL, g_out, RF_BUTTON_LIST_MAX, 0);
    CHECK(n == 1 && strcmp(g_out[0].label, "PwrOff") == 0 && g_out[0].atype == 0x03, "only the PwrOff stop key");
    CHECK(rf_build_button_list(NULL, g_out, 0, 0) == 0, "max 0: nothing");
}

static void test_help_keys(void) {
    printf("Hard keys mapped to Help\n");
    const char *json = "{\"10\":{\"Info\":{\"type\":\"help\",\"action\":\"help\"},"
                       "\"Guide\":{\"type\":\"help\"}}}";
    cJSON *a = acts(json);
    int n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 1);
    CHECK(n == 3 && g_out[0].atype == 0x04 && strcmp(g_out[0].ctx, "10") == 0 && strcmp(g_out[0].label, "Info") == 0,
          "remote with Help keys: Info is a Help key of activity 10");
    CHECK(n == 3 && g_out[1].atype == 0x04 && strcmp(g_out[1].label, "Guide") == 0,
          "type without action: Guide is a Help key too");
    n = rf_build_button_list(a, g_out, RF_BUTTON_LIST_MAX, 0);
    CHECK(n == 1 && g_out[0].atype == 0x03, "older remote: no Help keys, only the PwrOff stop key (%d entries)", n);
    cJSON_Delete(a);
}

static void test_device_screen_buttons(void) {
    printf("#386: per-device screen_buttons override pushed device command list\n");
    cJSON *map = acts("{\"devices\":{"
                      "\"10\":{\"screen_buttons\":["
                        "{\"label\":\"Power\",\"deviceId\":\"10\",\"command\":\"PowerToggle\"},"
                        "{\"label\":\"\",\"deviceId\":\"10\",\"command\":\"InputHdmi1\"},"
                        "{\"deviceId\":\"10\",\"command\":\"\"}"
                      "]},"
                      "\"11\":{\"screen_buttons\":[]},"
                      "\"12\":{\"VolumeUp\":{\"type\":\"command\"}}"
                      "}}");
    cJSON *raw = acts("[{\"name\":\"PowerOn\"},{\"name\":\"PowerOff\"},\"Mute\"]");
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

int main(void) {
    test_help_keys();
    test_issue96();
    test_triggers_with_screen_buttons();
    test_cap();
    test_many_triggers();
    test_keymap_spellings();
    test_empty();
    test_device_screen_buttons();
    if (failures) {
        printf("test_rf_button_list: %d FAILED\n", failures);
        return 1;
    }
    printf("test_rf_button_list: all passed\n");
    return 0;
}
