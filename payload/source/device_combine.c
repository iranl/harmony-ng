#include "device_combine.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cmd_class.h"       /* cmd_class_name_is_fire_once_default */
#include "config_sanitize.h" /* DEVICE_INPUTS_MAX, DEVICE_INPUT_NAME_MAX, POWER_ON_DELAY_MAX_MS */
#include "net_device.h"
#include "utf8_cut.h"

/* Combining devices (docs/API.md 3.11). See device_combine.h. */

void device_combined_convert(cJSON *dev, int old_tr) {
    if (old_tr == DEV_TR_HTTP || old_tr == DEV_TR_TCP) {
        static const char *const keys[] = { "netHost", "netPort", "netTls", "netTlsVerify", "netTimeoutMs",
                                             "tcpCloseDelayMs", "httpHeaders", "httpAuthType", "httpUser",
                                             "httpPassword", "httpToken" };
        const char *bk = old_tr == DEV_TR_HTTP ? "http" : "tcp";
        cJSON_DeleteItemFromObjectCaseSensitive(dev, bk);
        cJSON *blk = cJSON_AddObjectToObject(dev, bk);
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
            cJSON *j = cJSON_DetachItemFromObjectCaseSensitive(dev, keys[i]);
            if (j) cJSON_AddItemToObject(blk, keys[i], j);
        }
    }
    if (!cJSON_GetObjectItemCaseSensitive(dev, "transports")) {
        cJSON *arr = cJSON_AddArrayToObject(dev, "transports");
        cJSON_AddItemToArray(arr, cJSON_CreateString(device_transport_name(old_tr)));
    }
    cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        if (!cJSON_GetObjectItemCaseSensitive(c, "transport"))
            cJSON_AddStringToObject(c, "transport", device_transport_name(old_tr));
    }
}

static void id_text(const cJSON *j, char *out, size_t out_sz) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j)) snprintf(out, out_sz, "%ld", (long)j->valuedouble);
}

static const char *str_of(const cJSON *o, const char *key) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) && j->valuestring ? j->valuestring : NULL;
}

static void set_str(cJSON *o, const char *key, const char *val) {
    cJSON *n = cJSON_CreateString(val);
    if (cJSON_GetObjectItemCaseSensitive(o, key)) cJSON_ReplaceItemInObjectCaseSensitive(o, key, n);
    else cJSON_AddItemToObject(o, key, n);
}

static const cJSON *find_device(const cJSON *devices, const char *id) {
    const cJSON *d;
    cJSON_ArrayForEach(d, devices) {
        char did[64];
        id_text(cJSON_GetObjectItemCaseSensitive(d, "id"), did, sizeof(did));
        if (did[0] && strcmp(did, id) == 0) return d;
    }
    return NULL;
}

/* The plugin of a device of one plugin: "plugin" (also as "plugin:<id>"), else a "plugin:<id>" type */
static const char *plugin_of(const cJSON *dev) {
    const char *p = str_of(dev, "plugin");
    if (p && strncasecmp(p, "plugin:", 7) == 0) p += 7;
    if (p && p[0]) return p;
    const char *t = str_of(dev, "type");
    if (t && strncasecmp(t, "plugin:", 7) == 0 && t[7]) return t + 7;
    return NULL;
}

/* The sources' plugin settings as "plugins" (id -> config) of the combined form */
static void plugins_into(cJSON *plugins, const cJSON *dev) {
    const cJSON *own = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
    if (cJSON_IsObject(own)) {
        const cJSON *e;
        cJSON_ArrayForEach(e, own) {
            if (e->string && !cJSON_GetObjectItemCaseSensitive(plugins, e->string))
                cJSON_AddItemToObject(plugins, e->string, cJSON_Duplicate(e, 1));
        }
    }
    const char *pid = plugin_of(dev);
    if (pid && !cJSON_GetObjectItemCaseSensitive(plugins, pid)) {
        const cJSON *cfg = cJSON_GetObjectItemCaseSensitive(dev, "config");
        cJSON_AddItemToObject(plugins, pid, cfg ? cJSON_Duplicate(cfg, 1) : cJSON_CreateObject());
    }
}

/* A command's slot: its name as the sender compares it (case ignored), transport and plugin */
static void slot_key(const cJSON *cmd, const char *name, char *out, size_t out_sz) {
    const char *tr = str_of(cmd, "transport");
    if (device_command_is_macro(cmd)) tr = "macro";
    const char *pl = tr && strcasecmp(tr, "plugin") == 0 ? str_of(cmd, "plugin") : NULL;
    size_t n = 0;
    for (const char *p = name; *p && n + 1 < out_sz; p++) out[n++] = (char)tolower((unsigned char)*p);
    snprintf(out + n, out_sz - n, "\x1f%s\x1f%s", tr ? tr : "", pl ? pl : "");
    for (char *p = out + n; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static int listed(const cJSON *arr, const char *s) {
    const cJSON *e;
    cJSON_ArrayForEach(e, arr) {
        if (cJSON_IsString(e) && strcmp(e->valuestring, s) == 0) return 1;
    }
    return 0;
}

/* The fields of one transport, moved from a source to the new device */
static void copy_prefixed(cJSON *to, const cJSON *from, const char *prefix, const char *also) {
    const cJSON *e;
    size_t pl = strlen(prefix);
    cJSON_ArrayForEach(e, from) {
        if (!e->string) continue;
        if (strncmp(e->string, prefix, pl) != 0 && !(also && strcmp(e->string, also) == 0)) continue;
        cJSON_DeleteItemFromObjectCaseSensitive(to, e->string);
        cJSON_AddItemToObject(to, e->string, cJSON_Duplicate(e, 1));
    }
}

static const char *transport_label(int bit) {
    switch (bit) {
    case DEV_TR_BT: return "Bluetooth";
    case DEV_TR_HTTP: return "HTTP";
    case DEV_TR_TCP: return "TCP";
    case DEV_TR_MQTT: return "MQTT";
    default: return "?";
    }
}

/* An entry of the remap for a reference: by its commandId, else by name (and transport and plugin
 * when it names them), as the sender looks a command up */
static const cJSON *resolve(const cJSON *entries, const cJSON *ref, const char *name_key) {
    const char *cid = str_of(ref, "commandId");
    const cJSON *e;
    if (cid) {
        cJSON_ArrayForEach(e, entries) {
            const char *fid = str_of(e, "fromId");
            if (fid && strcmp(fid, cid) == 0) return e;
        }
    }
    const char *name = str_of(ref, name_key);
    if (!name) return NULL;
    const char *tr = str_of(ref, "transport");
    const char *pl = str_of(ref, "plugin");
    cJSON_ArrayForEach(e, entries) {
        const char *from = str_of(e, "from");
        if (!from || strcasecmp(from, name) != 0) continue;
        const char *etr = str_of(e, "transport");
        if (tr && tr[0] && (!etr || strcasecmp(etr, tr) != 0)) continue;
        const char *epl = str_of(e, "plugin");
        if (pl && pl[0] && epl && strcmp(epl, pl) != 0) continue;
        return e;
    }
    return NULL;
}

/* The reference follows its command: new name and id, and the transport (and plugin) that tell it
 * from a command of the same name on another transport of the new device */
static void apply_entry(cJSON *ref, const cJSON *e) {
    set_str(ref, "command", str_of(e, "to"));
    set_str(ref, "commandId", str_of(e, "id"));
    const char *tr = str_of(e, "transport");
    if (tr && tr[0] && strcmp(tr, "macro") != 0) {
        set_str(ref, "transport", tr);
        const char *pl = str_of(e, "plugin");
        if (strcmp(tr, "plugin") == 0 && pl) set_str(ref, "plugin", pl);
        else cJSON_DeleteItemFromObjectCaseSensitive(ref, "plugin");
    }
}

/* Steps of a macro point at commands of their own device, by name or id */
static void rewrite_macro_steps(cJSON *cmd, const cJSON *entries) {
    cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(cmd, "macroSteps")) {
        if (!cJSON_IsObject(st) || !str_of(st, "command")) continue;
        const cJSON *e = resolve(entries, st, "command");
        if (e) apply_entry(st, e);
    }
}


/* ---- power ---------------------------------------------------------------------------------- */

/* A command's power class as the engine takes it (orchestrator_queue.c cmd_is_power): its explicit
 * "class", else by its name; NULL when it is no power command */
static const char *power_class(const cJSON *c) {
    const char *cls = str_of(c, "class");
    if (cls)
        return strcmp(cls, "power_on") == 0 || strcmp(cls, "power_off") == 0 || strcmp(cls, "power_toggle") == 0
                   ? cls
                   : NULL;
    const char *n = str_of(c, "name");
    if (!n) return NULL;
    if (strcasecmp(n, "PowerOn") == 0) return "power_on";
    if (strcasecmp(n, "PowerOff") == 0) return "power_off";
    if (strcasecmp(n, "PowerToggle") == 0 || strcasecmp(n, "Power") == 0) return "power_toggle";
    return NULL;
}

/* The command the engine sends to power dev on (1) or off (0) without a power sequence: the
 * discrete one, else the toggle (orchestrator_queue.c power_cmd) */
static const cJSON *power_cmd(const cJSON *dev, int on) {
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *pc = power_class(c);
        if (pc && str_of(c, "name") && strcmp(pc, on ? "power_on" : "power_off") == 0) return c;
    }
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *pc = power_class(c);
        if (pc && str_of(c, "name") && strcmp(pc, "power_toggle") == 0) return c;
    }
    return NULL;
}

static int seq_len(const cJSON *dev, int on) {
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(dev, on ? "powerOnSequence" : "powerOffSequence");
    return cJSON_IsArray(s) ? cJSON_GetArraySize(s) : 0;
}

static int always_on(const cJSON *dev) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(dev, "isPowerAlwaysOn");
    return cJSON_IsTrue(j) || (cJSON_IsNumber(j) && j->valuedouble != 0);
}

/* The steps that power the source (id) on (1) or off: its own sequence, else the one step of its
 * power command the engine would have sent. Each step names the source, so the rewrite after the
 * build points it at the new device and the command's new name. */
static void power_steps(cJSON *seq, const cJSON *src, const char *id, int on) {
    if (seq_len(src, on) > 0) {
        const cJSON *st;
        cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(src, on ? "powerOnSequence" : "powerOffSequence")) {
            cJSON *d = cJSON_Duplicate(st, 1);
            /* a step without a device is its own device's */
            const cJSON *did = cJSON_GetObjectItemCaseSensitive(d, "deviceId");
            if (cJSON_IsObject(d) && str_of(d, "command") && (!did || (cJSON_IsString(did) && !did->valuestring[0])))
                set_str(d, "deviceId", id);
            cJSON_AddItemToArray(seq, d);
        }
        return;
    }
    const cJSON *c = power_cmd(src, on);
    if (!c) return;
    cJSON *st = cJSON_CreateObject();
    cJSON_AddStringToObject(st, "type", "Command");
    cJSON_AddStringToObject(st, "deviceId", id);
    cJSON_AddStringToObject(st, "command", str_of(c, "name"));
    if (str_of(c, "id")) cJSON_AddStringToObject(st, "commandId", str_of(c, "id"));
    const char *tr = str_of(c, "transport");
    if (tr && !device_command_is_macro(c)) cJSON_AddStringToObject(st, "transport", tr);
    if (str_of(c, "plugin")) cJSON_AddStringToObject(st, "plugin", str_of(c, "plugin"));
    /* the wait the engine has after such a command (500: config_store.c's default) */
    const cJSON *idd = cJSON_GetObjectItemCaseSensitive(src, "interDeviceDelay");
    int wait = cJSON_IsNumber(idd) ? idd->valueint : 500;
    if (wait > 0) cJSON_AddNumberToObject(st, "delay", wait);
    cJSON_AddItemToArray(seq, st);
}

/* 1 when dev's own power sequence (on or off) sends the command of this name */
static int in_power_seq(const cJSON *dev, const char *name, int on) {
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(dev, on ? "powerOnSequence" : "powerOffSequence")) {
        const char *c = str_of(st, "command");
        if (c && strcasecmp(c, name) == 0) return 1;
    }
    return 0;
}

/* A step's command on its device src: by its id, else its name. NULL: none */
static const cJSON *step_command(const cJSON *st, const cJSON *src) {
    const char *name = str_of(st, "command"), *cid = str_of(st, "commandId");
    const cJSON *c, *found = NULL;
    if (!name) return NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(src, "commands")) {
        const char *id = str_of(c, "id"), *n = str_of(c, "name");
        if (cid && id && strcmp(cid, id) == 0) return c;
        if (!found && n && strcasecmp(n, name) == 0) found = c;
    }
    return found;
}

/* 1 when dev's own power sequence (on or off) has a command of dev that does only that
 * (orchestrator_queue.c seq_is_discrete) */
static int seq_is_discrete(const cJSON *dev, int on) {
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(dev, on ? "powerOnSequence" : "powerOffSequence")) {
        const cJSON *c = step_command(st, dev);
        const char *pc = c ? power_class(c) : NULL;
        if (pc && strcmp(pc, on ? "power_on" : "power_off") == 0) return 1;
    }
    return 0;
}

/* The power class of a step's command on its device src; a command that is in both power sequences
 * is a toggle, unless both are discrete (orchestrator_queue.c cmd_is_power). NULL: no power. */
static const char *step_power_class(const cJSON *st, const cJSON *src) {
    const char *name = str_of(st, "command");
    if (!name) return NULL;
    const cJSON *found = step_command(st, src);
    const char *pc = found ? power_class(found) : NULL;
    if (!pc && in_power_seq(src, name, 1) && in_power_seq(src, name, 0) &&
        !(seq_is_discrete(src, 1) && seq_is_discrete(src, 0))) pc = "power_toggle";
    return pc;
}

/* 1 when the source is powered on or off with a toggle */
static int powered_by_toggle(const cJSON *src) {
    for (int on = 1; on >= 0; on--) {
        if (seq_len(src, on) == 0) {
            const cJSON *c = power_cmd(src, on);
            if (c && strcmp(power_class(c), "power_toggle") == 0) return 1;
            continue;
        }
        const cJSON *st;
        cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(src, on ? "powerOnSequence" : "powerOffSequence")) {
            const char *pc = step_power_class(st, src);
            if (pc && strcmp(pc, "power_toggle") == 0) return 1;
        }
    }
    return 0;
}

static int is_switched(const cJSON *st) {
    const char *ty = str_of(st, "type"), *cmd = str_of(st, "command");
    return (ty && (strcasecmp(ty, "Switched") == 0 || strcasecmp(ty, "ActivitySwitched") == 0)) ||
           (cmd && strcasecmp(cmd, "Switched") == 0);
}

static const char *dev_label(const cJSON *dev, const char *id) {
    return str_of(dev, "name") ? str_of(dev, "name") : id;
}

static double step_ms(const cJSON *st, const char *key) {
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(st, key);
    return cJSON_IsNumber(d) ? d->valuedouble : cJSON_IsString(d) ? atoi(d->valuestring) : 0;
}

static double step_delay(const cJSON *st) {
    return step_ms(st, "delay");
}

static void add_delay(cJSON *st, double ms) {
    double total = step_delay(st) + ms;
    cJSON_DeleteItemFromObjectCaseSensitive(st, "delay");
    cJSON_AddNumberToObject(st, "delay", total);
}

/* The waits of the power steps in add go into the "delay" of the power step before them, and the
 * warm-up into the last one's: the engine leaves out the power steps of a device that is on
 * already, but not a Delay step, which would make every switch between two activities wait. */
static void fold_power_waits(cJSON *add, const cJSON *devices, double warm) {
    cJSON *last = NULL, *next;
    int follows = 0; /* the step before is last, or a wait after it */
    for (cJSON *st = add->child; st; st = next) {
        next = st->next;
        const char *ty = str_of(st, "type");
        if (ty && strcasecmp(ty, "Delay") == 0) {
            if (!follows) continue;
            add_delay(last, step_delay(st));
            cJSON_Delete(cJSON_DetachItemViaPointer(add, st));
            continue;
        }
        char id[64];
        id_text(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), id, sizeof(id));
        const cJSON *src = find_device(devices, id);
        follows = src && step_power_class(st, src) != NULL;
        if (follows) last = st;
    }
    if (warm <= 0) return;
    if (!last) last = cJSON_GetArrayItem(add, cJSON_GetArraySize(add) - 1);
    if (last) add_delay(last, warm);
}

static int same_field(const cJSON *a, const cJSON *b, const char *key) {
    const char *x = str_of(a, key), *y = str_of(b, key);
    return !x || !y || strcmp(x, y) == 0;
}

/* 1 when the source's own power (power_steps) sends the command of st, held at least as long.
 * last_only: only when it is the last command of it */
static int own_power_sends(const cJSON *st, const cJSON *src, const char *id, int on, int last_only) {
    const char *name = str_of(st, "command");
    const cJSON *c = step_command(st, src), *p;
    int hit = 0;
    if (!name) return 0;
    cJSON *own = cJSON_CreateArray();
    power_steps(own, src, id, on);
    cJSON_ArrayForEach(p, own) {
        char did[64];
        const char *n = str_of(p, "command");
        if (!n || !n[0]) continue;
        id_text(cJSON_GetObjectItemCaseSensitive(p, "deviceId"), did, sizeof(did));
        int same = strcmp(did, id) == 0 && step_command(p, src) == c && (c || strcasecmp(n, name) == 0) &&
                   same_field(p, st, "transport") && same_field(p, st, "plugin") &&
                   step_ms(p, "hold") >= step_ms(st, "hold");
        hit = last_only ? same : hit | same;
    }
    cJSON_Delete(own);
    return hit;
}

/* 1 when the step sends the key that puts the source to sleep: the last command of a powerOffSequence
 * without a known power command ("Sleep"; the engine takes that one as the power off too,
 * orchestrator_queue.c mark_device_power). Not the same for the start: a "Home" there can be meant as
 * the home screen. */
static int is_sleep_step(const cJSON *st, const cJSON *src, const char *id) {
    const cJSON *p;
    if (seq_len(src, 0) == 0) return 0;
    cJSON_ArrayForEach(p, cJSON_GetObjectItemCaseSensitive(src, "powerOffSequence")) {
        const char *pc = step_power_class(p, src);
        if (pc && strcmp(pc, "power_on") != 0) return 0;
    }
    return own_power_sends(st, src, id, 0, 1);
}

/* 1 when the step powers the source (id) on (1) or off, the toggle counting for both */
static int powers_source(const cJSON *st, const cJSON *src, const char *id, int on) {
    char did[64];
    id_text(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), did, sizeof(did));
    if (!src || strcmp(did, id) != 0) return 0;
    const char *pc = step_power_class(st, src);
    if (pc && (strcmp(pc, on ? "power_on" : "power_off") == 0 || strcmp(pc, "power_toggle") == 0)) return 1;
    return !on && is_sleep_step(st, src, id);
}

/* 1 when a step of the list sends to a source, the branches of an If step included */
static int steps_use_source(const cJSON *steps, const cJSON *remap) {
    const cJSON *st;
    char id[64];
    cJSON_ArrayForEach(st, steps) {
        id_text(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), id, sizeof(id));
        if (id[0] && cJSON_GetObjectItemCaseSensitive(remap, id)) return 1;
        if (steps_use_source(cJSON_GetObjectItemCaseSensitive(st, "then"), remap) ||
            steps_use_source(cJSON_GetObjectItemCaseSensitive(st, "else"), remap)) return 1;
    }
    return 0;
}

/* 1 when the activity uses a source: in its deviceIds, or by a start step (as config_store.c loads it) */
static int uses_source(const cJSON *act, const cJSON *remap) {
    const cJSON *j;
    char id[64];
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(act, "deviceIds")) {
        id_text(j, id, sizeof(id));
        if (id[0] && cJSON_GetObjectItemCaseSensitive(remap, id)) return 1;
    }
    return steps_use_source(cJSON_GetObjectItemCaseSensitive(act, "startSequence"), remap);
}

/* 1 when a condition in tree (an If step) looks at the present state of the device id */
static int condition_reads(const cJSON *tree, const char *id) {
    const cJSON *c;
    char did[64];
    const char *at = str_of(tree, "at");
    id_text(cJSON_GetObjectItemCaseSensitive(tree, "deviceId"), did, sizeof(did));
    if (str_of(tree, "is") && strcmp(did, id) == 0 && !(at && strcmp(at, "start") == 0)) return 1;
    cJSON_ArrayForEach(c, tree) {
        if ((cJSON_IsObject(c) || cJSON_IsArray(c)) && condition_reads(c, id)) return 1;
    }
    return 0;
}

/* 1 when an If step sees the source otherwise once the step st goes out and the new device's own power
 * does it: that comes before the start sequence and after the stop sequence */
static int condition_needs(const cJSON *seq, const cJSON *st, const char *id, int on) {
    for (const cJSON *s = on ? seq->child : st->next; s && s != st; s = s->next)
        if (condition_reads(s, id)) return 1;
    return 0;
}

static int is_power_off_activity(const cJSON *act) {
    char id[64];
    id_text(cJSON_GetObjectItemCaseSensitive(act, "id"), id, sizeof(id));
    return strcmp(id, "-1") == 0;
}

int device_combine_power_conflict(const cJSON *acts, const cJSON *devices, const cJSON *remap,
                                  char *err, size_t err_sz) {
    const cJSON *first = remap && remap->child ? find_device(devices, remap->child->string) : NULL;
    const char *state = str_of(first, "stateSource");
    int by_state = state && state[0] && strcmp(state, "assumed") != 0;
    const cJSON *a, *e, *st;
    char label[25], dname[31];
    cJSON_ArrayForEach(a, acts) {
        int uses = !is_power_off_activity(a) && uses_source(a, remap);
        utf8_copy(label, sizeof(label), str_of(a, "name") ? str_of(a, "name") : "");
        for (int on = 1; on >= 0; on--) {
            cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(a, on ? "startSequence" : "stopSequence")) {
                char id[64];
                id_text(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), id, sizeof(id));
                cJSON_ArrayForEach(e, remap) {
                    const cJSON *src = strcmp(id, e->string) == 0 ? find_device(devices, id) : NULL;
                    if (!src) continue;
                    utf8_copy(dname, sizeof(dname), dev_label(src, id));
                    if (uses && always_on(src) && powers_source(st, src, id, on)) {
                        snprintf(err, err_sz, "activity %s switches %s %s, but that device is set as always on: turn that "
                                 "setting off first", label, dname, on ? "on" : "off");
                        return -1;
                    }
                    const char *pc = step_power_class(st, src);
                    if (!by_state || e == remap->child || !pc || strcmp(pc, "power_toggle") != 0) continue;
                    char fname[31];
                    utf8_copy(fname, sizeof(fname), dev_label(first, remap->child->string));
                    snprintf(err, err_sz, "activity %s powers %s with a power toggle, and the state of %s would "
                             "decide whether it is sent: turn that device's state source off first", label, dname, fname);
                    return -1;
                }
            }
        }
    }
    return 0;
}

/* Takes the steps that power a source on (1) or off out of seq. *wait: at least their longest "delay" */
static void drop_power_steps(cJSON *seq, const cJSON *devices, const cJSON *remap, int on, double *wait) {
    cJSON *next;
    for (cJSON *st = seq->child; st; st = next) {
        next = st->next;
        const cJSON *e;
        cJSON_ArrayForEach(e, remap) {
            if (!powers_source(st, find_device(devices, e->string), e->string, on)) continue;
            if (on && step_delay(st) > *wait) *wait = step_delay(st);
            cJSON_Delete(cJSON_DetachItemViaPointer(seq, st));
            break;
        }
    }
}

int device_combine_power_steps(cJSON *act, const cJSON *devices, const cJSON *remap, double *wait) {
    /* the Power Off activity: its start sequence switches devices off, and the engine switches off
     * what the activity before it used */
    if (is_power_off_activity(act)) return 0;
    if (!uses_source(act, remap)) return 0; /* a stop step only: it does not use the new device */
    int changed = 0;
    for (int on = 1; on >= 0; on--) {
        cJSON *seq = cJSON_GetObjectItemCaseSensitive(act, on ? "startSequence" : "stopSequence");
        const char *first = NULL; /* a source the sequence powers */
        int keep = 0;             /* the new device's own power cannot stand in for one of its steps */
        const cJSON *r, *p;
        cJSON_ArrayForEach(r, remap) {
            const cJSON *src = find_device(devices, r->string);
            cJSON_ArrayForEach(p, seq) {
                if (!powers_source(p, src, r->string, on)) continue;
                if (!first) first = r->string;
                keep |= !own_power_sends(p, src, r->string, on, 0) || condition_needs(seq, p, r->string, on);
            }
        }
        if (!first) continue;
        if (!keep) {
            drop_power_steps(seq, devices, remap, on, wait);
            if (!uses_source(act, remap)) { /* only these steps named it */
                cJSON *ids = cJSON_GetObjectItemCaseSensitive(act, "deviceIds");
                if (!cJSON_IsArray(ids)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(act, "deviceIds");
                    ids = cJSON_AddArrayToObject(act, "deviceIds");
                }
                cJSON_AddItemToArray(ids, cJSON_CreateString(first));
            }
            changed++;
            continue;
        }
        cJSON *add = cJSON_CreateArray();
        double warm = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, remap) {
            const cJSON *src = find_device(devices, e->string);
            int own = 0;
            const cJSON *st;
            cJSON_ArrayForEach(st, seq) own |= powers_source(st, src, e->string, on);
            if (own || !src || always_on(src)) continue;
            power_steps(add, src, e->string, on);
            const cJSON *d = cJSON_GetObjectItemCaseSensitive(src, "powerOnDelay");
            if (cJSON_IsNumber(d) && d->valuedouble > warm) warm = d->valuedouble;
        }
        if (cJSON_GetArraySize(add) > 0) {
            /* where the engine had them: before the start sequence with their warm-up, after the
             * stop sequence (its tail is what follows the Switched step) */
            int at = 0;
            fold_power_waits(add, devices, on ? warm : 0);
            if (!on) {
                const cJSON *st;
                cJSON_ArrayForEach(st, seq) {
                    if (is_switched(st)) break;
                    at++;
                }
            }
            while (add->child) {
                cJSON *st = cJSON_DetachItemFromArray(add, 0);
                if (at < cJSON_GetArraySize(seq)) cJSON_InsertItemInArray(seq, at, st);
                else cJSON_AddItemToArray(seq, st);
                at++;
            }
            changed++;
        }
        cJSON_Delete(add);
    }
    return changed;
}

void device_combine_warm_up(cJSON *dev, double wait) {
    const cJSON *pod = cJSON_GetObjectItemCaseSensitive(dev, "powerOnDelay");
    if (wait > POWER_ON_DELAY_MAX_MS) wait = POWER_ON_DELAY_MAX_MS;
    if (wait <= (cJSON_IsNumber(pod) ? pod->valuedouble : 1500)) return; /* 1500: config_store.c's default */
    cJSON_DeleteItemFromObjectCaseSensitive(dev, "powerOnDelay");
    cJSON_AddNumberToObject(dev, "powerOnDelay", wait);
}

/* The new device's power: on and off by each source that is not always on, one after the other
 * (a single "PowerOn" would power only the device whose command kept that name); always on only
 * when every source is; the longest warm-up */
static void combine_power(cJSON *out, cJSON *const *src, char ids[][64], int n) {
    int all_on = 1;
    double delay = -1;
    for (int i = 0; i < n; i++) {
        if (!always_on(src[i])) all_on = 0;
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(src[i], "powerOnDelay");
        if (cJSON_IsNumber(d) && d->valuedouble > delay) delay = d->valuedouble;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(out, "isPowerAlwaysOn");
    if (all_on) cJSON_AddTrueToObject(out, "isPowerAlwaysOn");
    if (delay >= 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(out, "powerOnDelay");
        cJSON_AddNumberToObject(out, "powerOnDelay", delay);
    }
    for (int on = 1; on >= 0; on--) {
        const char *key = on ? "powerOnSequence" : "powerOffSequence";
        cJSON_DeleteItemFromObjectCaseSensitive(out, key);
        cJSON *seq = cJSON_CreateArray();
        for (int i = 0; i < n && !all_on; i++) {
            if (!always_on(src[i])) power_steps(seq, src[i], ids[i], on);
        }
        if (cJSON_GetArraySize(seq) > 0) cJSON_AddItemToObject(out, key, seq);
        else cJSON_Delete(seq);
    }
}

/* ---- names ---------------------------------------------------------------------------------- */

static void lower_into(const char *s, char *out, size_t out_sz) {
    size_t n = 0;
    for (; s && *s && n + 1 < out_sz; s++) out[n++] = (char)tolower((unsigned char)*s);
    out[n] = '\0';
}

/* "name (device)", or "name (device) 2" for the second try: each part cut on a whole character */
static void suffixed_name(char *out, size_t out_sz, const char *name, const char *dname, int tries) {
    char a[32], b[32];
    utf8_copy(a, sizeof(a) - 1, name);                /* up to 30 bytes */
    utf8_copy(b, tries == 1 ? 29 : 25, dname);         /* up to 28 or 24 */
    if (tries == 1) snprintf(out, out_sz, "%s (%s)", a, b);
    else snprintf(out, out_sz, "%s (%s) %d", a, b, tries);
}

/* The one plugin of a source: "plugin" / a "plugin:<id>" type, else the only entry of "plugins" */
static const char *single_plugin(const cJSON *dev) {
    const char *p = plugin_of(dev);
    if (p) return p;
    const cJSON *pl = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
    return cJSON_IsObject(pl) && cJSON_GetArraySize(pl) == 1 && pl->child->string ? pl->child->string : NULL;
}

/* The keys of inputSwitching that name a command */
static const char *const MENU_KEYS[] = { "open", "next", "previous", "confirm" };

/* 1 when one of dev's inputs, or its input menu, selects by this command name */
static int names_an_input(const cJSON *dev, const char *cmd) {
    const cJSON *sw = cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching");
    for (size_t k = 0; k < sizeof(MENU_KEYS) / sizeof(MENU_KEYS[0]); k++) {
        const char *c = str_of(sw, MENU_KEYS[k]);
        if (c && strcasecmp(c, cmd) == 0) return 1;
    }
    const cJSON *in;
    cJSON_ArrayForEach(in, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
        const char *c = str_of(in, "command");
        if (c && strcasecmp(c, cmd) == 0) return 1;
    }
    return 0;
}

/* 1 when an input of dev has no command: it is reached through the device's input menu */
static int has_menu_input(const cJSON *dev) {
    if (!cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(dev, "inputSwitching"))) return 0;
    const cJSON *in;
    cJSON_ArrayForEach(in, cJSON_GetObjectItemCaseSensitive(dev, "inputs")) {
        const char *c = str_of(in, "command");
        if (!c || !c[0]) return 1;
    }
    return 0;
}

/* The source whose number keys an activity uses: "numpadDevice" anywhere in maps (an activity's
 * entry of a remote map, or the fallback's; one with numpadDisabled does not count). *found: -1 none
 * yet. -1 with err when it is a second one. */
static int numpad_source(const cJSON *maps, char ids[][64], cJSON *const *src, int n, int *found, char *err,
                         size_t err_sz) {
    char id[64];
    id_text(cJSON_GetObjectItemCaseSensitive(maps, "numpadDevice"), id, sizeof(id));
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(maps, "numpadDisabled"))) id[0] = '\0';
    for (int i = 0; id[0] && i < n; i++) {
        if (strcmp(ids[i], id) != 0 || *found == i) continue;
        if (*found >= 0) {
            snprintf(err, err_sz, "activities use the number keys of %.40s and of %.40s: after the combine one "
                     "device answers them", dev_label(src[*found], ids[*found]), dev_label(src[i], ids[i]));
            return -1;
        }
        *found = i;
    }
    const cJSON *c;
    cJSON_ArrayForEach(c, maps) {
        if ((cJSON_IsObject(c) || cJSON_IsArray(c)) && numpad_source(c, ids, src, n, found, err, err_sz) != 0) return -1;
    }
    return 0;
}

/* The new device's inputs: the sources' lists one after the other. A source with an input menu brings
 * its inputSwitching, and is the only one with inputs: a menu walk counts the places of the list, and
 * loses its own when another input is selected. Each command, also the menu's, follows the remap of its
 * source, and a name another source had already gets the device's name after it. *inputs: per
 * source id, each old input name -> {"name", "command"} (device_combine_move_inputs). -1 with err
 * when a source with a menu is not the only one with inputs, or the list would pass DEVICE_INPUTS_MAX. */
static int combine_inputs(cJSON *out, cJSON *const *src, char ids[][64], int n, const cJSON *map, cJSON **inputs,
                          char *err, size_t err_sz) {
    int menu = -1, total = 0;
    for (int i = 0; i < n; i++) {
        total += cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(src[i], "inputs"));
        if (menu < 0 && has_menu_input(src[i])) menu = i;
    }
    for (int i = 0; menu >= 0 && i < n; i++) {
        if (i == menu || cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(src[i], "inputs")) == 0) continue;
        snprintf(err, err_sz, "%.40s picks its inputs through a menu, and %.40s has inputs too: one menu cannot hold "
                 "both lists. Remove the inputs of one of them first", dev_label(src[menu], ids[menu]),
                 dev_label(src[i], ids[i]));
        return -1;
    }
    if (total > DEVICE_INPUTS_MAX) {
        snprintf(err, err_sz, "the devices have %d inputs together: a device has at most %d", total, DEVICE_INPUTS_MAX);
        return -1;
    }
    if (menu > 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(out, "inputSwitching");
        cJSON_AddItemToObject(out, "inputSwitching",
                              cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(src[menu], "inputSwitching"), 1));
    }
    cJSON *sw = cJSON_GetObjectItemCaseSensitive(out, "inputSwitching");
    for (size_t k = 0; k < sizeof(MENU_KEYS) / sizeof(MENU_KEYS[0]); k++) {
        const cJSON *e = resolve(cJSON_GetObjectItemCaseSensitive(map, ids[menu > 0 ? menu : 0]), sw, MENU_KEYS[k]);
        if (e) set_str(sw, MENU_KEYS[k], str_of(e, "to"));
    }
    cJSON_DeleteItemFromObjectCaseSensitive(out, "inputs");
    cJSON *list = cJSON_CreateArray();
    cJSON *by_src = cJSON_CreateObject();
    for (int k = -1; k < n; k++) {
        int i = k < 0 ? menu : k;
        if (i < 0 || (k >= 0 && i == menu)) continue;
        const cJSON *entries = cJSON_GetObjectItemCaseSensitive(map, ids[i]);
        cJSON *mine = cJSON_AddObjectToObject(by_src, ids[i]);
        const cJSON *in;
        cJSON_ArrayForEach(in, cJSON_GetObjectItemCaseSensitive(src[i], "inputs")) {
            const char *nm = str_of(in, "name");
            if (!nm || !nm[0] || cJSON_GetObjectItemCaseSensitive(mine, nm)) continue;
            const char *cmd = str_of(in, "command");
            if (cmd && cmd[0]) {
                const cJSON *e = resolve(entries, in, "command");
                if (e) cmd = str_of(e, "to");
            } else {
                cmd = NULL;
            }
            char renamed[DEVICE_INPUT_NAME_MAX + 1];
            const char *newname = nm;
            for (int tries = 1; tries < 100; tries++) {
                int taken = 0;
                const cJSON *have;
                cJSON_ArrayForEach(have, list) {
                    const char *hn = str_of(have, "name");
                    if (hn && strcasecmp(hn, newname) == 0) taken = 1;
                }
                if (!taken) break;
                suffixed_name(renamed, sizeof(renamed), nm, dev_label(src[i], ids[i]), tries);
                newname = renamed;
            }
            cJSON *ne = cJSON_CreateObject();
            cJSON_AddStringToObject(ne, "name", newname);
            if (cmd) cJSON_AddStringToObject(ne, "command", cmd);
            cJSON_AddItemToArray(list, ne);
            cJSON_AddItemToObject(mine, nm, cJSON_Duplicate(ne, 1));
        }
    }
    if (cJSON_GetArraySize(list) > 0) cJSON_AddItemToObject(out, "inputs", list);
    else cJSON_Delete(list);
    *inputs = by_src;
    return 0;
}

/* The new device is linked to what each source was linked to, but not to the sources (3.12) */
static int combine_links(cJSON *out, cJSON *const *src, char ids[][64], int n, char *err, size_t err_sz) {
    cJSON *links = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        const cJSON *e;
        cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(src[i], "linkedDevices")) {
            char id[64];
            int source = 0;
            id_text(e, id, sizeof(id));
            for (int k = 0; k < n; k++) source |= strcmp(ids[k], id) == 0;
            if (id[0] && !source && !listed(links, id)) cJSON_AddItemToArray(links, cJSON_CreateString(id));
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(out, "linkedDevices");
    int total = cJSON_GetArraySize(links);
    if (total > 0 && total <= DEVICE_LINKS_MAX) cJSON_AddItemToObject(out, "linkedDevices", links);
    else cJSON_Delete(links);
    if (total <= DEVICE_LINKS_MAX) return 0;
    snprintf(err, err_sz, "the devices are linked to %d others together: at most %d", total, DEVICE_LINKS_MAX);
    return -1;
}

cJSON *device_combine_build(const cJSON *devices, const cJSON *sources, const cJSON *maps, const char *new_id,
                            const char *name, int (*single_tr)(const cJSON *dev), cJSON **remap, cJSON **inputs,
                            char *err, size_t err_sz) {
    *remap = NULL;
    *inputs = NULL;
    int n = cJSON_GetArraySize(sources);
    if (!cJSON_IsArray(sources) || n < 2 || n > COMBINE_SOURCES_MAX) {
        snprintf(err, err_sz, "sources: 2 to %d devices", COMBINE_SOURCES_MAX);
        return NULL;
    }
    if (!name || !name[0] || strlen(name) > COMBINE_NAME_MAX) {
        snprintf(err, err_sz, "name: 1 to %d bytes", COMBINE_NAME_MAX);
        return NULL;
    }
    cJSON *src[COMBINE_SOURCES_MAX] = { 0 };
    char ids[COMBINE_SOURCES_MAX][64];
    cJSON *out = NULL;
    cJSON *map = NULL;
    for (int i = 0; i < n; i++) {
        id_text(cJSON_GetArrayItem(sources, i), ids[i], sizeof(ids[i]));
        for (int k = 0; k < i; k++) {
            if (strcmp(ids[k], ids[i]) == 0) {
                snprintf(err, err_sz, "device %.32s is named twice", ids[i]);
                goto fail;
            }
        }
        const cJSON *d = ids[i][0] ? find_device(devices, ids[i]) : NULL;
        if (!d) {
            snprintf(err, err_sz, "no device %.32s", ids[i][0] ? ids[i] : "(empty)");
            goto fail;
        }
        if (device_is_ha_typed(d)) {
            snprintf(err, err_sz, "device %.32s is a Home Assistant device: it cannot be combined", ids[i]);
            goto fail;
        }
        src[i] = cJSON_Duplicate(d, 1);
        if (!src[i]) {
            snprintf(err, err_sz, "out of memory");
            goto fail;
        }
        if (!device_is_combined(src[i])) device_combined_convert(src[i], single_tr(src[i]));
    }

    /* the first source's settings lead; each other one brings its transports */
    out = cJSON_Duplicate(src[0], 1);
    set_str(out, "id", new_id);
    set_str(out, "name", name);
    set_str(out, "type", "Combined");
    cJSON_DeleteItemFromObjectCaseSensitive(out, "commands");
    cJSON *transports = cJSON_GetObjectItemCaseSensitive(out, "transports");
    int mask = device_transports(out, NULL);
    cJSON *plugins = cJSON_CreateObject();
    if (mask & DEV_TR_PLUGIN) plugins_into(plugins, src[0]);
    const cJSON *jcp = cJSON_GetObjectItemCaseSensitive(out, "controlPort");
    int have_cp = (mask & DEV_TR_IR) && cJSON_IsNumber(jcp);
    int out_cp = have_cp ? jcp->valueint : 0;
    static const int single[] = { DEV_TR_BT, DEV_TR_HTTP, DEV_TR_TCP, DEV_TR_MQTT };
    int owner[sizeof(single) / sizeof(single[0])] = { 0 }; /* the source that brought each */
    for (int i = 1; i < n; i++) {
        int m = device_transports(src[i], NULL);
        for (size_t k = 0; k < sizeof(single) / sizeof(single[0]); k++) {
            if (m & mask & single[k]) {
                snprintf(err, err_sz, "%.40s and %.40s both use %s: a device has one %s connection",
                         dev_label(src[owner[k]], ids[owner[k]]), dev_label(src[i], ids[i]),
                         transport_label(single[k]), transport_label(single[k]));
                cJSON_Delete(plugins);
                goto fail;
            }
            if (m & single[k]) owner[k] = i;
        }
        if (m & DEV_TR_PLUGIN) {
            cJSON *mine = cJSON_CreateObject();
            plugins_into(mine, src[i]);
            const cJSON *e;
            cJSON_ArrayForEach(e, mine) {
                if (cJSON_GetObjectItemCaseSensitive(plugins, e->string)) {
                    snprintf(err, err_sz, "two of the devices use plugin %.40s", e->string);
                    cJSON_Delete(mine);
                    cJSON_Delete(plugins);
                    goto fail;
                }
            }
            for (cJSON *e2 = mine->child, *next; e2; e2 = next) {
                next = e2->next;
                cJSON_AddItemToObject(plugins, e2->string, cJSON_DetachItemViaPointer(mine, e2));
            }
            cJSON_Delete(mine);
            if (!(mask & DEV_TR_PLUGIN)) {
                const char *pid = plugin_of(src[i]);
                if (pid) set_str(out, "plugin", pid);
                const cJSON *cfg = cJSON_GetObjectItemCaseSensitive(src[i], "config");
                if (cfg) cJSON_AddItemToObject(out, "config", cJSON_Duplicate(cfg, 1));
            }
        }
        if (m & DEV_TR_BT) copy_prefixed(out, src[i], "bt", "bdaddr");
        if (m & DEV_TR_MQTT) copy_prefixed(out, src[i], "mqtt", NULL);
        if (m & DEV_TR_HTTP) copy_prefixed(out, src[i], "http", NULL); /* the "http" object */
        if (m & DEV_TR_TCP) copy_prefixed(out, src[i], "tcp", NULL);
        if ((m & DEV_TR_IR) && !have_cp) {
            const cJSON *cp = cJSON_GetObjectItemCaseSensitive(src[i], "controlPort");
            if (cJSON_IsNumber(cp)) {
                cJSON_DeleteItemFromObjectCaseSensitive(out, "controlPort");
                cJSON_AddNumberToObject(out, "controlPort", cp->valueint);
                have_cp = 1;
                out_cp = cp->valueint;
            }
        }
        const cJSON *t;
        cJSON_ArrayForEach(t, cJSON_GetObjectItemCaseSensitive(src[i], "transports")) {
            if (cJSON_IsString(t) && !listed(transports, t->valuestring))
                cJSON_AddItemToArray(transports, cJSON_CreateString(t->valuestring));
        }
        mask |= m;
    }
    /* the first source's state is the new device's: it says nothing about another one's toggle,
     * which the engine would leave out when that state is on already */
    const char *state = str_of(src[0], "stateSource");
    for (int i = 1; state && state[0] && strcmp(state, "assumed") != 0 && i < n; i++) {
        if (always_on(src[i]) || !powered_by_toggle(src[i])) continue;
        snprintf(err, err_sz, "%.40s has only a power toggle, and the state of %.40s would decide whether it is sent: "
                 "turn that device's state source off first", dev_label(src[i], ids[i]), dev_label(src[0], ids[0]));
        cJSON_Delete(plugins);
        goto fail;
    }
    if (combine_links(out, src, ids, n, err, err_sz) != 0) {
        cJSON_Delete(plugins);
        goto fail;
    }
    combine_power(out, src, ids, n);
    if (cJSON_GetArraySize(plugins) > 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(out, "plugins");
        cJSON_AddItemToObject(out, "plugins", plugins);
    } else {
        cJSON_Delete(plugins);
    }

    /* the commands, each in its own slot: a name a source before had on the same transport gets
     * the device's name after it; ids stay unless another source has the same. A command an input
     * selects keeps its name on no other transport either (an input names a command by name only),
     * and the source whose number keys an activity uses keeps its names (the keys find commands by
     * name on the activity's numpadDevice). */
    int np = -1;
    if (numpad_source(maps, ids, src, n, &np, err, err_sz) != 0) goto fail;
    cJSON *cmds = cJSON_AddArrayToObject(out, "commands");
    map = cJSON_CreateObject();
    cJSON *slots = cJSON_CreateObject();    /* slot key -> 1 */
    cJSON *names = cJSON_CreateObject();    /* lower-case name -> 1, every transport */
    cJSON *excl = cJSON_CreateObject();     /* lower-case name of a command an input selects -> 1 */
    cJSON *reserved = cJSON_CreateObject(); /* index of a numpad source's command -> 1 */
    cJSON *used_ids = cJSON_CreateObject();
    unsigned seq = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = pass == 0 ? (np >= 0 ? np : n) : 0; i < (pass == 0 ? (np >= 0 ? np + 1 : n) : n); i++) {
            cJSON *entries = pass ? cJSON_AddArrayToObject(map, ids[i]) : NULL;
            const char *dname = dev_label(src[i], ids[i]);
            const cJSON *scp = cJSON_GetObjectItemCaseSensitive(src[i], "controlPort");
            const char *plug = single_plugin(src[i]);
            const cJSON *c;
            int idx = -1;
            cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(src[i], "commands")) {
                idx++;
                if (!cJSON_IsObject(c)) continue;
                const char *cname = str_of(c, "name");
                if (!cname || !cname[0]) continue;
                cJSON *nc = cJSON_Duplicate(c, 1);
                /* an infrared command keeps the outputs of its own device */
                const char *tr = str_of(nc, "transport");
                if (tr && strcasecmp(tr, "ir") == 0 && cJSON_IsNumber(scp) && scp->valueint != out_cp &&
                    !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(nc, "port")) && scp->valueint > 0)
                    cJSON_AddNumberToObject(nc, "port", scp->valueint);
                /* a plugin command without a plugin went to its device's one plugin */
                if (tr && strcasecmp(tr, "plugin") == 0 && !str_of(nc, "plugin") && plug)
                    cJSON_AddStringToObject(nc, "plugin", plug);
                int is_excl = names_an_input(src[i], cname);
                char key[200], lname[160], ikey[16], renamed[COMBINE_NAME_MAX + 1];
                const char *newname = cname;
                snprintf(ikey, sizeof(ikey), "%d", idx);
                slot_key(nc, newname, key, sizeof(key));
                lower_into(newname, lname, sizeof(lname));
                int mine = i == np && cJSON_GetObjectItemCaseSensitive(reserved, ikey) != NULL;
                if (!mine) {
                    for (int tries = 1; tries < 100 && (cJSON_GetObjectItemCaseSensitive(slots, key) ||
                                                        cJSON_GetObjectItemCaseSensitive(excl, lname) ||
                                                        (is_excl && cJSON_GetObjectItemCaseSensitive(names, lname)));
                         tries++) {
                        suffixed_name(renamed, sizeof(renamed), cname, dname, tries);
                        newname = renamed;
                        slot_key(nc, newname, key, sizeof(key));
                        lower_into(newname, lname, sizeof(lname));
                    }
                    if (pass == 0 && newname != cname) { /* the numpad source's own clash: no reservation */
                        cJSON_Delete(nc);
                        continue;
                    }
                    cJSON_AddTrueToObject(slots, key);
                    if (!cJSON_GetObjectItemCaseSensitive(names, lname)) cJSON_AddTrueToObject(names, lname);
                    if (is_excl && !cJSON_GetObjectItemCaseSensitive(excl, lname)) cJSON_AddTrueToObject(excl, lname);
                }
                if (pass == 0) {
                    cJSON_AddTrueToObject(reserved, ikey);
                    cJSON_Delete(nc);
                    continue;
                }
                set_str(nc, "name", newname);
                if (newname != cname) {
                    /* what the old name meant to the engine stays: a power command, sent once */
                    const char *pc = power_class(c);
                    if (pc && !cJSON_GetObjectItemCaseSensitive(nc, "class")) cJSON_AddStringToObject(nc, "class", pc);
                    if (!cJSON_GetObjectItemCaseSensitive(nc, "commandClass") && cmd_class_name_is_fire_once_default(cname) &&
                        !cmd_class_name_is_fire_once_default(newname))
                        cJSON_AddStringToObject(nc, "commandClass", "fire_once");
                }
                const char *oid = str_of(c, "id");
                char nid[16];
                if (oid && oid[0] && !cJSON_GetObjectItemCaseSensitive(used_ids, oid)) {
                    snprintf(nid, sizeof(nid), "%s", oid);
                } else {
                    do {
                        seq++;
                        unsigned h = 2166136261u;
                        for (const char *p = new_id; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
                        snprintf(nid, sizeof(nid), "c_%08x", (h ^ (seq * 2654435761u)) & 0xffffffffu);
                    } while (cJSON_GetObjectItemCaseSensitive(used_ids, nid));
                }
                cJSON_AddTrueToObject(used_ids, nid);
                set_str(nc, "id", nid);
                cJSON_AddItemToArray(cmds, nc);

                cJSON *e = cJSON_CreateObject();
                cJSON_AddStringToObject(e, "from", cname);
                if (oid) cJSON_AddStringToObject(e, "fromId", oid);
                cJSON_AddStringToObject(e, "to", newname);
                cJSON_AddStringToObject(e, "id", nid);
                cJSON_AddStringToObject(e, "transport", device_command_is_macro(nc) ? "macro" : (tr ? tr : ""));
                const char *pl = str_of(nc, "plugin");
                if (pl) cJSON_AddStringToObject(e, "plugin", pl);
                cJSON_AddItemToArray(entries, e);
            }
        }
    }
    cJSON_Delete(names);
    cJSON_Delete(excl);
    cJSON_Delete(reserved);
    cJSON_Delete(slots);
    cJSON_Delete(used_ids);
    /* each macro follows the commands of its own source */
    {
        cJSON *c = cmds->child;
        for (int i = 0; i < n; i++) {
            const cJSON *entries = cJSON_GetObjectItemCaseSensitive(map, ids[i]);
            int count = cJSON_GetArraySize(entries);
            for (int k = 0; k < count && c; k++, c = c->next) rewrite_macro_steps(c, entries);
        }
    }
    if (combine_inputs(out, src, ids, n, map, inputs, err, err_sz) != 0) goto fail;
    for (int i = 0; i < n; i++) cJSON_Delete(src[i]);
    *remap = map;
    return out;

fail:
    for (int i = 0; i < n && i < COMBINE_SOURCES_MAX; i++) cJSON_Delete(src[i]);
    cJSON_Delete(out);
    cJSON_Delete(map);
    return NULL;
}

cJSON *device_combine_renamed(const cJSON *remap) {
    cJSON *out = cJSON_CreateArray();
    const cJSON *dev;
    cJSON_ArrayForEach(dev, remap) {
        const cJSON *e;
        cJSON_ArrayForEach(e, dev) {
            const char *from = str_of(e, "from"), *to = str_of(e, "to");
            if (!from || !to || strcmp(from, to) == 0) continue;
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(r, "deviceId", dev->string);
            cJSON_AddStringToObject(r, "from", from);
            cJSON_AddStringToObject(r, "to", to);
            cJSON_AddItemToArray(out, r);
        }
    }
    return out;
}

/* The source a value names, as its remap entries (NULL: none) */
static const cJSON *source_of(const cJSON *remap, const cJSON *val) {
    char id[64];
    id_text(val, id, sizeof(id));
    return id[0] ? cJSON_GetObjectItemCaseSensitive(remap, id) : NULL;
}

static int rewrite_node(cJSON *j, const cJSON *remap, const char *new_id) {
    int changed = 0;
    if (cJSON_IsObject(j)) {
        const cJSON *entries = source_of(remap, cJSON_GetObjectItemCaseSensitive(j, "deviceId"));
        if (entries) {
            set_str(j, "deviceId", new_id);
            const cJSON *e = resolve(entries, j, "command");
            if (e) apply_entry(j, e);
            changed++;
        }
        static const char *const plain[] = { "targetDevice", "numpadDevice" };
        for (size_t k = 0; k < 2; k++) {
            if (source_of(remap, cJSON_GetObjectItemCaseSensitive(j, plain[k]))) {
                set_str(j, plain[k], new_id);
                changed++;
            }
        }
        /* a Bluetooth device's trigger: another device's command, by name */
        entries = source_of(remap, cJSON_GetObjectItemCaseSensitive(j, "btTriggerDeviceId"));
        if (entries) {
            set_str(j, "btTriggerDeviceId", new_id);
            const cJSON *e = resolve(entries, j, "btTriggerCommandName");
            if (e) set_str(j, "btTriggerCommandName", str_of(e, "to"));
            changed++;
        }
        /* the activity's devices, and a remote map's device order: the new device in the first
         * source's place */
        static const char *const lists[] = { "deviceIds", "deviceOrder" };
        for (size_t k = 0; k < 2; k++) {
            cJSON *list = cJSON_GetObjectItemCaseSensitive(j, lists[k]);
            if (cJSON_IsArray(list)) {
                int have_new = 0;
                for (cJSON *e = list->child, *next; e; e = next) {
                    next = e->next;
                    char id[64];
                    id_text(e, id, sizeof(id));
                    int is_new = strcmp(id, new_id) == 0;
                    if (source_of(remap, e) || is_new) {
                        if (have_new) {
                            cJSON_Delete(cJSON_DetachItemViaPointer(list, e));
                        } else if (!is_new) {
                            cJSON_ReplaceItemViaPointer(list, e, cJSON_CreateString(new_id));
                        }
                        if (!is_new) changed++;
                        have_new = 1;
                    }
                }
            }
        }
    }
    cJSON *c;
    cJSON_ArrayForEach(c, j) {
        if (c->string && (strcmp(c->string, "deviceIds") == 0 || strcmp(c->string, "deviceOrder") == 0)) continue;
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) changed += rewrite_node(c, remap, new_id);
    }
    return changed;
}

int device_combine_rewrite(cJSON *tree, const cJSON *remap, const char *new_id) {
    return tree ? rewrite_node(tree, remap, new_id) : 0;
}

int device_combine_rename_inputs(cJSON *tree, const cJSON *inputs) {
    static const char VERIFY_INPUT[] = "input=";
    const size_t len = sizeof(VERIFY_INPUT) - 1;
    int changed = 0;
    const cJSON *mine = cJSON_IsObject(tree) ? source_of(inputs, cJSON_GetObjectItemCaseSensitive(tree, "deviceId")) : NULL;
    if (mine) {
        const char *is = str_of(tree, "is"), *value = str_of(tree, "value");
        const char *to = is && value && strcmp(is, "input") == 0
                             ? str_of(cJSON_GetObjectItemCaseSensitive(mine, value), "name") : NULL;
        if (to && strcmp(to, value) != 0) {
            set_str(tree, "value", to);
            changed++;
        }
        cJSON *verify = cJSON_GetObjectItemCaseSensitive(tree, "verify");
        const char *cond = str_of(verify, "condition");
        to = cond && strncmp(cond, VERIFY_INPUT, len) == 0
                 ? str_of(cJSON_GetObjectItemCaseSensitive(mine, cond + len), "name") : NULL;
        if (to && strcmp(to, cond + len) != 0) {
            char text[sizeof(VERIFY_INPUT) + DEVICE_INPUT_NAME_MAX];
            snprintf(text, sizeof(text), "%s%s", VERIFY_INPUT, to);
            set_str(verify, "condition", text);
            changed++;
        }
    }
    cJSON *c;
    cJSON_ArrayForEach(c, tree) {
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) changed += device_combine_rename_inputs(c, inputs);
    }
    return changed;
}

int device_combine_move_inputs(cJSON *act, const cJSON *inputs, const char *new_id) {
    cJSON *targets = cJSON_GetObjectItemCaseSensitive(act, "inputTargets");
    if (!cJSON_IsObject(targets)) return 0;
    int changed = 0;
    char kept[DEVICE_INPUT_NAME_MAX + 1] = "";
    int have_kept = 0;
    const cJSON *src;
    cJSON_ArrayForEach(src, inputs) {
        cJSON *t = cJSON_GetObjectItemCaseSensitive(targets, src->string);
        if (!cJSON_IsString(t)) continue;
        const cJSON *e = cJSON_GetObjectItemCaseSensitive(src, t->valuestring);
        const char *nm = str_of(e, "name");
        const char *cmd = str_of(e, "command");
        if (!nm) {
            /* an input its device no longer has: nothing to move */
        } else if (!have_kept) {
            utf8_copy(kept, sizeof(kept), nm);
            have_kept = 1;
        } else if (cmd) {
            /* a device has one target per activity: the other source's input is a start step,
             * before the Switched marker (where the input selection runs too) */
            cJSON *seq = cJSON_GetObjectItemCaseSensitive(act, "startSequence");
            if (!cJSON_IsArray(seq)) {
                cJSON_DeleteItemFromObjectCaseSensitive(act, "startSequence");
                seq = cJSON_AddArrayToObject(act, "startSequence");
            }
            cJSON *st = cJSON_CreateObject();
            cJSON_AddStringToObject(st, "type", "Command");
            cJSON_AddStringToObject(st, "deviceId", new_id);
            cJSON_AddStringToObject(st, "command", cmd);
            int at = 0, where = -1;
            const cJSON *x;
            cJSON_ArrayForEach(x, seq) {
                if (where < 0 && is_switched(x)) where = at;
                at++;
            }
            if (where >= 0) cJSON_InsertItemInArray(seq, where, st);
            else cJSON_AddItemToArray(seq, st);
        }
        cJSON_DeleteItemFromObjectCaseSensitive(targets, src->string);
        changed++;
    }
    if (have_kept) {
        cJSON_DeleteItemFromObjectCaseSensitive(targets, new_id);
        cJSON_AddStringToObject(targets, new_id, kept);
    }
    return changed;
}

/* A device's own page of a map names no device: its bindings send to the page's device */
static void rewrite_page(cJSON *j, const cJSON *entries) {
    if (cJSON_IsObject(j) && !cJSON_GetObjectItemCaseSensitive(j, "deviceId") && str_of(j, "command")) {
        const cJSON *e = resolve(entries, j, "command");
        if (e) apply_entry(j, e);
    }
    cJSON *c;
    cJSON_ArrayForEach(c, j) {
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) rewrite_page(c, entries);
    }
}

int device_combine_rewrite_map(cJSON *map, const cJSON *remap, const char *new_id) {
    if (!cJSON_IsObject(map)) return 0;
    int changed = 0;
    cJSON *pages = cJSON_GetObjectItemCaseSensitive(map, "devices");
    if (cJSON_IsObject(pages)) {
        cJSON *merged = NULL;
        const cJSON *dev;
        cJSON_ArrayForEach(dev, remap) {
            cJSON *page = cJSON_DetachItemFromObjectCaseSensitive(pages, dev->string);
            if (!page) continue;
            changed++;
            rewrite_page(page, dev);
            if (!cJSON_IsObject(page)) {
                cJSON_Delete(page);
            } else if (!merged) {
                merged = page;
            } else {
                for (cJSON *k = page->child, *next; k; k = next) {
                    next = k->next;
                    if (k->string && !cJSON_GetObjectItemCaseSensitive(merged, k->string))
                        cJSON_AddItemToObject(merged, k->string, cJSON_DetachItemViaPointer(page, k));
                }
                cJSON_Delete(page);
            }
        }
        if (merged) {
            cJSON_DeleteItemFromObjectCaseSensitive(pages, new_id); /* a page left by a deleted device */
            cJSON_AddItemToObject(pages, new_id, merged);
        }
    }
    /* the Bluetooth map's keyboard: activity id -> the device that gets the typing */
    cJSON *targets = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(map, "keyboard"), "targets");
    for (cJSON *t = targets ? targets->child : NULL, *next; t; t = next) {
        next = t->next;
        if (source_of(remap, t)) {
            if (t->string) cJSON_ReplaceItemInObjectCaseSensitive(targets, t->string, cJSON_CreateString(new_id));
            changed++;
        }
    }
    changed += rewrite_node(map, remap, new_id);
    return changed;
}

int device_combine_rewrite_layouts(cJSON *root, const cJSON *remap, const char *new_id) {
    if (!cJSON_IsObject(root)) return 0;
    int changed = 0;
    cJSON *layouts = cJSON_GetObjectItemCaseSensitive(root, "layouts");
    if (cJSON_IsObject(layouts)) {
        static const char *const prefixes[] = { "device_", "web_device_" };
        for (size_t k = 0; k < 2; k++) {
            cJSON *taken = NULL;
            const cJSON *dev;
            cJSON_ArrayForEach(dev, remap) {
                char key[96];
                snprintf(key, sizeof(key), "%s%s", prefixes[k], dev->string);
                cJSON *l = cJSON_DetachItemFromObjectCaseSensitive(layouts, key);
                if (!l) continue;
                changed++;
                if (!taken) taken = l;
                else cJSON_Delete(l);
            }
            if (taken) {
                char key[96];
                snprintf(key, sizeof(key), "%s%s", prefixes[k], new_id);
                cJSON_DeleteItemFromObjectCaseSensitive(layouts, key);
                cJSON_AddItemToObject(layouts, key, taken);
            }
        }
    }
    changed += rewrite_node(root, remap, new_id);
    return changed;
}
