#ifndef HARMONY_STEP_CONTRACT_H
#define HARMONY_STEP_CONTRACT_H

/*
 * How a stored step completes and what its failure does (docs/ACTIVITY_FSM_DESIGN.md 4, docs/API.md
 * 4.6): the fields "complete" and "on_fail" of a command step in an activity's start or stop
 * sequence or in a device's power sequence. A step without them is as it always was: sent, then its
 * delay; a failure is reported and the sequence goes on.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"

enum {
    STEP_COMPLETE_NONE = 0, /* no field: as sent */
    STEP_COMPLETE_SENT,     /* the command left the Hub */
    STEP_COMPLETE_ACKED,    /* the transport confirmed it */
    STEP_COMPLETE_TIMED,    /* sent, and its delay is a wait the user chose */
    STEP_COMPLETE_VERIFIED  /* the device state shows it: roadmap 3.6, refused on save */
};
enum {
    STEP_ON_FAIL_NONE = 0, /* no field: reported, and the sequence goes on */
    STEP_ON_FAIL_RETRY,    /* once, when the command's class allows it */
    STEP_ON_FAIL_ASK,      /* the user decides */
    STEP_ON_FAIL_ABORT     /* the transition fails */
};

static inline const char *step_complete_name(int v) {
    static const char *const n[] = {"", "sent", "acked", "timed", "verified"};
    return v > 0 && v <= STEP_COMPLETE_VERIFIED ? n[v] : n[0];
}
static inline const char *step_on_fail_name(int v) {
    static const char *const n[] = {"", "retry", "ask", "abort"};
    return v > 0 && v <= STEP_ON_FAIL_ABORT ? n[v] : n[0];
}

/* The value of a field: 0 when it is missing or null, -1 when it is none of the values */
static inline int step_complete_of(const cJSON *step) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(step, "complete");
    if (!j || cJSON_IsNull(j)) return STEP_COMPLETE_NONE;
    for (int v = 1; cJSON_IsString(j) && v <= STEP_COMPLETE_VERIFIED; v++)
        if (strcmp(j->valuestring, step_complete_name(v)) == 0) return v;
    return -1;
}
static inline int step_on_fail_of(const cJSON *step) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(step, "on_fail");
    if (!j || cJSON_IsNull(j)) return STEP_ON_FAIL_NONE;
    for (int v = 1; cJSON_IsString(j) && v <= STEP_ON_FAIL_ABORT; v++)
        if (strcmp(j->valuestring, step_on_fail_name(v)) == 0) return v;
    return -1;
}

/* As the machine runs a stored step: a value it does not know as no value, and verified (a file of
 * a later version) as sent, with the step's delay. The file keeps its fields. */
static inline unsigned char step_complete_load(const cJSON *step) {
    int v = step_complete_of(step);
    return (unsigned char)(v < 0 ? STEP_COMPLETE_NONE : v == STEP_COMPLETE_VERIFIED ? STEP_COMPLETE_SENT : v);
}
static inline unsigned char step_on_fail_load(const cJSON *step) {
    int v = step_on_fail_of(step);
    return (unsigned char)(v < 0 ? STEP_ON_FAIL_NONE : v);
}

/* The sanitizer's copy: what the save's check has to see, at a bounded size. A value of another
 * type or too long is kept as false, which the check refuses. */
#define STEP_CONTRACT_NAME_MAX 15
#define STEP_VERIFY_TEXT_MAX 96
static inline void step_contract_copy(cJSON *to, const cJSON *step) {
    static const char *const fields[] = {"complete", "on_fail"};
    for (int i = 0; i < 2; i++) {
        const cJSON *j = cJSON_GetObjectItemCaseSensitive(step, fields[i]);
        if (!j || cJSON_IsNull(j)) continue;
        if (cJSON_IsString(j) && strlen(j->valuestring) <= STEP_CONTRACT_NAME_MAX)
            cJSON_AddStringToObject(to, fields[i], j->valuestring);
        else cJSON_AddFalseToObject(to, fields[i]);
    }
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(step, "verify");
    if (!v || cJSON_IsNull(v)) return;
    cJSON *out = cJSON_IsObject(v) ? cJSON_AddObjectToObject(to, "verify") : NULL;
    if (!out) {
        cJSON_AddFalseToObject(to, "verify");
        return;
    }
    const cJSON *m = NULL;
    cJSON_ArrayForEach(m, v) {
        if (strcmp(m->string, "condition") != 0 && strcmp(m->string, "source") != 0 &&
            strcmp(m->string, "timeout_ms") != 0) continue;
        if (cJSON_GetObjectItemCaseSensitive(out, m->string)) continue;
        if (cJSON_IsNumber(m) || (cJSON_IsString(m) && strlen(m->valuestring) <= STEP_VERIFY_TEXT_MAX))
            cJSON_AddItemToObject(out, m->string, cJSON_Duplicate(m, 1));
    }
}

/* What a save refuses in one step whatever its command is, NULL when nothing. A BTCommand is a raw
 * script: it gives no acknowledgement. */
static inline const char *step_contract_problem(const cJSON *step) {
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "type"));
    const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "command"));
    int marker = (type && (strcasecmp(type, "Switched") == 0 || strcasecmp(type, "ActivitySwitched") == 0)) ||
                 (cmd && strcasecmp(cmd, "Switched") == 0);
    int wait = !marker && type && strcasecmp(type, "Delay") == 0;
    int raw = type && strcasecmp(type, "BTCommand") == 0;
    int complete = step_complete_of(step), on_fail = step_on_fail_of(step);
    const cJSON *verify = cJSON_GetObjectItemCaseSensitive(step, "verify");
    if (complete == STEP_COMPLETE_VERIFIED || (verify && !cJSON_IsNull(verify)))
        return "\"complete\": \"verified\" is not supported by this firmware yet";
    if (complete < 0) return "complete must be sent, acked or timed";
    if (on_fail < 0) return "on_fail must be retry, ask or abort";
    if (marker && (complete || on_fail)) return "a Switched step takes no complete or on_fail";
    if (wait && (on_fail || (complete && complete != STEP_COMPLETE_TIMED)))
        return "a Delay step can only be timed, without on_fail";
    if (raw && complete == STEP_COMPLETE_ACKED) return "a BTCommand step cannot be acked";
    return NULL;
}

#endif /* HARMONY_STEP_CONTRACT_H */
