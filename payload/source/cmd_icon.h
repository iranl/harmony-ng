#ifndef CMD_ICON_H
#define CMD_ICON_H

#include "cJSON.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

/* Maximum length of a command's optional "icon" name in devices.json.
 * Fits btn_custom_icon_t.name[64] in rf_config_push.c. */
#define CMD_ICON_MAX_LEN 63

/* True when s is a valid command icon name: a stock icon name or uploaded icon name.
 * Allows [A-Za-z0-9._-], 1..CMD_ICON_MAX_LEN bytes, no leading '.' and no "..". */
static inline int cmd_icon_name_ok(const char *s) {
    if (!s || !s[0] || s[0] == '.') return 0;
    size_t n = 0;
    for (; s[n]; n++) {
        unsigned char c = (unsigned char)s[n];
        if (n >= CMD_ICON_MAX_LEN) return 0;
        if (!isalnum(c) && c != '_' && c != '-' && c != '.') return 0;
        if (c == '.' && n > 0 && s[n - 1] == '.') return 0;
    }
    return n > 0;
}

/* API request validation: absent, null, "" (remove), or a valid icon name string. */
static inline int cmd_icon_request_ok(const cJSON *req) {
    const cJSON *ji = req ? cJSON_GetObjectItemCaseSensitive(req, "icon") : NULL;
    if (!ji || cJSON_IsNull(ji)) return 1;
    if (!cJSON_IsString(ji) || !ji->valuestring) return 0;
    if (ji->valuestring[0] == '\0') return 1;
    return cmd_icon_name_ok(ji->valuestring);
}

/* Apply "icon" from an API request onto a command object:
 * absent = unchanged, null or "" = removed, valid string = set. */
static inline void cmd_set_icon(cJSON *cmd, const cJSON *req) {
    const cJSON *ji = req ? cJSON_GetObjectItemCaseSensitive(req, "icon") : NULL;
    if (!cmd || !ji) return;
    cJSON_DeleteItemFromObjectCaseSensitive(cmd, "icon");
    if (cJSON_IsString(ji) && ji->valuestring && cmd_icon_name_ok(ji->valuestring)) {
        cJSON_AddStringToObject(cmd, "icon", ji->valuestring);
    }
}

/* Sanitizer helper: copy a valid "icon" string from src to dst; invalid values are dropped. */
static inline void cmd_icon_copy(cJSON *dst, const cJSON *src) {
    const cJSON *ji = src ? cJSON_GetObjectItemCaseSensitive(src, "icon") : NULL;
    if (!dst || !ji || !cJSON_IsString(ji) || !ji->valuestring) return;
    if (cmd_icon_name_ok(ji->valuestring)) {
        cJSON_DeleteItemFromObjectCaseSensitive(dst, "icon");
        cJSON_AddStringToObject(dst, "icon", ji->valuestring);
    }
}

/* Preserve each command's stored "icon" when a full commands array (device-save)
 * omits the "icon" key. Explicit null or "" removes it. */
static inline void cmd_icons_keep_stored(cJSON *cmds, const cJSON *stored) {
    if (!cJSON_IsArray(cmds) || !cJSON_IsArray(stored)) return;
    cJSON *c = NULL;
    cJSON_ArrayForEach(c, cmds) {
        if (!cJSON_IsObject(c)) continue;
        const cJSON *ji = cJSON_GetObjectItemCaseSensitive(c, "icon");
        if (ji) {
            if (cJSON_IsNull(ji) || (cJSON_IsString(ji) && (!ji->valuestring || !ji->valuestring[0]))) {
                cJSON_DeleteItemFromObjectCaseSensitive(c, "icon");
            }
            continue;
        }
        const char *cid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "id"));
        const char *cname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
        const cJSON *match = NULL;
        const cJSON *sc = NULL;
        cJSON_ArrayForEach(sc, stored) {
            if (!cJSON_IsObject(sc)) continue;
            if (cid && cid[0]) {
                const char *scid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(sc, "id"));
                if (scid && strcmp(scid, cid) == 0) { match = sc; break; }
            }
        }
        if (!match && cname && cname[0]) {
            cJSON_ArrayForEach(sc, stored) {
                if (!cJSON_IsObject(sc)) continue;
                const char *scname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(sc, "name"));
                if (scname && strcmp(scname, cname) == 0) { match = sc; break; }
            }
        }
        if (match) cmd_icon_copy(c, match);
    }
}

#endif /* CMD_ICON_H */
