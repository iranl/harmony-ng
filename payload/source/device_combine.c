#include "device_combine.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "net_device.h"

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

cJSON *device_combine_build(const cJSON *devices, const cJSON *sources, const char *new_id, const char *name,
                            int (*single_tr)(const cJSON *dev), cJSON **remap, char *err, size_t err_sz) {
    *remap = NULL;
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
    for (int i = 1; i < n; i++) {
        int m = device_transports(src[i], NULL);
        static const int single[] = { DEV_TR_BT, DEV_TR_HTTP, DEV_TR_TCP, DEV_TR_MQTT };
        for (size_t k = 0; k < sizeof(single) / sizeof(single[0]); k++) {
            if (m & mask & single[k]) {
                snprintf(err, err_sz, "%.40s and %.40s both use %s: a device has one %s connection",
                         str_of(src[0], "name") ? str_of(src[0], "name") : ids[0],
                         str_of(src[i], "name") ? str_of(src[i], "name") : ids[i],
                         transport_label(single[k]), transport_label(single[k]));
                cJSON_Delete(plugins);
                goto fail;
            }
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
        /* the inputs, and the power sequences one after the other */
        const cJSON *in;
        cJSON *inputs = cJSON_GetObjectItemCaseSensitive(out, "inputs");
        cJSON_ArrayForEach(in, cJSON_GetObjectItemCaseSensitive(src[i], "inputs")) {
            if (!inputs) inputs = cJSON_AddArrayToObject(out, "inputs");
            const char *nm = str_of(in, "name");
            int dup = 0;
            const cJSON *have;
            cJSON_ArrayForEach(have, inputs) {
                const char *hn = str_of(have, "name");
                if (nm && hn && strcasecmp(nm, hn) == 0) dup = 1;
            }
            if (!dup) cJSON_AddItemToArray(inputs, cJSON_Duplicate(in, 1));
        }
        static const char *const seqs[] = { "powerOnSequence", "powerOffSequence" };
        for (size_t k = 0; k < 2; k++) {
            const cJSON *s = cJSON_GetObjectItemCaseSensitive(src[i], seqs[k]);
            if (!cJSON_IsArray(s) || !cJSON_GetArraySize(s)) continue;
            cJSON *o = cJSON_GetObjectItemCaseSensitive(out, seqs[k]);
            if (!cJSON_IsArray(o)) {
                cJSON_DeleteItemFromObjectCaseSensitive(out, seqs[k]);
                o = cJSON_AddArrayToObject(out, seqs[k]);
            }
            const cJSON *st;
            cJSON_ArrayForEach(st, s) cJSON_AddItemToArray(o, cJSON_Duplicate(st, 1));
        }
    }
    if (cJSON_GetArraySize(plugins) > 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(out, "plugins");
        cJSON_AddItemToObject(out, "plugins", plugins);
    } else {
        cJSON_Delete(plugins);
    }

    /* the commands, each in its own slot: a name a source before had on the same transport gets
     * the device's name after it; ids stay unless another source has the same */
    cJSON *cmds = cJSON_AddArrayToObject(out, "commands");
    map = cJSON_CreateObject();
    cJSON *slots = cJSON_CreateObject(); /* slot key -> 1 */
    cJSON *used_ids = cJSON_CreateObject();
    unsigned seq = 0;
    for (int i = 0; i < n; i++) {
        cJSON *entries = cJSON_AddArrayToObject(map, ids[i]);
        const char *dname = str_of(src[i], "name") ? str_of(src[i], "name") : ids[i];
        const cJSON *scp = cJSON_GetObjectItemCaseSensitive(src[i], "controlPort");
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(src[i], "commands")) {
            if (!cJSON_IsObject(c)) continue;
            const char *cname = str_of(c, "name");
            if (!cname || !cname[0]) continue;
            cJSON *nc = cJSON_Duplicate(c, 1);
            /* an infrared command keeps the outputs of its own device */
            const char *tr = str_of(nc, "transport");
            if (tr && strcasecmp(tr, "ir") == 0 && cJSON_IsNumber(scp) && scp->valueint != out_cp &&
                !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(nc, "port")) && scp->valueint > 0)
                cJSON_AddNumberToObject(nc, "port", scp->valueint);
            char key[200], newname[COMBINE_NAME_MAX + 1];
            snprintf(newname, sizeof(newname), "%s", cname);
            slot_key(nc, newname, key, sizeof(key));
            for (int tries = 1; cJSON_GetObjectItemCaseSensitive(slots, key) && tries < 100; tries++) {
                if (tries == 1) snprintf(newname, sizeof(newname), "%.*s (%.*s)", 30, cname, 28, dname);
                else snprintf(newname, sizeof(newname), "%.*s (%.*s) %d", 30, cname, 24, dname, tries);
                slot_key(nc, newname, key, sizeof(key));
            }
            cJSON_AddTrueToObject(slots, key);
            set_str(nc, "name", newname);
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
        cJSON *list = cJSON_GetObjectItemCaseSensitive(j, "deviceIds");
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
    cJSON *c;
    cJSON_ArrayForEach(c, j) {
        if (c->string && strcmp(c->string, "deviceIds") == 0) continue;
        if (cJSON_IsObject(c) || cJSON_IsArray(c)) changed += rewrite_node(c, remap, new_id);
    }
    return changed;
}

int device_combine_rewrite(cJSON *tree, const cJSON *remap, const char *new_id) {
    return tree ? rewrite_node(tree, remap, new_id) : 0;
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
