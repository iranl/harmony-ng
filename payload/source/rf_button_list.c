#include "rf_button_list.h"
#include "rf_proto.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static void put(rf_button_entry_t *e, const char *ctx, const char *label, uint8_t ctype, uint8_t atype, int idx) {
    memset(e, 0, sizeof(*e));
    snprintf(e->ctx, sizeof(e->ctx), "%s", ctx ? ctx : "-1");
    snprintf(e->label, sizeof(e->label), "%s", label ? label : "Button");
    e->ctype = ctype;
    e->atype = atype;
    e->idx = (uint8_t)(idx < 0 ? 0 : (idx > 255 ? 255 : idx));
}

/* {"action": "sleep_timer"} without valid minutes: the remote's Sleep Timer screen */
static int is_sleep_menu(const cJSON *b) {
    const cJSON *ja = cJSON_GetObjectItemCaseSensitive(b, "action");
    return cJSON_IsString(ja) && strcmp(ja->valuestring, "sleep_timer") == 0 && rf_sleep_binding_minutes(b) < 0;
}

/* What a hard key of an activity's map does, as dispatch_remote_button() reads it: 0x02 start
 * (target: the activity started), 0x03 stop (target "-1"), 0x04 Help (target: the activity it is
 * in), 0 anything else. The spellings it accepts for the same key (rf_keymap.c): change_activity /
 * poweroff, and the target in activityId or targetActivity, else deviceId or targetDevice. */
static uint8_t key_binding(const cJSON *b, const char *ctx, const char **target) {
    /* "type" when there is no "action" */
    const cJSON *ja = cJSON_GetObjectItemCaseSensitive(b, "action");
    if (!ja) ja = cJSON_GetObjectItemCaseSensitive(b, "type");
    const char *action = cJSON_IsString(ja) ? ja->valuestring : "device_cmd";
    if (strcmp(action, "activity_start") == 0 || strcmp(action, "change_activity") == 0) {
        const cJSON *jdev = cJSON_GetObjectItemCaseSensitive(b, "deviceId");
        if (!jdev) jdev = cJSON_GetObjectItemCaseSensitive(b, "targetDevice");
        const cJSON *jid = cJSON_GetObjectItemCaseSensitive(b, "activityId");
        if (!jid) jid = cJSON_GetObjectItemCaseSensitive(b, "targetActivity");
        if (!cJSON_IsString(jid)) jid = jdev;
        *target = cJSON_IsString(jid) ? jid->valuestring : ctx;
        return 0x02;
    }
    if (strcmp(action, "activity_stop") == 0 || strcmp(action, "poweroff") == 0) {
        *target = "-1";
        return 0x03;
    }
    if (strcmp(action, "help") == 0) {
        *target = ctx;
        return 0x04;
    }
    *target = "";
    return 0;
}

/* An activity of the map binds the key name to something other than (atype, target). The remote
 * matches its start and stop keys by name in every activity (remote_input.c remote_key_trigger()),
 * so such a key stays on the Hub, which maps the raw key per activity. */
static int bound_otherwise(const cJSON *acts_map, const char *name, uint8_t atype, const char *target) {
    const cJSON *act = NULL;
    cJSON_ArrayForEach(act, acts_map) {
        if (!cJSON_IsObject(act)) continue;
        const char *ctx = act->string ? act->string : "-1";
        const cJSON *b = NULL;
        cJSON_ArrayForEach(b, act) {
            if (!b->string || !cJSON_IsObject(b) || strcasecmp(b->string, name) != 0) continue;
            const char *t = "";
            uint8_t at = key_binding(b, ctx, &t);
            if (at != atype || strcmp(t, target) != 0) return 1;
        }
    }
    return 0;
}

/* The map object a key falls back to in an activity that does not map it, when the map names one
 * (rf_keymap.c fallback_activity_obj): "-1", else "default" */
static const cJSON *fallback_obj(const cJSON *acts_map) {
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(acts_map, "-1");
    return f ? f : cJSON_GetObjectItemCaseSensitive(acts_map, "default");
}

/* The entry the Hub's key lookup falls back to for a key the running activity does not bind, and
 * with no activity running (rf_keymap.c fallback_activity_obj()): fallback_obj(), else the one
 * activity of the map that binds anything. NULL when there is none. */
static const cJSON *fallback_entry(const cJSON *acts_map) {
    const cJSON *o = fallback_obj(acts_map);
    if (o) return cJSON_IsObject(o) ? o : NULL;
    const cJSON *only = NULL, *c = NULL;
    int n = 0;
    cJSON_ArrayForEach(c, acts_map) {
        if (!cJSON_IsObject(c) || !c->child) continue;
        only = c;
        n++;
    }
    return n == 1 ? only : NULL;
}

/* The remote's own stop key (remote_config.c init_act_triggers()) and the Hub's Off
 * (rf_keymap.c): both stop the activity in every activity, whatever the map says */
static int is_off_key(const char *name) {
    return strcasecmp(name, "PwrOff") == 0 || strcasecmp(name, "PowerOffActivity") == 0;
}

int rf_build_button_list(const cJSON *acts_map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu) {
    return rf_build_button_list_ex(acts_map, out, max, help_keys, sleep_menu, NULL, 0);
}

int rf_build_button_list_ex(const cJSON *acts_map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu,
                            const char *const *act_ids, int n_act_ids) {
    if (!out || max <= 0) return 0;
    rf_button_entry_t trig[RF_BUTTON_TRIGGERS_MAX + 1];
    int nt = 0, n = 0;
    int has_pwroff = 0;
    const int maps = acts_map && cJSON_IsObject(acts_map);
    const cJSON *fb = maps ? fallback_entry(acts_map) : NULL;
    const cJSON *act = NULL;

    /* Hard keys that start or stop an activity, from every activity, collected first so the
     * on-screen buttons cannot push them out */
    if (maps) {
        cJSON_ArrayForEach(act, acts_map) {
            if (!cJSON_IsObject(act)) continue;
            const char *ctx = act->string ? act->string : "-1";
            int hidx = 0;
            const cJSON *b = NULL;
            cJSON_ArrayForEach(b, act) {
                const char *name = b->string;
                if (!name || !cJSON_IsObject(b) || strcmp(name, "screen_buttons") == 0) continue;
                int pos = hidx++;
                if (strcasecmp(name, "PwrOff") == 0 || strcasecmp(name, "PowerOffActivity") == 0) has_pwroff = 1;
                if (nt >= RF_BUTTON_TRIGGERS_MAX) continue;
                const char *target = "";
                uint8_t at = key_binding(b, ctx, &target);
                if (at == 0x02 || at == 0x03) {
                    /* The remote matches the key by name in every activity, and the Hub maps the
                     * raw key of an activity that does not bind it with the fallback entry: sent
                     * from the fallback entry only, when no activity binds the name otherwise */
                    if ((act == fb || is_off_key(name)) && !bound_otherwise(acts_map, name, at, target))
                        put(&trig[nt++], target, name, 0x00, at, pos);
                } else if (at == 0x04 && help_keys) {
                    put(&trig[nt++], ctx, name, 0x00, 0x04, pos);
                }
            }
        }

        /* Sleep Timer keys only in the room the start/stop and Help keys leave: one in the
         * fallback layout can take a slot per activity, and must not push those keys out */
        if (sleep_menu) {
            const cJSON *sleep_fb = act_ids ? fallback_obj(acts_map) : NULL;
            cJSON_ArrayForEach(act, acts_map) {
                if (!cJSON_IsObject(act)) continue;
                const char *ctx = act->string ? act->string : "-1";
                int hidx = 0;
                const cJSON *b = NULL;
                cJSON_ArrayForEach(b, act) {
                    const char *name = b->string;
                    if (!name || !cJSON_IsObject(b) || strcmp(name, "screen_buttons") == 0) continue;
                    int pos = hidx++;
                    if (!is_sleep_menu(b)) continue;
                    if (act == sleep_fb) {
                        /* A key of the fallback layout: the remote matches the Sleep Timer key
                         * of the running activity only, so it gets one entry per activity that
                         * does not map the key itself, as the Hub resolves it */
                        for (int i = 0; i < n_act_ids && nt < RF_BUTTON_TRIGGERS_MAX; i++) {
                            const cJSON *own = cJSON_GetObjectItemCaseSensitive(acts_map, act_ids[i]);
                            if (own && cJSON_GetObjectItemCaseSensitive(own, name)) continue;
                            put(&trig[nt++], act_ids[i], name, 0x00, RF_ATYPE_SLEEP_MENU, pos);
                        }
                    } else if (nt < RF_BUTTON_TRIGGERS_MAX) {
                        put(&trig[nt++], ctx, name, 0x00, RF_ATYPE_SLEEP_MENU, pos);
                    }
                }
            }
        }
    }
    /* Without a PwrOff mapping anywhere, PwrOff stops the activity */
    if (!has_pwroff) put(&trig[nt++], "-1", "PwrOff", 0x00, 0x03, 0);
    if (nt > max) nt = max;
    /* The start/stop keys go first: a remote with an older firmware keeps only the first 48
     * entries (the order means nothing else to the remote) */
    memcpy(out, trig, (size_t)nt * sizeof(trig[0]));
    n = nt;

    /* On-screen buttons of every activity, in the room the start/stop keys leave */
    if (maps) {
        cJSON_ArrayForEach(act, acts_map) {
            if (!cJSON_IsObject(act)) continue;
            const char *ctx = act->string ? act->string : "-1";
            const cJSON *sbtns = cJSON_GetObjectItemCaseSensitive(act, "screen_buttons");
            if (!cJSON_IsArray(sbtns)) continue;
            int sidx = 0;
            const cJSON *b = NULL;
            cJSON_ArrayForEach(b, sbtns) {
                if (!cJSON_IsObject(b)) continue;
                if (n >= max) break;
                const cJSON *jl = cJSON_GetObjectItemCaseSensitive(b, "label");
                put(&out[n], ctx, cJSON_IsString(jl) ? jl->valuestring : "Button", 0x01,
                    sleep_menu && is_sleep_menu(b) ? RF_ATYPE_SLEEP_MENU : 0x01, sidx++);
                const cJSON *ji = cJSON_GetObjectItemCaseSensitive(b, "icon");
                if (cJSON_IsString(ji)) snprintf(out[n].icon, sizeof(out[n].icon), "%s", ji->valuestring);
                n++;
            }
        }
    }
    return n;
}
