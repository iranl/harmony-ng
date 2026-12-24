#ifndef HARMONY_STEP_CONTRACT_H
#define HARMONY_STEP_CONTRACT_H

/*
 * How a stored step completes and what its failure does (docs/ACTIVITY_FSM_DESIGN.md 4, docs/API.md
 * 4.6): the fields "complete", "verify" and "on_fail" of a command step in an activity's start or
 * stop sequence or in a device's power sequence. A step without them is as it always was: sent, then
 * its delay; a failure is reported and the sequence goes on.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "state_rule.h"

enum {
    STEP_COMPLETE_NONE = 0, /* no field: as sent */
    STEP_COMPLETE_SENT,     /* the command left the Hub */
    STEP_COMPLETE_ACKED,    /* the transport confirmed it */
    STEP_COMPLETE_TIMED,    /* sent, and its delay is a wait the user chose */
    STEP_COMPLETE_VERIFIED  /* the device state shows what "verify" asks for */
};
enum {
    STEP_ON_FAIL_NONE = 0, /* no field: reported, and the sequence goes on */
    STEP_ON_FAIL_RETRY,    /* once, when the command's class allows it */
    STEP_ON_FAIL_ASK,      /* the user decides */
    STEP_ON_FAIL_ABORT     /* the transition fails */
};

/* "verify": {"condition": ..., "timeout_ms": ...}: what the device state has to show, and how long the
 * step waits for it (docs/ACTIVITY_FSM_DESIGN.md 5.2) */
enum { STEP_VERIFY_NONE = 0, STEP_VERIFY_ON, STEP_VERIFY_OFF, STEP_VERIFY_INPUT, STEP_VERIFY_LINK };
#define STEP_VERIFY_MIN_MS 1000
#define STEP_VERIFY_MAX_MS 120000
#define STEP_VERIFY_DEFAULT_MS 15000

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

/* The condition of a "verify" object: STEP_VERIFY_*, STEP_VERIFY_NONE when it is none of them. *input:
 * the name of "input=<name>" */
static inline int step_verify_of(const cJSON *verify, const char **input) {
    static const char *const n[] = {"", "on", "off", NULL, "link_up"};
    const char *c = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(verify, "condition"));
    *input = "";
    if (!c) return STEP_VERIFY_NONE;
    if (strncmp(c, "input=", 6) == 0 && c[6]) {
        *input = c + 6;
        return STEP_VERIFY_INPUT;
    }
    for (int v = STEP_VERIFY_ON; v <= STEP_VERIFY_LINK; v++)
        if (n[v] && strcmp(c, n[v]) == 0) return v;
    return STEP_VERIFY_NONE;
}

/* As the machine runs a stored step: a value it does not know as no value, and verified with a
 * condition it does not know (a file of a later version, or edited by hand) as sent, with the step's
 * delay. The file keeps its fields. */
static inline unsigned char step_complete_load(const cJSON *step) {
    int v = step_complete_of(step);
    const char *input;
    if (v == STEP_COMPLETE_VERIFIED && !step_verify_of(cJSON_GetObjectItemCaseSensitive(step, "verify"), &input))
        return STEP_COMPLETE_SENT;
    return (unsigned char)(v < 0 ? STEP_COMPLETE_NONE : v);
}
/* The condition of a step that is loaded as verified, else STEP_VERIFY_NONE; *input: sr_input_key() */
static inline unsigned char step_verify_load(const cJSON *step, uint32_t *input, uint32_t *timeout_ms) {
    const cJSON *verify = cJSON_GetObjectItemCaseSensitive(step, "verify");
    const char *name = "";
    int v = step_complete_load(step) == STEP_COMPLETE_VERIFIED ? step_verify_of(verify, &name) : STEP_VERIFY_NONE;
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(verify, "timeout_ms");
    double ms = cJSON_IsNumber(t) ? t->valuedouble : STEP_VERIFY_DEFAULT_MS;
    *input = sr_input_key(name);
    *timeout_ms = !v ? 0 : ms >= STEP_VERIFY_MAX_MS ? STEP_VERIFY_MAX_MS : ms > STEP_VERIFY_MIN_MS ? (uint32_t)ms : STEP_VERIFY_MIN_MS;
    return (unsigned char)v;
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

/* What a save refuses in a "verify" object, NULL when nothing */
static inline const char *step_verify_problem(const cJSON *verify) {
    const char *input;
    if (!cJSON_IsObject(verify)) return "verify must be an object with a condition";
    if (!step_verify_of(verify, &input)) return "verify.condition must be on, off, input=<name> or link_up";
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(verify, "timeout_ms");
    if (t && !cJSON_IsNull(t) &&
        !(cJSON_IsNumber(t) && t->valuedouble >= STEP_VERIFY_MIN_MS && t->valuedouble <= STEP_VERIFY_MAX_MS))
        return "verify.timeout_ms must be 1000 to 120000";
    return NULL;
}

/* What a save refuses in one step whatever its command is, NULL when nothing. A BTCommand is a raw
 * script: it gives no acknowledgement, and the Hub does not know what it does to the device. */
static inline const char *step_contract_problem(const cJSON *step) {
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "type"));
    const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "command"));
    int marker = (type && (strcasecmp(type, "Switched") == 0 || strcasecmp(type, "ActivitySwitched") == 0)) ||
                 (cmd && strcasecmp(cmd, "Switched") == 0);
    int wait = !marker && type && strcasecmp(type, "Delay") == 0;
    int raw = type && strcasecmp(type, "BTCommand") == 0;
    int complete = step_complete_of(step), on_fail = step_on_fail_of(step);
    const cJSON *verify = cJSON_GetObjectItemCaseSensitive(step, "verify");
    if (complete < 0) return "complete must be sent, acked, timed or verified";
    if (verify && cJSON_IsNull(verify)) verify = NULL;
    if (verify && complete != STEP_COMPLETE_VERIFIED) return "verify needs \"complete\": \"verified\"";
    if (on_fail < 0) return "on_fail must be retry, ask or abort";
    if (marker && (complete || on_fail)) return "a Switched step takes no complete or on_fail";
    if (wait && (on_fail || (complete && complete != STEP_COMPLETE_TIMED)))
        return "a Delay step can only be timed, without on_fail";
    if (raw && complete == STEP_COMPLETE_ACKED) return "a BTCommand step cannot be acked";
    if (raw && complete == STEP_COMPLETE_VERIFIED) return "a BTCommand step cannot be verified";
    return complete == STEP_COMPLETE_VERIFIED ? step_verify_problem(verify) : NULL;
}

#endif /* HARMONY_STEP_CONTRACT_H */
