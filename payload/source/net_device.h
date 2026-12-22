#ifndef NET_DEVICE_H
#define NET_DEVICE_H

/* HTTP(S) and TCP devices: a command is a request to netHost:netPort (TLS optional).
 * Stored fields (config_sanitize.c keeps only valid ones):
 *   device:  type "HTTP" | "TCP", netHost, netPort, netTls, netTlsVerify ("verify" | "pin" |
 *            "insecure"), netTimeoutMs; HTTP also httpHeaders [{name, value}], httpAuthType
 *            ("none" | "basic" | "bearer"), httpUser, httpPassword, httpToken; TCP also
 *            tcpCloseDelayMs (1 to NET_CLOSE_DELAY_MAX_MS, absent = 0: plain TCP only, see below)
 *   command: keyCode "HTTP:<name>" with httpMethod, httpPath, httpBody, httpContentType and
 *            optional httpHeaders of its own (sent before the device's), or
 *            keyCode "TCP:<name>" with tcpPayload, tcpFormat ("text" | "hex")
 * httpPassword and httpToken never leave the Hub: GET /api/devices and /api/inventory send
 * them as "" with hasHttpPassword / hasHttpToken (config_mask_device_secrets). */

#include <string.h>
#include <strings.h>
#include "cJSON.h"

enum { NET_KIND_NONE = 0, NET_KIND_HTTP = 1, NET_KIND_TCP = 2 };

#define NET_MAX_HEADERS 8
#define NET_TIMEOUT_DEFAULT_MS 3000
#define NET_TIMEOUT_MAX_MS 15000
#define NET_TIMEOUT_MIN_MS 500
/* tcpCloseDelayMs: after a plain TCP command is written, the connection stays open this long, or
 * until the device answers, before it is closed. Some receivers drop a command when the close
 * comes right after it (harmony-ng#884). The one send worker waits that long, so every HTTP and
 * TCP device behind it does too: at most 1 s keeps that well under NET_QUEUE_MAX_AGE_MS. */
#define NET_CLOSE_DELAY_MAX_MS 1000
#define NET_BODY_MAX 2048
#define NET_PINS_FILE_NAME "tls_pins.json"

/* NET_KIND_* from the device's type (only the exact names, any case) */
static inline int net_device_kind(const cJSON *dev)
{
    const cJSON *jt = dev ? cJSON_GetObjectItemCaseSensitive(dev, "type") : NULL;
    const char *t = cJSON_IsString(jt) && jt->valuestring ? jt->valuestring : "";
    if (strcasecmp(t, "HTTP") == 0 || strcasecmp(t, "HTTPS") == 0) return NET_KIND_HTTP;
    if (strcasecmp(t, "TCP") == 0) return NET_KIND_TCP;
    return NET_KIND_NONE;
}

/* Combined devices: type "Combined", "transports" lists the ones in use, every command names
 * its own in "transport". IR, BT, MQTT and plugin settings are the usual flat device fields;
 * the HTTP and TCP connections sit in the objects "http" and "tcp", with the same keys as an
 * HTTP or TCP device (netHost, netPort, ...). */
enum {
    DEV_TR_IR = 1, DEV_TR_BT = 2, DEV_TR_HTTP = 4, DEV_TR_TCP = 8, DEV_TR_MQTT = 16, DEV_TR_PLUGIN = 32,
    DEV_TR_HA = 64, /* a Combined device's commands sent through a HomeAssistant device (12.3) */
    DEV_TR_MACRO = 128 /* a virtual command-level macro combining commands of the same device */
};

static inline int device_command_is_macro(const cJSON *cmd)
{
    if (!cmd) return 0;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(cmd, "transport");
    if (cJSON_IsString(jt) && jt->valuestring && strcasecmp(jt->valuestring, "macro") == 0) return 1;
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(cmd, "macroSteps");
    return cJSON_IsArray(ms) != 0;
}

static inline int device_is_combined(const cJSON *dev)
{
    const cJSON *jt = dev ? cJSON_GetObjectItemCaseSensitive(dev, "type") : NULL;
    return cJSON_IsString(jt) && jt->valuestring && strcasecmp(jt->valuestring, "Combined") == 0;
}

/* type "HomeAssistant" (any case), with or without ha.key */
static inline int device_is_ha_typed(const cJSON *dev)
{
    const cJSON *jt = dev ? cJSON_GetObjectItemCaseSensitive(dev, "type") : NULL;
    return cJSON_IsString(jt) && jt->valuestring && strcasecmp(jt->valuestring, "HomeAssistant") == 0;
}

/* A device the Home Assistant catalog made: type "HomeAssistant" with a string ha.key (12.3;
 * ha_catalog.c ha_is_device has the same rule). Without ha.key (a downgrade dropped it) the
 * device is a plain one: 3.x applies to it, the remotes and port 8088 list it. */
static inline int device_is_home_assistant(const cJSON *dev)
{
    const cJSON *ha = dev ? cJSON_GetObjectItemCaseSensitive(dev, "ha") : NULL;
    return device_is_ha_typed(dev) && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(ha, "key"));
}

/* DEV_TR_* of a name ("ir", "bt", "http", "tcp", "mqtt", "plugin", "ha"), 0 for anything else */
static inline int device_transport_bit(const char *n)
{
    static const char *const names[] = { "ir", "bt", "http", "tcp", "mqtt", "plugin", "ha" };
    for (int i = 0; n && i < 7; i++) {
        if (strcasecmp(n, names[i]) == 0) return 1 << i;
    }
    return 0;
}

static inline const char *device_transport_name(int bit)
{
    static const char *const names[] = { "ir", "bt", "http", "tcp", "mqtt", "plugin", "ha", "macro" };
    for (int i = 0; i < 8; i++) {
        if (bit == 1 << i) return names[i];
    }
    return "";
}

static inline int device_command_transport_bit(const char *n)
{
    if (n && strcasecmp(n, "macro") == 0) return DEV_TR_MACRO;
    return device_transport_bit(n);
}

/* The DEV_TR_* bits a combined device lists; *first gets the first one (the default) */
static inline int device_transports(const cJSON *dev, int *first)
{
    int mask = 0;
    if (first) *first = 0;
    const cJSON *arr = dev ? cJSON_GetObjectItemCaseSensitive(dev, "transports") : NULL;
    const cJSON *t = NULL;
    cJSON_ArrayForEach(t, arr) {
        int b = cJSON_IsString(t) ? device_transport_bit(t->valuestring) : 0;
        if (b && first && !*first) *first = b;
        mask |= b;
    }
    return mask;
}

/* The DEV_TR_* bit a command of a combined device is sent with: its own "transport" when the
 * device lists it; 0 when it names one the device no longer lists (the command is kept, but
 * not sent, until that transport is ticked again); without one the device's first transport
 * (0: the device lists none). A macro command returns DEV_TR_MACRO on any device. */
static inline int device_command_transport(const cJSON *dev, const cJSON *cmd)
{
    if (device_command_is_macro(cmd)) return DEV_TR_MACRO;
    int first = 0;
    int mask = device_transports(dev, &first);
    const cJSON *jt = cmd ? cJSON_GetObjectItemCaseSensitive(cmd, "transport") : NULL;
    int b = cJSON_IsString(jt) ? device_transport_bit(jt->valuestring) : 0;
    if (b) return (b & mask) ? b : 0;
    return first;
}

/* The object holding the connection fields for an HTTP or TCP send: an HTTP or TCP device
 * itself, or the "http" / "tcp" object of a combined device. want: NET_KIND_* for a combined
 * device (0: the command's transport decides). *kind gets the NET_KIND_*; NULL: none. */
static inline const cJSON *net_device_conn(const cJSON *dev, const cJSON *cmd, int want, int *kind)
{
    int k = net_device_kind(dev);
    *kind = k;
    if (k) return dev;
    if (!device_is_combined(dev)) return NULL;
    if (!want) {
        int tr = device_command_transport(dev, cmd);
        want = tr == DEV_TR_HTTP ? NET_KIND_HTTP : tr == DEV_TR_TCP ? NET_KIND_TCP : 0;
    }
    int mask = device_transports(dev, NULL);
    if (!((want == NET_KIND_HTTP && (mask & DEV_TR_HTTP)) || (want == NET_KIND_TCP && (mask & DEV_TR_TCP))))
        return NULL;
    const cJSON *conn = cJSON_GetObjectItemCaseSensitive(dev, want == NET_KIND_HTTP ? "http" : "tcp");
    if (!cJSON_IsObject(conn)) return NULL;
    *kind = want;
    return conn;
}

static inline int net_safe_plugin_id(const char *id)
{
    if (!id || !id[0]) return 0;
    for (const char *p = id; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) {
            return 0;
        }
    }
    return 1;
}

static inline void net_copy_id(const char *id, char *out, size_t out_sz)
{
    if (!out || !out_sz) return;
    size_t n = strlen(id);
    if (n >= out_sz) n = out_sz - 1;
    memcpy(out, id, n);
    out[n] = '\0';
}

/* Parse "PLUGIN:<plugin_id>[:<cmd>]" (case-insensitive prefix); returns 1 if valid safe id */
static inline int net_parse_plugin_keycode(const char *s, char *out_id, size_t out_sz)
{
    if (!s || strncasecmp(s, "PLUGIN:", 7) != 0) return 0;
    const char *p = s + 7;
    const char *colon = strchr(p, ':');
    size_t len = colon ? (size_t)(colon - p) : strlen(p);
    if (len == 0 || len >= 64) return 0;
    char buf[64];
    memcpy(buf, p, len);
    buf[len] = '\0';
    if (!net_safe_plugin_id(buf)) return 0;
    net_copy_id(buf, out_id, out_sz);
    return 1;
}

/* Resolve the plugin id a command targets on a device: cmd["plugin"], else "PLUGIN:<id>:" in
 * keyCode/raw, else dev["plugin"] / "plugin:<id>" type, else first entry in dev["plugins"]. */
static inline int device_command_plugin_id(const cJSON *dev, const cJSON *cmd, char *out_id, size_t out_sz)
{
    if (out_id && out_sz) out_id[0] = '\0';
    if (cmd) {
        const cJSON *cp = cJSON_GetObjectItemCaseSensitive(cmd, "plugin");
        if (cJSON_IsString(cp) && net_safe_plugin_id(cp->valuestring)) {
            net_copy_id(cp->valuestring, out_id, out_sz);
            return 1;
        }
        const cJSON *kc = cJSON_GetObjectItemCaseSensitive(cmd, "keyCode");
        if (cJSON_IsString(kc) && net_parse_plugin_keycode(kc->valuestring, out_id, out_sz)) return 1;
        const cJSON *rw = cJSON_GetObjectItemCaseSensitive(cmd, "raw");
        if (cJSON_IsString(rw) && net_parse_plugin_keycode(rw->valuestring, out_id, out_sz)) return 1;
    }
    if (dev) {
        const cJSON *dp = cJSON_GetObjectItemCaseSensitive(dev, "plugin");
        if (cJSON_IsString(dp) && dp->valuestring[0]) {
            const char *id = dp->valuestring;
            if (strncasecmp(id, "plugin:", 7) == 0) id += 7;
            if (net_safe_plugin_id(id)) {
                net_copy_id(id, out_id, out_sz);
                return 1;
            }
        }
        const cJSON *dt = cJSON_GetObjectItemCaseSensitive(dev, "type");
        if (cJSON_IsString(dt) && strncasecmp(dt->valuestring, "plugin:", 7) == 0) {
            const char *id = dt->valuestring + 7;
            if (net_safe_plugin_id(id)) {
                net_copy_id(id, out_id, out_sz);
                return 1;
            }
        }
        const cJSON *dplugins = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
        if (cJSON_IsObject(dplugins)) {
            const cJSON *child = NULL;
            cJSON_ArrayForEach(child, dplugins) {
                if (child->string && net_safe_plugin_id(child->string)) {
                    net_copy_id(child->string, out_id, out_sz);
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Return the config object for plugin_id on dev: dev["plugins"][plugin_id] if present,
 * else dev["config"] when plugin_id is empty or matches dev["plugin"]. */
static inline cJSON *device_plugin_config(const cJSON *dev, const char *plugin_id)
{
    if (!dev) return NULL;
    if (plugin_id && plugin_id[0]) {
        const cJSON *dplugins = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
        if (cJSON_IsObject(dplugins)) {
            cJSON *pc = cJSON_GetObjectItemCaseSensitive(dplugins, plugin_id);
            if (cJSON_IsObject(pc)) return pc;
        }
        const cJSON *dp = cJSON_GetObjectItemCaseSensitive(dev, "plugin");
        const cJSON *dt = cJSON_GetObjectItemCaseSensitive(dev, "type");
        const char *id = NULL;
        if (cJSON_IsString(dp) && dp->valuestring[0]) {
            id = dp->valuestring;
            if (strncasecmp(id, "plugin:", 7) == 0) id += 7;
        } else if (cJSON_IsString(dt) && strncasecmp(dt->valuestring, "plugin:", 7) == 0) {
            id = dt->valuestring + 7;
        }
        if (!id || strcmp(id, plugin_id) != 0) return NULL;
    }
    cJSON *cfg = cJSON_GetObjectItemCaseSensitive(dev, "config");
    return cJSON_IsObject(cfg) ? cfg : NULL;
}

/* Return 1 if dev references plugin_id via "plugins", "plugin", or "type": "plugin:<id>". */
static inline int device_has_plugin_id(const cJSON *dev, const char *plugin_id)
{
    if (!dev || !plugin_id || !plugin_id[0]) return 0;
    const cJSON *dplugins = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
    if (cJSON_IsObject(dplugins) && cJSON_GetObjectItemCaseSensitive(dplugins, plugin_id)) return 1;
    const cJSON *dp = cJSON_GetObjectItemCaseSensitive(dev, "plugin");
    if (cJSON_IsString(dp)) {
        const char *id = dp->valuestring;
        if (strncasecmp(id, "plugin:", 7) == 0) id += 7;
        if (strcmp(id, plugin_id) == 0) return 1;
    }
    const cJSON *dt = cJSON_GetObjectItemCaseSensitive(dev, "type");
    if (cJSON_IsString(dt) && strncasecmp(dt->valuestring, "plugin:", 7) == 0 &&
        strcmp(dt->valuestring + 7, plugin_id) == 0) return 1;
    return 0;
}

#endif
