#include "rf_button_list.h"
#include "rf_proto.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static uint8_t parse_btn_width(const cJSON *b) {
    const cJSON *jw = cJSON_GetObjectItemCaseSensitive(b, "width");
    if (cJSON_IsString(jw) && jw->valuestring) {
        const char *s = jw->valuestring;
        if (strncmp(s, "50", 2) == 0 || strcasecmp(s, "half") == 0) return RF_BTN_WIDTH_HALF;
        if (strncmp(s, "33", 2) == 0 || strcasecmp(s, "third") == 0) return RF_BTN_WIDTH_THIRD;
    } else if (cJSON_IsNumber(jw)) {
        int v = jw->valueint;
        if (v >= 40 && v < 80) return RF_BTN_WIDTH_HALF;
        if (v >= 20 && v < 40) return RF_BTN_WIDTH_THIRD;
        if (v == 1) return RF_BTN_WIDTH_HALF;
        if (v == 2) return RF_BTN_WIDTH_THIRD;
    }
    return RF_BTN_WIDTH_FULL;
}

static uint8_t is_bool_true(const cJSON *obj, const char *k1, const char *k2) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, k1);
    if (!v && k2) v = cJSON_GetObjectItemCaseSensitive(obj, k2);
    return (v && cJSON_IsTrue(v)) ? 1 : 0;
}

static void put(rf_button_entry_t *e, const char *ctx, const char *label, uint8_t ctype, uint8_t atype, int idx) {
    memset(e, 0, sizeof(*e));
    snprintf(e->ctx, sizeof(e->ctx), "%s", ctx ? ctx : "-1");
    rf_label_copy(e->label, sizeof(e->label), label ? label : "Button");
    e->ctype = ctype;
    e->atype = atype;
    e->idx = (uint8_t)(idx < 0 ? 0 : (idx > 255 ? 255 : idx));
}

/* The device and command an on-screen or favourite button sends ("deviceId", "command"), kept
 * so the Hub can show that command's reported state on the button (rf_cmdstate.h) */
static void put_target(rf_button_entry_t *e, const cJSON *b) {
    const cJSON *jd = cJSON_GetObjectItemCaseSensitive(b, "deviceId");
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(b, "command");
    if (cJSON_IsString(jd) && cJSON_IsString(jc) && jd->valuestring[0] && jc->valuestring[0] &&
        strlen(jd->valuestring) < sizeof(e->dev) && strlen(jc->valuestring) < sizeof(e->cmd)) {
        snprintf(e->dev, sizeof(e->dev), "%s", jd->valuestring);
        snprintf(e->cmd, sizeof(e->cmd), "%s", jc->valuestring);
    }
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

/* "devices" and "layers" are no activity in an older map whose activities are the top-level
 * entries (rf_keymap.c fallback_activity_obj()) */
static int is_map_section(const cJSON *map, const cJSON *acts, const char *name) {
    return acts == map && name && (strcmp(name, "devices") == 0 || strcmp(name, "layers") == 0);
}

static uint8_t has_long_or_double(const cJSON *b) {
    if (!b || !cJSON_IsObject(b)) return 0;
    const cJSON *lp = cJSON_GetObjectItemCaseSensitive(b, "longPress");
    const cJSON *dp = cJSON_GetObjectItemCaseSensitive(b, "doublePress");
    return (cJSON_IsObject(lp) || cJSON_IsObject(dp)) ? 1 : 0;
}

/* One layer or activity of the map binds the key name to something other than (atype, target),
 * or binds a longPress/doublePress on that key (which must be disambiguated by the Hub) */
static int owner_binds_otherwise(const cJSON *owner, const char *name, uint8_t atype, const char *target) {
    const char *ctx = owner->string ? owner->string : "-1";
    const cJSON *b = NULL;
    cJSON_ArrayForEach(b, owner) {
        if (!b->string || !cJSON_IsObject(b) || strcasecmp(b->string, name) != 0) continue;
        if (has_long_or_double(b)) return 1;
        const char *t = "";
        uint8_t at = key_binding(b, ctx, &t);
        if (at != atype || strcmp(t, target) != 0) return 1;
    }
    return 0;
}

/* A layer or an activity of the map binds the key name otherwise. Layers come first in the Hub's
 * lookup (rf_keymap.c), and any of them may be on when the key is pressed, which the remote cannot
 * know: so a layer binding the name otherwise keeps the key on the Hub as an activity's does. The
 * remote matches its start and stop keys by name in every activity (remote_input.c
 * remote_key_trigger()), so such a key stays on the Hub, which maps the raw key per activity. */
static int bound_otherwise(const cJSON *layers, const cJSON *acts, const cJSON *map, const char *name,
                           uint8_t atype, const char *target) {
    const cJSON *owner = NULL;
    cJSON_ArrayForEach(owner, layers) {
        if (cJSON_IsObject(owner) && owner_binds_otherwise(owner, name, atype, target)) return 1;
    }
    cJSON_ArrayForEach(owner, acts) {
        if (!cJSON_IsObject(owner) || is_map_section(map, acts, owner->string)) continue;
        if (owner_binds_otherwise(owner, name, atype, target)) return 1;
    }
    return 0;
}

/* The map object a key falls back to in an activity that does not map it, when the map names one
 * (rf_keymap.c fallback_activity_obj): "-1", else "default" */
static const cJSON *fallback_obj(const cJSON *acts) {
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(acts, "-1");
    return f ? f : cJSON_GetObjectItemCaseSensitive(acts, "default");
}

/* The entry the Hub's key lookup falls back to for a key the running activity does not bind, and
 * with no activity running (rf_keymap.c fallback_activity_obj()): fallback_obj(), else the one
 * activity of the map that binds anything. NULL when there is none. */
static const cJSON *fallback_entry(const cJSON *map, const cJSON *acts) {
    const cJSON *o = fallback_obj(acts);
    if (o) return cJSON_IsObject(o) ? o : NULL;
    const cJSON *only = NULL, *c = NULL;
    int n = 0;
    cJSON_ArrayForEach(c, acts) {
        if (!cJSON_IsObject(c) || !c->child || is_map_section(map, acts, c->string)) continue;
        only = c;
        n++;
    }
    return n == 1 ? only : NULL;
}

/* The activities of a slot's map: its "activities" object, or the top-level entries of an older
 * map (rf_keymap.c fallback_activity_obj()) */
static const cJSON *map_activities(const cJSON *map) {
    const cJSON *acts = cJSON_GetObjectItemCaseSensitive(map, "activities");
    return acts && cJSON_IsObject(acts) ? acts : map;
}

const cJSON *rf_map_fallback_entry(const cJSON *map) {
    if (!map || !cJSON_IsObject(map)) return NULL;
    return fallback_entry(map, map_activities(map));
}

/* The remote's own stop key (remote_config.c init_act_triggers()) and the Hub's Off
 * (rf_keymap.c): both stop the activity in every activity, whatever the map says */
static int is_off_key(const char *name) {
    return strcasecmp(name, "PwrOff") == 0 || strcasecmp(name, "PowerOffActivity") == 0;
}

int rf_build_button_list(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu) {
    return rf_build_button_list_ex(map, out, max, help_keys, sleep_menu, NULL, 0);
}

int rf_build_button_list_ex(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu,
                            const char *const *act_ids, int n_act_ids) {
    return rf_build_button_list_opts(map, out, max, help_keys, sleep_menu, 0, act_ids, n_act_ids);
}

int rf_build_button_list_opts(const cJSON *map, rf_button_entry_t *out, int max, int help_keys, int sleep_menu,
                              int favorites_cap, const char *const *act_ids, int n_act_ids) {
    if (!out || max <= 0) return 0;
    rf_button_entry_t trig[RF_BUTTON_TRIGGERS_MAX + RF_SLEEP_TRIGGERS_MAX + 1];
    int nt = 0, n = 0;
    int has_pwroff = 0;
    const int maps = map && cJSON_IsObject(map);
    const cJSON *acts = maps ? map_activities(map) : NULL;
    const cJSON *screen_acts = acts != map ? acts : NULL;
    const cJSON *layers = maps ? cJSON_GetObjectItemCaseSensitive(map, "layers") : NULL;
    if (!cJSON_IsObject(layers)) layers = NULL;
    const cJSON *fb = maps ? fallback_entry(map, acts) : NULL;
    const cJSON *act = NULL;

    /* Hard keys that start or stop an activity, from every activity, collected first so the
     * on-screen buttons cannot push them out */
    if (maps) {
        cJSON_ArrayForEach(act, acts) {
            if (!cJSON_IsObject(act) || is_map_section(map, acts, act->string)) continue;
            const char *ctx = act->string ? act->string : "-1";
            int hidx = 0;
            const cJSON *b = NULL;
            cJSON_ArrayForEach(b, act) {
                const char *name = b->string;
                if (!name || !cJSON_IsObject(b) || strcmp(name, "screen_buttons") == 0 ||
                    strcmp(name, "favorites") == 0) continue;
                int pos = hidx++;
                if (strcasecmp(name, "PwrOff") == 0 || strcasecmp(name, "PowerOffActivity") == 0) has_pwroff = 1;
                if (nt >= RF_BUTTON_TRIGGERS_MAX) continue;
                const char *target = "";
                uint8_t at = key_binding(b, ctx, &target);
                if (at == 0x02 || at == 0x03) {
                    /* The remote matches the key by name in every activity, and the Hub maps the
                     * raw key of an activity that does not bind it with the fallback entry: sent
                     * from the fallback entry only, when no activity or layer binds it otherwise */
                    if ((act == fb || is_off_key(name)) && !has_long_or_double(b) &&
                        !bound_otherwise(layers, acts, map, name, at, target))
                        put(&trig[nt++], target, name, 0x00, at, pos);
                } else if (at == 0x04 && help_keys && !has_long_or_double(b)) {
                    put(&trig[nt++], ctx, name, 0x00, 0x04, pos);
                }
            }
        }

        /* Sleep Timer keys after the start/stop and Help keys, in a room of their own: one in the
         * fallback layout takes a slot per activity, and must not push those keys out */
        const int sleep_end = nt + RF_SLEEP_TRIGGERS_MAX;
        if (sleep_menu) {
            const cJSON *sleep_fb = act_ids ? fallback_obj(acts) : NULL;
            cJSON_ArrayForEach(act, acts) {
                if (!cJSON_IsObject(act) || is_map_section(map, acts, act->string)) continue;
                const char *ctx = act->string ? act->string : "-1";
                int hidx = 0;
                const cJSON *b = NULL;
                cJSON_ArrayForEach(b, act) {
                    const char *name = b->string;
                    if (!name || !cJSON_IsObject(b) || strcmp(name, "screen_buttons") == 0 ||
                    strcmp(name, "favorites") == 0) continue;
                    int pos = hidx++;
                    if (!is_sleep_menu(b) || has_long_or_double(b)) continue;
                    if (act == sleep_fb) {
                        /* A key of the fallback layout: the remote matches the Sleep Timer key
                         * of the running activity only, so it gets one entry per activity that
                         * does not map the key itself, as the Hub resolves it */
                        for (int i = 0; i < n_act_ids && nt < sleep_end; i++) {
                            const cJSON *own = cJSON_GetObjectItemCaseSensitive(acts, act_ids[i]);
                            if (own && cJSON_GetObjectItemCaseSensitive(own, name)) continue;
                            put(&trig[nt++], act_ids[i], name, 0x00, RF_ATYPE_SLEEP_MENU, pos);
                        }
                    } else if (nt < sleep_end) {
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

    /* On-screen buttons of every activity, in the room the start/stop keys leave. Only a map
     * with an "activities" object: the Hub's screen-button lookups read only that object
     * (rf_keymap.c), so the buttons of an older flat map would reach the remote and do nothing.
     * Favourites (RF_CTYPE_FAVORITE, each entry names its activity and index) come after the
     * on-screen buttons of every activity, so they cannot push another activity's buttons out. */
    int left_btns = 0, left_favs = 0;
    const char *first_left = NULL;
    if (screen_acts) {
        cJSON_ArrayForEach(act, screen_acts) {
            if (!cJSON_IsObject(act)) continue;
            const char *ctx = act->string ? act->string : "-1";
            const cJSON *sbtns = cJSON_GetObjectItemCaseSensitive(act, "screen_buttons");
            if (cJSON_IsArray(sbtns)) {
                int sidx = 0;
                const cJSON *b = NULL;
                cJSON_ArrayForEach(b, sbtns) {
                    if (!cJSON_IsObject(b)) continue;
                    if (n >= max) {
                        if (!first_left) first_left = ctx;
                        left_btns++;
                        continue;
                    }
                    const cJSON *jl = cJSON_GetObjectItemCaseSensitive(b, "label");
                    uint8_t hl = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "longPress")) ? 1 : 0;
                    uint8_t hd = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "doublePress")) ? 1 : 0;
                    put(&out[n], ctx, cJSON_IsString(jl) ? jl->valuestring : "Button", RF_CTYPE_SCREEN_BTN,
                        (sleep_menu && is_sleep_menu(b) && !hl && !hd) ? RF_ATYPE_SLEEP_MENU : 0x01, sidx++);
                    out[n].width = parse_btn_width(b);
                    out[n].icon_only = is_bool_true(b, "iconOnly", "icon_only");
                    out[n].confirm = is_bool_true(b, "confirm", NULL);
                    out[n].has_long = hl;
                    out[n].has_double = hd;
                    const cJSON *ji = cJSON_GetObjectItemCaseSensitive(b, "icon");
                    if (cJSON_IsString(ji)) snprintf(out[n].icon, sizeof(out[n].icon), "%s", ji->valuestring);
                    put_target(&out[n], b);
                    n++;
                }
            }
        }
        cJSON_ArrayForEach(act, screen_acts) {
            if (!cJSON_IsObject(act)) continue;
            if (!favorites_cap || !is_bool_true(act, "favoritesEnabled", "favorites_enabled")) continue;
            const char *ctx = act->string ? act->string : "-1";
            int fav_io = is_bool_true(act, "favoritesIconOnly", "favorites_icon_only");
            const cJSON *favs = cJSON_GetObjectItemCaseSensitive(act, "favorites");
            if (!cJSON_IsArray(favs)) continue;
            int fidx = 0;
            const cJSON *b = NULL;
            cJSON_ArrayForEach(b, favs) {
                if (!cJSON_IsObject(b)) continue;
                if (n >= max) {
                    if (!first_left) first_left = ctx;
                    left_favs++;
                    continue;
                }
                const cJSON *jl = cJSON_GetObjectItemCaseSensitive(b, "label");
                uint8_t hl = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "longPress")) ? 1 : 0;
                uint8_t hd = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(b, "doublePress")) ? 1 : 0;
                put(&out[n], ctx, cJSON_IsString(jl) ? jl->valuestring : "Favorite", RF_CTYPE_FAVORITE,
                    (sleep_menu && is_sleep_menu(b) && !hl && !hd) ? RF_ATYPE_SLEEP_MENU : 0x01, fidx++);
                out[n].width = RF_BTN_WIDTH_THIRD;
                out[n].icon_only = (uint8_t)(fav_io || is_bool_true(b, "iconOnly", "icon_only"));
                out[n].confirm = is_bool_true(b, "confirm", NULL);
                out[n].has_long = hl;
                out[n].has_double = hd;
                const cJSON *ji = cJSON_GetObjectItemCaseSensitive(b, "icon");
                if (cJSON_IsString(ji)) snprintf(out[n].icon, sizeof(out[n].icon), "%s", ji->valuestring);
                put_target(&out[n], b);
                n++;
            }
        }
    }
    if (left_btns || left_favs)
        printf("[-] RF button list full (%d entries): %d on-screen buttons and %d favourites left out, "
               "from activity %s on\n", max, left_btns, left_favs, first_left ? first_left : "?");
    return n;
}

const cJSON *rf_resolve_device_cmd_list(const cJSON *map, const char *dev_id,
                                        const cJSON *dev_cmds, int *from_screen_buttons) {
    if (from_screen_buttons) *from_screen_buttons = 0;
    if (map && cJSON_IsObject(map) && dev_id && dev_id[0]) {
        const cJSON *devs = cJSON_GetObjectItemCaseSensitive(map, "devices");
        if (devs && cJSON_IsObject(devs)) {
            const cJSON *dobj = cJSON_GetObjectItemCaseSensitive(devs, dev_id);
            if (dobj && cJSON_IsObject(dobj)) {
                const cJSON *sbtns = cJSON_GetObjectItemCaseSensitive(dobj, "screen_buttons");
                if (sbtns && cJSON_IsArray(sbtns)) {
                    if (from_screen_buttons) *from_screen_buttons = 1;
                    return sbtns;
                }
            }
        }
    }
    return dev_cmds;
}

const char *rf_device_cmd_label(const cJSON *item, int from_screen_buttons) {
    if (!item) return NULL;
    if (from_screen_buttons) {
        if (!cJSON_IsObject(item)) return NULL;
        const cJSON *jl = cJSON_GetObjectItemCaseSensitive(item, "label");
        if (cJSON_IsString(jl) && jl->valuestring[0]) return jl->valuestring;
        const cJSON *jc = cJSON_GetObjectItemCaseSensitive(item, "command");
        if (cJSON_IsString(jc) && jc->valuestring[0]) return jc->valuestring;
        return "Button";
    }
    const cJSON *jn = cJSON_IsString(item) ? item : cJSON_GetObjectItem(item, "name");
    return (jn && cJSON_IsString(jn) && jn->valuestring[0]) ? jn->valuestring : NULL;
}
