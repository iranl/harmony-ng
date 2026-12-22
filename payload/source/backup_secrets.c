#define _GNU_SOURCE /* strcasestr */
#include "backup_secrets.h"
#include "http_api_devices.h"
#include "net_device.h"
#include "plugin_mgr.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *str_of(const cJSON *o, const char *key) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, key));
    return v ? v : "";
}

/* A header or plugin setting that holds a credential, by its name: the user types these names, or
 * a plugin's manifest did not mark the field as a password */
static int name_is_secret(const char *name) {
    static const char *const parts[] = { "authoriz", "cookie", "token", "secret", "passw", "passphrase",
                                         "psk", "credential", NULL };
    static const char *const ends[] = { "auth", "key", "pin", "pwd", NULL };
    for (int i = 0; parts[i]; i++) {
        if (strcasestr(name, parts[i])) return 1;
    }
    size_t n = strlen(name);
    for (int i = 0; ends[i]; i++) {
        size_t e = strlen(ends[i]);
        if (n >= e && strcasecmp(name + n - e, ends[i]) == 0) return 1;
    }
    return 0;
}

/* One place of a device that holds a secret, blank or not */
struct place {
    cJSON *dev;
    const char *command; /* NULL: the device's own */
    char field[160];     /* httpPassword, http.httpToken, httpHeaders.Cookie, config.token, ... */
    cJSON *holder;       /* the object with the value */
    const char *key;     /* its name there */
    const cJSON *conn;   /* the connection it is sent over (a combined device's "http"), or */
    const cJSON *config; /* the plugin settings it belongs to, with their declared fields: */
    const cJSON *fields;
    const char *prefix;  /* and "config" or "plugins.<id>" */
    const cJSON *left_out; /* an import: the secrets the file lists, NULL otherwise */
};

/* --- Entries --- */

/* An id is a text or a number (old files) */
static int same_id(const cJSON *a, const cJSON *b) {
    char ta[32], tb[32];
    const char *sa = cJSON_GetStringValue(a), *sb = cJSON_GetStringValue(b);
    if (!sa && cJSON_IsNumber(a)) { snprintf(ta, sizeof(ta), "%.0f", a->valuedouble); sa = ta; }
    if (!sb && cJSON_IsNumber(b)) { snprintf(tb, sizeof(tb), "%.0f", b->valuedouble); sb = tb; }
    return sa && sb && strcmp(sa, sb) == 0;
}

static int same_entry(const cJSON *a, const cJSON *b) {
    static const char *const keys[] = { "section", "command", "field", NULL };
    for (int i = 0; keys[i]; i++) {
        if (strcmp(str_of(a, keys[i]), str_of(b, keys[i])) != 0) return 0;
    }
    const cJSON *ia = cJSON_GetObjectItemCaseSensitive(a, "id"), *ib = cJSON_GetObjectItemCaseSensitive(b, "id");
    return (!ia && !ib) || same_id(ia, ib);
}

static int entry_listed(const cJSON *list, const cJSON *entry) {
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, list) {
        if (same_entry(e, entry)) return 1;
    }
    return 0;
}

/* Takes entry; one that is there already is not added again */
static void entry_add(cJSON *list, cJSON *entry) {
    if (entry_listed(list, entry) || !cJSON_AddItemToArray(list, entry)) cJSON_Delete(entry);
}

static cJSON *section_entry(const char *section, const char *field) {
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "section", section);
    if (field) cJSON_AddStringToObject(e, "field", field);
    return e;
}

static cJSON *place_entry(const struct place *p) {
    cJSON *e = section_entry("devices", p->field);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(p->dev, "id");
    if (id) cJSON_AddItemToObject(e, "id", cJSON_Duplicate(id, 1));
    cJSON_AddStringToObject(e, "name", str_of(p->dev, "name"));
    if (p->command) cJSON_AddStringToObject(e, "command", p->command);
    return e;
}

/* --- The visit of a device's secrets --- */

/* Returns 1 to stop the visit */
typedef int (*place_fn)(struct place *p, void *ctx);

static int visit_headers(struct place *p, cJSON *owner, const char *prefix, place_fn fn, void *ctx) {
    cJSON *h = NULL;
    cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(owner, "httpHeaders")) {
        const char *name = str_of(h, "name");
        if (!name_is_secret(name)) continue;
        snprintf(p->field, sizeof(p->field), "%shttpHeaders.%s", prefix, name);
        p->holder = h;
        p->key = "value";
        if (fn(p, ctx)) return 1;
    }
    return 0;
}

static int visit_connection(struct place *p, cJSON *conn, const char *prefix, place_fn fn, void *ctx) {
    static const char *const keys[] = { "httpPassword", "httpToken", NULL };
    for (int i = 0; keys[i]; i++) {
        if (!cJSON_GetObjectItemCaseSensitive(conn, keys[i])) continue;
        snprintf(p->field, sizeof(p->field), "%s%s", prefix, keys[i]);
        p->holder = conn;
        p->key = keys[i];
        if (fn(p, ctx)) return 1;
    }
    return visit_headers(p, conn, prefix, fn, ctx);
}

/* A field of p->config: a password by the plugin's manifest or by its name, or listed by the file
 * (the plugin of a restored device may not be installed) */
static int config_key_is_secret(const struct place *p, const char *key) {
    const cJSON *f = NULL;
    cJSON_ArrayForEach(f, p->fields) {
        if (strcmp(str_of(f, "key"), key) == 0 && strcmp(str_of(f, "type"), "password") == 0) return 1;
    }
    if (name_is_secret(key)) return 1;
    if (!p->left_out) return 0;
    struct place named = { .dev = p->dev };
    snprintf(named.field, sizeof(named.field), "%s.%s", p->prefix, key);
    cJSON *entry = place_entry(&named);
    int listed = entry_listed(p->left_out, entry);
    cJSON_Delete(entry);
    return listed;
}

static int visit_config(struct place *p, cJSON *config, const char *plugin, const char *prefix,
                        place_fn fn, void *ctx) {
    if (!cJSON_IsObject(config) || !config->child) return 0;
    cJSON *def = plugin_mgr_get_device_definition(plugin);
    p->config = config;
    p->fields = cJSON_GetObjectItemCaseSensitive(def, "config_fields");
    p->prefix = prefix;
    int stop = 0;
    /* a visit may replace the value, not add or remove one */
    for (cJSON *v = config->child, *next; v && !stop; v = next) {
        next = v->next;
        if (!(cJSON_IsString(v) || cJSON_IsNumber(v)) || !config_key_is_secret(p, v->string)) continue;
        snprintf(p->field, sizeof(p->field), "%s.%s", prefix, v->string);
        p->holder = config;
        p->key = v->string;
        stop = fn(p, ctx);
    }
    p->config = p->fields = NULL;
    p->prefix = NULL;
    cJSON_Delete(def);
    return stop;
}

static int visit_device(cJSON *dev, const cJSON *left_out, place_fn fn, void *ctx) {
    struct place p = { .dev = dev, .left_out = left_out };
    cJSON *http = cJSON_GetObjectItemCaseSensitive(dev, "http"); /* of a combined device */
    p.conn = dev;
    if (visit_connection(&p, dev, "", fn, ctx)) return 1;
    if (http) {
        p.conn = http;
        if (visit_connection(&p, http, "http.", fn, ctx)) return 1;
    }
    cJSON *cmd = NULL;
    cJSON_ArrayForEach(cmd, cJSON_GetObjectItemCaseSensitive(dev, "commands")) {
        p.command = str_of(cmd, "name");
        if (visit_headers(&p, cmd, "", fn, ctx)) return 1;
    }
    p.command = NULL;
    p.conn = NULL;

    char plugin[64];
    plugin_mgr_device_plugin_id(dev, plugin, sizeof(plugin));
    if (visit_config(&p, cJSON_GetObjectItemCaseSensitive(dev, "config"), plugin, "config", fn, ctx)) return 1;
    cJSON *pc = NULL;
    cJSON_ArrayForEach(pc, cJSON_GetObjectItemCaseSensitive(dev, "plugins")) {
        /* the first plugin's settings are stored twice, also as "config": one secret */
        char prefix[80];
        snprintf(prefix, sizeof(prefix), "plugins.%s", pc->string);
        if (visit_config(&p, pc, pc->string, strcmp(pc->string, plugin) == 0 ? "config" : prefix, fn, ctx)) return 1;
    }
    return 0;
}

static int visit_devices(const cJSON *root, const cJSON *left_out, place_fn fn, void *ctx) {
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(root, "devices")) {
        if (visit_device(dev, left_out, fn, ctx)) return 1;
    }
    return 0;
}

/* The value is there: a text that is not empty, or a number */
static int place_filled(const struct place *p) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(p->holder, p->key);
    return cJSON_IsNumber(v) || (cJSON_IsString(v) && v->valuestring[0]);
}

void backup_secrets_add_section(cJSON *list, const char *section) {
    entry_add(list, section_entry(section, NULL));
}

/* --- Export --- */

static int strip_place(struct place *p, void *ctx) {
    if (!place_filled(p)) return 0;
    entry_add(ctx, place_entry(p));
    cJSON_ReplaceItemInObjectCaseSensitive(p->holder, p->key, cJSON_CreateString(""));
    return 0;
}

void backup_secrets_strip_devices(cJSON *root, cJSON *left_out) {
    visit_devices(root, NULL, strip_place, left_out);
}

void backup_secrets_strip_mqtt(cJSON *mqtt, cJSON *left_out) {
    if (str_of(mqtt, "password")[0]) entry_add(left_out, section_entry("mqtt", "password"));
    cJSON_DeleteItemFromObjectCaseSensitive(mqtt, "password");
}

/* --- Import --- */

/* The plugin settings but the secrets: the address is one of them, under a name only the plugin
 * knows, so a secret is kept only while all of them are the same */
static cJSON *config_without_secrets(const struct place *p) {
    cJSON *copy = cJSON_Duplicate(p->config, 1);
    for (cJSON *v = copy ? copy->child : NULL, *next; v; v = next) {
        next = v->next;
        if (config_key_is_secret(p, v->string)) cJSON_Delete(cJSON_DetachItemViaPointer(copy, v));
    }
    return copy;
}

static int same_target(const struct place *file, const struct place *stored) {
    if (file->config) {
        char a[64], b[64];
        plugin_mgr_device_plugin_id(file->dev, a, sizeof(a));
        plugin_mgr_device_plugin_id(stored->dev, b, sizeof(b));
        if (strcmp(a, b) != 0) return 0;
        cJSON *ca = config_without_secrets(file), *cb = config_without_secrets(stored);
        int same = cJSON_Compare(ca, cb, 1);
        cJSON_Delete(ca);
        cJSON_Delete(cb);
        return same;
    }
    const cJSON *ca = file->conn, *cb = stored->conn;
    return !net_address_changes(ca, cb) && strcmp(str_of(ca, "httpAuthType"), str_of(cb, "httpAuthType")) == 0 &&
           strcmp(str_of(ca, "httpUser"), str_of(cb, "httpUser")) == 0;
}

/* Fills the blank secret from the stored device's place with the same name */
static int fill_place(struct place *stored, void *ctx) {
    struct place *file = ctx;
    const char *cmd_s = stored->command ? stored->command : "", *cmd_f = file->command ? file->command : "";
    if (strcmp(stored->field, file->field) != 0 || strcmp(cmd_s, cmd_f) != 0) return 0;
    if (!place_filled(stored) || !same_target(file, stored)) return 0;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(stored->holder, stored->key);
    cJSON_ReplaceItemInObjectCaseSensitive(file->holder, file->key, cJSON_Duplicate(v, 1));
    return 1;
}

struct merge {
    const cJSON *stored, *left_out;
    struct backup_secrets_report *report;
};

static int merge_place(struct place *p, void *ctx) {
    struct merge *m = ctx;
    if (place_filled(p)) return 0;
    cJSON *entry = place_entry(p);
    cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, cJSON_GetObjectItemCaseSensitive(m->stored, "devices")) {
        if (!same_id(cJSON_GetObjectItemCaseSensitive(dev, "id"), cJSON_GetObjectItemCaseSensitive(p->dev, "id"))) continue;
        if (visit_device(dev, m->left_out, fill_place, p)) {
            entry_add(m->report->kept, entry);
            return 0;
        }
        break;
    }
    if (entry_listed(m->left_out, entry)) entry_add(m->report->missing, entry);
    else cJSON_Delete(entry);
    return 0;
}

static int collect_place(struct place *p, void *ctx) {
    if (place_filled(p)) entry_add(ctx, place_entry(p));
    return 0;
}

void backup_secrets_merge_devices(cJSON *root, const cJSON *stored, const cJSON *left_out,
                                  struct backup_secrets_report *report) {
    struct merge m = { stored, left_out, report };
    if (left_out) visit_devices(root, left_out, merge_place, &m);
    cJSON *before = cJSON_CreateArray(), *after = cJSON_CreateArray();
    visit_devices(stored, left_out, collect_place, before);
    visit_devices(root, left_out, collect_place, after);
    while (before && before->child) {
        cJSON *e = cJSON_DetachItemFromArray(before, 0);
        if (entry_listed(after, e) || entry_listed(report->missing, e)) cJSON_Delete(e);
        else entry_add(report->removed, e);
    }
    cJSON_Delete(before);
    cJSON_Delete(after);
}

static const char *mqtt_host(const cJSON *mqtt) {
    const char *host = str_of(mqtt, "host");
    return host[0] ? host : str_of(cJSON_GetObjectItemCaseSensitive(mqtt, "broker"), "host");
}

static int mqtt_port(const cJSON *mqtt) {
    const cJSON *port = cJSON_GetObjectItemCaseSensitive(mqtt, "port");
    return cJSON_IsNumber(port) && port->valueint > 0 ? port->valueint : 1883;
}

void backup_secrets_merge_mqtt(cJSON *mqtt, const cJSON *stored, const cJSON *left_out,
                               struct backup_secrets_report *report) {
    if (str_of(mqtt, "password")[0]) return;
    const char *password = str_of(stored, "password");
    cJSON *entry = section_entry("mqtt", "password");
    if (left_out && password[0] && strcasecmp(mqtt_host(mqtt), mqtt_host(stored)) == 0 &&
            mqtt_port(mqtt) == mqtt_port(stored) && strcmp(str_of(mqtt, "username"), str_of(stored, "username")) == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(mqtt, "password");
        cJSON_AddStringToObject(mqtt, "password", password);
        entry_add(report->kept, entry);
    } else if (entry_listed(left_out, entry)) {
        entry_add(report->missing, entry);
    } else if (password[0]) {
        entry_add(report->removed, entry);
    } else {
        cJSON_Delete(entry);
    }
}

/* --- Bluetooth keys --- */

static uint32_t be32(const unsigned char *b) {
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

int backup_secrets_bt_paired(const unsigned char *buf, size_t len) {
    /* an 8-byte header, then tag, length and value of each write; the last write of a tag counts,
     * a length of 0 deletes it. "BTL" + index is a link key, "BTD" + index an LE bond; the file
     * also holds the Hub's own identity, which is no pairing. */
    unsigned char paired[2][256] = { { 0 } };
    for (size_t pos = 8; pos + 8 <= len;) {
        const unsigned char *e = buf + pos;
        uint32_t size = be32(e + 4);
        if (size > len - pos - 8) break;
        if (memcmp(e, "BTL", 3) == 0 || memcmp(e, "BTD", 3) == 0) paired[e[2] == 'D'][e[3]] = size > 0;
        pos += 8 + size;
    }
    return memchr(paired, 1, sizeof(paired)) != NULL;
}
