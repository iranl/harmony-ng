#define _GNU_SOURCE
#include "http_api_remote_plugins.h"
#include "remote_plugin_pkg.h"
#include "remote_plugin_catalog.h"
#include "remote_plugin_gateway.h"
#include "rf_plugin.h"
#include "harmony_version.h"
#include "http_util.h"
#include "http_auth.h"
#include "sha256.h"
#include "atomic_file.h"
#include "cJSON.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define RF_API_PORT          8092
#define CHECK_DIR_PREFIX     "/tmp/rplugin_check"
#define STAGE_MAX_AGE_S      (15 * 60)
#define TMP_KEEP_FREE        (2u * 1024u * 1024u) /* some Hubs have 32 MB of RAM */
#define RECORD_MAX           (128 * 1024)
#define WATCH_MAX_S          900
/* the radio as measured for the remote update (rf_ota.c: 263 chunks of 26 bytes a second); phase
 * 0 of the plan measures it for plugin packages */
#define RADIO_BYTES_PER_S    6500

static pthread_mutex_t s_rec_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_install_lock = PTHREAD_MUTEX_INITIALIZER; /* one install at a time */

/* ---------------------------------------------------------------- hub_rf */

static int rf_port(void) {
#ifdef TEST_HARNESS
    const char *p = getenv("HARMONY_TEST_RF_PORT");
    if (p && atoi(p) > 0) return atoi(p);
#endif
    return RF_API_PORT;
}

/* A request to hub_rf on the loopback; *out the answer's JSON. Returns the HTTP status or -1. */
static int rf_http(const char *method, const char *path, const char *body, int timeout_s, cJSON **out) {
    if (out) *out = NULL;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct timeval tv = { .tv_sec = timeout_s, .tv_usec = 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons((uint16_t)rf_port());
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int blen = body ? (int)strlen(body) : 0;
    char hdr[384];
    int n = snprintf(hdr, sizeof(hdr), "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
                     "Content-Length: %d\r\nConnection: close\r\n\r\n", method, path, blen);
    if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0 || n <= 0 || n >= (int)sizeof(hdr) ||
        send(s, hdr, (size_t)n, MSG_NOSIGNAL) != n || (blen && send(s, body, (size_t)blen, MSG_NOSIGNAL) != blen)) {
        close(s);
        return -1;
    }
    size_t cap = 16384, got = 0;
    char *resp = malloc(cap);
    if (!resp) { close(s); return -1; }
    for (;;) {
        if (got >= cap - 1) {
            char *bigger = cap < 65536 ? realloc(resp, cap * 2) : NULL;
            if (!bigger) break;
            resp = bigger;
            cap *= 2;
        }
        ssize_t r = recv(s, resp + got, cap - 1 - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(s);
    resp[got] = '\0';
    int status = -1;
    if (got == 0 || sscanf(resp, "HTTP/%*s %d", &status) != 1) status = -1;
    const char *b = strstr(resp, "\r\n\r\n");
    if (status > 0 && out && b) *out = cJSON_Parse(b + 4);
    free(resp);
    return status;
}

typedef struct {
    bool found, active, has_screen;
    int plugin_api, theme_api, libc;
    char remote_id[40];
    char model[32];
} slot_info_t;

static bool slot_info(int slot, slot_info_t *si) {
    memset(si, 0, sizeof(*si));
    cJSON *st = NULL;
    if (rf_http("GET", "/api/rf/status", NULL, 2, &st) != 200 || !st) { cJSON_Delete(st); return false; }
    const cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(st, "slots")) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(s, "slot");
        if (!cJSON_IsNumber(n) || n->valueint != slot) continue;
        si->found = true;
        si->active = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "active"));
        si->has_screen = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "has_screen"));
        const cJSON *v;
        if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(s, "plugin_api"))) si->plugin_api = v->valueint;
        if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(s, "theme_api"))) si->theme_api = v->valueint;
        if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(s, "libc"))) si->libc = v->valueint;
        if (cJSON_IsString(v = cJSON_GetObjectItemCaseSensitive(s, "remote_id")))
            snprintf(si->remote_id, sizeof(si->remote_id), "%s", v->valuestring);
        if (cJSON_IsString(v = cJSON_GetObjectItemCaseSensitive(s, "model")))
            snprintf(si->model, sizeof(si->model), "%s", v->valuestring);
    }
    cJSON_Delete(st);
    return si->found;
}

/* The record key of a remote: its factory unit id, so a slot change does not mix up two remotes */
static void record_key(int slot, const slot_info_t *si, char *out, size_t sz) {
    if (si->remote_id[0]) snprintf(out, sz, "%s", si->remote_id);
    else snprintf(out, sz, "slot%d", slot);
}

/* ---------------------------------------------------------------- installed list */

static cJSON *record_load(void) {
    size_t len = 0;
    char *txt = read_file_text_alloc(REMOTE_PLUGINS_FILE, RECORD_MAX, &len);
    cJSON *o = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        o = cJSON_CreateObject();
    }
    if (!cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(o, "remotes"))) {
        cJSON_DeleteItemFromObjectCaseSensitive(o, "remotes");
        cJSON_AddObjectToObject(o, "remotes");
    }
    return o;
}

static int record_save(cJSON *o) {
    char *txt = cJSON_PrintUnformatted(o);
    int rc = (txt && strlen(txt) < RECORD_MAX) ? atomic_file_write_str(REMOTE_PLUGINS_FILE, txt) : -1;
    free(txt);
    return rc;
}

static cJSON *record_plugins(cJSON *rec, const char *key, bool create) {
    cJSON *remotes = cJSON_GetObjectItemCaseSensitive(rec, "remotes");
    cJSON *r = cJSON_GetObjectItemCaseSensitive(remotes, key);
    if (!r && create) r = cJSON_AddObjectToObject(remotes, key);
    if (!r) return NULL;
    cJSON *p = cJSON_GetObjectItemCaseSensitive(r, "plugins");
    if (!p && create) p = cJSON_AddObjectToObject(r, "plugins");
    return p;
}

static void record_put(const char *key, const rpkg_manifest_t *m, const char *sha, bool accepted) {
    pthread_mutex_lock(&s_rec_lock);
    cJSON *rec = record_load();
    cJSON *plugins = record_plugins(rec, key, true);
    cJSON_DeleteItemFromObjectCaseSensitive(plugins, m->id);
    cJSON *e = cJSON_AddObjectToObject(plugins, m->id);
    cJSON_AddStringToObject(e, "type", m->type == RF_PLUGIN_TYPE_THEME ? "theme" : "app");
    cJSON_AddStringToObject(e, "name", m->name);
    cJSON_AddStringToObject(e, "version", m->version);
    cJSON_AddStringToObject(e, "sha256", sha ? sha : "");
    cJSON_AddNumberToObject(e, "installed_at", (double)time(NULL));
    if (m->type == RF_PLUGIN_TYPE_APP) {
        cJSON *perms = cJSON_AddArrayToObject(e, "permissions");
        for (int i = 0; i < m->permission_count; i++) cJSON_AddItemToArray(perms, cJSON_CreateString(m->permissions[i]));
        cJSON_AddBoolToObject(e, "accepted", accepted);
    }
    if (record_save(rec) != 0) fprintf(stderr, "[-] %s not saved\n", REMOTE_PLUGINS_FILE);
    cJSON_Delete(rec);
    pthread_mutex_unlock(&s_rec_lock);
}

static void record_drop(const char *key, const char *id) {
    pthread_mutex_lock(&s_rec_lock);
    cJSON *rec = record_load();
    cJSON *plugins = record_plugins(rec, key, false);
    if (plugins && cJSON_GetObjectItemCaseSensitive(plugins, id)) {
        cJSON_DeleteItemFromObjectCaseSensitive(plugins, id);
        record_save(rec);
    }
    cJSON_Delete(rec);
    pthread_mutex_unlock(&s_rec_lock);
}

cJSON *remote_plugins_record_entry(const char *key, const char *id) {
    pthread_mutex_lock(&s_rec_lock);
    cJSON *rec = record_load();
    cJSON *plugins = record_plugins(rec, key, false);
    cJSON *e = plugins ? cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(plugins, id), 1) : NULL;
    cJSON_Delete(rec);
    pthread_mutex_unlock(&s_rec_lock);
    return e;
}

bool remote_plugins_slot_key(int slot, char *out, size_t sz) {
    slot_info_t si;
    if (!slot_info(slot, &si)) return false;
    record_key(slot, &si, out, sz);
    return true;
}

int remote_plugins_send_to_app(int slot, const char *id, const char *msg) {
    cJSON *b = cJSON_CreateObject();
    if (!b) return -1;
    cJSON_AddStringToObject(b, "plugin", id);
    cJSON_AddStringToObject(b, "message", msg);
    char *txt = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    if (!txt) return -1;
    char path[48];
    snprintf(path, sizeof(path), "/api/rf/plugin-send?slot=%d", slot);
    int code = rf_http("POST", path, txt, 4, NULL);
    free(txt);
    return code == 200 ? 0 : -1;
}

/* ---------------------------------------------------------------- package checks */

static bool tmp_room(uint64_t need) {
    struct statvfs v;
    if (statvfs("/tmp", &v) != 0) return true;
    return (uint64_t)v.f_bavail * v.f_frsize >= need + TMP_KEEP_FREE;
}

/* The remote's room as it reported with its list ("space" of GET /api/rf/plugin-list); the same
 * sums as its own check, so a package it would refuse is not sent. A remote that did not report
 * it (no answer, or an older remote_ui) is let through: it checks again itself. */
static bool remote_room_ok(int slot, uint64_t packed, uint64_t unpacked, char *err, size_t err_sz) {
    char p[64];
    snprintf(p, sizeof(p), "/api/rf/plugin-list?slot=%d", slot);
    cJSON *rr = NULL;
    bool ok = true;
    if (rf_http("GET", p, NULL, 6, &rr) == 200 && rr) {
        const cJSON *s = cJSON_GetObjectItemCaseSensitive(rr, "space");
        const cJSON *df = cJSON_GetObjectItemCaseSensitive(s, "data_free_kb");
        const cJSON *dk = cJSON_GetObjectItemCaseSensitive(s, "data_keep_kb");
        const cJSON *tf = cJSON_GetObjectItemCaseSensitive(s, "tmp_free_kb");
        const cJSON *tn = cJSON_GetObjectItemCaseSensitive(s, "tmp_need_kb");
        if (cJSON_IsNumber(df) && cJSON_IsNumber(dk) && df->valuedouble > 0) {
            uint64_t need = (unpacked + 1023u) / 1024u + (uint64_t)dk->valuedouble;
            if ((uint64_t)df->valuedouble < need) {
                snprintf(err, err_sz, "not enough room on the remote: %llu KB free, the plugin needs %llu KB and %llu KB kept free",
                         (unsigned long long)df->valuedouble, (unsigned long long)((unpacked + 1023u) / 1024u),
                         (unsigned long long)dk->valuedouble);
                ok = false;
            }
        }
        if (ok && cJSON_IsNumber(tf) && cJSON_IsNumber(tn) && tf->valuedouble > 0 &&
            (uint64_t)tf->valuedouble < (packed + 1023u) / 1024u + (uint64_t)tn->valuedouble) {
            snprintf(err, err_sz, "not enough free memory on the remote to receive the package (%llu KB free in /tmp): restart the remote and try again",
                     (unsigned long long)tf->valuedouble);
            ok = false;
        }
    }
    cJSON_Delete(rr);
    return ok;
}

static int remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[320];
        snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
        remove_tree(sub);
    }
    if (d) closedir(d);
    return rmdir(path);
}

static int file_sha256_hex(const char *path, char out[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    sha256_ctx_t c;
    sha256_init(&c);
    unsigned char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) sha256_update(&c, buf, n);
    int err = ferror(f);
    fclose(f);
    if (err) return -1;
    uint8_t d[32];
    sha256_final(d, &c);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
    return 0;
}

/* Lists and unpacks a package archive as plugin_mgr.c does for Hub plugins: plain files and
 * folders only, no absolute or "../" name, no link; at most RPKG_MAX_UNPACKED bytes */
static int unpack_checked(const char *archive, const char *dir, char *err, size_t err_sz) {
    char list[128], cmd[512];
    snprintf(list, sizeof(list), "%s.list", dir);
    snprintf(cmd, sizeof(cmd), "export PATH=/cache/bin:/data/harmony/bin:$PATH; tar -tvzf '%s' > '%s' 2>/dev/null", archive, list);
    int ok = system(cmd) == 0;
    FILE *f = ok ? fopen(list, "r") : NULL;
    char line[512];
    unsigned long long total = 0;
    while (ok && f && fgets(line, sizeof(line), f)) {
        if (line[0] != '-' && line[0] != 'd') ok = 0;
        /* BusyBox tar (the Hub's) lists a hard link as a plain file, "-rw-r--r-- ... a -> b":
         * there this is the only listing check that refuses one */
        if (strstr(line, " -> ")) ok = 0;
        unsigned long long sz = 0;
        if (ok && sscanf(line, "%*s %*s %llu", &sz) == 1) total += sz;
        if (total > RPKG_MAX_UNPACKED) ok = 0;
    }
    if (f) fclose(f);
    if (ok) {
        snprintf(cmd, sizeof(cmd), "export PATH=/cache/bin:/data/harmony/bin:$PATH; tar -tzf '%s' > '%s' 2>/dev/null", archive, list);
        ok = system(cmd) == 0;
        f = ok ? fopen(list, "r") : NULL;
        while (ok && f && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            const char *name = line;
            while (name[0] == '.' && name[1] == '/') name += 2;
            if (name[0] == '/') ok = 0;
            for (const char *c = name; ok && *c;) {
                size_t len = strcspn(c, "/");
                if (len == 2 && c[0] == '.' && c[1] == '.') ok = 0;
                c += len;
                if (*c == '/') c++;
            }
        }
        if (f) fclose(f);
    }
    unlink(list);
    if (!ok) {
        snprintf(err, err_sz, "not a package archive (tar.gz of plain files, at most %u KB unpacked)", RPKG_MAX_UNPACKED / 1024);
        return RF_PLUGIN_ERR_ARCHIVE;
    }
    if (!tmp_room(total)) {
        snprintf(err, err_sz, "not enough free RAM on the Hub to check the package");
        return RF_PLUGIN_ERR_SPACE;
    }
    remove_tree(dir);
    if (mkdir(dir, 0700) != 0) {
        snprintf(err, err_sz, "cannot unpack on the Hub");
        return RF_PLUGIN_ERR_IO;
    }
    snprintf(cmd, sizeof(cmd), "export PATH=/cache/bin:/data/harmony/bin:$PATH; tar -xzf '%s' -C '%s' 2>/dev/null", archive, dir);
    if (system(cmd) != 0) {
        snprintf(err, err_sz, "the archive did not unpack");
        return RF_PLUGIN_ERR_ARCHIVE;
    }
    return 0;
}

static bool sensitive_permission(const char *p) {
    static const char *const s[] = { "bt.pair", "plugin.pair", "ir.raw", "mqtt.any", "rf.sleep", NULL };
    for (int i = 0; s[i]; i++) {
        if (strcmp(p, s[i]) == 0) return true;
    }
    return false;
}

/* The app's platform and C library against the remote's: "v4-time64" and "static", or the
 * uClibc-ng 1.0.N the remote reports (VERSION_REPORT payload[6]) */
static bool app_platform_ok(const rpkg_manifest_t *m, const slot_info_t *si, char *err, size_t err_sz) {
    if (strcmp(m->platform, "v4-time64") != 0) {
        snprintf(err, err_sz, "built for platform %s; the remotes run v4-time64", m->platform);
        return false;
    }
    if (strcmp(m->libc, "static") == 0) return true;
    uint8_t v[3];
    if (rpkg_parse_version(m->libc, v) == 0 && v[0] == 1 && v[1] == 0 && si->libc && v[2] == si->libc) return true;
    snprintf(err, err_sz, "built against uClibc-ng %s; the remote has %s", m->libc,
             si->libc ? "another version" : "no shared C library (build it static)");
    return false;
}

/* ---------------------------------------------------------------- the transfer watcher */

static pthread_mutex_t s_last_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    bool running;
    int slot;
    char key[40];
    rpkg_manifest_t m;
    char sha[65];
    bool accepted;
    char state[16];
    char error[192];
    int remote_error;
} s_last;

static void *watch_worker(void *arg) {
    (void)arg;
    time_t t0 = time(NULL);
    char state[16] = "sending", error[192] = "";
    int remote_error = 0;
    while (time(NULL) - t0 < WATCH_MAX_S) {
        sleep(1);
        cJSON *st = NULL;
        if (rf_http("GET", "/api/rf/plugin-status", NULL, 2, &st) != 200 || !st) { cJSON_Delete(st); continue; }
        const cJSON *s = cJSON_GetObjectItemCaseSensitive(st, "state");
        const cJSON *e = cJSON_GetObjectItemCaseSensitive(st, "error");
        const cJSON *re = cJSON_GetObjectItemCaseSensitive(st, "remote_error");
        if (cJSON_IsString(s)) snprintf(state, sizeof(state), "%s", s->valuestring);
        if (cJSON_IsString(e)) snprintf(error, sizeof(error), "%s", e->valuestring);
        remote_error = cJSON_IsNumber(re) ? re->valueint : 0;
        cJSON_Delete(st);
        if (!strcmp(state, "done") || !strcmp(state, "failed") || !strcmp(state, "idle")) break;
    }
    pthread_mutex_lock(&s_last_lock);
    snprintf(s_last.state, sizeof(s_last.state), "%s", strcmp(state, "done") == 0 ? "done" : "failed");
    if (strcmp(state, "done") != 0) {
        if (remote_error) snprintf(s_last.error, sizeof(s_last.error), "%.120s: %.60s", error, rpkg_err_text(remote_error));
        else snprintf(s_last.error, sizeof(s_last.error), "%s", error[0] ? error : "the transfer did not finish");
    }
    s_last.remote_error = remote_error;
    s_last.running = false;
    rpkg_manifest_t m = s_last.m;
    char key[40], sha[65];
    snprintf(key, sizeof(key), "%s", s_last.key);
    snprintf(sha, sizeof(sha), "%s", s_last.sha);
    bool accepted = s_last.accepted;
    pthread_mutex_unlock(&s_last_lock);
    if (strcmp(state, "done") == 0) {
        record_put(key, &m, sha, accepted);
        printf("[+] Remote plugin %s %s installed on remote %s\n", m.id, m.version, key);
    }
    return NULL;
}

/* ---------------------------------------------------------------- install */

/* Checks the package at tar_path and hands it to hub_rf. On success *resp is the 202 answer.
 * Returns the HTTP status; err carries the reason of a refusal. */
int remote_plugins_install_file(int slot, const char *tar_path, const char *want_sha, const char *want_id, bool dev, bool accept,
                                cJSON **resp, char *err, size_t err_sz) {
    *resp = NULL;
    if (pthread_mutex_trylock(&s_install_lock) != 0) {
        snprintf(err, err_sz, "another remote plugin install runs");
        return 409;
    }
    int status = 400;
    char dir[96], sha[65] = "";
    snprintf(dir, sizeof(dir), CHECK_DIR_PREFIX "_%d", (int)getpid());
    rpkg_manifest_t m;
    slot_info_t si;
    struct stat st;

    pthread_mutex_lock(&s_last_lock);
    bool busy = s_last.running;
    pthread_mutex_unlock(&s_last_lock);
    if (busy) {
        snprintf(err, err_sz, "a remote plugin transfer runs");
        status = 409;
        goto out;
    }
    if (stat(tar_path, &st) != 0 || st.st_size <= 0 || (unsigned long)st.st_size > RF_PLUGIN_MAX_BYTES) {
        snprintf(err, err_sz, "the package must be 1 byte to 4 MB");
        status = 413;
        goto out;
    }
    if (file_sha256_hex(tar_path, sha) != 0) {
        snprintf(err, err_sz, "cannot read the package");
        status = 500;
        goto out;
    }
    if (want_sha && strcasecmp(want_sha, sha) != 0) {
        snprintf(err, err_sz, "sha256 does not match the package");
        goto out;
    }
    if (!want_sha && !dev) {
        snprintf(err, err_sz, "give sha256, or dev: true for a local build");
        goto out;
    }
    if (!slot_info(slot, &si)) {
        snprintf(err, err_sz, "hub_rf does not answer, or slot %d holds no remote", slot);
        status = 503;
        goto out;
    }
    if (!si.has_screen) {
        snprintf(err, err_sz, "the remote in slot %d has no screen", slot);
        status = 409;
        goto out;
    }
    if (unpack_checked(tar_path, dir, err, err_sz) != 0) goto out;
    if (rpkg_read_manifest(dir, &m, err, err_sz) != 0) goto out;
    /* a catalog entry installs the package it names: an entry "foo" never brings "tide" */
    if (want_id && strcmp(m.id, want_id) != 0) {
        snprintf(err, err_sz, "the package is %s, not the catalog's %s", m.id, want_id);
        status = 409;
        goto out;
    }
    uint64_t total = 0;
    if (rpkg_check_tree(dir, &m, &total, err, err_sz) != 0) goto out;
    if (m.min_harmony_version[0] && harmony_version_compare(HARMONY_VERSION, m.min_harmony_version) < 0) {
        snprintf(err, err_sz, "needs Harmony-NG %s or newer (this Hub runs %s)", m.min_harmony_version, HARMONY_VERSION);
        goto out;
    }
    if (m.type == RF_PLUGIN_TYPE_THEME && si.theme_api < m.theme_api) {
        snprintf(err, err_sz, si.theme_api ? "the remote's firmware is too old for this theme: update the remote"
                                           : "themes need a Linux 6.18 remote with a current remote_ui");
        status = 409;
        goto out;
    }
    if (m.type == RF_PLUGIN_TYPE_APP) {
        if (!http_auth_is_enabled()) {
            snprintf(err, err_sz, "enable authentication before installing remote apps: an app reaches the Hub through its permissions");
            status = 403;
            goto out;
        }
        if (si.plugin_api < m.api) {
            snprintf(err, err_sz, si.plugin_api ? "the remote's firmware is too old for this app: update the remote"
                                                : "apps need a Linux 6.18 remote with a current remote_ui");
            status = 409;
            goto out;
        }
        if (!app_platform_ok(&m, &si, err, err_sz)) goto out;
        if (m.permission_count > 0 && !accept) {
            cJSON *o = cJSON_CreateObject();
            cJSON_AddBoolToObject(o, "ok", 0);
            cJSON_AddStringToObject(o, "status", "needs_acceptance");
            cJSON_AddStringToObject(o, "error", "accept the app's permissions (accept_permissions: true)");
            cJSON_AddStringToObject(o, "id", m.id);
            cJSON *p = cJSON_AddArrayToObject(o, "permissions");
            cJSON *sp = cJSON_AddArrayToObject(o, "sensitive");
            for (int i = 0; i < m.permission_count; i++) {
                cJSON_AddItemToArray(p, cJSON_CreateString(m.permissions[i]));
                if (sensitive_permission(m.permissions[i])) cJSON_AddItemToArray(sp, cJSON_CreateString(m.permissions[i]));
            }
            *resp = o;
            status = 409;
            goto out;
        }
    }
    if (!remote_room_ok(slot, (uint64_t)st.st_size, total, err, err_sz)) {
        status = 507;
        goto out;
    }
    /* stage for hub_rf; stale packages of failed transfers go first */
    mkdir(RF_PLUGIN_STAGE_DIR, 0700);
    DIR *d = opendir(RF_PLUGIN_STAGE_DIR);
    struct dirent *e;
    time_t now = time(NULL);
    while (d && (e = readdir(d)) != NULL) {
        char p[300];
        struct stat ps;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof(p), RF_PLUGIN_STAGE_DIR "/%s", e->d_name);
        if (lstat(p, &ps) == 0 && now - ps.st_mtime > STAGE_MAX_AGE_S) unlink(p);
    }
    if (d) closedir(d);
    if (!tmp_room((uint64_t)st.st_size)) {
        snprintf(err, err_sz, "not enough free RAM on the Hub to stage the package");
        status = 507;
        goto out;
    }
    char staged[160];
    snprintf(staged, sizeof(staged), RF_PLUGIN_STAGE_DIR "/%s-%u.%u.%u.tar.gz", m.id, m.ver[0], m.ver[1], m.ver[2]);
    if (strcmp(staged, tar_path) != 0) {
        size_t len = 0;
        char *data = read_file_text_alloc(tar_path, RF_PLUGIN_MAX_BYTES + 1, &len);
        int ok = data && len == (size_t)st.st_size && atomic_file_write(staged, data, len) == 0;
        free(data);
        if (!ok) {
            snprintf(err, err_sz, "cannot stage the package");
            status = 500;
            goto out;
        }
    }
    char path[320];
    snprintf(path, sizeof(path), "/api/rf/plugin-install?slot=%d&id=%s&path=%s", slot, m.id, staged);
    cJSON *rr = NULL;
    int rs = rf_http("POST", path, NULL, 3, &rr);
    if (rs != 202) {
        const cJSON *re = cJSON_GetObjectItemCaseSensitive(rr, "error");
        snprintf(err, err_sz, "%s", cJSON_IsString(re) ? re->valuestring : "hub_rf did not start the transfer");
        cJSON_Delete(rr);
        unlink(staged);
        status = rs > 0 ? rs : 503;
        goto out;
    }
    cJSON_Delete(rr);

    pthread_mutex_lock(&s_last_lock);
    memset(&s_last, 0, sizeof(s_last));
    s_last.running = true;
    s_last.slot = slot;
    record_key(slot, &si, s_last.key, sizeof(s_last.key));
    s_last.m = m;
    snprintf(s_last.sha, sizeof(s_last.sha), "%s", sha);
    s_last.accepted = accept || m.permission_count == 0;
    snprintf(s_last.state, sizeof(s_last.state), "sending");
    pthread_mutex_unlock(&s_last_lock);
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, watch_worker, NULL) != 0) {
        pthread_mutex_lock(&s_last_lock);
        s_last.running = false;
        pthread_mutex_unlock(&s_last_lock);
    }
    pthread_attr_destroy(&attr);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "status", "started");
    cJSON_AddNumberToObject(o, "slot", slot);
    cJSON_AddStringToObject(o, "id", m.id);
    cJSON_AddStringToObject(o, "name", m.name);
    cJSON_AddStringToObject(o, "type", m.type == RF_PLUGIN_TYPE_THEME ? "theme" : "app");
    cJSON_AddStringToObject(o, "version", m.version);
    cJSON_AddNumberToObject(o, "size", (double)st.st_size);
    cJSON_AddNumberToObject(o, "unpacked", (double)total);
    cJSON_AddNumberToObject(o, "expected_seconds", (double)(st.st_size / RADIO_BYTES_PER_S + 5));
    *resp = o;
    status = 202;
out:
    remove_tree(dir);
    pthread_mutex_unlock(&s_install_lock);
    return status;
}

/* ---------------------------------------------------------------- routes */

static int body_slot(const cJSON *b) {
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(b, "slot");
    return cJSON_IsNumber(s) && s->valueint >= 1 && s->valueint <= 6 ? s->valueint : 0;
}

static const char *body_str(const cJSON *b, const char *k) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(b, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static int query_slot(const char *query) {
    char sv[8] = "";
    http_query_param(query, "slot", sv, sizeof(sv));
    if (!sv[0]) return 1;
    return (sv[0] >= '1' && sv[0] <= '6' && sv[1] == '\0') ? sv[0] - '0' : 0;
}

static void reply(int fd, int code, cJSON *o) {
    if (o) send_cjson_resp(fd, code, o);
    else send_json_error(fd, 500, "out of memory");
    cJSON_Delete(o);
    close(fd);
}

static void reply_err(int fd, int code, const char *msg) {
    send_json_error(fd, code, msg);
    close(fd);
}

/* POST /api/rf/plugin-ctrl for a body {"slot", "id"[, ...]}; remote_error is the remote's answer */
static int ctrl(int slot, const char *op, const char *id, int arg, cJSON **out) {
    char path[160];
    snprintf(path, sizeof(path), "/api/rf/plugin-ctrl?slot=%d&op=%s&id=%s&arg=%d", slot, op, id ? id : "", arg);
    return rf_http("POST", path, NULL, 12, out);
}

static void ctrl_reply(int fd, int rs, cJSON *rr, const char *ok_msg) {
    if (rs == 200 && rr) {
        cJSON_DeleteItemFromObjectCaseSensitive(rr, "message");
        cJSON_AddStringToObject(rr, "message", ok_msg);
        reply(fd, 200, rr);
        return;
    }
    if (rr) {
        const cJSON *re = cJSON_GetObjectItemCaseSensitive(rr, "remote_error");
        if (cJSON_IsNumber(re) && re->valueint && !cJSON_GetObjectItemCaseSensitive(rr, "error"))
            cJSON_AddStringToObject(rr, "error", rpkg_err_text(re->valueint));
        reply(fd, rs > 0 ? rs : 503, rr);
        return;
    }
    reply_err(fd, 503, "hub_rf does not answer");
}

int http_api_remote_plugins_handle(int client_fd, const char *method, const char *path,
                                   const char *query, const char *body, const char *req) {
    (void)req;

    /* hub_rf posts a gateway message of an app (loopback only: hub_rf runs on the Hub) */
    if (strcmp(path, "/api/rf/plugin-message") == 0 && strcmp(method, "POST") == 0) {
        char cip[64] = "";
        get_client_ip(client_fd, cip, sizeof(cip));
        if (strcmp(cip, "127.0.0.1") != 0 && strcmp(cip, "::1") != 0 && strcmp(cip, "::ffff:127.0.0.1") != 0) {
            reply_err(client_fd, 403, "loopback only");
            return 1;
        }
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        int slot = body_slot(b);
        const char *plugin = body_str(b, "plugin"), *msg = body_str(b, "message");
        int rc = -1;
        if (slot && plugin && rf_plugin_id_valid(plugin) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "ended"))) {
            remote_plugin_gateway_app_ended(slot, plugin);
            rc = 0;
        } else if (slot && plugin && rf_plugin_id_valid(plugin) && msg) {
            rc = remote_plugin_gateway_message(slot, plugin, msg);
        }
        cJSON_Delete(b);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", rc == 0);
        reply(client_fd, rc == 0 ? 200 : 400, o);
        return 1;
    }
    /* hub_rf's own plugin routes take a staged file path: never from outside (http_api_remotes.c
     * would pass them on to hub_rf) */
    if (strncmp(path, "/api/rf/plugin-", 15) == 0) {
        reply_err(client_fd, 404, "Not found");
        return 1;
    }
    if (strncmp(path, "/api/remote-plugins", 19) != 0) return 0;

    /* GET /api/remote-plugins?slot=N[&live=1]: what the Hub installed on the remote; live asks
     * the remote for its own list too (a radio round trip) */
    if (strcmp(path, "/api/remote-plugins") == 0 && strcmp(method, "GET") == 0) {
        int slot = query_slot(query);
        if (!slot) { reply_err(client_fd, 400, "slot: 1 to 6"); return 1; }
        slot_info_t si;
        bool have = slot_info(slot, &si);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", 1);
        cJSON_AddNumberToObject(o, "slot", slot);
        cJSON *r = cJSON_AddObjectToObject(o, "remote");
        cJSON_AddBoolToObject(r, "found", have);
        cJSON_AddBoolToObject(r, "active", si.active);
        cJSON_AddStringToObject(r, "model", si.model);
        cJSON_AddStringToObject(r, "remote_id", si.remote_id);
        cJSON_AddNumberToObject(r, "plugin_api", si.plugin_api);
        cJSON_AddNumberToObject(r, "theme_api", si.theme_api);
        cJSON_AddBoolToObject(r, "themes", si.theme_api > 0);
        cJSON_AddBoolToObject(r, "apps", si.plugin_api > 0);
        if (!si.theme_api)
            cJSON_AddStringToObject(r, "reason", "Remote plugins need a Linux 6.18 remote with a current remote_ui");
        char key[40];
        record_key(slot, &si, key, sizeof(key));
        pthread_mutex_lock(&s_rec_lock);
        cJSON *rec = record_load();
        cJSON *plugins = record_plugins(rec, key, false);
        cJSON *arr = cJSON_AddArrayToObject(o, "installed");
        const cJSON *e;
        cJSON_ArrayForEach(e, plugins) {
            cJSON *c = cJSON_Duplicate(e, 1);
            cJSON_AddStringToObject(c, "id", e->string);
            cJSON_AddItemToArray(arr, c);
        }
        cJSON_Delete(rec);
        pthread_mutex_unlock(&s_rec_lock);
        char lv[8] = "";
        http_query_param(query, "live", lv, sizeof(lv));
        if (strcmp(lv, "1") == 0 && have && si.theme_api) {
            char p[64];
            snprintf(p, sizeof(p), "/api/rf/plugin-list?slot=%d", slot);
            cJSON *rr = NULL;
            if (rf_http("GET", p, NULL, 6, &rr) == 200 && rr) {
                cJSON *live = cJSON_DetachItemFromObjectCaseSensitive(rr, "plugins");
                cJSON *app = cJSON_DetachItemFromObjectCaseSensitive(rr, "app");
                cJSON *space = cJSON_DetachItemFromObjectCaseSensitive(rr, "space");
                if (live) cJSON_AddItemToObject(o, "on_remote", live);
                if (space) cJSON_AddItemToObject(o, "space", space);
                if (app) cJSON_AddItemToObject(o, "app", app);
            } else {
                cJSON_AddNullToObject(o, "on_remote");
            }
            cJSON_Delete(rr);
        }
        reply(client_fd, 200, o);
        return 1;
    }

    /* GET /api/remote-plugins/progress: the transfer that runs or ran last */
    if (strcmp(path, "/api/remote-plugins/progress") == 0 && strcmp(method, "GET") == 0) {
        cJSON *rr = NULL;
        rf_http("GET", "/api/rf/plugin-status", NULL, 2, &rr);
        cJSON *o = rr ? rr : cJSON_CreateObject();
        pthread_mutex_lock(&s_last_lock);
        if (s_last.state[0]) {
            cJSON_DeleteItemFromObjectCaseSensitive(o, "result");
            cJSON *res = cJSON_AddObjectToObject(o, "result");
            cJSON_AddStringToObject(res, "state", s_last.running ? "running" : s_last.state);
            cJSON_AddStringToObject(res, "id", s_last.m.id);
            cJSON_AddStringToObject(res, "name", s_last.m.name);
            cJSON_AddStringToObject(res, "version", s_last.m.version);
            cJSON_AddNumberToObject(res, "slot", s_last.slot);
            if (s_last.error[0]) cJSON_AddStringToObject(res, "error", s_last.error);
        }
        pthread_mutex_unlock(&s_last_lock);
        cJSON_DeleteItemFromObjectCaseSensitive(o, "ok");
        cJSON_AddBoolToObject(o, "ok", 1);
        reply(client_fd, 200, o);
        return 1;
    }

    /* POST /api/remote-plugins/install {"slot", "archive_base64", "sha256" | "dev": true,
     * "accept_permissions"} or {"slot", "catalog_id"[, "accept_permissions"]} */
    if (strcmp(path, "/api/remote-plugins/install") == 0 && strcmp(method, "POST") == 0) {
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        int slot = body_slot(b);
        const char *b64 = body_str(b, "archive_base64"), *sha = body_str(b, "sha256"), *cat = body_str(b, "catalog_id");
        bool dev = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "dev"));
        bool accept = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "accept_permissions"));
        char err[192] = "";
        cJSON *resp = NULL;
        int code = 400;
        char tmp[96] = "";
        if (!b) snprintf(err, sizeof(err), "a JSON body is required");
        else if (!slot) snprintf(err, sizeof(err), "slot: 1 to 6");
        else if (sha && strlen(sha) != 64) snprintf(err, sizeof(err), "sha256 must be 64 hex characters");
        else if (cat) {
            if (!rf_plugin_id_valid(cat)) snprintf(err, sizeof(err), "catalog_id: a plugin id");
            else {
                snprintf(tmp, sizeof(tmp), "/tmp/rplugin_dl_%d.tar.gz", (int)getpid());
                char want[65] = "";
                code = remote_plugin_catalog_download(cat, tmp, want, err, sizeof(err));
                if (code == 0) code = remote_plugins_install_file(slot, tmp, want, cat, false, accept, &resp, err, sizeof(err));
            }
        } else if (b64) {
            if (strlen(b64) > (size_t)(RF_PLUGIN_MAX_BYTES / 3 * 4 + 4)) {
                snprintf(err, sizeof(err), "package larger than 4 MB");
                code = 413;
            } else {
                size_t len = 0;
                unsigned char *data = b64_decode(b64, &len);
                snprintf(tmp, sizeof(tmp), "/tmp/rplugin_up_%d.tar.gz", (int)getpid());
                if (!data || !len || len > RF_PLUGIN_MAX_BYTES) snprintf(err, sizeof(err), "archive_base64 does not decode, or is larger than 4 MB");
                else if (atomic_file_write(tmp, data, len) != 0) { snprintf(err, sizeof(err), "no RAM left in /tmp"); code = 507; }
                else code = remote_plugins_install_file(slot, tmp, sha, NULL, dev, accept, &resp, err, sizeof(err));
                free(data);
            }
        } else {
            snprintf(err, sizeof(err), "give archive_base64 (with sha256 or dev) or catalog_id");
        }
        if (tmp[0]) unlink(tmp);
        cJSON_Delete(b);
        if (resp) reply(client_fd, code, resp);
        else reply_err(client_fd, code, err[0] ? err : "install failed");
        return 1;
    }

    /* POST /api/remote-plugins/remove {"slot", "id"} */
    if (strcmp(path, "/api/remote-plugins/remove") == 0 && strcmp(method, "POST") == 0) {
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        int slot = body_slot(b);
        const char *id = body_str(b, "id");
        if (!slot || !id || !rf_plugin_id_valid(id)) {
            cJSON_Delete(b);
            reply_err(client_fd, 400, "slot (1 to 6) and id required");
            return 1;
        }
        char idc[RF_PLUGIN_ID_MAX + 1];
        snprintf(idc, sizeof(idc), "%s", id);
        cJSON_Delete(b);
        cJSON *rr = NULL;
        int rs = ctrl(slot, "remove", idc, 0, &rr);
        const cJSON *re = cJSON_GetObjectItemCaseSensitive(rr, "remote_error");
        slot_info_t si;
        if ((rs == 200 || (cJSON_IsNumber(re) && re->valueint == RF_PLUGIN_ERR_NOT_FOUND)) && slot_info(slot, &si)) {
            char key[40];
            record_key(slot, &si, key, sizeof(key));
            record_drop(key, idc); /* also when the remote had it no more */
            remote_plugin_gateway_storage_drop(key, idc); /* and what the app kept on the Hub */
        }
        ctrl_reply(client_fd, rs, rr, "removed");
        return 1;
    }

    /* POST /api/remote-plugins/theme {"slot", "id", "for": "now" | "day" | "night"}: a plugin
     * theme or a built-in one by name */
    if (strcmp(path, "/api/remote-plugins/theme") == 0 && strcmp(method, "POST") == 0) {
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        int slot = body_slot(b);
        const char *id = body_str(b, "id"), *which = body_str(b, "for");
        int arg = !which || !strcmp(which, "now") ? RF_THEME_SLOT_NOW : !strcmp(which, "day") ? RF_THEME_SLOT_DAY :
                  !strcmp(which, "night") ? RF_THEME_SLOT_NIGHT : -1;
        if (!slot || !id || !rf_plugin_id_valid(id) || arg < 0) {
            cJSON_Delete(b);
            reply_err(client_fd, 400, "slot (1 to 6), id, and for: now, day or night");
            return 1;
        }
        char idc[RF_PLUGIN_ID_MAX + 1];
        snprintf(idc, sizeof(idc), "%s", id);
        cJSON_Delete(b);
        cJSON *rr = NULL;
        int rs = ctrl(slot, "theme", idc, arg, &rr);
        ctrl_reply(client_fd, rs, rr, "theme set");
        return 1;
    }

    /* POST /api/remote-plugins/launch {"slot", "id"} and /stop {"slot"[, "id"]}: an app */
    if ((strcmp(path, "/api/remote-plugins/launch") == 0 || strcmp(path, "/api/remote-plugins/stop") == 0) &&
        strcmp(method, "POST") == 0) {
        bool launch = strcmp(path, "/api/remote-plugins/launch") == 0;
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        int slot = body_slot(b);
        const char *id = body_str(b, "id");
        if (!slot || (launch && !id) || (id && !rf_plugin_id_valid(id))) {
            cJSON_Delete(b);
            reply_err(client_fd, 400, launch ? "slot (1 to 6) and id required" : "slot (1 to 6) required");
            return 1;
        }
        char idc[RF_PLUGIN_ID_MAX + 1] = "";
        if (id) snprintf(idc, sizeof(idc), "%s", id);
        cJSON_Delete(b);
        cJSON *rr = NULL;
        int rs = ctrl(slot, launch ? "launch" : "stop", idc, launch ? RF_PLUGIN_ENTRY_APPS : 0, &rr);
        ctrl_reply(client_fd, rs, rr, launch ? "started" : "stopped");
        return 1;
    }

    /* GET /api/remote-plugins/catalog[?refresh=1]: the signed remote plugin catalog */
    if (strcmp(path, "/api/remote-plugins/catalog") == 0 && strcmp(method, "GET") == 0) {
        char rv[8] = "";
        http_query_param(query, "refresh", rv, sizeof(rv));
        char err[192] = "";
        cJSON *cat = remote_plugin_catalog_get(strcmp(rv, "1") == 0, err, sizeof(err));
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", cat != NULL);
        cJSON_AddItemToObject(o, "plugins", cat ? cat : cJSON_CreateArray());
        if (!cat) cJSON_AddStringToObject(o, "error", err[0] ? err : "catalog not available");
        cJSON_AddItemToObject(o, "repositories", remote_plugin_catalog_repositories());
        reply(client_fd, 200, o);
        return 1;
    }

    /* POST /api/remote-plugins/repositories {"action": "add" | "remove", "url"} */
    if (strcmp(path, "/api/remote-plugins/repositories") == 0 && strcmp(method, "POST") == 0) {
        if (!http_auth_is_enabled()) {
            reply_err(client_fd, 403, "Enable authentication before changing remote plugin repositories");
            return 1;
        }
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        const char *act = body_str(b, "action"), *url = body_str(b, "url");
        char err[192] = "";
        int rc = -1;
        if (act && url && strcmp(act, "add") == 0) rc = remote_plugin_catalog_add_repository(url, err, sizeof(err));
        else if (act && url && strcmp(act, "remove") == 0) rc = remote_plugin_catalog_remove_repository(url, err, sizeof(err));
        else snprintf(err, sizeof(err), "action: add or remove, and url");
        cJSON_Delete(b);
        if (rc != 0) { reply_err(client_fd, 400, err); return 1; }
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", 1);
        cJSON_AddItemToObject(o, "repositories", remote_plugin_catalog_repositories());
        reply(client_fd, 200, o);
        return 1;
    }

    reply_err(client_fd, 404, "Not Found");
    return 1;
}
