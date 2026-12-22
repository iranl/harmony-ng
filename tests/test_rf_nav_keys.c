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

    if (g_failures) { printf("[-] Hub navigation key tests: %d failed\n", g_failures); return 1; }
    printf("[+] Hub navigation key tests passed\n");
    return 0;
}
