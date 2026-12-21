#ifndef HNG_REMOTE_INPUT_H
#define HNG_REMOTE_INPUT_H

/* The plugin manager publishes a bounded, prevalidated report decoder in tmpfs.
 * Both processes run on the same Hub. No Bluetooth handles, pairing credentials,
 * executable code, device commands or activity bindings cross this interface. */
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"

#ifndef HARMONY_PLUGINS_RUN_DIR
#define HARMONY_PLUGINS_RUN_DIR "/tmp/plugins"
#endif
/* The Hub has one Classic BD channel. Any installed remote plugin whose transport is
 * "bluetooth-bd-v1" can publish its decoder there, one at a time. The firmware ships none:
 * ps3-bd-remote comes from the plugin catalog like every other plugin. */
#define BD_TRANSPORT "bluetooth-bd-v1"
#define BD_INPUT_PATH HARMONY_PLUGINS_RUN_DIR "/bd-remote.input"
/* The id of the plugin whose decoder BD_INPUT_PATH holds */
#define BD_OWNER_PATH HARMONY_PLUGINS_RUN_DIR "/bd-remote.owner"
#define INPUT_MAX_KEYS 64
typedef struct {
    uint8_t id, length, key_offset, state_offset, down, no_key;
    struct { uint8_t code; char name[24]; } keys[INPUT_MAX_KEYS];
} remote_input_t;

static inline int input_byte(const cJSON *o, const char *field, uint8_t *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, field);
    if (!cJSON_IsNumber(v) || v->valueint < 0 || v->valueint > 255 ||
        v->valuedouble != v->valueint) return 0;
    *out = (uint8_t)v->valueint;
    return 1;
}

static inline int input_string_is(const cJSON *o, const char *field, const char *want) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, field);
    return cJSON_IsString(v) && strcmp(v->valuestring, want) == 0;
}

/* The only supported transport today is the existing Classic BD channel.
 * A manifest cannot claim a different channel, participant or pairing method. */
static inline int remote_input_is_bd(const cJSON *m) {
    return input_string_is(m, "kind", "remote") &&
           input_string_is(cJSON_GetObjectItemCaseSensitive(m, "remote_definition"), "transport", BD_TRANSPORT);
}

/* An output plugin: data only, a device whose commands the Hub sends on a transport it implements
 * itself. bluetooth-bd-v1: the Hub as Sony's BD Remote Control toward a paired PlayStation 3
 * (hub_btstack bt_ps3.c, pairing profile "ps3"), each command a key code "PS3:<2 hex digits>" in
 * the same code space as the BD remote input plugins. */
#define BD_OUTPUT_PREFIX "PS3:"
static inline int output_keycode_ok(const char *k) {
    const char *hex = "0123456789abcdefABCDEF";
    return k && strncasecmp(k, BD_OUTPUT_PREFIX, 4) == 0 && strlen(k) == 6 &&
           strchr(hex, k[4]) && strchr(hex, k[5]);
}

/* 1: a valid bluetooth-bd-v1 output manifest. why gets the reason otherwise. */
static inline int output_definition_ok(const cJSON *m, const char **why) {
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(m, "output_definition");
    const cJSON *dd = cJSON_GetObjectItemCaseSensitive(m, "device_definition");
    const cJSON *dc = cJSON_GetObjectItemCaseSensitive(dd, "default_commands");
    *why = "Output plugins send on a transport the Hub implements: bluetooth-bd-v1 only";
    if (!cJSON_IsObject(o) || !input_string_is(o, "transport", BD_TRANSPORT)) return 0;
    *why = "Output plugins are data only: no entrypoint, files, needs or remote_definition";
    if (cJSON_GetObjectItemCaseSensitive(m, "entrypoint") || cJSON_GetObjectItemCaseSensitive(m, "files") ||
        cJSON_GetObjectItemCaseSensitive(m, "dev_files") || cJSON_GetObjectItemCaseSensitive(m, "needs") ||
        cJSON_GetObjectItemCaseSensitive(m, "requires_libs") ||
        cJSON_GetObjectItemCaseSensitive(m, "remote_definition") || input_string_is(m, "kind", "remote"))
        return 0;
    *why = "An output plugin's commands are its transport's key codes (PS3:<hex>)";
    if (!cJSON_IsObject(dd) || !cJSON_IsArray(dc) || !cJSON_GetArraySize(dc) ||
        cJSON_GetObjectItemCaseSensitive(dd, "optional_commands")) return 0;
    const cJSON *c;
    cJSON_ArrayForEach(c, dc) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(c, "name");
        if (!cJSON_IsString(n) || !n->valuestring[0] ||
            !output_keycode_ok(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "keyCode"))))
            return 0;
    }
    return 1;
}

static inline int remote_input_parse(const cJSON *m, remote_input_t *p) {
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(m, "remote_definition");
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(d, "report");
    const cJSON *buttons = cJSON_GetObjectItemCaseSensitive(d, "buttons");
    memset(p, 0, sizeof(*p));
    if (!remote_input_is_bd(m) || !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(m, "id")) ||
        cJSON_GetObjectItemCaseSensitive(m, "entrypoint") ||
        cJSON_GetObjectItemCaseSensitive(m, "device_definition") ||
        cJSON_GetObjectItemCaseSensitive(m, "needs") ||
        cJSON_GetObjectItemCaseSensitive(m, "files") ||
        cJSON_GetObjectItemCaseSensitive(m, "dev_files") ||
        !cJSON_IsObject(r) || !cJSON_IsObject(buttons) ||
        !input_byte(r, "id", &p->id) || !input_byte(r, "length", &p->length) ||
        !input_byte(r, "key_offset", &p->key_offset) || !input_byte(r, "state_offset", &p->state_offset) ||
        !input_byte(r, "down", &p->down) || !input_byte(r, "no_key", &p->no_key) ||
        p->length > 64 || p->key_offset < 2 || p->key_offset >= p->length ||
        p->state_offset < 2 || p->state_offset >= p->length || p->key_offset == p->state_offset)
        return 0;
    const cJSON *k;
    const char *digits = "0123456789abcdef";
    int n = 0;
    cJSON_ArrayForEach(k, buttons) {
        if (n >= INPUT_MAX_KEYS || !k->string || strlen(k->string) != 2 || !cJSON_IsString(k)) return 0;
        const char *hi = strchr(digits, k->string[0]), *lo = strchr(digits, k->string[1]);
        if (!hi || !lo) return 0;
        uint8_t code = (uint8_t)((hi - digits) * 16 + (lo - digits));
        if (code == p->no_key) return 0;
        for (int i = 0; i < n; i++) if (p->keys[i].code == code) return 0;
        const char *name = k->valuestring;
        size_t len = strlen(name);
        if (!len || len >= sizeof(p->keys[n].name) ||
            strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") != len) return 0;
        p->keys[n].code = code;
        memcpy(p->keys[n++].name, name, len + 1);
    }
    return n > 0;
}
#endif
