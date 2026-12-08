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

    /* the activity drops it: the next prune removes the device */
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
    CHECK(ha_import_merge(imp, stored, NULL, err, sizeof(err)) == 0);
    cJSON *devs = cJSON_GetObjectItem(imp, "devices");
    CHECK(cJSON_GetArraySize(devs) == 3);
    CHECK(!ha_find_device(imp, "30"));
    CHECK(ha_find_device(imp, "8") && ha_find_device(imp, "9"));
    cJSON_Delete(imp);

    /* a file device named like a stored HA device, or with its id */
    imp = J("{\"devices\":[{\"id\":\"1\",\"name\":\"living lights\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, stored, NULL, err, sizeof(err)) == 400);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"9\",\"name\":\"Fan\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, stored, NULL, err, sizeof(err)) == 400);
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
    CHECK(ha_import_merge(imp, root, ids.retired, err, sizeof(err)) == 400);
    CHECK(strstr(err, "another id") != NULL);
    cJSON_Delete(imp);
    imp = J("{\"devices\":[{\"id\":\"9\",\"name\":\"Old box\",\"type\":\"IR\"}]}");
    CHECK(ha_import_merge(imp, root, ids.retired, err, sizeof(err)) == 400);
    CHECK(strstr(err, "another id") != NULL && strstr(err, "Scenes Living room") != NULL);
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

int main(void) {
    test_format_rules();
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
    if (g_fail) {
        fprintf(stderr, "test_ha_catalog: FAILED\n");
        return 1;
    }
    printf("test_ha_catalog: all passed\n");
    return 0;
}
