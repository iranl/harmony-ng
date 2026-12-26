#include "hub_info.h"
#include "platform.h"
#include "mfg_id.h"
#include "hub_network_util.h"
#include "harmony_version.h"
#include "ir_i2s.h"
#include "http_api_ota.h"

#include <unistd.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/utsname.h>
#include <sys/sysinfo.h>

static uint32_t g_mem_total_kb;
static unsigned char g_ram_mb;

uint32_t hub_info_mem_total_kb(void) { return g_mem_total_kb; }
unsigned hub_info_ram_mb(void) { return g_ram_mb; }

static char g_hub_id[MFG_UNITID_MAX] = "unknown";
/* IR outputs: 7 on a Hub Pro 2400 (skin 115: built-in emitters and jacks 1 to 6, issue #827), else 3 */
static int g_ir_outputs = 3;

int hub_info_ir_outputs(void) { return g_ir_outputs; }
static int g_hub_id_fallback = 1;

/* Flags added by each item of the spec as it lands (2.2) */
static const char *const k_capabilities[] = {
    "events",
    "snapshot",
    "ws_auth",
    "ws_keepalive",
    "ir_raw",
    "ir_capture",
    "mdns",
    "legacy",
    "mqtt_v2",
    "rf_wake",
    "update_state",
    "sleep_timer",
    "device_state",
    "device_state_reports",
    "device_state_commands",
    "input_switching",
    "plugin_reply",
    "plugin_state",
    "bt_ack",
    "device_inputs",
    "device_power",
    "activity_help_fix", /* GET /api/activity/help, POST /api/activity/help/fix (API.md 4.11) */
    "activity_keys", /* POST /api/activity-key, GET /api/activity-keys, activity_key (API.md 4.12) */
    "favorites",     /* GET /api/favorites, POST /api/favorite, favorite (4.13) */
    "remote_ir",     /* "RF remote" output (controlPort bit 0x80), GET/DELETE /api/ir-learned, ir_learned */
    /* API.md 12.1 to 12.6: the bridge, the catalog, the exported devices, the commands with the
     * bindings' fixed values, the state and the bridge status. Announced per discussion #461; the
     * remote capability filter (12.3 "Remotes") follows in step 2, and until then the remotes get
     * no HomeAssistant devices in their lists. */
    "ha_bridge",
    "sleep_timer_actions", /* the get_sleep_timer and sleep_timer actions, WebSocket and MQTT (10.6e) */
    "device_command",      /* the event of every command sent to a device (API.md 14) */
    "backup_secrets",      /* an export leaves the secrets out, an import keeps the Hub's (API.md 9) */
    "fsm",                 /* complete, on_fail, class, the frames' result, step-answer (API.md 4.3a, 4.6, 10.9) */
    "step_conditions",     /* If steps in the sequences of an activity (API.md 4.6c) */
    "plugin_events",       /* a manifest's "events": the Hub sends them to the plugin (PLUGINS.md) */
    "linked_devices",      /* linkedDevices of a device (API.md 3.12) */
    "activity_target",     /* target in the activity state while one starts or stops (API.md 4.2, 10.8) */
    "device_state_media",  /* title, artist, album, elapsed, duration on device_state (API.md 13.4, 13.5) */
    "activity_restart",    /* POST /api/activity-restart, restart_activity; a stop while off re-sends (API.md 4.3b, 4.4) */
    "ha_light_color",      /* a light's white temperature and colour: stateField color_temp and hue (API.md 12.2, 13.4) */
    "ha_climate",          /* a thermostat: a slider with range, step and unit, stateField mode and fan_mode, the
                            * state's mode, fan_mode and temperature (API.md 12.2, 13.4) */
    "ha_value_by",         /* a slider's "by" in the catalog, "by" in ha_command (API.md 12.2, 12.4) */
    NULL
};

static int mac_fallback(char *out, size_t out_len) {
    char ip[32] = {0}, mask[32] = {0}, mac[32] = {0}, ifname[32];
    net_get_iface_ip_mask_mac(platform_wifi_iface(ifname, sizeof(ifname)), ip, sizeof(ip), mask, sizeof(mask),
                              mac, sizeof(mac));
    if (PLATFORM_OS_MANAGED && !mac[0]) {
        /* a system without Wi-Fi: the interface of the default route */
        char gw[64], dmask[64], dif[32];
        net_get_network_details(dif, sizeof(dif), gw, sizeof(gw), dmask, sizeof(dmask), mac, sizeof(mac));
    }
    size_t n = 0;
    for (const char *p = mac; *p && n + 1 < out_len; p++) {
        if (isxdigit((unsigned char)*p)) out[n++] = (char)tolower((unsigned char)*p);
    }
    out[n] = '\0';
    return (n == 12) ? 0 : -1;
}

void hub_info_init(const char *mfg_path) {
    struct sysinfo si;
    g_mem_total_kb = 0;
    if (sysinfo(&si) == 0 && si.mem_unit) {
        uint64_t kib = (uint64_t)si.totalram * si.mem_unit / 1024;
        if (kib <= UINT32_MAX) g_mem_total_kb = (uint32_t)kib;
    }
    g_ram_mb = hub_ram_class(g_mem_total_kb);

    const char *path = (mfg_path && mfg_path[0]) ? mfg_path : getenv("HARMONY_MFG_FILE");
    uint8_t skin = 0;
    if (mfg_read_skin(path, &skin) == 0 && skin == 115) g_ir_outputs = 7;
    if (mfg_read_unitid(path, g_hub_id, sizeof(g_hub_id)) == 0) {
        g_hub_id_fallback = 0;
        printf("[+] Hub id %s (mfg partition)\n", g_hub_id);
        return;
    }
    g_hub_id_fallback = 1;
    if (mac_fallback(g_hub_id, sizeof(g_hub_id)) == 0) {
        fprintf(stderr, "[!] No unit id in the mfg partition: hub_id falls back to the %s MAC %s\n",
                PLATFORM_OS_MANAGED ? "network adapter's" : "ath0", g_hub_id);
    } else {
        snprintf(g_hub_id, sizeof(g_hub_id), "unknown");
        fprintf(stderr, "[!] No unit id in the mfg partition and no Wi-Fi MAC: hub_id is \"unknown\"\n");
    }
}

const char *hub_info_id(void) {
    return g_hub_id;
}

int hub_info_id_is_fallback(void) {
    return g_hub_id_fallback;
}

cJSON *hub_info_capabilities(void) {
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;
    for (int i = 0; k_capabilities[i]; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(k_capabilities[i]));
    }
    return arr;
}

/* Before this the clock has not been set: 2024-01-01 */
#define HUB_CLOCK_VALID_EPOCH 1704067200L

long hub_info_uptime_sec(void) {
    double up = 0;
    FILE *f = fopen("/proc/uptime", "r");
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
    }
    return (long)up;
}

long hub_info_boot_time(void) {
#ifdef TEST_HARNESS
    /* the harness runs on a host whose clock is set; this file simulates a Hub before SNTP */
    const char *unset = getenv("HARMONY_TEST_CLOCK_UNSET_FILE");
    if (unset && unset[0] && access(unset, F_OK) == 0) return 0;
#endif
    long now = (long)time(NULL);
    if (now < HUB_CLOCK_VALID_EPOCH) return 0;
    return now - hub_info_uptime_sec();
}

void hub_info_add_status_fields(cJSON *obj, const struct hub_settings *settings) {
    if (!obj) return;
    cJSON_AddStringToObject(obj, "hub_id", g_hub_id);
    cJSON_AddStringToObject(obj, "version", HARMONY_VERSION);
    cJSON_AddStringToObject(obj, "commit", HARMONY_COMMIT);
    cJSON_AddNumberToObject(obj, "api_version", HUB_API_VERSION);
    cJSON *caps = hub_info_capabilities();
    if (caps) cJSON_AddItemToObject(obj, "capabilities", caps);
    cJSON_AddNumberToObject(obj, "ir_outputs", g_ir_outputs);
    cJSON_AddBoolToObject(obj, "legacy_enabled", settings ? (settings->legacy_enabled ? 1 : 0) : 0);
    cJSON_AddBoolToObject(obj, "mdns_enabled", settings ? (settings->mdns_enabled ? 1 : 0) : 1);
    long boot = hub_info_boot_time();
    if (boot > 0) cJSON_AddNumberToObject(obj, "boot_time", (double)boot);
    else cJSON_AddNullToObject(obj, "boot_time");
    hub_info_add_ir_capture(obj);
    ota_update_state_fields(obj); /* pushed again on a change: the update_state event */
}

void hub_info_add_ir_capture(cJSON *obj) {
    if (!obj) return;
    cJSON_AddBoolToObject(obj, "ir_capture", ir_i2s_capture_mode_enabled() ? 1 : 0);
    char err[160];
    if (ir_i2s_capture_mode_error(err, sizeof(err))) cJSON_AddStringToObject(obj, "ir_capture_error", err);
}

void hub_info_firmware(char *buf, size_t len) {
    struct utsname u;
    FILE *f;
    if (!buf || len == 0) return;
    buf[0] = '\0';
    f = fopen("/etc/version", "r");
    if (f) {
        if (!fgets(buf, (int)len, f)) buf[0] = '\0';
        fclose(f);
        buf[strcspn(buf, "\r\n")] = '\0';
    }
    if (!buf[0]) snprintf(buf, len, "%s", uname(&u) == 0 ? u.release : "unknown");
}
