#ifndef IR_REMOTE_TARGET_H
#define IR_REMOTE_TARGET_H

#include "cJSON.h"
#include "remote_slots.h"
#include <string.h>

/* A slot is a location, not an identity: keep both so re-pairing cannot retarget IR. */
static inline int ir_remote_id_valid(const char *id) {
    if (!id || !id[0] || strlen(id) > 31) return 0;
    for (const char *p = id; *p; ++p)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= 'a' && *p <= 'z') || *p == '-' || *p == '_')) return 0;
    return 1;
}

/* 0: absent, 1: complete valid pair, -1: malformed. Form and JSON requests supported. */
static inline int ir_remote_target(const cJSON *obj, int *slot, const char **id) {
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(obj, "irRemoteSlot");
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(obj, "irRemoteId");
    if (!s && !r) return 0;
    if (!s || !cJSON_IsString(r) || !r->valuestring) return -1;
    int n = -1;
    if (cJSON_IsNumber(s) && s->valuedouble >= 0 && s->valuedouble <= REMOTE_SLOT_MAX &&
        s->valuedouble == (double)s->valueint) n = s->valueint;
    else if (cJSON_IsString(s) && s->valuestring && strlen(s->valuestring) == 1 &&
             s->valuestring[0] >= '0' && s->valuestring[0] <= '0' + REMOTE_SLOT_MAX)
        n = s->valuestring[0] - '0';
    if (n < 0 || (n == 0 ? r->valuestring[0] != '\0' : !ir_remote_id_valid(r->valuestring))) return -1;
    *slot = n;
    *id = r->valuestring;
    return 1;
}
#endif
