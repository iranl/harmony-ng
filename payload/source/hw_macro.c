#define _GNU_SOURCE
#include "hw_macro.h"
#include "hw_action.h"
#include "net_device.h"
#include "config_sanitize.h"
#include "plugin_ipc.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How long a stopOnError step waits for the plugin's reply, as "wait" of POST /api/ir-send */
#define MACRO_REPLY_WAIT_MS 2000

typedef hw_macro_step_t macro_step_t;

/* Who started the macro, for its Home Assistant steps (docs/API.md 12.1, 12.4): the route and
 * the broker login decide the refusals, the origin and slot go into the frame. Kept with the
 * running macro, as its steps are sent later by the main loop, where no caller's context is. */
typedef struct {
    int origin;
    int route;
    int slot;
    int mqtt_login;
    /* for the steps' device_command events (docs/API.md 14.2) */
    int step;
    char button[64];
    char activity[32];
    char request_id[65];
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
    int waiting_reply; /* a stopOnError step went out, its plugin's reply is outstanding */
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
    c->step = x ? x->step : 0;
    utf8_copy(c->button, sizeof(c->button), x ? x->button : NULL);
    utf8_copy(c->activity, sizeof(c->activity), x ? x->activity : NULL);
    utf8_copy(c->request_id, sizeof(c->request_id), x ? x->request_id : NULL);
}

/* A step is sent with the context of whoever started the macro: no value (a macro step has
 * none), never waited for. Over MQTT the broker login counts when the step goes out, as for a
 * queued job (hub_mqtt.c). Give the returned context back with ha_ctx_pop(). */
static ha_send_ctx_t *caller_push(const macro_caller_t *c, ha_send_ctx_t *ctx) {
    ha_ctx_init(ctx, c->origin);
    ctx->route = c->route;
    ctx->slot = c->slot;
    ctx->step = c->step;
    ctx->button = c->button;
    ctx->activity = c->activity;
    ctx->request_id = c->request_id;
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

int hw_macro_parse_steps(const cJSON *macro_cmd, hw_macro_step_t *out, int max) {
    if (!macro_cmd || !out || max <= 0 || !device_command_is_macro(macro_cmd)) return 0;
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(macro_cmd, "macroSteps");
    if (!cJSON_IsArray(ms)) return 0;
    int count = 0;
    const cJSON *s = NULL;
    cJSON_ArrayForEach(s, ms) {
        if (!cJSON_IsObject(s)) continue;
        if (count >= max) break;
        hw_macro_step_t *st = &out[count];
        memset(st, 0, sizeof(*st));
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
            count++;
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
        count++;
    }
    return count;
}

int hw_macro_start(const char *device_id, const cJSON *macro_cmd) {
    if (!device_id || !device_id[0] || !macro_cmd || !device_command_is_macro(macro_cmd)) return -1;

    macro_slot_t next;
    memset(&next, 0, sizeof(next));
    snprintf(next.device_id, sizeof(next.device_id), "%s", device_id);
    copy_str_field(macro_cmd, "id", next.macro_id, sizeof(next.macro_id));
    caller_take(&next.caller);
    next.step_count = hw_macro_parse_steps(macro_cmd, next.steps, HW_MACRO_MAX_STEPS);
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
    if (s_slots[idx].active) plugin_ipc_forget(s_slots[idx].reply_req_id);
    next.active = 1;
    next.gen = s_next_gen++;
    s_slots[idx] = next;
    pthread_mutex_unlock(&s_macro_lock);

    if (old_hold.active) hold_release_as(&old_hold, &old_caller);
    return 0;
}

/* A command step is out (a held one: released). Under s_macro_lock: the next step, or first the
 * reply of the plugin when the step has stopOnError and went to one. */
static void step_sent(macro_slot_t *sl, uint64_t now) {
    if (sl->reply_req_id[0]) {
        sl->waiting_reply = 1;
        sl->reply_until_ms = now + MACRO_REPLY_WAIT_MS;
    } else {
        sl->step_idx++;
    }
}

/* Under s_macro_lock: the plugin answered "ok": false to a stopOnError step */
static void stop_refused(macro_slot_t *sl, const char *reason) {
    sl->active = 0;
    printf("[!] Macro '%s' of device '%s' stopped at step %d: %s\n", sl->macro_id, sl->device_id,
           sl->step_idx + 1, reason[0] ? reason : "the plugin refused the command");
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
                /* the press of a stopOnError step: a refusal ends the hold too */
                int ok = 1;
                char reason[PLUGIN_IPC_REASON_MAX] = "";
                if (sl->reply_req_id[0] &&
                    plugin_ipc_check_reply(sl->reply_req_id, &ok, reason, sizeof(reason)) == 0) {
                    sl->reply_req_id[0] = '\0';
                    if (!ok) {
                        sl->hold.active = 0;
                        stop_refused(sl, reason);
                        pthread_mutex_unlock(&s_macro_lock);
                        hold_release_as(&h, &caller);
                        break;
                    }
                }
                pthread_mutex_unlock(&s_macro_lock);

                ha_send_ctx_t *hprev = caller_push(&caller, &hctx);
                int still = hw_hold_tick(&h, now);
                ha_ctx_pop(hprev);
                pthread_mutex_lock(&s_macro_lock);
                if (sl->active && sl->gen == gen) {
                    sl->hold = h;
                    if (!still) step_sent(sl, hw_hold_now_ms());
                }
                pthread_mutex_unlock(&s_macro_lock);
                if (still) break;
                now = hw_hold_now_ms();
                continue;
            }

            /* 2. A stopOnError step waits for its plugin's reply. Never blocks: the replies are
             * read by this thread's loop (plugin_ipc_poll() in hub_daemon.c) between two ticks */
            if (sl->waiting_reply) {
                int ok = 1;
                char reason[PLUGIN_IPC_REASON_MAX] = "";
                int rc = plugin_ipc_check_reply(sl->reply_req_id, &ok, reason, sizeof(reason));
                if (rc == 1 && now < sl->reply_until_ms) {
                    pthread_mutex_unlock(&s_macro_lock);
                    break;
                }
                /* no reply in time is no error: plugins without replies are supported */
                if (rc == 1) plugin_ipc_forget(sl->reply_req_id);
                sl->waiting_reply = 0;
                sl->reply_req_id[0] = '\0';
                if (rc == 0 && !ok) {
                    stop_refused(sl, reason);
                } else {
                    sl->step_idx++;
                }
                pthread_mutex_unlock(&s_macro_lock);
                continue;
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

            /* 4. Finished */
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

            /* 5. Execute command step outside s_macro_lock */
            const char *cid = st.command_id[0] ? st.command_id : NULL;
            const char *cmd = st.command[0] ? st.command : NULL;
            const char *tr = st.transport[0] ? st.transport : NULL;
            const char *plug = st.plugin[0] ? st.plugin : NULL;
            char req_id[PLUGIN_IPC_REQ_ID_MAX] = "";
            hw_hold_t h;
            memset(&h, 0, sizeof(h));

            if (st.stop_on_error) plugin_ipc_track_begin();
            ha_send_ctx_t *hprev = caller_push(&caller, &hctx);
            g_macro_step = 1;
            int rc = st.hold_ms > 0
                ? hw_hold_press_ref(&h, dev_id, 0, cid, cmd, tr, plug, st.hold_ms, now)
                : hw_device_command_send_ref(dev_id, 0, cid, cmd, tr, plug, HW_BTN_ACTION_TAP, HW_VALUE_NONE);
            g_macro_step = 0;
            ha_ctx_pop(hprev);
            if (st.stop_on_error) {
                plugin_ipc_track_end();
                hw_plugin_last_req_id(req_id, sizeof(req_id));
                if (rc != 0) {
                    plugin_ipc_forget(req_id);
                    req_id[0] = '\0';
                }
            }
            now = hw_hold_now_ms();

            pthread_mutex_lock(&s_macro_lock);
            if (!sl->active || sl->gen != gen) { /* cancelled or replaced meanwhile */
                pthread_mutex_unlock(&s_macro_lock);
                plugin_ipc_forget(req_id);
                if (h.active) hold_release_as(&h, &caller);
                break;
            }
            if (rc != 0 && st.stop_on_error) {
                sl->active = 0;
                printf("[!] Macro '%s' of device '%s' stopped at step %d: '%s' not sent (%d)\n", sl->macro_id,
                       sl->device_id, sl->step_idx + 1, cmd ? cmd : st.command_id, rc);
                pthread_mutex_unlock(&s_macro_lock);
                break;
            }
            snprintf(sl->reply_req_id, sizeof(sl->reply_req_id), "%s", req_id);
            if (h.active) sl->hold = h; /* its reply is looked at during the hold and after it */
            else step_sent(sl, now);
            int later = h.active || sl->waiting_reply;
            pthread_mutex_unlock(&s_macro_lock);
            if (later) break;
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
            plugin_ipc_forget(s_slots[i].reply_req_id);
            s_slots[i].reply_req_id[0] = '\0';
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
