#ifndef HARMONY_PLUGIN_CONFIG_H
#define HARMONY_PLUGIN_CONFIG_H

/* The declarative part of an update. No filesystem, process or network access.
 * Each supported source schema maps directly to the new schema. A field is
 * visited once, so even a two-way value swap cannot cascade. */
#include "plugin_mgr.h"
#include "cmd_ir_alt.h"
#include "net_device.h"
#include <string.h>

#define PLUGIN_CONFIG_NEED "config-migrations-v1"
#define PC_GET cJSON_GetObjectItemCaseSensitive
#define PC_STR(obj, key) cJSON_GetStringValue(PC_GET(obj, key))

static int pc_once(const cJSON *obj, const char *key) {
    int count = 0;
    const cJSON *v;
    cJSON_ArrayForEach(v, obj)
        if (v->string && !strcmp(v->string, key) && ++count > 1) return 0;
    return 1;
}

static int pc_schema_number(const cJSON *n) {
    return cJSON_IsNumber(n) && n->valueint >= 0 && n->valueint <= 65535 &&
           n->valueint == n->valuedouble ? n->valueint : -1;
}

static int pc_schema(const cJSON *manifest) {
    const cJSON *n = PC_GET(manifest, "config_schema");
    return n ? pc_schema_number(n) : 0;
}

/* Some older plugins declare a registration key as plain text. Protect
 * common credential names on both sides even when the type is misleading.
 * Authors must still mark other sensitive fields. */
static int pc_private_name(const char *key) {
    if (!key) return 0;
    const char *part = key;
    for (const char *p = key; *p; ++p)
        if (*p == '_' || *p == '-') part = p + 1;
    return !strcasecmp(part, "password") || !strcasecmp(part, "passphrase") ||
           !strcasecmp(part, "pin") || !strcasecmp(part, "psk") ||
           !strcasecmp(part, "token") || !strcasecmp(part, "secret") ||
           !strcasecmp(part, "credentials") || !strcasecmp(key, "regist_key") ||
           !strcasecmp(key, "registration_key") || !strcasecmp(key, "pairing_key") ||
           !strcasecmp(key, "api_key") || !strcasecmp(key, "private_key");
}

/* A correction can only carry a declared, non-password scalar to a field
 * of the same type. A missing or ambiguous declaration never grants access. */
static const char *pc_type(const cJSON *m, const char *key) {
    const cJSON *fields = PC_GET(PC_GET(m, "device_definition"), "config_fields"), *f;
    const char *found = NULL;
    if (!cJSON_IsArray(fields) || !plugin_mgr_is_safe_id(key)) return NULL;
    cJSON_ArrayForEach(f, fields) {
        const char *k = PC_STR(f, "key");
        if (!k || !pc_once(f, "key")) return NULL;
        if (strcmp(k, key)) continue;
        const cJSON *secret = PC_GET(f, "secret"), *sensitive = PC_GET(f, "sensitive");
        if (found || !pc_once(f, "type") || !pc_once(f, "secret") || !pc_once(f, "sensitive") ||
            (secret && !cJSON_IsFalse(secret)) || (sensitive && !cJSON_IsFalse(sensitive))) return NULL;
        found = PC_STR(f, "type");
        if (!found || (strcmp(found, "string") && strcmp(found, "number") &&
                       strcmp(found, "boolean"))) return NULL;
    }
    return found;
}

static int pc_scalar(const cJSON *v, const char *type) {
    if (!strcmp(type, "string")) return cJSON_IsString(v);
    if (!strcmp(type, "number")) return cJSON_IsNumber(v) && v->valueint == v->valuedouble;
    return cJSON_IsBool(v);
}

static int pc_valid_rule(const cJSON *rule, const cJSON *m, const cJSON *old) {
    const char *key = PC_STR(rule, "key"), *rename = PC_STR(rule, "rename_to");
    const cJSON *map = PC_GET(rule, "remap");
    if (!cJSON_IsObject(rule) || !plugin_mgr_is_safe_id(key) || pc_private_name(key) || pc_private_name(rename) ||
        (!rename && !map) || cJSON_GetArraySize(rule) != 1 + !!rename + !!map ||
        (rename && (!plugin_mgr_is_safe_id(rename) || !strcmp(rename, key)))) return 0;
    const char *type = pc_type(m, rename ? rename : key);
    if (!type) return 0;
    if (old) {
        const char *was = pc_type(old, key);
        if (!was || strcmp(type, was)) return 0;
    }
    if (!map) return 1;
    if (!cJSON_IsArray(map) || !map->child || cJSON_GetArraySize(map) > 32) return 0;
    const cJSON *pair, *p;
    cJSON_ArrayForEach(pair, map) {
        const cJSON *from = PC_GET(pair, "from"), *to = PC_GET(pair, "to");
        if (!cJSON_IsObject(pair) || cJSON_GetArraySize(pair) != 2 ||
            !pc_scalar(from, type) || !pc_scalar(to, type) ||
            cJSON_Compare(from, to, 1)) return 0;
        for (p = map->child; p != pair; p = p->next)
            if (cJSON_Compare(from, PC_GET(p, "from"), 1)) return 0;
    }
    return 1;
}

static int pc_valid_plan(const cJSON *plan, const cJSON *m, const cJSON *old) {
    const cJSON *rules = PC_GET(plan, "changes"), *rule, *prev;
    if (!cJSON_IsObject(plan) || cJSON_GetArraySize(plan) != 2 ||
        !cJSON_IsArray(rules) || cJSON_GetArraySize(rules) > 16) return 0;
    cJSON_ArrayForEach(rule, rules) {
        if (!pc_valid_rule(rule, m, old)) return 0;
        const char *a = PC_STR(rule, "key"), *b = PC_STR(rule, "rename_to");
        for (prev = rules->child; prev != rule; prev = prev->next) {
            const char *x = PC_STR(prev, "key"), *y = PC_STR(prev, "rename_to");
            if (!strcmp(x, a) || (b && !strcmp(x, b)) || (y && !strcmp(y, a)) ||
                (y && b && !strcmp(y, b))) return 0;
        }
    }
    return 1;
}

/* Old firmware already refuses an unknown "needs" entry. Require both the
 * opt-in and schema, including releases with no corrections of their own. */
static int pc_valid_manifest(const cJSON *m) {
    const cJSON *needs = PC_GET(m, "needs"), *steps = PC_GET(m, "config_migrations"), *v, *prev;
    int requested = 0;
    if (cJSON_IsArray(needs)) cJSON_ArrayForEach(v, needs)
        if (cJSON_IsString(v) && !strcmp(v->valuestring, PLUGIN_CONFIG_NEED)) requested++;
    if (!pc_once(m, "id") || !pc_once(m, "version") || !pc_once(m, "needs")) return 0;
    if (!requested && !steps && !PC_GET(m, "config_schema")) return 1;
    int schema = pc_schema(m);
    if (requested != 1 || schema < 1 || PC_GET(m, "remote_definition") ||
        !pc_once(m, "config_schema") || !pc_once(m, "config_migrations") ||
        !pc_once(m, "device_definition") ||
        !pc_once(PC_GET(m, "device_definition"), "config_fields") ||
        !cJSON_IsArray(PC_GET(PC_GET(m, "device_definition"), "config_fields"))) return 0;
    if (!steps) return 1;
    if (!cJSON_IsArray(steps) || cJSON_GetArraySize(steps) > 8) return 0;
    cJSON_ArrayForEach(v, steps) {
        int from = pc_schema_number(PC_GET(v, "from"));
        if (from < 0 || from >= schema || !pc_valid_plan(v, m, NULL)) return 0;
        for (prev = steps->child; prev != v; prev = prev->next)
            if (from == pc_schema_number(PC_GET(prev, "from"))) return 0;
    }
    return 1;
}

/* Returns an error instead of guessing about a downgrade, a skipped release,
 * an undeclared old key, or an old secret. Empty changes explicitly mean that
 * this particular source needs no rewrite. */
static int pc_select(const cJSON *old, const cJSON *m, const cJSON **rules) {
    *rules = NULL;
    int from = pc_schema(old), to = pc_schema(m);
    if (from < 0 || from > to || !pc_once(old, "config_schema") ||
        !pc_once(old, "id") || !pc_once(old, "version")) return -1;
    if (from == to) return 0;
    if (!pc_once(old, "device_definition") ||
        !pc_once(PC_GET(old, "device_definition"), "config_fields")) return -1;
    const cJSON *step;
    cJSON_ArrayForEach(step, PC_GET(m, "config_migrations")) {
        if (pc_schema_number(PC_GET(step, "from")) != from) continue;
        if (!pc_valid_plan(step, m, old)) return -1;
        const cJSON *list = PC_GET(step, "changes");
        if (list->child) *rules = list;
        return 0;
    }
    return -1;
}

static const cJSON *pc_mapped(const cJSON *v, const cJSON *rule) {
    const cJSON *pair;
    cJSON_ArrayForEach(pair, PC_GET(rule, "remap"))
        if (cJSON_Compare(v, PC_GET(pair, "from"), 1)) return PC_GET(pair, "to");
    return v;
}

/* irWhen references a setting by name. Carry that reference, never a code
 * or button, across a rename. Refuse a correction that changes the user's
 * existing IR/network route. Resolve per command on a combined device. */
static int pc_routes(cJSON *dev, const char *id, const cJSON *cfg, const cJSON *rules) {
    cJSON *cmd;
    int changed = 0;
    cJSON_ArrayForEach(cmd, PC_GET(dev, "commands")) {
        cJSON *when = PC_GET(cmd, "irWhen");
        if (!cmd_ir_when_ok(when) || device_command_is_macro(cmd)) continue;
        const char *transport = PC_STR(cmd, "transport");
        if (transport ? device_transport_bit(transport) != DEV_TR_PLUGIN :
            device_is_combined(dev) && device_command_transport(dev, cmd) != DEV_TR_PLUGIN) continue;
        char target[64];
        if (!device_command_plugin_id(dev, cmd, target, sizeof(target)) || strcmp(id, target)) continue;
        const cJSON *rule;
        cJSON_ArrayForEach(rule, rules) {
            const char *key = PC_STR(rule, "key"), *rename = PC_STR(rule, "rename_to");
            int moved = !strcmp(key, when->valuestring);
            if (!moved && (!rename || strcmp(rename, when->valuestring))) continue;
            const cJSON *v = PC_GET(cfg, key);
            const cJSON *after = v ? pc_mapped(v, rule) : (rename ? PC_GET(cfg, rename) : NULL);
            if (!pc_once(cmd, "irWhen") || !pc_once(cmd, "plugin") ||
                cmd_ir_switch_on(PC_GET(cfg, when->valuestring)) != cmd_ir_switch_on(after)) return -1;
            if (moved && rename) {
                if (!cJSON_SetValuestring(when, rename)) return -1;
                changed = 1;
            }
            break;
        }
    }
    return changed;
}

static int pc_apply_one(cJSON *cfg, const cJSON *rules, const cJSON *m) {
    if (!cfg) return 0;
    if (!cJSON_IsObject(cfg)) return -1;
    int changed = 0;
    const cJSON *rule;
    cJSON_ArrayForEach(rule, rules) {
        const char *key = PC_STR(rule, "key"), *rename = PC_STR(rule, "rename_to");
        if (!pc_once(cfg, key) || (rename && !pc_once(cfg, rename))) return -1;
        const cJSON *v = PC_GET(cfg, key);
        if (!v) continue;
        const char *type = pc_type(m, rename ? rename : key);
        /* New-device creation stores an unset optional number as an empty
         * string. Preserve that sentinel through a rename, never cast it to 0. */
        int unset = type && !strcmp(type, "number") && cJSON_IsString(v) && !v->valuestring[0];
        if (!type || (!unset && !pc_scalar(v, type))) return -1;
        const cJSON *next = pc_mapped(v, rule);
        if (!rename && next == v) continue;
        const cJSON *other = rename ? PC_GET(cfg, rename) : NULL;
        if (other) {
            if (!cJSON_Compare(other, next, 1)) return -1;
        } else {
            cJSON *copy = cJSON_Duplicate(next, 1);
            if (!copy || !(rename ? cJSON_AddItemToObject(cfg, rename, copy)
                                  : cJSON_ReplaceItemInObjectCaseSensitive(cfg, key, copy))) {
                cJSON_Delete(copy);
                return -1;
            }
        }
        if (rename) cJSON_DeleteItemFromObjectCaseSensitive(cfg, key);
        changed = 1;
    }
    return changed;
}

/* Operates on a throwaway snapshot. The caller never publishes partial results.
 * An IR + network device can expose the primary config in both locations. */
static int pc_apply(cJSON *root, const char *id, const cJSON *rules, const cJSON *m) {
    cJSON *devices = PC_GET(root, "devices"), *d;
    if (!cJSON_IsArray(devices) || !pc_once(root, "devices")) return -1;
    int count = 0;
    cJSON_ArrayForEach(d, devices) {
        char primary[64];
        int mine = plugin_mgr_device_plugin_id(d, primary, sizeof(primary)) && !strcmp(primary, id);
        cJSON *plugins = PC_GET(d, "plugins"), *nested = PC_GET(plugins, id);
        if (!mine && !nested) continue;
        cJSON *cfg = mine ? PC_GET(d, "config") : NULL;
        if (!pc_once(d, "plugin") || !pc_once(d, "type") || !pc_once(d, "plugins") ||
            !pc_once(plugins, id) || (mine && !pc_once(d, "config")) ||
            (plugins && !cJSON_IsObject(plugins)) ||
            (cfg && nested && !cJSON_Compare(cfg, nested, 1))) return -1;
        int refs = pc_routes(d, id, nested ? nested : cfg, rules);
        if (refs < 0) return -1;
        int a = pc_apply_one(cfg, rules, m), b = pc_apply_one(nested, rules, m);
        if (a < 0 || b < 0) return -1;
        count += a || b || refs;
    }
    return count;
}

#undef PC_STR
#undef PC_GET
#endif
