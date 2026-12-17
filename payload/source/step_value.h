#ifndef HARMONY_STEP_VALUE_H
#define HARMONY_STEP_VALUE_H

/*
 * The fixed value of a stored activity step or power step (docs/API.md 12.4 "Fixed values in
 * bindings"), kept small in the step structs (an activity inventory holds thousands of steps):
 * "" none, "n<number>" a slider's number, "s<text>" a select's option (1 to 31 bytes, 12.2).
 * Anything else (another type, a longer text) is "x": sent as a value of no valid type, so the
 * send refuses it "value out of range" (a save refuses it before it is stored).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"

#define STEP_VALUE_MAX 33

static inline void step_value_store(const cJSON *v, char *out, size_t len) {
    if (!out || len < 2) return;
    out[0] = '\0';
    if (!v || cJSON_IsNull(v)) return;
    if (cJSON_IsNumber(v)) {
        snprintf(out, len, "n%.17g", v->valuedouble); /* every digit back: the stored and the sent value agree */
    } else if (cJSON_IsString(v) && v->valuestring && strlen(v->valuestring) + 2 <= len) {
        snprintf(out, len, "s%s", v->valuestring);
    } else {
        snprintf(out, len, "x");
    }
}

/* The value as cJSON for the send (cJSON_Delete it after), NULL for none */
static inline cJSON *step_value_load(const char *t) {
    if (!t || !t[0]) return NULL;
    if (t[0] == 'n') return cJSON_CreateNumber(strtod(t + 1, NULL));
    if (t[0] == 's') return cJSON_CreateString(t + 1);
    return cJSON_CreateFalse();
}

#endif /* HARMONY_STEP_VALUE_H */
