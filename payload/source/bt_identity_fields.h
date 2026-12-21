/*
 * bt_identity_fields.h — the Bluetooth identity a Hub advertises to a host (the SDP Device ID
 * record and the Bluetooth name), and the device fields that carry it (docs/API.md 3.2):
 * btVendorId, btProductId (0 to 0xFFFF, number or "0x..." string) and btName (1 to 63
 * printable characters). Shared by hub_daemon (device-save, config sanitize) and hub_btstack
 * (bt_identity.c), as static inline so each gets its own copy.
 */
#ifndef HUB_BT_IDENTITY_FIELDS_H
#define HUB_BT_IDENTITY_FIELDS_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#define HUB_BT_IDENTITY_VID_DEFAULT  0x046D
#define HUB_BT_IDENTITY_PID_DEFAULT  0xC52B
#define HUB_BT_IDENTITY_NAME_DEFAULT "Harmony Keyboard"
#define HUB_BT_IDENTITY_NAME_MAX     64

/* "0x000D" (hex) or "13" (decimal): 0 when usable, -1 otherwise */
static inline int hub_bt_identity_id_from_str(const char *s, uint16_t *out) {
    if (!s) return -1;
    while (*s == ' ' || *s == '\t') s++;
    const char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
    if (e == s) return -1;
    int hex = (e - s > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'));
    const char *p = hex ? s + 2 : s;
    if (p == e) return -1;
    unsigned long v = 0;
    for (; p < e; p++) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (hex && *p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else if (hex && *p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
        else return -1;
        v = v * (hex ? 16u : 10u) + (unsigned)d;
        if (v > 0xffffu) return -1;
    }
    if (out) *out = (uint16_t)v;
    return 0;
}

/* A btVendorId / btProductId field: 1 and the value, 0 when null or "" (remove, default
 * applies), -1 when it cannot be used */
static inline int hub_bt_identity_json_id(const cJSON *j, uint16_t *out) {
    if (!j || cJSON_IsNull(j)) return 0;
    if (cJSON_IsNumber(j)) {
        double d = j->valuedouble;
        if (!(d >= 0 && d <= 65535) || d != (double)(int)d) return -1;
        if (out) *out = (uint16_t)d;
        return 1;
    }
    if (cJSON_IsString(j)) {
        if (!j->valuestring || !j->valuestring[0]) return 0;
        if (hub_bt_identity_id_from_str(j->valuestring, out) != 0) return -1;
        return 1;
    }
    return -1;
}

/* A Bluetooth name: trimmed, 1 to 63 bytes, no control character or DEL */
static inline int hub_bt_identity_clean_name(const char *in, char *out, size_t outsz) {
    if (!in) return -1;
    while (*in == ' ' || *in == '\t') in++;
    size_t len = strlen(in);
    while (len > 0 && (in[len - 1] == ' ' || in[len - 1] == '\t')) len--;
    if (len == 0 || len >= HUB_BT_IDENTITY_NAME_MAX || len >= outsz) return -1;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == 0x7f) return -1;
    }
    if (out) {
        memcpy(out, in, len);
        out[len] = '\0';
    }
    return 0;
}

/* A btName field: 1 and the cleaned name, 0 when null or "" (remove, default applies), -1 when
 * it cannot be used */
static inline int hub_bt_identity_json_name(const cJSON *j, char *out, size_t outsz) {
    if (!j || cJSON_IsNull(j)) return 0;
    if (!cJSON_IsString(j) || !j->valuestring || !j->valuestring[0]) {
        if (cJSON_IsString(j) && (!j->valuestring || !j->valuestring[0])) return 0;
        return -1;
    }
    char tmp[HUB_BT_IDENTITY_NAME_MAX];
    if (hub_bt_identity_clean_name(j->valuestring, tmp, sizeof(tmp)) != 0) return -1;
    if (out && outsz) snprintf(out, outsz, "%s", tmp);
    return 1;
}

#endif /* HUB_BT_IDENTITY_FIELDS_H */
