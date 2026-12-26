/* Home Assistant bridge, the catalog side: see ha_catalog.h (docs/API.md 12.2, 12.3) */
#define _GNU_SOURCE
#include "ha_catalog.h"

#include "cmd_icon.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------------------------------ */
/* Small helpers */

static const char *str_of(const cJSON *o, const char *k) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(j) && j->valuestring ? j->valuestring : NULL;
}

static void set_str(cJSON *o, const char *k, const char *v) {
    cJSON_DeleteItemFromObjectCaseSensitive(o, k);
    cJSON_AddStringToObject(o, k, v ? v : "");
}

static void set_item(cJSON *o, const char *k, cJSON *v) {
    cJSON_DeleteItemFromObjectCaseSensitive(o, k);
    if (v) cJSON_AddItemToObject(o, k, v);
}

/* text of 1..max bytes without '<', '>' or control characters */
static int text_ok(const cJSON *j, size_t max) {
    if (!cJSON_IsString(j) || !j->valuestring) return 0;
    size_t n = strlen(j->valuestring);
    if (n < 1 || n > max) return 0;
    for (const unsigned char *p = (const unsigned char *)j->valuestring; *p; p++) {
        if (*p < 0x20 || *p == 0x7f || *p == '<' || *p == '>') return 0;
    }
    return 1;
}

/* 1..max characters of letters, digits, '.', '_', '-', ':' */
static int key_ok(const cJSON *j, size_t max) {
    if (!cJSON_IsString(j) || !j->valuestring) return 0;
    size_t n = strlen(j->valuestring);
    if (n < 1 || n > max) return 0;
    for (const char *p = j->valuestring; *p; p++) {
        if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '_' || *p == '-' || *p == ':')) return 0;
    }
    return 1;
}

static int in_set(const char *s, const char *const *set) {
    for (int i = 0; s && set[i]; i++) {
        if (strcmp(s, set[i]) == 0) return 1;
    }
    return 0;
}

static const char *const k_kinds[] = {"button", "switch", "slider", "select", NULL};
static const char *const k_classes[] = {"power_on", "power_off", "power_toggle", "input", "wake",
                                        "toggle", "step", "action", NULL};
static const char *const k_state_fields[] = {"power", "muted", "level", "volume", "input",
                                             "color_temp", "hue", "mode", "fan_mode", NULL};

static void lower_copy(const char *in, char *out, size_t out_sz) {
    size_t i = 0;
    for (; in && in[i] && i + 1 < out_sz; i++) out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = '\0';
}

/* ------------------------------------------------------------------------------------------ */
/* Devices */

int ha_is_typed(const cJSON *dev) {
    const char *t = str_of(dev, "type");
    return t && strcasecmp(t, HA_DEVICE_TYPE) == 0;
}

int ha_is_device(const cJSON *dev) {
    /* without ha.key (a downgrade dropped it, 12.3 "Downgrade") the device is a plain one */
    return ha_is_typed(dev) && ha_key_of(dev) != NULL;
}

int ha_is_exported(const cJSON *item) {
    const cJSON *ha = cJSON_GetObjectItemCaseSensitive(item, "ha");
    const cJSON *ex = cJSON_GetObjectItemCaseSensitive(ha, "exported");
    return !cJSON_IsFalse(ex);
}

const char *ha_key_of(const cJSON *item) {
    return str_of(cJSON_GetObjectItemCaseSensitive(item, "ha"), "key");
}

void ha_id_text(const cJSON *dev, char *out, size_t out_sz) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(dev, "id");
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j) && j->valuedouble > -2147483649.0 && j->valuedouble < 2147483648.0)
        snprintf(out, out_sz, "%ld", (long)j->valuedouble);
}

static cJSON *devices_of(const cJSON *root) {
    cJSON *d = cJSON_GetObjectItemCaseSensitive(root, "devices");
    return cJSON_IsArray(d) ? d : NULL;
}

cJSON *ha_find_device(cJSON *devices_root, const char *id) {
    cJSON *d;
    if (!id || !id[0]) return NULL;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        char did[32];
        ha_id_text(d, did, sizeof(did));
        if (strcmp(did, id) == 0) return ha_is_device(d) ? d : NULL;
    }
    return NULL;
}

cJSON *ha_find_command(const cJSON *dev, const char *key) {
    cJSON *c;
    if (!key) return NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *k = ha_key_of(c);
        if (k && strcmp(k, key) == 0) return c;
    }
    return NULL;
}

void ha_counts(const cJSON *devices_root, int *devices, int *not_exported) {
    int n = 0, ne = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        if (!ha_is_device(d)) continue;
        n++;
        if (!ha_is_exported(d)) ne++;
    }
    if (devices) *devices = n;
    if (not_exported) *not_exported = ne;
}

/* ------------------------------------------------------------------------------------------ */
/* Ids */

long ha_max_device_id(const cJSON *devices_root) {
    /* read as long long and capped: long is 32 bits on the Hub (MIPS), and an id past
     * HA_ID_MAX would make max + 1 overflow. Such an id is never reached by counting up. */
    long max = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        char did[32];
        ha_id_text(d, did, sizeof(did));
        if (!did[0] || !isdigit((unsigned char)did[0])) continue;
        char *end = NULL;
        errno = 0;
        long long v = strtoll(did, &end, 10);
        if (errno || !end || *end || v > HA_ID_MAX) continue;
        if (v > max) max = (long)v;
    }
    return max;
}

int ha_id_retired(const cJSON *retired, const char *id) {
    const cJSON *e;
    cJSON_ArrayForEach(e, retired) {
        if (cJSON_IsString(e) && id && strcmp(e->valuestring, id) == 0) return 1;
    }
    return 0;
}

void ha_retire_id(cJSON *retired, const char *id) {
    if (!cJSON_IsArray(retired) || !id || !id[0] || ha_id_retired(retired, id)) return;
    cJSON_AddItemToArray(retired, cJSON_CreateString(id));
    while (cJSON_GetArraySize(retired) > HA_RETIRED_MAX) cJSON_DeleteItemFromArray(retired, 0);
}

/* ------------------------------------------------------------------------------------------ */
/* References */

cJSON *ha_refs_new(void) {
    return cJSON_CreateObject();
}

static cJSON *refs_entry(cJSON *refs, const char *id) {
    cJSON *e = cJSON_GetObjectItemCaseSensitive(refs, id);
    if (!e) {
        e = cJSON_CreateObject();
        cJSON_AddItemToObject(e, "n", cJSON_CreateObject());
        cJSON_AddItemToObject(e, "k", cJSON_CreateObject());
        cJSON_AddItemToObject(refs, id, e);
    }
    return e;
}

static void refs_mark(cJSON *refs, const char *id, int device, const char *name, const char *key) {
    if (!refs || !id || !id[0]) return;
    cJSON *e = refs_entry(refs, id);
    if (device && !cJSON_GetObjectItemCaseSensitive(e, "d")) cJSON_AddTrueToObject(e, "d");
    if (name && name[0]) {
        char low[160];
        lower_copy(name, low, sizeof(low));
        cJSON *n = cJSON_GetObjectItemCaseSensitive(e, "n");
        if (!cJSON_GetObjectItemCaseSensitive(n, low)) cJSON_AddTrueToObject(n, low);
    }
    if (key && key[0]) {
        cJSON *k = cJSON_GetObjectItemCaseSensitive(e, "k");
        if (!cJSON_GetObjectItemCaseSensitive(k, key)) cJSON_AddTrueToObject(k, key);
    }
}

static void id_of_value(const cJSON *j, char *out, size_t out_sz) {
    out[0] = '\0';
    if (cJSON_IsString(j) && j->valuestring) snprintf(out, out_sz, "%s", j->valuestring);
    else if (cJSON_IsNumber(j) && j->valuedouble > -2147483649.0 && j->valuedouble < 2147483648.0)
        snprintf(out, out_sz, "%ld", (long)j->valuedouble);
}

/* own: the id of the device whose own map page this is (NULL: none); its "deviceId" there names
 * its commands but does not keep the device */
static void refs_walk(cJSON *refs, const cJSON *node, int depth, const char *own) {
    if (!node || depth > 32) return;
    if (cJSON_IsObject(node)) {
        const cJSON *dj = cJSON_GetObjectItemCaseSensitive(node, "deviceId");
        if (!dj) dj = cJSON_GetObjectItemCaseSensitive(node, "targetDevice");
        if (dj) {
            char id[32];
            id_of_value(dj, id, sizeof(id));
            refs_mark(refs, id, !own || strcmp(id, own) != 0, str_of(node, "command"), NULL);
        }
        const cJSON *ids = cJSON_GetObjectItemCaseSensitive(node, "deviceIds");
        const cJSON *e;
        cJSON_ArrayForEach(e, (cJSON_IsArray(ids) ? ids : (const cJSON *)0)) {
            char id[32];
            id_of_value(e, id, sizeof(id));
            refs_mark(refs, id, !own || strcmp(id, own) != 0, NULL, NULL);
        }
    }
    const cJSON *c;
    cJSON_ArrayForEach(c, node) {
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) refs_walk(refs, c, depth + 1, own);
    }
}

void ha_refs_add_tree(cJSON *refs, const cJSON *tree) {
    refs_walk(refs, tree, 0, NULL);
}

/* 1 when list (devices or activities) has an item whose id is id */
static int list_has_id(const cJSON *list, const char *id) {
    const cJSON *x;
    cJSON_ArrayForEach(x, list) {
        char xid[32];
        id_of_value(cJSON_GetObjectItemCaseSensitive(x, "id"), xid, sizeof(xid));
        if (xid[0] && strcmp(xid, id) == 0) return 1;
    }
    return 0;
}

void ha_refs_add_map(cJSON *refs, const cJSON *map, const cJSON *devices_root, const cJSON *activities_root) {
    const cJSON *acts = cJSON_IsArray(activities_root) ? activities_root
                                                       : cJSON_GetObjectItemCaseSensitive(activities_root, "activities");
    const cJSON *devs = devices_of(devices_root);
    const cJSON *sec;
    cJSON_ArrayForEach(sec, map) {
        const char *k = sec->string ? sec->string : "";
        int is_act = strcmp(k, "activities") == 0, is_dev = strcmp(k, "devices") == 0;
        if (strcmp(k, "layers") == 0) continue; /* no editor shows a key layer: it holds nothing */
        if (!(is_act || is_dev) || !cJSON_IsObject(sec)) {
            if (cJSON_IsObject(sec) || cJSON_IsArray(sec)) refs_walk(refs, sec, 1, NULL);
            continue;
        }
        const cJSON *page;
        cJSON_ArrayForEach(page, sec) {
            const char *id = page->string ? page->string : "";
            if (is_act && strcmp(id, "-1") != 0 && strcmp(id, "default") != 0 && !list_has_id(acts, id)) continue;
            if (is_dev && !list_has_id(devs, id)) continue;
            refs_walk(refs, page, 2, is_dev ? id : NULL);
        }
    }
}

void ha_refs_add_devices(cJSON *refs, const cJSON *devices_root) {
    const cJSON *d;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        char own[32];
        ha_id_text(d, own, sizeof(own));
        static const char *const seqs[] = {"powerOnSequence", "powerOffSequence"};
        for (int s = 0; s < 2; s++) {
            const cJSON *st;
            cJSON_ArrayForEach(st, cJSON_GetObjectItemCaseSensitive(d, seqs[s])) {
                const char *cmd = str_of(st, "command");
                char sid[32];
                id_of_value(cJSON_GetObjectItemCaseSensitive(st, "deviceId"), sid, sizeof(sid));
                if (!sid[0] || strcmp(sid, "0") == 0) {
                    /* a power sequence step without deviceId (stored as "0" by sanitize_activity_steps)
                     * targets its own device (parse_steps); delays have no command */
                    if (!cmd || !cmd[0]) continue;
                    snprintf(sid, sizeof(sid), "%s", own);
                }
                /* a device's own sequence keeps its commands, not the device */
                refs_mark(refs, sid, strcmp(sid, own) != 0, cmd, NULL);
            }
        }
        char tid[32];
        id_of_value(cJSON_GetObjectItemCaseSensitive(d, "btTriggerDeviceId"), tid, sizeof(tid));
        if (tid[0]) refs_mark(refs, tid, strcmp(tid, own) != 0, str_of(d, "btTriggerCommandName"), NULL);
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            const char *tr = str_of(c, "transport");
            if (!tr || strcasecmp(tr, "ha") != 0 || ha_is_device(d)) continue;
            const cJSON *ha = cJSON_GetObjectItemCaseSensitive(c, "ha");
            char hid[32];
            id_of_value(cJSON_GetObjectItemCaseSensitive(ha, "device"), hid, sizeof(hid));
            refs_mark(refs, hid, 1, NULL, str_of(ha, "key"));
        }
    }
}

int ha_refs_device(const cJSON *refs, const char *id) {
    const cJSON *e = id ? cJSON_GetObjectItemCaseSensitive(refs, id) : NULL;
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "d"));
}

int ha_refs_command(const cJSON *refs, const char *id, const char *name, const char *key) {
    const cJSON *e = id ? cJSON_GetObjectItemCaseSensitive(refs, id) : NULL;
    if (!e) return 0;
    if (name) {
        char low[160];
        lower_copy(name, low, sizeof(low));
        if (cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(e, "n"), low)) return 1;
    }
    if (key && cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(e, "k"), key)) return 1;
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Removal */

static void set_exported(cJSON *item, int exported) {
    cJSON *ha = cJSON_GetObjectItemCaseSensitive(item, "ha");
    if (!cJSON_IsObject(ha)) return;
    cJSON_DeleteItemFromObjectCaseSensitive(ha, "exported");
    cJSON_AddBoolToObject(ha, "exported", exported ? 1 : 0);
}

int ha_prune(cJSON *devices_root, const cJSON *refs, ha_ids_t *ids) {
    cJSON *devs = devices_of(devices_root);
    int removed = 0;
    cJSON *d = devs ? devs->child : NULL;
    while (d) {
        cJSON *next = d->next;
        if (ha_is_device(d)) {
            char id[32];
            ha_id_text(d, id, sizeof(id));
            if (!ha_is_exported(d) && !ha_refs_device(refs, id)) {
                if (ids) ha_retire_id(ids->retired, id);
                if (ids && ids->removed) cJSON_AddItemToArray(ids->removed, cJSON_CreateString(id));
                cJSON_Delete(cJSON_DetachItemViaPointer(devs, d));
                removed++;
                d = next;
                continue;
            }
            cJSON *cmds = cJSON_GetObjectItemCaseSensitive(d, "commands");
            cJSON *c = cJSON_IsArray(cmds) ? cmds->child : NULL;
            while (c) {
                cJSON *cn = c->next;
                if (!ha_is_exported(c) && !ha_refs_command(refs, id, str_of(c, "name"), ha_key_of(c))) {
                    cJSON_Delete(cJSON_DetachItemViaPointer(cmds, c));
                    removed++;
                }
                c = cn;
            }
        }
        d = next;
    }
    return removed;
}

int ha_any_unexported(const cJSON *devices_root) {
    const cJSON *d;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        if (!ha_is_device(d)) continue;
        if (!ha_is_exported(d)) return 1;
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            if (!ha_is_exported(c)) return 1;
        }
    }
    return 0;
}

int ha_unexport_all(cJSON *devices_root, const cJSON *refs, ha_ids_t *ids, int *removed, int *kept) {
    int changed = 0, before = 0;
    cJSON *d;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        if (!ha_is_device(d)) continue;
        before++;
        if (ha_is_exported(d)) changed = 1;
        set_exported(d, 0);
        cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(d, "commands")) {
            if (ha_is_exported(c)) changed = 1;
            set_exported(c, 0);
        }
    }
    if (ha_prune(devices_root, refs, ids) > 0) changed = 1;
    int after = 0;
    ha_counts(devices_root, &after, NULL);
    if (removed) *removed = before - after;
    if (kept) *kept = after;
    return changed;
}

/* ------------------------------------------------------------------------------------------ */
/* The catalog's format */

#define FAIL(...) do { if (err && err_len) snprintf(err, err_len, __VA_ARGS__); return 400; } while (0)

static int kelvin_ok(const cJSON *j) {
    return cJSON_IsNumber(j) && j->valuedouble >= 1 && j->valuedouble <= 65535 &&
           j->valuedouble == (double)(int)j->valuedouble;
}

static int given(const cJSON *j) {
    return j && !cJSON_IsNull(j);
}

/* "range", "step" and "unit" of a slider (12.2): a white's kelvins have the range alone, which a
 * remote gets as two 16-bit numbers (RF_MSG_HA_STATE); a level has all three, a thermostat's
 * degrees, which it gets as text (RF_HA_TEXT_RANGE) */
static int check_range(const char *who, const cJSON *c, const char *kind, const char *sf, char *err, size_t err_len) {
    const cJSON *range = cJSON_GetObjectItemCaseSensitive(c, "range");
    const cJSON *step = cJSON_GetObjectItemCaseSensitive(c, "step");
    const cJSON *unit = cJSON_GetObjectItemCaseSensitive(c, "unit");
    int slider = strcmp(kind, "slider") == 0;
    int white = slider && sf && strcmp(sf, "color_temp") == 0, level = slider && sf && strcmp(sf, "level") == 0;
    if (!given(range) && !given(step) && !given(unit)) return 0;
    if (!white && !level) FAIL("%s: range: only for a slider with stateField color_temp or level", who);
    if (white && (given(step) || given(unit))) FAIL("%s: step, unit: only for a slider with stateField level", who);
    const cJSON *lo = cJSON_IsArray(range) ? cJSON_GetArrayItem(range, 0) : NULL;
    const cJSON *hi = cJSON_IsArray(range) ? cJSON_GetArrayItem(range, 1) : NULL;
    int two = cJSON_GetArraySize(range) == 2;
    if (white) {
        if (!two || !kelvin_ok(lo) || !kelvin_ok(hi) || lo->valuedouble >= hi->valuedouble)
            FAIL("%s: range: two whole numbers from 1 to 65535, the lower one first", who);
        return 0;
    }
    if (!given(range) || !given(step) || !given(unit)) FAIL("%s: range, step, unit: a level has all three or none", who);
    if (!two || !cJSON_IsNumber(lo) || !cJSON_IsNumber(hi) || !(lo->valuedouble >= HA_RANGE_MIN) ||
        !(hi->valuedouble <= HA_RANGE_MAX) || !(lo->valuedouble < hi->valuedouble))
        FAIL("%s: range: two numbers from %d to %d, the lower one first", who, HA_RANGE_MIN, HA_RANGE_MAX);
    /* a value travels as thousandths of the range (RF_MSG_HA_VALUE): a smaller step would get lost */
    double width = hi->valuedouble - lo->valuedouble;
    if (!cJSON_IsNumber(step) || !(step->valuedouble * 1000 >= width * 0.999999) || !(step->valuedouble <= width * 1.000001))
        FAIL("%s: step: from a thousandth of the range to all of it", who);
    if (!text_ok(unit, HA_UNIT_MAX))
        FAIL("%s: unit: 1 to %d bytes without <, > or control characters", who, HA_UNIT_MAX);
    return 0;
}

/* "by" of a slider (12.2): it can be changed by a step. Not a colour, which has no up and down */
static int check_by(const char *who, const cJSON *c, const char *kind, const char *sf, char *err, size_t err_len) {
    const cJSON *by = cJSON_GetObjectItemCaseSensitive(c, "by");
    if (!given(by)) return 0;
    if (!cJSON_IsBool(by)) FAIL("%s: by: true or false", who);
    if (cJSON_IsTrue(by) && (strcmp(kind, "slider") != 0 || (sf && strcmp(sf, "hue") == 0)))
        FAIL("%s: by: only for a slider, not with stateField hue", who);
    return 0;
}

/* Catalog command metadata rules (12.2): shared between ha_catalog_check() and import_take() */
static int check_cmd_fields(const char *who, const cJSON *c, char *err, size_t err_len) {
    if (!text_ok(cJSON_GetObjectItemCaseSensitive(c, "label"), HA_TEXT_MAX))
        FAIL("%s: label: 1 to %d bytes without <, > or control characters", who, HA_TEXT_MAX);
    const char *kind = str_of(c, "kind");
    if (!in_set(kind, k_kinds)) FAIL("%s: kind: button, switch, slider or select", who);
    const cJSON *opts = cJSON_GetObjectItemCaseSensitive(c, "options");
    if (strcmp(kind, "select") == 0) {
        int no = cJSON_IsArray(opts) ? cJSON_GetArraySize(opts) : -1;
        if (no < 1 || no > HA_MAX_OPTIONS) FAIL("%s: options: 1 to %d distinct strings", who, HA_MAX_OPTIONS);
        const cJSON *a;
        int ai = 0;
        cJSON_ArrayForEach(a, opts) {
            if (!text_ok(a, HA_OPTION_MAX))
                FAIL("%s: options: 1 to %d bytes without <, > or control characters", who, HA_OPTION_MAX);
            const cJSON *b;
            int bi = 0;
            cJSON_ArrayForEach(b, opts) {
                if (bi++ >= ai) break;
                if (strcmp(a->valuestring, b->valuestring) == 0) FAIL("%s: options: \"%s\" twice", who, a->valuestring);
            }
            ai++;
        }
    } else if (opts && !cJSON_IsNull(opts)) {
        FAIL("%s: options: only for kind select", who);
    }
    const cJSON *cls = cJSON_GetObjectItemCaseSensitive(c, "class");
    if (cls && !(cJSON_IsString(cls) && in_set(cls->valuestring, k_classes)))
        FAIL("%s: class: one of power_on, power_off, power_toggle, input, wake, toggle, step, action", who);
    const cJSON *sf = cJSON_GetObjectItemCaseSensitive(c, "stateField");
    if (sf && !(cJSON_IsString(sf) && in_set(sf->valuestring, k_state_fields)))
        FAIL("%s: stateField: one of power, muted, level, volume, input, color_temp, hue, mode, fan_mode", who);
    /* a remote knows both by the kind of the command: for a slider they are a light's colours */
    if (sf && (strcmp(sf->valuestring, "mode") == 0 || strcmp(sf->valuestring, "fan_mode") == 0) &&
        strcmp(kind, "select") != 0)
        FAIL("%s: stateField: %s only for kind select", who, sf->valuestring);
    int rc = check_range(who, c, kind, sf ? sf->valuestring : NULL, err, err_len);
    return rc ? rc : check_by(who, c, kind, sf ? sf->valuestring : NULL, err, err_len);
}

static int check_commands(const char *dkey, const cJSON *cmds, char *err, size_t err_len) {
    int n = cJSON_IsArray(cmds) ? cJSON_GetArraySize(cmds) : -1;
    if (n < 1 || n > HA_MAX_COMMANDS) FAIL("%s: commands: 1 to %d", dkey, HA_MAX_COMMANDS);
    const cJSON *c;
    int i = 0;
    cJSON_ArrayForEach(c, cmds) {
        if (!cJSON_IsObject(c)) FAIL("%s: commands: objects", dkey);
        const cJSON *jk = cJSON_GetObjectItemCaseSensitive(c, "key");
        if (!key_ok(jk, HA_KEY_MAX)) FAIL("%s: command key: 1 to %d of letters, digits, '.', '_', '-', ':'", dkey, HA_KEY_MAX);
        const char *ck = jk->valuestring;
        const cJSON *o;
        int j = 0;
        cJSON_ArrayForEach(o, cmds) {
            if (j++ >= i) break;
            const char *ok = str_of(o, "key");
            if (ok && strcmp(ok, ck) == 0) FAIL("%s/%s: command key twice", dkey, ck);
        }
        i++;
        if (!text_ok(cJSON_GetObjectItemCaseSensitive(c, "name"), HA_TEXT_MAX))
            FAIL("%s/%s: name: 1 to %d bytes without <, > or control characters", dkey, ck, HA_TEXT_MAX);
        char who[160];
        snprintf(who, sizeof(who), "%s/%s", dkey, ck);
        int rc = check_cmd_fields(who, c, err, err_len);
        if (rc) return rc;
    }
    return 0;
}

int ha_catalog_check(const cJSON *cat, char *err, size_t err_len) {
    if (!cJSON_IsObject(cat)) FAIL("catalog: an object");
    const char *inst = str_of(cat, "instance");
    size_t il = inst ? strlen(inst) : 0;
    int hex = il == 32;
    for (size_t i = 0; hex && i < il; i++) hex = isxdigit((unsigned char)inst[i]) != 0; /* either case (12.2) */
    if (!hex) FAIL("instance: 32 hex digits");
    if (!text_ok(cJSON_GetObjectItemCaseSensitive(cat, "name"), HA_TEXT_MAX))
        FAIL("name: 1 to %d bytes without <, > or control characters", HA_TEXT_MAX);
    const cJSON *devs = cJSON_GetObjectItemCaseSensitive(cat, "devices");
    int n = cJSON_IsArray(devs) ? cJSON_GetArraySize(devs) : -1;
    if (n < 0 || n > HA_MAX_DEVICES) FAIL("devices: 0 to %d entries", HA_MAX_DEVICES);
    const cJSON *d;
    int i = 0;
    cJSON_ArrayForEach(d, devs) {
        if (!cJSON_IsObject(d)) FAIL("devices: objects");
        const cJSON *jk = cJSON_GetObjectItemCaseSensitive(d, "key");
        if (!key_ok(jk, HA_KEY_MAX)) FAIL("device key: 1 to %d of letters, digits, '.', '_', '-', ':'", HA_KEY_MAX);
        const char *k = jk->valuestring;
        const cJSON *o;
        int j = 0;
        cJSON_ArrayForEach(o, devs) {
            if (j++ >= i) break;
            const char *ok = str_of(o, "key");
            if (ok && strcmp(ok, k) == 0) FAIL("%s: device key twice", k);
        }
        i++;
        if (!text_ok(cJSON_GetObjectItemCaseSensitive(d, "name"), HA_TEXT_MAX))
            FAIL("%s: name: 1 to %d bytes without <, > or control characters", k, HA_TEXT_MAX);
        if (!key_ok(cJSON_GetObjectItemCaseSensitive(d, "group"), HA_GROUP_MAX))
            FAIL("%s: group: 1 to %d of letters, digits, '.', '_', '-', ':'", k, HA_GROUP_MAX);
        const cJSON *area = cJSON_GetObjectItemCaseSensitive(d, "area");
        if (area && !cJSON_IsNull(area) && !text_ok(area, HA_TEXT_MAX))
            FAIL("%s: area: null or 1 to %d bytes without <, > or control characters", k, HA_TEXT_MAX);
        if (!cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(d, "state"))) FAIL("%s: state: true or false", k);
        int rc = check_commands(k, cJSON_GetObjectItemCaseSensitive(d, "commands"), err, err_len);
        if (rc) return rc;
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Merge */

void ha_merge_result_free(ha_merge_result_t *res) {
    if (!res) return;
    cJSON_Delete(res->devices);
    cJSON_Delete(res->kept_names);
    cJSON_Delete(res->clashes);
    cJSON_Delete(res->over);
    res->devices = res->kept_names = res->clashes = res->over = NULL;
}

static const cJSON *entry_by_key(const cJSON *entries, const char *key) {
    const cJSON *e;
    cJSON_ArrayForEach(e, entries) {
        const char *k = str_of(e, "key");
        if (k && key && strcmp(k, key) == 0) return e;
    }
    return NULL;
}

static cJSON *stored_by_key(const cJSON *list, const char *key) {
    cJSON *d;
    cJSON_ArrayForEach(d, list) {
        const char *k = ha_key_of(d);
        if (k && key && strcmp(k, key) == 0) return d;
    }
    return NULL;
}

/* A stored device the catalog does not list survives the merge only while something names it */
static int survives(const cJSON *h, const cJSON *entries, const cJSON *refs) {
    if (entry_by_key(entries, ha_key_of(h))) return 0; /* listed: it is the entry */
    char id[32];
    ha_id_text(h, id, sizeof(id));
    return ha_refs_device(refs, id);
}

static void add_clash(cJSON *clashes, const char *key, const char *name, const char *device) {
    cJSON *c = cJSON_CreateObject();
    cJSON_AddStringToObject(c, "key", key);
    cJSON_AddStringToObject(c, "name", name);
    if (device && device[0]) cJSON_AddStringToObject(c, "device", device);
    else cJSON_AddNullToObject(c, "device");
    cJSON_AddItemToArray(clashes, c);
}

/* The name a command of entry e has once merged: the stored one for a known key */
static const char *effective_name(const cJSON *stored_dev, const cJSON *cmd) {
    const cJSON *sc = stored_dev ? ha_find_command(stored_dev, str_of(cmd, "key")) : NULL;
    const char *sn = sc ? str_of(sc, "name") : NULL;
    return sn ? sn : str_of(cmd, "name");
}

/* The command of the merged device for catalog command c (sc: the stored one or NULL) */
static cJSON *merged_command(const cJSON *c, const cJSON *sc) {
    cJSON *m = sc ? cJSON_Duplicate(sc, 1) : cJSON_CreateObject();
    if (!sc) cJSON_AddStringToObject(m, "name", str_of(c, "name"));
    set_str(m, "label", str_of(c, "label"));
    set_str(m, "transport", "ha");
    set_str(m, "kind", str_of(c, "kind"));
    const cJSON *opts = cJSON_GetObjectItemCaseSensitive(c, "options");
    set_item(m, "options", cJSON_IsArray(opts) ? cJSON_Duplicate(opts, 1) : NULL);
    const cJSON *cls = cJSON_GetObjectItemCaseSensitive(c, "class");
    set_item(m, "class", cJSON_IsString(cls) ? cJSON_CreateString(cls->valuestring) : NULL);
    const cJSON *sf = cJSON_GetObjectItemCaseSensitive(c, "stateField");
    set_item(m, "stateField", cJSON_IsString(sf) ? cJSON_CreateString(sf->valuestring) : NULL);
    const cJSON *range = cJSON_GetObjectItemCaseSensitive(c, "range");
    set_item(m, "range", cJSON_IsArray(range) ? cJSON_Duplicate(range, 1) : NULL);
    const cJSON *step = cJSON_GetObjectItemCaseSensitive(c, "step");
    set_item(m, "step", cJSON_IsNumber(step) ? cJSON_Duplicate(step, 1) : NULL);
    const cJSON *unit = cJSON_GetObjectItemCaseSensitive(c, "unit");
    set_item(m, "unit", cJSON_IsString(unit) ? cJSON_CreateString(unit->valuestring) : NULL);
    set_item(m, "by", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(c, "by")) ? cJSON_CreateTrue() : NULL);
    /* fields of a command of another kind of device do not belong here */
    cJSON_DeleteItemFromObjectCaseSensitive(m, "keyCode");
    cJSON_DeleteItemFromObjectCaseSensitive(m, "raw");
    cJSON *ha = cJSON_CreateObject();
    cJSON_AddStringToObject(ha, "key", str_of(c, "key"));
    cJSON_AddTrueToObject(ha, "exported");
    set_item(m, "ha", ha);
    return m;
}

/* The merged device for entry e (stored: the stored one, or NULL with the new id) */
static cJSON *merged_device(const cJSON *e, const cJSON *stored, const char *new_id, cJSON *kept_names) {
    cJSON *m;
    if (stored) {
        m = cJSON_Duplicate(stored, 1);
    } else {
        m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", new_id);
        cJSON_AddStringToObject(m, "name", str_of(e, "name"));
        cJSON_AddNumberToObject(m, "powerOnDelay", 0);
        cJSON_AddNumberToObject(m, "interDeviceDelay", 0);
    }
    const char *ekey = str_of(e, "key");
    set_str(m, "name", str_of(e, "name"));
    set_str(m, "type", HA_DEVICE_TYPE);
    set_str(m, "source", "ha");
    set_str(m, "group", str_of(e, "group"));
    const cJSON *area = cJSON_GetObjectItemCaseSensitive(e, "area");
    set_item(m, "area", cJSON_IsString(area) ? cJSON_CreateString(area->valuestring) : cJSON_CreateNull());
    set_item(m, "stateSource", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "state")) ? cJSON_CreateString("ha") : NULL);
    cJSON *ha = cJSON_CreateObject();
    cJSON_AddStringToObject(ha, "key", ekey);
    cJSON_AddTrueToObject(ha, "exported");
    set_item(m, "ha", ha);

    cJSON *cmds = cJSON_CreateArray();
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(e, "commands")) {
        const cJSON *sc = stored ? ha_find_command(stored, str_of(c, "key")) : NULL;
        const char *sn = sc ? str_of(sc, "name") : NULL;
        const char *sent = str_of(c, "name");
        if (sn && sent && strcmp(sn, sent) != 0) {
            cJSON *k = cJSON_CreateObject();
            cJSON_AddStringToObject(k, "key", ekey);
            cJSON_AddStringToObject(k, "command", str_of(c, "key"));
            cJSON_AddStringToObject(k, "name", sn);
            cJSON_AddStringToObject(k, "sent", sent);
            cJSON_AddItemToArray(kept_names, k);
        }
        cJSON_AddItemToArray(cmds, merged_command(c, sc));
    }
    /* stored commands the entry no longer lists stay, not exported, after the listed ones */
    const cJSON *stored_cmds = stored ? cJSON_GetObjectItemCaseSensitive(stored, "commands") : NULL;
    const cJSON *s;
    cJSON_ArrayForEach(s, stored_cmds) {
        const char *sk = ha_key_of(s);
        int listed = 0;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(e, "commands")) {
            const char *ck = str_of(c, "key");
            if (sk && ck && strcmp(sk, ck) == 0) listed = 1;
        }
        if (listed) continue;
        cJSON *x = cJSON_Duplicate(s, 1);
        set_exported(x, 0);
        cJSON_AddItemToArray(cmds, x);
    }
    set_item(m, "commands", cmds);
    return m;
}

int ha_catalog_merge(cJSON *root, const cJSON *cat, const cJSON *refs, ha_ids_t *ids, ha_merge_result_t *res) {
    memset(res, 0, sizeof(*res));
    res->devices = cJSON_CreateArray();
    res->kept_names = cJSON_CreateArray();
    cJSON *devs = devices_of(root);
    if (!devs) {
        devs = cJSON_CreateArray();
        cJSON_AddItemToObject(root, "devices", devs);
    }
    const cJSON *entries = cJSON_GetObjectItemCaseSensitive(cat, "devices");

    /* the stored HomeAssistant devices, as they were */
    cJSON *old_ha = cJSON_CreateArray();
    const cJSON *d;
    cJSON_ArrayForEach(d, devs) {
        if (ha_is_device(d)) cJSON_AddItemToArray(old_ha, cJSON_Duplicate(d, 1));
    }

    /* The ids the new entries get, in catalog order (as the build below gives them) */
    long first_new = ids->next_id;
    long max_id = ha_max_device_id(root);
    if (max_id + 1 > first_new) first_new = max_id + 1;
    cJSON *new_ids = cJSON_CreateObject(); /* entry key -> the id it gets */
    {
        long n = first_new;
        const cJSON *x;
        cJSON_ArrayForEach(x, entries) {
            if (stored_by_key(old_ha, str_of(x, "key"))) continue;
            char nid[32];
            snprintf(nid, sizeof(nid), "%ld", n++);
            cJSON_AddStringToObject(new_ids, str_of(x, "key"), nid);
        }
    }

    /* Names: an entry may not take the name or the id of another device on the Hub (12.2) */
    cJSON *clashes = cJSON_CreateArray();
    const cJSON *e;
    cJSON_ArrayForEach(e, entries) {
        const char *ek = str_of(e, "key");
        const char *en = str_of(e, "name");
        const cJSON *own = stored_by_key(old_ha, ek);
        char own_id[32] = "";
        if (own) ha_id_text(own, own_id, sizeof(own_id));
        const char *with = NULL;
        char wid[32] = "";
        cJSON_ArrayForEach(d, devs) {
            char did[32];
            ha_id_text(d, did, sizeof(did));
            if (ha_is_device(d)) {
                if (strcmp(did, own_id) == 0) continue;
                /* another entry's device: compared through the entries below; one that leaves
                 * counts only while something keeps it */
                if (entry_by_key(entries, ha_key_of(d))) {
                    if (strcasecmp(en, did) == 0) { snprintf(wid, sizeof(wid), "%s", did); with = wid; break; }
                    continue;
                }
                if (!survives(d, entries, refs)) continue;
            }
            const char *dn = str_of(d, "name");
            if ((dn && strcasecmp(en, dn) == 0) || strcasecmp(en, did) == 0) {
                snprintf(wid, sizeof(wid), "%s", did);
                with = wid;
                break;
            }
        }
        if (!with) {
            const cJSON *o;
            cJSON_ArrayForEach(o, entries) {
                if (o == e) continue;
                const char *on = str_of(o, "name");
                /* the id another new entry of this catalog gets */
                const char *oid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(new_ids, str_of(o, "key")));
                if (oid && strcasecmp(en, oid) == 0) {
                    wid[0] = '\0'; /* no device has it yet */
                    with = "";
                    break;
                }
                if (on && strcasecmp(en, on) == 0) {
                    const cJSON *os = stored_by_key(old_ha, str_of(o, "key"));
                    if (os) ha_id_text(os, wid, sizeof(wid));
                    else wid[0] = '\0';
                    with = "";
                    break;
                }
            }
        }
        if (with) add_clash(clashes, ek, en, wid);
    }
    if (cJSON_GetArraySize(clashes) > 0) {
        res->code = 400;
        snprintf(res->error, sizeof(res->error), "device names already in use");
        res->clashes = clashes;
        cJSON_Delete(old_ha);
        cJSON_Delete(new_ids);
        return res->code;
    }
    cJSON_Delete(clashes);
    cJSON_Delete(new_ids);

    /* Command names: unique without case among the commands the device keeps (12.2) */
    cJSON_ArrayForEach(e, entries) {
        const char *ek = str_of(e, "key");
        const cJSON *own = stored_by_key(old_ha, ek);
        char own_id[32] = "";
        if (own) ha_id_text(own, own_id, sizeof(own_id));
        const cJSON *cmds = cJSON_GetObjectItemCaseSensitive(e, "commands");
        const cJSON *c;
        int i = 0;
        cJSON_ArrayForEach(c, cmds) {
            const char *n = effective_name(own, c);
            const cJSON *o;
            int j = 0;
            cJSON_ArrayForEach(o, cmds) {
                if (j++ >= i) break;
                if (strcasecmp(n, effective_name(own, o)) == 0) {
                    res->code = 400;
                    snprintf(res->error, sizeof(res->error), "%s/%s: name \"%s\" taken by another command", ek,
                             str_of(c, "key"), n);
                    cJSON_Delete(old_ha);
                    return res->code;
                }
            }
            /* stored commands the entry no longer lists, kept because something names them */
            const cJSON *own_cmds = own ? cJSON_GetObjectItemCaseSensitive(own, "commands") : NULL;
            const cJSON *s;
            cJSON_ArrayForEach(s, own_cmds) {
                const char *sk = ha_key_of(s);
                const char *sn = str_of(s, "name");
                const cJSON *listed = NULL;
                const cJSON *x;
                cJSON_ArrayForEach(x, cmds) {
                    const char *xk = str_of(x, "key");
                    if (sk && xk && strcmp(sk, xk) == 0) listed = x;
                }
                if (listed || !sn || !ha_refs_command(refs, own_id, sn, sk)) continue;
                if (strcasecmp(n, sn) == 0) {
                    res->code = 400;
                    snprintf(res->error, sizeof(res->error), "%s/%s: name \"%s\" taken by a command no longer "
                             "exported that is still used", ek, str_of(c, "key"), n);
                    cJSON_Delete(old_ha);
                    return res->code;
                }
            }
            i++;
        }
    }

    /* At most 64 HomeAssistant devices, exported or not (12.3) */
    int count = cJSON_GetArraySize(entries);
    cJSON *over = cJSON_CreateArray();
    cJSON_ArrayForEach(d, old_ha) {
        if (!survives(d, entries, refs)) continue;
        count++;
        char id[32];
        ha_id_text(d, id, sizeof(id));
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "deviceId", id);
        cJSON_AddStringToObject(o, "name", str_of(d, "name") ? str_of(d, "name") : "");
        cJSON_AddItemToArray(over, o);
    }
    if (count > HA_MAX_DEVICES) {
        res->code = 400;
        snprintf(res->error, sizeof(res->error), "at most %d Home Assistant devices: %d devices no longer exported "
                 "are still used (listed in \"devices\")", HA_MAX_DEVICES, cJSON_GetArraySize(over));
        res->over = over;
        cJSON_Delete(old_ha);
        return res->code;
    }
    cJSON_Delete(over);

    /* Build: the other devices first, then the entries in catalog order, then the stored devices
     * that left the export */
    long next = first_new;
    cJSON *plain = cJSON_CreateArray();
    while (cJSON_GetArraySize(devs) > 0) {
        cJSON *x = cJSON_DetachItemFromArray(devs, 0);
        if (ha_is_device(x)) cJSON_Delete(x);
        else cJSON_AddItemToArray(plain, x);
    }
    while (cJSON_GetArraySize(plain) > 0) cJSON_AddItemToArray(devs, cJSON_DetachItemFromArray(plain, 0));
    cJSON_Delete(plain);
    cJSON_ArrayForEach(e, entries) {
        const cJSON *stored = stored_by_key(old_ha, str_of(e, "key"));
        char nid[32] = "";
        if (!stored) snprintf(nid, sizeof(nid), "%ld", next++);
        cJSON *m = merged_device(e, stored, nid, res->kept_names);
        char mid[32];
        ha_id_text(m, mid, sizeof(mid));
        cJSON *a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "key", str_of(e, "key"));
        cJSON_AddStringToObject(a, "deviceId", mid);
        cJSON_AddItemToArray(res->devices, a);
        cJSON_AddItemToArray(devs, m);
    }
    cJSON_ArrayForEach(d, old_ha) {
        if (entry_by_key(entries, ha_key_of(d))) continue;
        cJSON *x = cJSON_Duplicate(d, 1);
        set_exported(x, 0);
        cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(x, "commands")) set_exported(c, 0);
        cJSON_AddItemToArray(devs, x);
    }

    /* what left the export and nothing names goes */
    cJSON *retired = cJSON_Duplicate(ids->retired, 1);
    if (!retired) retired = cJSON_CreateArray();
    ha_ids_t tmp = {next, retired, ids->removed}; /* the caller drops the removed devices' map pages */
    res->removed = ha_prune(root, refs, &tmp);

    /* changed: the stored HomeAssistant devices compared by key (their order does not count) */
    int changed = 0;
    int n_new = 0;
    cJSON_ArrayForEach(d, devs) {
        if (!ha_is_device(d)) continue;
        n_new++;
        const cJSON *o = stored_by_key(old_ha, ha_key_of(d));
        if (!o || !cJSON_Compare(o, d, 1)) changed = 1;
    }
    if (n_new != cJSON_GetArraySize(old_ha)) changed = 1;
    res->changed = changed;
    cJSON_Delete(old_ha);

    ids->next_id = tmp.next_id;
    cJSON_Delete(ids->retired);
    ids->retired = retired;
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Other writers */

const cJSON *ha_name_clash(const cJSON *devices_root, const char *name, const char *self_id) {
    const cJSON *d;
    if (!name || !name[0]) return NULL;
    cJSON_ArrayForEach(d, devices_of(devices_root)) {
        if (!ha_is_device(d)) continue;
        char did[32];
        ha_id_text(d, did, sizeof(did));
        if (self_id && strcmp(did, self_id) == 0) continue;
        const char *dn = str_of(d, "name");
        if ((dn && strcasecmp(dn, name) == 0) || strcasecmp(did, name) == 0) return d;
    }
    return NULL;
}

static int truthy(const cJSON *j) {
    return cJSON_IsTrue(j) || (cJSON_IsNumber(j) && j->valuedouble > 0) ||
           (cJSON_IsString(j) && j->valuestring && (strcmp(j->valuestring, "1") == 0 || strcasecmp(j->valuestring, "true") == 0));
}

/* the field of the save equals the stored one (type: any case) */
static int same_field(const char *k, const cJSON *pv, const cJSON *sv) {
    if (strcmp(k, "type") == 0 && cJSON_IsString(pv) && cJSON_IsString(sv))
        return strcasecmp(pv->valuestring, sv->valuestring) == 0;
    if (!sv) return cJSON_IsNull(pv);
    return cJSON_Compare(pv, sv, 1);
}

/* Power sequences of a Home Assistant device name its own commands only (12.3).
 * Shared by ha_device_save_apply() (keyed_only=0) and import_take() (keyed_only=1, since keyless
 * commands are dropped at the take). */
static int check_power_sequences(const char *who, const char *own_id, const cJSON *cmds,
                                 const cJSON *obj, int keyed_only, char *err, size_t err_len) {
    static const char *const seqs[] = {"powerOnSequence", "powerOffSequence"};
    for (int s = 0; s < 2; s++) {
        const cJSON *seq = cJSON_GetObjectItemCaseSensitive(obj, seqs[s]);
        if (!seq) continue;
        if (!cJSON_IsArray(seq)) FAIL("%s%s: a list of steps", who, seqs[s]);
        const cJSON *st;
        cJSON_ArrayForEach(st, seq) {
            if (!cJSON_IsObject(st)) FAIL("%s%s: each step must be an object", who, seqs[s]);
            const cJSON *sd = cJSON_GetObjectItemCaseSensitive(st, "deviceId");
            const char *cn = str_of(st, "command");
            if (!cn || !cn[0]) continue; /* a delay (parse_steps ignores a power step's deviceId) */
            char sid[32];
            id_of_value(sd, sid, sizeof(sid));
            /* sanitize_activity_steps() and the web UI write "0" for steps without a deviceId;
             * parse_steps() treats missing, empty and "0" as the device itself */
            int self_id = !sid[0] || strcmp(sid, "0") == 0;
            if (!self_id && strcmp(sid, own_id) != 0)
                FAIL("%s%s: a Home Assistant device's sequence names its own commands only", who, seqs[s]);
            int found = 0;
            const cJSON *c;
            cJSON_ArrayForEach(c, cmds) {
                if (keyed_only && !ha_key_of(c)) continue;
                const char *n = str_of(c, "name");
                if (cn && n && strcasecmp(cn, n) == 0) found = 1;
            }
            if (!found) FAIL("%s%s: no command \"%s\" on this device", who, seqs[s], cn ? cn : "");
        }
    }
    return 0;
}

int ha_device_save_apply(cJSON *dev, const cJSON *p, char *err, size_t err_len) {
    static const char *const catalog_fields[] = {"name", "type", "source", "group", "area", "stateSource", "ha",
                                                 "commands", NULL};
    char own[32];
    ha_id_text(dev, own, sizeof(own));
    for (int i = 0; catalog_fields[i]; i++) {
        const cJSON *pv = cJSON_GetObjectItemCaseSensitive(p, catalog_fields[i]);
        if (!pv) continue;
        if (!same_field(catalog_fields[i], pv, cJSON_GetObjectItemCaseSensitive(dev, catalog_fields[i])))
            FAIL("%s of a Home Assistant device is set by its catalog", catalog_fields[i]);
    }
    /* power sequences name the device's own commands only */
    static const char *const seqs[] = {"powerOnSequence", "powerOffSequence"};
    int src = check_power_sequences("", own, cJSON_GetObjectItemCaseSensitive(dev, "commands"), p, 0, err, err_len);
    if (src) return src;
    const cJSON *j;
    if ((j = cJSON_GetObjectItemCaseSensitive(p, "icon"))) {
        if (cJSON_IsString(j)) set_str(dev, "icon", j->valuestring);
        else if (cJSON_IsNumber(j)) set_item(dev, "icon", cJSON_CreateNumber(j->valueint));
        else set_item(dev, "icon", NULL);
    }
    static const char *const flags[] = {"hideOnRemote", "hideInDevicesTab", NULL};
    for (int i = 0; flags[i]; i++) {
        if (!(j = cJSON_GetObjectItemCaseSensitive(p, flags[i]))) continue;
        set_item(dev, flags[i], truthy(j) ? cJSON_CreateTrue() : NULL);
    }
    if ((j = cJSON_GetObjectItemCaseSensitive(p, "isPowerAlwaysOn")))
        set_item(dev, "isPowerAlwaysOn", cJSON_CreateBool(truthy(j)));
    static const char *const ints[] = {"powerOnDelay", "interDeviceDelay", "interKeyDelay", NULL};
    for (int i = 0; ints[i]; i++) {
        if (!(j = cJSON_GetObjectItemCaseSensitive(p, ints[i]))) continue;
        int v = cJSON_IsNumber(j) ? j->valueint : (cJSON_IsString(j) ? atoi(j->valuestring) : 0);
        if (i == 0) { /* powerOnDelay: 0..120000 ms (3.2) */
            if (v < 0) v = 0;
            if (v > 120000) v = 120000;
        }
        set_item(dev, ints[i], cJSON_CreateNumber(v));
    }
    for (int s = 0; s < 2; s++) {
        const cJSON *seq = cJSON_GetObjectItemCaseSensitive(p, seqs[s]);
        if (seq) set_item(dev, seqs[s], cJSON_Duplicate(seq, 1));
    }
    return 0;
}

static const cJSON *same_ha_command(const cJSON *dev, const cJSON *cmd) {
    if (!dev) return NULL;
    const cJSON *ha = cJSON_GetObjectItemCaseSensitive(cmd, "ha");
    char hid[32];
    id_of_value(cJSON_GetObjectItemCaseSensitive(ha, "device"), hid, sizeof(hid));
    const char *hk = str_of(ha, "key");
    const char *cmd_id = str_of(cmd, "id");
    const char *cmd_name = str_of(cmd, "name");
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *tr = str_of(c, "transport");
        if (!tr || strcasecmp(tr, "ha") != 0) continue;
        const cJSON *cha = cJSON_GetObjectItemCaseSensitive(c, "ha");
        char cid[32];
        id_of_value(cJSON_GetObjectItemCaseSensitive(cha, "device"), cid, sizeof(cid));
        const char *ck = str_of(cha, "key");
        if (strcmp(cid, hid) != 0 || !ck || !hk || strcmp(ck, hk) != 0) continue;
        const char *old_id = str_of(c, "id");
        const char *old_name = str_of(c, "name");
        if (cmd_id && old_id && strcmp(cmd_id, old_id) == 0) return c;
        if ((!cmd_id || !old_id) && cmd_name && old_name && strcasecmp(cmd_name, old_name) == 0) return c;
    }
    return NULL;
}

int ha_combined_check(const cJSON *root, const cJSON *dev, const cJSON *old_dev, char *err, size_t err_len) {
    const cJSON *trs = cJSON_GetObjectItemCaseSensitive(dev, "transports");
    const cJSON *first = cJSON_IsArray(trs) ? trs->child : NULL;
    if (cJSON_IsString(first) && strcasecmp(first->valuestring, "ha") == 0)
        FAIL("transports: \"ha\" may not be the first transport");
    const cJSON *c;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        const char *tr = str_of(c, "transport");
        if (!tr || strcasecmp(tr, "ha") != 0) continue;
        const char *cn = str_of(c, "name") ? str_of(c, "name") : "";
        const cJSON *ha = cJSON_GetObjectItemCaseSensitive(c, "ha");
        char hid[32];
        id_of_value(cJSON_GetObjectItemCaseSensitive(ha, "device"), hid, sizeof(hid));
        const char *hk = str_of(ha, "key");
        cJSON *target = ha_find_device((cJSON *)root, hid);
        const cJSON *tc = target ? ha_find_command(target, hk) : NULL;
        if (!tc) FAIL("command \"%s\": \"ha\" must name a Home Assistant device and one of its commands", cn);
        if (!same_ha_command(old_dev, c) && (!ha_is_exported(target) || !ha_is_exported(tc)))
            FAIL("command \"%s\": not exported by Home Assistant", cn);
    }
    return 0;
}

void ha_command_shape(cJSON *cmd, const cJSON *req) {
    if (!cmd) return;
    const cJSON *rha = req ? cJSON_GetObjectItemCaseSensitive(req, "ha") : NULL;
    cJSON *ha = cJSON_IsObject(rha) ? cJSON_Duplicate(rha, 1)
                                    : cJSON_DetachItemFromObjectCaseSensitive(cmd, "ha");
    /* only id, name, a valid icon (cmd_icon.h), transport and ha{device, key} (12.3) */
    cJSON *it = cmd->child;
    while (it) {
        cJSON *next = it->next;
        int keep = it->string && (strcmp(it->string, "id") == 0 || strcmp(it->string, "name") == 0 ||
                                  (strcmp(it->string, "icon") == 0 && cJSON_IsString(it) && cmd_icon_name_ok(it->valuestring)));
        if (!keep)
            cJSON_Delete(cJSON_DetachItemViaPointer(cmd, it));
        it = next;
    }
    cJSON_AddStringToObject(cmd, "transport", "ha");
    cJSON *clean = cJSON_AddObjectToObject(cmd, "ha");
    char hid[32];
    id_of_value(cJSON_GetObjectItemCaseSensitive(ha, "device"), hid, sizeof(hid));
    const char *hk = str_of(ha, "key");
    if (clean) {
        cJSON_AddStringToObject(clean, "device", hid);
        cJSON_AddStringToObject(clean, "key", hk ? hk : "");
    }
    cJSON_Delete(ha);
}

/* appends ", <id>" (or the first "<id>") to a list of ids in err, once */
static void ids_add(char *list, size_t len, const char *id) {
    char probe[40];
    snprintf(probe, sizeof(probe), " %s,", id);
    char have[HA_ERR_MAX + 4];
    snprintf(have, sizeof(have), " %s,", list);
    if (list[0] && strstr(have, probe)) return;
    size_t n = strlen(list);
    if (n + strlen(id) + 3 < len) snprintf(list + n, len - n, "%s%s", n ? ", " : "", id);
}

/* A backup of 4.1.0 or older has the range of a thermostat's target without its step and unit, which
 * that Hub did not know: the range goes too, and the next catalog brings all three */
static void drop_lone_range(cJSON *c) {
    const char *kind = str_of(c, "kind"), *sf = str_of(c, "stateField");
    if (!kind || strcmp(kind, "slider") != 0 || !sf || strcmp(sf, "level") != 0) return;
    if (given(cJSON_GetObjectItemCaseSensitive(c, "step")) || given(cJSON_GetObjectItemCaseSensitive(c, "unit"))) return;
    cJSON_DeleteItemFromObjectCaseSensitive(c, "range");
}

/* "Import on a Hub without them" (12.3): takes the file's devices in ha_in (each with ha.key) */
static int import_take(cJSON *devs, cJSON *ha_in, long *taken_max, char *err, size_t err_len) {
    int n = cJSON_GetArraySize(ha_in);
    if (n > HA_MAX_DEVICES) {
        if (err && err_len)
            snprintf(err, err_len, "the file has %d Home Assistant devices, at most %d are kept", n, HA_MAX_DEVICES);
        return 400;
    }
    long max = 0;
    const cJSON *h;
    cJSON_ArrayForEach(h, ha_in) {
        char id[32];
        ha_id_text(h, id, sizeof(id));
        const cJSON *hkey_j = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(h, "ha"), "key");
        const char *key = ha_key_of(h);
        if (!id[0]) {
            if (err && err_len) snprintf(err, err_len, "Home Assistant device %s of the file has no id", key);
            return 400;
        }
        if (!key_ok(hkey_j, HA_KEY_MAX)) {
            if (err && err_len)
                snprintf(err, err_len,
                         "Home Assistant device %s of the file: key: 1 to %d of letters, digits, '.', '_', '-', ':'",
                         id, HA_KEY_MAX);
            return 400;
        }
        const cJSON *name_j = cJSON_GetObjectItemCaseSensitive(h, "name");
        if (!text_ok(name_j, HA_TEXT_MAX)) {
            if (err && err_len)
                snprintf(err, err_len,
                         "Home Assistant device %s of the file: name: 1 to %d bytes without <, > or control characters",
                         id, HA_TEXT_MAX);
            return 400;
        }
        const char *name = name_j->valuestring;
        /* device catalog fields (12.2 / 12.3): group is required as in a catalog; optional fields
         * must obey the catalog's own rules */
        const cJSON *src_j = cJSON_GetObjectItemCaseSensitive(h, "source");
        if (src_j && !(cJSON_IsString(src_j) && strcmp(src_j->valuestring, "ha") == 0)) {
            if (err && err_len)
                snprintf(err, err_len, "Home Assistant device %s (\"%s\") of the file: source must be \"ha\"", id, name);
            return 400;
        }
        if (!key_ok(cJSON_GetObjectItemCaseSensitive(h, "group"), HA_GROUP_MAX)) {
            if (err && err_len)
                snprintf(err, err_len,
                         "Home Assistant device %s (\"%s\") of the file: group: "
                         "1 to %d of letters, digits, '.', '_', '-', ':'",
                         id, name, HA_GROUP_MAX);
            return 400;
        }
        const cJSON *area_j = cJSON_GetObjectItemCaseSensitive(h, "area");
        if (area_j && !cJSON_IsNull(area_j) && !text_ok(area_j, HA_TEXT_MAX)) {
            if (err && err_len)
                snprintf(err, err_len,
                         "Home Assistant device %s (\"%s\") of the file: area: "
                         "null or 1 to %d bytes without <, > or control characters",
                         id, name, HA_TEXT_MAX);
            return 400;
        }
        const cJSON *ss_j = cJSON_GetObjectItemCaseSensitive(h, "stateSource");
        if (ss_j && !(cJSON_IsString(ss_j) && strcmp(ss_j->valuestring, "ha") == 0)) {
            if (err && err_len)
                snprintf(err, err_len, "Home Assistant device %s (\"%s\") of the file: stateSource must be \"ha\"",
                         id, name);
            return 400;
        }
        /* against the file's other devices, and the earlier ones of these */
        const cJSON *o;
        cJSON_ArrayForEach(o, devs) {
            char oid[32];
            ha_id_text(o, oid, sizeof(oid));
            const char *on = str_of(o, "name");
            if (strcmp(oid, id) == 0 || strcasecmp(oid, name) == 0 || (on && strcasecmp(on, name) == 0) ||
                (on && strcasecmp(on, id) == 0)) {
                if (err && err_len)
                    snprintf(err, err_len, "Home Assistant device %s (\"%s\") of the file has the name or id of device "
                             "%s (\"%s\"): ids %s and %s", id, name, oid, on ? on : "", id, oid);
                return 400;
            }
        }
        cJSON_ArrayForEach(o, ha_in) {
            if (o == h) break;
            char oid[32];
            ha_id_text(o, oid, sizeof(oid));
            const char *on = str_of(o, "name");
            const char *ok = ha_key_of(o);
            if (strcmp(oid, id) == 0 || strcasecmp(oid, name) == 0 || (on && strcasecmp(on, name) == 0) ||
                (on && strcasecmp(on, id) == 0) || (ok && strcmp(ok, key) == 0)) {
                if (err && err_len)
                    snprintf(err, err_len, "Home Assistant devices %s and %s of the file share a name, an id or a key",
                             oid, id);
                return 400;
            }
        }
        /* its commands' keys, names and catalog fields (12.2): a repeated key makes merged_device()
         * drop one, equal names without case block later catalogs, and sanitize_ha_device() leaves
         * HA fields untouched */
        cJSON *c1;
        cJSON_ArrayForEach(c1, cJSON_GetObjectItemCaseSensitive(h, "commands")) {
            const char *k1 = ha_key_of(c1);
            if (!k1) continue;
            const cJSON *ck1_j = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(c1, "ha"), "key");
            if (!key_ok(ck1_j, HA_KEY_MAX)) {
                if (err && err_len)
                    snprintf(err, err_len,
                             "Home Assistant device %s (\"%s\") of the file: command key: "
                             "1 to %d of letters, digits, '.', '_', '-', ':'",
                             id, name, HA_KEY_MAX);
                return 400;
            }
            const cJSON *n1_j = cJSON_GetObjectItemCaseSensitive(c1, "name");
            if (!text_ok(n1_j, HA_TEXT_MAX)) {
                if (err && err_len)
                    snprintf(err, err_len,
                             "Home Assistant device %s (\"%s\") of the file: command \"%s\" name: "
                             "1 to %d bytes without <, > or control characters",
                             id, name, k1, HA_TEXT_MAX);
                return 400;
            }
            const char *n1 = n1_j->valuestring;
            char who[256];
            snprintf(who, sizeof(who), "Home Assistant device %s (\"%s\") of the file, command \"%s\"", id, name, k1);
            const cJSON *tr_j = cJSON_GetObjectItemCaseSensitive(c1, "transport");
            if (tr_j && !(cJSON_IsString(tr_j) && strcmp(tr_j->valuestring, "ha") == 0)) {
                if (err && err_len) snprintf(err, err_len, "%s: transport must be \"ha\"", who);
                return 400;
            }
            drop_lone_range(c1);
            int frc = check_cmd_fields(who, c1, err, err_len);
            if (frc) return frc;
            const cJSON *c2;
            cJSON_ArrayForEach(c2, cJSON_GetObjectItemCaseSensitive(h, "commands")) {
                if (c2 == c1) break;
                const char *k2 = ha_key_of(c2);
                if (!k2) continue;
                if (strcmp(k1, k2) == 0) {
                    if (err && err_len)
                        snprintf(err, err_len,
                                 "Home Assistant device %s (\"%s\") of the file has command key \"%s\" twice", id,
                                 name, k1);
                    return 400;
                }
                const char *n2 = str_of(c2, "name");
                if (n2 && strcasecmp(n1, n2) == 0) {
                    if (err && err_len)
                        snprintf(err, err_len,
                                 "Home Assistant device %s (\"%s\") of the file has command name \"%s\" twice", id,
                                 name, n1);
                    return 400;
                }
            }
        }
        {
            char dwho[160];
            snprintf(dwho, sizeof(dwho), "Home Assistant device %s (\"%s\") of the file: ", id, name);
            int prc = check_power_sequences(dwho, id, cJSON_GetObjectItemCaseSensitive(h, "commands"), h, 1, err, err_len);
            if (prc) return prc;
        }
        char *end = NULL;
        errno = 0;
        long long v = strtoll(id, &end, 10);
        if (!errno && end && !*end && v > max && v <= HA_ID_MAX) max = (long)v;
    }
    /* stored after every other device, out of the export until a catalog lists them */
    while (cJSON_GetArraySize(ha_in) > 0) {
        cJSON *x = cJSON_DetachItemFromArray(ha_in, 0);
        set_str(x, "type", HA_DEVICE_TYPE);
        set_str(x, "source", "ha");
        if (!cJSON_GetObjectItemCaseSensitive(x, "area")) cJSON_AddNullToObject(x, "area");
        {
            cJSON *ha = cJSON_CreateObject();
            cJSON_AddStringToObject(ha, "key", ha_key_of(x));
            cJSON_AddFalseToObject(ha, "exported");
            set_item(x, "ha", ha);
        }
        /* a command without ha.key is dropped: no catalog could find it, and it would stay
         * counted as exported for as long as the device lives */
        cJSON *cmds = cJSON_GetObjectItemCaseSensitive(x, "commands");
        cJSON *c = cJSON_IsArray(cmds) ? cmds->child : NULL;
        while (c) {
            cJSON *cn = c->next;
            const char *ck = ha_key_of(c);
            if (ck) {
                set_str(c, "transport", "ha");
                static const char *const optional[] = {"options", "range", "step", "unit", "by"};
                for (size_t k = 0; k < sizeof(optional) / sizeof(optional[0]); k++)
                    if (cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(c, optional[k])))
                        cJSON_DeleteItemFromObjectCaseSensitive(c, optional[k]);
                cJSON *cha = cJSON_CreateObject();
                cJSON_AddStringToObject(cha, "key", ck);
                cJSON_AddFalseToObject(cha, "exported");
                set_item(c, "ha", cha);
            } else {
                cJSON_Delete(cJSON_DetachItemViaPointer(cmds, c));
            }
            c = cn;
        }
        cJSON_AddItemToArray(devs, x);
    }
    if (taken_max) *taken_max = max;
    return 0;
}

int ha_import_merge(cJSON *imported_root, const cJSON *stored_root, const cJSON *retired, int have_instance,
                    long *taken_max, char *err, size_t err_len) {
    if (taken_max) *taken_max = 0;
    cJSON *devs = cJSON_GetObjectItemCaseSensitive(imported_root, "devices");
    if (!cJSON_IsArray(devs)) return 0;
    int stored_ha = 0;
    ha_counts(stored_root, &stored_ha, NULL);
    int take = !have_instance && stored_ha == 0;
    /* the file's devices of type HomeAssistant, with or without ha.key, leave the list; on a Hub
     * without them those with ha.key are taken (import_take) */
    cJSON *ha_in = cJSON_CreateArray();
    cJSON *d = devs->child;
    while (d) {
        cJSON *next = d->next;
        if (ha_is_typed(d)) {
            cJSON *x = cJSON_DetachItemViaPointer(devs, d);
            if (take && ha_is_device(x)) cJSON_AddItemToArray(ha_in, x);
            else cJSON_Delete(x);
        }
        d = next;
    }
    /* a device of the file may not take the name or the id of a stored one (12.2), nor an id
     * that once named one (haRetiredIds). The file's device is not renumbered: its activities,
     * key maps and the automations outside the Hub name it by that id. Every such id is named. */
    char by_id[HA_ERR_MAX] = "", by_retired[HA_ERR_MAX] = "", by_name[HA_ERR_MAX] = "";
    cJSON_ArrayForEach(d, devs) {
        char id[32];
        id_of_value(cJSON_GetObjectItemCaseSensitive(d, "id"), id, sizeof(id));
        const char *name = str_of(d, "name");
        const cJSON *with = name ? ha_name_clash(stored_root, name, NULL) : NULL;
        if (with) {
            ids_add(by_name, sizeof(by_name), id[0] ? id : "?");
        } else if (id[0] && ha_find_device((cJSON *)stored_root, id)) {
            ids_add(by_id, sizeof(by_id), id);
        } else if (id[0] && ha_id_retired(retired, id)) {
            ids_add(by_retired, sizeof(by_retired), id);
        }
    }
    if (by_id[0] || by_retired[0] || by_name[0]) {
        if (err && err_len) {
            snprintf(err, err_len, "devices of the file %s%s%s%s%s%s%s%s: give them other ids or names in the file%s",
                     by_id[0] ? "with ids of Home Assistant devices: " : "", by_id,
                     by_id[0] && (by_retired[0] || by_name[0]) ? "; " : "",
                     by_retired[0] ? "with ids that named Home Assistant devices: " : "", by_retired,
                     by_retired[0] && by_name[0] ? "; " : "",
                     by_name[0] ? "with names of Home Assistant devices: " : "", by_name,
                     by_retired[0] && stored_ha == 0 ? " (a forget that keeps no Home Assistant device frees "
                                                         "those ids)" : "");
        }
        cJSON_Delete(ha_in);
        return 400;
    }
    if (take) {
        int rc = import_take(devs, ha_in, taken_max, err, err_len);
        cJSON_Delete(ha_in);
        return rc;
    }
    cJSON_Delete(ha_in);
    /* the stored ones stay, after every other device */
    const cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(stored_root, "devices")) {
        if (ha_is_device(s)) cJSON_AddItemToArray(devs, cJSON_Duplicate(s, 1));
    }
    return 0;
}
