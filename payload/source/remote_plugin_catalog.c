#define _GNU_SOURCE
#include "remote_plugin_catalog.h"
#include "remote_plugin_pkg.h"
#include "http_util.h"
#include "atomic_file.h"
#include "ota_verify.h"

#include <ctype.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The marketplace of remote plugins: the Hub plugin marketplace's model (plugin_mgr.c) for
 * another catalog. The official repository must be signed (its .sig, as the Hub plugin catalog)
 * with the remote catalog key or a release key (ota_keys.h), and say "catalog": "remote-plugins":
 * a release key also signs the Hub plugin catalog, which must not pass for this one. Other repositories an admin added are read
 * unsigned and their entries marked "verified": false; a package is always checked against the
 * catalog's SHA-256. */

#define CATALOG_MAX_BYTES   (256L * 1024)
#define CATALOG_MAX_MS      20000
#define PACKAGE_MAX_MS      120000
#define CACHE_MAX_AGE_S     600
#define REPOS_MAX           8

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static int url_ok(const char *url) {
    if (!url || strncmp(url, "https://", 8) != 0 || strlen(url) > 400) return 0;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (isalnum(*p) || strchr("-._~:/?#@&+,=%", *p)) continue;
        return 0;
    }
    return 1;
}

/* hub_fetch (certificate checked), or BusyBox wget when the Hub has no hub_fetch (host tests) */
static int fetch(const char *url, const char *out, long max_bytes, unsigned max_ms) {
    if (!url_ok(url)) return -1;
    int rc = fetch_url_checked(url, out, max_bytes, max_ms, 10);
    if (rc != RUN_NO_FETCH) return rc;
    static const char *const tools[][2] = {
        { "/cache/bin/busybox", "wget" }, { "/data/harmony/bin/busybox", "wget" },
        { "/usr/bin/wget", NULL }, { "/bin/wget", NULL }
    };
    rc = -1;
    for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); i++) {
        if (access(tools[i][0], X_OK) != 0) continue;
        char *argv[11];
        int a = 0;
        argv[a++] = (char *)tools[i][0];
        if (tools[i][1]) argv[a++] = (char *)tools[i][1];
        argv[a++] = "-q";
        argv[a++] = "--no-check-certificate";
        argv[a++] = "-T";
        argv[a++] = "10";
        argv[a++] = "-O";
        argv[a++] = (char *)out;
        argv[a++] = (char *)url;
        argv[a] = NULL;
        rc = run_argv_limited(argv, out, max_bytes, max_ms);
        if (rc == 0 || rc == RUN_TOO_BIG || rc == RUN_TOO_SLOW) break;
    }
    if (rc != 0) unlink(out);
    return rc;
}

static char *read_all(const char *path, long max, size_t *len) {
    return read_file_text_alloc(path, (size_t)max, len);
}

cJSON *remote_plugin_catalog_repositories(void) {
    size_t len = 0;
    char *txt = read_all(REMOTE_PLUGIN_REPOS_FILE, 8192, &len);
    cJSON *saved = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    cJSON *out = cJSON_CreateArray();
    cJSON_AddItemToArray(out, cJSON_CreateString(REMOTE_PLUGIN_OFFICIAL_REPO));
    const cJSON *e;
    const cJSON *list = cJSON_IsArray(saved) ? saved : NULL;
    cJSON_ArrayForEach(e, list) {
        if (!cJSON_IsString(e) || !url_ok(e->valuestring) || strcmp(e->valuestring, REMOTE_PLUGIN_OFFICIAL_REPO) == 0) continue;
        if (cJSON_GetArraySize(out) >= REPOS_MAX) break;
        cJSON_AddItemToArray(out, cJSON_CreateString(e->valuestring));
    }
    cJSON_Delete(saved);
    return out;
}

static int save_repositories(cJSON *all) {
    cJSON *own = cJSON_CreateArray();
    const cJSON *e;
    cJSON_ArrayForEach(e, all) {
        if (strcmp(e->valuestring, REMOTE_PLUGIN_OFFICIAL_REPO) != 0) cJSON_AddItemToArray(own, cJSON_CreateString(e->valuestring));
    }
    char *txt = cJSON_PrintUnformatted(own);
    cJSON_Delete(own);
    int rc = txt ? atomic_file_write_str(REMOTE_PLUGIN_REPOS_FILE, txt) : -1;
    free(txt);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    return rc;
}

int remote_plugin_catalog_add_repository(const char *url, char *err, size_t err_sz) {
    if (!url_ok(url)) { snprintf(err, err_sz, "url: an https:// address of plain characters"); return -1; }
    pthread_mutex_lock(&s_lock);
    cJSON *all = remote_plugin_catalog_repositories();
    const cJSON *e;
    int have = 0;
    cJSON_ArrayForEach(e, all) have |= strcmp(e->valuestring, url) == 0;
    int rc = 0;
    if (!have) {
        if (cJSON_GetArraySize(all) >= REPOS_MAX) {
            snprintf(err, err_sz, "at most %d repositories", REPOS_MAX);
            rc = -1;
        } else {
            cJSON_AddItemToArray(all, cJSON_CreateString(url));
            rc = save_repositories(all);
            if (rc) snprintf(err, err_sz, "cannot save the repositories");
        }
    }
    cJSON_Delete(all);
    pthread_mutex_unlock(&s_lock);
    return rc;
}

int remote_plugin_catalog_remove_repository(const char *url, char *err, size_t err_sz) {
    if (!url || strcmp(url, REMOTE_PLUGIN_OFFICIAL_REPO) == 0) {
        snprintf(err, err_sz, "the official repository stays");
        return -1;
    }
    pthread_mutex_lock(&s_lock);
    cJSON *all = remote_plugin_catalog_repositories();
    for (int i = cJSON_GetArraySize(all) - 1; i >= 0; i--) {
        if (strcmp(cJSON_GetArrayItem(all, i)->valuestring, url) == 0) cJSON_DeleteItemFromArray(all, i);
    }
    int rc = save_repositories(all);
    if (rc) snprintf(err, err_sz, "cannot save the repositories");
    cJSON_Delete(all);
    pthread_mutex_unlock(&s_lock);
    return rc;
}

/* An entry of a repository, cleaned: only the fields the UIs and the install read, with the
 * repository it came from */
static cJSON *clean_entry(const cJSON *p, const char *repo, int verified) {
    if (!cJSON_IsObject(p)) return NULL;
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "id"));
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "type"));
    const char *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "url"));
    const char *sha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "sha256"));
    const char *ver = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "version"));
    uint8_t v[3];
    if (!rf_plugin_id_valid(id) || !type || (strcmp(type, "theme") != 0 && strcmp(type, "app") != 0) ||
        !url_ok(url) || !sha || strlen(sha) != 64 || rpkg_parse_version(ver, v) != 0) return NULL;
    for (const char *c = sha; *c; c++) {
        if (!isxdigit((unsigned char)*c)) return NULL;
    }
    cJSON *e = cJSON_CreateObject();
    static const char *const strs[] = { "id", "type", "name", "version", "description", "author", "url", "sha256",
                                        "preview", "icon", "min_harmony_version", "platform", "libc", "homepage", NULL };
    for (int i = 0; strs[i]; i++) {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, strs[i]));
        if (s && strlen(s) < 600) cJSON_AddStringToObject(e, strs[i], s);
    }
    static const char *const nums[] = { "size", "api", "theme_api", NULL };
    for (int i = 0; nums[i]; i++) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(p, nums[i]);
        if (cJSON_IsNumber(n)) cJSON_AddNumberToObject(e, nums[i], n->valuedouble);
    }
    const cJSON *perms = cJSON_GetObjectItemCaseSensitive(p, "permissions");
    cJSON *pa = cJSON_AddArrayToObject(e, "permissions");
    const cJSON *x;
    const cJSON *plist = cJSON_IsArray(perms) ? perms : NULL;
    cJSON_ArrayForEach(x, plist) {
        if (cJSON_IsString(x) && strlen(x->valuestring) < 32 && cJSON_GetArraySize(pa) < RPKG_PERMISSIONS_MAX)
            cJSON_AddItemToArray(pa, cJSON_CreateString(x->valuestring));
    }
    cJSON_AddStringToObject(e, "repository", repo);
    cJSON_AddBoolToObject(e, "verified", verified);
    return e;
}

/* Reads one repository into catalog. Returns how many entries it added, -1 when refused. */
static int read_repository(const char *repo, cJSON *catalog, char *err, size_t err_sz) {
    int official = strcmp(repo, REMOTE_PLUGIN_OFFICIAL_REPO) == 0;
    char tmp[96], tmp_sig[96];
    snprintf(tmp, sizeof(tmp), "/tmp/rplugin_repo_%d.json", (int)getpid());
    snprintf(tmp_sig, sizeof(tmp_sig), "/tmp/rplugin_repo_%d.sig", (int)getpid());
    if (fetch(repo, tmp, CATALOG_MAX_BYTES, CATALOG_MAX_MS) != 0) {
        snprintf(err, err_sz, "%.40s could not be downloaded", official ? "the official catalog" : "a repository");
        return -1;
    }
    size_t len = 0;
    char *txt = read_all(tmp, CATALOG_MAX_BYTES, &len);
    unlink(tmp);
    if (!txt) {
        snprintf(err, err_sz, "catalog unreadable");
        return -1;
    }
    int verified = 0;
    if (official) {
        char sig_url[512];
        snprintf(sig_url, sizeof(sig_url), "%s.sig", repo);
        size_t slen = 0;
        char *sig = fetch(sig_url, tmp_sig, 512, CATALOG_MAX_MS) == 0 ? read_all(tmp_sig, 512, &slen) : NULL;
        unlink(tmp_sig);
        unsigned char raw[OTA_SIG_BYTES];
        if (sig) {
            sig[strcspn(sig, "\r\n")] = '\0';
            verified = ota_parse_sig_hex(sig, raw) && ota_verify_catalog_signature((const unsigned char *)txt, len, raw) == 1;
        }
        free(sig);
        if (!verified) {
            free(txt);
            snprintf(err, err_sz, "the official catalog's signature does not match; catalog refused");
            printf("[!] Remote plugin catalog signature check failed; catalog refused\n");
            return -1;
        }
    }
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "catalog"));
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(root, "plugins");
    if (!kind || strcmp(kind, "remote-plugins") != 0 || !cJSON_IsArray(plugins)) {
        cJSON_Delete(root);
        snprintf(err, err_sz, "%.40s is not a remote plugin catalog (\"catalog\": \"remote-plugins\")",
                 official ? "the official catalog" : "a repository");
        return -1;
    }
    int n = 0;
    const cJSON *p;
    cJSON_ArrayForEach(p, plugins) {
        cJSON *e = clean_entry(p, repo, verified);
        if (!e) continue;
        cJSON_AddItemToArray(catalog, e);
        if (++n >= 500) break;
    }
    cJSON_Delete(root);
    return n;
}

static bool entry_official(const cJSON *e) {
    const char *rp = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "repository"));
    return rp && strcmp(rp, REMOTE_PLUGIN_OFFICIAL_REPO) == 0 && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "verified"));
}

/* The official entries' ids of a catalog, in its order (save_official_ids() adds the ones kept
 * from before and writes REMOTE_PLUGIN_OFFICIAL_IDS only when they change) */
static cJSON *official_ids_of(const cJSON *catalog) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *e;
    cJSON_ArrayForEach(e, catalog) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "id"));
        if (id && entry_official(e)) cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    }
    return ids;
}

static cJSON *read_official_ids(void) {
    size_t len = 0;
    char *txt = read_all(REMOTE_PLUGIN_OFFICIAL_IDS, CATALOG_MAX_BYTES, &len);
    cJSON *ids = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!cJSON_IsArray(ids)) {
        cJSON_Delete(ids);
        return NULL;
    }
    return ids;
}

static void save_official_ids(const cJSON *catalog) {
    cJSON *ids = official_ids_of(catalog);
    if (cJSON_GetArraySize(ids) > 0) {
        /* the ids ever official stay: one dropped from the catalog is still not for others */
        cJSON *old = read_official_ids();
        const cJSON *o;
        cJSON_ArrayForEach(o, old) {
            bool have = false;
            const cJSON *n;
            cJSON_ArrayForEach(n, ids) have = have || (cJSON_IsString(o) && strcmp(n->valuestring, o->valuestring) == 0);
            if (!have && cJSON_IsString(o) && rf_plugin_id_valid(o->valuestring) && cJSON_GetArraySize(ids) < 1000)
                cJSON_AddItemToArray(ids, cJSON_CreateString(o->valuestring));
        }
        bool same = old && cJSON_GetArraySize(old) == cJSON_GetArraySize(ids);
        cJSON_Delete(old);
        char *txt = same ? NULL : cJSON_PrintUnformatted(ids);
        if (txt && atomic_file_write_str(REMOTE_PLUGIN_OFFICIAL_IDS, txt) != 0)
            printf("[-] Remote plugin catalog: the official ids could not be kept\n");
        free(txt);
    }
    cJSON_Delete(ids);
}

static bool id_in(const cJSON *ids, const char *id) {
    const cJSON *n;
    cJSON_ArrayForEach(n, ids) if (cJSON_IsString(n) && strcmp(n->valuestring, id) == 0) return true;
    return false;
}

static cJSON *read_cache(int max_age) {
    struct stat st;
    if (stat(REMOTE_PLUGIN_CATALOG_CACHE, &st) != 0) return NULL;
    if (max_age >= 0 && time(NULL) - st.st_mtime >= max_age) return NULL;
    size_t len = 0;
    char *txt = read_all(REMOTE_PLUGIN_CATALOG_CACHE, CATALOG_MAX_BYTES * 4, &len);
    cJSON *c = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!cJSON_IsArray(c)) {
        cJSON_Delete(c);
        return NULL;
    }
    return c;
}

cJSON *remote_plugin_catalog_get(int refresh, char *err, size_t err_sz) {
    pthread_mutex_lock(&s_lock);
    cJSON *c = refresh ? NULL : read_cache(CACHE_MAX_AGE_S);
    if (c) {
        pthread_mutex_unlock(&s_lock);
        return c;
    }
    cJSON *stale = read_cache(-1);
    cJSON *repos = remote_plugin_catalog_repositories();
    cJSON *catalog = cJSON_CreateArray();
    const cJSON *r;
    char first_err[192] = "";
    cJSON_ArrayForEach(r, repos) {
        char e[192] = "";
        if (read_repository(r->valuestring, catalog, e, sizeof(e)) >= 0) continue;
        if (!first_err[0]) snprintf(first_err, sizeof(first_err), "%s", e);
        /* the official list could not be read (offline, or a new list served with the old
         * signature for a while): its last verified entries stay */
        if (stale && strcmp(r->valuestring, REMOTE_PLUGIN_OFFICIAL_REPO) == 0) {
            const cJSON *s;
            cJSON_ArrayForEach(s, stale) {
                const char *rp = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(s, "repository"));
                if (rp && strcmp(rp, REMOTE_PLUGIN_OFFICIAL_REPO) == 0 &&
                    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "verified")))
                    cJSON_AddItemToArray(catalog, cJSON_Duplicate(s, 1));
            }
        }
    }
    cJSON_Delete(repos);
    cJSON_Delete(stale);
    if (cJSON_GetArraySize(catalog) == 0 && first_err[0]) {
        cJSON_Delete(catalog);
        snprintf(err, err_sz, "%s", first_err);
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    char *txt = cJSON_PrintUnformatted(catalog);
    if (txt) atomic_file_write_str(REMOTE_PLUGIN_CATALOG_CACHE, txt);
    free(txt);
    save_official_ids(catalog);
    pthread_mutex_unlock(&s_lock);
    return catalog;
}

int remote_plugin_catalog_download(const char *id, const char *out_path, char sha_out[65], char *err, size_t err_sz) {
    cJSON *cat = remote_plugin_catalog_get(0, err, err_sz);
    if (!cat) return 502;
    const cJSON *pick = NULL, *e;
    /* a verified (official) entry first: an added repository cannot shadow an official id */
    cJSON_ArrayForEach(e, cat) {
        const char *eid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "id"));
        if (!eid || strcmp(eid, id) != 0) continue;
        if (!pick || (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "verified")) &&
                      !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(pick, "verified")))) pick = e;
    }
    if (!pick) {
        cJSON_Delete(cat);
        snprintf(err, err_sz, "%s is not in the remote plugin catalog", id);
        return 404;
    }
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(pick, "verified"))) {
        /* an official id never comes from an added repository: the official catalog loaded now
         * would have won above; without it, the ids of the last verified one decide, and with
         * none ever known nothing unverified installs */
        bool official_loaded = false;
        cJSON_ArrayForEach(e, cat) official_loaded = official_loaded || entry_official(e);
        cJSON *known = read_official_ids();
        const char *why = id_in(known, id) ? (official_loaded ? "it is an official id (no longer in the official catalog)"
                                                              : "it is an official id; the official catalog cannot be read now")
                          : (!official_loaded && !known) ? "the official catalog was never read, so its ids are not known"
                          : NULL;
        cJSON_Delete(known);
        if (why) {
            cJSON_Delete(cat);
            snprintf(err, err_sz, "%s is not installed from an added repository: %s", id, why);
            return 409;
        }
    }
    char url[512];
    snprintf(url, sizeof(url), "%s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pick, "url")));
    snprintf(sha_out, 65, "%s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(pick, "sha256")));
    cJSON_Delete(cat);
    int rc = fetch(url, out_path, RF_PLUGIN_MAX_BYTES, PACKAGE_MAX_MS);
    if (rc != 0) {
        snprintf(err, err_sz, rc == RUN_TOO_BIG ? "the package is larger than 4 MB" : "the package could not be downloaded");
        return rc == RUN_TOO_BIG ? 413 : 502;
    }
    return 0;
}
