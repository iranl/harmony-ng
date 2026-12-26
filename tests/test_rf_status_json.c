/*
 * Unit test of hub_rf's status builder (rf_api.c rf_build_status_json): the full form is the
 * GET /api/rf/status object; the stable form (RF_STATUS_STABLE_ONLY) leaves the link counters and
 * the battery voltage out, so it changes only when the status hub_daemon pushes as rf_status did.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_rf_status_json.c payload/source/rf_state.c \
 *            payload/source/rf_api.c payload/source/cJSON.c -lpthread -lm
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>
#include <time.h>
#include <sys/syscall.h>

#include "rf_state.h"
#include "rf_api.h"
#include "cJSON.h"

#include "rf_api_stubs.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } } while (0)

static cJSON *parse(const char *s) {
    cJSON *j = cJSON_Parse(s);
    CHECK(j != NULL, "status is valid JSON");
    return j;
}

/* CLOCK_MONOTONIC as the test sets it, in ms; 0 = the real clock */
static uint64_t s_clock_ms;
int clock_gettime(clockid_t id, struct timespec *ts) {
    if (id != CLOCK_MONOTONIC || !s_clock_ms) return (int)syscall(SYS_clock_gettime, id, ts);
    ts->tv_sec = (time_t)(s_clock_ms / 1000);
    ts->tv_nsec = (long)(s_clock_ms % 1000) * 1000000L;
    return 0;
}

/* link.last_seen_s of slot 1 for a frame that came at seen_ms, in a status whose time is now_ms */
static double last_seen_s(uint64_t seen_ms, uint64_t now_ms) {
    static char body[8192];
    s_clock_ms = seen_ms;
    mark_remote_slot_active(1);
    s_clock_ms = now_ms;
    rf_build_status_json(body, sizeof(body), 0);
    s_clock_ms = 0;
    cJSON *j = parse(body);
    cJSON *link = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(j, "slots"), 0), "link");
    double seen = cJSON_GetNumberValue(cJSON_GetObjectItem(link, "last_seen_s"));
    cJSON_Delete(j);
    return seen;
}

int main(void) {
    printf("rf_build_status_json test\n");
    /* A paired Harmony Ultimate in slot 1 (Juniper family, skin 0x64) */
    g_paired_remotes[0].active = true;
    g_paired_remotes[0].rf_addr[0] = 0xE5; g_paired_remotes[0].rf_addr[1] = 0xF6;
    g_paired_remotes[0].rf_addr[2] = 0x07; g_paired_remotes[0].rf_addr[3] = 0x18;
    g_paired_remotes[0].model = REMOTE_MODEL_JUNIPER;
    g_paired_remotes[0].equad_id = RF_EQUAD_JUNIPER;
    g_remote_versions[0].skin = RF_SKIN_ULTIMATE;
    snprintf(g_remote_versions[0].sw_version, sizeof(g_remote_versions[0].sw_version), "2.2.0");
    g_remote_versions[0].config_version = 7;
    g_config_version = 7;
    g_remote_batteries[0].percent = 80;
    g_remote_batteries[0].charging = 0;
    g_remote_batteries[0].voltage_mv = 3950;
    g_remote_link[0].frames_rx = 10;

    static char full[8192], stable_a[8192], stable_b[8192]; /* 6 slots, as hub_rf */
    int n = rf_build_status_json(full, sizeof(full), 0);
    CHECK(n > 0 && n == (int)strlen(full), "full form built");
    CHECK(g_radio_writes == 0, "no radio query without RF_STATUS_QUERY_RADIO");
    cJSON *j = parse(full);
    if (j) {
        cJSON *slots = cJSON_GetObjectItem(j, "slots");
        cJSON *s1 = cJSON_GetArrayItem(slots, 0);
        cJSON *bat = cJSON_GetObjectItem(s1, "battery");
        cJSON *link = cJSON_GetObjectItem(s1, "link");
        CHECK(cJSON_GetObjectItem(bat, "voltage_mv")->valueint == 3950, "full form has the voltage");
        CHECK(cJSON_GetObjectItem(link, "frames_rx")->valueint == 10, "full form has the link counters");
        CHECK(cJSON_GetObjectItem(s1, "in_sync")->type == cJSON_True, "in_sync when versions match");
        CHECK(cJSON_GetObjectItem(bat, "percent")->valueint == 80, "percent");
        cJSON_Delete(j);
    }

    CHECK(rf_build_status_json(stable_a, sizeof(stable_a), RF_STATUS_STABLE_ONLY) > 0, "stable form built");
    j = parse(stable_a);
    if (j) cJSON_Delete(j);

    /* Link counters and voltage change: stable form identical */
    g_remote_link[0].frames_rx = 500;
    g_remote_link[0].acked_ok = 20;
    g_remote_batteries[0].voltage_mv = 3900;
    CHECK(rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY) > 0, "stable form rebuilt");
    CHECK(strcmp(stable_a, stable_b) == 0, "link counters and voltage are not a change");

    /* Battery percent: a change */
    g_remote_batteries[0].percent = 79;
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "battery percent is a change");
    strcpy(stable_a, stable_b);

    /* Charging flag, config sync, pairing mode, slot going inactive: changes */
    g_remote_batteries[0].charging = 1;
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "charging is a change");
    strcpy(stable_a, stable_b);
    g_config_version = 8;
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "hub config version is a change");
    strcpy(stable_a, stable_b);
    g_pairing_mode = true;
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "pairing mode is a change");
    strcpy(stable_a, stable_b);
    g_paired_remotes[0].active = false;
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "slot active is a change");

    /* Unit id (RF_MSG_UNIT_ID): absent until reported, then in both forms, and a change */
    g_paired_remotes[0].active = true;
    rf_build_status_json(full, sizeof(full), 0);
    CHECK(strstr(full, "remote_id") == NULL, "no remote_id before the remote reported one");
    rf_build_status_json(stable_a, sizeof(stable_a), RF_STATUS_STABLE_ONLY);
    snprintf(g_remote_versions[0].remote_id, sizeof(g_remote_versions[0].remote_id), "20140101120000-000002");
    rf_build_status_json(full, sizeof(full), 0);
    j = parse(full);
    if (j) {
        cJSON *s1 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "slots"), 0);
        cJSON *rid = cJSON_GetObjectItem(s1, "remote_id");
        CHECK(cJSON_IsString(rid) && strcmp(rid->valuestring, "20140101120000-000002") == 0, "remote_id in slot 1");
        cJSON *s2 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "slots"), 1);
        CHECK(cJSON_GetObjectItem(s2, "remote_id") == NULL, "slot 2 without a remote_id");
        cJSON_Delete(j);
    }
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) != 0, "a reported remote_id is a change (pushed)");

    /* Every slot is listed, in slot order, empty or not */
    rf_build_status_json(full, sizeof(full), 0);
    j = parse(full);
    CHECK(j && cJSON_GetArraySize(cJSON_GetObjectItem(j, "slots")) == MAX_PAIRED_REMOTES, "all six slots listed while 3 to 6 are empty");
    cJSON_Delete(j);
    g_paired_remotes[4].active = true;
    g_paired_remotes[4].rf_addr[0] = 0x11;
    static char six[8192];
    CHECK(rf_build_status_json(six, sizeof(six), 0) > 0, "status with a remote in slot 5 built");
    j = parse(six);
    if (j) {
        cJSON *slots = cJSON_GetObjectItem(j, "slots");
        cJSON *s5 = cJSON_GetArrayItem(slots, 4);
        CHECK(cJSON_GetArraySize(slots) == MAX_PAIRED_REMOTES && s5 && cJSON_GetObjectItem(s5, "slot")->valueint == 5,
              "the remote in slot 5 is listed fifth");
        CHECK(cJSON_IsTrue(cJSON_GetObjectItem(s5, "active")), "slot 5 active");
        cJSON_Delete(j);
    }
    for (int i = 2; i < MAX_PAIRED_REMOTES; i++) {
        g_paired_remotes[i].active = true;
        g_paired_remotes[i].rf_addr[0] = 0x11;
        g_remote_batteries[i].voltage_mv = 3950;
        g_remote_link[i].frames_rx = 4000000000u;
    }
    CHECK(rf_build_status_json(six, sizeof(six), 0) > 0, "status of 6 paired remotes fits 8 KB");
    for (int i = 2; i < MAX_PAIRED_REMOTES; i++) {
        g_paired_remotes[i].active = false;
        memset(g_paired_remotes[i].rf_addr, 0, sizeof(g_paired_remotes[i].rf_addr));
    }
    char vjson[256];
    CHECK(rf_state_version_json(1, vjson, sizeof(vjson)) > 0 && strstr(vjson, "\"remote_id\":\"20140101120000-000002\"") != NULL,
          "version file JSON carries the remote_id");
    CHECK(rf_state_version_json(2, vjson, sizeof(vjson)) > 0 && strstr(vjson, "remote_id") == NULL,
          "version file JSON without a remote_id when none");
    CHECK(rf_state_version_json(7, vjson, sizeof(vjson)) == -1, "version file JSON rejects slot 7");

    /* A config push rewrites the version file: the unit id and skin must stay in it, so a hub_rf
     * restart (which reads the file back) still knows the remote and its model */
    {
        char dir[] = "/tmp/rfverXXXXXX";
        CHECK(mkdtemp(dir) != NULL, "temp dir for the version file");
        g_rf_version_dir = dir;
        remote_version_t orig = g_remote_versions[0];
        g_remote_versions[0].skin = 0x64;
        snprintf(g_remote_versions[0].sw_version, sizeof(g_remote_versions[0].sw_version), "2.3.0");
        g_remote_versions[0].config_version = 29;
        g_remote_versions[0].caps = RF_CAP_BUTTON_ICONS | RF_CAP_TIME64_KERNEL | RF_CAP_UI_STATE;
        rf_state_save_version_file(1);
        rf_state_note_config_pushed(1, 30);
        memset(&g_remote_versions[0], 0, sizeof(g_remote_versions[0]));
        rf_state_load_version_file(1);
        CHECK(g_remote_versions[0].config_version == 30, "config push: new config version in the file");
        CHECK(strcmp(g_remote_versions[0].remote_id, "20140101120000-000002") == 0, "config push: remote_id kept in the file");
        CHECK(g_remote_versions[0].skin == 0x64, "config push: skin kept in the file");
        CHECK(strcmp(g_remote_versions[0].sw_version, "2.3.0") == 0, "config push: software version kept");
        CHECK(g_remote_versions[0].caps == (RF_CAP_BUTTON_ICONS | RF_CAP_TIME64_KERNEL | RF_CAP_UI_STATE),
              "config push: all three bytes of the caps kept in the file");
        CHECK(rf_image_runs_on("v4", 0), "a v4 image runs on any remote");
        CHECK(!rf_image_runs_on("v4-time64", RF_CAP_BUTTON_ICONS), "a v4-time64 image not sent to a stock-kernel remote");
        CHECK(rf_image_runs_on("v4-time64", RF_CAP_TIME64_KERNEL), "a v4-time64 image sent to a remote with the time64 kernel");

        /* needs_kernel6 in GET /api/rf/status for a v4-time64 image */
        const char *orig_plat = g_rf_image_platform;
        g_rf_image_platform = "v4-time64";
        g_remote_versions[0].caps = RF_CAP_BUTTON_ICONS;
        rf_build_status_json(full, sizeof(full), 0);
        j = parse(full);
        if (j) {
            cJSON *s1 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "slots"), 0);
            CHECK(cJSON_IsTrue(cJSON_GetObjectItem(s1, "needs_kernel6")),
                  "needs_kernel6 is true for v4-time64 without RF_CAP_TIME64_KERNEL");
            cJSON_Delete(j);
        }
        g_remote_versions[0].caps = RF_CAP_BUTTON_ICONS | RF_CAP_TIME64_KERNEL | RF_CAP_UI_STATE;
        rf_build_status_json(full, sizeof(full), 0);
        j = parse(full);
        if (j) {
            cJSON *s1 = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "slots"), 0);
            CHECK(cJSON_IsFalse(cJSON_GetObjectItem(s1, "needs_kernel6")),
                  "needs_kernel6 is false when RF_CAP_TIME64_KERNEL is set");
            cJSON_Delete(j);
        }
        g_rf_image_platform = orig_plat;
        g_remote_versions[0] = orig;
        char vp[64];
        snprintf(vp, sizeof(vp), "%s/remote_slot1_version.json", dir);
        unlink(vp);
        rmdir(dir);
        g_rf_version_dir = "/data/harmony";
    }
    g_remote_versions[0].remote_id[0] = '\0';
    rf_build_status_json(stable_b, sizeof(stable_b), RF_STATUS_STABLE_ONLY);
    CHECK(strcmp(stable_a, stable_b) == 0, "clearing the remote_id (unpair) restores the previous form");

    /* Radio query only when asked and the Hub address is unknown */
    rf_build_status_json(full, sizeof(full), RF_STATUS_QUERY_RADIO);
    CHECK(g_radio_writes == 1, "radio queried with RF_STATUS_QUERY_RADIO and no address");

    /* The age of the last frame; 0 when the receive thread stamped it after the status took its time */
    CHECK(last_seen_s(100000, 106000) == 6, "last_seen_s is the age in seconds");
    CHECK(last_seen_s(106000, 105999) == 0, "last_seen_s is 0 for a frame newer than the status");
    CHECK(last_seen_s(4294967296ULL + 5000, 4294967296ULL + 14000) == 9, "last_seen_s after 50 days of uptime");
    g_paired_remotes[0].last_seen_mono_s = 0;
    rf_build_status_json(full, sizeof(full), 0);
    CHECK(strstr(full, "\"last_seen_s\":-1}") != NULL, "last_seen_s is -1 before the first frame");

    /* Too small a buffer fails cleanly */
    char tiny[64];
    CHECK(rf_build_status_json(tiny, sizeof(tiny), 0) == -1, "small buffer gives -1");

    if (g_failures) {
        printf("%d check(s) FAILED\n", g_failures);
        return 1;
    }
    printf("All rf_build_status_json checks passed\n");
    return 0;
}
