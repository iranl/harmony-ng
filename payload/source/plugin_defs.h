#ifndef HNG_PLUGIN_DEFS_H
#define HNG_PLUGIN_DEFS_H

/* The plugin manager publishes a bounded, prevalidated Classic HID report decoder in tmpfs.
 * Both processes run on the same Hub. No Bluetooth handles, pairing credentials,
 * executable code, device commands or activity bindings cross this interface. */
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"

#ifndef HARMONY_PLUGINS_RUN_DIR
#define HARMONY_PLUGINS_RUN_DIR "/tmp/plugins"
#endif
/* The Hub has one Classic HID input channel. Any installed remote plugin whose transport is
 * "classic-hid-input-v1" can publish its decoder there, one at a time. The firmware ships none:
 * remote input plugins come from the plugin catalog like every other plugin. */
#define CLASSIC_HID_TRANSPORT "classic-hid-input-v1"
#define CLASSIC_INPUT_PATH HARMONY_PLUGINS_RUN_DIR "/classic-input.bin"
/* The id of the plugin whose decoder CLASSIC_INPUT_PATH holds */
#define CLASSIC_OWNER_PATH HARMONY_PLUGINS_RUN_DIR "/classic-input.owner"
#define INPUT_MAX_KEYS 64
typedef struct {
    uint8_t id, length, key_offset, state_offset, down, no_key;
    uint8_t limited_inquiry; /* 1 = LIAC (0x9E8B00), 0 = GIAC (0x9E8B33) */
    uint16_t cod;            /* Class of Device low 13 bits (e.g. 0x050C = peripheral/remote) */
    char pin[17];            /* Optional legacy PIN (1..16 ASCII digits), "" = none */
    uint8_t ps3_codes;       /* 1: the key codes are the BD Remote's (INPUT_CODE_SPACE_PS3) */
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

/* The only supported Classic HID input transport today. A manifest is treated as a data-only
 * remote input only when it declares remote_definition, never from "kind": "remote" alone. */
static inline int remote_input_is_classic_hid(const cJSON *m) {
    return input_string_is(cJSON_GetObjectItemCaseSensitive(m, "remote_definition"),
                           "transport", CLASSIC_HID_TRANSPORT);
}

/* What an input plugin's key codes mean (remote_definition.code_space, optional). "classic:*"
 * passes a key through to a "PS3:<code>" command only when the input declares these codes. */
#define INPUT_CODE_SPACE_PS3 "ps3-bd"

/* An output plugin: data only, a device whose commands the Hub sends on a transport it implements
 * itself. On bluetooth-bd-v1 the Hub is Sony's BD Remote toward a PlayStation 3: commands are its
 * key codes ("PS3:<2 hex digits>" in hub_btstack bt_ps3.c, pairing profile "ps3"). */
#define BD_OUTPUT_TRANSPORT "bluetooth-bd-v1"
#define CLASSIC_OUTPUT_PREFIX "PS3:"
static inline int output_keycode_ok(const char *k) {
    const char *hex = "0123456789abcdefABCDEF";
    return k && strncasecmp(k, CLASSIC_OUTPUT_PREFIX, 4) == 0 && strlen(k) == 6 &&
           strchr(hex, k[4]) && strchr(hex, k[5]);
}

/* 1: a valid bluetooth-bd-v1 output manifest. why gets the reason otherwise. */
static inline int output_definition_ok(const cJSON *m, const char **why) {
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(m, "output_definition");
    const cJSON *dd = cJSON_GetObjectItemCaseSensitive(m, "device_definition");
    const cJSON *dc = cJSON_GetObjectItemCaseSensitive(dd, "default_commands");
    *why = "Output plugins send on a transport the Hub implements: " BD_OUTPUT_TRANSPORT " only";
    if (!cJSON_IsObject(o) || !input_string_is(o, "transport", BD_OUTPUT_TRANSPORT)) return 0;
    *why = "Output plugins are data only: no entrypoint, files, needs, events, on_demand or remote_definition";
    if (cJSON_GetObjectItemCaseSensitive(m, "entrypoint") || cJSON_GetObjectItemCaseSensitive(m, "files") ||
        cJSON_GetObjectItemCaseSensitive(m, "dev_files") || cJSON_GetObjectItemCaseSensitive(m, "needs") ||
        cJSON_GetObjectItemCaseSensitive(m, "requires_libs") || cJSON_GetObjectItemCaseSensitive(m, "events") ||
        cJSON_GetObjectItemCaseSensitive(m, "on_demand") ||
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

/* An app theme: data only, the colours of the Hub's web and mobile app (docs/PLUGINS.md, App
 * themes). "app_theme": {"base": "dark" | "light", "tokens": {"--canvas": "#0a0e17", ...}}. The app
 * sets each token as a CSS custom property on <html>: a name is "--" and lower case letters,
 * digits and hyphens; a value is a colour or a length in a small character set, so that no
 * url(), image, quote, semicolon or brace can reach a style sheet. The app applies only the
 * tokens it knows. */
#define APP_THEME_MAX_TOKENS 96
#define APP_THEME_MAX_VALUE 64
static inline int app_theme_token_name_ok(const char *n) {
    size_t len = n ? strlen(n) : 0;
    if (len < 3 || len > 48 || n[0] != '-' || n[1] != '-' || !(n[2] >= 'a' && n[2] <= 'z')) return 0;
    return strspn(n + 2, "abcdefghijklmnopqrstuvwxyz0123456789-") == len - 2;
}
static inline int app_theme_token_value_ok(const char *v) {
    size_t len = v ? strlen(v) : 0;
    if (!len || len > APP_THEME_MAX_VALUE) return 0;
    if (strspn(v, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#%.,()/ -") != len) return 0;
    /* a '#' only as a whole hex colour of 3, 4, 6 or 8 digits: "#12345" is the likely typo */
    if (strchr(v, '#')) {
        size_t hex = strspn(v + 1, "0123456789abcdefABCDEF");
        if (v[0] != '#' || hex + 1 != len || !(hex == 3 || hex == 4 || hex == 6 || hex == 8)) return 0;
    }
    /* functions other than colours: url(), image-set(), element(), var() of another name, ...;
     * a name is letters and hyphens, as the app reads it (app-theme.ts FUNCTION): no -rgb( */
    const char *allowed[] = { "rgb(", "rgba(", "hsl(", "hsla(", NULL };
    for (const char *p = strchr(v, '('); p; p = strchr(p + 1, '(')) {
        int ok = 0;
        for (int i = 0; allowed[i] && !ok; i++) {
            size_t n = strlen(allowed[i]) - 1;
            ok = (size_t)(p - v) >= n && strncasecmp(p - n, allowed[i], n) == 0 &&
                 (p - n == v || (!isalpha((unsigned char)p[-(long)n - 1]) && p[-(long)n - 1] != '-'));
        }
        if (!ok) return 0;
    }
    return 1;
}

/* 1: a valid app theme manifest. why gets the reason otherwise. */
static inline int app_theme_definition_ok(const cJSON *m, const char **why) {
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(m, "app_theme");
    const cJSON *tokens = cJSON_GetObjectItemCaseSensitive(t, "tokens");
    *why = "App themes are data only: no entrypoint, files, needs, events, on_demand, device, remote or output definition";
    if (cJSON_GetObjectItemCaseSensitive(m, "entrypoint") || cJSON_GetObjectItemCaseSensitive(m, "files") ||
        cJSON_GetObjectItemCaseSensitive(m, "dev_files") || cJSON_GetObjectItemCaseSensitive(m, "needs") ||
        cJSON_GetObjectItemCaseSensitive(m, "requires_libs") || cJSON_GetObjectItemCaseSensitive(m, "events") ||
        cJSON_GetObjectItemCaseSensitive(m, "on_demand") ||
        cJSON_GetObjectItemCaseSensitive(m, "device_definition") ||
        cJSON_GetObjectItemCaseSensitive(m, "remote_definition") ||
        cJSON_GetObjectItemCaseSensitive(m, "output_definition"))
        return 0;
    *why = "An app theme needs \"base\": \"dark\" or \"light\"";
    if (!cJSON_IsObject(t) || !(input_string_is(t, "base", "dark") || input_string_is(t, "base", "light")))
        return 0;
    *why = "An app theme's tokens: 1 to 96 CSS custom properties (--name) with a colour or length";
    if (!cJSON_IsObject(tokens) || !cJSON_GetArraySize(tokens) || cJSON_GetArraySize(tokens) > APP_THEME_MAX_TOKENS)
        return 0;
    const cJSON *tok;
    cJSON_ArrayForEach(tok, tokens) {
        if (!app_theme_token_name_ok(tok->string) || !cJSON_IsString(tok) ||
            !app_theme_token_value_ok(tok->valuestring))
            return 0;
    }
    return 1;
}

static inline int remote_input_parse(const cJSON *m, remote_input_t *p) {
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(m, "remote_definition");
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(d, "report");
    const cJSON *buttons = cJSON_GetObjectItemCaseSensitive(d, "buttons");
    const cJSON *pairing = cJSON_GetObjectItemCaseSensitive(d, "pairing");
    memset(p, 0, sizeof(*p));
    if (!remote_input_is_classic_hid(m) || !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(m, "id")) ||
        cJSON_GetObjectItemCaseSensitive(m, "entrypoint") ||
        cJSON_GetObjectItemCaseSensitive(m, "device_definition") ||
        cJSON_GetObjectItemCaseSensitive(m, "needs") ||
        cJSON_GetObjectItemCaseSensitive(m, "events") ||
        cJSON_GetObjectItemCaseSensitive(m, "on_demand") ||
        cJSON_GetObjectItemCaseSensitive(m, "files") ||
        cJSON_GetObjectItemCaseSensitive(m, "dev_files") ||
        !cJSON_IsObject(r) || !cJSON_IsObject(buttons) ||
        !input_byte(r, "id", &p->id) || !input_byte(r, "length", &p->length) ||
        !input_byte(r, "key_offset", &p->key_offset) || !input_byte(r, "state_offset", &p->state_offset) ||
        !input_byte(r, "down", &p->down) || !input_byte(r, "no_key", &p->no_key) ||
        p->length > 64 || p->key_offset < 2 || p->key_offset >= p->length ||
        p->state_offset < 2 || p->state_offset >= p->length || p->key_offset == p->state_offset)
        return 0;
    const cJSON *space = cJSON_GetObjectItemCaseSensitive(d, "code_space");
    if (space) {
        const char *name = cJSON_GetStringValue(space);
        size_t len = name ? strlen(name) : 0;
        if (!len || len > 23 || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_-") != len) return 0;
        p->ps3_codes = strcmp(name, INPUT_CODE_SPACE_PS3) == 0;
    }
    p->limited_inquiry = 1;
    p->cod = 0x050C;
    if (pairing) {
        if (!cJSON_IsObject(pairing)) return 0;
        const cJSON *j_cod = cJSON_GetObjectItemCaseSensitive(pairing, "cod");
        if (j_cod) {
            if (!cJSON_IsNumber(j_cod) || j_cod->valueint < 0 || j_cod->valueint > 0x1FFF ||
                j_cod->valuedouble != j_cod->valueint) return 0;
            p->cod = (uint16_t)j_cod->valueint;
        }
        const cJSON *j_inq = cJSON_GetObjectItemCaseSensitive(pairing, "inquiry");
        if (j_inq) {
            if (!cJSON_IsString(j_inq)) return 0;
            if (strcmp(j_inq->valuestring, "limited") == 0) p->limited_inquiry = 1;
            else if (strcmp(j_inq->valuestring, "general") == 0) p->limited_inquiry = 0;
            else return 0;
        }
        const cJSON *j_pin = cJSON_GetObjectItemCaseSensitive(pairing, "pin");
        if (j_pin) {
            const char *pin = cJSON_GetStringValue(j_pin);
            size_t plen = pin ? strlen(pin) : 0;
            if (!pin || plen == 0 || plen > 16 || strspn(pin, "0123456789") != plen) return 0;
            memcpy(p->pin, pin, plen + 1);
        }
    }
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
