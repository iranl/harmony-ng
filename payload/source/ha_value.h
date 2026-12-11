#ifndef HARMONY_HA_VALUE_H
#define HARMONY_HA_VALUE_H

/*
 * The value of a Home Assistant command (docs/API.md 12.4 "Values"): a slider takes a number from
 * 0 to 1, a select one of its options (exact text). A button or a switch takes none. Shared by the
 * sender (hw_action.c) and the saves of key maps, screen buttons and steps, so a fixed value is
 * checked as a sent one is. Only cJSON: hw_action.c stays standalone.
 */

#include "cJSON.h"
#include <stdio.h>
#include <string.h>

#define HA_VALUE_OK 0
#define HA_VALUE_RANGE 1   /* "value out of range": wrong type, outside 0 to 1, not an option */
#define HA_VALUE_MISSING 2 /* "value required": a slider or select command without one */

#define HA_VALUE_TEXT_MAX 72 /* the JSON text of a value: a number, or an option (31 bytes, every one escaped: 64) quoted */

/* 1 when the command (an entry of a HomeAssistant device's commands) takes a value */
static inline int ha_command_takes_value(const cJSON *cmd) {
    const char *k = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "kind"));
    return k && (strcmp(k, "slider") == 0 || strcmp(k, "select") == 0);
}

/* Checks value (NULL: none) for cmd. HA_VALUE_OK for a command that takes no value, whatever is
 * given (it is not sent). On OK for a slider or select, out (HA_VALUE_TEXT_MAX) gets the value as
 * the JSON text that goes into ha_command. */
static inline int ha_value_check(const cJSON *cmd, const cJSON *value, char *out, size_t out_len) {
    if (out && out_len) out[0] = '\0';
    if (!ha_command_takes_value(cmd)) return HA_VALUE_OK;
    if (!value || cJSON_IsNull(value)) return HA_VALUE_MISSING;
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cmd, "kind"));
    if (strcmp(kind, "slider") == 0) {
        if (!cJSON_IsNumber(value) || !(value->valuedouble >= 0.0 && value->valuedouble <= 1.0)) return HA_VALUE_RANGE;
        if (out && out_len) snprintf(out, out_len, "%.6g", value->valuedouble);
        return HA_VALUE_OK;
    }
    if (!cJSON_IsString(value) || !value->valuestring) return HA_VALUE_RANGE;
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(cmd, "options")) {
        if (cJSON_IsString(o) && strcmp(o->valuestring, value->valuestring) == 0) {
            if (out && out_len) {
                char *txt = cJSON_PrintUnformatted(value);
                snprintf(out, out_len, "%s", txt ? txt : "");
                cJSON_free(txt);
            }
            return HA_VALUE_OK;
        }
    }
    return HA_VALUE_RANGE;
}

/* As ha_value_check, with the value as JSON text (NULL or "": none; text that is not JSON: out of
 * range) */
static inline int ha_value_check_text(const cJSON *cmd, const char *text, char *out, size_t out_len) {
    if (!text || !text[0]) return ha_value_check(cmd, NULL, out, out_len);
    cJSON *v = cJSON_Parse(text);
    int r = v ? ha_value_check(cmd, v, out, out_len) : (ha_command_takes_value(cmd) ? HA_VALUE_RANGE : HA_VALUE_OK);
    cJSON_Delete(v);
    return r;
}

#endif /* HARMONY_HA_VALUE_H */
