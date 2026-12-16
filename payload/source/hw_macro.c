#define _GNU_SOURCE
#include "hw_macro.h"
#include "hw_action.h"
#include "net_device.h"
#include "config_sanitize.h"
#include "plugin_ipc.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int is_delay;
    int stop_on_error;
    uint32_t delay_ms;
    uint32_t hold_ms;
    char command_id[32];
    char command[128];
    char transport[16];
    char plugin[64];
} macro_step_t;

/* Who started the macro, for its Home Assistant steps (docs/API.md 12.1, 12.4): the route and
 * the broker login decide the refusals, the origin and slot go into the frame. Kept with the
 * running macro, as its steps are sent later by the main loop, where no caller's context is. */
typedef struct {
    int origin;
    int route;
    int slot;
    int mqtt_login;
} macro_caller_t;

typedef struct {
    int active;
    uint32_t gen;
    macro_caller_t caller;
    char device_id[64];
    char macro_id[32];
    int step_count;
    int step_idx;
    int waiting_delay;
    uint64_t wait_until_ms;
    int waiting_reply;
    char reply_req_id[PLUGIN_IPC_REQ_ID_MAX];
    uint64_t reply_until_ms;
    hw_hold_t hold;
    macro_step_t steps[HW_MACRO_MAX_STEPS];
} macro_slot_t;

static pthread_mutex_t s_macro_lock = PTHREAD_MUTEX_INITIALIZER;
static macro_slot_t s_slots[HW_MACRO_MAX_ACTIVE];
static uint32_t s_next_gen = 1;
static int (*s_mqtt_login)(void);

void hw_macro_set_mqtt_login(int (*fn)(void)) {
    s_mqtt_login = fn;
}

/* The context of the thread that starts the macro (none: the API) */
static void caller_take(macro_caller_t *c) {
    const ha_send_ctx_t *x = g_ha_ctx;
    c->origin = x ? x->origin : HA_ORIGIN_API;
    c->route = x ? x->route : HA_ORIGIN_API;
    c->slot = x ? x->slot : 0;
    c->mqtt_login = x ? x->mqtt_login : 0;
}

/* A step is sent with the context of whoever started the macro: no value (a macro step has
 * none), never waited for. Over MQTT the broker login counts when the step goes out, as for a
 * queued job (hub_mqtt.c). Give the returned context back with ha_ctx_pop(). */
static ha_send_ctx_t *caller_push(const macro_caller_t *c, ha_send_ctx_t *ctx) {
    ha_ctx_init(ctx, c->origin);
    ctx->route = c->route;
    ctx->slot = c->slot;
    ctx->mqtt_login = c->route == HA_ORIGIN_MQTT && (s_mqtt_login ? s_mqtt_login() : c->mqtt_login);
    return ha_ctx_push(ctx);
}

static void hold_release_as(hw_hold_t *h, const macro_caller_t *c) {
    ha_send_ctx_t ctx;
    ha_send_ctx_t *prev = caller_push(c, &ctx);
    hw_hold_release(h);
    ha_ctx_pop(prev);
}

static int copy_str_field(const cJSON *o, const char *k, char *out, size_t sz) {
    if (!out || !sz) return 0;
    out[0] = '\0';
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsString(j) && j->valuestring && j->valuestring[0]) {
        snprintf(out, sz, "%s", j->valuestring);
        return 1;
    }
    return 0;
}

int hw_macro_start(const char *device_id, const cJSON *macro_cmd) {
    if (!device_id || !device_id[0] || !macro_cmd || !device_command_is_macro(macro_cmd)) return -1;
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(macro_cmd, "macroSteps");
    if (!cJSON_IsArray(ms) || cJSON_GetArraySize(ms) <= 0) return -1;

    macro_slot_t next;
    memset(&next, 0, sizeof(next));
    snprintf(next.device_id, sizeof(next.device_id), "%s", device_id);
    copy_str_field(macro_cmd, "id", next.macro_id, sizeof(next.macro_id));
    caller_take(&next.caller);

    const cJSON *s = NULL;
    cJSON_ArrayForEach(s, ms) {
        if (!cJSON_IsObject(s)) continue;
        if (next.step_count >= HW_MACRO_MAX_STEPS) break;
        macro_step_t *st = &next.steps[next.step_count];
        const char *tstr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "type"));
        const cJSON *jd = cJSON_GetObjectItemCaseSensitive(s, "delay");
        int dval = 0;
        if (cJSON_IsNumber(jd)) {
            if (jd->valuedouble >= (double)STEP_DELAY_MAX_MS) dval = STEP_DELAY_MAX_MS;
            else if (jd->valuedouble > 0.0) dval = (int)jd->valuedouble;
        }

        if ((tstr && strcasecmp(tstr, "delay") == 0) ||
            (!cJSON_GetObjectItemCaseSensitive(s, "commandId") &&
             !cJSON_GetObjectItemCaseSensitive(s, "command") && dval > 0)) {
            st->is_delay = 1;
            st->delay_ms = (uint32_t)(dval > 0 ? dval : 500);
            next.step_count++;
            continue;
        }
        copy_str_field(s, "commandId", st->command_id, sizeof(st->command_id));
        copy_str_field(s, "command", st->command, sizeof(st->command));
        if (!st->command_id[0] && !st->command[0]) continue;
        copy_str_field(s, "transport", st->transport, sizeof(st->transport));
        copy_str_field(s, "plugin", st->plugin, sizeof(st->plugin));
        if (strcasecmp(st->transport, "macro") == 0) continue; /* never recurse */
        const cJSON *jh = cJSON_GetObjectItemCaseSensitive(s, "hold");
        int hval = 0;
        if (cJSON_IsNumber(jh)) {
            if (jh->valuedouble >= (double)HW_HOLD_MAX_MS) hval = HW_HOLD_MAX_MS;
            else if (jh->valuedouble > 0.0) hval = (int)jh->valuedouble;
        }
        st->hold_ms = hw_hold_clamp_ms(hval);
        st->stop_on_error = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "stopOnError")) ? 1 : 0;
        next.step_count++;
    }
    if (next.step_count == 0) return -1;

    hw_hold_t old_hold;
    memset(&old_hold, 0, sizeof(old_hold));
    macro_caller_t old_caller = next.caller;

    pthread_mutex_lock(&s_macro_lock);
    int idx = -1;
    /* Replace an active instance of the same macro, else pick a free slot */
    for (int i = 0; i < HW_MACRO_MAX_ACTIVE; i++) {
        if (s_slots[i].active &&
            strcmp(s_slots[i].device_id, next.device_id) == 0 &&
            next.macro_id[0] && strcmp(s_slots[i].macro_id, next.macro_id) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        for (int i = 0; i < HW_MACRO_MAX_ACTIVE; i++) {
            if (!s_slots[i].active) { idx = i; break; }
        }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&s_macro_lock);
        return -1;
    }
    if (s_slots[idx].active && s_slots[idx].hold.active) {
        old_hold = s_slots[idx].hold;
        old_caller = s_slots[idx].caller;
    }
    next.active = 1;
    next.gen = s_next_gen++;
    s_slots[idx] = next;
    pthread_mutex_unlock(&s_macro_lock);

    if (old_hold.active) hold_release_as(&old_hold, &old_caller);
    return 0;
}

void hw_macro_tick(void) {
    uint64_t now = hw_hold_now_ms();

    for (int i = 0; i < HW_MACRO_MAX_ACTIVE; i++) {
        for (;;) {
            pthread_mutex_lock(&s_macro_lock);
            macro_slot_t *sl = &s_slots[i];
            if (!sl->active) {
                pthread_mutex_unlock(&s_macro_lock);
                break;
            }
            uint32_t gen = sl->gen;
            macro_caller_t caller = sl->caller;
            ha_send_ctx_t hctx;

            /* 1. Active step hold: copy hold state and tick outside lock */
            if (sl->hold.active) {
                hw_hold_t h = sl->hold;
                pthread_mutex_unlock(&s_macro_lock);

                ha_send_ctx_t *hprev = caller_push(&caller, &hctx);
                int still = hw_hold_tick(&h, now);
                ha_ctx_pop(hprev);
                pthread_mutex_lock(&s_macro_lock);
                if (sl->active && sl->gen == gen) {
                    sl->hold = h;
                    if (!still) sl->step_idx++;
                }
                pthread_mutex_unlock(&s_macro_lock);
                if (still) break;
                now = hw_hold_now_ms();
                continue;
            }

            /* 2. Active plugin reply wait (stopOnError step) */
            if (sl->waiting_reply) {
                char req_id[PLUGIN_IPC_REQ_ID_MAX];
                uint64_t until_ms = sl->reply_until_ms;
                snprintf(req_id, sizeof(req_id), "%s", sl->reply_req_id);
                pthread_mutex_unlock(&s_macro_lock);

                plugin_ipc_poll();
                int ok = 1;
                int rc = plugin_ipc_wait_reply(req_id, 0, &ok, NULL, 0);
                now = hw_hold_now_ms();

                pthread_mutex_lock(&s_macro_lock);
                if (!sl->active || sl->gen != gen) {
                    pthread_mutex_unlock(&s_macro_lock);
                    break;
                }
                if (rc == 0) {
                    sl->waiting_reply = 0;
                    sl->reply_req_id[0] = '\0';
                    if (!ok) {
                        sl->active = 0;
                        pthread_mutex_unlock(&s_macro_lock);
                        break;
                    }
                    sl->step_idx++;
                    pthread_mutex_unlock(&s_macro_lock);
                    continue;
                }
                if (now >= until_ms) {
                    sl->waiting_reply = 0;
                    sl->reply_req_id[0] = '\0';
                    sl->step_idx++;
                    pthread_mutex_unlock(&s_macro_lock);
                    continue;
                }
                pthread_mutex_unlock(&s_macro_lock);
                break;
            }

            /* 3. Active delay step */
            if (sl->waiting_delay) {
                if (now < sl->wait_until_ms) {
                    pthread_mutex_unlock(&s_macro_lock);
                    break;
                }
                sl->waiting_delay = 0;
                sl->step_idx++;
                pthread_mutex_unlock(&s_macro_lock);
                continue;
            }

            /* 3. Finished */
            if (sl->step_idx >= sl->step_count) {
                sl->active = 0;
                pthread_mutex_unlock(&s_macro_lock);
                break;
            }

            macro_step_t st = sl->steps[sl->step_idx];
            char dev_id[64];
            snprintf(dev_id, sizeof(dev_id), "%s", sl->device_id);

            if (st.is_delay) {
                sl->waiting_delay = 1;
                sl->wait_until_ms = now + st.delay_ms;
                pthread_mutex_unlock(&s_macro_lock);
                break;
            }
            pthread_mutex_unlock(&s_macro_lock);

            /* 4. Execute command step outside s_macro_lock */
            const char *cid = st.command_id[0] ? st.command_id : NULL;
            const char *cmd = st.command[0] ? st.command : NULL;
            const char *tr = st.transport[0] ? st.transport : NULL;
            const char *plug = st.plugin[0] ? st.plugin : NULL;

            if (st.hold_ms > 0) {
                hw_hold_t h;
                memset(&h, 0, sizeof(h));
                ha_send_ctx_t *hprev = caller_push(&caller, &hctx);
                int rc = hw_hold_press_ref(&h, dev_id, 0, cid, cmd, tr, plug, st.hold_ms, now);
                ha_ctx_pop(hprev);
                pthread_mutex_lock(&s_macro_lock);
                if (sl->active && sl->gen == gen) {
                    if (rc == 0 && h.active) {
                        sl->hold = h;
                    } else {
                        sl->step_idx++;
                    }
                } else if (rc == 0 && h.active) {
                    pthread_mutex_unlock(&s_macro_lock);
                    hold_release_as(&h, &caller);
                    break;
                }
                pthread_mutex_unlock(&s_macro_lock);
                if (rc == 0 && h.active) break;
                now = hw_hold_now_ms();
            } else if (st.stop_on_error) {
                char req_id[PLUGIN_IPC_REQ_ID_MAX] = "";
                plugin_ipc_track_begin();
                hw_device_command_send_ref(dev_id, 0, cid, cmd, tr, plug, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
                plugin_ipc_track_end();
                hw_plugin_last_req_id(req_id, sizeof(req_id));
                if (req_id[0]) {
                    plugin_ipc_poll();
                    int ok = 1;
                    int rc = plugin_ipc_wait_reply(req_id, 0, &ok, NULL, 0);
                    now = hw_hold_now_ms();
                    pthread_mutex_lock(&s_macro_lock);
                    if (sl->active && sl->gen == gen) {
                        if (rc == 0) {
                            if (!ok) sl->active = 0;
                            else sl->step_idx++;
                        } else {
                            sl->waiting_reply = 1;
                            snprintf(sl->reply_req_id, sizeof(sl->reply_req_id), "%s", req_id);
                            sl->reply_until_ms = now + 1000;
                        }
                    }
                    int wait_more = (sl->active && sl->gen == gen && sl->waiting_reply);
                    pthread_mutex_unlock(&s_macro_lock);
                    if (wait_more) break;
                } else {
                    pthread_mutex_lock(&s_macro_lock);
                    if (sl->active && sl->gen == gen) sl->step_idx++;
                    pthread_mutex_unlock(&s_macro_lock);
                    now = hw_hold_now_ms();
                }
            } else {
                ha_send_ctx_t *hprev = caller_push(&caller, &hctx);
                hw_device_command_send_ref(dev_id, 0, cid, cmd, tr, plug, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
                ha_ctx_pop(hprev);
                pthread_mutex_lock(&s_macro_lock);
                if (sl->active && sl->gen == gen) sl->step_idx++;
                pthread_mutex_unlock(&s_macro_lock);
                now = hw_hold_now_ms();
            }
        }
    }
}

static void hw_macro_cancel_matching(const char *device_id) {
    hw_hold_t holds[HW_MACRO_MAX_ACTIVE];
    macro_caller_t callers[HW_MACRO_MAX_ACTIVE];
    int nh = 0;

    pthread_mutex_lock(&s_macro_lock);
    for (int i = 0; i < HW_MACRO_MAX_ACTIVE; i++) {
        if (s_slots[i].active &&
            (!device_id || strcmp(s_slots[i].device_id, device_id) == 0)) {
            if (s_slots[i].hold.active) {
                callers[nh] = s_slots[i].caller;
                holds[nh++] = s_slots[i].hold;
            }
            s_slots[i].active = 0;
            s_slots[i].hold.active = 0;
        }
    }
    pthread_mutex_unlock(&s_macro_lock);

    for (int i = 0; i < nh; i++) {
        hold_release_as(&holds[i], &callers[i]);
    }
}

void hw_macro_cancel_all(void) {
    hw_macro_cancel_matching(NULL);
}

void hw_macro_cancel_device(const char *device_id) {
    if (!device_id || !device_id[0]) return;
    hw_macro_cancel_matching(device_id);
}

int hw_macro_active_count(void) {
    int n = 0;
    pthread_mutex_lock(&s_macro_lock);
    for (int i = 0; i < HW_MACRO_MAX_ACTIVE; i++) {
        if (s_slots[i].active) n++;
    }
    pthread_mutex_unlock(&s_macro_lock);
    return n;
}
