#define _GNU_SOURCE
#include "http_server.h"
#include "platform.h"
#include "http_util.h"
#include "http_auth.h"
#include "http_oidc.h"
#include "http_api_activities.h"
#include "http_api_devices.h"
#include "http_api_device_combine.h"
#include "http_api_commands.h"
#include "http_api_custom_icons.h"
#include "http_api_network.h"
#include "http_api_remotes.h"
#include "http_api_ota.h"
#include "http_api_backup.h"
#include "http_api_backup_gist.h"
#include "http_api_system.h"
#include "http_api_ssh_keys.h"
#include "http_api_plugins.h"
#include "http_api_remote_plugins.h"
#include "hub_ws.h"
#include "ws_server.h"
#include "cJSON.h"
#include "icon_pack.h"
#include "remote_slots.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <poll.h>
#include <errno.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* the credential kept for a WebSocket (http_auth_check_ws_upgrade) is stored whole by ws_server */
_Static_assert(WS_CRED_MAX >= HTTP_AUTH_CRED_MAX, "WS_CRED_MAX must hold a credential of HTTP_AUTH_CRED_MAX bytes");

#define HTTP_REQ_BUF_SIZE 8192
/* 64 slots: the new app alone has about 25 files, next to the legacy web UI, icons and plugin pages */
#define STATIC_CACHE_MAX_ENTRIES 64
#define STATIC_CACHE_MAX_SIZE (384 * 1024)
#define STATIC_CACHE_SMALL_FILE (64 * 1024)
#define STATIC_CACHE_SMALL_TOTAL (256 * 1024)
#ifndef STATIC_CACHE_MEMINFO
#define STATIC_CACHE_MEMINFO "/proc/meminfo"
#endif

/* One binary serves both Hub sizes. Decide once from usable RAM, never from
 * fluctuating free memory. Stream large assets if the reading is unavailable. */
static pthread_once_t cache_limits_once = PTHREAD_ONCE_INIT;
static size_t cache_file_limit = STATIC_CACHE_SMALL_FILE;

static void static_cache_limits(void) {
    FILE *f = fopen(STATIC_CACHE_MEMINFO, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "MemTotal:", 9) != 0) continue;
        char *end;
        errno = 0;
        long kb = strtol(line + 9, &end, 10);
        if (!errno && kb >= 48 * 1024 && strcmp(end, " kB\n") == 0)
            cache_file_limit = STATIC_CACHE_MAX_SIZE;
        break;
    }
    fclose(f);
}

static int static_cache_fits(size_t size) {
    pthread_once(&cache_limits_once, static_cache_limits);
    return size > 0 && size <= cache_file_limit;
}

/* The new app (app/ui, roadmap 5.2) is served under /app/ and is the default: / is sent there.
 * The legacy web UI stays at /index.html, and at / on a Hub without the app */
#define APP_PREFIX "/app/"
#define APP_PAGE "/app/index.html"

/* Files served from flash, kept in memory. An entry remembers the file it was read from and
 * is dropped when that file changes, so a Web UI deploy is served without a restart: the file
 * is looked at (stat, no data read) at most once every STATIC_CACHE_CHECK_SEC per entry. A
 * changed page (/index.html, or /app/index.html of the new app) drops every entry: a new web UI
 * names new hashed bundles, and the entries of the old ones, never asked for again, would keep
 * their slots and memory until a restart.
 * A request holds an entry while it sends it; a dropped entry is freed by its last user. */
#define STATIC_CACHE_CHECK_SEC 2
struct static_cache_entry {
    char rel_path[128];
    int is_gzip;
    char *data;
    size_t size;
    const char *mime;
    char src_path[520];
    time_t src_mtime;
    off_t src_size;
    time_t checked; /* monotonic seconds of the last look at src_path */
    int users;
    int stale;
};

static struct static_cache_entry g_static_cache[STATIC_CACHE_MAX_ENTRIES];
static int g_static_cache_count = 0;
static pthread_mutex_t g_static_cache_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Frees an entry's data now, or marks it for its last user to free; called with the lock held */
static void static_cache_drop(struct static_cache_entry *e) {
    if (e->users > 0) {
        e->stale = 1;
        return;
    }
    free(e->data);
    e->data = NULL;
    e->stale = 0;
    e->rel_path[0] = '\0';
    e->size = 0;
}

/* Remember the last seen stats for /index.html and /app/index.html outside g_static_cache so a
 * page that is streamed (too large for the small-Hub limit, or crowded out of the 256 KB cap)
 * still drops stale bundle entries when replaced. Indexed by [page][is_gzip]. */
struct static_page_stamp {
    int valid;
    char src_path[520];
    time_t src_mtime;
    off_t src_size;
};
static struct static_page_stamp g_page_stamps[2][2];

static void static_cache_note_page(const char *rel_path, int is_gzip, const char *src_path, const struct stat *src) {
    if (!rel_path || !src_path || !src) return;
    int idx = (strcmp(rel_path, "/index.html") == 0) ? 0 : ((strcmp(rel_path, APP_PAGE) == 0) ? 1 : -1);
    if (idx < 0) return;
    pthread_mutex_lock(&g_static_cache_mutex);
    struct static_page_stamp *p = &g_page_stamps[idx][is_gzip ? 1 : 0];
    if (p->valid && (strcmp(p->src_path, src_path) != 0 || p->src_mtime != src->st_mtime || p->src_size != src->st_size)) {
        for (int j = 0; j < g_static_cache_count; j++) {
            if (g_static_cache[j].data) static_cache_drop(&g_static_cache[j]);
        }
    }
    p->valid = 1;
    snprintf(p->src_path, sizeof(p->src_path), "%s", src_path);
    p->src_mtime = src->st_mtime;
    p->src_size = src->st_size;
    pthread_mutex_unlock(&g_static_cache_mutex);
}

void static_cache_flush(void) {
    pthread_mutex_lock(&g_static_cache_mutex);
    for (int i = 0; i < g_static_cache_count; i++) {
        if (g_static_cache[i].data) static_cache_drop(&g_static_cache[i]);
    }
    pthread_mutex_unlock(&g_static_cache_mutex);
}

static time_t static_cache_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

/* The entry for rel_path, held for the caller until static_cache_release(); NULL when there is
   none or its file changed */
static struct static_cache_entry *static_cache_find(const char *rel_path, int is_gzip) {
    struct static_cache_entry *found = NULL;
    pthread_mutex_lock(&g_static_cache_mutex);
    for (int i = 0; i < g_static_cache_count; i++) {
        struct static_cache_entry *e = &g_static_cache[i];
        if (!e->data || e->stale || e->is_gzip != is_gzip || strcmp(e->rel_path, rel_path) != 0) continue;
        time_t now = static_cache_now();
        if (now - e->checked >= STATIC_CACHE_CHECK_SEC) {
            struct stat st;
            if (stat(e->src_path, &st) != 0 || st.st_mtime != e->src_mtime || st.st_size != e->src_size) {
                if (strcmp(rel_path, "/index.html") == 0 || strcmp(rel_path, APP_PAGE) == 0) {
                    for (int j = 0; j < g_static_cache_count; j++) {
                        if (g_static_cache[j].data) static_cache_drop(&g_static_cache[j]);
                    }
                } else {
                    static_cache_drop(e);
                }
                break;
            }
            e->checked = now;
        }
        e->users++;
        found = e;
        break;
    }
    pthread_mutex_unlock(&g_static_cache_mutex);
    return found;
}

static void static_cache_release(struct static_cache_entry *e) {
    pthread_mutex_lock(&g_static_cache_mutex);
    if (--e->users == 0 && e->stale) static_cache_drop(e);
    pthread_mutex_unlock(&g_static_cache_mutex);
}

/* Only a path that fits the key whole and is the one plain spelling of its file is cached. A
 * longer path was stored cut, never matched again and took a new slot at every request; "//"
 * and "/./" spell the same file in endless ways. Either way a client could fill every slot with
 * copies of one file, which stay allocated until the file changes. */
static int static_cache_key_ok(const char *rel_path) {
    return strlen(rel_path) < sizeof(((struct static_cache_entry *)0)->rel_path) &&
           !strstr(rel_path, "//") && !strstr(rel_path, "/./");
}

static void static_cache_insert(const char *rel_path, int is_gzip, const char *mime, const char *data, size_t size,
                                const char *src_path, const struct stat *src) {
    if (!rel_path || !data || !static_cache_fits(size) || !src_path || !src) return;
    if (!static_cache_key_ok(rel_path)) return;
    pthread_mutex_lock(&g_static_cache_mutex);
    size_t used = 0;
    struct static_cache_entry *slot = NULL;
    for (int i = 0; i < g_static_cache_count; i++) {
        struct static_cache_entry *e = &g_static_cache[i];
        if (e->data && !e->stale && e->is_gzip == is_gzip && strcmp(e->rel_path, rel_path) == 0) {
            pthread_mutex_unlock(&g_static_cache_mutex);
            return;
        }
        /* A stale entry is still allocated until its last sender releases it. */
        used += e->size;
        if (!slot && !e->data && e->users == 0) slot = e;
    }
    if (cache_file_limit == STATIC_CACHE_SMALL_FILE && used + size > STATIC_CACHE_SMALL_TOTAL) {
        pthread_mutex_unlock(&g_static_cache_mutex);
        return;
    }
    if (!slot && g_static_cache_count < STATIC_CACHE_MAX_ENTRIES) slot = &g_static_cache[g_static_cache_count++];
    char *copy = slot ? (char *)malloc(size) : NULL;
    if (copy) {
        memcpy(copy, data, size);
        memcpy(slot->rel_path, rel_path, strlen(rel_path) + 1); /* fits: static_cache_key_ok() */
        snprintf(slot->src_path, sizeof(slot->src_path), "%s", src_path);
        slot->is_gzip = is_gzip;
        slot->data = copy;
        slot->size = size;
        slot->mime = mime;
        slot->src_mtime = src->st_mtime;
        slot->src_size = src->st_size;
        slot->checked = static_cache_now();
        slot->stale = 0;
        slot->users = 0;
    }
    pthread_mutex_unlock(&g_static_cache_mutex);
}

static const char *get_mime_type(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (strcmp(dot, ".html") == 0 || strcmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
    if (strcmp(dot, ".js") == 0) return "application/javascript";
    if (strcmp(dot, ".css") == 0) return "text/css";
    if (strcmp(dot, ".json") == 0) return "application/json";
    if (strcmp(dot, ".png") == 0) return "image/png";
    if (strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcmp(dot, ".svg") == 0) return "image/svg+xml";
    if (strcmp(dot, ".ico") == 0) return "image/x-icon";
    if (strcmp(dot, ".woff2") == 0) return "font/woff2";
    if (strcmp(dot, ".woff") == 0) return "font/woff";
    if (strcmp(dot, ".ttf") == 0) return "font/ttf";
    if (strcmp(dot, ".wasm") == 0) return "application/wasm";
    return "application/octet-stream";
}

static int is_http_keep_alive(const char *req) {
    if (!req) return 0;
    if (strstr(req, "HTTP/1.1")) {
        if (strcasestr(req, "Connection: close")) return 0;
        return 1;
    }
    if (strcasestr(req, "Connection: keep-alive")) return 1;
    return 0;
}

/* Largest request body accepted for the request in req (its request line). Every body is read
 * into memory and copied again by the handlers: the config import and the icon upload keep the
 * old 2 MB, the saves that carry a whole button map or the web remote layouts get 256 KB,
 * everything else HTTP_BODY_MAX. */
#define HTTP_BODY_MAX (64 * 1024)
#define HTTP_BODY_MAX_MAP REMOTE_MAP_FILE_MAX
#define HTTP_BODY_MAX_LARGE (2 * 1024 * 1024 - 1)
/* an encrypted backup: a 2 MB bundle grows by a third in base64 */
#define HTTP_BODY_MAX_SEALED (3 * 1024 * 1024 - 1)
static long http_body_limit(const char *req) {
    static const struct { const char *route; long max; } limits[] = {
        { "POST /import", HTTP_BODY_MAX_LARGE },
        /* an encrypted backup (docs/API.md 9.3) of a bundle up to the 2 MB an import takes */
        { "POST /api/backup/decrypt", HTTP_BODY_MAX_SEALED },
        { "POST /api/custom-icons", HTTP_BODY_MAX_LARGE },
        /* a plugin archive sent as base64 JSON: the android-tv archive alone is over 64 KB */
        { "POST /api/plugins/install", HTTP_BODY_MAX_LARGE },
        /* a remote plugin package (1 MB at most) as base64 JSON */
        { "POST /api/remote-plugins/install", HTTP_BODY_MAX_LARGE },
        { "POST /api/rf-mapping-save", HTTP_BODY_MAX_MAP },
        { "POST /api/remote-mapping-save", HTTP_BODY_MAX_MAP },
        { "POST /api/ui-remote-layout", HTTP_BODY_MAX_MAP },
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        size_t n = strlen(limits[i].route);
        if (strncmp(req, limits[i].route, n) == 0 && (req[n] == ' ' || req[n] == '?')) return limits[i].max;
    }
    return HTTP_BODY_MAX;
}

/* A stock icon from the packed icon archive (icon_pack.c); 0 when it is not there. Not kept in
 * the static cache: the browser keeps it (immutable), and the Hub's RAM is what this saves. */
static int serve_packed_icon(int client_fd, const char *req, const char *name, int keep_alive) {
    size_t len = 0;
    unsigned char *data = icon_pack_read(name, &len);
    if (!data) return 0;
    char header[384];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: image/png\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: public, max-age=31536000, immutable\r\n"
        "Connection: %s\r\n"
        "%s\r\n",
        len, keep_alive ? "keep-alive" : "close", keep_alive ? "Keep-Alive: timeout=2, max=64\r\n" : "");
    if (http_send_all(client_fd, header, (size_t)hlen) == 0 && strncmp(req, "HEAD ", 5) != 0 && len > 0) {
        http_send_all(client_fd, data, len);
    }
    free(data);
    return 1;
}

/* Sends the browser to the new app's page, always at /app/: the app routes by #hash only, and the
 * browser keeps the #route over a redirect. permanent for /app without its slash or an address
 * with a folder below /app/ (the app's files are relative, "./assets/...", and from there they
 * would resolve to /assets/, the legacy web UI's folder, or to /app/a/b/assets/, which does not
 * exist). Not for /, so that a browser does not keep it: / opens the legacy web UI again once the
 * app is gone (an update to a version without it) or no longer the default. */
static int send_app_redirect(int client_fd, int keep_alive, int permanent) {
    char header[320];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Location: " APP_PREFIX "\r\n"
        "%s"
        "Content-Length: 0\r\n"
        "Connection: %s\r\n"
        "%s\r\n",
        permanent ? "301 Moved Permanently" : "302 Found",
        permanent ? "" : "Cache-Control: no-store\r\n",
        keep_alive ? "keep-alive" : "close", keep_alive ? "Keep-Alive: timeout=2, max=64\r\n" : "");
    http_send_all(client_fd, header, (size_t)hlen);
    return 1;
}

/* The new app's page is in one of the web roots serve_static_file reads, plain or compressed */
static int app_installed(void) {
    static const char *const roots[] = {HARMONY_TMP_WWW, "/data/harmony/www", "/cache/www"};
    char page[96];
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        snprintf(page, sizeof(page), "%s" APP_PAGE, roots[i]);
        if (access(page, F_OK) == 0) return 1;
        strncat(page, ".gz", sizeof(page) - strlen(page) - 1);
        if (access(page, F_OK) == 0) return 1;
    }
    return 0;
}

static int serve_static_file(int client_fd, const char *req, const char *path, int keep_alive) {
    if (strstr(path, "..")) return 0;
    /* An address with no file name opens a page: the new app's under /app/ (and for /, when the
     * Hub has it), else the legacy one. The app's page is not replaced by the legacy one when it
     * is missing (a Hub without it). */
    int app_page = strncmp(path, APP_PREFIX, strlen(APP_PREFIX)) == 0 && !strchr(path, '.');
    if (strcmp(path, "/app") == 0 || (app_page && strchr(path + strlen(APP_PREFIX), '/')))
        return send_app_redirect(client_fd, keep_alive, 1);
    if (strcmp(path, "/") == 0 && app_installed()) return send_app_redirect(client_fd, keep_alive, 0);

    char rel_path[256];
    if (app_page) {
        strncpy(rel_path, APP_PAGE, sizeof(rel_path) - 1);
        rel_path[sizeof(rel_path) - 1] = '\0';
    } else if (strcmp(path, "/") == 0 || path[0] == '\0' || !strchr(path, '.')) {
        strncpy(rel_path, "/index.html", sizeof(rel_path) - 1);
        rel_path[sizeof(rel_path) - 1] = '\0';
    } else {
        strncpy(rel_path, path, sizeof(rel_path) - 1);
        rel_path[sizeof(rel_path) - 1] = '\0';
    }

    if (strncmp(rel_path, "/assets/icons/", 14) == 0) {
        http_ensure_icons_extracted();
    }

    int client_gzip = (strstr(req, "Accept-Encoding") && strstr(req, "gzip")) ? 1 : 0;

    struct static_cache_entry *cached = NULL;
    if (client_gzip) {
        cached = static_cache_find(rel_path, 1);
    }
    if (!cached) {
        cached = static_cache_find(rel_path, 0);
    }

    if (cached) {
        const char *cache_hdr = (strstr(rel_path, "/assets/") != NULL) ?
            "Cache-Control: public, max-age=31536000, immutable\r\n" :
            "Cache-Control: no-cache, no-store, must-revalidate\r\nPragma: no-cache\r\nExpires: 0\r\n";
        char header[512];
        int hlen = snprintf(header, sizeof(header),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %zu\r\n"
            "%s"
            "Access-Control-Allow-Origin: *\r\n"
            "%s"
            "Connection: %s\r\n"
            "%s\r\n",
            cached->mime, cached->size,
            cached->is_gzip ? "Content-Encoding: gzip\r\n" : "",
            cache_hdr,
            keep_alive ? "keep-alive" : "close",
            keep_alive ? "Keep-Alive: timeout=2, max=64\r\n" : "");

        if (http_send_all(client_fd, header, (size_t)hlen) == 0 && strncmp(req, "HEAD ", 5) != 0 &&
            cached->size > 0) {
            http_send_all(client_fd, cached->data, cached->size);
        }
        static_cache_release(cached);
        return 1;
    }

    char file_path[512];
    snprintf(file_path, sizeof(file_path), HARMONY_TMP_WWW "%s", rel_path);
    char upload_path[512];
    snprintf(upload_path, sizeof(upload_path), "/data/harmony/custom_icons/%s",
             strncmp(rel_path, "/assets/icons/", 14) == 0 ? rel_path + 14 : "");
    /* an uploaded icon first, as in hub_rf's registry: then the pack */
    if (access(file_path, F_OK) != 0 && strncmp(rel_path, "/assets/icons/", 14) == 0 &&
        access(upload_path, F_OK) != 0 && serve_packed_icon(client_fd, req, rel_path + 14, keep_alive)) {
        return 1;
    }
    if (access(file_path, F_OK) != 0) {
        snprintf(file_path, sizeof(file_path), "/data/harmony/www%s", rel_path);
        if (access(file_path, F_OK) != 0) {
            snprintf(file_path, sizeof(file_path), "/cache/www%s", rel_path);
            if (access(file_path, F_OK) != 0 && strncmp(rel_path, "/assets/icons/", 14) == 0) {
                snprintf(file_path, sizeof(file_path), "/data/harmony/custom_icons/%s", rel_path + 14);
                if (access(file_path, F_OK) != 0) {
                    const char *ifn = rel_path + 14;
                    const char *mapped = NULL;
                    if (strcmp(ifn, "watchtv.png") == 0 || strcmp(ifn, "smarttv.png") == 0) mapped = "tv.png";
                    else if (strcmp(ifn, "movie.png") == 0) mapped = "BAB09C4A-E61D-4284-B1F3-84135F562217_small.png";
                    else if (strcmp(ifn, "music.png") == 0) mapped = "72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png";
                    else if (strcmp(ifn, "apple.png") == 0) mapped = "0F40F257-68C8-4F24-9561-3CB3441DA395_small.png";
                    else if (strcmp(ifn, "roku.png") == 0) mapped = "6EBD03B8-C815-48BE-ADBB-D36E06CAAC5E_small.png";
                    else if (strcmp(ifn, "pc.png") == 0) mapped = "computer.png";
                    else if (strcmp(ifn, "receiver.png") == 0) mapped = "heos.png";
                    else if (strcmp(ifn, "light.png") == 0) mapped = "bulb.png";
                    else if (strcmp(ifn, "poweroff.png") == 0) mapped = "power_off.png";
                    else if (strcmp(ifn, "generic.png") == 0) mapped = "default.png";

                    if (mapped && serve_packed_icon(client_fd, req, mapped, keep_alive)) return 1;
                    if (mapped) {
                        snprintf(file_path, sizeof(file_path), HARMONY_TMP_WWW "/assets/icons/%s", mapped);
                        if (access(file_path, F_OK) != 0) {
                            snprintf(file_path, sizeof(file_path), "/cache/www/assets/icons/%s", mapped);
                        }
                    }
                }
            }
        }
    }

    int is_gzip = 0;
    FILE *f = NULL;
    char src_path[520] = "";
    struct stat st_raw, st_gz;
    int has_raw = (stat(file_path, &st_raw) == 0);

    if (client_gzip || !has_raw) {
        char gz_path[520];
        snprintf(gz_path, sizeof(gz_path), "%s.gz", file_path);
        if (stat(gz_path, &st_gz) == 0) {
            if (!has_raw || st_gz.st_mtime >= st_raw.st_mtime) {
                f = fopen(gz_path, "rb");
                if (f) {
                    is_gzip = 1;
                    snprintf(src_path, sizeof(src_path), "%s", gz_path);
                }
            }
        }
    }

    if (!f && has_raw) {
        f = fopen(file_path, "rb");
        if (f) snprintf(src_path, sizeof(src_path), "%s", file_path);
    }

    if (!f && !strchr(rel_path, '.')) {
        const char *idx_raw = "/data/harmony/www/index.html";
        const char *idx_gz = "/data/harmony/www/index.html.gz";
        if (access(idx_raw, F_OK) != 0 && access(idx_gz, F_OK) != 0) {
            idx_raw = "/cache/www/index.html";
            idx_gz = "/cache/www/index.html.gz";
        }
        int has_idx_raw = (stat(idx_raw, &st_raw) == 0);
        int has_idx_gz = (stat(idx_gz, &st_gz) == 0);

        if (client_gzip || !has_idx_raw) {
            if (has_idx_gz) {
                if (!has_idx_raw || st_gz.st_mtime >= st_raw.st_mtime) {
                    f = fopen(idx_gz, "rb");
                    if (f) {
                        is_gzip = 1;
                        snprintf(src_path, sizeof(src_path), "%s", idx_gz);
                    }
                }
            }
        }
        if (!f && has_idx_raw) {
            f = fopen(idx_raw, "rb");
            if (f) snprintf(src_path, sizeof(src_path), "%s", idx_raw);
        }
        if (f) {
            strncpy(rel_path, "/index.html", sizeof(rel_path) - 1);
            rel_path[sizeof(rel_path) - 1] = '\0';
        }
    }

    if (!f) return 0;

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    const char *mime = get_mime_type(rel_path);
    const char *cache_hdr = (strstr(rel_path, "/assets/") != NULL) ?
        "Cache-Control: public, max-age=31536000, immutable\r\n" :
        "Cache-Control: no-cache, no-store, must-revalidate\r\nPragma: no-cache\r\nExpires: 0\r\n";
    char header[512];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %ld\r\n"
        "%s"
        "Access-Control-Allow-Origin: *\r\n"
        "%s"
        "Connection: %s\r\n"
        "%s\r\n",
        mime, fsize,
        is_gzip ? "Content-Encoding: gzip\r\n" : "",
        cache_hdr,
        keep_alive ? "keep-alive" : "close",
        keep_alive ? "Keep-Alive: timeout=2, max=64\r\n" : "");

    if (http_send_all(client_fd, header, (size_t)hlen) != 0) {
        fclose(f);
        return 1; /* the client is gone */
    }

    struct stat src;
    int has_src = strncmp(file_path, "/tmp/", 5) != 0 && fstat(fileno(f), &src) == 0;
    if (has_src) static_cache_note_page(rel_path, is_gzip, src_path, &src);

    if (fsize > 0 && static_cache_fits((size_t)fsize)) {
        char *file_buf = (char *)malloc((size_t)fsize);
        if (file_buf) {
            size_t nr = fread(file_buf, 1, (size_t)fsize, f);
            if (nr > 0) {
                if (strncmp(req, "HEAD ", 5) != 0) http_send_all(client_fd, file_buf, nr);
                if (has_src) {
                    static_cache_insert(rel_path, is_gzip, mime, file_buf, nr, src_path, &src);
                }
            }
            free(file_buf);
            fclose(f);
            return 1;
        }
    }

    if (strncmp(req, "HEAD ", 5) != 0) {
        char chunk[16384];
        size_t nr;
        while ((nr = fread(chunk, 1, sizeof(chunk), f)) > 0) {
            if (http_send_all(client_fd, chunk, nr) != 0) break;
        }
    }
    fclose(f);
    return 1;
}

/* 1 when the request announces a body that did not arrive whole: the client stopped sending or
 * closed, the body is larger than what the server reads, or the length is not a number >= 0.
 * The routes read the body as text, so a NUL byte counts as its end. */
static int http_body_incomplete(const char *req) {
    const char *hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) return 0;
    const char *cl = strcasestr(req, "Content-Length:");
    if (!cl || cl > hdr_end) return 0;
    cl += 15;
    while (*cl == ' ' || *cl == '\t') cl++;
    char *end = NULL;
    long n = strtol(cl, &end, 10);
    if (end == cl || n < 0) return 1;
    return strlen(hdr_end + 4) < (size_t)n;
}

/* Max HTTP request target length (path + query string). Reject longer targets with 414 (#956). */
#define HTTP_MAX_TARGET 2048

/* Parse "METHOD TARGET" from the request line. Returns 1 on success, 0 if malformed,
 * or -1 if the request target does not fit in path[psz]. */
static int http_parse_target(const char *req, char *method, size_t msz, char *path, size_t psz) {
    const char *p = req;
    while (*p == ' ' || *p == '\t') p++;
    size_t ml = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (ml + 1 >= msz) return 0;
        method[ml++] = *p++;
    }
    method[ml] = '\0';
    if (ml == 0) return 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '\r' || *p == '\n') return 0;
    size_t pl = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (pl + 1 >= psz) return -1;
        path[pl++] = *p++;
    }
    path[pl] = '\0';
    return pl > 0 ? 1 : 0;
}

static void http_process_request(int client_fd, const char *req) {
    char method[16] = {0}, path[HTTP_MAX_TARGET] = {0};
    int parsed = http_parse_target(req, method, sizeof(method), path, sizeof(path));
    if (parsed == -1) {
        send_json_error(client_fd, 414, "URI Too Long");
        close(client_fd);
        return;
    }
    if (parsed != 1) {
        close(client_fd);
        return;
    }

    char clean_path[HTTP_MAX_TARGET] = {0};
    strncpy(clean_path, path, sizeof(clean_path) - 1);
    char *qmark = strchr(clean_path, '?');
    const char *query = NULL;
    if (qmark) {
        *qmark = '\0';
        query = path + (qmark - clean_path) + 1;
    }

    const char *body = strstr(req, "\r\n\r\n");
    if (body) body += 4;

    /* Handle CORS OPTIONS preflight: only the Hub's own clients (http_origin_is_allowed) get
     * an Access-Control-Allow-Origin; any other origin is refused, so its browser never sends
     * the real request. */
    if (strcmp(method, "OPTIONS") == 0) {
        char origin_buf[160] = "";
        char host_buf[160] = "";
        http_header_value(req, "Origin", origin_buf, sizeof(origin_buf));
        http_header_value(req, "Host", host_buf, sizeof(host_buf));
        if (origin_buf[0] && http_request_is_cross_site(req)) {
            const char *refused =
                "HTTP/1.1 403 Forbidden\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            send(client_fd, refused, strlen(refused), 0);
            close(client_fd);
            return;
        }
        char opt_resp[512];
        snprintf(opt_resp, sizeof(opt_resp),
            "HTTP/1.1 204 No Content\r\n"
            "Access-Control-Allow-Origin: %s\r\n"
            "Vary: Origin\r\n"
            "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Authorization, Content-Type, X-Requested-With, Accept, Origin\r\n"
            "Access-Control-Max-Age: 86400\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n",
            origin_buf[0] ? origin_buf : "*");
        send(client_fd, opt_resp, strlen(opt_resp), 0);
        close(client_fd);
        return;
    }

    /* Requests from other web sites (a page opened in a browser on the LAN) are refused before
     * any route runs: forms, images and scripts of another site must not drive the Hub. The
     * OpenID Connect callback is the exception: the provider's page sends the browser there, and
     * its one-time state value ties it to a login this Hub started (http_oidc.c). */
    if (http_request_is_cross_site(req) && !http_oidc_is_cross_site_route(method, clean_path)) {
        const char *refused =
            "HTTP/1.1 403 Forbidden\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 49\r\n"
            "Connection: close\r\n\r\n"
            "{\"ok\":false,\"error\":\"Cross-site request refused\"}";
        send(client_fd, refused, strlen(refused), 0);
        close(client_fd);
        return;
    }

    char client_ip[48] = {0};
    if (get_client_ip(client_fd, client_ip, sizeof(client_ip)) != 0) {
        /* Peer address unknown (connection already reset): nobody to answer, and the request
         * must not run with a guessed address. */
        close(client_fd);
        return;
    }
    char auth_user[MAX_USERNAME_LEN] = {0};
    enum http_role auth_role = http_auth_check_request(req, client_ip, method, auth_user, sizeof(auth_user));

    /* Check HTTP authentication & RBAC permissions */
    if (strcmp(clean_path, "/api/auth/token") == 0 || http_oidc_is_open_route(method, clean_path) ||
        (strcmp(method, "GET") == 0 && strcmp(clean_path, "/api/auth/providers") == 0)) {
        /* Open login endpoints */
    } else if (strncmp(clean_path, "/api/", 5) == 0 || strcmp(clean_path, "/wifi") == 0 ||
        strcmp(clean_path, "/ethernet") == 0 || strcmp(clean_path, "/import") == 0 ||
        strncmp(clean_path, "/export/", 8) == 0 || strncmp(clean_path, "/ir/", 4) == 0 ||
        strncmp(clean_path, "/bt/", 4) == 0 || strcmp(clean_path, "/system") == 0 ||
        strcmp(clean_path, "/mqtt") == 0) {
        if (auth_role == ROLE_NONE) {
            http_auth_send_challenge(client_fd, client_ip);
            return;
        }
        if (auth_role == ROLE_USER && !http_auth_is_user_role_permitted(method, clean_path)) {
            static const char forbidden_body[] = "{\"ok\":false,\"error\":\"Forbidden: Admin access required\"}";
            char forbidden[512];
            int flen = snprintf(forbidden, sizeof(forbidden),
                "HTTP/1.1 403 Forbidden\r\n"
                "Content-Type: application/json\r\n"
                "Access-Control-Allow-Origin: *\r\n"
                "Access-Control-Allow-Headers: Authorization, Content-Type, X-Requested-With, Accept, Origin\r\n"
                "Content-Length: %zu\r\n"
                "Connection: close\r\n\r\n"
                "%s",
                sizeof(forbidden_body) - 1, forbidden_body);
            http_send_all(client_fd, forbidden, (size_t)flen);
            close(client_fd);
            return;
        }
    }

    /* Fallback static file serving */
    if ((strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) &&
        strncmp(clean_path, "/api/", 5) != 0 &&
        strcmp(clean_path, "/ws") != 0 &&
        strcmp(clean_path, "/health") != 0 &&
        strncmp(clean_path, "/export/", 8) != 0) {
        if (serve_static_file(client_fd, req, clean_path, 0)) {
            close(client_fd);
            return;
        }
    }

    /* Routes this platform does not offer (platform.h); none on the Hub */
    if (platform_route_unavailable(method, clean_path)) {
        send_json_error(client_fd, 501, "Not available on this platform: the operating system manages it");
        close(client_fd);
        return;
    }

    /* Dispatch to modular route handlers */
    if (http_oidc_handle(client_fd, method, clean_path, body, req, client_ip, auth_role)) return;
    if (http_api_auth_handle(client_fd, method, clean_path, query, body, req, client_ip, auth_role)) return;
    if (http_api_activities_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_device_combine_handle(client_fd, method, clean_path, body)) return;
    if (http_api_devices_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_commands_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_custom_icons_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_network_handle(client_fd, method, clean_path, query, body, req)) return;
    /* before the remotes: hub_rf's /api/rf/plugin-* routes are not passed on to it */
    if (http_api_remote_plugins_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_remotes_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_ota_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_backup_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_backup_gist_handle(client_fd, method, clean_path, body)) return;
    if (http_api_plugins_handle(client_fd, method, clean_path, query, body, req)) return;
    if (http_api_ssh_keys_handle(client_fd, method, clean_path, query, body, req, client_ip, auth_role, auth_user)) return;
    if (http_api_system_handle(client_fd, method, clean_path, query, body, req, auth_role, auth_user)) return;

    /* Unmatched route: 404 */
    send_json_error(client_fd, 404, "Not Found");
    close(client_fd);
}

/* Time limits per client, on the monotonic clock. A client that sends its request a byte
 * every few seconds restarted the 5 s receive timeout with every byte and kept its worker for
 * as long as it liked; eight such clients took every worker slot and the Hub answered 503 to
 * everyone else. */
#define HTTP_IDLE_MS 5000           /* no byte at all */
#define HTTP_CONN_DEADLINE_MS 30000 /* no new keep-alive request after this */

uint64_t http_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

ssize_t http_recv_until(int fd, void *buf, size_t len, uint64_t deadline_ms) {
    for (;;) {
        uint64_t now = http_mono_ms();
        if (now >= deadline_ms) return -1;
        uint64_t left = deadline_ms - now;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int r = poll(&pfd, 1, left > HTTP_IDLE_MS ? HTTP_IDLE_MS : (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1; /* idle for HTTP_IDLE_MS, deadline reached, or poll error */
        ssize_t n = recv(fd, buf, len, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        return n;
    }
}

void http_handle_client(int client_fd) {
    if (client_fd < 0) return;

    struct timeval rcv_tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));

    uint64_t conn_deadline = http_mono_ms() + HTTP_CONN_DEADLINE_MS;
    int req_count = 0;
    while (req_count < 64) {
        char *init_buf = (char *)calloc(1, HTTP_REQ_BUF_SIZE);
        if (!init_buf) {
            close(client_fd);
            return;
        }

        size_t total_hdr = 0;
        uint64_t hdr_deadline = http_mono_ms() + HTTP_HEADER_DEADLINE_MS;
        while (total_hdr < HTTP_REQ_BUF_SIZE - 1) {
            ssize_t n = http_recv_until(client_fd, init_buf + total_hdr, HTTP_REQ_BUF_SIZE - 1 - total_hdr,
                                        hdr_deadline);
            if (n <= 0) break;
            total_hdr += (size_t)n;
            init_buf[total_hdr] = '\0';
            if (strstr(init_buf, "\r\n\r\n") != NULL || ws_is_upgrade_req(init_buf)) {
                break;
            }
        }
        if (total_hdr == 0) {
            free(init_buf);
            close(client_fd);
            return;
        }
        req_count++;

        /* Check for WebSocket upgrade. With auth enabled the upgrade needs a PAT or session
         * token, as "Authorization: Bearer" or "?token=" in the request line; loopback callers
         * (hub_rf, hub_btstack) are admin without one, as for every request. */
        if (ws_is_upgrade_req(init_buf)) {
            char ws_ip[48] = {0};
            if (get_client_ip(client_fd, ws_ip, sizeof(ws_ip)) != 0 || http_request_is_cross_site(init_buf)) {
                /* Unknown peer address (reset connection), or a page of another web site
                 * opening a WebSocket to the Hub: refuse before any role is given */
                close(client_fd);
                free(init_buf);
                return;
            }
            char ws_user[MAX_USERNAME_LEN] = {0};
            char ws_cred[HTTP_AUTH_CRED_MAX] = {0};
            /* read before the check: a credential that ends during it is checked again */
            unsigned int auth_gen = http_auth_generation();
            enum http_role ws_role = http_auth_check_ws_upgrade(init_buf, ws_ip, ws_user, sizeof(ws_user),
                                                                ws_cred, sizeof(ws_cred));
#ifdef TEST_HARNESS
            /* test build: a wait between the check and the registration, so that a test can end
             * the credential inside it (test_ws_session_end.py) */
            {
                const char *d = getenv("HARMONY_TEST_WS_UPGRADE_DELAY_MS");
                if (d && atoi(d) > 0) usleep((useconds_t)atoi(d) * 1000);
            }
#endif
            if (ws_role == ROLE_NONE) {
                http_auth_send_challenge(client_fd, ws_ip); /* 401, closes the socket */
                free(init_buf);
                return;
            }
            /* A failed upgrade (bad request, no free client slot, send error) leaves the socket
             * unregistered: close it here, nobody else will */
            /* an admin's session or access token while authentication is on: the connection may
             * be the Home Assistant bridge and send frames of up to 65535 bytes (API.md 12.1).
             * Not a loopback caller ("L"), not one opened while authentication is off ("A", or a
             * token kept while off), not a Basic password ("B"). */
            int ws_flags = 0;
            if (ws_role == ROLE_ADMIN && (ws_cred[0] == 'S' || ws_cred[0] == 'P') && http_auth_is_enabled())
                ws_flags |= WS_FLAG_ADMIN_TOKEN;
            int up = ws_handle_upgrade_cred_flags(client_fd, init_buf, (int)ws_role, ws_cred, auth_gen, ws_flags);
            http_auth_wipe(ws_cred, sizeof(ws_cred)); /* a plain memset here is a dead store */
            if (up != 0) {
                close(client_fd);
            }
            /* registered with its role: the main loop owns the socket now, do not touch it */
            free(init_buf);
            return;
        }

        const char *req = init_buf;
        char *dyn_buf = NULL;

        /* Check Content-Length for large bodies (e.g. bundle import up to 2MB) */
        char *hdr_end = strstr(init_buf, "\r\n\r\n");
        if (hdr_end) {
            char *cl_pos = strcasestr(init_buf, "Content-Length:");
            if (cl_pos && cl_pos < hdr_end) {
                cl_pos += 15;
                while (*cl_pos == ' ' || *cl_pos == '\t') cl_pos++;
                long cl = atol(cl_pos);
                size_t hdr_len = (size_t)(hdr_end + 4 - init_buf);
                size_t body_recvd = (total_hdr >= hdr_len) ? (total_hdr - hdr_len) : 0;
                if (cl > http_body_limit(init_buf)) {
                    /* Refused before the body is read */
                    send_json_error(client_fd, 413, "Request body too large");
                    close(client_fd);
                    free(init_buf);
                    return;
                }
                if (cl > 0 && (size_t)cl > body_recvd) {   /* cl is within the route's limit */
                    size_t total_needed = hdr_len + (size_t)cl;
                    dyn_buf = (char *)malloc(total_needed + 1);
                    if (dyn_buf) {
                        memcpy(dyn_buf, init_buf, total_hdr);
                        size_t total_read = total_hdr;
                        uint64_t body_deadline = http_mono_ms() + HTTP_BODY_DEADLINE_MS;
                        while (total_read < total_needed) {
                            ssize_t r = http_recv_until(client_fd, dyn_buf + total_read,
                                                        total_needed - total_read, body_deadline);
                            if (r <= 0) break;
                            total_read += (size_t)r;
                        }
                        dyn_buf[total_read] = '\0';
                        req = dyn_buf;
                    }
                }
            }
        }

        /* A body cut short used to be handled as if it were whole, and some routes saved it */
        int bad_request = http_body_incomplete(req);
        char method[16] = {0}, path[HTTP_MAX_TARGET] = {0};
        int target_rc = http_parse_target(req, method, sizeof(method), path, sizeof(path));
        if (target_rc == -1) {
            send_json_error(client_fd, 414, "URI Too Long");
            close(client_fd);
            if (dyn_buf) free(dyn_buf);
            free(init_buf);
            return;
        }
        int have_target = (target_rc == 1);
        /* Every path is joined to a directory name: one that does not start with '/' named a
         * file next to the web root ("GET .bak/x" read /cache/www.bak/x) */
        if (have_target && path[0] != '/') bad_request = 1;
        if (bad_request) {
            send_json_error(client_fd, 400, "Bad request");
            close(client_fd);
            if (dyn_buf) free(dyn_buf);
            free(init_buf);
            return;
        }

        int keep_alive = is_http_keep_alive(req);
        int handled_static = 0;

        if (have_target) {
            char clean_path[HTTP_MAX_TARGET] = {0};
            strncpy(clean_path, path, sizeof(clean_path) - 1);
            char *qmark = strchr(clean_path, '?');
            if (qmark) *qmark = '\0';

            if ((strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) &&
                strncmp(clean_path, "/api/", 5) != 0 &&
                strcmp(clean_path, "/ws") != 0 &&
                strcmp(clean_path, "/health") != 0 &&
                strncmp(clean_path, "/export/", 8) != 0) {
                if (serve_static_file(client_fd, req, clean_path, keep_alive)) {
                    handled_static = 1;
                }
            }
        }

        if (!handled_static) {
            http_process_request(client_fd, req);
            if (dyn_buf) free(dyn_buf);
            free(init_buf);
            return;
        }

        if (dyn_buf) free(dyn_buf);
        free(init_buf);

        if (!keep_alive || http_mono_ms() >= conn_deadline) {
            close(client_fd);
            return;
        }

        struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
        fd_set rfd;
        FD_ZERO(&rfd);
        FD_SET(client_fd, &rfd);
        int sel = select(client_fd + 1, &rfd, NULL, NULL, &tv);
        if (sel <= 0) {
            close(client_fd);
            return;
        }
    }
    close(client_fd);
}

int http_server_init(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;

    fcntl(s, F_SETFD, FD_CLOEXEC);

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port > 0 ? port : HTTP_SERVER_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s);
        return -1;
    }

    if (listen(s, HTTP_MAX_CLIENTS) != 0) {
        close(s);
        return -1;
    }

    http_ensure_icons_extracted();

    return s;
}

void http_server_close(int server_fd) {
    if (server_fd >= 0) close(server_fd);
}
