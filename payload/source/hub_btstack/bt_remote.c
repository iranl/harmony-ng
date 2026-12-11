#include "bt_remote.h"
#include "bt_pairing.h"
#include "bt_hid.h"
#include "bt_listen.h"
#include "../net_device.h"
#include <sys/stat.h>

#ifndef DEVICES_FILE
#define DEVICES_FILE "/data/harmony/config/devices.json"
#endif

static cJSON *g_cached_map_json = NULL;
static btstack_timer_source_t g_remote_watchdog_timer;
static bool g_remote_watchdog_active = false;
static char g_active_remote_btn[64] = "";

static btstack_timer_source_t g_remote_wake_grace_timer;
static bool g_remote_wake_grace_active = true;

static uint64_t get_time_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (ts.tv_nsec / 1000000ULL);
}
static uint64_t g_remote_btn_down_ms = 0;
static uint64_t g_remote_btn_last_repeat_ms = 0;

const char *parse_button(const uint8_t *data, uint16_t len) {
    if (len < 1) return NULL;

    /* Report ID 0x01: Keyboard report [0x01, mod, res, k1, ...] */
    if (data[0] == 0x01 && len >= 3) {
        uint8_t k = (len >= 4 && data[1] == 0) ? data[3] : data[2];
        if (k == 0x00) return NULL; // Release
        switch (k) {
            case 0x52: return "up";
            case 0x51: return "down";
            case 0x50: return "left";
            case 0x4F: return "right";
            case 0x28: return "select";
            case 0x29: return "back";
            case 0x4A: return "home";
            case 0x80: return "vol_up";
            case 0x81: return "vol_down";
            case 0x1E: return "1"; case 0x1F: return "2"; case 0x20: return "3";
            case 0x21: return "4"; case 0x22: return "5"; case 0x23: return "6";
            case 0x24: return "7"; case 0x25: return "8"; case 0x26: return "9";
            case 0x27: return "0";
            default: return NULL;
        }
    }

    /* Raw keyboard report without Report ID [mod, res, k1, ...] (len == 8) */
    if (len == 8) {
        uint8_t k = (data[1] == 0 && data[3] != 0) ? data[3] : data[2];
        if (k != 0x00) {
            switch (k) {
                case 0x52: return "up";
                case 0x51: return "down";
                case 0x50: return "left";
                case 0x4F: return "right";
                case 0x28: return "select";
                case 0x29: return "back";
                case 0x4A: return "home";
                case 0x80: return "vol_up";
                case 0x81: return "vol_down";
                case 0x1E: return "1"; case 0x1F: return "2"; case 0x20: return "3";
                case 0x21: return "4"; case 0x22: return "5"; case 0x23: return "6";
                case 0x24: return "7"; case 0x25: return "8"; case 0x26: return "9";
                case 0x27: return "0";
                default: break;
            }
        }
    }

    /* Report ID 0x02 or direct 16-bit Consumer Control */
    uint16_t cc = 0;
    if (data[0] == 0x02 && len >= 3) {
        cc = data[1] | (data[2] << 8);
    } else if (len >= 2) {
        cc = data[0] | (data[1] << 8);
    }
    if (cc == 0x0000) return NULL; // Release

    switch (cc) {
        case 0x0042: return "up";
        case 0x0043: return "down";
        case 0x0044: return "left";
        case 0x0045: return "right";
        case 0x0041: return "select";
        case 0x0223: return "home";
        case 0x0224: return "back";
        case 0x0030: return "power";
        case 0x01BB: return "input";
        case 0x00E2: return "mute";
        case 0x00E9: return "vol_up";
        case 0x00EA: return "vol_down";
        case 0x0069: return "red";
        case 0x006A: return "green";
        case 0x006C: return "yellow";
        case 0x006B:
        case 0x006D: return "blue";
        case 0x0061: return "guide";
        case 0x008D: return "live_tv";
        case 0x01BD: return "info";
        case 0x009C: return "ch_up";
        case 0x009D: return "ch_down";
        case 0x0077: return "youtube";
        case 0x0078: return "netflix";
        case 0x0079: return "prime_video";
        case 0x007A: return "google_play";
        case 0x0096: return "settings";
        case 0x0221: return "assistant";
        case 0x022A: return "watchlist";
        default: return NULL;
    }
}

void trigger_http_post(const char *endpoint, const char *json_body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct sockaddr_in addr;
    struct timeval tv = { .tv_sec = 1, .tv_usec = 500000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(DAEMON_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return;
    }
    char req[512];
    size_t blen = json_body ? strlen(json_body) : 0;
    snprintf(req, sizeof(req),
             "POST %s HTTP/1.1\r\n"
             "Host: 127.0.0.1:%d\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %zu\r\n"
             "Connection: close\r\n\r\n%s",
             endpoint, DAEMON_PORT, blen, json_body ? json_body : "");
    ssize_t w = write(fd, req, strlen(req));
    (void)w;
    close(fd);
}

char *read_entire_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 500000) { fclose(f); return NULL; }
    char *buf = (char *)malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, sz, f);
    buf[rd] = 0;
    fclose(f);
    return buf;
}

void bt_remote_invalidate_map(void) {
    if (g_cached_map_json) {
        cJSON_Delete(g_cached_map_json);
        g_cached_map_json = NULL;
    }
}

cJSON *get_cached_map(void) {
    if (g_cached_map_json) return g_cached_map_json;
    char *buf = read_entire_file(MAP_FILE);
    if (buf) {
        g_cached_map_json = cJSON_Parse(buf);
        free(buf);
    }
    return g_cached_map_json;
}

void read_current_activity(char *out, size_t outlen) {
    FILE *f = fopen("/tmp/activity_target", "r");
    if (!f) f = fopen("/tmp/current_activity", "r");
    if (!f) f = fopen(CURRENT_ACT_FILE, "r");
    if (f) {
        if (fgets(out, outlen, f)) {
            fclose(f);
            char *p = out + strlen(out) - 1;
            while (p >= out && (*p == '\r' || *p == '\n' || *p == ' ')) *p-- = 0;
            if (out[0]) return;
        } else {
            fclose(f);
        }
    }
    snprintf(out, outlen, "-1");
}

int is_bt_device_id(const char *target) {
    if (!target || !target[0]) return 0;
    if (strncmp(target, "bt", 2) == 0 || strcasecmp(target, "bluetooth") == 0 || strcasecmp(target, "bthid") == 0) return 1;

    #define BT_DEV_CACHE_SZ 32
    static struct {
        char id[64];
        int is_bt;
    } s_dev_cache[BT_DEV_CACHE_SZ];
    static int s_cache_head = 0;

    /* The answers hold until devices.json changes (a save writes a new file: another inode, size or
     * time): a device converted to combined, or turned into a Bluetooth one, is seen at once */
    static time_t s_cache_mtime;
    static off_t s_cache_size;
    static ino_t s_cache_ino;
    struct stat dst;
    if (stat(DEVICES_FILE, &dst) != 0) memset(&dst, 0, sizeof(dst));
    if (dst.st_mtime != s_cache_mtime || dst.st_size != s_cache_size || dst.st_ino != s_cache_ino) {
        memset(s_dev_cache, 0, sizeof(s_dev_cache));
        s_cache_head = 0;
        s_cache_mtime = dst.st_mtime;
        s_cache_size = dst.st_size;
        s_cache_ino = dst.st_ino;
    }

    for (int i = 0; i < BT_DEV_CACHE_SZ; i++) {
        if (s_dev_cache[i].id[0] && strcmp(s_dev_cache[i].id, target) == 0) {
            return s_dev_cache[i].is_bt;
        }
    }

    int is_bt = 0;
    const char *dpath = DEVICES_FILE;
    FILE *f = fopen(dpath, "r");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz <= 1000000) {
            char *buf = (char *)malloc(sz + 1);
            if (buf) {
                size_t n = fread(buf, 1, sz, f);
                buf[n] = 0;
                cJSON *root = cJSON_Parse(buf);
                free(buf);
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        cJSON *item = NULL;
                        cJSON_ArrayForEach(item, devs) {
                            cJSON *j_id = cJSON_GetObjectItemCaseSensitive(item, "id");
                            char id_str[64] = {0};
                            if (j_id) {
                                if (cJSON_IsNumber(j_id)) snprintf(id_str, sizeof(id_str), "%ld", (long)j_id->valuedouble);
                                else if (cJSON_IsString(j_id) && j_id->valuestring) strncpy(id_str, j_id->valuestring, sizeof(id_str) - 1);
                            }
                            cJSON *j_name = cJSON_GetObjectItemCaseSensitive(item, "name");
                            const char *name_str = (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : "";
                            if ((id_str[0] && strcmp(id_str, target) == 0) ||
                                (name_str && name_str[0] && strcasecmp(name_str, target) == 0)) {
                                cJSON *j_type = cJSON_GetObjectItemCaseSensitive(item, "type");
                                cJSON *j_cp = cJSON_GetObjectItemCaseSensitive(item, "controlPort");
                                if (j_type && cJSON_IsString(j_type) && strcasecmp(j_type->valuestring, "BT") == 0) {
                                    is_bt = 1;
                                } else if (device_is_combined(item)) {
                                    /* not a Bluetooth device as a whole: hub_daemon sends each key
                                     * over its command's own transport (Bluetooth keys through the
                                     * key pipe), as for any device that is not BT */
                                    is_bt = 0;
                                } else if (j_cp && cJSON_IsNumber(j_cp) && (int)j_cp->valuedouble == 32) {
                                    is_bt = 1;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root);
                }
            }
        }
        fclose(f);
    }

    strncpy(s_dev_cache[s_cache_head].id, target, sizeof(s_dev_cache[s_cache_head].id) - 1);
    s_dev_cache[s_cache_head].id[sizeof(s_dev_cache[s_cache_head].id) - 1] = '\0';
    s_dev_cache[s_cache_head].is_bt = is_bt;
    s_cache_head = (s_cache_head + 1) % BT_DEV_CACHE_SZ;
    return is_bt;
}

bool is_remote_release_packet(const uint8_t *data, uint16_t len) {
    if (!data || len < 1) return false;
    if (data[0] == 0x01 && len >= 3) {
        uint8_t k = (len >= 4 && data[1] == 0) ? data[3] : data[2];
        return (k == 0x00 && data[1] == 0);
    }
    if (len == 8) {
        uint8_t k = (data[1] == 0 && data[3] != 0) ? data[3] : data[2];
        return (k == 0x00 && data[0] == 0);
    }
    if (data[0] == 0x02 && len >= 3) {
        uint16_t cc = (uint16_t)data[1] | ((uint16_t)data[2] << 8);
        return (cc == 0x0000);
    }
    if (len >= 2 && len < 8 && data[0] != 0x01) {
        uint16_t cc = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
        return (cc == 0x0000);
    }
    return false;
}

static void remote_wake_grace_timeout_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    g_remote_wake_grace_active = false;
    hub_bt_log_debug("Remote wake grace window closed; full hold-mode active");
}

static void remote_watchdog_timeout_handler(btstack_timer_source_t *ts) {
    UNUSED(ts);
    g_remote_wake_grace_active = false;
    g_remote_btn_down_ms = 0;
    g_remote_btn_last_repeat_ms = 0;
    if (g_active_remote_btn[0]) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Remote hold watchdog expired (auto-release): %s", g_active_remote_btn);
        hub_bt_log_debug(msg);
        dispatch_button_event(g_active_remote_btn, 0 /* release */);
        g_active_remote_btn[0] = 0;
    }
}

void dispatch_button_event(const char *btn, int is_press) {
    if (!btn || !btn[0]) return;
    if (is_press == 1) {
        strncpy(g_last_btn, btn, sizeof(g_last_btn) - 1);
        g_last_seen = time(NULL);
        update_status("ready");

        struct stat est;
        if (stat(BT_EVENT_FILE, &est) == 0 && est.st_size > LOG_MAX_BYTES) {
            unlink(BT_EVENT_FILE ".1");
            rename(BT_EVENT_FILE, BT_EVENT_FILE ".1");
        }
        FILE *ef = fopen(BT_EVENT_FILE, "a");
        if (ef) {
            fprintf(ef, "{\"timestamp\":%ld,\"button\":\"%s\",\"bdaddr\":\"%s\",\"event\":\"down\"}\n",
                    (long)g_last_seen, btn, bd_addr_to_str(remote_device.addr));
            fclose(ef);
        }

        char msg[160];
        snprintf(msg, sizeof(msg), "Button pressed: %s", btn);
        hub_bt_log_debug(msg);

        /* Forward raw button event to daemon for MQTT (fire and forget) */
        char mqtt_body[256];
        snprintf(mqtt_body, sizeof(mqtt_body),
                 "{\"command\":\"%s\",\"action\":\"press\",\"source\":\"bt_remote\"}",
                 btn);
        trigger_http_post("/api/button-press", mqtt_body);
    } else if (is_press == 2) {
        char msg[160];
        snprintf(msg, sizeof(msg), "Button repeat/hold: %s", btn);
        hub_bt_log_debug(msg);

        char mqtt_body[256];
        snprintf(mqtt_body, sizeof(mqtt_body),
                 "{\"command\":\"%s\",\"action\":\"hold\",\"source\":\"bt_remote\"}",
                 btn);
        trigger_http_post("/api/button-press", mqtt_body);
    } else {
        FILE *ef = fopen(BT_EVENT_FILE, "a");
        if (ef) {
            fprintf(ef, "{\"timestamp\":%ld,\"button\":\"%s\",\"bdaddr\":\"%s\",\"event\":\"up\"}\n",
                    (long)time(NULL), btn, bd_addr_to_str(remote_device.addr));
            fclose(ef);
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Button released: %s", btn);
        hub_bt_log_debug(msg);
        if (g_remote_wake_grace_active) {
            g_remote_wake_grace_active = false;
            btstack_run_loop_remove_timer(&g_remote_wake_grace_timer);
            hub_bt_log_debug("Remote first button released; wake grace window ended");
        }

        char mqtt_body[256];
        snprintf(mqtt_body, sizeof(mqtt_body),
                 "{\"command\":\"%s\",\"action\":\"release\",\"source\":\"bt_remote\"}",
                 btn);
        trigger_http_post("/api/button-press", mqtt_body);
    }

    char act_id[32] = "-1";
    read_current_activity(act_id, sizeof(act_id));

    cJSON *map = get_cached_map();
    if (!map) {
        if (!is_press) send_host_release_all();
        log_msg("Mapping file not available or invalid JSON");
        return;
    }

    cJSON *activities = cJSON_GetObjectItemCaseSensitive(map, "activities");
    if (!activities || !cJSON_IsObject(activities)) activities = map;

    cJSON *btn_obj = NULL;
    if (act_id[0] && strcmp(act_id, "-1") != 0) {
        cJSON *act_obj = cJSON_GetObjectItemCaseSensitive(activities, act_id);
        if (act_obj && cJSON_IsObject(act_obj)) {
            btn_obj = cJSON_GetObjectItemCaseSensitive(act_obj, btn);
        }
    }
    if (!btn_obj) {
        cJSON *def_obj = cJSON_GetObjectItemCaseSensitive(activities, "-1");
        if (!def_obj) def_obj = cJSON_GetObjectItemCaseSensitive(activities, "default");
        if (def_obj && cJSON_IsObject(def_obj)) {
            btn_obj = cJSON_GetObjectItemCaseSensitive(def_obj, btn);
        }
    }

    if (!btn_obj || !cJSON_IsObject(btn_obj)) {
        if (!is_press) send_host_release_all();
        char msg[160];
        snprintf(msg, sizeof(msg), "Button '%s' unmapped for activity %s", btn, act_id);
        hub_bt_log_debug(msg);
        return;
    }

    cJSON *j_act = cJSON_GetObjectItemCaseSensitive(btn_obj, "action");
    if (!j_act) j_act = cJSON_GetObjectItemCaseSensitive(btn_obj, "type");
    const char *action = (j_act && cJSON_IsString(j_act)) ? j_act->valuestring : "";

    cJSON *j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "deviceId");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "targetDevice");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "activityId");
    if (!j_tgt) j_tgt = cJSON_GetObjectItemCaseSensitive(btn_obj, "targetActivity");
    const char *target = (j_tgt && cJSON_IsString(j_tgt)) ? j_tgt->valuestring : "";

    cJSON *j_cmd = cJSON_GetObjectItemCaseSensitive(btn_obj, "command");
    const char *cmd = (j_cmd && cJSON_IsString(j_cmd)) ? j_cmd->valuestring : "";

    char msg[160];
    if (strcmp(action, "passthrough_bt") == 0 && cmd[0]) {
        if (!g_host_connected || !g_host_hid_cid) {
            if (!g_host_reconnect_active) {
                bd_addr_t tgt;
                if (get_pinned_host_target(tgt)) start_host_reconnect(tgt, 20);
                else try_connect_host();
            }
        }
        if (g_host_connected && g_host_hid_cid) {
            if (is_press == 1) {
                int hold_mode = g_remote_wake_grace_active ? 0 : 1;
                send_host_named_key_ex(cmd, hold_mode);
                snprintf(msg, sizeof(msg), "Dispatched passthrough_bt %s: %s%s", hold_mode ? "hold" : "tap", cmd, g_remote_wake_grace_active ? " (wake-grace tap)" : "");
            } else if (is_press == 0) {
                send_host_release_all();
                snprintf(msg, sizeof(msg), "Dispatched passthrough_bt release: %s", cmd);
            }
        } else {
            snprintf(msg, sizeof(msg), "passthrough_bt dropped (host connecting/offline): %s", cmd);
        }
        hub_bt_log_debug(msg);
    } else if (strcmp(action, "device_cmd") == 0 && target[0] && cmd[0]) {
        if (is_bt_device_id(target)) {
            if (!g_host_connected || !g_host_hid_cid) {
                if (!g_host_reconnect_active) {
                    bd_addr_t tgt;
                    if (get_pinned_host_target(tgt)) start_host_reconnect(tgt, 20);
                    else try_connect_host();
                }
            }
            if (g_host_connected && g_host_hid_cid) {
                if (is_press == 1) {
                    int hold_mode = g_remote_wake_grace_active ? 0 : 1;
                    if (send_host_named_key_ex(cmd, hold_mode)) {
                        snprintf(msg, sizeof(msg), "Dispatched device_cmd %s to BT host: dev=%s cmd=%s%s", hold_mode ? "hold" : "tap", target, cmd, g_remote_wake_grace_active ? " (wake-grace tap)" : "");
                        hub_bt_log_debug(msg);
                        return;
                    }
                } else if (is_press == 0) {
                    send_host_release_all();
                    snprintf(msg, sizeof(msg), "Dispatched device_cmd release to BT host: dev=%s cmd=%s", target, cmd);
                    hub_bt_log_debug(msg);
                    return;
                }
            } else {
                snprintf(msg, sizeof(msg), "device_cmd for BT host dev=%s cmd=%s dropped (host connecting/offline)", target, cmd);
                hub_bt_log_debug(msg);
                return;
            }
        }
        /* Non-BT device (IR / MQTT / Home Assistant) */
        const char *act_name = (is_press == 2) ? "hold" : (is_press == 0 ? "release" : "press");
        /* live: a person's press, dropped by hub_daemon when it is late, as a key from the RF
         * remote. origin: the Bluetooth remote sent it, not a REST client (docs/API.md 12.4);
         * value: the binding's fixed value of a Home Assistant slider or select command. Built
         * with cJSON: the names are escaped. */
        cJSON *jb = cJSON_CreateObject();
        if (jb) {
            cJSON_AddStringToObject(jb, "deviceId", target);
            cJSON_AddStringToObject(jb, "command", cmd);
            cJSON_AddStringToObject(jb, "action", act_name);
            cJSON_AddTrueToObject(jb, "live");
            cJSON_AddStringToObject(jb, "origin", "bt_remote");
            cJSON *jv = cJSON_GetObjectItemCaseSensitive(btn_obj, "value");
            if (jv && (cJSON_IsNumber(jv) || cJSON_IsString(jv))) cJSON_AddItemToObject(jb, "value", cJSON_Duplicate(jv, 1));
            char *body = cJSON_PrintUnformatted(jb);
            cJSON_Delete(jb);
            if (body) {
                trigger_http_post("/api/ir-send", body);
                free(body);
            }
        }
        snprintf(msg, sizeof(msg), "Dispatched device_cmd %s: dev=%s cmd=%s", act_name, target, cmd);
        hub_bt_log_debug(msg);
    } else if (is_press == 1) {
        if (strcmp(action, "activity_start") == 0 && target[0]) {
            char body[64];
            snprintf(body, sizeof(body), "{\"id\":\"%s\"}", target);
            trigger_http_post("/api/activity-start", body);
            snprintf(msg, sizeof(msg), "Dispatched activity_start: %s", target);
            hub_bt_log_debug(msg);
        } else if (strcmp(action, "activity_stop") == 0) {
            trigger_http_post("/api/activity-stop", "{}");
            hub_bt_log_debug("Dispatched activity_stop");
        } else {
            snprintf(msg, sizeof(msg), "Unhandled mapping: act=%s tgt=%s cmd=%s", action, target, cmd);
            hub_bt_log_debug(msg);
        }
    }
}

void dispatch_button(const char *btn) {
    dispatch_button_event(btn, 1);
}

void handle_gatt_notification_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(channel);
    UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;
    if (hci_event_packet_get_type(packet) != GATT_EVENT_NOTIFICATION) return;

    /* Buttons count only on an encrypted link: after re-encryption with the stored bond
     * (APP_READY) or after a pairing confirmed inside the pairing window (APP_W4_HIDS). BTstack
     * drops notifications of a bonded peer while the link is not encrypted, but not those of a
     * peer without a bond. */
    if (app_state != APP_READY && app_state != APP_W4_HIDS) return;

    uint16_t val_len = gatt_event_notification_get_value_length(packet);
    const uint8_t *val = gatt_event_notification_get_value(packet);
    if (!val || val_len == 0) return;

    if (access(BT_DEBUG_FLAG, F_OK) == 0) {
        char hex_buf[128];
        int hpos = snprintf(hex_buf, sizeof(hex_buf), "GATT notify len=%u: ", val_len);
        for (uint16_t i = 0; i < val_len && i < 16; i++) {
            hpos += snprintf(hex_buf + hpos, sizeof(hex_buf) - hpos, "%02X ", val[i]);
        }
        log_msg(hex_buf);
    }

    if (is_remote_release_packet(val, val_len)) {
        if (g_remote_watchdog_active) {
            btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
            g_remote_watchdog_active = false;
        }
        g_remote_btn_down_ms = 0;
        g_remote_btn_last_repeat_ms = 0;
        if (g_active_remote_btn[0]) {
            dispatch_button_event(g_active_remote_btn, 0 /* release */);
            g_active_remote_btn[0] = 0;
        } else {
            send_host_release_all();
        }
        return;
    }

    const char *btn = parse_button(val, val_len);
    if (btn) {
        if (app_state != APP_READY) {
            app_state = APP_READY;
            bt_listen_remote_ready();
            update_status("ready");
        }
        if (g_active_remote_btn[0] && strcmp(g_active_remote_btn, btn) == 0) {
            if (g_remote_watchdog_active) {
                btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
            }
            btstack_run_loop_set_timer_handler(&g_remote_watchdog_timer, remote_watchdog_timeout_handler);
            btstack_run_loop_set_timer(&g_remote_watchdog_timer, 10000);
            btstack_run_loop_add_timer(&g_remote_watchdog_timer);
            g_remote_watchdog_active = true;

            uint64_t now = get_time_monotonic_ms();
            if (now >= g_remote_btn_down_ms + 350 && now >= g_remote_btn_last_repeat_ms + 140) {
                g_remote_btn_last_repeat_ms = now;
                dispatch_button_event(btn, 2 /* hold/repeat */);
            }
            return;
        }
        if (g_active_remote_btn[0]) {
            dispatch_button_event(g_active_remote_btn, 0);
            g_active_remote_btn[0] = 0;
        }
        strncpy(g_active_remote_btn, btn, sizeof(g_active_remote_btn) - 1);
        g_remote_btn_down_ms = get_time_monotonic_ms();
        g_remote_btn_last_repeat_ms = g_remote_btn_down_ms;
        dispatch_button_event(btn, 1 /* press */);

        if (g_remote_watchdog_active) {
            btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
        }
        btstack_run_loop_set_timer_handler(&g_remote_watchdog_timer, remote_watchdog_timeout_handler);
        btstack_run_loop_set_timer(&g_remote_watchdog_timer, 10000);
        btstack_run_loop_add_timer(&g_remote_watchdog_timer);
        g_remote_watchdog_active = true;
    }
}

void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(packet_type);
    UNUSED(channel);
    UNUSED(size);

    if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) return;

    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
        case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED: {
            uint8_t status = gattservice_subevent_hid_service_connected_get_status(packet);
            if (status == ERROR_CODE_SUCCESS) {
                log_msg("HIDS client connected successfully");
                g_remote_wake_grace_active = true;
                btstack_run_loop_remove_timer(&g_remote_wake_grace_timer);
                btstack_run_loop_set_timer_handler(&g_remote_wake_grace_timer, remote_wake_grace_timeout_handler);
                btstack_run_loop_set_timer(&g_remote_wake_grace_timer, 2500);
                btstack_run_loop_add_timer(&g_remote_wake_grace_timer);
                app_state = APP_READY;
                bt_listen_remote_ready();
                update_status("ready");
                bt_tlv_store_if_changed(TLV_TAG_HOGD, (const uint8_t *)&remote_device, sizeof(remote_device));
            } else {
                char msg[64];
                snprintf(msg, sizeof(msg), "HIDS client connection failed (status=0x%02x)", status);
                log_msg(msg);
                gap_disconnect(connection_handle);
                schedule_reconnect(2000);
            }
            break;
        }
        case GATTSERVICE_SUBEVENT_HID_SERVICE_DISCONNECTED:
            log_msg("HIDS client disconnected");
            g_remote_wake_grace_active = true;
            btstack_run_loop_remove_timer(&g_remote_wake_grace_timer);
            if (g_remote_watchdog_active) {
                btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
                g_remote_watchdog_active = false;
            }
            if (g_active_remote_btn[0]) {
                dispatch_button_event(g_active_remote_btn, 0);
                g_active_remote_btn[0] = 0;
            } else {
                send_host_release_all();
            }
            app_state = APP_IDLE;
            update_status("disconnected");
            schedule_reconnect(1000);
            break;

        case GATTSERVICE_SUBEVENT_HID_REPORT: {
            const uint8_t *report = gattservice_subevent_hid_report_get_report(packet);
            uint16_t report_len = gattservice_subevent_hid_report_get_report_len(packet);
            if (access(BT_DEBUG_FLAG, F_OK) == 0) {
                char hex_buf[128];
                int hpos = snprintf(hex_buf, sizeof(hex_buf), "HID report len=%u: ", report_len);
                for (uint16_t i = 0; i < report_len && i < 16; i++) {
                    hpos += snprintf(hex_buf + hpos, sizeof(hex_buf) - hpos, "%02X ", report[i]);
                }
                log_msg(hex_buf);
            }

            if (is_remote_release_packet(report, report_len)) {
                if (g_remote_watchdog_active) {
                    btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
                    g_remote_watchdog_active = false;
                }
                if (g_active_remote_btn[0]) {
                    dispatch_button_event(g_active_remote_btn, 0 /* release */);
                    g_active_remote_btn[0] = 0;
                } else {
                    send_host_release_all();
                }
                break;
            }

            const char *btn = parse_button(report, report_len);
            if (btn) {
                if (g_active_remote_btn[0]) {
                    dispatch_button_event(g_active_remote_btn, 0);
                    g_active_remote_btn[0] = 0;
                }
                strncpy(g_active_remote_btn, btn, sizeof(g_active_remote_btn) - 1);
                dispatch_button(btn);
            }
            break;
        }
        default:
            break;
    }
}

void bt_remote_on_disconnect(void) {
    g_remote_wake_grace_active = true;
    btstack_run_loop_remove_timer(&g_remote_wake_grace_timer);
    if (g_remote_watchdog_active) {
        btstack_run_loop_remove_timer(&g_remote_watchdog_timer);
        g_remote_watchdog_active = false;
    }
    if (g_active_remote_btn[0]) {
        dispatch_button_event(g_active_remote_btn, 0);
        g_active_remote_btn[0] = 0;
    } else {
        send_host_release_all();
    }
}
