/* The physical navigation keys at the Hub (rf_state.c): navKeys of a context in the remote map read
 * as key codes, the SETTINGS_PUSH mode, and the one-time migration of the old Physical Button Nav
 * switch of the remote settings into navKeys of every context.
 * Build: see tests/suite.d/26-unit-tests-b.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "rf_state.h"
#include "rf_proto.h"
#include "rf_api.h"
#include "cJSON.h"
#include "rf_api_stubs.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } } while (0)

static void put(const char *dir, const char *name, const char *text) {
    char p[256]; snprintf(p, sizeof(p), "%s/%s", dir, name);
    FILE *f = fopen(p, "w"); fputs(text, f); fclose(f);
}
static cJSON *get(const char *dir, const char *name) {
    char p[256], b[8192] = {0}; snprintf(p, sizeof(p), "%s/%s", dir, name);
    FILE *f = fopen(p, "r"); if (!f) return NULL;
    size_t n = fread(b, 1, sizeof(b) - 1, f); fclose(f); b[n] = 0;
    return cJSON_Parse(b);
}
static const char *nav_of(cJSON *map, const char *ctx, const char *role) {
    cJSON *a = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "activities"), ctx);
    cJSON *k = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(a, "navKeys"), role);
    return cJSON_IsString(k) ? k->valuestring : "";
}

int main(void) {
    printf("[*] Hub navigation key tests...\n");
    char h[] = "/tmp/rf_navkeys_XXXXXX";
    if (!mkdtemp(h)) { perror("mkdtemp"); return 1; }
    char cfgdir[300]; snprintf(cfgdir, sizeof(cfgdir), "%s/config", h);
    if (mkdir(cfgdir, 0755) != 0) { perror("mkdir"); return 1; }

    /* navKeys read as codes: names the map uses, unknown names none */
    cJSON *e = cJSON_Parse("{\"navKeys\":{\"up\":\"DirectionUp\",\"select\":\"Select\",\"back\":\"Back\",\"left\":\"Nope\"}}");
    uint16_t k[RF_NAV_ROLE_COUNT];
    int n = rf_map_entry_nav_keys(e, k);
    CHECK(n == 3 && k[RF_NAV_ROLE_UP] == 0x0052 && k[RF_NAV_ROLE_SELECT] == 0x0058 && k[RF_NAV_ROLE_BACK] == 0x0225 &&
          k[RF_NAV_ROLE_LEFT] == 0 && k[RF_NAV_ROLE_DOWN] == 0, "navKeys read as key codes");
    cJSON_Delete(e);

    put(cfgdir, "activities.json", "{\"activities\":[{\"id\":-1,\"name\":\"Off\"},{\"id\":40001,\"name\":\"TV\"},{\"id\":\"40002\",\"name\":\"Music\"}]}");
    /* slot 1: the switch on, a map with bindings and no navigation keys */
    put(h, "remote_slot1_config.json", "{\"slot\":1,\"brightness\":2,\"physicalNavEnabled\":true,\"physical_nav\":1}");
    put(h, "remote_slot1_map.json", "{\"activities\":{\"40001\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolumeUp\"}}},\"devices\":{}}");
    /* slot 2: the switch off */
    put(h, "remote_slot2_config.json", "{\"slot\":2,\"physicalNavEnabled\":false,\"physical_nav\":0}");
    /* slot 3: the switch on, but the map already has navigation keys: they stay */
    put(h, "remote_slot3_config.json", "{\"slot\":3,\"physical_nav\":1}");
    put(h, "remote_slot3_map.json", "{\"activities\":{\"40002\":{\"navKeys\":{\"select\":\"Select\"}}}}");
    /* slot 4: the only activity is the fallback; slot 5: the fallback is "default" */
    put(h, "remote_slot4_config.json", "{\"slot\":4,\"physicalNavEnabled\":true}");
    put(h, "remote_slot4_map.json", "{\"activities\":{\"40001\":{\"Play\":{\"deviceId\":\"2\",\"command\":\"Play\"},\"screen_buttons\":[{\"label\":\"A\"}]}}}");
    put(h, "remote_slot5_config.json", "{\"slot\":5,\"physical_nav\":1}");
    put(h, "remote_slot5_map.json", "{\"activities\":{\"default\":{\"Mute\":{\"deviceId\":\"3\",\"command\":\"Mute\"}}}}");
    CHECK(rf_slot_nav_mode_in(h, 1) == RF_NAV_KEYS_NONE && rf_slot_nav_mode_in(h, 3) == RF_NAV_KEYS_PER_ACTIVITY &&
          rf_slot_nav_mode_in(h, 4) == RF_NAV_KEYS_NONE, "the mode follows the map's navigation keys");

    int changed = rf_migrate_physical_nav_in(h);
    CHECK(changed == 4, "four slots had the switch on");
    cJSON *m4 = get(h, "remote_slot4_map.json");
    cJSON *off4 = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(m4, "activities"), "-1");
    CHECK(cJSON_GetObjectItem(off4, "Play") && !cJSON_GetObjectItem(off4, "screen_buttons") &&
          strcmp(nav_of(m4, "-1", "select"), "Ha1") == 0 && strcmp(nav_of(m4, "40001", "select"), "Ha1") == 0,
          "slot 4: the only activity's keys stay the fallback in the new \"-1\", its own lists stay its own");
    cJSON_Delete(m4);
    cJSON *m5 = get(h, "remote_slot5_map.json");
    CHECK(!cJSON_GetObjectItem(cJSON_GetObjectItemCaseSensitive(m5, "activities"), "-1") &&
          strcmp(nav_of(m5, "default", "up"), "RockerUp") == 0, "slot 5: the keys go in \"default\", no \"-1\" is made");
    cJSON_Delete(m5);
    cJSON *m1 = get(h, "remote_slot1_map.json");
    CHECK(strcmp(nav_of(m1, "-1", "up"), "RockerUp") == 0 && strcmp(nav_of(m1, "-1", "select"), "Ha1") == 0 &&
          strcmp(nav_of(m1, "40001", "back"), "Ha3") == 0 && strcmp(nav_of(m1, "40002", "right"), "Ha4") == 0 &&
          strcmp(nav_of(m1, "40002", "left"), "Ha2") == 0 && strcmp(nav_of(m1, "40002", "down"), "RockerDown") == 0,
          "slot 1: no activity and every activity get the old keys");
    cJSON *b = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(m1, "activities"), "40001"), "VolumeUp");
    CHECK(cJSON_IsObject(b), "slot 1: the bindings stay");
    cJSON_Delete(m1);
    CHECK(rf_slot_nav_mode_in(h, 1) == RF_NAV_KEYS_PER_ACTIVITY, "slot 1: the mode is per activity now");
    cJSON *c1 = get(h, "remote_slot1_config.json");
    CHECK(c1 && !cJSON_GetObjectItem(c1, "physicalNavEnabled") && !cJSON_GetObjectItem(c1, "physical_nav") &&
          cJSON_GetObjectItem(c1, "brightness"), "slot 1: the switch leaves the settings, the rest stays");
    cJSON_Delete(c1);
    cJSON *c2 = get(h, "remote_slot2_config.json");
    char p2[300]; snprintf(p2, sizeof(p2), "%s/remote_slot2_map.json", h);
    CHECK(c2 && !cJSON_GetObjectItem(c2, "physical_nav") && access(p2, F_OK) != 0,
          "slot 2: the switch off leaves the settings, no map is written");
    cJSON_Delete(c2);
    cJSON *m3 = get(h, "remote_slot3_map.json");
    CHECK(strcmp(nav_of(m3, "40002", "select"), "Select") == 0 && strcmp(nav_of(m3, "-1", "up"), "") == 0,
          "slot 3: the navigation keys set already stay as they are");
    cJSON_Delete(m3);
    CHECK(rf_migrate_physical_nav_in(h) == 0, "a second run changes nothing");

    /* Off, gestures and a repeated key have no role (docs/API.md 7.6) */
    e = cJSON_Parse("{\"navKeys\":{\"back\":\"PowerOffActivity\",\"up\":\"SwipeUp\",\"left\":\"Tap\","
                    "\"select\":\"Play\",\"down\":\"Play\",\"right\":\"PwrOff\"}}");
    n = rf_map_entry_nav_keys(e, k);
    CHECK(n == 1 && k[RF_NAV_ROLE_DOWN] == 0x00B0 && k[RF_NAV_ROLE_SELECT] == 0 && k[RF_NAV_ROLE_UP] == 0 &&
          k[RF_NAV_ROLE_BACK] == 0 && k[RF_NAV_ROLE_LEFT] == 0 && k[RF_NAV_ROLE_RIGHT] == 0,
          "Off, a gesture and a key of another role are no navigation keys");
    cJSON_Delete(e);
    e = cJSON_Parse("{\"navKeys\":{\"select\":\"Mute\",\"back\":\"Mute\"}}");
    n = rf_map_entry_nav_keys(e, k);
    CHECK(n == 1 && k[RF_NAV_ROLE_SELECT] == 0x00E2 && k[RF_NAV_ROLE_BACK] == 0,
          "a key used twice keeps the first role in up, down, left, right, select, back order");
    cJSON_Delete(e);

    /* an entry with only its navigation keys or device order binds nothing of its own (the number pad rule) */
    e = cJSON_Parse("{\"navKeys\":{\"up\":\"RockerUp\"}}");
    CHECK(rf_map_entry_nav_only(e), "an entry with only navKeys is nav-only");
    cJSON_Delete(e);
    e = cJSON_Parse("{\"deviceOrder\":[\"2\",\"1\"]}");
    CHECK(rf_map_entry_nav_only(e), "an entry with only a deviceOrder is nav-only");
    cJSON_Delete(e);
    e = cJSON_Parse("{\"navKeys\":{\"up\":\"RockerUp\"},\"VolumeUp\":{\"command\":\"VolumeUp\"}}");
    CHECK(!rf_map_entry_nav_only(e), "an entry with a binding is not nav-only");
    cJSON_Delete(e);
    e = cJSON_Parse("{}");
    CHECK(!rf_map_entry_nav_only(e), "an empty entry is not nav-only (it ends the number pad, as before)");
    cJSON_Delete(e);

    /* a second Hub folder: a map that cannot be read, an older flat map, a map that cannot be saved */
    char h2[] = "/tmp/rf_navkeys2_XXXXXX";
    if (!mkdtemp(h2)) { perror("mkdtemp"); return 1; }
    char cfg2[300]; snprintf(cfg2, sizeof(cfg2), "%s/config", h2);
    if (mkdir(cfg2, 0755) != 0) { perror("mkdir"); return 1; }
    put(cfg2, "activities.json", "{\"activities\":[{\"id\":40001,\"name\":\"TV\"}]}");
    put(h2, "remote_slot1_config.json", "{\"slot\":1,\"physicalNavEnabled\":true}");
    put(h2, "remote_slot1_map.json", "{\"activities\":{\"40001\":{\"VolumeUp\":");
    put(h2, "remote_slot2_config.json", "{\"slot\":2,\"physical_nav\":1}");
    put(h2, "remote_slot2_map.json", "{\"40001\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"VolumeUp\"}},"
                                     "\"devices\":{\"1\":{\"screen_buttons\":[]}},\"layers\":{}}");
    CHECK(rf_nav_keys_apply_legacy_in(h2, 1) < 0, "a map that cannot be read is a failure, not \"has keys\"");
    CHECK(rf_migrate_physical_nav_in(h2) == 1, "only the flat map's slot changed");
    cJSON *bad = get(h2, "remote_slot1_map.json");
    CHECK(bad == NULL, "slot 1: the map that cannot be read is left as it was, not replaced");
    cJSON_Delete(bad);
    cJSON *cb = get(h2, "remote_slot1_config.json");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cb, "physicalNavEnabled")), "slot 1: the switch stays for the next start");
    cJSON_Delete(cb);
    cJSON *flat = get(h2, "remote_slot2_map.json");
    cJSON *facts = cJSON_GetObjectItemCaseSensitive(flat, "activities");
    CHECK(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(facts, "40001"), "VolumeUp")) &&
          !cJSON_GetObjectItemCaseSensitive(flat, "40001") && cJSON_GetObjectItemCaseSensitive(flat, "devices") &&
          cJSON_GetObjectItemCaseSensitive(flat, "layers") && !cJSON_GetObjectItemCaseSensitive(facts, "devices") &&
          strcmp(nav_of(flat, "40001", "select"), "Ha1") == 0 && strcmp(nav_of(flat, "-1", "up"), "RockerUp") == 0,
          "slot 2: a flat map's activities move into \"activities\" with their bindings, devices and layers stay");
    cJSON_Delete(flat);
    /* an empty map file holds nothing to keep: it gets the keys like a missing one */
    put(h2, "remote_slot4_map.json", "");
    CHECK(rf_nav_keys_apply_legacy_in(h2, 4) == 1, "an empty map file is written with the keys, as a missing one");
    cJSON *em = get(h2, "remote_slot4_map.json");
    CHECK(strcmp(nav_of(em, "40001", "select"), "Ha1") == 0, "slot 4: the empty map now has the keys");
    cJSON_Delete(em);

    /* activities.json there but not readable: a failure, the switch stays for the next start */
    {
        char h3[] = "/tmp/rf_navkeys3_XXXXXX";
        if (!mkdtemp(h3)) { perror("mkdtemp"); return 1; }
        char cfg3[300]; snprintf(cfg3, sizeof(cfg3), "%s/config", h3);
        mkdir(cfg3, 0755);
        put(cfg3, "activities.json", "{\"activities\":[{\"id\":10,");
        put(h3, "remote_slot1_config.json", "{\"physicalNavEnabled\":true}");
        put(h3, "remote_slot1_map.json", "{\"activities\":{\"10\":{\"VolumeUp\":{\"deviceId\":\"1\",\"command\":\"V\"}}}}");
        CHECK(rf_nav_keys_apply_legacy_in(h3, 1) < 0, "an activities.json that cannot be read is a failure");
        CHECK(rf_migrate_physical_nav_in(h3) == 0, "so the migration changes nothing");
        cJSON *c3 = get(h3, "remote_slot1_config.json");
        cJSON *m3b = get(h3, "remote_slot1_map.json");
        CHECK(cJSON_IsTrue(cJSON_GetObjectItem(c3, "physicalNavEnabled")) && strcmp(nav_of(m3b, "-1", "up"), "") == 0,
              "the switch stays and the map is not written (not Off alone)");
        cJSON_Delete(c3);
        cJSON_Delete(m3b);
    }

    /* no activities.json at all (a Hub without activities): fine, Off gets the keys and the
     * switch goes; it is not tried again at every start */
    {
        char h4[] = "/tmp/rf_navkeys4_XXXXXX";
        if (!mkdtemp(h4)) { perror("mkdtemp"); return 1; }
        put(h4, "remote_slot1_config.json", "{\"physicalNavEnabled\":true,\"layout\":\"grid\"}");
        put(h4, "remote_slot1_map.json", "{\"activities\":{}}");
        CHECK(rf_migrate_physical_nav_in(h4) == 1, "no activities.json: the migration changes the slot");
        cJSON *c4 = get(h4, "remote_slot1_config.json");
        cJSON *m4 = get(h4, "remote_slot1_map.json");
        CHECK(m4 && strcmp(nav_of(m4, "-1", "up"), "RockerUp") == 0 && strcmp(nav_of(m4, "-1", "back"), "Ha3") == 0,
              "no activities.json: Off has the keys");
        CHECK(c4 && !cJSON_GetObjectItem(c4, "physicalNavEnabled") && cJSON_GetObjectItem(c4, "layout"),
              "no activities.json: the switch is gone, the other settings stay");
        cJSON_Delete(c4);
        cJSON_Delete(m4);
    }

    if (geteuid() != 0) {
        /* a map that may not be opened (EACCES) is not "no file": it is not written over */
        put(h2, "remote_slot5_map.json", "{\"activities\":{\"40001\":{\"VolumeUp\":{}}}}");
        char mp[300]; snprintf(mp, sizeof(mp), "%s/remote_slot5_map.json", h2);
        chmod(mp, 0200);
        CHECK(rf_nav_keys_apply_legacy_in(h2, 5) < 0, "a map that may not be opened is a failure, not a missing map");
        chmod(mp, 0644);
        cJSON *pm = get(h2, "remote_slot5_map.json");
        CHECK(pm && strcmp(nav_of(pm, "-1", "up"), "") == 0, "and it is left as it was");
        cJSON_Delete(pm);
        /* a map that cannot be saved (folder read-only): the switch stays */
        char ro[300]; snprintf(ro, sizeof(ro), "%s/ro", h2);
        mkdir(ro, 0755);
        put(ro, "remote_slot3_map.json", "{\"activities\":{}}");
        chmod(ro, 0555);
        CHECK(rf_nav_keys_apply_legacy_in(ro, 3) < 0, "a map that cannot be saved is a failure");
        chmod(ro, 0755);
    }

    if (g_failures) { printf("[-] Hub navigation key tests: %d failed\n", g_failures); return 1; }
    printf("[+] Hub navigation key tests passed\n");
    return 0;
}
