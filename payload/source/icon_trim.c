#include "icon_trim.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "atomic_file.h"
#include "cJSON.h"
#include "icon_pack.h"

/* The folders whose .json files name icons: the configuration (devices, activities, favourites,
 * Home Assistant levels) and the remotes' maps and button lists beside it */
static const char *const k_config_dirs[] = { "/data/harmony/config", "/data/harmony", NULL };
#define CONFIG_FILE_MAX (2 * 1024 * 1024)

void icon_trim_stem(const char *name, char *out, size_t len) {
    if (!out || len == 0) return;
    out[0] = '\0';
    if (!name) return;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    size_t n = strcspn(base, "?#");
    const char *dot = NULL;
    for (size_t i = 0; i < n; i++) {
        if (base[i] == '.') dot = base + i;
    }
    if (dot) n = (size_t)(dot - base);
    static const char *const suffixes[] = { "_smallon", "_small", "_on", "_off", NULL };
    for (int i = 0; suffixes[i]; i++) {
        size_t s = strlen(suffixes[i]);
        if (n > s && strncasecmp(base + n - s, suffixes[i], s) == 0) {
            n -= s;
            break;
        }
    }
    if (n >= len) n = len - 1;
    for (size_t i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)base[i]);
    out[n] = '\0';
}

const char *icon_trim_alias(const char *file) {
    static const char *const alias[][2] = {
        { "watchtv.png", "tv.png" },
        { "smarttv.png", "tv.png" },
        { "movie.png", "BAB09C4A-E61D-4284-B1F3-84135F562217_small.png" },
        { "music.png", "72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png" },
        { "apple.png", "0F40F257-68C8-4F24-9561-3CB3441DA395_small.png" },
        { "roku.png", "6EBD03B8-C815-48BE-ADBB-D36E06CAAC5E_small.png" },
        { "pc.png", "computer.png" },
        { "receiver.png", "heos.png" },
        { "light.png", "bulb.png" },
        { "poweroff.png", "power_off.png" },
        { "generic.png", "default.png" },
    };
    for (size_t i = 0; file && i < sizeof(alias) / sizeof(alias[0]); i++) {
        if (strcmp(file, alias[i][0]) == 0) return alias[i][1];
    }
    return NULL;
}

void icon_refs_init(icon_refs_t *r) {
    memset(r, 0, sizeof(*r));
}

void icon_refs_free(icon_refs_t *r) {
    free(r->stem);
    memset(r, 0, sizeof(*r));
}

int icon_refs_has(const icon_refs_t *r, const char *name) {
    char stem[64];
    icon_trim_stem(name, stem, sizeof(stem));
    if (!stem[0]) return 0;
    for (size_t i = 0; i < r->count; i++) {
        if (strcmp(r->stem[i], stem) == 0) return 1;
    }
    return 0;
}

static void add_stem(icon_refs_t *r, const char *name) {
    char stem[64];
    icon_trim_stem(name, stem, sizeof(stem));
    if (!stem[0] || icon_refs_has(r, name)) return;
    if (r->count == r->cap) {
        size_t cap = r->cap ? r->cap * 2 : 32;
        char (*grown)[64] = realloc(r->stem, cap * sizeof(*grown));
        if (!grown) {
            r->failed = 1;
            return;
        }
        r->stem = grown;
        r->cap = cap;
    }
    memcpy(r->stem[r->count++], stem, sizeof(stem));
}

void icon_refs_add(icon_refs_t *r, const char *name) {
    if (!name) return;
    add_stem(r, name);
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    char file[64];
    size_t n = strcspn(base, "?#");
    if (n >= sizeof(file)) return;
    memcpy(file, base, n);
    file[n] = '\0';
    const char *alias = icon_trim_alias(file);
    if (alias) add_stem(r, alias);
}

/* A string that names a PNG file: "tv.png", "/assets/icons/tv.png?v=2" */
static int names_png(const char *s) {
    if (!s) return 0;
    size_t n = strcspn(s, "?#");
    return n > 4 && strncasecmp(s + n - 4, ".png", 4) == 0;
}

void icon_refs_from_json(icon_refs_t *r, const cJSON *node) {
    for (const cJSON *it = node; it; it = it->next) {
        if (it->string && names_png(it->string)) icon_refs_add(r, it->string);
        if (cJSON_IsString(it) && names_png(it->valuestring)) icon_refs_add(r, it->valuestring);
        if (it->child) icon_refs_from_json(r, it->child);
    }
}

void icon_refs_add_standard(icon_refs_t *r) {
    static const char *const standard[] = {
        "home.png", "bulb_on.png", "plug_on.png", "power_on.png", "blinds_on.png",
        "9CCF9A96-B984-4AEB-9227-9B565FF74E06_on.png", "72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png", NULL
    };
    for (int i = 0; standard[i]; i++) icon_refs_add(r, standard[i]);
}

/* A file that cannot be read may name any icon: r->failed, and the archive stays */
static void refs_from_file(icon_refs_t *r, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        if (errno != ENOENT) r->failed = 1;
        return;
    }
    if (!S_ISREG(st.st_mode) || st.st_size <= 0) return;
    cJSON *root = NULL;
    FILE *f = st.st_size <= CONFIG_FILE_MAX ? fopen(path, "rb") : NULL;
    char *buf = f ? malloc((size_t)st.st_size + 1) : NULL;
    if (buf) {
        buf[fread(buf, 1, (size_t)st.st_size, f)] = '\0';
        root = cJSON_Parse(buf);
    }
    free(buf);
    if (f) fclose(f);
    if (root) {
        icon_refs_from_json(r, root);
    } else {
        printf("[-] Icon archive: %s cannot be read for the icons it uses\n", path);
        r->failed = 1;
    }
    cJSON_Delete(root);
}

static void refs_from_config(icon_refs_t *r) {
    for (int d = 0; k_config_dirs[d]; d++) {
        DIR *dir = opendir(k_config_dirs[d]);
        if (!dir) {
            if (errno != ENOENT) r->failed = 1;
            continue;
        }
        struct dirent *de;
        while ((de = readdir(dir)) != NULL) {
            size_t n = strlen(de->d_name);
            if (de->d_name[0] == '.' || n < 6 || strcmp(de->d_name + n - 5, ".json") != 0) continue;
            char path[512];
            snprintf(path, sizeof(path), "%s/%s", k_config_dirs[d], de->d_name);
            refs_from_file(r, path);
        }
        closedir(dir);
    }
    icon_refs_add_standard(r);
}

/* The archive's names the configuration uses, collected under the pack lock (no icon_pack call) */
typedef struct {
    const icon_refs_t *refs;
    char (*name)[128];
    size_t count, cap;
    int failed;
} wanted_t;

static void collect_wanted(const char *name, void *ctx) {
    wanted_t *w = ctx;
    if (!icon_refs_has(w->refs, name) || strlen(name) >= sizeof(w->name[0])) return;
    if (w->count == w->cap) {
        size_t cap = w->cap ? w->cap * 2 : 32;
        char (*grown)[128] = realloc(w->name, cap * sizeof(*grown));
        if (!grown) {
            w->failed = 1;
            return;
        }
        w->name = grown;
        w->cap = cap;
    }
    snprintf(w->name[w->count++], sizeof(w->name[0]), "%s", name);
}

/* ICON_TRIM_NAMES_FILE, 0 when written */
static int write_names(const icon_refs_t *r) {
    size_t len = 0;
    char *text = malloc(r->count * sizeof(r->stem[0]) + 1);
    if (!text) return -1;
    for (size_t i = 0; i < r->count; i++) len += (size_t)sprintf(text + len, "%s\n", r->stem[i]);
    int rc = atomic_file_write(ICON_TRIM_NAMES_FILE, text, len);
    free(text);
    return rc;
}

int icon_archive_installed(long *bytes) {
    static const char *const archives[] = ICON_TRIM_ARCHIVES;
    for (int i = 0; archives[i]; i++) {
        struct stat st;
        if (stat(archives[i], &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            if (bytes) *bytes = (long)st.st_size;
            return 1;
        }
    }
    if (bytes) *bytes = 0;
    return 0;
}

int icon_trim_run(int *kept) {
    if (kept) *kept = 0;
    if (access(ICON_TRIM_KEEP_FILE, F_OK) == 0 || !icon_archive_installed(NULL)) return 0;
    if (!icon_pack_available()) {
        /* an older archive without the pack index: build/deploy_hub.py repacks it */
        printf("[*] Icon archive: not packed, kept (deploy again to repack it)\n");
        return 0;
    }
    icon_refs_t refs;
    icon_refs_init(&refs);
    refs_from_config(&refs);
    wanted_t w = { .refs = &refs };
    icon_pack_list(collect_wanted, &w);

    mkdir(ICON_TRIM_STOCK_DIR, 0755);
    int written = 0, failed = refs.failed || w.failed;
    for (size_t i = 0; i < w.count && !failed; i++) {
        char path[256];
        snprintf(path, sizeof(path), ICON_TRIM_STOCK_DIR "/%s", w.name[i]);
        size_t len = 0;
        unsigned char *png = icon_pack_read(w.name[i], &len);
        if (!png) {
            failed = 1;
            break;
        }
        struct stat st;
        if (!(stat(path, &st) == 0 && (size_t)st.st_size == len)) {
            if (atomic_file_write(path, png, len) != 0) failed = 1;
            else written++;
        }
        free(png);
    }
    if (!failed && write_names(&refs) != 0) failed = 1;
    size_t used = w.count;
    free(w.name);
    icon_refs_free(&refs);
    if (kept) *kept = written;
    if (failed) {
        printf("[-] Icon archive: the icons in use could not all be found or kept in " ICON_TRIM_STOCK_DIR
               ": the archive stays\n");
        return -1;
    }

    static const char *const archives[] = ICON_TRIM_ARCHIVES;
    for (int i = 0; archives[i]; i++) {
        if (unlink(archives[i]) != 0 && errno != ENOENT)
            printf("[-] Icon archive: %s could not be removed: %s\n", archives[i], strerror(errno));
    }
    printf("[+] Icon archive removed: the %zu icons the configuration uses are in " ICON_TRIM_STOCK_DIR
           " (%d written now). Settings, icon_archive_keep keeps the whole archive.\n",
           used, written);
    return 0;
}

static pthread_mutex_t s_trim_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_trim_running = 0;

static void *trim_thread(void *arg) {
    int delay = (int)(long)arg;
    if (delay > 0) sleep((unsigned)delay);
    icon_trim_run(NULL);
    pthread_mutex_lock(&s_trim_lock);
    s_trim_running = 0;
    pthread_mutex_unlock(&s_trim_lock);
    return NULL;
}

void icon_trim_start(int delay_s) {
    pthread_mutex_lock(&s_trim_lock);
    if (s_trim_running) {
        pthread_mutex_unlock(&s_trim_lock);
        return;
    }
    s_trim_running = 1;
    pthread_mutex_unlock(&s_trim_lock);
    pthread_t th;
    if (pthread_create(&th, NULL, trim_thread, (void *)(long)delay_s) == 0) {
        pthread_detach(th);
    } else {
        pthread_mutex_lock(&s_trim_lock);
        s_trim_running = 0;
        pthread_mutex_unlock(&s_trim_lock);
    }
}
