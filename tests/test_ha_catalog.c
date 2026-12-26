/* The Home Assistant catalog on cJSON trees (payload/source/ha_catalog.c, docs/API.md 12.2 and
 * 12.3): the format rules, the merge into devices.json (ids, order, kept names, clashes, the 64
 * device cap), leaving the export and the removal of what nothing names, and the rules for the
 * other writers (device-save, Combined "ha" commands, an import). Links with cJSON alone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "ha_catalog.h"

int g_log_level = 3;

static int g_fail;

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail = 1; } } while (0)

static cJSON *J(const char *txt) {
    cJSON *j = cJSON_Parse(txt);
    if (!j) {
        fprintf(stderr, "bad JSON in test: %s\n", txt);
        exit(2);
    }
    return j;
}

#define INST "8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f"
#define ONE_CMD "{\"key\":\"go\",\"name\":\"Go\",\"label\":\"Go\",\"kind\":\"button\",\"class\":\"action\"}"

static const char *k_catalog =
    "{\"action\":\"ha_catalog\",\"msgId\":5,\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
    " {\"key\":\"lights\",\"name\":\"Living lights\",\"group\":\"light\",\"area\":\"Living room\",\"state\":true,"
    "  \"commands\":["
    "   {\"key\":\"toggle\",\"name\":\"PowerToggle\",\"label\":\"Toggle\",\"kind\":\"switch\",\"class\":\"power_toggle\"},"
    "   {\"key\":\"on\",\"name\":\"PowerOn\",\"label\":\"On\",\"kind\":\"button\",\"class\":\"power_on\"},"
    "   {\"key\":\"brightness\",\"name\":\"Brightness\",\"label\":\"Brightness\",\"kind\":\"slider\",\"class\":\"action\",\"stateField\":\"level\"}]},"
    " {\"key\":\"area:living_room:run\",\"name\":\"Scenes Living room\",\"group\":\"scene\",\"area\":null,\"state\":false,"
    "  \"commands\":["
    "   {\"key\":\"movie\",\"name\":\"Movie\",\"label\":\"Movie\",\"kind\":\"button\",\"class\":\"action\"},"
    "   {\"key\":\"mode\",\"name\":\"Mode\",\"label\":\"Mode\",\"kind\":\"select\",\"class\":\"action\",\"options\":[\"a\",\"b\"]}]}]}";

static const char *k_plain =
    "{\"devices\":[{\"id\":\"1\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":[{\"id\":\"c1\",\"name\":\"PowerOn\"}]},"
    "             {\"id\":\"7\",\"name\":\"Amp\",\"type\":\"IR\",\"commands\":[]}]}";

static const char *dev_id_for(const cJSON *devices_ack, const char *key) {
    const cJSON *e;
    cJSON_ArrayForEach(e, devices_ack) {
        if (strcmp(cJSON_GetObjectItem(e, "key")->valuestring, key) == 0) return cJSON_GetObjectItem(e, "deviceId")->valuestring;
    }
    return NULL;
}

static int merge(cJSON *root, const char *catalog_txt, const cJSON *refs, ha_ids_t *ids, ha_merge_result_t *res) {
    cJSON *cat = J(catalog_txt);
    char err[HA_ERR_MAX] = {0};
    int rc = ha_catalog_check(cat, err, sizeof(err));
    if (rc) {
        memset(res, 0, sizeof(*res));
        res->code = rc;
        snprintf(res->error, sizeof(res->error), "%s", err);
        cJSON_Delete(cat);
        return rc;
    }
    cJSON *empty = refs ? NULL : ha_refs_new();
    rc = ha_catalog_merge(root, cat, refs ? refs : empty, ids, res);
    cJSON_Delete(empty);
    cJSON_Delete(cat);
    return rc;
}

static int check_rc(const char *catalog_txt) {
    cJSON *cat = J(catalog_txt);
    char err[HA_ERR_MAX] = {0};
    int rc = ha_catalog_check(cat, err, sizeof(err));
    cJSON_Delete(cat);
    return rc;
}

static void test_format_rules(void) {
    CHECK(check_rc(k_catalog) == 0);
    /* instance: 32 lower case hex digits */
    CHECK(check_rc("{\"instance\":\"XYZ\",\"name\":\"Home\",\"devices\":[]}") == 400);
    /* two entries with one key */
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]},"
                   "{\"key\":\"a\",\"name\":\"B\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]}]}") == 400);
    /* select without options, options on a button, an unknown kind */
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                   "{\"key\":\"m\",\"name\":\"M\",\"label\":\"M\",\"kind\":\"select\",\"class\":\"action\"}]}]}") == 400);
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                   "{\"key\":\"m\",\"name\":\"M\",\"label\":\"M\",\"kind\":\"button\",\"class\":\"action\",\"options\":[\"x\"]}]}]}") == 400);
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                   "{\"key\":\"m\",\"name\":\"M\",\"label\":\"M\",\"kind\":\"dial\",\"class\":\"action\"}]}]}") == 400);
    /* sixth review of #423: catalog commands must carry label and kind */
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                   "{\"key\":\"m\",\"name\":\"M\",\"kind\":\"button\"}]}]}") == 400);
    CHECK(check_rc("{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                   "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                   "{\"key\":\"m\",\"name\":\"M\",\"label\":\"M\"}]}]}") == 400);
}

/* A light with a white slider of the given fields and a colour slider */
static const char *colour_light(const char *white) {
    static char buf[2048];
    snprintf(buf, sizeof(buf),
             "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
             "{\"key\":\"l\",\"name\":\"Strip\",\"group\":\"light\",\"area\":null,\"state\":true,\"commands\":["
             "{\"key\":\"color_temp\",\"name\":\"ColorTemperature\",\"label\":\"White\",\"class\":\"action\",%s},"
             "{\"key\":\"hue\",\"name\":\"Hue\",\"label\":\"Color\",\"kind\":\"slider\",\"class\":\"action\","
             "\"stateField\":\"hue\"}]}]}", white);
    return buf;
}
#define WHITE "\"kind\":\"slider\",\"stateField\":\"color_temp\""

/* 12.2: a light's white and colour, and the white's range in kelvin */
static void test_light_colour(void) {
    CHECK(check_rc(colour_light(WHITE)) == 0);
    CHECK(check_rc(colour_light(WHITE ",\"range\":null")) == 0);
    CHECK(check_rc(colour_light(WHITE ",\"range\":[1,65535]")) == 0);
    static const char *const bad[] = {
        WHITE ",\"range\":[6535,2000]", WHITE ",\"range\":[2000,2000]", WHITE ",\"range\":[2000]",
        WHITE ",\"range\":[2000,4000,6535]", WHITE ",\"range\":[0,6535]", WHITE ",\"range\":[2000,65536]",
        WHITE ",\"range\":[2000.5,6535]", WHITE ",\"range\":[\"2000\",6535]", WHITE ",\"range\":2000",
        WHITE ",\"range\":{\"min\":2000,\"max\":6535}",
        WHITE ",\"range\":[2000,6535],\"step\":100", WHITE ",\"range\":[2000,6535],\"unit\":\"K\"",
        "\"kind\":\"slider\",\"range\":[2000,6535]", /* the default field is level */
        "\"kind\":\"slider\",\"stateField\":\"level\",\"range\":[2000,6535]",
        "\"kind\":\"button\",\"stateField\":\"color_temp\",\"range\":[2000,6535]", NULL
    };
    for (int i = 0; bad[i]; i++) {
        if (check_rc(colour_light(bad[i])) != 400) printf("    taken: %s\n", bad[i]);
        CHECK(check_rc(colour_light(bad[i])) == 400);
    }

    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, colour_light(WHITE ",\"range\":[2000,6535]"), NULL, &ids, &res) == 0 && res.changed);
    const cJSON *d = ha_find_device(root, dev_id_for(res.devices, "l"));
    const cJSON *w = ha_find_command(d, "color_temp"), *r = cJSON_GetObjectItem(w, "range");
    CHECK(cJSON_GetArraySize(r) == 2 && cJSON_GetArrayItem(r, 0)->valueint == 2000 && cJSON_GetArrayItem(r, 1)->valueint == 6535);
    CHECK(strcmp(cJSON_GetObjectItem(w, "stateField")->valuestring, "color_temp") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(ha_find_command(d, "hue"), "stateField")->valuestring, "hue") == 0);
    ha_merge_result_free(&res);
    CHECK(merge(root, colour_light(WHITE ",\"range\":[2000,6535]"), NULL, &ids, &res) == 0 && !res.changed);
    ha_merge_result_free(&res);
    /* another range is a change, none removes it */
    CHECK(merge(root, colour_light(WHITE ",\"range\":[2200,6535]"), NULL, &ids, &res) == 0 && res.changed);
    ha_merge_result_free(&res);
    CHECK(merge(root, colour_light(WHITE), NULL, &ids, &res) == 0 && res.changed);
    CHECK(!cJSON_GetObjectItem(ha_find_command(cJSON_GetArrayItem(cJSON_GetObjectItem(root, "devices"), 2), "color_temp"), "range"));
    ha_merge_result_free(&res);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

/* A thermostat with a target of the given fields and a mode */
static const char *thermostat(const char *target, const char *mode) {
    static char buf[2048];
    snprintf(buf, sizeof(buf),
             "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
             "{\"key\":\"c\",\"name\":\"Heating\",\"group\":\"climate\",\"area\":null,\"state\":true,\"commands\":["
             "{\"key\":\"temperature\",\"name\":\"Temperature\",\"label\":\"Temperature\",\"class\":\"action\",%s},"
             "{\"key\":\"mode\",\"name\":\"Mode\",\"label\":\"Mode\",\"class\":\"action\",%s}]}]}", target, mode);
    return buf;
}
#define TARGET "\"kind\":\"slider\",\"stateField\":\"level\""
#define MODE "\"kind\":\"select\",\"stateField\":\"mode\",\"options\":[\"Off\",\"Heat\"]"
#define DEGREES ",\"range\":[15,32],\"step\":0.5,\"unit\":\"\u00b0C\""

/* 12.2: a thermostat's target with its range, step and unit, and its mode */
static void test_thermostat(void) {
    static const char *const good[] = {
        TARGET, TARGET DEGREES, TARGET ",\"range\":null,\"step\":null,\"unit\":null",
        TARGET ",\"range\":[-23,-15],\"step\":1,\"unit\":\"C\"", TARGET ",\"range\":[-999,9999],\"step\":10.998,\"unit\":\"F\"",
        TARGET ",\"range\":[7.5,35.5],\"step\":0.1,\"unit\":\"123456789012345\"", TARGET ",\"range\":[7,8],\"step\":1,\"unit\":\"F\"", NULL
    };
    for (int i = 0; good[i]; i++) {
        if (check_rc(thermostat(good[i], MODE)) != 0) printf("    refused: %s\n", good[i]);
        CHECK(check_rc(thermostat(good[i], MODE)) == 0);
    }
#define STEP_UNIT ",\"step\":0.5,\"unit\":\"C\""
    static const char *const bad[] = {
        TARGET ",\"range\":[15,32]", TARGET ",\"range\":[15,32],\"step\":0.5", TARGET ",\"range\":[15,32],\"unit\":\"C\"",
        TARGET STEP_UNIT, TARGET ",\"step\":0.5", TARGET ",\"unit\":\"C\"",
        TARGET ",\"range\":[32,15]" STEP_UNIT, TARGET ",\"range\":[15,15]" STEP_UNIT, TARGET ",\"range\":[15]" STEP_UNIT,
        TARGET ",\"range\":[15,20,32]" STEP_UNIT, TARGET ",\"range\":[\"15\",32]" STEP_UNIT, TARGET ",\"range\":15" STEP_UNIT,
        TARGET ",\"range\":[-1000,32]" STEP_UNIT, TARGET ",\"range\":[9900,10000]" STEP_UNIT,
        TARGET ",\"range\":{\"min\":15,\"max\":32}" STEP_UNIT,
        TARGET ",\"range\":[15,32],\"step\":0,\"unit\":\"C\"", TARGET ",\"range\":[15,32],\"step\":-1,\"unit\":\"C\"",
        TARGET ",\"range\":[15,32],\"step\":0.016,\"unit\":\"C\"", /* under a thousandth: 0.017 */
        TARGET ",\"range\":[15,32],\"step\":18,\"unit\":\"C\"", TARGET ",\"range\":[15,32],\"step\":\"1\",\"unit\":\"C\"",
        TARGET ",\"range\":[15,32],\"step\":1,\"unit\":\"\"", TARGET ",\"range\":[15,32],\"step\":1,\"unit\":\"<C\"",
        TARGET ",\"range\":[15,32],\"step\":1,\"unit\":\"1234567890123456\"", TARGET ",\"range\":[15,32],\"step\":1,\"unit\":1",
        "\"kind\":\"slider\"" DEGREES, /* the default field is level, but it has to say so */
        "\"kind\":\"slider\",\"stateField\":\"volume\"" DEGREES, "\"kind\":\"button\",\"stateField\":\"level\"" DEGREES,
        "\"kind\":\"slider\",\"stateField\":\"mode\"", "\"kind\":\"button\",\"stateField\":\"fan_mode\"", NULL
    };
    for (int i = 0; bad[i]; i++) {
        if (check_rc(thermostat(bad[i], MODE)) != 400) printf("    taken: %s\n", bad[i]);
        CHECK(check_rc(thermostat(bad[i], MODE)) == 400);
    }
    CHECK(check_rc(thermostat(TARGET, "\"kind\":\"select\",\"stateField\":\"fan_mode\",\"options\":[\"Low\"]")) == 0);
    CHECK(check_rc(thermostat(TARGET, MODE ",\"step\":1")) == 400);
    /* "by": on any slider but a colour, true or false */
    CHECK(check_rc(thermostat(TARGET DEGREES ",\"by\":true", MODE ",\"by\":false")) == 0);
    CHECK(check_rc(thermostat("\"kind\":\"slider\",\"by\":true", MODE ",\"by\":null")) == 0);
    CHECK(check_rc(thermostat(TARGET ",\"by\":1", MODE)) == 400);
    CHECK(check_rc(thermostat(TARGET, MODE ",\"by\":true")) == 400);
    CHECK(check_rc(thermostat("\"kind\":\"slider\",\"stateField\":\"hue\",\"by\":true", MODE)) == 400);

    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, thermostat(TARGET DEGREES, MODE), NULL, &ids, &res) == 0 && res.changed);
    const cJSON *d = ha_find_device(root, dev_id_for(res.devices, "c"));
    const cJSON *t = ha_find_command(d, "temperature"), *r = cJSON_GetObjectItem(t, "range");
    CHECK(cJSON_GetArraySize(r) == 2 && cJSON_GetArrayItem(r, 0)->valuedouble == 15 && cJSON_GetArrayItem(r, 1)->valuedouble == 32);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(t, "step")) == 0.5 &&
          strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(t, "unit")), "°C") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(ha_find_command(d, "mode"), "stateField")->valuestring, "mode") == 0);
    ha_merge_result_free(&res);
    CHECK(merge(root, thermostat(TARGET DEGREES, MODE), NULL, &ids, &res) == 0 && !res.changed);
    ha_merge_result_free(&res);
    /* another step or unit is a change, and none of the three removes them */
    CHECK(merge(root, thermostat(TARGET ",\"range\":[15,32],\"step\":1,\"unit\":\"\u00b0C\"", MODE), NULL, &ids, &res) == 0 && res.changed);
    ha_merge_result_free(&res);
    CHECK(merge(root, thermostat(TARGET ",\"range\":[15,32],\"step\":1,\"unit\":\"C\"", MODE), NULL, &ids, &res) == 0 && res.changed);
    ha_merge_result_free(&res);
    /* a slider that can be changed by a step now is a change, false is as none */
    CHECK(merge(root, thermostat(TARGET ",\"by\":true", MODE), NULL, &ids, &res) == 0 && res.changed);
    t = ha_find_command(cJSON_GetArrayItem(cJSON_GetObjectItem(root, "devices"), 2), "temperature");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(t, "by")));
    ha_merge_result_free(&res);
    CHECK(merge(root, thermostat(TARGET ",\"by\":false", MODE), NULL, &ids, &res) == 0 && res.changed);
    ha_merge_result_free(&res);
    CHECK(merge(root, thermostat(TARGET, MODE), NULL, &ids, &res) == 0 && !res.changed);
    t = ha_find_command(cJSON_GetArrayItem(cJSON_GetObjectItem(root, "devices"), 2), "temperature");
    CHECK(t && !cJSON_GetObjectItem(t, "range") && !cJSON_GetObjectItem(t, "step") && !cJSON_GetObjectItem(t, "unit") &&
          !cJSON_GetObjectItem(t, "by"));
    ha_merge_result_free(&res);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_merge_new_and_unchanged(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    CHECK(res.changed);
    /* new ids above the highest in use (7) */
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "8") == 0);
    CHECK(strcmp(dev_id_for(res.devices, "area:living_room:run"), "9") == 0);
    CHECK(ids.next_id == 10);
    /* stored after the plain devices, in catalog order, with the 12.3 fields */
    cJSON *devs = cJSON_GetObjectItem(root, "devices");
    CHECK(cJSON_GetArraySize(devs) == 4);
    cJSON *d8 = cJSON_GetArrayItem(devs, 2);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "id")->valuestring, "8") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "type")->valuestring, "HomeAssistant") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "source")->valuestring, "ha") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "stateSource")->valuestring, "ha") == 0);
    CHECK(cJSON_GetObjectItem(d8, "powerOnDelay")->valueint == 0);
    CHECK(cJSON_GetObjectItem(d8, "interDeviceDelay")->valueint == 0);
    cJSON *d9 = cJSON_GetArrayItem(devs, 3);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(d9, "area")));
    CHECK(!cJSON_GetObjectItem(d9, "stateSource"));
    cJSON *mode = ha_find_command(d9, "mode");
    CHECK(mode && strcmp(cJSON_GetObjectItem(mode, "transport")->valuestring, "ha") == 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(mode, "options")) == 2);
    ha_merge_result_free(&res);

    /* the same catalog again: nothing changes */
    cJSON *before = cJSON_Duplicate(root, 1);
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    CHECK(!res.changed);
    CHECK(cJSON_Compare(before, root, 1));
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "8") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(before);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_kept_names(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);
    /* a command renamed on the Hub (the stored name wins; keptNames reports it) */
    cJSON *cmd = ha_find_command(ha_find_device(root, "8"), "toggle");
    cJSON_ReplaceItemInObject(cmd, "name", cJSON_CreateString("Lights"));
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    CHECK(!res.changed);
    CHECK(cJSON_GetArraySize(res.kept_names) == 1);
    cJSON *k = cJSON_GetArrayItem(res.kept_names, 0);
    CHECK(strcmp(cJSON_GetObjectItem(k, "name")->valuestring, "Lights") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(k, "sent")->valuestring, "PowerToggle") == 0);
    cmd = ha_find_command(ha_find_device(root, "8"), "toggle"); /* the merge rebuilt the tree */
    CHECK(strcmp(cJSON_GetObjectItem(cmd, "name")->valuestring, "Lights") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_clashes(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    /* "tv" is the name of device 1, "7" the id of device 7: both listed at once */
    const char *cat =
        "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
        "{\"key\":\"a\",\"name\":\"tv\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]},"
        "{\"key\":\"b\",\"name\":\"7\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]}]}";
    cJSON *before = cJSON_Duplicate(root, 1);
    CHECK(merge(root, cat, NULL, &ids, &res) == 400);
    if (cJSON_GetArraySize(res.clashes) != 2) fprintf(stderr, "clash test: %s\n", res.error);
    CHECK(cJSON_GetArraySize(res.clashes) == 2);
    cJSON *c0 = cJSON_GetArrayItem(res.clashes, 0);
    CHECK(strcmp(cJSON_GetObjectItem(c0, "key")->valuestring, "a") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(c0, "device")->valuestring, "1") == 0);
    CHECK(ids.next_id == 0); /* ids change only on success */
    ha_merge_result_free(&res);
    /* two commands of one entry with one name (case ignored): checked with the stored names */
    CHECK(merge(root, "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                "{\"key\":\"a\",\"name\":\"A\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":["
                "{\"key\":\"m\",\"name\":\"Go\",\"label\":\"M\",\"kind\":\"button\",\"class\":\"action\"},"
                "{\"key\":\"n\",\"name\":\"GO\",\"label\":\"N\",\"kind\":\"button\",\"class\":\"action\"}]}]}",
                NULL, &ids, &res) == 400);
    ha_merge_result_free(&res);
    cJSON_Delete(before);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_leave_export_and_prune(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);

    /* an activity names device 8 (lights) and its command PowerOn; the scenes are not named */
    cJSON *acts = J("{\"activities\":[{\"id\":\"100\",\"deviceIds\":[\"8\"],"
                    "\"startSequence\":[{\"type\":\"Command\",\"deviceId\":\"8\",\"command\":\"PowerOn\"}]}]}");
    cJSON *refs = ha_refs_new();
    ha_refs_add_devices(refs, root);
    ha_refs_add_tree(refs, acts);
    CHECK(ha_refs_device(refs, "8"));
    CHECK(!ha_refs_device(refs, "9"));
    CHECK(ha_refs_command(refs, "8", "PowerOn", "on"));

    /* a catalog without either entry: lights stay with exported false, the scenes go */
    const char *empty_cat = "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":[]}";
    CHECK(merge(root, empty_cat, refs, &ids, &res) == 0);
    CHECK(res.changed);
    CHECK(res.removed >= 1);
    cJSON *d8 = ha_find_device(root, "8");
    CHECK(d8 && !ha_is_exported(d8));
    CHECK(!ha_find_device(root, "9"));
    CHECK(ha_id_retired(ids.retired, "9"));
    /* the commands nothing names went with it; PowerOn stays */
    CHECK(ha_find_command(d8, "on") != NULL);
    CHECK(ha_find_command(d8, "brightness") == NULL);
    int n = 0, ne = 0;
    ha_counts(root, &n, &ne);
    CHECK(n == 1 && ne == 1);
    ha_merge_result_free(&res);
    cJSON_Delete(refs);

    /* the activity drops it: the next prune removes the device. An If step names a device and a
     * command in its condition and in its branches (docs/ACTIVITY_FSM_DESIGN.md 4.1, References) */
    cJSON_Delete(acts);
    acts = J("[{\"id\":\"100\",\"deviceIds\":[],\"startSequence\":[{\"type\":\"If\",\"on_unknown\":\"else\",\"when\":"
             "{\"not\":{\"all\":[{\"deviceId\":\"8\",\"is\":\"on\"}]}},\"then\":[{\"type\":\"If\",\"on_unknown\":\"else\","
             "\"when\":{\"deviceId\":\"1\",\"is\":\"on\"},\"then\":[],\"else\":[{\"type\":\"Command\","
             "\"deviceId\":\"1\",\"command\":\"Mute\"}]}],\"else\":[]}]}]");
    refs = ha_refs_new();
    ha_refs_add_tree(refs, acts);
    CHECK(ha_refs_device(refs, "8"));
    CHECK(ha_refs_command(refs, "1", "Mute", "mute"));
    ha_prune(root, refs, &ids);
    CHECK(ha_find_device(root, "8"));
    cJSON_Delete(refs);
    cJSON_Delete(acts);
    refs = ha_refs_new();
    ha_refs_add_devices(refs, root);
    CHECK(ha_prune(root, refs, &ids) >= 1);
    CHECK(!ha_find_device(root, "8"));
    CHECK(ha_id_retired(ids.retired, "8"));
    cJSON_Delete(refs);

    /* the lights come back: a new device with a new id (ids are not reused) */
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "10") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_retired_ring(void) {
    cJSON *r = cJSON_CreateArray();
    char id[16];
    for (int i = 0; i < HA_RETIRED_MAX + 10; i++) {
        snprintf(id, sizeof(id), "%d", 1000 + i);
        ha_retire_id(r, id);
    }
    CHECK(cJSON_GetArraySize(r) == HA_RETIRED_MAX);
    CHECK(!ha_id_retired(r, "1000"));
    CHECK(ha_id_retired(r, "1265"));
    ha_retire_id(r, "1265");
    CHECK(cJSON_GetArraySize(r) == HA_RETIRED_MAX);
    cJSON_Delete(r);
}

static void test_device_cap(void) {
    /* 64 kept devices with exported false that something names, then a catalog with one more */
    cJSON *root = J("{\"devices\":[]}");
    cJSON *devs = cJSON_GetObjectItem(root, "devices");
    cJSON *refs = ha_refs_new();
    for (int i = 0; i < HA_MAX_DEVICES; i++) {
        char txt[256];
        snprintf(txt, sizeof(txt), "{\"id\":\"%d\",\"name\":\"Old %d\",\"type\":\"HomeAssistant\",\"source\":\"ha\","
                 "\"group\":\"light\",\"area\":null,\"ha\":{\"key\":\"old%d\",\"exported\":false},\"commands\":[]}", 100 + i, i, i);
        cJSON_AddItemToArray(devs, J(txt));
        snprintf(txt, sizeof(txt), "{\"deviceId\":\"%d\"}", 100 + i);
        cJSON *one = J(txt);
        ha_refs_add_tree(refs, one);
        cJSON_Delete(one);
    }
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    const char *cat = "{\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                      "{\"key\":\"new\",\"name\":\"New\",\"group\":\"light\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]}]}";
    CHECK(merge(root, cat, refs, &ids, &res) == 400);
    CHECK(strstr(res.error, "at most 64") != NULL);
    CHECK(cJSON_GetArraySize(res.over) == HA_MAX_DEVICES);
    ha_merge_result_free(&res);
    cJSON_Delete(refs);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_device_save_rules(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);
    cJSON *d8 = ha_find_device(root, "8");
    char err[256];

    /* what a save may change */
    cJSON *p = J("{\"deviceId\":\"8\",\"name\":\"Living lights\",\"type\":\"homeassistant\",\"icon\":\"bulb\","
                 "\"hideOnRemote\":true,\"powerOnDelay\":500,\"manufacturer\":\"ignored\","
                 "\"powerOnSequence\":[{\"type\":\"Command\",\"deviceId\":\"8\",\"command\":\"PowerOn\"}]}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 0);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "icon")->valuestring, "bulb") == 0);
    CHECK(cJSON_GetObjectItem(d8, "powerOnDelay")->valueint == 500);
    CHECK(!cJSON_GetObjectItem(d8, "manufacturer"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(d8, "powerOnSequence")) == 1);
    cJSON_Delete(p);

    /* a catalog field that differs */
    p = J("{\"deviceId\":\"8\",\"name\":\"Other\"}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 400);
    cJSON_Delete(p);
    p = J("{\"deviceId\":\"8\",\"commands\":[]}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 400);
    cJSON_Delete(p);
    /* a power sequence naming another device's command */
    p = J("{\"deviceId\":\"8\",\"powerOffSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"PowerOn\"}]}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 400);
    cJSON_Delete(p);
    /* a power sequence step without deviceId still validates the command and keeps it referenced */
    p = J("{\"deviceId\":\"8\",\"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"NoSuchCmd\"}]}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 400);
    cJSON_Delete(p);
    p = J("{\"deviceId\":\"8\",\"powerOffSequence\":[{\"type\":\"Delay\",\"delay\":250},"
          "{\"type\":\"Command\",\"command\":\"PowerOn\"}],\"powerOnDelay\":999999}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 0);
    CHECK(cJSON_GetObjectItem(d8, "powerOnDelay")->valueint == 120000);
    cJSON_Delete(p);
    cJSON *drefs = ha_refs_new();
    ha_refs_add_devices(drefs, root);
    CHECK(!ha_refs_device(drefs, "8")); /* own power sequence keeps the command, not the device */
    CHECK(ha_refs_command(drefs, "8", "PowerOn", NULL));
    cJSON_Delete(drefs);

    /* seventh review of #423: stored form ("deviceId": "0" on delays and steps without deviceId)
     * and case-insensitive command matching; a command referenced via "0" is kept when unexported */
    p = J("{\"deviceId\":\"8\","
          "\"powerOnSequence\":[{\"type\":\"Delay\",\"command\":\"\",\"deviceId\":\"0\",\"delay\":500},"
          "{\"type\":\"Delay\",\"deviceId\":\"8\",\"delay\":300},"
          "{\"type\":\"Delay\",\"deviceId\":\"1\",\"delay\":100},"
          "{\"type\":\"Command\",\"deviceId\":\"0\",\"command\":\"poweron\"}],"
          "\"powerOffSequence\":[]}");
    CHECK(ha_device_save_apply(d8, p, err, sizeof(err)) == 0);
    cJSON_Delete(p);
    drefs = ha_refs_new();
    ha_refs_add_devices(drefs, root);
    CHECK(!ha_refs_device(drefs, "8"));
    CHECK(ha_refs_command(drefs, "8", "PowerOn", NULL));
    /* a catalog that stops listing PowerOn keeps it (exported: false) because powerOnSequence names it */
    {
        cJSON *copy = cJSON_Duplicate(root, 1);
        const char *cat_drop_on =
            "{\"action\":\"ha_catalog\",\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
            "{\"key\":\"lights\",\"name\":\"Living lights\",\"group\":\"light\",\"area\":\"Living room\",\"state\":true,"
            "\"commands\":[{\"key\":\"toggle\",\"name\":\"PowerToggle\",\"label\":\"Toggle\",\"kind\":\"switch\",\"class\":\"power_toggle\"}]}]}";
        CHECK(merge(copy, cat_drop_on, drefs, &ids, &res) == 0);
        cJSON *kept_on = ha_find_command(ha_find_device(copy, "8"), "on");
        CHECK(kept_on && !ha_is_exported(kept_on));
        ha_merge_result_free(&res);
        cJSON_Delete(copy);
    }
    cJSON_Delete(drefs);

    /* a plain device's name may not be an HA device's name or id (case ignored) */
    CHECK(ha_name_clash(root, "living LIGHTS", "1") == d8);
    CHECK(ha_name_clash(root, "8", "1") == d8);
    CHECK(ha_name_clash(root, "Living lights", "8") == NULL); /* itself */
    CHECK(ha_name_clash(root, "TV", NULL) == NULL);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_combined_rules(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);
    char err[256];

    cJSON *comb = J("{\"id\":\"20\",\"name\":\"Room\",\"type\":\"Combined\",\"transports\":[\"ir\",\"ha\"],\"commands\":["
                    "{\"id\":\"x1\",\"name\":\"Lights\",\"transport\":\"ha\",\"ha\":{\"device\":\"8\",\"key\":\"toggle\"}}]}");
    CHECK(ha_combined_check(root, comb, NULL, err, sizeof(err)) == 0);
    /* "ha" first */
    cJSON *bad = J("{\"id\":\"21\",\"type\":\"Combined\",\"transports\":[\"ha\",\"ir\"],\"commands\":[]}");
    CHECK(ha_combined_check(root, bad, NULL, err, sizeof(err)) == 400);
    cJSON_Delete(bad);
    /* pointing at nothing */
    bad = J("{\"id\":\"21\",\"type\":\"Combined\",\"transports\":[\"ir\",\"ha\"],\"commands\":["
            "{\"name\":\"X\",\"transport\":\"ha\",\"ha\":{\"device\":\"8\",\"key\":\"nope\"}}]}");
    CHECK(ha_combined_check(root, bad, NULL, err, sizeof(err)) == 400);
    cJSON_Delete(bad);

    /* a command that left the export: kept by the device that had it, refused as a new one */
    cJSON *cmd = ha_find_command(ha_find_device(root, "8"), "toggle");
    cJSON_ReplaceItemInObject(cJSON_GetObjectItem(cmd, "ha"), "exported", cJSON_CreateFalse());
    CHECK(ha_combined_check(root, comb, comb, err, sizeof(err)) == 0);
    CHECK(ha_combined_check(root, comb, NULL, err, sizeof(err)) == 400);
    CHECK(strstr(err, "not exported by Home Assistant") != NULL);
    /* a second new command pointing at the same unexported command on the same Combined device is refused */
    cJSON *comb2 = cJSON_Duplicate(comb, 1);
    cJSON_AddItemToArray(cJSON_GetObjectItem(comb2, "commands"),
                         J("{\"id\":\"x2\",\"name\":\"Lights2\",\"transport\":\"ha\",\"ha\":{\"device\":\"8\",\"key\":\"toggle\"}}"));
    CHECK(ha_combined_check(root, comb2, comb, err, sizeof(err)) == 400);
    CHECK(strstr(err, "not exported by Home Assistant") != NULL);
    cJSON_Delete(comb2);

    /* its "ha" command is a reference */
    cJSON *withc = cJSON_Duplicate(root, 1);
    cJSON_AddItemToArray(cJSON_GetObjectItem(withc, "devices"), cJSON_Duplicate(comb, 1));
    cJSON *refs = ha_refs_new();
    ha_refs_add_devices(refs, withc);
    CHECK(ha_refs_device(refs, "8"));
    CHECK(ha_refs_command(refs, "8", "PowerToggle", "toggle"));
    cJSON_Delete(refs);
    cJSON_Delete(withc);

    /* the shape of a saved "ha" command */
    cJSON *c = J("{\"id\":\"q\",\"name\":\"N\",\"keyCode\":\"\",\"raw\":\"\",\"repeats\":3,\"transport\":\"ir\"}");
    cJSON *req = J("{\"ha\":{\"device\":8,\"key\":\"on\",\"extra\":1}}");
    ha_command_shape(c, req);
    CHECK(cJSON_GetArraySize(c) == 4);
    CHECK(strcmp(cJSON_GetObjectItem(c, "transport")->valuestring, "ha") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(c, "ha"), "device")->valuestring, "8") == 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(c, "ha")) == 2);
    cJSON_Delete(req);
    cJSON_Delete(c);

    cJSON_Delete(comb);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

static void test_import_merge(void) {
    cJSON *stored = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(stored, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);
    char err[192];

    /* the file's HomeAssistant device is ignored, the stored ones are appended */
    cJSON *imp = J("{\"devices\":[{\"id\":\"1\",\"name\":\"TV\",\"type\":\"IR\"},"
                   "{\"id\":\"30\",\"name\":\"Old HA\",\"type\":\"HomeAssistant\"}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 1, NULL, err, sizeof(err)) == 0);
    cJSON *devs = cJSON_GetObjectItem(imp, "devices");
    CHECK(cJSON_GetArraySize(devs) == 3);
    CHECK(!ha_find_device(imp, "30"));
    CHECK(ha_find_device(imp, "8") && ha_find_device(imp, "9"));
    cJSON_Delete(imp);

    /* a file device named like a stored HA device, or with its id */
    imp = J("{\"devices\":[{\"id\":\"1\",\"name\":\"living lights\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 1, NULL, err, sizeof(err)) == 400);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"9\",\"name\":\"Fan\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 1, NULL, err, sizeof(err)) == 400);
    cJSON_Delete(imp);
    cJSON_Delete(ids.retired);
    cJSON_Delete(stored);
}

/* A remote map counted as 3.3 counts it (review of PR 8): a device's own page keeps its commands
 * but not the device; key layers, pages of missing devices and sections of missing activities
 * hold nothing; "-1" and other devices' pages do */
static void test_map_refs(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), cJSON_CreateArray()};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0); /* lights 8, scenes 9 */
    ha_merge_result_free(&res);
    cJSON *acts = J("{\"activities\":[{\"id\":\"10\",\"name\":\"Watch\"}]}");
    CHECK(!ha_any_unexported(root));

    cJSON *map = J("{\"devices\":{\"8\":{\"OK\":{\"deviceId\":\"8\",\"command\":\"PowerToggle\"}},"
                   "                 \"123\":{\"OK\":{\"deviceId\":\"9\",\"command\":\"Movie\"}}},"
                   " \"layers\":{\"shift\":{\"OK\":{\"deviceId\":\"9\",\"command\":\"Movie\"}}},"
                   " \"activities\":{\"55\":{\"OK\":{\"deviceId\":\"9\",\"command\":\"Mode\"}}}}");
    cJSON *refs = ha_refs_new();
    ha_refs_add_map(refs, map, root, acts);
    CHECK(!ha_refs_device(refs, "8"));                          /* its own page */
    CHECK(ha_refs_command(refs, "8", "PowerToggle", NULL));     /* ... names its command */
    CHECK(!ha_refs_device(refs, "9"));                          /* layer, missing device, missing activity */
    CHECK(!ha_refs_command(refs, "9", "Movie", NULL) && !ha_refs_command(refs, "9", "Mode", NULL));
    cJSON_Delete(refs);
    cJSON_Delete(map);

    map = J("{\"devices\":{\"1\":{\"OK\":{\"deviceId\":\"9\",\"command\":\"Movie\"}}},"
            " \"activities\":{\"-1\":{\"Home\":{\"deviceId\":\"8\",\"command\":\"PowerOn\"}},"
            "                 \"10\":{\"Mode\":{\"targetDevice\":\"9\",\"command\":\"Mode\"}}}}");
    refs = ha_refs_new();
    ha_refs_add_map(refs, map, root, acts);
    CHECK(ha_refs_device(refs, "9") && ha_refs_command(refs, "9", "Movie", NULL) && ha_refs_command(refs, "9", "Mode", NULL));
    CHECK(ha_refs_device(refs, "8") && ha_refs_command(refs, "8", "PowerOn", NULL));
    cJSON_Delete(refs);
    cJSON_Delete(map);

    /* device 8 leaves the export; bound only on its own page, it goes and its id is reported */
    cJSON *d8 = ha_find_device(root, "8");
    cJSON_ReplaceItemInObject(cJSON_GetObjectItem(d8, "ha"), "exported", cJSON_CreateFalse());
    CHECK(ha_any_unexported(root));
    map = J("{\"devices\":{\"8\":{\"OK\":{\"deviceId\":\"8\",\"command\":\"PowerToggle\"}}}}");
    refs = ha_refs_new();
    ha_refs_add_devices(refs, root);
    ha_refs_add_tree(refs, acts);
    ha_refs_add_map(refs, map, root, acts);
    CHECK(ha_prune(root, refs, &ids) == 1);
    CHECK(!ha_find_device(root, "8"));
    CHECK(cJSON_GetArraySize(ids.removed) == 1 && strcmp(cJSON_GetArrayItem(ids.removed, 0)->valuestring, "8") == 0);
    CHECK(ha_id_retired(ids.retired, "8"));
    CHECK(!ha_any_unexported(root));
    cJSON_Delete(refs);
    cJSON_Delete(map);

    /* an import may not give a retired id to a device; the message says what to do */
    char err[256] = "";
    cJSON *imp = J("{\"devices\":[{\"id\":\"8\",\"name\":\"Old box\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, root, ids.retired, 1, NULL, err, sizeof(err)) == 400);
    CHECK(strstr(err, "other ids") != NULL && strstr(err, "named Home Assistant devices: 8") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"9\",\"name\":\"Old box\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, root, ids.retired, 1, NULL, err, sizeof(err)) == 400);
    CHECK(strstr(err, "with ids of Home Assistant devices: 9") != NULL);
    cJSON_Delete(imp);
    /* every offending id is named at once (12.3 "Import") */
    imp = J("{\"devices\":[{\"id\":\"8\",\"name\":\"A\",\"type\":\"IR\"},{\"id\":\"9\",\"name\":\"B\",\"type\":\"IR\"},"
            "{\"id\":\"12\",\"name\":\"scenes living room\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, root, ids.retired, 1, NULL, err, sizeof(err)) == 400);
    CHECK(strstr(err, ": 9") && strstr(err, ": 8") && strstr(err, "names of Home Assistant devices: 12"));
    cJSON_Delete(imp);

    /* a catalog that drops the scenes, named by nothing: the merge's removal reports its id too
     * (the bridge drops its map page) */
    cJSON_Delete(ids.removed);
    ids.removed = cJSON_CreateArray();
    refs = ha_refs_new();
    CHECK(merge(root, "{\"action\":\"ha_catalog\",\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":[]}",
                refs, &ids, &res) == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(refs);
    CHECK(!ha_find_device(root, "9"));
    CHECK(cJSON_GetArraySize(ids.removed) == 1 && strcmp(cJSON_GetArrayItem(ids.removed, 0)->valuestring, "9") == 0);

    cJSON_Delete(acts);
    cJSON_Delete(ids.retired);
    cJSON_Delete(ids.removed);
    cJSON_Delete(root);
}

static void test_unexport_all(void) {
    cJSON *root = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    ha_merge_result_free(&res);
    cJSON *refs = ha_refs_new();
    cJSON *bind = J("{\"devices\":{\"1\":{\"keys\":[{\"targetDevice\":\"9\",\"command\":\"Movie\"}]}}}");
    ha_refs_add_tree(refs, bind);
    int removed = 0, kept = 0;
    CHECK(ha_unexport_all(root, refs, &ids, &removed, &kept) == 1);
    CHECK(removed == 1 && kept == 1);
    cJSON *d9 = ha_find_device(root, "9");
    CHECK(d9 && !ha_is_exported(d9));
    CHECK(ha_find_command(d9, "movie") && !ha_find_command(d9, "mode"));
    CHECK(!ha_find_device(root, "8"));
    cJSON_Delete(bind);
    cJSON_Delete(refs);
    cJSON_Delete(ids.retired);
    cJSON_Delete(root);
}

/* A downgrade and upgrade (review of #423): firmware without the bridge keeps a HomeAssistant
 * device's type and drops source, ha and the command fields at its next save. Without ha.key the
 * device is a plain one (12.3): not counted, not touched by a forget, its name still clashes. */
static const char *k_main_written =
    "{\"devices\":[{\"id\":\"1\",\"name\":\"TV\",\"type\":\"IR\",\"commands\":[{\"id\":\"c1\",\"name\":\"PowerOn\"}]},"
    "             {\"id\":\"8\",\"name\":\"Living lights\",\"type\":\"HomeAssistant\",\"powerOnDelay\":0,"
    "              \"commands\":[{\"id\":\"c_0001\",\"name\":\"PowerToggle\"},{\"id\":\"c_0002\",\"name\":\"PowerOn\"}]}]}";

static void test_plain_after_downgrade(void) {
    cJSON *root = J(k_main_written);
    cJSON *d8 = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "devices"), 1);
    CHECK(ha_is_typed(d8) && !ha_is_device(d8));
    CHECK(!ha_find_device(root, "8"));
    int n = -1, ne = -1;
    ha_counts(root, &n, &ne);
    CHECK(n == 0 && ne == 0);
    CHECK(!ha_any_unexported(root));
    CHECK(ha_name_clash(root, "Living lights", NULL) == NULL); /* a plain device: 3.x rules */

    /* its name still clashes with an entry */
    ha_ids_t ids = {0, cJSON_CreateArray(), cJSON_CreateArray()};
    ha_merge_result_t res;
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 400);
    CHECK(res.clashes && cJSON_GetArraySize(res.clashes) == 1);
    const cJSON *c0 = cJSON_GetArrayItem(res.clashes, 0);
    CHECK(strcmp(cJSON_GetObjectItem(c0, "key")->valuestring, "lights") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(c0, "device")->valuestring, "8") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(root);

    /* renamed by hand: the catalog makes new devices with new ids and leaves the old one alone */
    root = J(k_main_written);
    d8 = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "devices"), 1);
    cJSON_ReplaceItemInObject(d8, "name", cJSON_CreateString("Old lights"));
    CHECK(merge(root, k_catalog, NULL, &ids, &res) == 0);
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "9") == 0);
    CHECK(strcmp(dev_id_for(res.devices, "area:living_room:run"), "10") == 0);
    ha_merge_result_free(&res);
    cJSON *devs = cJSON_GetObjectItem(root, "devices");
    CHECK(cJSON_GetArraySize(devs) == 4);
    d8 = cJSON_GetArrayItem(devs, 1);
    CHECK(strcmp(cJSON_GetObjectItem(d8, "id")->valuestring, "8") == 0 && !ha_is_device(d8));
    CHECK(cJSON_GetObjectItem(d8, "ha") == NULL);
    ha_counts(root, &n, NULL);
    CHECK(n == 2);

    /* a forget counts and removes only the Home Assistant devices */
    cJSON *refs = ha_refs_new();
    int removed = -1, kept = -1;
    CHECK(ha_unexport_all(root, refs, &ids, &removed, &kept) == 1);
    CHECK(removed == 2 && kept == 0);
    CHECK(cJSON_GetArraySize(devs) == 2);
    CHECK(cJSON_GetArrayItem(devs, 1) == d8 && cJSON_GetObjectItem(d8, "ha") == NULL);
    CHECK(!ha_id_retired(ids.retired, "8"));
    cJSON_Delete(refs);

    /* a prune does not touch it either */
    refs = ha_refs_new();
    CHECK(ha_prune(root, refs, &ids) == 0);
    CHECK(cJSON_GetArraySize(devs) == 2);
    cJSON_Delete(refs);
    cJSON_Delete(ids.retired);
    cJSON_Delete(ids.removed);
    cJSON_Delete(root);
}

/* An import of a devices.json as main writes it: the file's HomeAssistant devices are dropped,
 * with or without ha.key, on a Hub with them and on one without them */
static void test_import_main_written_file(void) {
    char err[HA_ERR_MAX];
    long taken = -1;
    /* a Hub with Home Assistant devices */
    cJSON *stored = J(k_plain);
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(stored, k_catalog, NULL, &ids, &res) == 0); /* 8, 9 */
    ha_merge_result_free(&res);
    cJSON *imp = J("{\"devices\":[{\"id\":\"1\",\"name\":\"TV\",\"type\":\"IR\"},"
                   "{\"id\":\"30\",\"name\":\"Old lights\",\"type\":\"HomeAssistant\",\"commands\":[{\"name\":\"PowerOn\"}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 1, &taken, err, sizeof(err)) == 0);
    CHECK(taken == 0);
    cJSON *devs = cJSON_GetObjectItem(imp, "devices");
    CHECK(cJSON_GetArraySize(devs) == 3); /* TV, then the stored 8 and 9 */
    const cJSON *d;
    cJSON_ArrayForEach(d, devs) CHECK(strcmp(cJSON_GetObjectItem(d, "id")->valuestring, "30") != 0);
    cJSON_Delete(imp);
    cJSON_Delete(stored);
    cJSON_Delete(ids.retired);

    /* a Hub without them: those without ha.key are dropped there too, nothing is taken */
    stored = J(k_plain);
    imp = J(k_main_written);
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    CHECK(taken == 0);
    devs = cJSON_GetObjectItem(imp, "devices");
    CHECK(cJSON_GetArraySize(devs) == 1);
    CHECK(strcmp(cJSON_GetObjectItem(cJSON_GetArrayItem(devs, 0), "id")->valuestring, "1") == 0);
    cJSON_Delete(imp);
    cJSON_Delete(stored);
}

/* "Import on a Hub without them" (12.3): a backup restored on a reset Hub keeps its Home
 * Assistant devices and their ids; the first catalog finds them by key */
static void test_import_take(void) {
    char err[HA_ERR_MAX];
    /* the backup: two exported devices, 21 and 22 */
    cJSON *backup = J(k_plain);
    ha_ids_t ids = {21, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    CHECK(merge(backup, k_catalog, NULL, &ids, &res) == 0);
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "21") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(ids.retired);
    /* a plain device of that type in the file (no ha.key) is dropped */
    cJSON_AddItemToArray(cJSON_GetObjectItem(backup, "devices"),
                         J("{\"id\":\"40\",\"name\":\"Gone\",\"type\":\"HomeAssistant\",\"commands\":[]}"));

    cJSON *stored = J("{\"devices\":[]}");
    cJSON *imp = cJSON_Duplicate(backup, 1);
    long taken = 0;
    CHECK(ha_import_merge(imp, stored, NULL, 1, &taken, err, sizeof(err)) == 0); /* an instance stored: dropped */
    CHECK(taken == 0 && cJSON_GetArraySize(cJSON_GetObjectItem(imp, "devices")) == 2);
    cJSON_Delete(imp);

    imp = cJSON_Duplicate(backup, 1);
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    CHECK(taken == 22);
    cJSON *devs = cJSON_GetObjectItem(imp, "devices");
    CHECK(cJSON_GetArraySize(devs) == 4);
    /* stored last, every device and command out of the export */
    CHECK(!ha_is_device(cJSON_GetArrayItem(devs, 0)) && !ha_is_device(cJSON_GetArrayItem(devs, 1)));
    cJSON *d21 = ha_find_device(imp, "21");
    CHECK(d21 && cJSON_GetArrayItem(devs, 2) == d21 && !ha_is_exported(d21));
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItem(d21, "commands")) CHECK(!ha_is_exported(c));
    CHECK(ha_find_device(imp, "22") && !ha_find_device(imp, "40"));
    int n = 0, ne = 0;
    ha_counts(imp, &n, &ne);
    CHECK(n == 2 && ne == 2);

    /* the first catalog: same keys, same ids, exported again (haNextId raised above 22) */
    ha_ids_t ids2 = {taken + 1, cJSON_CreateArray(), NULL};
    CHECK(merge(imp, k_catalog, NULL, &ids2, &res) == 0);
    CHECK(strcmp(dev_id_for(res.devices, "lights"), "21") == 0);
    CHECK(strcmp(dev_id_for(res.devices, "area:living_room:run"), "22") == 0);
    CHECK(ha_is_exported(ha_find_device(imp, "21")));
    ha_merge_result_free(&res);
    cJSON_Delete(ids2.retired);
    cJSON_Delete(imp);

    /* the rules of 12.2: a name of another device, two with one key, more than 64 */
    imp = cJSON_Duplicate(backup, 1);
    cJSON_ReplaceItemInObject(cJSON_GetArrayItem(cJSON_GetObjectItem(imp, "devices"), 0), "name",
                              cJSON_CreateString("living LIGHTS"));
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL);
    cJSON_Delete(imp);
    imp = cJSON_Duplicate(backup, 1);
    cJSON *d22 = ha_find_device(imp, "22");
    cJSON_ReplaceItemInObject(cJSON_GetObjectItem(d22, "ha"), "key", cJSON_CreateString("lights"));
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[]}");
    for (int i = 0; i < HA_MAX_DEVICES + 1; i++) {
        char t[220];
        snprintf(t, sizeof(t), "{\"id\":\"%d\",\"name\":\"D%d\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"k%d\"},\"commands\":[]}",
                 100 + i, i, i);
        cJSON_AddItemToArray(cJSON_GetObjectItem(imp, "devices"), J(t));
    }
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    cJSON_Delete(imp);

    /* second review of #423: an earlier device named like a later one's id (both orders) */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"22\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"a\"},\"commands\":[]},"
            "{\"id\":\"22\",\"name\":\"B\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"b\"},\"commands\":[]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"A\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"a\"},\"commands\":[]},"
            "{\"id\":\"22\",\"name\":\"21\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"b\"},\"commands\":[]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    cJSON_Delete(imp);

    /* third review of #423: one device's commands with one ha.key (the first catalog would keep
     * one of them) are refused, naming the device; a keyless command does not count */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"PowerOn\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}},"
            "{\"name\":\"Loose\"},"
            "{\"name\":\"Off\",\"label\":\"Off\",\"kind\":\"button\",\"ha\":{\"key\":\"off\"}},"
            "{\"name\":\"Light On\",\"label\":\"Light On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL && strstr(err, "Lights") != NULL && strstr(err, "\"on\" twice") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"PowerOn\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}},{\"name\":\"Loose\"},{\"name\":\"Other\"}]},"
            "{\"id\":\"22\",\"name\":\"Fan\",\"type\":\"HomeAssistant\",\"group\":\"fan\",\"ha\":{\"key\":\"kb\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0); /* one key on two devices: fine */
    cJSON_Delete(imp);

    /* fourth review of #423: keys compare with case (On and on are taken); command names compare
     * without case, and both device and keyed command names must pass text_ok (1..63 bytes without
     * <, > or control characters); keyless commands are dropped and do not refuse the file */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"Upper\",\"label\":\"Up\",\"kind\":\"button\",\"ha\":{\"key\":\"On\"}},"
            "{\"name\":\"Lower\",\"label\":\"Low\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}},"
            "{\"name\":\"<b>Loose</b>\"},{\"name\":\"upper\"}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"Power\",\"label\":\"Power\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}},"
            "{\"name\":\"power\",\"label\":\"Power 2\",\"kind\":\"button\",\"ha\":{\"key\":\"off\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL && strstr(err, "Lights") != NULL && strstr(err, "power") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"<b>Lights</b>\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\\t1\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL);
    cJSON_Delete(imp);
    {
        char long_name[HA_TEXT_MAX + 2];
        memset(long_name, 'a', HA_TEXT_MAX + 1);
        long_name[HA_TEXT_MAX + 1] = '\0';
        char buf[320];
        snprintf(buf, sizeof(buf),
                 "{\"devices\":[{\"id\":\"21\",\"name\":\"%s\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
                 "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}", long_name);
        imp = J(buf);
        err[0] = '\0';
        CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
        CHECK(strstr(err, "21") != NULL);
        cJSON_Delete(imp);
        snprintf(buf, sizeof(buf),
                 "{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
                 "\"commands\":[{\"name\":\"%s\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}", long_name);
        imp = J(buf);
        err[0] = '\0';
        CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
        CHECK(strstr(err, "21") != NULL && strstr(err, "Lights") != NULL);
        cJSON_Delete(imp);
    }
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"<b>On</b>\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL && strstr(err, "Lights") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    err[0] = '\0';
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
    CHECK(strstr(err, "21") != NULL && strstr(err, "Lights") != NULL);
    cJSON_Delete(imp);

    /* fifth review of #423 (finding 3): a keyless command BEFORE a keyed one of the same name
     * does not refuse the file (dropped; kills the mutant that compares earlier keyless names) */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":\"power\"},{\"name\":\"Power\",\"label\":\"Power\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(ha_find_device(imp, "21"), "commands")) == 1);
    cJSON_Delete(imp);

    /* fifth review of #423 (finding 2): missing or non-string device or keyed command names are refused */
    {
        const char *bad_names[] = {
            "{\"devices\":[{\"id\":\"21\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":5,\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"Lights\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"ka\"},"
            "\"commands\":[{\"name\":5,\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            NULL
        };
        for (int i = 0; bad_names[i]; i++) {
            imp = J(bad_names[i]);
            err[0] = '\0';
            CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
            CHECK(strstr(err, "21") != NULL);
            cJSON_Delete(imp);
        }
    }

    /* fifth & sixth review of #423: catalog field rules, normalisation (including missing source
     * and area), and power sequences on taken devices and keyed commands */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"homeassistant\","
            "\"group\":\"media_player\",\"stateSource\":\"ha\","
            "\"ha\":{\"key\":\"tv\",\"exported\":true,\"junk\":1},"
            "\"powerOnSequence\":[{\"type\":\"Delay\",\"command\":\"\",\"deviceId\":\"0\",\"delay\":300},"
            "{\"type\":\"Delay\",\"deviceId\":\"21\",\"delay\":200},"
            "{\"type\":\"Delay\",\"deviceId\":\"1\",\"delay\":100},"
            "{\"type\":\"Command\",\"deviceId\":\"21\",\"command\":\"Power\"}],"
            "\"powerOffSequence\":[{\"type\":\"Command\",\"deviceId\":\"0\",\"command\":\"power\"}],"
            "\"commands\":[{\"name\":\"Input\",\"label\":\"Source\",\"transport\":\"ha\",\"kind\":\"select\","
            "\"options\":[\"HDMI 1\",\"HDMI 2\"],\"class\":\"input\",\"stateField\":\"input\","
            "\"ha\":{\"key\":\"src\",\"exported\":true,\"junk\":2}},"
            "{\"name\":\"Power\",\"label\":\"Power\",\"kind\":\"button\",\"options\":null,"
            "\"ha\":{\"key\":\"pwr\"}}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    {
        cJSON *d = ha_find_device(imp, "21");
        const char *dt = d ? cJSON_GetStringValue(cJSON_GetObjectItem(d, "type")) : NULL;
        const char *ds = d ? cJSON_GetStringValue(cJSON_GetObjectItem(d, "source")) : NULL;
        CHECK(dt && strcmp(dt, "HomeAssistant") == 0);
        CHECK(ds && strcmp(ds, "ha") == 0); /* source absent in file: set to "ha" */
        CHECK(d && cJSON_IsNull(cJSON_GetObjectItem(d, "area"))); /* area absent in file: defaults to null */
        CHECK(d && cJSON_GetObjectItem(cJSON_GetObjectItem(d, "ha"), "junk") == NULL);
        cJSON *c0 = d ? cJSON_GetArrayItem(cJSON_GetObjectItem(d, "commands"), 0) : NULL;
        cJSON *c1 = d ? cJSON_GetArrayItem(cJSON_GetObjectItem(d, "commands"), 1) : NULL;
        const char *c1t = c1 ? cJSON_GetStringValue(cJSON_GetObjectItem(c1, "transport")) : NULL;
        CHECK(c0 && cJSON_GetObjectItem(cJSON_GetObjectItem(c0, "ha"), "junk") == NULL);
        CHECK(c1t && strcmp(c1t, "ha") == 0);
        CHECK(c1 && cJSON_GetObjectItem(c1, "options") == NULL);
    }
    cJSON_Delete(imp);
    /* area: null and valid area string are both accepted */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"area\":null,"
            "\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    cJSON_Delete(imp);
    /* invalid or missing required catalog fields and bad power sequences are refused, naming 21 */
    {
        const char *bad_fields[] = {
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"bad!key\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"source\":\"elsewhere\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}", /* missing group */
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"not a group!\",\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"area\":\"<b>Living</b>\",\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"area\":123,\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"stateSource\":\"nonsense\",\"ha\":{\"key\":\"tv\"},\"commands\":[]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"bad!\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}", /* missing label */
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"<i>L</i>\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"transport\":\"ir\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"ha\":{\"key\":\"on\"}}]}]}", /* missing kind */
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"zzz\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"Sel\",\"label\":\"Sel\",\"kind\":\"select\",\"ha\":{\"key\":\"sel\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"Sel\",\"label\":\"Sel\",\"kind\":\"select\",\"options\":[],\"ha\":{\"key\":\"sel\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"Sel\",\"label\":\"Sel\",\"kind\":\"select\",\"options\":[\"<o>\"],\"ha\":{\"key\":\"sel\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"Sel\",\"label\":\"Sel\",\"kind\":\"select\",\"options\":[\"A\",\"A\"],\"ha\":{\"key\":\"sel\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"Btn\",\"label\":\"Btn\",\"kind\":\"button\",\"options\":[\"A\"],\"ha\":{\"key\":\"btn\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"class\":\"bogus\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"stateField\":\"nope\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"Strip\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"l\"},"
            "\"commands\":[{\"name\":\"W\",\"label\":\"W\",\"kind\":\"slider\",\"stateField\":\"color_temp\",\"range\":[6535,2000],"
            "\"ha\":{\"key\":\"w\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"Heating\",\"type\":\"HomeAssistant\",\"group\":\"climate\",\"ha\":{\"key\":\"c\"},"
            "\"commands\":[{\"name\":\"T\",\"label\":\"T\",\"kind\":\"slider\",\"stateField\":\"level\",\"range\":[15,32],\"step\":1,"
            "\"ha\":{\"key\":\"t\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"powerOnSequence\":[{\"type\":\"Command\",\"deviceId\":\"1\",\"command\":\"On\"}],"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"powerOffSequence\":[{\"type\":\"Command\",\"deviceId\":\"0\",\"command\":\"NoSuch\"}],"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"powerOffSequence\":[{\"type\":\"Command\",\"command\":\"NoSuch\"}],"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"powerOnSequence\":[{\"type\":\"Command\",\"command\":\"Loose\"}],"
            "\"commands\":[{\"name\":\"Loose\"},{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"ha\":{\"key\":\"on\"}}]}]}",
            "{\"devices\":[{\"id\":\"21\",\"name\":\"TV\",\"type\":\"HomeAssistant\",\"group\":\"media_player\",\"ha\":{\"key\":\"tv\"},"
            "\"powerOnSequence\":\"bad\",\"commands\":[]}]}",
            NULL
        };
        for (int i = 0; bad_fields[i]; i++) {
            imp = J(bad_fields[i]);
            err[0] = '\0';
            CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 400);
            CHECK(strstr(err, "21") != NULL);
            cJSON_Delete(imp);
        }
    }

    /* a target's range without its step and unit, from a backup of a Hub that did not know them, goes;
     * a white has the range alone */
    imp = J("{\"devices\":[{\"id\":\"21\",\"name\":\"Heating\",\"type\":\"HomeAssistant\",\"group\":\"climate\",\"ha\":{\"key\":\"c\"},"
            "\"commands\":[{\"name\":\"T\",\"label\":\"T\",\"kind\":\"slider\",\"stateField\":\"level\",\"range\":[15,32],\"ha\":{\"key\":\"t\"}},"
            "{\"name\":\"U\",\"label\":\"U\",\"kind\":\"slider\",\"stateField\":\"level\",\"range\":[15,32],\"step\":0.5,\"unit\":\"C\",\"ha\":{\"key\":\"u\"}},"
            "{\"name\":\"W\",\"label\":\"W\",\"kind\":\"slider\",\"stateField\":\"color_temp\",\"range\":[2000,6535],\"ha\":{\"key\":\"w\"}}]}]}");
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    {
        const cJSON *heating = ha_find_device(imp, "21");
        CHECK(ha_find_command(heating, "t") && !cJSON_GetObjectItem(ha_find_command(heating, "t"), "range"));
        CHECK(cJSON_GetObjectItem(ha_find_command(heating, "u"), "range") && cJSON_GetObjectItem(ha_find_command(heating, "u"), "step"));
        CHECK(cJSON_GetObjectItem(ha_find_command(heating, "w"), "range"));
    }
    cJSON_Delete(imp);

    /* ids that are not numbers are taken too (taken_max stays 0); a command without ha.key is
     * dropped, one with it is kept out of the export */
    imp = J("{\"devices\":[{\"id\":\"ha_a\",\"name\":\"A\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"a\"},"
            "\"commands\":[{\"name\":\"On\",\"label\":\"On\",\"kind\":\"button\",\"options\":null,\"range\":null,\"step\":null,\"unit\":null,\"ha\":{\"key\":\"on\"}},{\"name\":\"Loose\"}]},"
            "{\"id\":\"ha_b\",\"name\":\"B\",\"type\":\"HomeAssistant\",\"group\":\"light\",\"ha\":{\"key\":\"b\"},\"commands\":[]}]}");
    taken = -1;
    CHECK(ha_import_merge(imp, stored, NULL, 0, &taken, err, sizeof(err)) == 0);
    CHECK(taken == 0);
    CHECK(ha_find_device(imp, "ha_a") && ha_find_device(imp, "ha_b"));
    cJSON *cmds = cJSON_GetObjectItem(ha_find_device(imp, "ha_a"), "commands");
    CHECK(cJSON_GetArraySize(cmds) == 1);
    CHECK(!ha_is_exported(cJSON_GetArrayItem(cmds, 0)));
    CHECK(!cJSON_GetObjectItem(cJSON_GetArrayItem(cmds, 0), "options") && !cJSON_GetObjectItem(cJSON_GetArrayItem(cmds, 0), "range"));
    n = ne = 0;
    ha_counts(imp, &n, &ne);
    CHECK(n == 2 && ne == 2);
    cJSON_Delete(imp);

    cJSON_Delete(stored);
    cJSON_Delete(backup);
}

/* An entry may not be named like the id another new entry of the same catalog gets (review of
 * #423: ids were compared with names only for stored devices) */
static void test_new_id_clash(void) {
    cJSON *root = J(k_plain); /* the new entries get 8 and 9 */
    ha_ids_t ids = {0, cJSON_CreateArray(), NULL};
    ha_merge_result_t res;
    const char *cat = "{\"action\":\"ha_catalog\",\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
                      "{\"key\":\"a\",\"name\":\"9\",\"group\":\"g\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]},"
                      "{\"key\":\"b\",\"name\":\"Bee\",\"group\":\"g\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]}]}";
    CHECK(merge(root, cat, NULL, &ids, &res) == 400);
    CHECK(res.clashes && cJSON_GetArraySize(res.clashes) == 1);
    const cJSON *c0 = cJSON_GetArrayItem(res.clashes, 0);
    CHECK(strcmp(cJSON_GetObjectItem(c0, "key")->valuestring, "a") == 0);
    CHECK(cJSON_IsNull(cJSON_GetObjectItem(c0, "device")));
    ha_merge_result_free(&res);
    cJSON_Delete(root);
    /* its own new id is no clash */
    root = J(k_plain);
    cat = "{\"action\":\"ha_catalog\",\"instance\":\"" INST "\",\"name\":\"Home\",\"devices\":["
          "{\"key\":\"a\",\"name\":\"8\",\"group\":\"g\",\"area\":null,\"state\":false,\"commands\":[" ONE_CMD "]}]}";
    CHECK(merge(root, cat, NULL, &ids, &res) == 0);
    CHECK(strcmp(dev_id_for(res.devices, "a"), "8") == 0);
    ha_merge_result_free(&res);
    cJSON_Delete(root);
    cJSON_Delete(ids.retired);
}

/* Ids past HA_ID_MAX are not counted: max + 1 stays in a 32-bit long (MIPS) */
static void test_max_id(void) {
    cJSON *root = J("{\"devices\":[{\"id\":\"5\"},{\"id\":\"99999999999\"},{\"id\":\"2000000001\"},{\"id\":\"x7\"},"
                    "{\"id\":\"-3\"}]}");
    CHECK(ha_max_device_id(root) == 5);
    cJSON_AddItemToArray(cJSON_GetObjectItem(root, "devices"), J("{\"id\":\"2000000000\"}"));
    CHECK(ha_max_device_id(root) == 2000000000L);
    cJSON_Delete(root);
}

/* The instance id in either case (12.2) */
static void test_instance_case(void) {
    char cat[400];
    snprintf(cat, sizeof(cat), "{\"action\":\"ha_catalog\",\"instance\":\"%s\",\"name\":\"Home\",\"devices\":[]}",
             "8A0C5BD3E2C14B8F9D7E6A5B4C3D2E1F");
    CHECK(check_rc(cat) == 0);
    snprintf(cat, sizeof(cat), "{\"action\":\"ha_catalog\",\"instance\":\"%s\",\"name\":\"Home\",\"devices\":[]}",
             "8G0C5BD3E2C14B8F9D7E6A5B4C3D2E1F");
    CHECK(check_rc(cat) == 400);
}

int main(void) {
    test_format_rules();
    test_light_colour();
    test_thermostat();
    test_merge_new_and_unchanged();
    test_kept_names();
    test_clashes();
    test_leave_export_and_prune();
    test_retired_ring();
    test_device_cap();
    test_device_save_rules();
    test_combined_rules();
    test_import_merge();
    test_map_refs();
    test_unexport_all();
    test_plain_after_downgrade();
    test_import_main_written_file();
    test_import_take();
    test_new_id_clash();
    test_max_id();
    test_instance_case();
    if (g_fail) {
        fprintf(stderr, "test_ha_catalog: FAILED\n");
        return 1;
    }
    printf("test_ha_catalog: all passed\n");
    return 0;
}
