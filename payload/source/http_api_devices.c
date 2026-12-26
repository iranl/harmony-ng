#define _GNU_SOURCE
#include "http_api_devices.h"
#include <errno.h>
#include "hub_cmd.h"
#include "hub_mqtt.h"
#include "http_server.h"
#include "http_util.h"
#include "config_store.h"
#include "resource_cache.h"
#include "hw_action.h"
#include "hw_macro.h"
#include "bt_script.h"
#include "ha_command.h"
#include "ir_i2s.h"
#include "ir_encoder.h"
#include "config_sanitize.h"
#include "utf8_cut.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
#include "cmd_icon.h"
#include "plugin_mgr.h"
#include "plugin_ipc.h"
#include "net_device.h"
#include "device_state.h"
#include "orchestrator.h"
#include "net_action.h"
#include "cJSON.h"
#include "bt_common.h"
#include "bt_route.h"
#include "bt_identity_fields.h"
#include "bt_ack.h"
#include "state_watch.h"
#include "remote_slots.h"
#include "ha_bridge.h"
#include "ha_catalog.h"
#include "device_combine.h"
#include "rf_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <fcntl.h>

/* POST /api/ir-send "wait": the longest the answer waits for hub_btstack's reply (6.9) */
static int bt_rest_wait_ms(void) {
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_BT_WAIT_MS");
    if (e && atoi(e) > 0) return atoi(e);
#endif
    return BT_ACK_REST_WAIT_MS;
}

/* A press's "repeats" given as text: its whole number, or -1 (not given) for anything else, so
 * "abc" or "" is not taken as 0, which is an N of its own */
static int repeats_from_text(const char *s) {
    if (!s || !s[0]) return -1;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (!end || *end != '\0' || v < 0) return -1;
    return v > 1000 ? 1000 : (int)v;
}

/* The IR port mask of a device (its controlPort, 0..0x7f), or all ports when it has none */
static uint8_t device_ir_ports(const char *dev_id) {
    uint8_t ports = IR_PORT_ALL;
    if (!dev_id || !dev_id[0]) return ports;
    cfg_snap_t *snap = NULL;
    const cJSON *root = config_store_devices_acquire(&snap);
    if (!root) return ports;
    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    cJSON *d = NULL;
    cJSON_ArrayForEach(d, devs) {
        cJSON *jid = cJSON_GetObjectItemCaseSensitive(d, "id");
        char id[32] = {0};
        if (jid && cJSON_IsString(jid) && jid->valuestring) snprintf(id, sizeof(id), "%s", jid->valuestring);
        else if (jid && cJSON_IsNumber(jid)) snprintf(id, sizeof(id), "%ld", (long)jid->valuedouble);
        if (strcmp(id, dev_id) != 0) continue;
        cJSON *cp = cJSON_GetObjectItemCaseSensitive(d, "controlPort");
        /* the Hub's outputs only: a code sent as it is never goes to a remote (IR_PORT_REMOTE) */
        if (cp && cJSON_IsNumber(cp) && cp->valueint >= 0 && cp->valueint <= IR_PORT_VALID) ports = (uint8_t)(cp->valueint & IR_PORT_ALL);
        break;
    }
    config_store_release(&snap);
    return ports;
}

/* Counts the P/S durations of a learned raw string (F<carrier hex>P<hex>S<hex>...) and adds
 * them up; *frames counts the frames (a space of 20 ms or more ends one, the last space too) */
static void learned_stats(const char *raw, int *pulses, unsigned long *total_us, int *frames) {
    *pulses = 0;
    *total_us = 0;
    *frames = 0;
    for (const char *p = raw; p && *p; p++) {
        if (*p == 'P' || *p == 'S') {
            char *end = NULL;
            unsigned long v = strtoul(p + 1, &end, 16);
            (*pulses)++;
            *total_us += v;
            if (*p == 'S' && v >= 20000) (*frames)++;
            if (end) p = end - 1;
        }
    }
    if (*pulses > 0 && *frames == 0) *frames = 1;
}

/* A timing field of the device save body as an int: a JSON number or a numeric string.
 * Returns 0 for any other type (null, bool, array, object), whose valuestring is NULL. */
static int device_int_field(const cJSON *j, int *out) {
    if (cJSON_IsNumber(j)) {
        double d = j->valuedouble;
        if (d != d) return 0;
        if (d > 2147483647.0) d = 2147483647.0;
        if (d < -2147483648.0) d = -2147483648.0;
        *out = (int)d;
        return 1;
    }
    if (cJSON_IsString(j) && j->valuestring) {
        *out = atoi(j->valuestring);
        return 1;
    }
    return 0;
}

/* A config_fields entry of "type": "boolean" (a checkbox in the web UIs, e.g. the field an
 * irWhen names): its default is false, not "" */
static int fld_is_boolean(const cJSON *fld) {
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(fld, "type");
    return cJSON_IsString(t) && strcasecmp(t->valuestring, "boolean") == 0;
}

/* The code a command of a save is stored and run with: keyCode, else raw (config_sanitize.c) */
static const char *cmd_list_code(const cJSON *cmd) {
    const char *code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "keyCode"));
    if (!code || !code[0]) code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "raw"));
    return code ? code : "";
}

/* 0 when every Bluetooth script of the list can run, else -1 with the reason in err. A script the
 * device already has is taken as it is: a save that sends the list back still works. */
static int cmd_scripts_check(const cJSON *cmds, const cJSON *stored, char *err, size_t err_len) {
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cmds) {
        const char *code = cmd_list_code(c);
        if (strncmp(code, BT_SCRIPT_PREFIX, BT_SCRIPT_PREFIX_LEN) != 0) continue;
        const cJSON *s = NULL;
        int known = 0;
        cJSON_ArrayForEach(s, stored) known |= strcmp(cmd_list_code(s), code) == 0;
        char why[128], name[81];
        if (known || bt_script_check_save(code + BT_SCRIPT_PREFIX_LEN, why, sizeof(why)) == 0) continue;
        utf8_copy(name, sizeof(name), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name")));
        snprintf(err, err_len, "Command \"%s\": %s", name, why);
        return -1;
    }
    return 0;
}

static void cmd_ids_keep_stored(const cJSON *dev, cJSON *cmds, const cJSON *stored) {
    if (!cJSON_IsArray(cmds) || !cJSON_IsArray(stored)) return;
    int scount = cJSON_GetArraySize(stored);
    if (scount <= 0) return;
    uint8_t *used = calloc((size_t)scount, 1);
    if (!used) return;

    cJSON *c = NULL;
    cJSON_ArrayForEach(c, cmds) {
        if (!cJSON_IsObject(c)) continue;
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        if (!command_id_ok(cid)) continue;
        for (int j = 0; j < scount; j++) {
            const cJSON *s = cJSON_GetArrayItem(stored, j);
            const char *sid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "id"));
            if (sid && strcmp(cid, sid) == 0) used[j] = 1;
        }
    }

    cJSON_ArrayForEach(c, cmds) {
        if (!cJSON_IsObject(c)) continue;
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        if (command_id_ok(cid)) continue;
        const char *cname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        int pick = -1;
        for (int pass = 0; pass < 2 && pick < 0; pass++) {
            for (int j = 0; j < scount; j++) {
                if (used[j]) continue;
                const cJSON *s = cJSON_GetArrayItem(stored, j);
                if (!command_same_slot(dev, c, s)) continue;
                if (pass == 0) {
                    const char *sname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "name"));
                    if (!cname || !sname || strcmp(cname, sname) != 0) continue;
                }
                pick = j;
                break;
            }
        }
        if (pick >= 0) {
            used[pick] = 1;
            const cJSON *s = cJSON_GetArrayItem(stored, pick);
            const char *sid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "id"));
            if (command_id_ok(sid)) {
                cJSON_DeleteItemFromObjectCaseSensitive(c, "id");
                cJSON_AddStringToObject(c, "id", sid);
            }
        }
    }
    free(used);
}

static void populate_plugin_cfg_defaults(cJSON *cur_cfg, const cJSON *dev_def) {
    if (!cur_cfg || !cJSON_IsObject(cur_cfg) || !dev_def) return;
    const cJSON *cfg_fields = cJSON_GetObjectItemCaseSensitive(dev_def, "config_fields");
    if (!cfg_fields || !cJSON_IsArray(cfg_fields)) return;
    const cJSON *fld = NULL;
    cJSON_ArrayForEach(fld, cfg_fields) {
        const cJSON *k = cJSON_GetObjectItemCaseSensitive(fld, "key");
        if (!k || !cJSON_IsString(k) || !k->valuestring[0]) continue;
        if (cJSON_GetObjectItemCaseSensitive(cur_cfg, k->valuestring)) continue;
        const cJSON *def_val = cJSON_GetObjectItemCaseSensitive(fld, "default");
        if (def_val && cJSON_IsNumber(def_val)) {
            cJSON_AddNumberToObject(cur_cfg, k->valuestring, def_val->valuedouble);
        } else if (def_val && cJSON_IsBool(def_val)) {
            cJSON_AddBoolToObject(cur_cfg, k->valuestring, cJSON_IsTrue(def_val));
        } else if (fld_is_boolean(fld)) {
            cJSON_AddFalseToObject(cur_cfg, k->valuestring);
        } else if (def_val && cJSON_IsString(def_val)) {
            cJSON_AddStringToObject(cur_cfg, k->valuestring, def_val->valuestring);
        } else {
            cJSON_AddStringToObject(cur_cfg, k->valuestring, "");
        }
    }
}

/* Keys of a device that are its own fields: a plugin's config_fields key with such a name is
 * never copied into config from the top level */
static int device_key_reserved(const char *key) {
    static const char *const reserved_dev_keys[] = {
        "id", "deviceId", "name", "type", "manufacturer", "model", "icon", "plugin", "config",
        "commands", "controlPort", "interDeviceDelay", "interKeyDelay", "holdInterKeyDelay",
        "defaultInterDeviceDelay", "powerOnDelay", "pressMinRepeats", "repeatPerHold", "isPowerAlwaysOn", "mqttEnabled", "mqttTopic", "mqttPulseMs",
        "bdaddr", "btHost", "btAutoReconnect", "btReconnectDurationSec", "btReconnectDelaySec",
        "btTriggerDeviceId", "btTriggerCommandName", "btVendorId", "btProductId", "btName", "btAdapter",
        "powerOnSequence", "powerOffSequence",
        "netHost", "netPort", "netTls", "netTlsVerify", "netTimeoutMs", "tcpCloseDelayMs", "httpHeaders",
        "httpAuthType", "httpUser", "httpPassword", "httpToken", "stateSource", "stateProbe", "inputs",
        "linkedDevices", NULL
    };
    for (int k = 0; reserved_dev_keys[k]; k++) {
        if (strcasecmp(key, reserved_dev_keys[k]) == 0) return 1;
    }
    return 0;
}

/* "inputs" of a device save (3.2): 0 when the save leaves it out; 1 with the list to check in
 * *out (the caller frees it; NULL for null or "", which remove the list); -1 when it is neither a
 * list nor null. A form post (the legacy UI) sends the list as JSON text, as "commands". */
static int save_inputs_param(const cJSON *p, cJSON **out) {
    *out = NULL;
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, "inputs");
    if (!j) return 0;
    if (cJSON_IsNull(j)) return 1;
    if (cJSON_IsString(j)) {
        if (!j->valuestring || !j->valuestring[0]) return 1;
        cJSON *parsed = cJSON_Parse(j->valuestring);
        if (cJSON_IsArray(parsed) || cJSON_IsNull(parsed)) {
            if (cJSON_IsArray(parsed)) *out = parsed;
            else cJSON_Delete(parsed);
            return 1;
        }
        cJSON_Delete(parsed);
        return -1;
    }
    if (!cJSON_IsArray(j)) return -1;
    *out = cJSON_Duplicate(j, 1);
    return 1;
}

/* A "plugin" field or "plugin:<id>" type names a safe plugin id (or is absent) */
static int device_plugin_field_valid(const cJSON *p) {
    const cJSON *j_plug = cJSON_GetObjectItemCaseSensitive(p, "plugin");
    if (j_plug && !cJSON_IsNull(j_plug)) {
        if (!cJSON_IsString(j_plug)) return 0;
        const char *v = j_plug->valuestring;
        if (strncasecmp(v, "plugin:", 7) == 0) v += 7;
        if (v[0] && !plugin_mgr_is_safe_id(v)) return 0;
    }
    const cJSON *j_type = cJSON_GetObjectItemCaseSensitive(p, "type");
    if (cJSON_IsString(j_type) && strncasecmp(j_type->valuestring, "plugin:", 7) == 0 &&
        !plugin_mgr_is_safe_id(j_type->valuestring + 7)) return 0;
    return 1;
}

/* "btAdapter" in the body: absent, null, "" (the role's adapter) or an adapter id (bt_adapters.h) */
static int device_bt_adapter_field_valid(const cJSON *p) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, "btAdapter");
    if (!j || cJSON_IsNull(j)) return 1;
    if (!cJSON_IsString(j)) return 0;
    if (!j->valuestring[0]) return 1;
    if (!bt_adapter_id_valid(j->valuestring)) return 0;
    /* one of bt_adapters.json's: an id it does not list would quietly mean the role's adapter */
    bt_inst_id_t ids[BT_ADAPTERS_MAX];
    int n = bt_route_instances(ids);
    for (int i = 0; i < n; i++)
        if (strcmp(ids[i], j->valuestring) == 0) return 1;
    return 0;
}

/* The Bluetooth identity fields present in the body (bt_identity_fields.h): usable values only,
 * refused (400) instead of being dropped by the sanitizer */
static int device_bt_identity_fields_valid(const cJSON *p) {
    uint16_t id = 0;
    char name[HUB_BT_IDENTITY_NAME_MAX];
    if (hub_bt_identity_json_id(cJSON_GetObjectItemCaseSensitive(p, "btVendorId"), &id) < 0) return 0;
    if (hub_bt_identity_json_id(cJSON_GetObjectItemCaseSensitive(p, "btProductId"), &id) < 0) return 0;
    if (hub_bt_identity_json_name(cJSON_GetObjectItemCaseSensitive(p, "btName"), name, sizeof(name)) < 0) return 0;
    return 1;
}

/* The HTTP/TCP fields present in the body (net_device.h) have usable values: a bad host,
 * port or header is refused (400) instead of being dropped by the sanitizer */
static int device_net_fields_valid(const cJSON *p) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, "netHost");
    if (j && (!cJSON_IsString(j) || (j->valuestring[0] && !net_host_valid(j->valuestring)))) return 0;
    j = cJSON_GetObjectItemCaseSensitive(p, "netPort");
    if (j && (!cJSON_IsNumber(j) || j->valuedouble < 0 || j->valuedouble > 65535 ||
              j->valuedouble != (double)(int)j->valuedouble)) return 0;
    j = cJSON_GetObjectItemCaseSensitive(p, "netTimeoutMs");
    if (j && (!cJSON_IsNumber(j) || j->valuedouble < 0 || j->valuedouble > NET_TIMEOUT_MAX_MS)) return 0;
    j = cJSON_GetObjectItemCaseSensitive(p, "tcpCloseDelayMs");
    if (j && (!cJSON_IsNumber(j) || j->valuedouble < 0 || j->valuedouble > NET_CLOSE_DELAY_MAX_MS ||
              j->valuedouble != (double)(int)j->valuedouble)) return 0;
    j = cJSON_GetObjectItemCaseSensitive(p, "netTlsVerify");
    if (j && (!cJSON_IsString(j) || (strcmp(j->valuestring, "verify") != 0 &&
              strcmp(j->valuestring, "pin") != 0 && strcmp(j->valuestring, "insecure") != 0))) return 0;
    j = cJSON_GetObjectItemCaseSensitive(p, "httpAuthType");
    if (j && (!cJSON_IsString(j) || (strcmp(j->valuestring, "none") != 0 &&
              strcmp(j->valuestring, "basic") != 0 && strcmp(j->valuestring, "bearer") != 0))) return 0;
    static const char *const texts[] = { "httpUser", "httpPassword", "httpToken" };
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        j = cJSON_GetObjectItemCaseSensitive(p, texts[i]);
        if (j && (!cJSON_IsString(j) || strlen(j->valuestring) > 1024)) return 0;
        for (const unsigned char *c = j ? (const unsigned char *)j->valuestring : NULL; c && *c; c++) {
            if (*c < 0x20 || *c == 0x7f) return 0;
        }
    }
    j = cJSON_GetObjectItemCaseSensitive(p, "httpHeaders");
    if (j) {
        if (!cJSON_IsArray(j) || cJSON_GetArraySize(j) > NET_MAX_HEADERS) return 0;
        const cJSON *h = NULL;
        cJSON_ArrayForEach(h, j) {
            const cJSON *hn = cJSON_GetObjectItemCaseSensitive(h, "name");
            const cJSON *hv = cJSON_GetObjectItemCaseSensitive(h, "value");
            if (!cJSON_IsString(hn) || !net_header_name_ok(hn->valuestring)) return 0;
            if (hv && !cJSON_IsString(hv)) return 0;
            for (const unsigned char *c = hv ? (const unsigned char *)hv->valuestring : NULL; c && *c; c++) {
                if ((*c < 0x20 && *c != '\t') || *c == 0x7f) return 0;
            }
        }
    }
    return 1;
}

/* The port used: 0 or none means the default of the scheme (443 with TLS, else 80) */
static int net_effective_port(const cJSON *port, int tls) {
    int v = cJSON_IsNumber(port) ? port->valueint : 0;
    return v > 0 ? v : (tls ? 443 : 80);
}

/* A body field of the connection (netHost, netPort, netTls) differs from the stored one */
int net_address_changes(const cJSON *p, const cJSON *dev) {
    const cJSON *nt = cJSON_GetObjectItemCaseSensitive(p, "netTls");
    int old_tls = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(dev, "netTls"));
    int new_tls = nt ? cJSON_IsTrue(nt) : old_tls;
    const cJSON *np = cJSON_GetObjectItemCaseSensitive(p, "netPort");
    if (np && net_effective_port(np, new_tls) != net_effective_port(cJSON_GetObjectItemCaseSensitive(dev, "netPort"), old_tls))
        return 1;
    static const char *const keys[] = { "netHost", "netTls" };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(p, keys[i]);
        const cJSON *o = cJSON_GetObjectItemCaseSensitive(dev, keys[i]);
        if (!n) continue;
        if (cJSON_IsString(n)) {
            if (!cJSON_IsString(o) || strcasecmp(n->valuestring, o->valuestring) != 0) return 1;
        } else if (cJSON_IsNumber(n)) {
            if (!cJSON_IsNumber(o) || n->valuedouble != o->valuedouble) return 1;
        } else if (cJSON_IsTrue(n) != cJSON_IsTrue(o)) {
            return 1;
        }
    }
    return 0;
}

/* Copies the HTTP/TCP fields of the body onto the stored device. An empty or missing
 * httpPassword / httpToken keeps the stored one (GET never returns them), but only for the same
 * host, port and TLS setting: a secret GET hides must not follow the device to another address,
 * so a change drops it and the UI asks again. Choosing another auth type drops it too
 * (config_sanitize.c keeps only the credentials of the chosen type). */
static void apply_net_fields(const cJSON *p, cJSON *dev) {
    if (net_address_changes(p, dev)) {
        cJSON_DeleteItemFromObjectCaseSensitive(dev, "httpPassword");
        cJSON_DeleteItemFromObjectCaseSensitive(dev, "httpToken");
    }
    static const char *const keys[] = { "netHost", "netPort", "netTls", "netTlsVerify", "netTimeoutMs",
                                         "tcpCloseDelayMs", "httpHeaders", "httpAuthType", "httpUser" };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, keys[i]);
        if (!j) continue;
        cJSON_DeleteItemFromObjectCaseSensitive(dev, keys[i]);
        cJSON_AddItemToObject(dev, keys[i], cJSON_Duplicate(j, 1));
    }
    static const char *const secrets[] = { "httpPassword", "httpToken" };
    for (size_t i = 0; i < sizeof(secrets) / sizeof(secrets[0]); i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, secrets[i]);
        if (!cJSON_IsString(j) || !j->valuestring[0]) continue;
        cJSON_DeleteItemFromObjectCaseSensitive(dev, secrets[i]);
        cJSON_AddStringToObject(dev, secrets[i], j->valuestring);
    }
    if (net_device_kind(dev)) cJSON_DeleteItemFromObjectCaseSensitive(dev, "controlPort");
}

/* "transports" of the body: an array of known names (net_device.h), at least one */
static int device_transports_field_valid(const cJSON *p) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, "transports");
    if (!j) return 1;
    if (!cJSON_IsArray(j) || cJSON_GetArraySize(j) == 0) return 0;
    const cJSON *t = NULL;
    cJSON_ArrayForEach(t, j) {
        if (!cJSON_IsString(t) || !device_transport_bit(t->valuestring)) return 0;
    }
    return 1;
}

/* A "type" a save may carry for a stored combined device: "Combined", or "plugin:<id>" of the
 * plugin the device has after this save (the new web UI's plugin settings form sends it). A
 * combined device stays combined (there is no way back but deleting it), so any other type would
 * be ignored: it is refused, and "plugin:<id>" does not replace the plugin (the "plugin" field
 * does). An empty type is no type. */
static int combined_type_ok(const cJSON *j_type, const cJSON *p, const cJSON *dev) {
    if (!cJSON_IsString(j_type) || !j_type->valuestring[0]) return 1;
    const char *t = j_type->valuestring;
    if (strcasecmp(t, "Combined") == 0) return 1;
    if (strncasecmp(t, "plugin:", 7) != 0) return 0;
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(p, "plugin");
    if (!cJSON_IsString(jp)) jp = cJSON_GetObjectItemCaseSensitive(dev, "plugin");
    const char *pid = cJSON_IsString(jp) ? jp->valuestring : "";
    if (strncasecmp(pid, "plugin:", 7) == 0) pid += 7;
    return pid[0] && strcmp(t + 7, pid) == 0;
}

/* The one transport of a device that is not combined, as the sender picks it (hw_action.c) */
int device_single_transport(const cJSON *dev) {
    if (plugin_mgr_device_plugin_id(dev, NULL, 0)) return DEV_TR_PLUGIN;
    int kind = net_device_kind(dev);
    if (kind) return kind == NET_KIND_HTTP ? DEV_TR_HTTP : DEV_TR_TCP;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(dev, "type");
    const char *t = cJSON_IsString(jt) ? jt->valuestring : "";
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(dev, "mqttEnabled");
    if (strcasecmp(t, "MQTT") == 0 || cJSON_IsTrue(jm) || (cJSON_IsNumber(jm) && jm->valueint > 0)) return DEV_TR_MQTT;
    if (strcasecmp(t, "BT") == 0 || strcasestr(t, "bluetooth") || strcasecmp(t, "BTHID") == 0) return DEV_TR_BT;
    return DEV_TR_IR;
}

/* Every timing field present in the body has a usable type */
static int device_int_fields_valid(const cJSON *p) {
    static const char *const keys[] = {
        "interDeviceDelay", "interKeyDelay", "holdInterKeyDelay", "powerOnDelay",
        "btReconnectDurationSec", "btReconnectDelaySec"
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, keys[i]);
        int v;
        if (j && !device_int_field(j, &v)) return 0;
    }
    return 1;
}

/* The send delays present in the body are within 0..DEVICE_DELAY_MAX_MS: the sender sleeps them
 * out before the next command, and hw_action.c holds its command lock meanwhile */
static int device_delay_fields_in_range(const cJSON *p) {
    static const char *const keys[] = { "interDeviceDelay", "interKeyDelay", "holdInterKeyDelay" };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(p, keys[i]);
        int v;
        if (j && device_int_field(j, &v) && (v < 0 || v > DEVICE_DELAY_MAX_MS)) return 0;
    }
    return 1;
}

/* Device references: what still uses a device, so that a delete can be refused (a deleted device
 * left its steps, key bindings and trigger behind, and they were skipped in silence). */
#define DEVICE_USER_KEYS_MAX 32

/* j (string or number) names the device id */
static int names_device(const cJSON *j, const char *dev_id) {
    char buf[64];
    if (cJSON_IsString(j) && j->valuestring) return strcmp(j->valuestring, dev_id) == 0;
    if (cJSON_IsNumber(j)) {
        snprintf(buf, sizeof(buf), "%ld", (long)j->valuedouble);
        return strcmp(buf, dev_id) == 0;
    }
    return 0;
}

/* A key whose value is a device id: a binding's "deviceId" / "targetDevice", or an activity's
 * "numpadDevice" (the device its number pad sends to) */
static int device_ref_key(const char *key) {
    return strcmp(key, "deviceId") == 0 || strcmp(key, "targetDevice") == 0 || strcmp(key, "numpadDevice") == 0;
}

/* Some device_ref_key() below j names the device, or a "deviceIds" list holds it */
static int tree_uses_device(const cJSON *j, const char *dev_id) {
    const cJSON *c;
    cJSON_ArrayForEach(c, j) {
        if (c->string && device_ref_key(c->string) &&
            names_device(c, dev_id)) return 1;
        if (c->string && strcmp(c->string, "deviceIds") == 0 && cJSON_IsArray(c)) {
            const cJSON *e;
            cJSON_ArrayForEach(e, c) if (names_device(e, dev_id)) return 1;
        }
        if ((cJSON_IsObject(c) || cJSON_IsArray(c)) && tree_uses_device(c, dev_id)) return 1;
    }
    return 0;
}

/* An activity's own key layer in a remote map, "layers" -> "<activity id>": digits only. The
 * other layers are named, and belong to no activity (rf_keymap.h). */
static int activity_layer_key(const char *key) {
    if (!key || !key[0]) return 0;
    for (const char *p = key; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    return 1;
}

/* A section of a remote map that no longer has its activity ("activities/<id>") or its device
 * ("devices/<id>", a page left from before deleted devices' pages were removed), or a key layer
 * ("layers/<name>"): no editor shows it, so its bindings cannot be changed and must not hold a
 * device. "-1" and "default" are the fallback sections. */
static int stale_section(const char *path, const cJSON *act_ids, const cJSON *dev_ids) {
    const char *id;
    const cJSON *ids;
    if (strncmp(path, "activities/", 11) == 0) {
        id = path + 11;
        ids = act_ids;
        if (strcmp(id, "-1") == 0 || strcmp(id, "default") == 0) return 0;
    } else if (strncmp(path, "layers/", 7) == 0) {
        return 1; /* no editor shows a key layer yet (ROADMAP 2.14): its bindings hold no device */
    } else if (strncmp(path, "devices/", 8) == 0) {
        id = path + 8;
        ids = dev_ids;
    } else {
        return 0;
    }
    if (strchr(id, '/')) return 0;
    return cJSON_GetObjectItemCaseSensitive(ids, id) == NULL; /* ids: id -> name */
}

/* Key bindings of a remote map that name the device, as "activities/10/VolumeUp", counted per
 * section ("activities/10", "devices/5") in groups. The map's own page for the device
 * ("devices/<id>") belongs to the device and is not counted, nor are the sections of activities
 * that no longer exist. */
static void map_keys_using(const cJSON *j, const char *dev_id, const char *path, int depth,
                           const cJSON *act_ids, const cJSON *dev_ids, cJSON *keys, int *count,
                           const char *group, cJSON *groups) {
    const cJSON *c;
    int idx = 0;
    cJSON_ArrayForEach(c, j) {
        char sub[192];
        if (c->string) snprintf(sub, sizeof(sub), "%s%s%s", path, path[0] ? "/" : "", c->string);
        else snprintf(sub, sizeof(sub), "%s/%d", path, idx);
        idx++;
        if (depth == 1 && strcmp(path, "devices") == 0 && c->string && strcmp(c->string, dev_id) == 0) continue;
        if (depth == 1 && stale_section(sub, act_ids, dev_ids)) continue;
        if (c->string && device_ref_key(c->string) &&
            names_device(c, dev_id)) {
            if (*count < DEVICE_USER_KEYS_MAX) cJSON_AddItemToArray(keys, cJSON_CreateString(path));
            (*count)++;
            const char *g = group ? group : path;
            cJSON *n = cJSON_GetObjectItemCaseSensitive(groups, g);
            if (n) cJSON_SetNumberValue(n, n->valuedouble + 1);
            else cJSON_AddNumberToObject(groups, g, 1);
            continue;
        }
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) {
            map_keys_using(c, dev_id, sub, depth + 1, act_ids, dev_ids, keys, count, depth == 1 ? sub : group, groups);
        }
    }
}

static void add_map_users(cJSON *users, const char *file, const char *type, int slot, const char *dev_id,
                          const cJSON *act_ids, const cJSON *dev_ids) {
    size_t len = 0;
    char *txt = read_file_text_alloc(config_store_path(file), 512 * 1024, &len);
    cJSON *map = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!map) return;
    cJSON *keys = cJSON_CreateArray();
    cJSON *groups = cJSON_CreateObject();
    int count = 0;
    map_keys_using(map, dev_id, "", 0, act_ids, dev_ids, keys, &count, NULL, groups);
    cJSON_Delete(map);
    if (count == 0) {
        cJSON_Delete(keys);
        cJSON_Delete(groups);
        return;
    }
    /* per section, with its name, for a message people can read: "46 keys in TV (DTT)" */
    cJSON *ga = cJSON_CreateArray();
    const cJSON *g;
    cJSON_ArrayForEach(g, groups) {
        cJSON *o = cJSON_CreateObject();
        const char *sec = g->string;
        if (strncmp(sec, "activities/", 11) == 0) {
            const char *aid = sec + 11;
            int fallback = strcmp(aid, "-1") == 0 || strcmp(aid, "default") == 0;
            cJSON_AddStringToObject(o, "type", fallback ? "no_activity" : "activity");
            cJSON_AddStringToObject(o, "id", aid);
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(act_ids, aid);
            if (cJSON_IsString(nm)) cJSON_AddStringToObject(o, "name", nm->valuestring);
        } else if (strncmp(sec, "devices/", 8) == 0) {
            cJSON_AddStringToObject(o, "type", "device_page");
            cJSON_AddStringToObject(o, "id", sec + 8);
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(dev_ids, sec + 8);
            if (cJSON_IsString(nm)) cJSON_AddStringToObject(o, "name", nm->valuestring);
        } else {
            cJSON_AddStringToObject(o, "type", "other");
            cJSON_AddStringToObject(o, "id", sec);
        }
        cJSON_AddNumberToObject(o, "count", g->valuedouble);
        cJSON_AddItemToArray(ga, o);
    }
    cJSON_Delete(groups);
    cJSON *u = cJSON_CreateObject();
    cJSON_AddStringToObject(u, "type", type);
    if (slot > 0) cJSON_AddNumberToObject(u, "slot", slot);
    cJSON_AddNumberToObject(u, "count", count);
    cJSON_AddItemToObject(u, "keys", keys);
    cJSON_AddItemToObject(u, "groups", ga);
    cJSON_AddItemToArray(users, u);
}

static void id_text(const cJSON *j, char *out, size_t out_sz) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) snprintf(out, out_sz, "%ld", (long)j->valuedouble);
}

/* Which touchscreen remote slots hub_rf reports active (GET /api/rf/status, "slots"[].active),
 * into paired[1..REMOTE_SLOT_MAX]; stays 0 when hub_rf does not answer */
static int rf_slots_active(int paired[REMOTE_SLOT_MAX + 1]) {
    for (int k = 0; k <= REMOTE_SLOT_MAX; k++) paired[k] = 0;
    cJSON *st = state_watch_fetch_rf_status();
    const cJSON *slots = st ? cJSON_GetObjectItemCaseSensitive(st, "slots") : NULL;
    int answered = cJSON_IsArray(slots);
    const cJSON *sl;
    cJSON_ArrayForEach(sl, slots) {
        const cJSON *jn = cJSON_GetObjectItemCaseSensitive(sl, "slot");
        int k = cJSON_IsNumber(jn) ? jn->valueint : 0;
        if (k >= 1 && k <= REMOTE_SLOT_MAX) paired[k] = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sl, "active"));
    }
    cJSON_Delete(st);
    return answered;
}

/* The slot's remote_slot<N>_version.json names a remote (remote_id or skin; an unpair clears both
 * and keeps the file): require_remote. Else: the file exists. */
static int slot_version_file_counts(int slot, int require_remote) {
    char name[40];
    snprintf(name, sizeof(name), "remote_slot%d_version.json", slot);
    if (!require_remote) return access(config_store_path(name), F_OK) == 0;
    size_t len = 0;
    char *txt = read_file_text_alloc(config_store_path(name), 8192, &len);
    cJSON *v = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    const cJSON *rid = v ? cJSON_GetObjectItemCaseSensitive(v, "remote_id") : NULL;
    const cJSON *skin = v ? cJSON_GetObjectItemCaseSensitive(v, "skin") : NULL;
    int named = (cJSON_IsString(rid) && rid->valuestring[0]) || (cJSON_IsNumber(skin) && skin->valueint != 0);
    cJSON_Delete(v);
    return named;
}

/* Key bindings that use the device, in the maps of paired touchscreen slots and of the Bluetooth
 * remote. A slot counts when hub_rf reports it active, or, not active, when its version file still
 * names a remote (remote_id or skin: an unpair clears them); when hub_rf does not answer, when its
 * version file exists. A map of any other slot (an old file, an unpaired remote) cannot be opened
 * by the legacy editor and does not count. Sections of activities and pages of devices that no longer exist
 * do not count either. Read without the configuration lock (the maps are not under it). */
static cJSON *device_map_users(const char *dev_id) {
    cJSON *users = cJSON_CreateArray();
    cJSON *act_ids = cJSON_CreateObject(); /* id -> name */
    cJSON *dev_ids = cJSON_CreateObject();
    cJSON *devs_root = config_store_devices_copy();
    const cJSON *devs = devs_root ? cJSON_GetObjectItemCaseSensitive(devs_root, "devices") : (const cJSON *)0;
    const cJSON *d;
    cJSON_ArrayForEach(d, devs) {
        char did[64];
        id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), did, sizeof(did));
        const cJSON *nm = cJSON_GetObjectItemCaseSensitive(d, "name");
        if (did[0] && !cJSON_GetObjectItemCaseSensitive(dev_ids, did)) {
            cJSON_AddStringToObject(dev_ids, did, cJSON_IsString(nm) && nm->valuestring ? nm->valuestring : did);
        }
    }
    cJSON_Delete(devs_root);
    cJSON *acts_root = config_store_activities_copy();
    const cJSON *acts = acts_root ? (cJSON_IsArray(acts_root) ? acts_root
                                     : cJSON_GetObjectItemCaseSensitive(acts_root, "activities")) : NULL;
    const cJSON *a;
    cJSON_ArrayForEach(a, acts) {
        char aid[64];
        id_text(cJSON_GetObjectItemCaseSensitive(a, "id"), aid, sizeof(aid));
        const cJSON *nm = cJSON_GetObjectItemCaseSensitive(a, "name");
        if (aid[0] && !cJSON_GetObjectItemCaseSensitive(act_ids, aid)) {
            cJSON_AddStringToObject(act_ids, aid, cJSON_IsString(nm) && nm->valuestring ? nm->valuestring : aid);
        }
    }
    cJSON_Delete(acts_root);

    int paired[REMOTE_SLOT_MAX + 1];
    int answered = rf_slots_active(paired);
    for (int slot = 1; slot <= REMOTE_SLOT_MAX; slot++) {
        char name[40];
        if (!paired[slot] && !slot_version_file_counts(slot, answered)) continue;
        snprintf(name, sizeof(name), "remote_slot%d_map.json", slot);
        add_map_users(users, name, "remote_map", slot, dev_id, act_ids, dev_ids);
    }
    add_map_users(users, "bt_remote_map.json", "bt_remote_map", 0, dev_id, act_ids, dev_ids);
    cJSON_Delete(act_ids);
    cJSON_Delete(dev_ids);
    return users;
}

/* What uses the device in the configuration: activities (sequences, device lists) and other
 * devices (Bluetooth trigger), appended to users. 0 when the device does not exist, else 1.
 * Call with config_store_lock() held. */
static int device_config_users(const char *dev_id, cJSON *users) {
    cJSON *devs_root = config_store_devices_copy();
    const cJSON *devs = devs_root ? cJSON_GetObjectItemCaseSensitive(devs_root, "devices") : NULL;
    int exists = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, devs) {
        char did[64];
        id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), did, sizeof(did));
        if (strcmp(did, dev_id) == 0) {
            exists = 1;
            continue;
        }
        if (names_device(cJSON_GetObjectItemCaseSensitive(d, "btTriggerDeviceId"), dev_id)) {
            const cJSON *jn = cJSON_GetObjectItemCaseSensitive(d, "name");
            cJSON *u = cJSON_CreateObject();
            cJSON_AddStringToObject(u, "type", "device");
            cJSON_AddStringToObject(u, "id", did);
            cJSON_AddStringToObject(u, "name", cJSON_IsString(jn) && jn->valuestring ? jn->valuestring : "");
            cJSON_AddStringToObject(u, "field", "btTriggerDeviceId");
            cJSON_AddItemToArray(users, u);
        }
        /* a Combined device's "ha" commands keep a HomeAssistant device that left the export (12.3) */
        if (!device_is_home_assistant(d)) {
            int ha_used = 0;
            const cJSON *cmd;
            cJSON_ArrayForEach(cmd, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
                const cJSON *tr = cJSON_GetObjectItemCaseSensitive(cmd, "transport");
                if (!cJSON_IsString(tr) || strcasecmp(tr->valuestring, "ha") != 0) continue;
                const cJSON *ha = cJSON_GetObjectItemCaseSensitive(cmd, "ha");
                if (names_device(cJSON_GetObjectItemCaseSensitive(ha, "device"), dev_id)) {
                    ha_used = 1;
                    break;
                }
            }
            if (ha_used) {
                const cJSON *jn = cJSON_GetObjectItemCaseSensitive(d, "name");
                cJSON *u = cJSON_CreateObject();
                cJSON_AddStringToObject(u, "type", "device");
                cJSON_AddStringToObject(u, "id", did);
                cJSON_AddStringToObject(u, "name", cJSON_IsString(jn) && jn->valuestring ? jn->valuestring : "");
                cJSON_AddStringToObject(u, "field", "commands");
                cJSON_AddItemToArray(users, u);
            }
        }
    }
    cJSON_Delete(devs_root);
    if (!exists) return 0;

    cJSON *acts_root = config_store_activities_copy();
    const cJSON *acts = acts_root ? (cJSON_IsArray(acts_root) ? acts_root
                                     : cJSON_GetObjectItemCaseSensitive(acts_root, "activities")) : NULL;
    const cJSON *a;
    cJSON_ArrayForEach(a, acts) {
        cJSON *fields = cJSON_CreateArray();
        const cJSON *f;
        cJSON_ArrayForEach(f, a) {
            if (!f->string) continue;
            int used = 0;
            if (strcmp(f->string, "deviceIds") == 0 && cJSON_IsArray(f)) {
                const cJSON *e;
                cJSON_ArrayForEach(e, f) if (names_device(e, dev_id)) used = 1;
            } else if (cJSON_IsObject(f) || cJSON_IsArray(f)) {
                used = tree_uses_device(f, dev_id);
            } else if (strcmp(f->string, "deviceId") == 0) {
                used = names_device(f, dev_id);
            }
            if (used) cJSON_AddItemToArray(fields, cJSON_CreateString(f->string));
        }
        if (cJSON_GetArraySize(fields) == 0) {
            cJSON_Delete(fields);
            continue;
        }
        char aid[64];
        id_text(cJSON_GetObjectItemCaseSensitive(a, "id"), aid, sizeof(aid));
        const cJSON *jn = cJSON_GetObjectItemCaseSensitive(a, "name");
        cJSON *u = cJSON_CreateObject();
        cJSON_AddStringToObject(u, "type", "activity");
        cJSON_AddStringToObject(u, "id", aid);
        cJSON_AddStringToObject(u, "name", cJSON_IsString(jn) && jn->valuestring ? jn->valuestring : "");
        cJSON_AddItemToObject(u, "fields", fields);
        cJSON_AddItemToArray(users, u);
    }
    cJSON_Delete(acts_root);
    return 1;
}

/* The ids of the configured devices or activities ("devices" or "activities"), as strings */
/* NULL when the configuration cannot be read (no memory): nothing may be removed then */
static cJSON *configured_ids(const char *what) {
    int devices = strcmp(what, "devices") == 0;
    cJSON *root = devices ? config_store_devices_copy() : config_store_activities_copy();
    if (!root) return NULL;
    cJSON *ids = cJSON_CreateArray();
    const cJSON *list = !root ? (const cJSON *)0 : cJSON_IsArray(root) ? root : cJSON_GetObjectItemCaseSensitive(root, what);
    const cJSON *it;
    cJSON_ArrayForEach(it, list) {
        char id[64];
        id_text(cJSON_GetObjectItemCaseSensitive(it, "id"), id, sizeof(id));
        if (id[0]) cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    }
    cJSON_Delete(root);
    return ids;
}

static int id_listed(const cJSON *ids, const char *id) {
    const cJSON *e;
    cJSON_ArrayForEach(e, ids) {
        if (cJSON_IsString(e) && strcmp(e->valuestring, id) == 0) return 1;
    }
    return 0;
}

/* one rewrite of the maps at a time (they share a temp name) */
static pthread_mutex_t s_drop_lock = PTHREAD_MUTEX_INITIALIZER;

/* The same lock, for the combine (http_api_device_combine.c): 0 once held, within 5 s */
int remote_maps_lock(void) {
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    return pthread_mutex_timedlock(&s_drop_lock, &deadline) == 0 ? 0 : -1;
}

void remote_maps_unlock(void) {
    pthread_mutex_unlock(&s_drop_lock);
}

int remote_maps_drop_section(const char *section, const char *id) {
    if (!section || !id || !id[0]) return 0;
    /* only once the configuration no longer has it (its save may have failed) */
    cJSON *ids = configured_ids(section);
    if (!ids || id_listed(ids, id)) {
        cJSON_Delete(ids);
        return 0;
    }
    /* another delete's rewrite: up to 5 s */
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    if (pthread_mutex_timedlock(&s_drop_lock, &deadline) != 0) {
        printf("[-] Maps busy: %s/%s left in the remote maps\n", section, id);
        cJSON_Delete(ids);
        return 0;
    }
    static const char *const files[] = { "remote_slot1_map.json", "remote_slot2_map.json", "remote_slot3_map.json",
                                         "remote_slot4_map.json", "remote_slot5_map.json", "remote_slot6_map.json",
                                         "bt_remote_map.json" };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s", config_store_path(files[i]));
        char stale[300];
        snprintf(stale, sizeof(stale), "%s.drop", path);
        unlink(stale); /* left by a power cut during an earlier rewrite */
        /* The map editors save a whole file with no lock; a save in between is not overwritten:
         * the file is read again when it changed while it was being edited here (a few tries) */
        for (int attempt = 0; attempt < 3; attempt++) {
            struct stat before, after;
            if (stat(path, &before) != 0) break;
            size_t len = 0;
            char *txt = read_file_text_alloc(path, 512 * 1024, &len);
            cJSON *map = txt ? cJSON_Parse(txt) : NULL;
            free(txt);
            cJSON *sec = map ? cJSON_GetObjectItemCaseSensitive(map, section) : NULL;
            int removed = 0;
            if (cJSON_IsObject(sec)) {
                for (cJSON *c = sec->child, *next; c; c = next) {
                    next = c->next;
                    /* this id, and (devices) the pages of devices deleted before pages went with them */
                    if (c->string && (strcmp(c->string, id) == 0 || (strcmp(section, "devices") == 0 && !id_listed(ids, c->string)))) {
                        cJSON_Delete(cJSON_DetachItemViaPointer(sec, c));
                        removed++;
                    }
                }
            }
            /* an activity's own key layer goes with it, as do those of activities deleted before
             * layers went with them: a new activity given the id would get the old bindings */
            cJSON *lay = (map && strcmp(section, "activities") == 0) ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
            if (cJSON_IsObject(lay)) {
                for (cJSON *c = lay->child, *next; c; c = next) {
                    next = c->next;
                    if (c->string && activity_layer_key(c->string) && (strcmp(c->string, id) == 0 || !id_listed(ids, c->string))) {
                        cJSON_Delete(cJSON_DetachItemViaPointer(lay, c));
                        removed++;
                    }
                }
            }
            /* Activity ids and device ids can both be reused. */
            int bluetooth = strcmp(files[i], "bt_remote_map.json") == 0;
            cJSON *keyboard = bluetooth ? cJSON_GetObjectItemCaseSensitive(map, "keyboard") : NULL;
            cJSON *targets = cJSON_GetObjectItemCaseSensitive(keyboard, "targets");
            if (cJSON_IsObject(targets)) {
                for (cJSON *c = targets->child, *next; c; c = next) {
                    next = c->next;
                    const char *ref = strcmp(section, "activities") == 0 ? c->string : c->valuestring;
                    if (ref && strcmp(ref, id) == 0) {
                        cJSON_Delete(cJSON_DetachItemViaPointer(targets, c));
                        removed++;
                    }
                }
                if (!targets->child) {
                    cJSON_DeleteItemFromObjectCaseSensitive(map, "keyboard");
                    removed++;
                }
            }
            if (!removed) {
                cJSON_Delete(map);
                break;
            }
            /* compact, as the editors save it: the readers load maps below REMOTE_MAP_FILE_MAX */
            char *out = cJSON_PrintUnformatted(map);
            cJSON_Delete(map);
            /* own temp file (one name per map: rewrites are serialized, and a file left by a power
             * cut is replaced by the next one), written and synced, then the map is compared once
             * more right before the rename: an editor save (a rename too: new inode) in between is
             * read again */
            char tmp[300];
            snprintf(tmp, sizeof(tmp), "%s.drop", path);
            int fd = out ? open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
            size_t olen = out ? strlen(out) : 0, done = 0;
            while (fd >= 0 && done < olen) {
                ssize_t w = write(fd, out + done, olen - done);
                if (w <= 0) break;
                done += (size_t)w;
            }
            int written = fd >= 0 && done == olen && fsync(fd) == 0;
            if (fd >= 0) close(fd);
            free(out);
            if (!written) {
                unlink(tmp);
                printf("[-] Could not remove %s/%s from %s\n", section, id, files[i]);
                break;
            }
            if (stat(path, &after) != 0 || after.st_mtime != before.st_mtime || after.st_size != before.st_size ||
                after.st_ino != before.st_ino) {
                unlink(tmp);
                continue; /* saved meanwhile: read it again */
            }
            if (rename(tmp, path) != 0) {
                unlink(tmp);
                printf("[-] Could not remove %s/%s from %s\n", section, id, files[i]);
            } else {
                printf("[*] Removed %d %s section(s) from %s\n", removed, section, files[i]);
                if (bluetooth) bt_route_send_all("reload_map");
            }
            break;
        }
    }
    cJSON_Delete(ids);
    pthread_mutex_unlock(&s_drop_lock);
    return 1;
}

static pthread_mutex_t s_capture_lock = PTHREAD_MUTEX_INITIALIZER;

/* The device list without the credentials of HTTP devices (net_device.h), with the input list of
 * each HomeAssistant device that has one (3.1, taken from its input select: it is not stored). The
 * shared tree is printed as it is when neither applies; with views only, a tree of references to
 * it (no copy); with credentials to hide, a copy is changed. */
static void send_devices_masked(int client_fd, const cJSON *root) {
    int secrets = config_devices_have_secrets(root);
    if (!secrets && !config_devices_have_input_views(root)) {
        send_cjson_resp(client_fd, 200, (cJSON *)root); /* printed only */
        return;
    }
    if (!secrets) { /* views only: references to the shared tree, no copy */
        cJSON *view = config_devices_with_input_views(root);
        if (!view) {
            send_json_error(client_fd, 500, "Out of memory");
            return;
        }
        send_cjson_resp(client_fd, 200, view);
        cJSON_Delete(view);
        return;
    }
    cJSON *copy = cJSON_Duplicate(root, 1);
    if (!copy) {
        send_json_error(client_fd, 500, "Out of memory");
        return;
    }
    config_mask_device_secrets(copy);
    config_devices_add_input_views(copy);
    send_cjson_resp(client_fd, 200, copy);
    cJSON_Delete(copy);
}

/* A device id as text: a JSON string as is, a number as its whole number. Stored ids may be
 * either, and a request may give either, so both sides are compared as text. 0 when neither,
 * or when the string is empty. */
static int device_id_text(const cJSON *j, char *out, size_t out_len) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring && j->valuestring[0]) {
        snprintf(out, out_len, "%s", j->valuestring);
        return 1;
    }
    if (cJSON_IsNumber(j)) {
        snprintf(out, out_len, "%ld", (long)j->valuedouble);
        return out[0] != '\0';
    }
    return 0;
}

/* An icon file name of the Hub's lists (GET /api/icons, /api/custom-icons): a PNG, no path */
static int ha_icon_name_ok(const char *name) {
    size_t n = strlen(name);
    if (n < 5 || n > 63 || strcmp(name + n - 4, ".png") != 0 || name[0] == '.') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '.')) return 0;
    }
    return 1;
}

int http_api_devices_handle(int client_fd, const char *method, const char *clean_path,
                            const char *query, const char *body, const char *req) {
    (void)query;
    (void)req;

    /* Route: GET /api/inventory */
    /* Route: GET /api/ha-bridge (every role) and POST /api/ha-bridge/forget (admin), API.md 12.6 */
    if (strcmp(clean_path, "/api/ha-bridge") == 0 && strcmp(method, "GET") == 0) {
        cJSON *st = ha_bridge_status(NULL);
        if (st) cJSON_AddTrueToObject(st, "ok");
        send_cjson_resp(client_fd, st ? 200 : 500, st);
        cJSON_Delete(st);
        close(client_fd);
        return 1;
    }
    if (strcmp(clean_path, "/api/ha-bridge/forget") == 0 && strcmp(method, "POST") == 0) {
        cJSON *reply = NULL;
        int code = ha_bridge_forget(&reply);
        send_cjson_resp(client_fd, code, reply);
        cJSON_Delete(reply);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/ha-bridge/icons (every role) and POST (admin), API.md 12.6: the icons the
     * touchscreen remotes draw for the Home Assistant levels, an icon file of the Hub each */
    if (strcmp(clean_path, "/api/ha-bridge/icons") == 0 &&
        (strcmp(method, "GET") == 0 || strcmp(method, "POST") == 0)) {
        /* read, changed and written as one: two requests at a time would lose one's choice */
        static pthread_mutex_t s_icons_lock = PTHREAD_MUTEX_INITIALIZER;
        const char *path = config_store_path("config/ha_icons.json");
        pthread_mutex_lock(&s_icons_lock);
        char *text = read_file_text(path, 4096);
        cJSON *icons = text ? cJSON_Parse(text) : NULL;
        free(text);
        if (!cJSON_IsObject(icons)) { cJSON_Delete(icons); icons = cJSON_CreateObject(); }
        if (strcmp(method, "POST") == 0) {
            cJSON *req_json = body ? cJSON_Parse(body) : NULL;
            const cJSON *set = cJSON_GetObjectItemCaseSensitive(req_json, "icons");
            const char *bad = NULL;
            if (!cJSON_IsObject(set)) bad = "Body must be {\"icons\": {...}}";
            for (const cJSON *it = set ? set->child : NULL; !bad && it; it = it->next) {
                int known = 0;
                for (int i = 0; i < RF_HA_ICON_COUNT; i++)
                    if (it->string && strcmp(it->string, rf_ha_icon_id(i)) == 0) known = 1;
                if (!known) { bad = "Unknown level"; break; }
                if (cJSON_IsNull(it) || (cJSON_IsString(it) && !it->valuestring[0])) continue;
                if (!cJSON_IsString(it) || !ha_icon_name_ok(it->valuestring)) bad = "Invalid icon file name";
            }
            if (bad) {
                pthread_mutex_unlock(&s_icons_lock);
                cJSON_Delete(req_json);
                cJSON_Delete(icons);
                send_json_error(client_fd, 400, bad);
                close(client_fd);
                return 1;
            }
            for (const cJSON *it = set->child; it; it = it->next) {
                cJSON_DeleteItemFromObjectCaseSensitive(icons, it->string);
                if (cJSON_IsString(it) && it->valuestring[0])
                    cJSON_AddStringToObject(icons, it->string, it->valuestring);
            }
            cJSON_Delete(req_json);
            char *out = cJSON_PrintUnformatted(icons);
            int rc = out ? write_file_atomic(path, out) : -1;
            free(out);
            pthread_mutex_unlock(&s_icons_lock);
            if (rc != 0) {
                cJSON_Delete(icons);
                send_json_error(client_fd, 500, "ha_icons.json could not be written (flash full?)");
                close(client_fd);
                return 1;
            }
            /* hub_rf: the custom images to the remotes, then RF_MSG_HA_BRIDGE with the new ids */
            hub_rf_request("POST", "/api/rf/ha-icons", "{}");
        } else {
            pthread_mutex_unlock(&s_icons_lock);
        }
        cJSON *res = cJSON_CreateObject();
        cJSON_AddTrueToObject(res, "ok");
        cJSON_AddItemToObject(res, "icons", icons);
        send_cjson_resp(client_fd, 200, res);
        cJSON_Delete(res);
        close(client_fd);
        return 1;
    }

    if (strcmp(clean_path, "/api/inventory") == 0 && strcmp(method, "GET") == 0) {
        cfg_snap_t *snap = NULL;
        const cJSON *devs = config_store_devices_acquire(&snap);
        if (devs) {
            send_devices_masked(client_fd, devs);
            config_store_release(&snap);
        } else {
            send_json_error(client_fd, 404, "DeviceList not found");
        }
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/device-state[?device=<id>] (docs/API.md 13.5): every role */
    if (strcmp(clean_path, "/api/device-state") == 0 && strcmp(method, "GET") == 0) {
        char want[64] = "";
        if (query) http_query_param(query, "device", want, sizeof(want));
        cJSON *resp = cJSON_CreateObject();
        cJSON *arr = device_state_entries(want[0] ? want : NULL);
        if (!resp || !arr) {
            cJSON_Delete(resp);
            cJSON_Delete(arr);
            send_json_error(client_fd, 500, "Out of memory");
        } else {
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddItemToObject(resp, "devices", arr);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/device-state (docs/API.md 13.4): a device state report, admin only (not in
     * the user role's list, http_auth.c) */
    if (strcmp(clean_path, "/api/device-state") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        cJSON *ans = NULL;
        int code = device_state_report(req_j, DEVICE_STATE_SENDER_REST, &ans);
        cJSON_Delete(req_j);
        send_cjson_resp(client_fd, code, ans);
        cJSON_Delete(ans);
        close(client_fd);
        return 1;
    }

    /* Read or correct an estimate without sending a button or rewriting flash. */
    if (!strcmp(clean_path, "/api/input-position") && !strcmp(method, "POST")) {
        cJSON *req = body ? cJSON_Parse(body) : NULL;
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "deviceId"));
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(req, "input");
        char current[64];
        int code = id && (!value || cJSON_IsString(value))
                   ? orch_input_position(id, cJSON_GetStringValue(value), current) : 400;
        cJSON_Delete(req);
        if (code == 200) {
            cJSON *answer = cJSON_CreateObject();
            cJSON_AddTrueToObject(answer, "ok");
            cJSON_AddStringToObject(answer, "input", current);
            send_cjson_resp(client_fd, 200, answer);
            cJSON_Delete(answer);
        } else {
            send_json_error(client_fd, code, code == 409 ? "Wait for the activity to finish" : "Unknown device or input");
        }
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/devices */
    if (strcmp(clean_path, "/api/devices") == 0 && strcmp(method, "GET") == 0) {
        cfg_snap_t *snap = NULL;
        const cJSON *root = config_store_devices_acquire(&snap);
        if (root) {
            send_devices_masked(client_fd, root);
            config_store_release(&snap);
        } else {
            send_json_error(client_fd, 404, "Devices not found");
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/pronto-blast */
    if (strcmp(clean_path, "/api/pronto-blast") == 0 && strcmp(method, "POST") == 0) {
        /* the code whole: a 511-character copy cut longer Pronto codes and sent the cut one */
        char *pronto = NULL;
        uint8_t ports = IR_PORT_ALL;
        int repeats = -1; /* the press's N, 0 to 20; -1: not given, 3 */

        cJSON *req_j = body ? cJSON_Parse(body) : NULL;
        if (req_j) {
            cJSON *jp = cJSON_GetObjectItemCaseSensitive(req_j, "pronto");
            if (jp && cJSON_IsString(jp) && jp->valuestring && jp->valuestring[0]) pronto = strdup(jp->valuestring);

            cJSON *jport = cJSON_GetObjectItemCaseSensitive(req_j, "ports");
            if (jport && cJSON_IsNumber(jport)) ports = (uint8_t)jport->valuedouble;
            else if (jport && cJSON_IsString(jport) && jport->valuestring) ports = (uint8_t)atoi(jport->valuestring);

            cJSON *jrep = cJSON_GetObjectItemCaseSensitive(req_j, "repeats");
            int rep = -1;
            if (jrep && cJSON_IsNumber(jrep)) rep = jrep->valueint;
            else if (jrep && cJSON_IsString(jrep) && jrep->valuestring) rep = repeats_from_text(jrep->valuestring);
            if (rep >= 0) repeats = rep > IR_PRESS_MIN_REPEATS_MAX ? IR_PRESS_MIN_REPEATS_MAX : rep;

            cJSON_Delete(req_j);
        }

        if (!pronto) {
            send_json_error(client_fd, 400, "Missing pronto parameter");
            close(client_fd);
            return 1;
        }

        int rc = hw_ir_send_pronto(pronto, ports, repeats);
        free(pronto);
        if (rc == 0) {
            cJSON *suc = cJSON_CreateObject();
            cJSON_AddBoolToObject(suc, "ok", 1);
            cJSON_AddBoolToObject(suc, "success", 1);
            send_cjson_resp(client_fd, 200, suc);
            cJSON_Delete(suc);
        } else {
            send_json_error(client_fd, 500, "IR send failed");
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/ir-raw: carrier + microsecond timings (spec 3.11); the validation and
     * the send live in hub_cmd_ir_raw, shared with the MQTT command channel */
    if (strcmp(clean_path, "/api/ir-raw") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = (body && body[0]) ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        int code = hub_cmd_ir_raw(req_j, &resp);
        cJSON_Delete(req_j);
        if (!resp) resp = cJSON_CreateObject();
        send_cjson_resp(client_fd, code, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }
#ifdef TEST_HARNESS
    /* Harness only: the arguments of the last hw_ir_send_raw() call */
    if (strcmp(clean_path, "/api/test/ir-raw-last") == 0 && strcmp(method, "GET") == 0) {
        cJSON *o = hw_test_last_raw_json();
        send_cjson_resp(client_fd, 200, o);
        cJSON_Delete(o);
        close(client_fd);
        return 1;
    }
    /* Harness only: shared configuration trees not released yet (a missed release leaks a tree) */
    if (strcmp(clean_path, "/api/test/config-snapshots-held") == 0 && strcmp(method, "GET") == 0) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "held", config_store_snapshots_held());
        send_cjson_resp(client_fd, 200, o);
        cJSON_Delete(o);
        close(client_fd);
        return 1;
    }
#endif

    /* Route: POST /api/ir-send or POST /ir/send */
    if ((strcmp(clean_path, "/api/ir-send") == 0 || strcmp(clean_path, "/ir/send") == 0) && strcmp(method, "POST") == 0) {
        char dev_id[64] = {0};
        char cmd_name[128] = {0};
        char cmd_id[64] = {0};
        char cmd_tr[16] = {0};
        char cmd_plug[64] = {0};
        char *pronto_buf = NULL; /* the code whole (a 2047-character copy cut longer ones) */
        int port = 7;
        int repeats = -1; /* a code's press N, 0 to 20; -1: not given, 3 as for a device without pressMinRepeats */
        int btn_action = HW_BTN_ACTION_TAP;
        int value = 0, has_value = 0, bad_value = 0; /* a plugin command's numeric argument */
        int live = 0; /* "live": true, a person's press: sent like a key from a remote */
        int wait_ms = 0; /* "wait": true or ms (at most 2000): wait for the reply of a plugin
                          * (roadmap 1.4) or of hub_btstack (6.9) */
        cJSON *raw_value = NULL; /* "value" as given: a Home Assistant slider or select takes it (12.4) */
        cJSON *raw_by = NULL; /* "by" as given, instead of a value (12.4) */
        int origin = HA_ORIGIN_API, origin_slot = 0;
        char origin_button[64] = "";
        cJSON *req_j = body ? parse_request_params(body) : NULL;
        if (req_j) {
            cJSON *jid = cJSON_GetObjectItemCaseSensitive(req_j, "deviceId");
            if (!jid) jid = cJSON_GetObjectItemCaseSensitive(req_j, "device_id");
            if (!jid) jid = cJSON_GetObjectItemCaseSensitive(req_j, "device");
            if (!jid) jid = cJSON_GetObjectItemCaseSensitive(req_j, "id");
            if (jid && cJSON_IsString(jid) && jid->valuestring) strncpy(dev_id, jid->valuestring, sizeof(dev_id) - 1);
            else if (jid && cJSON_IsNumber(jid)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jid->valuedouble);

            cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(req_j, "command");
            if (!jcmd) jcmd = cJSON_GetObjectItemCaseSensitive(req_j, "name");
            /* cut as the sanitizer cuts a stored command name, so an over-long name still matches */
            if (jcmd && cJSON_IsString(jcmd) && jcmd->valuestring) utf8_copy(cmd_name, sizeof(cmd_name), jcmd->valuestring);

            cJSON *jcid = cJSON_GetObjectItemCaseSensitive(req_j, "commandId");
            if (jcid && cJSON_IsString(jcid) && jcid->valuestring) strncpy(cmd_id, jcid->valuestring, sizeof(cmd_id) - 1);
            /* "keyCode" alone: the device's command with that code (a BD remote key passed
             * through to a PlayStation 3 device by its code, 6.2c) */
            const char *jkey = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req_j, "keyCode"));
            if (jkey && jkey[0] && !cmd_name[0] && !cmd_id[0] && dev_id[0] &&
                !hw_device_command_for_keycode(dev_id, jkey, cmd_name, sizeof(cmd_name), cmd_id, sizeof(cmd_id))) {
                cJSON_Delete(req_j);
                send_json_error(client_fd, 404, "The device has no command with that keyCode");
                close(client_fd);
                return 1;
            }
            cJSON *jctr = cJSON_GetObjectItemCaseSensitive(req_j, "transport");
            if (jctr && cJSON_IsString(jctr) && jctr->valuestring) strncpy(cmd_tr, jctr->valuestring, sizeof(cmd_tr) - 1);
            cJSON *jcplug = cJSON_GetObjectItemCaseSensitive(req_j, "plugin");
            if (jcplug && cJSON_IsString(jcplug) && jcplug->valuestring) strncpy(cmd_plug, jcplug->valuestring, sizeof(cmd_plug) - 1);

            cJSON *jact = cJSON_GetObjectItemCaseSensitive(req_j, "action");
            if (jact && cJSON_IsString(jact) && jact->valuestring) {
                if (strcasecmp(jact->valuestring, "press") == 0 || strcasecmp(jact->valuestring, "down") == 0) {
                    btn_action = HW_BTN_ACTION_PRESS;
                } else if (strcasecmp(jact->valuestring, "hold") == 0 || strcasecmp(jact->valuestring, "repeat") == 0) {
                    btn_action = HW_BTN_ACTION_REPEAT;
                } else if (strcasecmp(jact->valuestring, "release") == 0 || strcasecmp(jact->valuestring, "up") == 0) {
                    btn_action = HW_BTN_ACTION_RELEASE;
                }
            }

            cJSON *jpronto = cJSON_GetObjectItemCaseSensitive(req_j, "pronto");
            if (!jpronto) jpronto = cJSON_GetObjectItemCaseSensitive(req_j, "code");
            if (!jpronto) jpronto = cJSON_GetObjectItemCaseSensitive(req_j, "raw");
            if (jpronto && cJSON_IsString(jpronto) && jpronto->valuestring && jpronto->valuestring[0]) {
                pronto_buf = strdup(jpronto->valuestring);
            }

            live = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(req_j, "live"));

            cJSON *jwait = cJSON_GetObjectItemCaseSensitive(req_j, "wait");
            if (cJSON_IsTrue(jwait)) wait_ms = 2000;
            else if (jwait && cJSON_IsNumber(jwait) && jwait->valueint > 0) {
                wait_ms = jwait->valueint > 2000 ? 2000 : jwait->valueint;
            }

            cJSON *jport = cJSON_GetObjectItemCaseSensitive(req_j, "port");
            if (jport && cJSON_IsNumber(jport) && jport->valueint > 0) port = jport->valueint;

            /* a number or its text, as /api/pronto-blast takes it; anything else is not given */
            cJSON *jrep = cJSON_GetObjectItemCaseSensitive(req_j, "repeats");
            int rep = -1;
            if (jrep && cJSON_IsNumber(jrep)) rep = jrep->valueint;
            else if (jrep && cJSON_IsString(jrep) && jrep->valuestring) rep = repeats_from_text(jrep->valuestring);
            if (rep >= 0) repeats = rep > IR_PRESS_MIN_REPEATS_MAX ? IR_PRESS_MIN_REPEATS_MAX : rep;

            /* An integer (a number or its text); 1.9, "abc" or true is refused, not cut or taken as 0 */
            cJSON *jval = cJSON_GetObjectItemCaseSensitive(req_j, "value");
            if (jval && cJSON_IsNumber(jval) && jval->valuedouble == (double)jval->valueint &&
                    jval->valueint != HW_VALUE_NONE) {
                value = jval->valueint;
                has_value = 1;
            } else if (jval && cJSON_IsString(jval) && jval->valuestring && jval->valuestring[0]) {
                char *end = NULL;
                long v = strtol(jval->valuestring, &end, 10);
                if (end && *end == '\0' && v >= -2147483647L && v <= 2147483647L) {
                    value = (int)v;
                    has_value = 1;
                } else {
                    bad_value = 1;
                }
            } else if (jval && !cJSON_IsNull(jval)) {
                bad_value = 1;
            }
            if (jval && !cJSON_IsNull(jval)) raw_value = cJSON_Duplicate(jval, 1);
            const cJSON *jby = cJSON_GetObjectItemCaseSensitive(req_j, "by");
            if (jby && !cJSON_IsNull(jby)) raw_by = cJSON_Duplicate(jby, 1);

            /* hub_rf's and hub_btstack's sends over this route: the origin follows the sender
             * (12.4, 14.2), and only a Hub process on loopback names one */
            const char *jorig = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req_j, "origin"));
            char peer[64] = "";
            if (jorig && get_client_ip(client_fd, peer, sizeof(peer)) == 0 &&
                (strcmp(peer, "127.0.0.1") == 0 || strcmp(peer, "::1") == 0)) {
                origin = ha_origin_from_name(jorig);
                const cJSON *jslot = cJSON_GetObjectItemCaseSensitive(req_j, "slot");
                if (origin == HA_ORIGIN_REMOTE && cJSON_IsNumber(jslot) && jslot->valueint > 0) origin_slot = jslot->valueint;
                /* a remote's binding: its value is for a Home Assistant slider or select only
                 * (12.4 "Fixed values in bindings"). Any other command ignores it and the key is
                 * sent, as from the key channel: no plugin value, no 400 for a text. */
                if (origin == HA_ORIGIN_REMOTE || origin == HA_ORIGIN_BT_REMOTE) {
                    utf8_copy(origin_button, sizeof(origin_button),
                              cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req_j, "button")));
                    has_value = 0;
                    bad_value = 0;
                    value = HW_VALUE_NONE;
                }
            }

            cJSON_Delete(req_j);
        }

        /* a value that is not an integer is refused unless the command is a Home Assistant one
         * (the sender decides: HW_ERR_VALUE_NOT_INT); nothing is sent either way */
        if (bad_value && (pronto_buf || !dev_id[0])) {
            free(pronto_buf);
            cJSON_Delete(raw_value);
            cJSON_Delete(raw_by);
            send_json_error(client_fd, 400, "value must be an integer");
            close(client_fd);
            return 1;
        }

        /* a code that is neither Pronto nor a Harmony code is the caller's error, not a failed
         * send: 400, nothing goes out */
        if (pronto_buf && !hw_ir_code_encodes(pronto_buf)) {
            free(pronto_buf);
            cJSON_Delete(raw_value);
            cJSON_Delete(raw_by);
            send_json_error(client_fd, 400, "Code not understood by the IR encoder");
            close(client_fd);
            return 1;
        }

        int rc = -1;
        int by_code = pronto_buf != NULL; /* a code given as it is: no device or command to look up */
        const char *bt_result = NULL; /* "wait": acked, nacked, pending, unknown, untracked */
        bt_ack_result_t bt_res;
        memset(&bt_res, 0, sizeof(bt_res));
        if (pronto_buf) {
            rc = hw_ir_send_pronto(pronto_buf, (uint8_t)port, repeats);
            /* Harmony codes (G:<protocol>:... and the raw timing form F<carrier>P..S..) are not
             * Pronto: the keycode sender takes them */
            if (rc != 0 && (strncmp(pronto_buf, "G:", 2) == 0 || pronto_buf[0] == 'F' || pronto_buf[0] == 'f')) {
                rc = hw_ir_send_harmony_keycode(pronto_buf, (uint8_t)port, repeats);
            }
            free(pronto_buf);
        } else if (dev_id[0] && (cmd_id[0] || cmd_name[0])) {
            /* live: no gaps before it, and for an HTTP or TCP device dropped when it waited too
             * long in the send queue (net_action.c), as a key from a remote. Not live (scripts,
             * Home Assistant, MQTT): it waits its turn and goes out. */
            ha_send_ctx_t hctx;
            ha_ctx_init(&hctx, origin);
            hctx.slot = origin_slot;
            hctx.button = origin_button;
            hctx.value = raw_value;
            hctx.by = raw_by;
            hctx.value_not_int = bad_value;
            /* a single tap waits for the integration's result (12.4); everything else, a live
             * press, and a remote's key that hub_rf or hub_btstack posts (origin remote or
             * bt_remote: remote keys never wait) is answered as soon as it is handed over.
             * The caller's own action counts: a press of a command that fires once is sent as a
             * tap (cmd_class.h), and is still answered at once (5.1). The plugin "wait" field
             * (roadmap 1.4) does not change it. */
            hctx.wait = (live || origin != HA_ORIGIN_API || btn_action != HW_BTN_ACTION_TAP) ? HA_WAIT_NONE
                                                                                            : HA_WAIT_REST;
            ha_send_ctx_t *hprev = ha_ctx_push(&hctx);
            g_live_remote_key = live;
            /* "wait": the plugin datagram and the Bluetooth line of this command are kept for
             * their reply (plugin_ipc.h, bt_ack.h). Not for a live press: a person's key is sent
             * like a remote's and never waits. */
            if (wait_ms > 0 && !live) {
                plugin_ipc_track_begin();
                bt_ack_track_begin();
            }
            rc = live
                ? hw_device_command_send_ref(dev_id, 0,
                                             cmd_id[0] ? cmd_id : NULL,
                                             cmd_name[0] ? cmd_name : NULL,
                                             cmd_tr[0] ? cmd_tr : NULL,
                                             cmd_plug[0] ? cmd_plug : NULL,
                                             btn_action, has_value ? value : HW_VALUE_NONE)
                : hw_device_command_send_api_ref(dev_id, 0,
                                                 cmd_id[0] ? cmd_id : NULL,
                                                 cmd_name[0] ? cmd_name : NULL,
                                                 cmd_tr[0] ? cmd_tr : NULL,
                                                 cmd_plug[0] ? cmd_plug : NULL,
                                                 btn_action, has_value ? value : HW_VALUE_NONE);
            plugin_ipc_track_end();
            g_live_remote_key = 0;
            ha_ctx_pop(hprev);
            cJSON_Delete(raw_value);
            raw_value = NULL;
            cJSON_Delete(raw_by);
            raw_by = NULL;
            uint32_t bt_req = bt_ack_track_end();
            if (wait_ms > 0 && !live && rc == 0) {
                if (bt_req) {
                    int bt_ms = bt_rest_wait_ms();
                    if (wait_ms < bt_ms) bt_ms = wait_ms;
                    bt_ack_state_t st = bt_ack_wait(bt_req, bt_ms, &bt_res);
                    bt_ack_release(bt_req);
                    bt_result = st == BT_ACK_ACKED ? "acked" : st == BT_ACK_NACKED ? "nacked" : st == BT_ACK_PENDING ? "pending" : "unknown";
                } else if (hw_device_command_is_bt_ref(dev_id, 0, cmd_id, cmd_name, cmd_tr, cmd_plug)) {
                    bt_result = "untracked"; /* an older hub_btstack, or none running: no reply comes */
                }
            } else if (bt_req) {
                bt_ack_release(bt_req);
            }
            /* the same answer by name, by id and for a retry (the duplicate filter, hw_action.c) */
            if (rc == HW_ERR_NO_CODE) {
                send_json_error(client_fd, 409, HW_ERR_NO_CODE_TEXT);
                close(client_fd);
                return 1;
            }
            if (rc == HW_ERR_VALUE_RANGE || rc == HW_ERR_VALUE_MISSING) {
                send_json_error(client_fd, 400, rc == HW_ERR_VALUE_RANGE ? "value out of range"
                                                                         : "value required (the command has a range)");
                close(client_fd);
                return 1;
            }
            /* a value that is not an integer, sent to no Home Assistant command (an unknown device
             * or command too): 400 as before 12.4, nothing went out */
            if (bad_value && rc != 0 && hw_send_result_http(rc, NULL) == 0) {
                send_json_error(client_fd, 400, "value must be an integer");
                close(client_fd);
                return 1;
            }
            const char *ha_text = NULL;
            int ha_code = hw_send_result_http(rc, &ha_text);
            if (rc == 0 && hctx.waiting) {
                /* the worker waits for the result (at most the 2 s of 12.4), outside every lock */
                char err[160];
                ha_code = ha_command_wait(hctx.waiter, err, sizeof(err));
                if (ha_code != 200) {
                    cJSON *resp = cJSON_CreateObject();
                    cJSON_AddFalseToObject(resp, "ok");
                    cJSON_AddStringToObject(resp, "deviceId", dev_id);
                    if (cmd_id[0]) cJSON_AddStringToObject(resp, "commandId", cmd_id);
                    if (cmd_name[0]) cJSON_AddStringToObject(resp, "command", cmd_name);
                    cJSON_AddStringToObject(resp, "error", ha_code == 504 ? "Home Assistant did not answer" :
                                                           ha_code == 503 ? HW_ERR_HA_NO_BRIDGE_TEXT : err);
                    send_cjson_resp(client_fd, ha_code, resp);
                    cJSON_Delete(resp);
                    close(client_fd);
                    return 1;
                }
            } else if (rc != 0 && ha_text) {
                cJSON *resp = cJSON_CreateObject();
                cJSON_AddFalseToObject(resp, "ok");
                cJSON_AddStringToObject(resp, "deviceId", dev_id);
                if (cmd_id[0]) cJSON_AddStringToObject(resp, "commandId", cmd_id);
                if (cmd_name[0]) cJSON_AddStringToObject(resp, "command", cmd_name);
                cJSON_AddStringToObject(resp, "error", ha_text);
                send_cjson_resp(client_fd, ha_code, resp);
                cJSON_Delete(resp);
                close(client_fd);
                return 1;
            }
        } else {
            cJSON_Delete(raw_value);
            cJSON_Delete(raw_by);
            send_json_error(client_fd, 400, "Missing deviceId/command or pronto code");
            close(client_fd);
            return 1;
        }
        cJSON_Delete(raw_value); /* the pronto path */
        cJSON_Delete(raw_by);

        int bt_nacked = bt_result && strcmp(bt_result, "nacked") == 0;
        int bt_pending = bt_result && (strcmp(bt_result, "pending") == 0 || strcmp(bt_result, "unknown") == 0);
        int http_code = bt_nacked ? 503 : bt_pending ? 202 : 200;
        int resp_ok = (rc == 0) && !bt_nacked;
        cJSON *resp = cJSON_CreateObject();
        if (dev_id[0]) cJSON_AddStringToObject(resp, "deviceId", dev_id);
        if (bt_result) {
            /* 6.9: the reply of hub_btstack, when "wait" asked for it */
            cJSON *jb = cJSON_AddObjectToObject(resp, "bt");
            if (jb) {
                cJSON_AddStringToObject(jb, "result", bt_result);
                if (bt_res.state == BT_ACK_ACKED && bt_res.addr[0]) cJSON_AddStringToObject(jb, "host", bt_res.addr);
                if (bt_nacked) cJSON_AddStringToObject(jb, "reason", bt_res.reason);
            }
            if (bt_nacked) {
                char et[96];
                snprintf(et, sizeof(et), "Bluetooth command not sent: %s", bt_ack_reason_text(bt_res.reason));
                cJSON_AddStringToObject(resp, "error", et);
            }
        }
        if (cmd_id[0]) cJSON_AddStringToObject(resp, "commandId", cmd_id);
        if (cmd_name[0]) cJSON_AddStringToObject(resp, "command", cmd_name);

        if (rc == 0 && wait_ms > 0 && !live) {
            char req_id[PLUGIN_IPC_REQ_ID_MAX] = {0};
            hw_plugin_last_req_id(req_id, sizeof(req_id));
            if (req_id[0]) {
                int plug_ok = 0;
                char plug_reason[PLUGIN_IPC_REASON_MAX] = {0};
                int wrc = plugin_ipc_wait_reply(req_id, wait_ms, &plug_ok, plug_reason, sizeof(plug_reason));
                cJSON *jrep = cJSON_CreateObject();
                cJSON_AddStringToObject(jrep, "id", req_id);
                if (wrc == 0) {
                    cJSON_AddBoolToObject(jrep, "ok", plug_ok);
                    if (plug_reason[0]) cJSON_AddStringToObject(jrep, "reason", plug_reason);
                    if (!plug_ok) {
                        resp_ok = 0;
                        http_code = 503;
                        cJSON_AddStringToObject(resp, "error", plug_reason[0] ? plug_reason : "plugin refused command");
                    }
                } else {
                    cJSON_AddBoolToObject(jrep, "pending", 1);
                    http_code = 202;
                }
                cJSON_AddItemToObject(resp, "reply", jrep);
            }
        } else if (rc != 0) {
            /* the Home Assistant refusals were answered above (hw_send_result_http). An unknown
             * device (-5) or command (-6) is the caller's error, not a failed send: 404 with the
             * text of the WebSocket's send_command ack (hub_cmd.c) */
            http_code = rc == HW_ERR_QUEUE_FULL ? 503 :
                        (rc == HW_ERR_TRANSPORT_OFF || rc == HW_ERR_AMBIGUOUS_CMD) ? 409 :
                        (!by_code && (rc == -5 || rc == -6)) ? 404 : 500;
            cJSON_AddStringToObject(resp, "error", rc == HW_ERR_QUEUE_FULL ? "send queue full" :
                                                              !by_code && rc == -5 ? "Device not found" :
                                                              !by_code && rc == -6 ? "Command not found" :
                                                              rc == HW_ERR_TRANSPORT_OFF ? "The command's transport is not on the device's list" :
                                                              rc == HW_ERR_AMBIGUOUS_CMD ? "Multiple commands match that name; specify commandId or transport" :
                                                              "IR transmit failed");
        }
        cJSON_AddBoolToObject(resp, "ok", resp_ok);
        send_cjson_resp(client_fd, http_code, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/ir-capture {"enabled": bool}: the IR capture mode (spec 3.14). While it is
     * on, every received signal is an ir_received event (WebSocket, MQTT <base>/ir/received),
     * except a press learned by POST /api/capture. Shared with the ir_capture command action. */
    if (strcmp(clean_path, "/api/ir-capture") == 0 && strcmp(method, "POST") == 0) {
        cJSON *req_j = (body && body[0]) ? cJSON_Parse(body) : NULL;
        cJSON *resp = NULL;
        int code = hub_cmd_ir_capture(req_j, &resp);
        cJSON_Delete(req_j);
        send_cjson_resp(client_fd, code, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/capture: learn one IR signal from the Hub's IR receiver.
     * Blocks this worker until a signal arrives or the timeout ends (seconds, default 10, 1..30).
     * The receiver thread records the press, also while the capture mode is on (no ir_received
     * event for it); IR sends go out at once meanwhile and a press that overlaps one is not kept.
     * The result is a Harmony raw string (F<carrier hex>P<us hex>S<us hex>...) that /ir/command
     * saves as the command's code and the IR sender plays back as it is. */
    if (strcmp(clean_path, "/api/capture") == 0 &&
        strcmp(method, "POST") == 0) {
        int timeout_s = 10;
        cJSON *req_j = (body && body[0]) ? parse_request_params(body) : NULL;
        if (!req_j && query && query[0]) req_j = parse_request_params(query);
        if (req_j) {
            cJSON *jt = cJSON_GetObjectItemCaseSensitive(req_j, "timeout");
            if (jt && cJSON_IsNumber(jt)) timeout_s = jt->valueint;
            else if (jt && cJSON_IsString(jt) && jt->valuestring) timeout_s = atoi(jt->valuestring);
            cJSON_Delete(req_j);
        }
        if (timeout_s < 1) timeout_s = 1;
        if (timeout_s > 30) timeout_s = 30;

        if (pthread_mutex_trylock(&s_capture_lock) != 0) {
            send_json_error(client_fd, 409, "An IR capture is already running");
            close(client_fd);
            return 1;
        }
        /* a whole press: up to 1023 mark/space pairs, about 6 characters each */
        const size_t raw_size = 16384;
        char *raw = (char *)malloc(raw_size);
        if (!raw) {
            pthread_mutex_unlock(&s_capture_lock);
            send_json_error(client_fd, 500, "Out of memory");
            close(client_fd);
            return 1;
        }
        int rc = ir_i2s_capture(raw, raw_size, (unsigned int)timeout_s);
        pthread_mutex_unlock(&s_capture_lock);

        if (rc == 0) {
            int pulses = 0, frames = 0;
            unsigned long total_us = 0;
            learned_stats(raw, &pulses, &total_us, &frames);
            unsigned long carrier = strtoul(raw + 1, NULL, 16);
            cJSON *resp = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp, "ok", 1);
            cJSON_AddStringToObject(resp, "raw", raw);
            cJSON_AddStringToObject(resp, "keycode", raw);
            cJSON_AddStringToObject(resp, "mode", "raw");
            cJSON_AddNumberToObject(resp, "carrier_hz", (double)carrier);
            cJSON_AddNumberToObject(resp, "pulses", pulses);
            cJSON_AddNumberToObject(resp, "duration_us", (double)total_us);
            cJSON_AddNumberToObject(resp, "frames", frames);
            send_cjson_resp(client_fd, 200, resp);
            cJSON_Delete(resp);
        } else if (rc == -EBUSY) {
            send_json_error(client_fd, 409, "An IR capture is already running");
        } else if (rc == -5 || rc == -6) {
            send_json_error(client_fd, 408, raw[0] ? raw : "No IR signal received");
        } else if (rc == -2 || rc == -3 || rc == -7 || rc == -9) {
            send_json_error(client_fd, 503, raw[0] ? raw : "IR receiver not available");
        } else {
            send_json_error(client_fd, 500, raw[0] ? raw : "IR capture failed");
        }
        free(raw);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/ir-test-learned: play a learned code once on the device's IR port
     * (fields of the learn wizard: deviceId, keycode or raw) */
    if (strcmp(clean_path, "/api/ir-test-learned") == 0 && strcmp(method, "POST") == 0) {
        char dev_id[64] = {0};
        char *code = NULL; /* the code whole (an 8191-character copy cut longer ones) */
        cJSON *req_j = body ? parse_request_params(body) : NULL;
        if (req_j) {
            cJSON *jid = cJSON_GetObjectItemCaseSensitive(req_j, "deviceId");
            if (jid && cJSON_IsString(jid) && jid->valuestring) snprintf(dev_id, sizeof(dev_id), "%s", jid->valuestring);
            else if (jid && cJSON_IsNumber(jid)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jid->valuedouble);
            const char *keys[] = { "keycode", "raw", "code" };
            for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && !code; i++) {
                cJSON *jc = cJSON_GetObjectItemCaseSensitive(req_j, keys[i]);
                if (jc && cJSON_IsString(jc) && jc->valuestring && jc->valuestring[0]) code = strdup(jc->valuestring);
            }
            cJSON_Delete(req_j);
        }
        if (!code) {
            send_json_error(client_fd, 400, "Missing keycode or raw");
            close(client_fd);
            return 1;
        }
        uint8_t ports = device_ir_ports(dev_id);
        int rc = hw_ir_send_harmony_keycode(code, ports, 0); /* N 0: the start part, and the finish part if the code has one */
        free(code);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", rc == 0);
        cJSON_AddNumberToObject(resp, "port", ports);
        if (rc != 0) cJSON_AddStringToObject(resp, "error", rc == -2 ? "Code not understood by the IR encoder" : "IR transmit failed");
        send_cjson_resp(client_fd, rc == 0 ? 200 : (rc == -2 ? 400 : 500), resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: GET /api/device-commands */
    if (strncmp(clean_path, "/api/device-commands", 20) == 0 && strcmp(method, "GET") == 0) {
        char dev_id[64] = {0};
        if (query) {
            cJSON *qp = parse_request_params(query);
            if (qp) {
                cJSON *jid = cJSON_GetObjectItemCaseSensitive(qp, "deviceId");
                if (!jid) jid = cJSON_GetObjectItemCaseSensitive(qp, "id");
                if (jid && cJSON_IsString(jid)) strncpy(dev_id, jid->valuestring, sizeof(dev_id) - 1);
                cJSON_Delete(qp);
            }
        }
        cJSON *res_cmds = cJSON_CreateArray();
        if (dev_id[0]) {
            cfg_snap_t *snap = NULL;
            const cJSON *root = config_store_devices_acquire(&snap);
            if (root) {
                cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                if (devs && cJSON_IsArray(devs)) {
                    cJSON *di = NULL;
                    cJSON_ArrayForEach(di, devs) {
                        cJSON *jid = cJSON_GetObjectItemCaseSensitive(di, "id");
                        char d_id_str[64] = {0};
                        if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                        else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                        if (strcmp(d_id_str, dev_id) == 0) {
                            cJSON *cmds = cJSON_GetObjectItemCaseSensitive(di, "commands");
                            if (cmds && cJSON_IsArray(cmds)) {
                                cJSON *ci = NULL;
                                cJSON_ArrayForEach(ci, cmds) {
                                    cJSON_AddItemToArray(res_cmds, cJSON_Duplicate(ci, 1));
                                }
                            }
                            break;
                        }
                    }
                }
                config_store_release(&snap);
            }
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddItemToObject(resp, "commands", res_cmds);
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/device-net-test {id, command?}: runs one command of an HTTP or TCP
     * device now and answers with its result (without command: connection and TLS handshake
     * only, with the server key fingerprint). POST /api/device-net-pin-forget {id}: removes
     * the pinned key of the device's host and port. */
    if ((strcmp(clean_path, "/api/device-net-test") == 0 || strcmp(clean_path, "/api/device-net-pin-forget") == 0) &&
        strcmp(method, "POST") == 0) {
        int forget = strcmp(clean_path, "/api/device-net-pin-forget") == 0;
        char dev_id[64] = {0}, cmd_name[128] = {0};
        cJSON *req_j = body ? parse_request_params(body) : NULL;
        cJSON *jid = req_j ? cJSON_GetObjectItemCaseSensitive(req_j, "deviceId") : NULL;
        if (!jid && req_j) jid = cJSON_GetObjectItemCaseSensitive(req_j, "id");
        if (cJSON_IsString(jid)) snprintf(dev_id, sizeof(dev_id), "%s", jid->valuestring);
        else if (cJSON_IsNumber(jid)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jid->valuedouble);
        cJSON *jcmd = req_j ? cJSON_GetObjectItemCaseSensitive(req_j, "command") : NULL;
        if (cJSON_IsString(jcmd)) utf8_copy(cmd_name, sizeof(cmd_name), jcmd->valuestring);
        /* a combined device: which of its connections ("http" | "tcp"); a command names its own */
        cJSON *jtr = req_j ? cJSON_GetObjectItemCaseSensitive(req_j, "transport") : NULL;
        int tr_bit = cJSON_IsString(jtr) ? device_transport_bit(jtr->valuestring) : 0;
        int want = tr_bit == DEV_TR_HTTP ? NET_KIND_HTTP : tr_bit == DEV_TR_TCP ? NET_KIND_TCP : 0;
        cJSON_Delete(req_j);

        /* copies of the device and command: the list is not held while the request runs */
        cJSON *dev = NULL, *cmd = NULL;
        cfg_snap_t *snap = NULL;
        const cJSON *root = config_store_devices_acquire(&snap);
        const cJSON *d = NULL;
        const cJSON *dlist = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
        cJSON_ArrayForEach(d, dlist) {
            const cJSON *did = cJSON_GetObjectItemCaseSensitive(d, "id");
            if (!dev_id[0] || !cJSON_IsString(did) || strcmp(did->valuestring, dev_id) != 0) continue;
            dev = cJSON_Duplicate(d, 1);
            const cJSON *c = NULL;
            cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
                const cJSON *cn = cJSON_GetObjectItemCaseSensitive(c, "name");
                if (cmd_name[0] && cJSON_IsString(cn) && strcasecmp(cn->valuestring, cmd_name) == 0) {
                    cmd = cJSON_Duplicate(c, 1);
                    break;
                }
            }
            break;
        }
        config_store_release(&snap);

        if (!dev) {
            send_json_error(client_fd, 404, "No device with that id");
        } else if (!net_device_kind(dev) && !(device_is_combined(dev) &&
                   (want || cmd) && net_device_conn(dev, cmd, want, &(int){0}))) {
            send_json_error(client_fd, 400, "Not an HTTP or TCP device");
        } else if (cmd_name[0] && !cmd && !forget) {
            send_json_error(client_fd, 404, "The device has no command of that name");
        } else if (forget) {
            int rc = net_action_forget_pin(dev, want);
            cJSON *resp_j = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp_j, "ok", rc >= 0);
            cJSON_AddBoolToObject(resp_j, "removed", rc == 0);
            send_cjson_resp(client_fd, rc >= 0 ? 200 : 500, resp_j);
            cJSON_Delete(resp_j);
        } else {
            const cJSON *dn = cJSON_GetObjectItemCaseSensitive(dev, "name");
            cJSON *resp_j = net_action_test(dev, cmd, want, dev_id, cJSON_IsString(dn) ? dn->valuestring : dev_id);
            send_cjson_resp(client_fd, 200, resp_j);
            cJSON_Delete(resp_j);
        }
        cJSON_Delete(dev);
        cJSON_Delete(cmd);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/device-mqtt-test: publish the device's MQTT pulse once (the topic
     * template and pulse of the request, else the device's) */
    if (strcmp(clean_path, "/api/device-mqtt-test") == 0 && strcmp(method, "POST") == 0) {
        char dev_id[64] = {0};
        char dev_name[128] = {0};
        char cmd_name[128] = "PowerToggle";
        char req_topic[256] = {0};
        int req_pulse_ms = 1000;

        cJSON *req_j = body ? parse_request_params(body) : NULL;
        if (req_j) {
            cJSON *jid = cJSON_GetObjectItemCaseSensitive(req_j, "deviceId");
            if (!jid) jid = cJSON_GetObjectItemCaseSensitive(req_j, "id");
            if (jid && cJSON_IsString(jid)) strncpy(dev_id, jid->valuestring, sizeof(dev_id) - 1);
            else if (jid && cJSON_IsNumber(jid)) snprintf(dev_id, sizeof(dev_id), "%ld", (long)jid->valuedouble);

            cJSON *jdev = cJSON_GetObjectItemCaseSensitive(req_j, "device");
            if (jdev && cJSON_IsString(jdev)) strncpy(dev_name, jdev->valuestring, sizeof(dev_name) - 1);

            cJSON *jcmd = cJSON_GetObjectItemCaseSensitive(req_j, "command");
            if (jcmd && cJSON_IsString(jcmd) && jcmd->valuestring[0]) strncpy(cmd_name, jcmd->valuestring, sizeof(cmd_name) - 1);

            cJSON *jtop = cJSON_GetObjectItemCaseSensitive(req_j, "topic");
            if (!jtop) jtop = cJSON_GetObjectItemCaseSensitive(req_j, "mqttTopic");
            if (jtop && cJSON_IsString(jtop) && jtop->valuestring[0]) strncpy(req_topic, jtop->valuestring, sizeof(req_topic) - 1);

            cJSON *jp = cJSON_GetObjectItemCaseSensitive(req_j, "pulseMs");
            if (!jp) jp = cJSON_GetObjectItemCaseSensitive(req_j, "mqttPulse");
            if (jp && cJSON_IsNumber(jp) && jp->valueint > 0) req_pulse_ms = jp->valueint;
            cJSON_Delete(req_j);
        }

        if (!dev_name[0] && dev_id[0]) {
            strncpy(dev_name, dev_id, sizeof(dev_name) - 1);
        }

        char final_topic[256] = {0};
        int final_pulse_ms = 0;
        int mrc = mqtt_dispatch_button_pulse_topic(dev_id, dev_name, cmd_name, req_topic[0] ? req_topic : NULL, req_pulse_ms,
                                                  final_topic, sizeof(final_topic), &final_pulse_ms);
        if (mrc == 0) {
            cJSON *resp_j = cJSON_CreateObject();
            cJSON_AddBoolToObject(resp_j, "ok", 1);
            cJSON_AddNumberToObject(resp_j, "pulseMs", final_pulse_ms);
            cJSON_AddStringToObject(resp_j, "topic", final_topic);
            cJSON_AddStringToObject(resp_j, "message", "MQTT test publish sent");
            send_cjson_resp(client_fd, 200, resp_j);
            cJSON_Delete(resp_j);
        } else {
            send_json_error(client_fd, 503, "MQTT broker not connected");
        }
        close(client_fd);
        return 1;
    }

    /* Route: POST /ir/device, POST /api/device-save, POST /ir/device-mqtt, POST /ir/device-power, or POST /ir/new-device */
    if ((strcmp(clean_path, "/ir/device") == 0 || strcmp(clean_path, "/api/device-save") == 0 ||
         strcmp(clean_path, "/ir/device-mqtt") == 0 || strcmp(clean_path, "/ir/device-power") == 0 ||
         strcmp(clean_path, "/ir/new-device") == 0 || strcmp(clean_path, "/api/new-device") == 0) && strcmp(method, "POST") == 0) {
        cJSON *p = parse_request_params(body);
        if (p && (!device_int_fields_valid(p) || !device_delay_fields_in_range(p) ||
                  press_min_repeats_value(cJSON_GetObjectItemCaseSensitive(p, "pressMinRepeats"), NULL) < 0)) {
            /* A timing field of the wrong type, or a send delay out of range: refuse the whole save (400) */
            cJSON_Delete(p);
            p = NULL;
        }
        if (p && (!device_net_fields_valid(p) || !device_transports_field_valid(p) ||
                  !device_net_fields_valid(cJSON_GetObjectItemCaseSensitive(p, "http")) ||
                  !device_net_fields_valid(cJSON_GetObjectItemCaseSensitive(p, "tcp")))) {
            /* an HTTP/TCP host, port, header or credential that cannot be used (400) */
            cJSON_Delete(p);
            p = NULL;
        }
        if (p && !device_plugin_field_valid(p)) {
            /* "plugin" (or a "plugin:<id>" type) goes into a socket path: a safe id only (400) */
            cJSON_Delete(p);
            p = NULL;
        }
        if (p && (!device_bt_identity_fields_valid(p) || !device_bt_adapter_field_valid(p))) {
            /* a Bluetooth identity that cannot be advertised, or not an adapter id (400) */
            cJSON_Delete(p);
            p = NULL;
        }
        char bad_msg[224] = ""; /* holds a 127-byte command name in its error */
        int success = 0;
        int bt_repair = 0; /* the device's host moved to another adapter: pair it there again */
        int save_failed = 0; /* valid request, devices.json could not be written: 500, not 400 */
        cJSON *ha_old_dev = NULL; /* the device before this save, for the "ha" command rules */
        char dev_id_out[32] = {0};
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            cJSON *j_name = cJSON_GetObjectItemCaseSensitive(p, "name");
            cJSON *j_type = cJSON_GetObjectItemCaseSensitive(p, "type");
            cJSON *j_mfg = cJSON_GetObjectItemCaseSensitive(p, "manufacturer");
            cJSON *j_model = cJSON_GetObjectItemCaseSensitive(p, "model");
            cJSON *j_cp = cJSON_GetObjectItemCaseSensitive(p, "controlPort");
            cJSON *j_mqtt = cJSON_GetObjectItemCaseSensitive(p, "mqttTopic");
            cJSON *j_en = cJSON_GetObjectItemCaseSensitive(p, "mqttEnabled");

            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[32] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }
            int cp_val = 0;
            if (j_cp) {
                if (cJSON_IsNumber(j_cp)) cp_val = (int)j_cp->valuedouble;
                else if (cJSON_IsString(j_cp)) cp_val = atoi(j_cp->valuestring);
            }
            const char *mqtt_top = (j_mqtt && cJSON_IsString(j_mqtt)) ? j_mqtt->valuestring : NULL;

            cJSON *j_pulse = cJSON_GetObjectItemCaseSensitive(p, "mqttPulseMs");
            int pulse_val = (j_pulse && cJSON_IsNumber(j_pulse)) ? (int)j_pulse->valuedouble : 0;
            if (!pulse_val && j_pulse && cJSON_IsString(j_pulse)) pulse_val = atoi(j_pulse->valuestring);

            int has_en = (j_en != NULL);
            int en_val = 0;
            if (has_en) {
                if (cJSON_IsTrue(j_en)) en_val = 1;
                else if (cJSON_IsNumber(j_en)) en_val = (j_en->valuedouble > 0) ? 1 : 0;
                else if (cJSON_IsString(j_en)) en_val = (strcmp(j_en->valuestring, "1") == 0 || strcasecmp(j_en->valuestring, "true") == 0) ? 1 : 0;
            }

            /* a power step on a Home Assistant slider or select (a Combined device's "ha" command)
             * that gives a fixed value must give one the command takes (12.4); every power step is this device's
             * command. A command this same save adds is not stored yet: not checked here. */
            char vwhy[256];
            const char *vprob = NULL;
            if (no_if_steps(cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence"), "powerOnSequence", vwhy, sizeof(vwhy)) != 0 ||
                no_if_steps(cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence"), "powerOffSequence", vwhy, sizeof(vwhy)) != 0 ||
                hw_steps_value_check(cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence"), dev_id[0] ? dev_id : NULL,
                                     "powerOnSequence", 1, vwhy, sizeof(vwhy)) != 0 ||
                hw_steps_value_check(cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence"), dev_id[0] ? dev_id : NULL,
                                     "powerOffSequence", 1, vwhy, sizeof(vwhy)) != 0 ||
                hw_steps_contract_check(cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence"), dev_id[0] ? dev_id : NULL,
                                        "powerOnSequence", vwhy, sizeof(vwhy)) != 0 ||
                hw_steps_contract_check(cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence"), dev_id[0] ? dev_id : NULL,
                                        "powerOffSequence", vwhy, sizeof(vwhy)) != 0 ||
                config_steps_verify_check(cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence"), dev_id, p,
                                          "powerOnSequence", vwhy, sizeof(vwhy)) != 0 ||
                config_steps_verify_check(cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence"), dev_id, p,
                                          "powerOffSequence", vwhy, sizeof(vwhy)) != 0)
                vprob = vwhy;
            /* a value is stored only where it is used: a power step on a command that takes none
             * drops it (a command this save adds is not found and keeps it) */
            hw_steps_drop_unused_values(cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence"), dev_id[0] ? dev_id : NULL);
            hw_steps_drop_unused_values(cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence"), dev_id[0] ? dev_id : NULL);
            if (vprob) {
                cJSON_Delete(p);
                send_json_error(client_fd, 400, vprob);
                close(client_fd);
                return 1;
            }

            /* held until the new list is saved: another save cannot slip in between. Refused at
             * once while a Home Assistant catalog is applied (API.md 12.1) */
            if (config_store_lock_for_write() != 0) {
                cJSON_Delete(p);
                send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                close(client_fd);
                return 1;
            }
            cJSON *root = config_store_devices_copy(); /* NULL only when out of memory: nothing saved */
            cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
            if (root && !devs) {
                devs = cJSON_CreateArray();
                cJSON_AddItemToObject(root, "devices", devs);
            }

            if (devs && !dev_id[0]) {
                int cand = 1;
                while (1) {
                    char cand_s[16];
                    snprintf(cand_s, sizeof(cand_s), "%d", cand);
                    int used = 0;
                    cJSON *chk = NULL;
                    cJSON_ArrayForEach(chk, devs) {
                        cJSON *jid = cJSON_GetObjectItemCaseSensitive(chk, "id");
                        char cur_id[32] = {0};
                        if (jid && cJSON_IsNumber(jid)) snprintf(cur_id, sizeof(cur_id), "%ld", (long)jid->valuedouble);
                        else if (jid && cJSON_IsString(jid)) strncpy(cur_id, jid->valuestring, sizeof(cur_id) - 1);
                        if (strcmp(cur_id, cand_s) == 0) { used = 1; break; }
                    }
                    /* an id a removed Home Assistant device had stays retired (API.md 12.2) */
                    if (!used && ha_bridge_id_retired(cand_s)) used = 1;
                    if (!used) {
                        snprintf(dev_buf, sizeof(dev_buf), "%d", cand);
                        dev_id = dev_buf;
                        break;
                    }
                    cand++;
                }
            }

            if (devs && dev_id[0]) {
                strncpy(dev_id_out, dev_id, sizeof(dev_id_out) - 1);
                cJSON *found_dev = NULL;
                cJSON *dev_item = NULL;
                cJSON_ArrayForEach(dev_item, devs) {
                    cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                    char d_id_str[32] = {0};
                    if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                    else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                    if (strcmp(d_id_str, dev_id) == 0) {
                        found_dev = dev_item;
                        break;
                    }
                }
                int dev_existed = found_dev != NULL;
                /* Home Assistant devices (API.md 12.3): only the catalog makes them and changes
                 * their catalog fields; a save takes the few fields of the Hub's own. A change
                 * of HomeAssistant devices alone starts no remote sync. */
                if (found_dev && device_is_home_assistant(found_dev)) {
                    /* its inputs are the options of its input select (12.2): taken from the
                     * catalog, so a save may send them back unchanged but not change them */
                    cJSON *ha_in = NULL;
                    int ha_in_given = save_inputs_param(p, &ha_in);
                    if (ha_in_given) {
                        cJSON *view = device_inputs_view(found_dev);
                        int same = ha_in_given > 0 && (ha_in && cJSON_GetArraySize(ha_in) > 0
                                                           ? view && cJSON_Compare(ha_in, view, 1)
                                                           : view == NULL);
                        cJSON_Delete(view);
                        cJSON_Delete(ha_in);
                        if (!same) {
                            snprintf(bad_msg, sizeof(bad_msg), "inputs: the inputs of a Home Assistant device are the "
                                     "options of its input select, set by Home Assistant");
                            goto device_save_done;
                        }
                    }
                    const cJSON *ha_links = cJSON_GetObjectItemCaseSensitive(p, "linkedDevices");
                    if (ha_device_save_apply(found_dev, p, bad_msg, sizeof(bad_msg)) == 0 &&
                        (!ha_links || device_links_set(devs, found_dev, ha_links, bad_msg, sizeof(bad_msg)) == 0) &&
                        (save_failed = config_store_save_devices_ha(root)) == 0) {
                        root = NULL;
                        success = 1;
                    }
                    goto device_save_done;
                }
                /* a plain device of that type (a downgrade left it, 12.3) may keep it */
                if (cJSON_IsString(j_type) && strcasecmp(j_type->valuestring, HA_DEVICE_TYPE) == 0 &&
                    !(found_dev && device_is_ha_typed(found_dev))) {
                    snprintf(bad_msg, sizeof(bad_msg), "HomeAssistant devices are made by the Home Assistant catalog only");
                    goto device_save_done;
                }
                /* a name the sanitizer cleans to nothing (only '<', '>' and control characters)
                 * was stored as "Device" */
                if (cJSON_IsString(j_name) && j_name->valuestring[0] &&
                    !command_names_same(j_name->valuestring, j_name->valuestring)) {
                    snprintf(bad_msg, sizeof(bad_msg), "name must have a character other than <, > and control characters");
                    goto device_save_done;
                }
                if (cJSON_IsString(j_name) && j_name->valuestring[0] && ha_name_clash(root, j_name->valuestring, dev_id)) {
                    snprintf(bad_msg, sizeof(bad_msg), "\"%.100s\" is the name or id of a Home Assistant device",
                             j_name->valuestring);
                    goto device_save_done;
                }
                if (!found_dev && ha_bridge_id_retired(dev_id)) {
                    /* an id that once named a Home Assistant device names no other (API.md 12.2) */
                    snprintf(bad_msg, sizeof(bad_msg), "id %.32s named a Home Assistant device and is not given to "
                             "another device: leave deviceId out, the Hub picks a free one", dev_id);
                    goto device_save_done;
                }
                ha_old_dev = found_dev ? cJSON_Duplicate(found_dev, 1) : NULL;
                /* Device state (13.1): whether the stored device's state settings were usable before
                 * this save; a save is refused only when it names them or makes them unusable */
                int ds_ok_before = 1;
                if (found_dev) {
                    char ds_err[160];
                    ds_ok_before = device_state_check_save(found_dev, devs, ds_err, sizeof(ds_err)) == 0;
                }
                if (!found_dev) {
                    found_dev = cJSON_CreateObject();
                    cJSON_AddStringToObject(found_dev, "id", dev_id);
                    cJSON_AddStringToObject(found_dev, "name", (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : dev_id);
                    const char *init_type = (j_type && cJSON_IsString(j_type)) ? j_type->valuestring : "Generic";
                    cJSON_AddStringToObject(found_dev, "type", init_type);
                    cJSON_AddStringToObject(found_dev, "manufacturer", (j_mfg && cJSON_IsString(j_mfg)) ? j_mfg->valuestring : "");
                    cJSON_AddStringToObject(found_dev, "model", (j_model && cJSON_IsString(j_model)) ? j_model->valuestring : "");
                    int init_is_plugin = plugin_mgr_device_plugin_id(p, NULL, 0);
                    if (!init_is_plugin && !net_device_kind(p)) {
                        cJSON_AddNumberToObject(found_dev, "controlPort", cp_val > 0 && cp_val <= IR_PORT_VALID ? cp_val : IR_PORT_ALL);
                    }
                    cJSON_AddItemToObject(found_dev, "commands", cJSON_CreateArray());
                    /* before the Home Assistant devices, which stay last (API.md 12.3) */
                    int first_ha = 0, n_devs = cJSON_GetArraySize(devs);
                    while (first_ha < n_devs && !device_is_home_assistant(cJSON_GetArrayItem(devs, first_ha))) first_ha++;
                    if (first_ha < n_devs) cJSON_InsertItemInArray(devs, first_ha, found_dev);
                    else cJSON_AddItemToArray(devs, found_dev);
                }
                int was_combined = device_is_combined(found_dev);
                int old_tr = was_combined ? 0 : device_single_transport(found_dev);
                if (dev_existed && was_combined && !combined_type_ok(j_type, p, found_dev)) {
                    snprintf(bad_msg, sizeof(bad_msg), "A combined device stays combined: type must be Combined (or "
                             "plugin:<its plugin>); to change the plugin send \"plugin\"");
                    goto device_save_done;
                }
                if (j_cp != NULL) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "controlPort");
                    cJSON_AddNumberToObject(found_dev, "controlPort", cp_val);
                }
                if (has_en) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "mqttEnabled");
                    cJSON_AddNumberToObject(found_dev, "mqttEnabled", en_val);
                }
                if (mqtt_top) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "mqttTopic");
                    cJSON_AddStringToObject(found_dev, "mqttTopic", mqtt_top);
                }
                if (pulse_val > 0) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "mqttPulseMs");
                    cJSON_AddNumberToObject(found_dev, "mqttPulseMs", pulse_val);
                }
                if (j_name && cJSON_IsString(j_name) && j_name->valuestring[0]) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "name");
                    cJSON_AddStringToObject(found_dev, "name", j_name->valuestring);
                }
                /* A combined device stays combined: a save with another type (the plugin settings
                 * form sends "plugin:<id>") changes only what it carries, it does not turn the
                 * device back into a single-transport one and drop the other transports */
                if (j_type && cJSON_IsString(j_type) && !was_combined) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "type");
                    cJSON_AddStringToObject(found_dev, "type", j_type->valuestring);
                }
                if (j_mfg && cJSON_IsString(j_mfg)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "manufacturer");
                    cJSON_AddStringToObject(found_dev, "manufacturer", j_mfg->valuestring);
                }
                if (j_model && cJSON_IsString(j_model)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "model");
                    cJSON_AddStringToObject(found_dev, "model", j_model->valuestring);
                }
                cJSON *j_icon = cJSON_GetObjectItemCaseSensitive(p, "icon");
                if (j_icon) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "icon");
                    if (cJSON_IsString(j_icon)) cJSON_AddStringToObject(found_dev, "icon", j_icon->valuestring);
                    else if (cJSON_IsNumber(j_icon)) cJSON_AddNumberToObject(found_dev, "icon", j_icon->valueint);
                }

                cJSON *j_idd = cJSON_GetObjectItemCaseSensitive(p, "interDeviceDelay");
                if (j_idd) {
                    int val = 0;
                    device_int_field(j_idd, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "interDeviceDelay");
                    cJSON_AddNumberToObject(found_dev, "interDeviceDelay", val);
                }

                cJSON *j_ikd = cJSON_GetObjectItemCaseSensitive(p, "interKeyDelay");
                if (j_ikd) {
                    int val = 0;
                    device_int_field(j_ikd, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "interKeyDelay");
                    cJSON_AddNumberToObject(found_dev, "interKeyDelay", val);
                }

                cJSON *j_hikd = cJSON_GetObjectItemCaseSensitive(p, "holdInterKeyDelay");
                if (j_hikd) {
                    int val = 0;
                    device_int_field(j_hikd, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "holdInterKeyDelay");
                    cJSON_AddNumberToObject(found_dev, "holdInterKeyDelay", val);
                }

                cJSON *j_pod = cJSON_GetObjectItemCaseSensitive(p, "powerOnDelay");
                if (j_pod) {
                    int val = 0;
                    device_int_field(j_pod, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "powerOnDelay");
                    cJSON_AddNumberToObject(found_dev, "powerOnDelay", val);
                }

                /* present: set; null, "" or negative: removed (the Hub's default applies) */
                cJSON *j_pmr = cJSON_GetObjectItemCaseSensitive(p, "pressMinRepeats");
                if (j_pmr) {
                    int val = 0;
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "pressMinRepeats");
                    if (press_min_repeats_value(j_pmr, &val) == 1) cJSON_AddNumberToObject(found_dev, "pressMinRepeats", val);
                }

                /* true (1, "true"): a held infrared key steps once per hold; anything else removes it */
                cJSON *j_rph = cJSON_GetObjectItemCaseSensitive(p, "repeatPerHold");
                if (j_rph) {
                    int val = cJSON_IsTrue(j_rph) || (cJSON_IsNumber(j_rph) && j_rph->valuedouble > 0) || (cJSON_IsString(j_rph) && (strcmp(j_rph->valuestring, "1") == 0 || strcasecmp(j_rph->valuestring, "true") == 0));
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "repeatPerHold");
                    if (val) cJSON_AddTrueToObject(found_dev, "repeatPerHold");
                }

                cJSON *j_pao = cJSON_GetObjectItemCaseSensitive(p, "isPowerAlwaysOn");
                if (j_pao) {
                    int val = cJSON_IsTrue(j_pao) || (cJSON_IsNumber(j_pao) && j_pao->valuedouble > 0) || (cJSON_IsString(j_pao) && (strcmp(j_pao->valuestring, "1") == 0 || strcasecmp(j_pao->valuestring, "true") == 0));
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "isPowerAlwaysOn");
                    cJSON_AddBoolToObject(found_dev, "isPowerAlwaysOn", val);
                }

                cJSON *j_hide = cJSON_GetObjectItemCaseSensitive(p, "hideOnRemote");
                if (j_hide) {
                    int val = cJSON_IsTrue(j_hide) || (cJSON_IsNumber(j_hide) && j_hide->valuedouble > 0) || (cJSON_IsString(j_hide) && (strcmp(j_hide->valuestring, "1") == 0 || strcasecmp(j_hide->valuestring, "true") == 0));
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "hideOnRemote");
                    if (val) cJSON_AddTrueToObject(found_dev, "hideOnRemote");
                }

                cJSON *j_htab = cJSON_GetObjectItemCaseSensitive(p, "hideInDevicesTab");
                if (j_htab) {
                    int val = cJSON_IsTrue(j_htab) || (cJSON_IsNumber(j_htab) && j_htab->valuedouble > 0) || (cJSON_IsString(j_htab) && (strcmp(j_htab->valuestring, "1") == 0 || strcasecmp(j_htab->valuestring, "true") == 0));
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "hideInDevicesTab");
                    if (val) cJSON_AddTrueToObject(found_dev, "hideInDevicesTab");
                }

                cJSON *j_bthost = cJSON_GetObjectItemCaseSensitive(p, "bdaddr");
                if (!j_bthost) j_bthost = cJSON_GetObjectItemCaseSensitive(p, "btHost");
                if (j_bthost && cJSON_IsString(j_bthost)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btHost");
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "bdaddr");
                    cJSON_AddStringToObject(found_dev, "bdaddr", j_bthost->valuestring);
                }

                cJSON *j_btrec = cJSON_GetObjectItemCaseSensitive(p, "btAutoReconnect");
                if (j_btrec) {
                    int val = 1;
                    if (cJSON_IsNumber(j_btrec)) val = (int)j_btrec->valuedouble ? 1 : 0;
                    else if (cJSON_IsBool(j_btrec)) val = cJSON_IsTrue(j_btrec) ? 1 : 0;
                    else if (cJSON_IsString(j_btrec)) val = atoi(j_btrec->valuestring) ? 1 : 0;
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btAutoReconnect");
                    cJSON_AddNumberToObject(found_dev, "btAutoReconnect", val);
                }

                cJSON *j_btdur = cJSON_GetObjectItemCaseSensitive(p, "btReconnectDurationSec");
                if (j_btdur) {
                    int val = 0;
                    device_int_field(j_btdur, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btReconnectDurationSec");
                    cJSON_AddNumberToObject(found_dev, "btReconnectDurationSec", val);
                }

                cJSON *j_btdly = cJSON_GetObjectItemCaseSensitive(p, "btReconnectDelaySec");
                if (j_btdly) {
                    int val = 0;
                    device_int_field(j_btdly, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btReconnectDelaySec");
                    cJSON_AddNumberToObject(found_dev, "btReconnectDelaySec", val);
                }

                cJSON *j_trig_dev = cJSON_GetObjectItemCaseSensitive(p, "btTriggerDeviceId");
                if (j_trig_dev && cJSON_IsString(j_trig_dev)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btTriggerDeviceId");
                    if (j_trig_dev->valuestring[0]) {
                        cJSON_AddStringToObject(found_dev, "btTriggerDeviceId", j_trig_dev->valuestring);
                    }
                }

                cJSON *j_trig_cmd = cJSON_GetObjectItemCaseSensitive(p, "btTriggerCommandName");
                if (j_trig_cmd && cJSON_IsString(j_trig_cmd)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btTriggerCommandName");
                    if (j_trig_cmd->valuestring[0]) {
                        cJSON_AddStringToObject(found_dev, "btTriggerCommandName", j_trig_cmd->valuestring);
                    }
                }

                /* Identity advertised to the host (docs/API.md 3.2): a field left out keeps its
                 * stored value (partial save); null or "" removes it, so the default applies again */
                cJSON *j_btvid = cJSON_GetObjectItemCaseSensitive(p, "btVendorId");
                if (j_btvid) {
                    uint16_t val = 0;
                    int rc = hub_bt_identity_json_id(j_btvid, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btVendorId");
                    if (rc > 0) cJSON_AddNumberToObject(found_dev, "btVendorId", val);
                }
                cJSON *j_btpid = cJSON_GetObjectItemCaseSensitive(p, "btProductId");
                if (j_btpid) {
                    uint16_t val = 0;
                    int rc = hub_bt_identity_json_id(j_btpid, &val);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btProductId");
                    if (rc > 0) cJSON_AddNumberToObject(found_dev, "btProductId", val);
                }
                cJSON *j_btname = cJSON_GetObjectItemCaseSensitive(p, "btName");
                if (j_btname) {
                    char name[HUB_BT_IDENTITY_NAME_MAX] = "";
                    int rc = hub_bt_identity_json_name(j_btname, name, sizeof(name));
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btName");
                    if (rc > 0) cJSON_AddStringToObject(found_dev, "btName", name);
                }

                /* The adapter of the device (docs/API.md 6.10): null or "" goes back to the role's.
                 * A link key belongs to one adapter's address: a paired host that moves to
                 * another adapter has to pair again ("repair" in the answer). */
                cJSON *j_btad = cJSON_GetObjectItemCaseSensitive(p, "btAdapter");
                if (j_btad) {
                    bt_inst_id_t before, after;
                    bt_route_device(found_dev, BT_ROLE_HID_HOST, before);
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "btAdapter");
                    if (cJSON_IsString(j_btad) && j_btad->valuestring[0]) {
                        cJSON_AddStringToObject(found_dev, "btAdapter", j_btad->valuestring);
                    }
                    bt_route_device(found_dev, BT_ROLE_HID_HOST, after);
                    const cJSON *j_host = cJSON_GetObjectItemCaseSensitive(found_dev, "bdaddr");
                    bt_repair = strcmp(before, after) != 0 && cJSON_IsString(j_host) && hub_valid_bdaddr(j_host->valuestring);
                }

                cJSON *j_po = cJSON_GetObjectItemCaseSensitive(p, "powerOnSequence");
                if (j_po && cJSON_IsArray(j_po)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "powerOnSequence");
                    cJSON *po_copy = cJSON_Duplicate(j_po, 1);
                    sanitize_power_steps(po_copy);
                    cJSON_AddItemToObject(found_dev, "powerOnSequence", po_copy);
                }

                cJSON *j_pf = cJSON_GetObjectItemCaseSensitive(p, "powerOffSequence");
                if (j_pf && cJSON_IsArray(j_pf)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "powerOffSequence");
                    cJSON *pf_copy = cJSON_Duplicate(j_pf, 1);
                    sanitize_power_steps(pf_copy);
                    cJSON_AddItemToObject(found_dev, "powerOffSequence", pf_copy);
                }

                int now_combined = device_is_combined(found_dev);
                if (now_combined) {
                    if (!was_combined) device_combined_convert(found_dev, old_tr);
                    cJSON *j_tr = cJSON_GetObjectItemCaseSensitive(p, "transports");
                    if (j_tr) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "transports");
                        cJSON_AddItemToObject(found_dev, "transports", cJSON_Duplicate(j_tr, 1));
                    }
                    static const char *const blocks[] = { "http", "tcp" };
                    for (int bi = 0; bi < 2; bi++) {
                        const cJSON *pb = cJSON_GetObjectItemCaseSensitive(p, blocks[bi]);
                        if (!cJSON_IsObject(pb)) continue;
                        cJSON *db = cJSON_GetObjectItemCaseSensitive(found_dev, blocks[bi]);
                        if (!cJSON_IsObject(db)) {
                            cJSON_DeleteItemFromObjectCaseSensitive(found_dev, blocks[bi]);
                            db = cJSON_AddObjectToObject(found_dev, blocks[bi]);
                        }
                        apply_net_fields(pb, db);
                    }
                } else {
                    apply_net_fields(p, found_dev);
                }

                /* Plugin identification and settings persistence */
                cJSON *j_config = cJSON_GetObjectItemCaseSensitive(p, "config");
                int config_given = 0;
                if (j_config) {
                    if (cJSON_IsObject(j_config)) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                        cJSON_AddItemToObject(found_dev, "config", cJSON_Duplicate(j_config, 1));
                        config_given = 1;
                    } else if (cJSON_IsString(j_config) && j_config->valuestring && j_config->valuestring[0]) {
                        cJSON *parsed_cfg = cJSON_Parse(j_config->valuestring);
                        if (parsed_cfg && cJSON_IsObject(parsed_cfg)) {
                            cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                            cJSON_AddItemToObject(found_dev, "config", parsed_cfg);
                            config_given = 1;
                        } else if (parsed_cfg) {
                            cJSON_Delete(parsed_cfg);
                        }
                    }
                }

                /* Combined device multi-plugin configs: "plugins": { "<id>": { ... } } */
                cJSON *j_plugins = now_combined ? cJSON_GetObjectItemCaseSensitive(p, "plugins") : NULL;
                if (now_combined && j_plugins) {
                    cJSON *parsed_plugins = (cJSON_IsString(j_plugins) && j_plugins->valuestring[0])
                        ? cJSON_Parse(j_plugins->valuestring) : NULL;
                    cJSON *plugins_obj = cJSON_IsObject(j_plugins) ? j_plugins : (cJSON_IsObject(parsed_plugins) ? parsed_plugins : NULL);
                    if (plugins_obj) {
                        cJSON *clean_plugins = cJSON_CreateObject();
                        const cJSON *pc = NULL;
                        cJSON_ArrayForEach(pc, plugins_obj) {
                            if (!pc->string || !net_safe_plugin_id(pc->string)) {
                                snprintf(bad_msg, sizeof(bad_msg), "Invalid plugin id");
                                break;
                            }
                            cJSON *dup_pc = cJSON_IsObject(pc) ? cJSON_Duplicate(pc, 1) : cJSON_CreateObject();
                            cJSON_AddItemToObject(clean_plugins, pc->string, dup_pc);
                        }
                        if (!bad_msg[0]) {
                            cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugins");
                            cJSON_AddItemToObject(found_dev, "plugins", clean_plugins);
                        } else {
                            cJSON_Delete(clean_plugins);
                        }
                    } else if (cJSON_IsNull(j_plugins)) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugins");
                    }
                    if (parsed_plugins) cJSON_Delete(parsed_plugins);
                }

                /* The plugin of the device: the "plugin" field or "plugin:<id>" type of this save,
                 * else the one stored. Never derived from the free-text type. A "plugin" field in
                 * the save decides alone: "" turns a plugin device back into an IR one. */
                char resolved_plug[64] = {0};
                int plug_given = cJSON_IsString(cJSON_GetObjectItemCaseSensitive(p, "plugin"));
                if (!plugin_mgr_device_plugin_id(p, resolved_plug, sizeof(resolved_plug)) && !plug_given) {
                    if (now_combined && cJSON_IsObject(j_plugins)) {
                        const cJSON *first_p = j_plugins->child;
                        if (first_p && first_p->string && net_safe_plugin_id(first_p->string)) {
                            net_copy_id(first_p->string, resolved_plug, sizeof(resolved_plug));
                        }
                    } else {
                        plugin_mgr_device_plugin_id(found_dev, resolved_plug, sizeof(resolved_plug));
                    }
                }
                if (now_combined && resolved_plug[0]) {
                    cJSON *dev_plugins = cJSON_GetObjectItemCaseSensitive(found_dev, "plugins");
                    if (!cJSON_IsObject(dev_plugins)) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugins");
                        dev_plugins = cJSON_AddObjectToObject(found_dev, "plugins");
                    }
                    if (!cJSON_GetObjectItemCaseSensitive(dev_plugins, resolved_plug) || (config_given && !j_plugins)) {
                        cJSON *cur_cfg = cJSON_GetObjectItemCaseSensitive(found_dev, "config");
                        cJSON_DeleteItemFromObjectCaseSensitive(dev_plugins, resolved_plug);
                        cJSON_AddItemToObject(dev_plugins, resolved_plug,
                                              cJSON_IsObject(cur_cfg) ? cJSON_Duplicate(cur_cfg, 1) : cJSON_CreateObject());
                    }
                }
                if (!resolved_plug[0]) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugin");
                    if (now_combined && cJSON_IsObject(j_plugins) && cJSON_GetArraySize(j_plugins) == 0) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                    }
                    const cJSON *st = cJSON_GetObjectItemCaseSensitive(found_dev, "type");
                    if (cJSON_IsString(st) && strncasecmp(st->valuestring, "plugin:", 7) == 0) {
                        cJSON_ReplaceItemInObjectCaseSensitive(found_dev, "type", cJSON_CreateString("IR"));
                    }
                }
                int is_dev_plugin = resolved_plug[0] != '\0' ||
                    (now_combined && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(found_dev, "plugins")) > 0);

                /* Flat keys: only for a plugin device, and only the keys its manifest declares
                 * in config_fields (the UIs send them inside "config") */
                cJSON *flat_def = is_dev_plugin ? plugin_mgr_get_device_definition(resolved_plug) : NULL;
                cJSON *flat_fields = flat_def ? cJSON_GetObjectItemCaseSensitive(flat_def, "config_fields") : NULL;
                cJSON *fld_decl = NULL;
                    if (cJSON_IsArray(flat_fields)) {
                    int flat_changed = 0;
                    cJSON_ArrayForEach(fld_decl, flat_fields) {
                        cJSON *k = cJSON_GetObjectItemCaseSensitive(fld_decl, "key");
                        if (!cJSON_IsString(k) || !k->valuestring[0]) continue;
                        cJSON *field_item = cJSON_GetObjectItemCaseSensitive(p, k->valuestring);
                        if (!field_item || device_key_reserved(k->valuestring)) continue;
                        cJSON *cur_cfg = cJSON_GetObjectItemCaseSensitive(found_dev, "config");
                        if (!cur_cfg || !cJSON_IsObject(cur_cfg)) {
                            cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                            cur_cfg = cJSON_CreateObject();
                            cJSON_AddItemToObject(found_dev, "config", cur_cfg);
                        }
                        cJSON_DeleteItemFromObjectCaseSensitive(cur_cfg, k->valuestring);
                        if (cJSON_IsNumber(field_item)) {
                            cJSON_AddNumberToObject(cur_cfg, k->valuestring, field_item->valuedouble);
                        } else if (cJSON_IsBool(field_item)) {
                            cJSON_AddBoolToObject(cur_cfg, k->valuestring, cJSON_IsTrue(field_item));
                        } else if (cJSON_IsString(field_item) && field_item->valuestring) {
                            cJSON_AddStringToObject(cur_cfg, k->valuestring, field_item->valuestring);
                        }
                        flat_changed = 1;
                    }
                    if (flat_changed && now_combined && resolved_plug[0] && !j_plugins) {
                        cJSON *dev_plugins = cJSON_GetObjectItemCaseSensitive(found_dev, "plugins");
                        cJSON *cur_cfg = cJSON_GetObjectItemCaseSensitive(found_dev, "config");
                        if (cJSON_IsObject(dev_plugins) && cJSON_IsObject(cur_cfg)) {
                            cJSON_DeleteItemFromObjectCaseSensitive(dev_plugins, resolved_plug);
                            cJSON_AddItemToObject(dev_plugins, resolved_plug, cJSON_Duplicate(cur_cfg, 1));
                        }
                    }
                }
                cJSON_Delete(flat_def);

                /* the names of the commands the device has now: a manifest range is filled in only
                 * for a command that is new (a range removed with null or [] stays removed) */
                cJSON *stored_cmds = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(found_dev, "commands"), 1);
                /* If commands are provided in payload (e.g. plugin default_commands or batch list) */
                cJSON *j_cmds = cJSON_GetObjectItemCaseSensitive(p, "commands");
                if (j_cmds) {
                    cJSON *arr = NULL;
                    if (cJSON_IsArray(j_cmds) && cJSON_GetArraySize(j_cmds) > 0) {
                        arr = cJSON_Duplicate(j_cmds, 1);
                    } else if (cJSON_IsString(j_cmds) && j_cmds->valuestring && j_cmds->valuestring[0]) {
                        cJSON *parsed = cJSON_Parse(j_cmds->valuestring);
                        if (parsed && cJSON_IsArray(parsed)) {
                            arr = parsed;
                        } else if (parsed) {
                            cJSON_Delete(parsed);
                        }
                    }
                    if (arr) {
                        /* refused below, before the device is stored */
                        if (!bad_msg[0]) cmd_scripts_check(arr, stored_cmds, bad_msg, sizeof(bad_msg));
                        if (!bad_msg[0]) {
                            const cJSON *ci_chk = NULL;
                            cJSON_ArrayForEach(ci_chk, arr) {
                                if (cJSON_IsObject(ci_chk) && !cmd_icon_request_ok(ci_chk)) {
                                    snprintf(bad_msg, sizeof(bad_msg), "icon must be a valid icon name (1-63 chars: letters, digits, _, -, .), or null / \"\" to remove it");
                                    break;
                                }
                            }
                        }
                        cmd_ids_keep_stored(found_dev, arr, stored_cmds);
                        cmd_ranges_keep_stored(arr, stored_cmds);
                        cmd_ir_alt_keep_stored(arr, stored_cmds);
                        cmd_icons_keep_stored(arr, stored_cmds);
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "commands");
                        cJSON_AddItemToObject(found_dev, "commands", arr);
                    }
                }

                /* Plugin devices do not use IR controlPort (a combined one may) */
                if (is_dev_plugin) {
                    if (!now_combined) cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "controlPort");

                    if (now_combined) {
                        cJSON *dev_plugins = cJSON_GetObjectItemCaseSensitive(found_dev, "plugins");
                        cJSON *pc = NULL;
                        cJSON_ArrayForEach(pc, (cJSON_IsObject(dev_plugins) ? dev_plugins : NULL)) {
                            if (!pc->string || !cJSON_IsObject(pc)) continue;
                            cJSON *dd = plugin_mgr_get_device_definition(pc->string);
                            if (dd) {
                                populate_plugin_cfg_defaults(pc, dd);
                                cJSON_Delete(dd);
                            }
                        }
                        if (resolved_plug[0]) {
                            cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugin");
                            cJSON_AddStringToObject(found_dev, "plugin", resolved_plug);
                            cJSON *pc_main = cJSON_GetObjectItemCaseSensitive(dev_plugins, resolved_plug);
                            if (cJSON_IsObject(pc_main) && (j_plugins || !cJSON_GetObjectItemCaseSensitive(found_dev, "config"))) {
                                cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                                cJSON_AddItemToObject(found_dev, "config", cJSON_Duplicate(pc_main, 1));
                            }
                        }
                        cJSON *cur_cmds = cJSON_GetObjectItemCaseSensitive(found_dev, "commands");
                        if (!cur_cmds || !cJSON_IsArray(cur_cmds) || cJSON_GetArraySize(cur_cmds) == 0) {
                            cJSON *new_cmds = cJSON_CreateArray();
                            cJSON_ArrayForEach(pc, (cJSON_IsObject(dev_plugins) ? dev_plugins : NULL)) {
                                if (!pc->string) continue;
                                cJSON *dd = plugin_mgr_get_device_definition(pc->string);
                                cJSON *def_cmds = dd ? cJSON_GetObjectItemCaseSensitive(dd, "default_commands") : NULL;
                                cJSON *cmd_it = NULL;
                                cJSON_ArrayForEach(cmd_it, (cJSON_IsArray(def_cmds) ? def_cmds : NULL)) {
                                    cJSON *clone = cJSON_Duplicate(cmd_it, 1);
                                    cJSON *raw = cJSON_GetObjectItemCaseSensitive(clone, "raw");
                                    cJSON *kc = cJSON_GetObjectItemCaseSensitive(clone, "keyCode");
                                    if (!raw && kc && cJSON_IsString(kc)) cJSON_AddStringToObject(clone, "raw", kc->valuestring);
                                    if (!cJSON_GetObjectItemCaseSensitive(clone, "transport"))
                                        cJSON_AddStringToObject(clone, "transport", "plugin");
                                    if (!cJSON_GetObjectItemCaseSensitive(clone, "plugin"))
                                        cJSON_AddStringToObject(clone, "plugin", pc->string);
                                    /* a sequence's steps are this plugin's commands, also when
                                     * another plugin of the device has one of that name */
                                    cJSON *mst = NULL;
                                    cJSON_ArrayForEach(mst, cJSON_GetObjectItemCaseSensitive(clone, "macroSteps")) {
                                        if (!cJSON_IsObject(mst) || !cJSON_GetObjectItemCaseSensitive(mst, "command")) continue;
                                        cJSON_DeleteItemFromObjectCaseSensitive(mst, "transport");
                                        cJSON_DeleteItemFromObjectCaseSensitive(mst, "plugin");
                                        cJSON_AddStringToObject(mst, "transport", "plugin");
                                        cJSON_AddStringToObject(mst, "plugin", pc->string);
                                    }
                                    cJSON_AddItemToArray(new_cmds, clone);
                                }
                                cJSON_Delete(dd);
                            }
                            if (cJSON_GetArraySize(new_cmds) > 0) {
                                cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "commands");
                                cJSON_AddItemToObject(found_dev, "commands", new_cmds);
                            } else {
                                cJSON_Delete(new_cmds);
                            }
                        } else {
                            cJSON *cmd_it = NULL;
                            cJSON_ArrayForEach(cmd_it, cur_cmds) {
                                cJSON *cn = cJSON_GetObjectItemCaseSensitive(cmd_it, "name");
                                if (!cJSON_IsString(cn)) continue;
                                if (device_command_transport(found_dev, cmd_it) != DEV_TR_PLUGIN) continue;
                                char cpid[64] = {0};
                                if (!device_command_plugin_id(found_dev, cmd_it, cpid, sizeof(cpid))) continue;
                                int known = 0;
                                const cJSON *sc = NULL;
                                cJSON_ArrayForEach(sc, (cJSON_IsArray(stored_cmds) ? stored_cmds : NULL)) {
                                    const cJSON *sn = cJSON_GetObjectItemCaseSensitive(sc, "name");
                                    if (cJSON_IsString(sn) && strcmp(sn->valuestring, cn->valuestring) == 0 &&
                                        device_command_transport(found_dev, sc) == DEV_TR_PLUGIN) {
                                        char spid[64] = {0};
                                        device_command_plugin_id(found_dev, sc, spid, sizeof(spid));
                                        if (strcmp(spid, cpid) == 0) { known = 1; break; }
                                    }
                                }
                                if (!known) {
                                    cJSON *dd = plugin_mgr_get_device_definition(cpid);
                                    cmd_range_fill_from_manifest(cmd_it, dd);
                                    cmd_ir_alt_fill_from_manifest(cmd_it, dd);
                                    cJSON_Delete(dd);
                                }
                            }
                        }
                    } else if (resolved_plug[0]) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "plugin");
                        cJSON_AddStringToObject(found_dev, "plugin", resolved_plug);

                        cJSON *dev_def = plugin_mgr_get_device_definition(resolved_plug);
                        if (dev_def) {
                            /* Auto-populate config fields defaults if not present */
                            cJSON *cur_cfg = cJSON_GetObjectItemCaseSensitive(found_dev, "config");
                            if (!cur_cfg || !cJSON_IsObject(cur_cfg)) {
                                cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "config");
                                cur_cfg = cJSON_CreateObject();
                                cJSON_AddItemToObject(found_dev, "config", cur_cfg);
                            }
                            populate_plugin_cfg_defaults(cur_cfg, dev_def);

                            /* Auto-populate default commands if empty */
                            cJSON *cur_cmds = cJSON_GetObjectItemCaseSensitive(found_dev, "commands");
                            if (!cur_cmds || !cJSON_IsArray(cur_cmds) || cJSON_GetArraySize(cur_cmds) == 0) {
                                cJSON *def_cmds = cJSON_GetObjectItemCaseSensitive(dev_def, "default_commands");
                                if (def_cmds && cJSON_IsArray(def_cmds) && cJSON_GetArraySize(def_cmds) > 0) {
                                    cJSON *cloned_cmds = cJSON_Duplicate(def_cmds, 1);
                                    cJSON *cmd_it = NULL;
                                    cJSON_ArrayForEach(cmd_it, cloned_cmds) {
                                        cJSON *raw = cJSON_GetObjectItemCaseSensitive(cmd_it, "raw");
                                        cJSON *kc = cJSON_GetObjectItemCaseSensitive(cmd_it, "keyCode");
                                        if (!raw && kc && cJSON_IsString(kc)) {
                                            cJSON_AddStringToObject(cmd_it, "raw", kc->valuestring);
                                        }
                                    }
                                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "commands");
                                    cJSON_AddItemToObject(found_dev, "commands", cloned_cmds);
                                }
                            } else {
                                cJSON *cmd_it = NULL;
                                cJSON_ArrayForEach(cmd_it, cur_cmds) {
                                    cJSON *cn = cJSON_GetObjectItemCaseSensitive(cmd_it, "name");
                                    if (!cJSON_IsString(cn)) continue;
                                    int known = 0;
                                    const cJSON *sc = NULL;
                                    cJSON_ArrayForEach(sc, (cJSON_IsArray(stored_cmds) ? stored_cmds : NULL)) {
                                        const cJSON *sn = cJSON_GetObjectItemCaseSensitive(sc, "name");
                                        if (cJSON_IsString(sn) && strcmp(sn->valuestring, cn->valuestring) == 0) { known = 1; break; }
                                    }
                                    if (!known) {
                                        cmd_range_fill_from_manifest(cmd_it, dev_def);
                                        cmd_ir_alt_fill_from_manifest(cmd_it, dev_def);
                                    }
                                }
                            }
                            cJSON_Delete(dev_def);
                        }
                    }
                }

                /* inputSwitching must be updated before inputs so entries without a command can validate against it */
                const cJSON *profile = cJSON_GetObjectItemCaseSensitive(p, "inputSwitching");
                if (profile && !cJSON_IsNull(profile) && !input_profile_valid(profile)) {
                    snprintf(bad_msg, sizeof(bad_msg), "Invalid inputSwitching mode, commands or delays");
                } else if (profile && !bad_msg[0]) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "inputSwitching");
                    if (!cJSON_IsNull(profile))
                        cJSON_AddItemToObject(found_dev, "inputSwitching", cJSON_Duplicate(profile, 1));
                }
                /* Inputs (3.2, design 5): a list in this save replaces the stored one, checked against
                 * the commands the device has after this save (400 naming the entry); null, "" or []
                 * removes it; left out, the stored list is kept and an entry follows its command
                 * when this save renamed it (by command id). An entry without a command requires
                 * inputSwitching on the device. */
                cJSON *in_list = NULL;
                int in_given = save_inputs_param(p, &in_list);
                if (!in_given && j_cmds) device_inputs_follow_renames(found_dev, stored_cmds);
                cJSON_Delete(stored_cmds);
                if (in_given < 0 && !bad_msg[0]) {
                    snprintf(bad_msg, sizeof(bad_msg), "inputs must be a list of {\"name\", \"command\"}, or null");
                } else if (in_given > 0 && !bad_msg[0]) {
                    cJSON *canon = NULL;
                    if (device_inputs_check(in_list, found_dev, &canon, bad_msg, sizeof(bad_msg)) == 0) {
                        cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "inputs");
                        if (canon && cJSON_GetArraySize(canon) > 0) cJSON_AddItemToObject(found_dev, "inputs", canon);
                        else cJSON_Delete(canon);
                    }
                } else if (!in_given && profile && cJSON_IsNull(profile) && !bad_msg[0]) {
                    const cJSON *cur_in = cJSON_GetObjectItemCaseSensitive(found_dev, "inputs");
                    if (cur_in) {
                        cJSON *canon = NULL;
                        device_inputs_check(cur_in, found_dev, &canon, bad_msg, sizeof(bad_msg));
                        cJSON_Delete(canon);
                    }
                }
                cJSON_Delete(in_list);
                /* a condition of an activity compares the device's input with a name of this list (4.6c) */
                if (in_given && dev_existed && !bad_msg[0]) {
                    cfg_snap_t *was_snap = NULL, *acts_snap = NULL;
                    const cJSON *was = NULL, *was_list = cJSON_GetObjectItemCaseSensitive(config_store_devices_acquire(&was_snap), "devices");
                    cJSON_ArrayForEach(was, was_list) if (names_device(cJSON_GetObjectItemCaseSensitive(was, "id"), dev_id)) break;
                    config_input_dropped(config_store_activities_acquire(&acts_snap), dev_id, was, found_dev, bad_msg, sizeof(bad_msg));
                    config_store_release(&acts_snap);
                    config_store_release(&was_snap);
                }
                /* Device state (13.1, 13.3): left out keeps the stored value; null, "" or
                 * "assumed" removes the source (assumed is the default), null removes the probe */
                const cJSON *j_ss = cJSON_GetObjectItemCaseSensitive(p, "stateSource");
                if (j_ss && !bad_msg[0]) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "stateSource");
                    if (cJSON_IsString(j_ss) && j_ss->valuestring[0] && strcmp(j_ss->valuestring, "assumed") != 0) {
                        cJSON_AddStringToObject(found_dev, "stateSource", j_ss->valuestring);
                    } else if (!cJSON_IsNull(j_ss) && !cJSON_IsString(j_ss)) {
                        snprintf(bad_msg, sizeof(bad_msg), "stateSource: must be text");
                    }
                }
                const cJSON *j_sp = cJSON_GetObjectItemCaseSensitive(p, "stateProbe");
                if (j_sp && !bad_msg[0]) {
                    cJSON_DeleteItemFromObjectCaseSensitive(found_dev, "stateProbe");
                    if (!cJSON_IsNull(j_sp)) cJSON_AddItemToObject(found_dev, "stateProbe", cJSON_Duplicate(j_sp, 1));
                }
                /* Linked devices (3.12): the whole list; the other devices' lists follow. Left out: kept */
                const cJSON *j_links = cJSON_GetObjectItemCaseSensitive(p, "linkedDevices");
                if (j_links && !bad_msg[0]) device_links_set(devs, found_dev, j_links, bad_msg, sizeof(bad_msg));
                /* checked on the device as it will be saved (after the merge) when this save names
                 * stateSource or stateProbe, or when the stored settings were usable and this save
                 * makes them unusable (it removes the bdaddr or the netHost the source needs) (13.1).
                 * A device whose settings stopped being usable outside a save (a bt-forget-host
                 * removed its bdaddr) can still be saved: the loader runs it as assumed. */
                if (!bad_msg[0] && (j_ss || j_sp || ds_ok_before)) {
                    char st_err[160];
                    if (device_state_check_save(found_dev, devs, st_err, sizeof(st_err)) != 0)
                        snprintf(bad_msg, sizeof(bad_msg), "%s", st_err);
                }
                /* "http": null or "tcp": null removes a combined device's kept connection (with its
                 * user and password) once no transport lists it and no command names it; while one
                 * still does, the save is refused (the commands would have nowhere to go) */
                for (int bi = 0; device_is_combined(found_dev) && bi < 2 && !bad_msg[0]; bi++) {
                    const char *bk = bi ? "tcp" : "http";
                    if (!cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(p, bk))) continue;
                    int bit = bi ? DEV_TR_TCP : DEV_TR_HTTP;
                    int used = device_transports(found_dev, NULL) & bit;
                    const cJSON *uc = NULL;
                    cJSON_ArrayForEach(uc, cJSON_GetObjectItemCaseSensitive(found_dev, "commands")) {
                        const cJSON *ut = cJSON_GetObjectItemCaseSensitive(uc, "transport");
                        if (cJSON_IsString(ut) && device_transport_bit(ut->valuestring) == bit) used = 1;
                    }
                    if (used) snprintf(bad_msg, sizeof(bad_msg), "The %s connection is still listed or used by a command", bk);
                    else cJSON_DeleteItemFromObjectCaseSensitive(found_dev, bk);
                }
                /* A combined device keeps each command name once per (transport, plugin) slot
                 * (case ignored, names as stored): checked on the device as it will be saved, after
                 * the merge with the stored one, whenever this save sets its commands or makes it
                 * combined. A save of other fields still works on a device that holds such a pair
                 * from before. */
                char dup_name[128];
                if (bad_msg[0]) {
                    /* refused above: nothing saved */
                } else if (device_is_combined(found_dev) && (j_cmds || !was_combined) &&
                           device_commands_duplicate(found_dev, dup_name, sizeof(dup_name))) {
                    snprintf(bad_msg, sizeof(bad_msg), "Two commands are named \"%s\": a name must be unique per transport and plugin", dup_name);
                } else if (device_is_combined(found_dev) &&
                           ha_combined_check(root, found_dev, ha_old_dev, bad_msg, sizeof(bad_msg)) != 0) {
                    /* an "ha" command that points nowhere, or "ha" first (API.md 12.3) */
                } else if ((save_failed = config_store_save_devices(root)) == 0) {
                    root = NULL;
                    success = 1;
                }
            }
        device_save_done:
            cJSON_Delete(root); /* NULL once the store took it */
            cJSON_Delete(ha_old_dev);
            /* a Home Assistant device or command nothing names any more goes with this save */
            if (success) ha_bridge_prune_after_save();
            config_store_unlock();
            ha_bridge_drop_pages();
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (success && dev_id_out[0]) {
            cJSON_AddStringToObject(resp, "deviceId", dev_id_out);
            cJSON_AddStringToObject(resp, "id", dev_id_out);
        }
        if (success && bt_repair) cJSON_AddBoolToObject(resp, "repair", 1);
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "devices"));
        else if (bad_msg[0]) cJSON_AddStringToObject(resp, "error", bad_msg);
        send_cjson_resp(client_fd, success ? 200 : (save_failed ? config_store_save_http_code(save_failed) : 400), resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST /api/devices-reorder: put the devices array in the order given, admin only
     * (not in the user role's list, http_auth.c). The order is the array position: the remotes
     * are pushed the devices in array order, with no sorting. */
    if (strcmp(clean_path, "/api/devices-reorder") == 0 && strcmp(method, "POST") == 0) {
        int success = 0;
        int save_failed = 0; /* valid request, devices.json could not be written: 500, not 400 */
        char bad_msg[256] = "";
        cJSON *p = parse_request_params(body);
        cJSON *order = p ? cJSON_GetObjectItemCaseSensitive(p, "order") : NULL;
        int want_count = 0;
        char (*want)[64] = NULL; /* the ids of "order", as text, in the given order */
        if (!cJSON_IsArray(order)) {
            snprintf(bad_msg, sizeof(bad_msg), "order is required and must be an array of device ids");
        } else if ((want_count = cJSON_GetArraySize(order)) <= 0) {
            snprintf(bad_msg, sizeof(bad_msg), "order must not be empty");
        } else {
            want = calloc((size_t)want_count, sizeof(*want));
            if (!want) {
                cJSON_Delete(p);
                send_json_error(client_fd, 500, "Out of memory");
                close(client_fd);
                return 1;
            }
            for (int i = 0; i < want_count && !bad_msg[0]; i++) {
                if (!device_id_text(cJSON_GetArrayItem(order, i), want[i], sizeof(want[i]))) {
                    snprintf(bad_msg, sizeof(bad_msg), "each entry in order must be a device id");
                    break;
                }
                for (int j = 0; j < i; j++) {
                    if (strcmp(want[i], want[j]) == 0) {
                        snprintf(bad_msg, sizeof(bad_msg), "order contains a duplicate device id");
                        break;
                    }
                }
            }
        }
        if (!bad_msg[0]) {
            /* held until the new list is saved: another save cannot slip in between. Refused at
             * once while a Home Assistant catalog is applied (API.md 12.1) */
            if (config_store_lock_for_write() != 0) {
                free(want);
                cJSON_Delete(p);
                send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                close(client_fd);
                return 1;
            }
            cJSON *root = config_store_devices_copy(); /* NULL only when out of memory: nothing saved */
            cJSON *devs = root ? cJSON_GetObjectItemCaseSensitive(root, "devices") : NULL;
            if (!root) {
                save_failed = -1;
            } else if (!cJSON_IsArray(devs) || cJSON_GetArraySize(devs) != want_count) {
                snprintf(bad_msg, sizeof(bad_msg),
                         "order must list every device exactly once: the device list has changed, reload and try again");
            } else {
                /* Detach each device in the wanted order, leaving the copy behind when an id is
                 * not there (nothing is saved then). The check above keeps the counts equal, so
                 * an empty remainder also proves every stored device was listed. */
                cJSON *new_devs = cJSON_CreateArray();
                if (!new_devs) {
                    save_failed = -1;
                } else {
                    int found_all = 1;
                    for (int i = 0; i < want_count && found_all; i++) {
                        int idx = -1;
                        for (int j = 0; j < cJSON_GetArraySize(devs); j++) {
                            char cur_id[64] = {0};
                            if (device_id_text(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(devs, j), "id"),
                                               cur_id, sizeof(cur_id)) && strcmp(cur_id, want[i]) == 0) {
                                idx = j;
                                break;
                            }
                        }
                        if (idx < 0) found_all = 0;
                        else cJSON_AddItemToArray(new_devs, cJSON_DetachItemFromArray(devs, idx));
                    }
                    if (!found_all || cJSON_GetArraySize(devs) != 0) {
                        snprintf(bad_msg, sizeof(bad_msg),
                                 "order must list every device exactly once: the device list has changed, reload and try again");
                        cJSON_Delete(new_devs);
                    } else {
                        cJSON_DeleteItemFromObjectCaseSensitive(root, "devices");
                        cJSON_AddItemToObject(root, "devices", new_devs);
                        if ((save_failed = config_store_save_devices(root)) == 0) {
                            root = NULL;
                            success = 1;
                        }
                    }
                }
            }
            cJSON_Delete(root); /* NULL once the store took it */
            config_store_unlock();
        }
        free(want);
        cJSON_Delete(p);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_failed) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_failed, "devices"));
        else if (bad_msg[0]) cJSON_AddStringToObject(resp, "error", bad_msg);
        send_cjson_resp(client_fd, success ? 200 : (save_failed ? config_store_save_http_code(save_failed) : 400), resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* Route: POST/DELETE /ir/delete-device or /api/device-delete */
    if ((strcmp(clean_path, "/ir/delete-device") == 0 || strcmp(clean_path, "/api/device-delete") == 0) &&
        (strcmp(method, "POST") == 0 || strcmp(method, "DELETE") == 0)) {
        cJSON *p = parse_request_params(body);
        if (!p && query) {
            p = parse_request_params(query);
        }
        int success = 0;
        int save_rc = 0; /* devices.json could not be written (config_store_save_devices) */
        int ha_changed = 0; /* a Home Assistant device went: the ha_bridge event (12.6) */
        if (p) {
            cJSON *j_dev = cJSON_GetObjectItemCaseSensitive(p, "deviceId");
            if (!j_dev) j_dev = cJSON_GetObjectItemCaseSensitive(p, "id");
            const char *dev_id = j_dev ? (cJSON_IsString(j_dev) ? j_dev->valuestring : "") : "";
            char dev_buf[64] = {0};
            if (!dev_id[0] && j_dev && cJSON_IsNumber(j_dev)) {
                snprintf(dev_buf, sizeof(dev_buf), "%ld", (long)j_dev->valuedouble);
                dev_id = dev_buf;
            }
            if (!dev_id[0] && query) {
                http_query_param(query, "id", dev_buf, sizeof(dev_buf));
                dev_id = dev_buf;
            }
            if (dev_id[0]) {
                cJSON *users = device_map_users(dev_id); /* the maps are not under the lock */
                if (config_store_lock_for_write() != 0) {
                    /* a Home Assistant catalog is being applied (API.md 12.1) */
                    cJSON_Delete(users);
                    cJSON_Delete(p);
                    send_json_error(client_fd, 409, CATALOG_APPLYING_MSG);
                    close(client_fd);
                    return 1;
                }
                {
                    /* an exported Home Assistant device goes only by leaving the export (12.3) */
                    cfg_snap_t *hsnap = NULL;
                    const cJSON *hroot = config_store_devices_acquire(&hsnap);
                    const cJSON *hdev = ha_find_device((cJSON *)hroot, dev_id);
                    int exported = hdev && ha_is_exported(hdev);
                    config_store_release(&hsnap);
                    if (exported) {
                        config_store_unlock();
                        cJSON_Delete(users);
                        cJSON_Delete(p);
                        send_json_error(client_fd, 409, "exported by Home Assistant: remove it from the export there, or forget the instance, 12.6");
                        close(client_fd);
                        return 1;
                    }
                }
                /* Refused while activities, other devices or remote key maps still use the device
                 * (as agreed in #220): the reply lists them so they can be changed first */
                int exists = device_config_users(dev_id, users);
                if (exists && cJSON_GetArraySize(users) > 0) {
                    config_store_unlock();
                    cJSON *err = cJSON_CreateObject();
                    cJSON_AddBoolToObject(err, "ok", 0);
                    cJSON_AddStringToObject(err, "error", "Device is in use: remove it from these activities, devices and remote keys first");
                    cJSON_AddStringToObject(err, "deviceId", dev_id);
                    cJSON_AddItemToObject(err, "users", users);
                    cJSON_Delete(p);
                    send_cjson_resp(client_fd, 409, err);
                    cJSON_Delete(err);
                    close(client_fd);
                    return 1;
                }
                cJSON_Delete(users);

                cJSON *root = config_store_devices_copy();
                if (root) {
                    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
                    if (devs && cJSON_IsArray(devs)) {
                        int d_count = cJSON_GetArraySize(devs);
                        for (int di = 0; di < d_count; di++) {
                            cJSON *dev_item = cJSON_GetArrayItem(devs, di);
                            cJSON *jid = cJSON_GetObjectItemCaseSensitive(dev_item, "id");
                            char d_id_str[64] = {0};
                            if (jid && cJSON_IsNumber(jid)) snprintf(d_id_str, sizeof(d_id_str), "%ld", (long)jid->valuedouble);
                            else if (jid && cJSON_IsString(jid)) strncpy(d_id_str, jid->valuestring, sizeof(d_id_str) - 1);
                            if (strcmp(d_id_str, dev_id) == 0) {
                                int was_ha = device_is_home_assistant(dev_item);
                                /* a plain device of that type (a downgrade left it, 12.3) had its
                                 * id named a Home Assistant device too: retired as well. Retired
                                 * first: ha_bridge.json is written before devices.json. When the
                                 * save below then fails, the id stays retired while the device
                                 * stays: harmless, the id is only retired early (no undo here). */
                                if (device_is_ha_typed(dev_item) && ha_bridge_retire_id(dev_id) != 0) {
                                    save_rc = -1;
                                    break;
                                }
                                cJSON_DeleteItemFromArray(devs, di);
                                device_links_drop(devs, dev_id); /* its links go with it (3.12) */
                                save_rc = was_ha ? config_store_save_devices_ha(root) : config_store_save_devices(root);
                                if (save_rc == 0) {
                                    root = NULL;
                                    success = 1;
                                    ha_changed = was_ha;
                                }
                                break;
                            }
                        }
                    }
                    cJSON_Delete(root); /* NULL once the store took it */
                }
                config_store_unlock();
                /* its own page in the remote maps: a new device given the same id would inherit it */
                if (success) {
                    hw_macro_cancel_device(dev_id);
                    bt_script_cancel(dev_id);
                    remote_maps_drop_section("devices", dev_id);
                }
                /* a Home Assistant device or command only this device (or its map page) named goes
                 * with it (12.3); while a catalog is applied, that catalog removes it */
                if (success && config_store_lock_for_write() == 0) {
                    if (ha_bridge_prune_after_save() > 0) ha_changed = 0; /* the prune sent the event */
                    config_store_unlock();
                    ha_bridge_drop_pages();
                }
                if (ha_changed) ha_bridge_changed(); /* devices and notExported (12.6) */
            }
            cJSON_Delete(p);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", success);
        if (save_rc) cJSON_AddStringToObject(resp, "error", config_store_save_error(save_rc, "devices"));
        send_cjson_resp(client_fd, save_rc ? config_store_save_http_code(save_rc) : 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    return 0;
}
