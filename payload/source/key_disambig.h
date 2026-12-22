#ifndef KEY_DISAMBIG_H
#define KEY_DISAMBIG_H

/*
 * Shared key-press disambiguation state machine (docs/INPUT_MODEL.md):
 * - Zero latency on keys with neither longPress nor doublePress (fires on press).
 * - Long press threshold (default 500 ms) and double press window (default 280 ms)
 *   for keys that bind them.
 * - Pure C, no heap allocations, no threads; shared by hub_rf, hub_btstack, and tests.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define KD_MAX_SLOTS         16
#define KD_DEFAULT_LONG_MS   500
#define KD_DEFAULT_DOUBLE_MS 280
#define KD_MIN_LONG_MS       200
#define KD_MAX_LONG_MS       2000
#define KD_MIN_DOUBLE_MS     150
#define KD_MAX_DOUBLE_MS     800
#define KD_STALE_MS          2000
#define KD_STALE_ACTIVE_MS   35000

typedef enum {
    KD_EV_RELEASE = 0,
    KD_EV_PRESS   = 1,
    KD_EV_HOLD    = 2
} kd_ev_t;

typedef enum {
    KD_STAGE_SHORT  = 0,
    KD_STAGE_LONG   = 1,
    KD_STAGE_DOUBLE = 2
} kd_stage_t;

typedef enum {
    KD_OUT_RELEASE = 0,
    KD_OUT_PRESS   = 1,
    KD_OUT_HOLD    = 2,
    KD_OUT_TAP     = 3
} kd_out_action_t;

typedef enum {
    KD_STATE_IDLE = 0,
    KD_STATE_SHORT_ACTIVE,
    KD_STATE_PENDING_PRESS,
    KD_STATE_LONG_ACTIVE,
    KD_STATE_WAIT_SECOND,
    KD_STATE_DOUBLE_ACTIVE
} kd_state_t;

typedef struct {
    int in_use;
    uint8_t slot;
    char key[64];
    kd_state_t state;
    int has_long;
    int has_double;
    uint32_t long_ms;
    uint32_t double_ms;
    uint64_t down_ts_ms;
    uint64_t release_ts_ms;
    uint64_t last_frame_ts_ms;
    char ctx[128];
} kd_entry_t;

typedef struct {
    kd_entry_t entries[KD_MAX_SLOTS];
} kd_table_t;

typedef struct {
    uint8_t slot;
    char key[64];
    kd_stage_t stage;
    kd_out_action_t action;
    uint64_t ts_ms;
    uint64_t down_ts_ms; /* the key-down this emit decides (its press, or its second press) */
    char ctx[128];
} kd_emit_t;

static inline uint32_t kd_clamp_long_ms(int ms) {
    if (ms <= 0) return KD_DEFAULT_LONG_MS;
    if (ms < KD_MIN_LONG_MS) return KD_MIN_LONG_MS;
    if (ms > KD_MAX_LONG_MS) return KD_MAX_LONG_MS;
    return (uint32_t)ms;
}

static inline uint32_t kd_clamp_double_ms(int ms) {
    if (ms <= 0) return KD_DEFAULT_DOUBLE_MS;
    if (ms < KD_MIN_DOUBLE_MS) return KD_MIN_DOUBLE_MS;
    if (ms > KD_MAX_DOUBLE_MS) return KD_MAX_DOUBLE_MS;
    return (uint32_t)ms;
}

static inline kd_stage_t kd_stage_for_active(kd_state_t st) {
    if (st == KD_STATE_LONG_ACTIVE) return KD_STAGE_LONG;
    if (st == KD_STATE_DOUBLE_ACTIVE) return KD_STAGE_DOUBLE;
    return KD_STAGE_SHORT;
}

static inline void kd_push_emit(kd_emit_t *out, int *n_out, int max_out,
                                const kd_entry_t *e, kd_stage_t stage,
                                kd_out_action_t action, uint64_t ts_ms) {
    if (!out || !n_out || *n_out >= max_out) return;
    kd_emit_t *m = &out[(*n_out)++];
    memset(m, 0, sizeof(*m));
    m->slot = e->slot;
    snprintf(m->key, sizeof(m->key), "%s", e->key);
    m->stage = stage;
    m->action = action;
    m->ts_ms = ts_ms;
    m->down_ts_ms = e->down_ts_ms;
    snprintf(m->ctx, sizeof(m->ctx), "%s", e->ctx);
}

static inline kd_entry_t *kd_find_entry(kd_table_t *tbl, uint8_t slot, const char *key) {
    for (int i = 0; i < KD_MAX_SLOTS; i++) {
        if (tbl->entries[i].in_use && tbl->entries[i].slot == slot &&
            strcmp(tbl->entries[i].key, key) == 0) {
            return &tbl->entries[i];
        }
    }
    return NULL;
}

static inline kd_entry_t *kd_alloc_entry(kd_table_t *tbl) {
    int oldest = 0;
    for (int i = 0; i < KD_MAX_SLOTS; i++) {
        if (!tbl->entries[i].in_use) return &tbl->entries[i];
        if (tbl->entries[i].last_frame_ts_ms < tbl->entries[oldest].last_frame_ts_ms) oldest = i;
    }
    return &tbl->entries[oldest];
}

static inline int kd_on_event(kd_table_t *tbl, uint8_t slot, const char *key, kd_ev_t ev,
                              int has_long, int has_double, uint32_t long_ms, uint32_t double_ms,
                              uint64_t now_ms, const char *ctx, kd_emit_t *out, int max_out) {
    if (!tbl || !key || !key[0]) return 0;
    int n_out = 0;
    kd_entry_t *e = kd_find_entry(tbl, slot, key);

    if (ev == KD_EV_PRESS) {
        /* Flush any OTHER key on this slot waiting for a 2nd press so ordering stays chronological */
        for (int i = 0; i < KD_MAX_SLOTS; i++) {
            kd_entry_t *other = &tbl->entries[i];
            if (other->in_use && other->slot == slot && other->state == KD_STATE_WAIT_SECOND &&
                strcmp(other->key, key) != 0) {
                kd_push_emit(out, &n_out, max_out, other, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
                other->in_use = 0;
                other->state = KD_STATE_IDLE;
            }
        }
        if (e && e->state == KD_STATE_WAIT_SECOND) {
            if (now_ms >= e->release_ts_ms && (now_ms - e->release_ts_ms) <= e->double_ms) {
                e->state = KD_STATE_DOUBLE_ACTIVE;
                e->down_ts_ms = now_ms;
                e->last_frame_ts_ms = now_ms;
                if (ctx && ctx[0]) snprintf(e->ctx, sizeof(e->ctx), "%s", ctx);
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_DOUBLE, KD_OUT_PRESS, now_ms);
                return n_out;
            }
            kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
            e->in_use = 0;
            e->state = KD_STATE_IDLE;
            e = NULL;
        } else if (e && (e->state == KD_STATE_SHORT_ACTIVE || e->state == KD_STATE_LONG_ACTIVE ||
                         e->state == KD_STATE_DOUBLE_ACTIVE || e->state == KD_STATE_PENDING_PRESS)) {
            /* Previous release was never received: drop old hold state without emitting release */
            e->in_use = 0;
            e->state = KD_STATE_IDLE;
            e = NULL;
        }

        if (!e) {
            e = kd_alloc_entry(tbl);
            if (e->in_use && e->state == KD_STATE_WAIT_SECOND) {
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
            }
        }
        memset(e, 0, sizeof(*e));
        e->in_use = 1;
        e->slot = slot;
        snprintf(e->key, sizeof(e->key), "%s", key);
        e->has_long = has_long ? 1 : 0;
        e->has_double = has_double ? 1 : 0;
        e->long_ms = kd_clamp_long_ms((int)long_ms);
        e->double_ms = kd_clamp_double_ms((int)double_ms);
        e->down_ts_ms = now_ms;
        e->last_frame_ts_ms = now_ms;
        if (ctx && ctx[0]) snprintf(e->ctx, sizeof(e->ctx), "%s", ctx);

        if (!e->has_long && !e->has_double) {
            e->state = KD_STATE_SHORT_ACTIVE;
            kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_PRESS, now_ms);
        } else {
            e->state = KD_STATE_PENDING_PRESS;
        }
        return n_out;
    }

    if (ev == KD_EV_HOLD) {
        if (!e || e->state == KD_STATE_IDLE || e->state == KD_STATE_WAIT_SECOND) {
            if (!has_long && !has_double) {
                /* Orphan hold (missed press): treat as press on fast-path keys */
                if (!e) {
                    e = kd_alloc_entry(tbl);
                    if (e->in_use && e->state == KD_STATE_WAIT_SECOND) {
                        kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
                    }
                }
                memset(e, 0, sizeof(*e));
                e->in_use = 1;
                e->slot = slot;
                snprintf(e->key, sizeof(e->key), "%s", key);
                e->state = KD_STATE_SHORT_ACTIVE;
                e->down_ts_ms = now_ms;
                e->last_frame_ts_ms = now_ms;
                if (ctx && ctx[0]) snprintf(e->ctx, sizeof(e->ctx), "%s", ctx);
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_PRESS, now_ms);
            }
            return n_out;
        }
        e->last_frame_ts_ms = now_ms;
        if (e->state == KD_STATE_SHORT_ACTIVE || e->state == KD_STATE_LONG_ACTIVE ||
            e->state == KD_STATE_DOUBLE_ACTIVE) {
            kd_push_emit(out, &n_out, max_out, e, kd_stage_for_active(e->state), KD_OUT_HOLD, now_ms);
        } else if (e->state == KD_STATE_PENDING_PRESS) {
            if (e->has_long && now_ms >= e->down_ts_ms && (now_ms - e->down_ts_ms) >= e->long_ms) {
                e->state = KD_STATE_LONG_ACTIVE;
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_LONG, KD_OUT_PRESS, now_ms);
            }
        }
        return n_out;
    }

    /* KD_EV_RELEASE */
    if (!e || e->state == KD_STATE_IDLE) return 0;
    if (e->state == KD_STATE_SHORT_ACTIVE || e->state == KD_STATE_LONG_ACTIVE ||
        e->state == KD_STATE_DOUBLE_ACTIVE) {
        kd_push_emit(out, &n_out, max_out, e, kd_stage_for_active(e->state), KD_OUT_RELEASE, now_ms);
        e->in_use = 0;
        e->state = KD_STATE_IDLE;
        return n_out;
    }
    if (e->state == KD_STATE_PENDING_PRESS) {
        if (e->has_long && now_ms >= e->down_ts_ms && (now_ms - e->down_ts_ms) >= e->long_ms) {
            kd_push_emit(out, &n_out, max_out, e, KD_STAGE_LONG, KD_OUT_TAP, now_ms);
            e->in_use = 0;
            e->state = KD_STATE_IDLE;
        } else if (e->has_double) {
            e->state = KD_STATE_WAIT_SECOND;
            e->release_ts_ms = now_ms;
            e->last_frame_ts_ms = now_ms;
        } else {
            kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
            e->in_use = 0;
            e->state = KD_STATE_IDLE;
        }
    }
    return n_out;
}

static inline int kd_tick(kd_table_t *tbl, uint64_t now_ms, kd_emit_t *out, int max_out) {
    if (!tbl) return 0;
    int n_out = 0;
    for (int i = 0; i < KD_MAX_SLOTS; i++) {
        kd_entry_t *e = &tbl->entries[i];
        if (!e->in_use) continue;
        if (e->state == KD_STATE_PENDING_PRESS) {
            if (e->has_long && now_ms >= e->down_ts_ms && (now_ms - e->down_ts_ms) >= e->long_ms) {
                e->state = KD_STATE_LONG_ACTIVE;
                e->last_frame_ts_ms = now_ms;
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_LONG, KD_OUT_PRESS, now_ms);
            } else if (now_ms >= e->last_frame_ts_ms && (now_ms - e->last_frame_ts_ms) >= KD_STALE_MS) {
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
                e->in_use = 0;
                e->state = KD_STATE_IDLE;
            }
        } else if (e->state == KD_STATE_WAIT_SECOND) {
            if (now_ms >= e->release_ts_ms && (now_ms - e->release_ts_ms) >= e->double_ms) {
                kd_push_emit(out, &n_out, max_out, e, KD_STAGE_SHORT, KD_OUT_TAP, now_ms);
                e->in_use = 0;
                e->state = KD_STATE_IDLE;
            }
        } else if (e->state == KD_STATE_SHORT_ACTIVE || e->state == KD_STATE_LONG_ACTIVE ||
                   e->state == KD_STATE_DOUBLE_ACTIVE) {
            if (now_ms >= e->last_frame_ts_ms && (now_ms - e->last_frame_ts_ms) >= KD_STALE_ACTIVE_MS) {
                kd_push_emit(out, &n_out, max_out, e, kd_stage_for_active(e->state), KD_OUT_RELEASE, now_ms);
                e->in_use = 0;
                e->state = KD_STATE_IDLE;
            }
        }
    }
    return n_out;
}

static inline int kd_has_pending(const kd_table_t *tbl) {
    if (!tbl) return 0;
    for (int i = 0; i < KD_MAX_SLOTS; i++) {
        const kd_entry_t *e = &tbl->entries[i];
        if (e->in_use && (e->state == KD_STATE_PENDING_PRESS || e->state == KD_STATE_WAIT_SECOND)) return 1;
    }
    return 0;
}

#endif /* KEY_DISAMBIG_H */
