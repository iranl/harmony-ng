#include "backup_gist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "http_util.h"

static void copy_str(char *dst, size_t sz, const cJSON *item)
{
    const char *v = cJSON_GetStringValue(item);
    snprintf(dst, sz, "%s", v ? v : "");
}

static long long get_num(const cJSON *obj, const char *key)
{
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(n) ? (long long)n->valuedouble : 0;
}

/* a file name the Hub made: letters, digits, '-', '_', '.', ending in .json */
static int name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n < 6 || n >= GIST_NAME_MAX || strcmp(name + n - 5, ".json") != 0) return 0;
    for (size_t i = 0; i < n; i++) {
        char ch = name[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '-' || ch == '_' || ch == '.'))
            return 0;
    }
    return 1;
}

int gist_conf_parse(const char *json, gist_conf *c)
{
    memset(c, 0, sizeof(*c));
    cJSON *root = json ? cJSON_Parse(json) : NULL;
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }
    c->enabled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "enabled"));
    const char *sched = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "schedule"));
    c->weekly = sched && strcmp(sched, "weekly") == 0;
    copy_str(c->token, sizeof c->token, cJSON_GetObjectItemCaseSensitive(root, "token"));
    copy_str(c->passphrase, sizeof c->passphrase, cJSON_GetObjectItemCaseSensitive(root, "passphrase"));
    copy_str(c->owner, sizeof c->owner, cJSON_GetObjectItemCaseSensitive(root, "owner"));
    copy_str(c->gist_id, sizeof c->gist_id, cJSON_GetObjectItemCaseSensitive(root, "gist_id"));
    copy_str(c->html_url, sizeof c->html_url, cJSON_GetObjectItemCaseSensitive(root, "html_url"));
    copy_str(c->last_hash, sizeof c->last_hash, cJSON_GetObjectItemCaseSensitive(root, "last_hash"));
    copy_str(c->last_error, sizeof c->last_error, cJSON_GetObjectItemCaseSensitive(root, "last_error"));
    c->last_auto = get_num(root, "last_auto");
    c->last_try = get_num(root, "last_try");
    c->last_ok = get_num(root, "last_ok");
    c->token_refused = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "token_refused"));
    const cJSON *f = NULL;
    cJSON_ArrayForEach(f, cJSON_GetObjectItemCaseSensitive(root, "files")) {
        if (c->nfiles >= GIST_FILES_MAX) break;
        gist_file *g = &c->files[c->nfiles];
        copy_str(g->name, sizeof g->name, cJSON_GetObjectItemCaseSensitive(f, "name"));
        if (!name_ok(g->name)) continue;
        g->manual = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(f, "manual"));
        g->time = get_num(f, "time");
        g->size = (long)get_num(f, "size");
        copy_str(g->label, sizeof g->label, cJSON_GetObjectItemCaseSensitive(f, "label"));
        c->nfiles++;
    }
    cJSON_Delete(root);
    return 0;
}

static cJSON *files_json(const gist_conf *c)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < c->nfiles; i++) {
        const gist_file *g = &c->files[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", g->name);
        cJSON_AddBoolToObject(o, "manual", g->manual);
        cJSON_AddNumberToObject(o, "time", (double)g->time);
        cJSON_AddNumberToObject(o, "size", (double)g->size);
        if (g->label[0]) cJSON_AddStringToObject(o, "label", g->label);
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

char *gist_conf_print(const gist_conf *c)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", c->enabled);
    cJSON_AddStringToObject(o, "schedule", c->weekly ? "weekly" : "daily");
    cJSON_AddStringToObject(o, "token", c->token);
    cJSON_AddStringToObject(o, "passphrase", c->passphrase);
    cJSON_AddStringToObject(o, "owner", c->owner);
    cJSON_AddStringToObject(o, "gist_id", c->gist_id);
    cJSON_AddStringToObject(o, "html_url", c->html_url);
    cJSON_AddStringToObject(o, "last_hash", c->last_hash);
    cJSON_AddNumberToObject(o, "last_auto", (double)c->last_auto);
    cJSON_AddNumberToObject(o, "last_try", (double)c->last_try);
    cJSON_AddNumberToObject(o, "last_ok", (double)c->last_ok);
    cJSON_AddStringToObject(o, "last_error", c->last_error);
    if (c->token_refused) cJSON_AddTrueToObject(o, "token_refused");
    cJSON_AddItemToObject(o, "files", files_json(c));
    char *out = cJSON_Print(o);
    cJSON_Delete(o);
    return out;
}

cJSON *gist_conf_public(const gist_conf *c, int running, long long now)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", c->enabled);
    cJSON_AddStringToObject(o, "schedule", c->weekly ? "weekly" : "daily");
    cJSON_AddBoolToObject(o, "has_token", c->token[0] != 0);
    cJSON_AddBoolToObject(o, "has_passphrase", c->passphrase[0] != 0);
    cJSON_AddStringToObject(o, "owner", c->owner);
    cJSON_AddStringToObject(o, "gist_id", c->gist_id);
    cJSON_AddStringToObject(o, "html_url", c->html_url);
    cJSON_AddNumberToObject(o, "auto_keep", GIST_AUTO_KEEP);
    cJSON_AddNumberToObject(o, "manual_max", GIST_MANUAL_MAX);
    cJSON_AddNumberToObject(o, "manual_count", gist_manual_count(c));
    cJSON_AddBoolToObject(o, "running", running);
    cJSON_AddNumberToObject(o, "last_try", (double)c->last_try);
    cJSON_AddNumberToObject(o, "last_ok", (double)c->last_ok);
    cJSON_AddStringToObject(o, "last_error", c->last_error);
    cJSON_AddNumberToObject(o, "next_auto", (double)gist_next_auto(c, now));
    cJSON_AddItemToObject(o, "files", files_json(c));
    return o;
}

static int ready(const gist_conf *c)
{
    return c->enabled && c->token[0] && c->passphrase[0];
}

long long gist_next_auto(const gist_conf *c, long long now)
{
    if (!ready(c)) return 0;
    long long every = c->weekly ? 7 * GIST_DAY : GIST_DAY;
    long long wait = c->token_refused ? GIST_DAY : 3600;
    /* the first one at once (the next check), then every period; a failed try waits */
    long long next = c->last_auto ? c->last_auto + every : (c->last_try ? c->last_try + wait : now);
    if (c->last_try > c->last_auto && c->last_try + wait > next) next = c->last_try + wait;
    return next;
}

int gist_auto_due(const gist_conf *c, long long now)
{
    if (!ready(c) || now < GIST_CLOCK_VALID) return 0;
    return now >= gist_next_auto(c, now);
}

int gist_manual_count(const gist_conf *c)
{
    int n = 0;
    for (int i = 0; i < c->nfiles; i++) n += c->files[i].manual;
    return n;
}

void gist_file_name(char *out, size_t sz, int manual, long long now)
{
    time_t t = (time_t)now;
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(out, sz, "harmony-ng-%s-%04d%02d%02d-%02d%02d%02d.json", manual ? "manual" : "auto",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

int gist_plan_upload(const gist_conf *c, int manual, long long now, const char *hash, gist_plan *p)
{
    memset(p, 0, sizeof(*p));
    if (manual && gist_manual_count(c) >= GIST_MANUAL_MAX) return GIST_PLAN_MANUAL_FULL;
    if (!manual && hash && c->last_hash[0] && strcmp(hash, c->last_hash) == 0) return GIST_PLAN_UNCHANGED;
    gist_file_name(p->name, sizeof p->name, manual, now);
    /* two backups in the same second (a manual one right after another): never the same name */
    for (int n = 2; gist_conf_find(c, p->name) && n < 100; n++) {
        char base[GIST_NAME_MAX];
        gist_file_name(base, sizeof base, manual, now);
        base[strlen(base) - 5] = '\0';
        snprintf(p->name, sizeof p->name, "%s-%d.json", base, n);
    }
    if (manual) return GIST_PLAN_OK;
    /* the automatic files, newest first: those from the GIST_AUTO_KEEP-th on go (the new one is
     * the first) */
    int idx[GIST_FILES_MAX], n = 0;
    for (int i = 0; i < c->nfiles; i++)
        if (!c->files[i].manual) idx[n++] = i;
    for (int i = 1; i < n; i++) {
        int k = idx[i], j = i - 1;
        while (j >= 0 && c->files[idx[j]].time < c->files[k].time) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = k;
    }
    for (int i = GIST_AUTO_KEEP - 1; i < n; i++)
        snprintf(p->deletes[p->ndel++], GIST_NAME_MAX, "%s", c->files[idx[i]].name);
    return GIST_PLAN_OK;
}

const gist_file *gist_conf_find(const gist_conf *c, const char *name)
{
    for (int i = 0; i < c->nfiles; i++)
        if (strcmp(c->files[i].name, name) == 0) return &c->files[i];
    return NULL;
}

int gist_conf_forget_file(gist_conf *c, const char *name)
{
    for (int i = 0; i < c->nfiles; i++) {
        if (strcmp(c->files[i].name, name) != 0) continue;
        memmove(&c->files[i], &c->files[i + 1], (size_t)(c->nfiles - i - 1) * sizeof(gist_file));
        c->nfiles--;
        return 0;
    }
    return -1;
}

void gist_conf_commit(gist_conf *c, const gist_plan *p, int manual, long long now, long size,
                      const char *label, const char *hash)
{
    for (int i = 0; i < p->ndel; i++) gist_conf_forget_file(c, p->deletes[i]);
    if (c->nfiles >= GIST_FILES_MAX) {
        /* cannot happen with the plan's removals; the oldest automatic one makes room */
        int oldest = -1;
        for (int i = 0; i < c->nfiles; i++)
            if (!c->files[i].manual && (oldest < 0 || c->files[i].time < c->files[oldest].time)) oldest = i;
        if (oldest < 0) return;
        gist_conf_forget_file(c, c->files[oldest].name);
    }
    gist_file *g = &c->files[c->nfiles++];
    memset(g, 0, sizeof(*g));
    snprintf(g->name, sizeof g->name, "%s", p->name);
    g->manual = manual;
    g->time = now;
    g->size = size;
    snprintf(g->label, sizeof g->label, "%s", label ? label : "");
    if (hash) snprintf(c->last_hash, sizeof c->last_hash, "%s", hash);
    if (!manual) c->last_auto = now;
    c->last_ok = now;
    c->last_error[0] = '\0';
}

char *gist_request_body(const char *desc, const char *name, const char *content, const gist_plan *p, int create)
{
    cJSON *o = cJSON_CreateObject();
    if (create) {
        cJSON_AddStringToObject(o, "description", desc);
        cJSON_AddBoolToObject(o, "public", 0);
    }
    cJSON *files = cJSON_AddObjectToObject(o, "files");
    cJSON *f = cJSON_AddObjectToObject(files, name);
    cJSON_AddStringToObject(f, "content", content);
    for (int i = 0; !create && p && i < p->ndel; i++) cJSON_AddNullToObject(files, p->deletes[i]);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

char *gist_delete_body(const char *name)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *files = cJSON_AddObjectToObject(o, "files");
    cJSON_AddNullToObject(files, name);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

int gist_scan_field(const char *json, const char *key, char *out, size_t sz)
{
    out[0] = '\0';
    if (!json) return -1;
    const char *end = strstr(json, "\"files\"");
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p || (end && p > end)) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != ':') return -1;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p++ != '"') return -1;
    size_t n = 0;
    while (*p && *p != '"' && *p != '\\') {
        if (n + 1 >= sz) return -1;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return *p == '"' && n > 0 ? 0 : -1;
}

char *gist_envelope(const uint8_t *sealed, size_t len, int manual, long long now)
{
    char *b64 = b64_encode(sealed, len);
    if (!b64) return NULL;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "format", GIST_ENVELOPE_FORMAT);
    cJSON_AddNumberToObject(o, "version", 1);
    cJSON_AddStringToObject(o, "encryption", "PBKDF2-HMAC-SHA256 + AES-256-GCM");
    cJSON_AddNumberToObject(o, "created", (double)now);
    cJSON_AddStringToObject(o, "kind", manual ? "manual" : "auto");
    cJSON_AddStringToObject(o, "data", b64);
    free(b64);
    char *out = cJSON_Print(o);
    cJSON_Delete(o);
    return out;
}

uint8_t *gist_envelope_data(const char *text, const cJSON *obj, size_t *len, const char **why)
{
    *len = 0;
    *why = "not an encrypted Harmony-NG backup";
    cJSON *parsed = NULL;
    if (!obj) {
        parsed = text ? cJSON_Parse(text) : NULL;
        obj = parsed;
    }
    const char *fmt = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, "format"));
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(obj, "version");
    const char *data = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, "data"));
    uint8_t *out = NULL;
    if (!fmt || strcmp(fmt, GIST_ENVELOPE_FORMAT) != 0 || !data) {
        /* nothing */
    } else if (!cJSON_IsNumber(ver) || ver->valuedouble != 1) {
        *why = "an encrypted backup of a newer Harmony-NG: update the Hub first";
    } else {
        out = b64_decode(data, len);
        if (!out || *len == 0) {
            free(out);
            out = NULL;
            *len = 0;
            *why = "the backup's data is not valid base64";
        }
    }
    cJSON_Delete(parsed);
    return out;
}

void gist_hash(const char *text, size_t len, char out[17])
{
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)text[i];
        h *= 1099511628211ULL;
    }
    snprintf(out, 17, "%016llx", (unsigned long long)h);
}

int gist_token_ok(const char *token)
{
    size_t n = token ? strlen(token) : 0;
    if (n < 20 || n > GIST_TOKEN_MAX) return 0;
    for (size_t i = 0; i < n; i++)
        if (token[i] <= ' ' || token[i] > '~') return 0;
    return 1;
}
