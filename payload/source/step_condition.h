#ifndef HARMONY_STEP_CONDITION_H
#define HARMONY_STEP_CONDITION_H

/*
 * The If step of an activity sequence (docs/ACTIVITY_FSM_DESIGN.md 4.1, docs/API.md 4.6c): its
 * condition as the machine holds it, and what follows from the states of its devices. A condition has
 * three results, true, false and unknown (strong Kleene logic); unknown takes the branch that
 * "on_unknown" names. The checks of a save and an import are in config_sanitize.c
 * (config_sequence_problem()); what is loaded here has passed them.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "state_rule.h"

#define STEP_IF_LEVELS 3    /* an If in a branch of an If in a branch of an If */
#define STEP_COND_LEVELS 3  /* {"not": {"all": [leaf]}} */
#define STEP_COND_LEAVES 8
#define STEP_COND_WAIT_MAX_MS 30000
/* the groups above 8 leaves on three levels: one, and one over each leaf */
#define STEP_COND_OPS (STEP_COND_LEAVES * 2 + 1)

enum { COND_IS_NONE = 0, COND_IS_ON, COND_IS_OFF, COND_IS_AVAILABLE, COND_IS_LINK, COND_IS_INPUT };
enum { COND_FALSE = 0, COND_TRUE = 1, COND_UNKNOWN = -1 };
enum { STEP_BRANCH_NONE = 0, STEP_BRANCH_THEN, STEP_BRANCH_ELSE };
/* step_cond_t.op: a leaf, or a group in the high bits with the number of its parts in the low ones */
enum { COND_OP_LEAF = 0, COND_OP_ALL = 0x10, COND_OP_ANY = 0x20, COND_OP_NOT = 0x30 };

typedef struct {
    char device_id[32];
    uint32_t input;   /* sr_input_key() of "value" */
    uint16_t wait_ms; /* how long it may wait for a known state */
    uint8_t is;       /* COND_IS_* */
    uint8_t at_start; /* the state when the transition began */
    uint8_t assumed;  /* the Hub's estimate when the state is unknown */
    uint8_t unused[3]; /* no hidden bytes: step_cond_key() reads all of them */
} step_leaf_t;

/* Plain data without a pointer: it is copied with its step */
typedef struct {
    step_leaf_t leaf[STEP_COND_LEAVES];
    uint8_t op[STEP_COND_OPS]; /* the condition, each group before its parts; its leaves in order */
    uint8_t nops, nleaves;
    uint8_t on_unknown;        /* STEP_BRANCH_* */
} step_cond_t;
_Static_assert(sizeof(step_leaf_t) == 44 && sizeof(step_cond_t) == 8 * 44 + STEP_COND_OPS + 3, "no hidden bytes");

/* A device as a leaf reads it; -1 and "": unknown */
typedef struct {
    int8_t available, power, link;
    char input[64];
} cond_read_t;

static inline const char *step_branch_name(int b) {
    return b == STEP_BRANCH_THEN ? "then" : b == STEP_BRANCH_ELSE ? "else" : "";
}
static inline const char *cond_result_name(int r) {
    return r == COND_TRUE ? "true" : r == COND_FALSE ? "false" : "unknown";
}

static inline int step_type_is(const cJSON *step, const char *type) {
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "type"));
    return t && strcasecmp(t, type) == 0;
}
static inline int step_is_if(const cJSON *step) { return step_type_is(step, "If"); }

/* The step types a sequence can hold; an old file can have none, or the names of the first web UI */
static inline int step_type_known(const cJSON *step) {
    static const char *const known[] = {"", "Command", "IRCommand", "BTCommand", "Delay", "Switched",
                                         "ActivitySwitched", "If"};
    const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "type"));
    for (size_t i = 0; t && i < sizeof(known) / sizeof(known[0]); i++)
        if (strcasecmp(t, known[i]) == 0) return 1;
    return !t;
}

static inline int cond_is_of(const cJSON *leaf) {
    static const char *const n[] = {"", "on", "off", "available", "link_up", "input"};
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(leaf, "is"));
    for (int v = COND_IS_ON; s && v <= COND_IS_INPUT; v++)
        if (strcmp(s, n[v]) == 0) return v;
    return COND_IS_NONE;
}

/* The group a condition object is (COND_OP_*), *parts its value; COND_OP_LEAF for a leaf */
static inline int cond_group_of(const cJSON *when, const cJSON **parts) {
    static const struct { const char *key; int op; } g[] = {
        {"all", COND_OP_ALL}, {"any", COND_OP_ANY}, {"not", COND_OP_NOT}};
    for (int i = 0; i < 3; i++)
        if ((*parts = cJSON_GetObjectItemCaseSensitive(when, g[i].key))) return g[i].op;
    return COND_OP_LEAF;
}

/* A device id as stored: a text, or a number of an old client; "" when it is neither */
static inline void cond_device_id(const cJSON *j, char *out, size_t len) {
    out[0] = '\0';
    if (cJSON_IsString(j)) snprintf(out, len, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) snprintf(out, len, "%.0f", j->valuedouble);
}

static inline int cond_load_part(const cJSON *when, step_cond_t *c, int level) {
    const cJSON *parts, *p;
    int op = cond_group_of(when, &parts);
    if (level > STEP_COND_LEVELS || c->nops == STEP_COND_OPS) return -1;
    if (op == COND_OP_LEAF) {
        if (c->nleaves == STEP_COND_LEAVES) return -1;
        step_leaf_t *l = &c->leaf[c->nleaves++];
        const cJSON *wait = cJSON_GetObjectItemCaseSensitive(when, "wait_ms");
        const char *at = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(when, "at"));
        c->op[c->nops++] = COND_OP_LEAF;
        cond_device_id(cJSON_GetObjectItemCaseSensitive(when, "deviceId"), l->device_id, sizeof(l->device_id));
        l->is = (uint8_t)cond_is_of(when);
        l->input = sr_input_key(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(when, "value")));
        l->wait_ms = (uint16_t)(cJSON_IsNumber(wait) ? wait->valueint : 0);
        l->at_start = at != NULL;
        l->assumed = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(when, "assumed"));
        return 0;
    }
    uint8_t *group = &c->op[c->nops++];
    if (op == COND_OP_NOT) {
        *group = COND_OP_NOT | 1;
        return cond_load_part(parts, c, level + 1);
    }
    *group = (uint8_t)op;
    cJSON_ArrayForEach(p, parts) {
        if (cond_load_part(p, c, level + 1) != 0) return -1;
        (*group)++;
    }
    return 0;
}

/* The condition of an If step that config_sequence_problem() has passed; -1 when it does not fit */
static inline int step_cond_load(const cJSON *step, step_cond_t *c) {
    const char *u = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(step, "on_unknown"));
    memset(c, 0, sizeof(*c));
    c->on_unknown = u && strcmp(u, "then") == 0 ? STEP_BRANCH_THEN : STEP_BRANCH_ELSE;
    return cond_load_part(cJSON_GetObjectItemCaseSensitive(step, "when"), c, 1);
}

static inline int cond_not(int v) { return v == COND_UNKNOWN ? v : !v; }

/* What a leaf says of its device */
static inline int cond_leaf_value(const step_leaf_t *l, const cond_read_t *r) {
    uint32_t input = sr_input_key(r->input);
    switch (l->is) {
    case COND_IS_ON: return r->power;
    case COND_IS_OFF: return cond_not(r->power);
    case COND_IS_AVAILABLE: return r->available;
    case COND_IS_LINK: return r->link;
    case COND_IS_INPUT: /* on, and on that input: another input, or off, says no by itself */
        if (r->power == COND_FALSE || (input && input != l->input)) return COND_FALSE;
        return r->power == COND_TRUE && input ? COND_TRUE : COND_UNKNOWN;
    default: return COND_UNKNOWN;
    }
}

static inline int cond_part_value(const step_cond_t *c, const int8_t *leaf, size_t *op, size_t *at) {
    int o = *op < c->nops ? c->op[(*op)++] : COND_OP_NOT;
    if (o == COND_OP_LEAF) return leaf[(*at)++];
    int kind = o & 0xf0, n = o & 0x0f;
    int ends = kind == COND_OP_ANY ? COND_TRUE : COND_FALSE; /* one part of this value decides */
    int v = kind == COND_OP_NOT ? COND_UNKNOWN : !ends;
    for (int i = 0; i < n; i++) {
        int p = cond_part_value(c, leaf, op, at);
        if (kind == COND_OP_NOT) v = cond_not(p);
        else if (p == ends) v = ends;
        else if (p == COND_UNKNOWN && v != ends) v = COND_UNKNOWN;
    }
    return v;
}

/* The condition's result from the values of its leaves */
static inline int step_cond_value(const step_cond_t *c, const int8_t leaf[STEP_COND_LEAVES]) {
    size_t op = 0, at = 0;
    return cond_part_value(c, leaf, &op, &at);
}

static inline int step_cond_branch(const step_cond_t *c, int result) {
    return result == COND_UNKNOWN ? c->on_unknown : result ? STEP_BRANCH_THEN : STEP_BRANCH_ELSE;
}

/* A number for the condition, to see whether it is still the one a decision was made for */
static inline uint32_t step_cond_key(const step_cond_t *c) {
    const unsigned char *p = (const unsigned char *)c;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(*c); i++) h = (h ^ p[i]) * 16777619u;
    return h ? h : 1;
}

/* Every list of steps of a sequence, itself and the branches of its If steps, with its name
 * ("startSequence", "startSequence[3].then"): stops at the first result that is not 0 */
typedef int (*step_list_fn)(cJSON *steps, const char *name, void *user);
static inline int step_lists_each(cJSON *steps, const char *name, step_list_fn fn, void *user) {
    int rc = fn(steps, name, user), i = -1;
    cJSON *st;
    if (rc || strlen(name) > 80) return rc; /* deeper than any sequence that is stored */
    cJSON_ArrayForEach(st, steps) {
        i++;
        if (!step_is_if(st)) continue;
        for (int b = STEP_BRANCH_THEN; b <= STEP_BRANCH_ELSE; b++) {
            char sub[112];
            snprintf(sub, sizeof(sub), "%s[%d].%s", name, i, step_branch_name(b));
            cJSON *branch = cJSON_GetObjectItemCaseSensitive(st, step_branch_name(b));
            if (branch && (rc = step_lists_each(branch, sub, fn, user))) return rc;
        }
    }
    return 0;
}

/* Every leaf of a condition object, bounded like cond_load_part(); stops at the first result not 0 */
typedef int (*cond_leaf_fn)(const cJSON *leaf, void *user);
static inline int cond_leaves_each(const cJSON *when, int level, cond_leaf_fn fn, void *user) {
    const cJSON *parts, *p;
    int rc = 0;
    if (!cJSON_IsObject(when) || level > STEP_COND_LEVELS) return 0;
    int op = cond_group_of(when, &parts);
    if (op == COND_OP_LEAF) return fn(when, user);
    if (op == COND_OP_NOT) return cond_leaves_each(parts, level + 1, fn, user);
    cJSON_ArrayForEach(p, parts) if ((rc = cond_leaves_each(p, level + 1, fn, user))) return rc;
    return 0;
}

#endif /* HARMONY_STEP_CONDITION_H */
