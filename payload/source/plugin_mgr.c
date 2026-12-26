#define _GNU_SOURCE
#include "plugin_mgr.h"
#include "plugin_stage.h"
#include "plugin_defs.h"
#include "atomic_file.h"
#include "http_util.h"
#include "config_store.h"
#include "cmd_range.h"
#include "cmd_ir_alt.h"
#include "config_sanitize.h"
#include "net_device.h"
#include "cJSON.h"
#include "sha256.h"
#include "harmony_version.h"
#include "mono_cond.h"
#include "ota_source.h"
#include "platform.h"
#include "ota_verify.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/statvfs.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <ctype.h>
#include <pthread.h>
#include <sys/wait.h>
#include <sys/utsname.h>

extern char **environ;

static uint64_t compute_dir_size_bytes(const char *dir_path) {
    uint64_t total = 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char subpath[512];
        int n = snprintf(subpath, sizeof(subpath), "%s/%s", dir_path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(subpath)) continue;
        struct stat st;
        if (lstat(subpath, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                total += compute_dir_size_bytes(subpath);
            } else if (S_ISREG(st.st_mode)) {
                total += (uint64_t)st.st_size;
            }
        }
    }
    closedir(d);
    return total;
}

static void format_bytes(uint64_t bytes, char *out, size_t out_sz) {
    if (bytes < 1024) {
        snprintf(out, out_sz, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(out, out_sz, "%.1f KB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024 * 1024) {
        snprintf(out, out_sz, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(out, out_sz, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
}

static int is_safe_plugin_id(const char *id) {
    return plugin_mgr_is_safe_id(id);
}

/* Download limits. /tmp is RAM (30 MB in total on the Hub, a few MB free) and /data is 5 MB of
 * flash shared with the configuration: the largest published plugin archive is 58 KB. */
#define FETCH_ARCHIVE_MAX_BYTES (1L * 1024 * 1024)
#define FETCH_ARCHIVE_MAX_MS    120000
#define FETCH_FILE_MAX_BYTES    (512L * 1024)
#define FETCH_SMALL_MAX_BYTES   (256L * 1024)
#define FETCH_SMALL_MAX_MS      20000

/* A URL handed to wget. URLs come from the network (repositories, manifests) and from API
 * callers: one used to go into a shell command line, where a quote or $( ) ran as root. */
static int is_safe_url(const char *url) {
    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) return 0;
    if (strlen(url) > 400) return 0;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (isalnum(*p) || strchr("-._~:/?#@&+,=%", *p)) continue;
        return 0;
    }
    return 1;
}

/* A file path named in a manifest: relative, inside the plugin directory, plain characters.
 * No part starts with a dot: the copy into place skips dot names, and a "bin/.drv"
 * entrypoint installed as "ok" without its binary. */
static int is_safe_rel_path(const char *f) {
    if (!f || !f[0] || f[0] == '/' || strlen(f) > 200) return 0;
    if (f[0] == '.' || strstr(f, "/.") || strstr(f, "//")) return 0;
    for (const unsigned char *p = (const unsigned char *)f; *p; p++) {
        if (isalnum(*p) || *p == '.' || *p == '_' || *p == '-' || *p == '/') continue;
        return 0;
    }
    return 1;
}

/* hub_fetch (certificate checked), or wget without a shell when the Hub has no hub_fetch,
 * its library or the CA bundle (host tests); the output is removed when the download failed */
static int fetch_url(const char *url, const char *out_path, long max_bytes, unsigned int max_ms) {
    if (!is_safe_url(url)) return -1;
    int checked = fetch_url_checked(url, out_path, max_bytes, max_ms, 10);
    if (checked != RUN_NO_FETCH) return checked;
    /* busybox with its wget applet on the Hub; a plain wget elsewhere (host tests) */
    static const char *const tools[][2] = {
        { "/cache/bin/busybox", "wget" }, { "/data/harmony/bin/busybox", "wget" },
        { "/usr/bin/wget", NULL }, { "/bin/wget", NULL }
    };
    int rc = -1;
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
        argv[a++] = (char *)out_path;
        argv[a++] = (char *)url;
        argv[a] = NULL;
        rc = run_argv_limited(argv, out_path, max_bytes, max_ms);
        if (rc == 0 || rc == RUN_TOO_BIG || rc == RUN_TOO_SLOW) break;
    }
    if (rc != 0) unlink(out_path);
    return rc;
}

static int file_sha256_hex(const char *path, char out_hex[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) sha256_update(&ctx, buf, n);
    int err = ferror(f);
    fclose(f);
    if (err) return -1;
    uint8_t d[32];
    sha256_final(d, &ctx);
    for (int i = 0; i < 32; i++) snprintf(out_hex + 2 * i, 3, "%02x", d[i]);
    return 0;
}

/* Every entry of the archive is a plain file or directory under the unpack directory: a
 * "../" name, an absolute name or a link entry wrote outside it during the unpack */
static int archive_entries_safe(const char *archive_path, const char *list_path, uint64_t *unpacked) {
    *unpacked = 0;
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "export PATH=/cache/bin:/data/harmony/bin:$PATH; tar -tvzf \"%s\" > \"%s\" 2>/dev/null",
             archive_path, list_path);
    int ok = (system(cmd) == 0);
    FILE *f = ok ? fopen(list_path, "r") : NULL;
    char line[1024];
    while (ok && f && fgets(line, sizeof(line), f)) {
        if (line[0] != '-' && line[0] != 'd') ok = 0;
        /* BusyBox tar lists a hard link as a plain file ("-rw-r--r-- ... name -> target") */
        if (strstr(line, " -> ")) ok = 0;
        unsigned long long sz = 0;
        if (ok && sscanf(line, "%*s %*s %llu", &sz) == 1) *unpacked += sz;
    }
    if (f) fclose(f);
    if (ok) {
        snprintf(cmd, sizeof(cmd),
                 "export PATH=/cache/bin:/data/harmony/bin:$PATH; tar -tzf \"%s\" > \"%s\" 2>/dev/null",
                 archive_path, list_path);
        ok = (system(cmd) == 0);
        f = ok ? fopen(list_path, "r") : NULL;
        while (ok && f && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            const char *name = line;
            while (name[0] == '.' && name[1] == '/') name += 2;
            if (name[0] == '/') ok = 0;
            for (const char *c = name; ok && *c; ) {
                size_t len = strcspn(c, "/");
                if (len == 2 && c[0] == '.' && c[1] == '.') ok = 0;
                c += len;
                if (*c == '/') c++;
            }
        }
        if (f) fclose(f);
    }
    unlink(list_path);
    return ok;
}

/* A temp path no other request uses: names from time(NULL) alone collided for two requests in
 * the same second (one removed the other's files) */
static void tmp_name(char *out, size_t out_sz, const char *prefix, const char *suffix) {
    static unsigned int s_seq = 0;
    unsigned int seq = __sync_fetch_and_add(&s_seq, 1);
    snprintf(out, out_sz, "%s_%ld_%d_%u%s", prefix, (long)time(NULL), (int)getpid(), seq, suffix);
}

/* /tmp/plugins/<id>.stopped: stopped by request (stop, disable, uninstall, shutdown). The
 * watchdog leaves such a plugin alone; it used to start it again within 10 s. */
static void stopped_marker_path(const char *plugin_id, char *out, size_t out_sz) {
    snprintf(out, out_sz, "%s/%s.stopped", HARMONY_PLUGINS_RUN_DIR, plugin_id);
}

static int is_stopped_by_request(const char *plugin_id) {
    char p[128];
    stopped_marker_path(plugin_id, p, sizeof(p));
    return access(p, F_OK) == 0;
}

/* The plugins hub_daemon started: hub_daemon forks and execs each one itself and keeps its
 * pid. A pid file written by the plugin used to decide what was running and what got killed;
 * a stale one named another process. Only waitpid() on a pid of this table: other threads
 * run system(), and a waitpid(-1) would take their child's status. */
#define MAX_CHILDREN 16
static struct {
    char id[64];
    pid_t pid;
    time_t started;
    time_t started_mono;
    int on_demand;
    unsigned events; /* 1 << PLUGIN_EV_*: the manifest's "events", read at the start */
    unsigned all;    /* those of them with ":all" */
} s_kids[MAX_CHILDREN];
static unsigned s_events_wanted; /* the events of all running plugins (atomic) */
static pthread_mutex_t s_kids_lock = PTHREAD_MUTEX_INITIALIZER;

/* In-memory plugin metadata cache so key-path lookups (on_demand, enabled) never read flash.
 * Refreshed on init, install/update, enable/disable, and uninstall. Leaf lock only. */
#ifndef MAX_PLUGIN_META
#define MAX_PLUGIN_META 64
#endif
typedef struct {
    char id[64];
    int on_demand;
    int enabled;
    int runnable; /* built for this Hub, and its program is there */
} plugin_meta_t;
static plugin_meta_t s_meta[MAX_PLUGIN_META];
static int s_meta_ready = 0;
static pthread_mutex_t s_meta_lock = PTHREAD_MUTEX_INITIALIZER;

/* Plugins with a start or stop under way: a second one for the same id answers busy. Two
 * restarts at once removed the socket the newer instance had just bound. Its own lock:
 * do_start() holds s_kids_lock across fork(). */
static char s_busy[MAX_CHILDREN][64];
static pthread_mutex_t s_busy_lock = PTHREAD_MUTEX_INITIALIZER;

static int busy_take(const char *id) {
    int slot = -1;
    pthread_mutex_lock(&s_busy_lock);
    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (strcmp(s_busy[i], id) == 0) {
            slot = -2;
            break;
        }
        if (!s_busy[i][0] && slot == -1) slot = i;
    }
    if (slot >= 0) snprintf(s_busy[slot], sizeof(s_busy[slot]), "%s", id);
    pthread_mutex_unlock(&s_busy_lock);
    return slot >= 0;
}

static void busy_drop(const char *id) {
    pthread_mutex_lock(&s_busy_lock);
    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (strcmp(s_busy[i], id) == 0) s_busy[i][0] = '\0';
    }
    pthread_mutex_unlock(&s_busy_lock);
}

/* The environment handed to plugins, copied once at init: walking environ (or getenv) at
 * each start raced with setenv("TZ") of a settings save on another thread. TZ is left out:
 * uClibc reads /etc/TZ, which the settings save keeps current. */
static char **s_base_env;
static char *s_env_path; /* "PATH=/cache/bin:/data/harmony/bin:<inherited PATH>" */
/* "LD_LIBRARY_PATH=<HARMONY_PLUGIN_LIB_DIR>[:<inherited>]": the shared libraries for plugins
 * (libbearssl.so.0). The stock ld-uClibc 0.9.30 ignores DT_RPATH, so -Wl,-rpath alone does
 * not find them (checked on a Hub: "can't load library"). */
static char *s_env_ldpath;

static void snapshot_env(void) {
    if (s_base_env) return;
    size_t n = 0;
    while (environ && environ[n]) n++;
    char **e = calloc(n + 1, sizeof(char *));
    if (!e) return;
    size_t k = 0;
    const char *old_path = NULL, *old_ld = NULL;
    for (size_t i = 0; i < n; i++) {
        const char *v = environ[i];
        if (strncmp(v, "PATH=", 5) == 0) old_path = v + 5;
        if (strncmp(v, "LD_LIBRARY_PATH=", 16) == 0) old_ld = v + 16;
        if (strncmp(v, "PATH=", 5) == 0 || strncmp(v, "HARMONY_", 8) == 0 || strncmp(v, "TZ=", 3) == 0 ||
            strncmp(v, "LD_LIBRARY_PATH=", 16) == 0) continue;
        if ((e[k] = strdup(v)) != NULL) k++;
    }
    /* sized to the inherited PATH: a fixed buffer cut a long one before /usr/bin */
    if (!old_path || !old_path[0]) old_path = "/bin:/sbin:/usr/bin:/usr/sbin";
    size_t path_len = strlen(old_path) + sizeof("PATH=/cache/bin:/data/harmony/bin:");
    if ((s_env_path = malloc(path_len)) != NULL) snprintf(s_env_path, path_len, "PATH=/cache/bin:/data/harmony/bin:%s", old_path);
    size_t ld_len = (old_ld ? strlen(old_ld) : 0) + sizeof("LD_LIBRARY_PATH=" HARMONY_PLUGIN_LIB_DIR ":");
    if ((s_env_ldpath = malloc(ld_len)) != NULL)
        snprintf(s_env_ldpath, ld_len, "LD_LIBRARY_PATH=%s%s%s", HARMONY_PLUGIN_LIB_DIR,
                 old_ld && old_ld[0] ? ":" : "", old_ld && old_ld[0] ? old_ld : "");
    s_base_env = e;
}

/* The id of a plugin this hub_daemon started, from the process's environment: every plugin
 * it starts has HARMONY_PLUGIN_ID=<id> and HARMONY_SOCKET=<run folder>/<id>.sock, and its
 * helpers inherit both. A program started by hand in a plugin folder has neither (the old
 * sweep by working directory killed those, and the shell that ran init.sh from there); a
 * shell that only exported HARMONY_PLUGIN_ID, or the plugins of another run folder (a second
 * test daemon), do not have this socket. */
/* Reads /proc/<pid>/environ into buf (cap bytes); returns the length, -1 when it cannot be
 * opened (gone, or not ours) */
static ssize_t read_proc_environ(pid_t pid, char *buf, size_t cap) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/environ", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t len = 0;
    ssize_t r;
    while (len < cap - 1 && (r = read(fd, buf + len, cap - 1 - len)) > 0) len += (size_t)r;
    close(fd);
    return (ssize_t)len;
}

/* 1 when an empty environ of pid means "ask again": a user process that is not a zombie. A
 * process in the middle of execve() reads as empty until the kernel has placed the new
 * environment (between exec_mmap() and create_elf_tables()); kernel threads and zombies read
 * as empty for good. PF_KTHREAD is 0x00200000 in 2.6.31 and in 6.18. */
#define PROC_PF_KTHREAD 0x00200000u
static int proc_env_may_come(pid_t pid) {
    char path[64], st[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(st, sizeof(st), f) != NULL;
    fclose(f);
    const char *p = ok ? strrchr(st, ')') : NULL;
    char state = 0;
    unsigned int flags = 0;
    if (!p || sscanf(p + 1, " %c %*d %*d %*d %*d %*d %u", &state, &flags) != 2) return 0;
    return state != 'Z' && state != 'X' && !(flags & PROC_PF_KTHREAD);
}

/* How often, and how far apart, an empty environ of a user process is read again: the exec
 * window is microseconds, but a process preempted inside it on a loaded CPU stays there for
 * as long as it waits for the CPU. Only processes caught inside an exec pay this. */
#ifndef PROC_ENV_RETRIES
#define PROC_ENV_RETRIES 50
#endif
#define PROC_ENV_RETRY_US 2000

static int proc_plugin_id(pid_t pid, char *id_out, size_t id_sz) {
    const size_t cap = 32768;
    char *buf = malloc(cap);
    if (!buf) return 0;
    ssize_t got = read_proc_environ(pid, buf, cap);
    /* a plugin helper inside an exec: missed here, it outlived the stop or the uninstall
     * (and the plugin's folder) */
    for (int i = 0; got == 0 && i < PROC_ENV_RETRIES && proc_env_may_come(pid); i++) {
        usleep(PROC_ENV_RETRY_US);
        got = read_proc_environ(pid, buf, cap);
    }
    if (got <= 0) {
        free(buf);
        return 0;
    }
    size_t len = (size_t)got;
    buf[len] = '\0';
    const char *idv = NULL, *sockv = NULL;
    for (size_t off = 0; off < len; off += strlen(buf + off) + 1) {
        const char *v = buf + off;
        if (strncmp(v, "HARMONY_PLUGIN_ID=", 18) == 0) idv = v + 18;
        else if (strncmp(v, "HARMONY_SOCKET=", 15) == 0) sockv = v + 15;
    }
    int hit = 0;
    if (idv && sockv && is_safe_plugin_id(idv)) {
        char want[200];
        snprintf(want, sizeof(want), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, idv);
        hit = strcmp(sockv, want) == 0;
        if (hit) snprintf(id_out, id_sz, "%s", idv);
    }
    free(buf);
    return hit;
}

static pid_t read_ppid(pid_t pid) {
    char path[64], st[256];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(st, sizeof(st), f) != NULL;
    fclose(f);
    const char *p = ok ? strrchr(st, ')') : NULL;
    int ppid = 0;
    if (!p || sscanf(p + 1, " %*c %d", &ppid) != 1) return 0;
    return (pid_t)ppid;
}

/* 1 when pgid is the process group of a plugin a slot tracks (its leader's pid) */
static int tracked_group(pid_t pgid) {
    int hit = 0;
    pthread_mutex_lock(&s_kids_lock);
    for (int i = 0; i < MAX_CHILDREN && pgid > 0; i++) {
        if (s_kids[i].pid == pgid) hit = 1;
    }
    pthread_mutex_unlock(&s_kids_lock);
    return hit;
}

/* Time a plugin process has after its SIGTERM before the SIGKILL: the EXIT trap of the
 * ps5-wake helper restores the Hub's Bluetooth address and removes its lock, about 5 s */
#ifndef PLUGIN_TERM_GRACE_S
#define PLUGIN_TERM_GRACE_S 8
#endif

/* Plugin processes no slot tracks that were sent SIGTERM, and when the SIGKILL is due */
#define MAX_LEFTOVERS 32
static struct {
    pid_t pid;
    time_t kill_at;
} s_left[MAX_LEFTOVERS];
static pthread_mutex_t s_left_lock = PTHREAD_MUTEX_INITIALIZER;

/* Seconds on the monotonic clock: the SNTP step from 1970 does not cut or stretch the grace */
static time_t mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

/* Plugin processes no slot tracks: helpers left when a plugin's leader died, a copy that
 * daemonized, the plugins of a hub_daemon that was killed. Each gets one SIGTERM, and the
 * SIGKILL PLUGIN_TERM_GRACE_S later from plugin_mgr_tick(): nothing waits here, and this
 * runs on the main loop (a watchdog restart). A process of the group `signalled` (a stop just
 * sent it SIGTERM) gets no second one: that cut its EXIT trap short. hub_daemon and its
 * ancestors are never taken (a shell with the plugin environment that started it), nor a
 * running instance a slot tracks. id NULL: every plugin's. */
static void sweep_leftovers(const char *id, pid_t signalled) {
    pid_t mine[16];
    int n_mine = 0;
    for (pid_t p = getpid(); p > 1 && n_mine < 16; p = read_ppid(p)) mine[n_mine++] = p;
    pid_t found[64], group[64];
    int n = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 64) {
        if (de->d_name[0] < '1' || de->d_name[0] > '9') continue;
        pid_t pid = (pid_t)atoi(de->d_name);
        int skip = pid <= 1;
        for (int i = 0; i < n_mine && !skip; i++) skip = pid == mine[i];
        char pid_id[64];
        if (skip || !proc_plugin_id(pid, pid_id, sizeof(pid_id)) || (id && strcmp(pid_id, id) != 0)) continue;
        pid_t g = getpgid(pid);
        if (tracked_group(g)) continue;
        group[n] = g;
        found[n++] = pid;
    }
    closedir(d);
    time_t now = mono_s();
    pthread_mutex_lock(&s_left_lock);
    for (int i = 0; i < n; i++) {
        int j, free_j = -1;
        for (j = 0; j < MAX_LEFTOVERS && s_left[j].pid != found[i]; j++) {
            if (s_left[j].pid <= 0 && free_j < 0) free_j = j;
        }
        if (j < MAX_LEFTOVERS) continue; /* signalled already, SIGKILL when due */
        if (signalled <= 0 || group[i] != signalled) {
            printf("[*] Stopping plugin process %d that hub_daemon does not track (%s)\n", (int)found[i], id ? id : "any plugin");
            kill(found[i], SIGTERM);
        }
        if (free_j >= 0) {
            s_left[free_j].pid = found[i];
            s_left[free_j].kill_at = now + PLUGIN_TERM_GRACE_S;
        } else {
            kill(found[i], SIGKILL); /* table full */
        }
    }
    pthread_mutex_unlock(&s_left_lock);
}

/* SIGKILL to the leftovers whose grace has passed (all of them with force), when they still
 * have the plugin environment: a pid that ended and was reused is not taken. Returns how many
 * are still waiting. */
static int reap_leftovers(int force) {
    int waiting = 0;
    time_t now = mono_s();
    pthread_mutex_lock(&s_left_lock);
    for (int j = 0; j < MAX_LEFTOVERS; j++) {
        pid_t pid = s_left[j].pid;
        if (pid <= 0) continue;
        char pid_id[64];
        if (kill(pid, 0) != 0 || !proc_plugin_id(pid, pid_id, sizeof(pid_id))) {
            s_left[j].pid = 0;
        } else if (force || now >= s_left[j].kill_at) {
            printf("[*] Plugin process %d (%s) still there after SIGTERM: SIGKILL\n", (int)pid, pid_id);
            kill(pid, SIGKILL);
            s_left[j].pid = 0;
        } else {
            waiting++;
        }
    }
    pthread_mutex_unlock(&s_left_lock);
    return waiting;
}

static int kid_find_locked(const char *id) {
    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (s_kids[i].pid > 0 && strcmp(s_kids[i].id, id) == 0) return i;
    }
    return -1;
}

/* After every change of a slot of s_kids */
static void events_wanted_locked(void) {
    unsigned any = 0;
    for (int i = 0; i < MAX_CHILDREN; i++)
        if (s_kids[i].pid > 0) any |= s_kids[i].events;
    __atomic_store_n(&s_events_wanted, any, __ATOMIC_RELEASE);
}

int plugin_mgr_event_wanted(plugin_event_t ev) {
    return (__atomic_load_n(&s_events_wanted, __ATOMIC_ACQUIRE) >> ev) & 1u;
}

_Static_assert(PLUGIN_TAKERS_MAX == MAX_CHILDREN, "plugin_mgr_event_takers() has room for every plugin");
int plugin_mgr_event_takers(plugin_event_t ev, plugin_taker_t *out) {
    int n = 0;
    if (!plugin_mgr_event_wanted(ev)) return 0;
    pthread_mutex_lock(&s_kids_lock);
    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (s_kids[i].pid <= 0 || !((s_kids[i].events >> ev) & 1u)) continue;
        memcpy(out[n].id, s_kids[i].id, sizeof(out[n].id));
        out[n++].all = (s_kids[i].all >> ev) & 1u;
    }
    pthread_mutex_unlock(&s_kids_lock);
    return n;
}

/* 1 while the child of slot i runs; reaps it and frees the slot once it has exited */
static int kid_alive_locked(int i) {
    int status = 0;
    pid_t r = waitpid(s_kids[i].pid, &status, WNOHANG);
    if (r == 0) return 1;
    /* not reapable here (a thread library that gives each thread its own pid): trust the
     * signal check rather than start a second copy */
    if (r < 0 && errno == ECHILD && kill(s_kids[i].pid, 0) == 0) return 1;
    if (r == s_kids[i].pid) {
        if (WIFEXITED(status)) {
            if (!s_kids[i].on_demand || WEXITSTATUS(status) != 0) {
                printf("[!] Plugin '%s' (pid %d) exited with status %d\n", s_kids[i].id, (int)r, WEXITSTATUS(status));
            }
        } else if (WIFSIGNALED(status)) {
            printf("[!] Plugin '%s' (pid %d) killed by signal %d\n", s_kids[i].id, (int)r, WTERMSIG(status));
        }
    }
    s_kids[i].pid = 0;
    s_kids[i].id[0] = '\0';
    s_kids[i].on_demand = 0;
    s_kids[i].started_mono = 0;
    events_wanted_locked();
    return 0;
}

static pid_t running_pid(const char *plugin_id) {
    pid_t pid = 0;
    pthread_mutex_lock(&s_kids_lock);
    int i = kid_find_locked(plugin_id);
    if (i >= 0 && kid_alive_locked(i)) pid = s_kids[i].pid;
    pthread_mutex_unlock(&s_kids_lock);
    return pid;
}

/* A remote plugin is data only: a report decoder the Hub publishes, never a process.
 * Identified only by remote_definition (never by "kind": "remote" alone, so older executable
 * plugins carrying that label keep running as processes). */
static int is_remote_manifest(const cJSON *m) {
    return cJSON_GetObjectItemCaseSensitive(m, "remote_definition") != NULL;
}

static cJSON *installed_manifest(const char *plugin_id) {
    char path[256];
    snprintf(path, sizeof(path), "%s/%s/manifest.json", HARMONY_PLUGINS_DIR, plugin_id);
    size_t len = 0;
    char *text = read_file_text_alloc(path, 32768, &len);
    cJSON *m = text ? cJSON_Parse(text) : NULL;
    free(text);
    return m;
}

static int installed_remote(const char *plugin_id) {
    cJSON *m = installed_manifest(plugin_id);
    int remote = m && is_remote_manifest(m);
    cJSON_Delete(m);
    return remote;
}

static int is_plugin_enabled(const char *plugin_id);
static int is_stopped_by_request(const char *plugin_id);
static int is_official_repo_url(const char *url);

/* An output plugin is data only too: a device the Hub drives on its own transport (plugin_defs.h) */
static int is_output_manifest(const cJSON *m) {
    return cJSON_GetObjectItemCaseSensitive(m, "output_definition") != NULL;
}

static int installed_output(const char *plugin_id) {
    cJSON *m = installed_manifest(plugin_id);
    int output = m && is_output_manifest(m);
    cJSON_Delete(m);
    return output;
}

/* An app theme is data only too: the colours of the web and mobile app (plugin_defs.h) */
static int is_app_theme_manifest(const cJSON *m) {
    return cJSON_GetObjectItemCaseSensitive(m, "app_theme") != NULL;
}

static int installed_app_theme(const char *plugin_id) {
    cJSON *m = installed_manifest(plugin_id);
    int theme = m && is_app_theme_manifest(m);
    cJSON_Delete(m);
    return theme;
}

/* The installed output plugins, for the key path: a key must not read a manifest. Every change of
 * a plugin folder ends in output_ids_refresh(). */
static pthread_mutex_t s_output_lock = PTHREAD_MUTEX_INITIALIZER;
static char (*s_output_ids)[64];
static int s_output_n;

static int output_id_index_locked(const char *plugin_id) {
    for (int i = 0; i < s_output_n; i++) {
        if (strcmp(s_output_ids[i], plugin_id) == 0) return i;
    }
    return -1;
}

static void output_ids_refresh(const char *plugin_id) {
    int output = installed_output(plugin_id);
    pthread_mutex_lock(&s_output_lock);
    int i = output_id_index_locked(plugin_id);
    if (output && i < 0) {
        char (*grown)[64] = realloc(s_output_ids, (size_t)(s_output_n + 1) * sizeof(*s_output_ids));
        if (grown) {
            s_output_ids = grown;
            snprintf(s_output_ids[s_output_n++], sizeof(*s_output_ids), "%s", plugin_id);
        }
    } else if (!output && i >= 0) {
        if (i != --s_output_n) memcpy(s_output_ids[i], s_output_ids[s_output_n], sizeof(*s_output_ids));
    }
    pthread_mutex_unlock(&s_output_lock);
}

/* The plugin whose decoder holds the Hub's one Classic HID input channel, "" when none does */
static pthread_mutex_t s_classic_lock = PTHREAD_MUTEX_INITIALIZER;

static void classic_owner(char *id, size_t cap) {
    id[0] = '\0';
    if (access(CLASSIC_INPUT_PATH, R_OK) != 0) return;
    size_t len = 0;
    char *text = read_file_text_alloc(CLASSIC_OWNER_PATH, 64, &len);
    if (text && len < cap && is_safe_plugin_id(text)) memcpy(id, text, len + 1);
    free(text);
}

static int classic_owned_by(const char *plugin_id) {
    char owner[64];
    classic_owner(owner, sizeof(owner));
    return !strcmp(owner, plugin_id);
}

int plugin_mgr_is_running(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return 0;
    if (installed_remote(plugin_id)) return classic_owned_by(plugin_id);
    if (installed_output(plugin_id) || installed_app_theme(plugin_id))
        return is_plugin_enabled(plugin_id) && !is_stopped_by_request(plugin_id);
    return running_pid(plugin_id) > 0;
}

int plugin_mgr_output_plugin_state(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return 0;
    pthread_mutex_lock(&s_output_lock);
    int output = output_id_index_locked(plugin_id) >= 0;
    pthread_mutex_unlock(&s_output_lock);
    if (!output) return 0;
    return (is_plugin_enabled(plugin_id) && !is_stopped_by_request(plugin_id)) ? 1 : -1;
}

int plugin_mgr_classic_input(char *id, size_t cap) {
    classic_owner(id, cap);
    return id[0] != '\0';
}

static int is_plugin_enabled(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return 0;
    char dis_path[256];
    snprintf(dis_path, sizeof(dis_path), "%s/%s/disabled", HARMONY_PLUGINS_DIR, plugin_id);
    return (access(dis_path, F_OK) != 0);
}

/* Read manifest launch fields ("entrypoint", optional "on_demand") in one parse. */
static int read_manifest_launch(const char *plug_dir, char *entry_out, size_t entry_sz, int *on_demand_out) {
    if (entry_out && entry_sz) entry_out[0] = '\0';
    if (on_demand_out) *on_demand_out = 0;
    char mpath[300];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", plug_dir);
    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    if (!mtxt) return -1;
    cJSON *root = cJSON_Parse(mtxt);
    free(mtxt);
    if (!root) return -1;
    const cJSON *j_ep = cJSON_GetObjectItemCaseSensitive(root, "entrypoint");
    const cJSON *j_od = cJSON_GetObjectItemCaseSensitive(root, "on_demand");
    int ok = cJSON_IsString(j_ep) && is_safe_rel_path(j_ep->valuestring);
    if (ok && entry_out && entry_sz) snprintf(entry_out, entry_sz, "%s", j_ep->valuestring);
    if (on_demand_out) *on_demand_out = cJSON_IsTrue(j_od) ? 1 : 0;
    cJSON_Delete(root);
    return ok ? 0 : -1;
}

static const char *manifest_platform(const cJSON *m);
static int platform_ok(const char *p);

/* What the cache holds for an installed plugin, from its folder; -1 without a readable manifest */
static int meta_read_disk(const char *id, plugin_meta_t *m) {
    memset(m, 0, sizeof(*m));
    if (!is_safe_plugin_id(id)) return -1;
    cJSON *root = installed_manifest(id);
    if (!root) return -1;
    snprintf(m->id, sizeof(m->id), "%s", id);
    m->enabled = is_plugin_enabled(id);
    const char *ep = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "entrypoint"));
    if (ep && is_safe_rel_path(ep)) {
        char exe[512];
        snprintf(exe, sizeof(exe), "%s/%s/%s", HARMONY_PLUGINS_DIR, id, ep);
        m->on_demand = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "on_demand")) ? 1 : 0;
        m->runnable = platform_ok(manifest_platform(root)) && access(exe, X_OK) == 0;
    }
    cJSON_Delete(root);
    return 0;
}

static int is_plugin_on_demand_disk(const char *plugin_id) {
    plugin_meta_t m;
    return meta_read_disk(plugin_id, &m) == 0 && m.on_demand;
}

/* Reads an installed plugin into the cache, after every change of its folder */
static void meta_load(const char *id) {
    plugin_meta_t m;
    if (meta_read_disk(id, &m) != 0) return;
    pthread_mutex_lock(&s_meta_lock);
    int slot = -1;
    for (int i = 0; i < MAX_PLUGIN_META; i++) {
        if (strcmp(s_meta[i].id, id) == 0) {
            slot = i;
            break;
        }
        if (!s_meta[i].id[0] && slot < 0) slot = i;
    }
    int full = slot < 0 && s_meta_ready;
    if (slot >= 0) s_meta[slot] = m;
    else s_meta_ready = 0; /* what is not in the cache is read from its folder */
    pthread_mutex_unlock(&s_meta_lock);
    if (full) printf("[!] More than %d plugins: the manifests of the others are read at each use\n", MAX_PLUGIN_META);
}

static void meta_remove(const char *id) {
    pthread_mutex_lock(&s_meta_lock);
    for (int i = 0; i < MAX_PLUGIN_META; i++) {
        if (strcmp(s_meta[i].id, id) == 0) {
            memset(&s_meta[i], 0, sizeof(s_meta[i]));
            break;
        }
    }
    pthread_mutex_unlock(&s_meta_lock);
}

static void meta_refresh_all(void) {
    pthread_mutex_lock(&s_meta_lock);
    memset(s_meta, 0, sizeof(s_meta));
    s_meta_ready = 1;
    pthread_mutex_unlock(&s_meta_lock);

    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] != '.') meta_load(de->d_name);
    }
    closedir(d);
}

/* 1 with the plugin's entry in *m; 0 when it is not known */
static int meta_get(const char *id, plugin_meta_t *m) {
    if (!is_safe_plugin_id(id)) return 0;
    int found = 0;
    pthread_mutex_lock(&s_meta_lock);
    int ready = s_meta_ready;
    for (int i = 0; i < MAX_PLUGIN_META && !found; i++) {
        if (strcmp(s_meta[i].id, id) != 0) continue;
        *m = s_meta[i];
        found = 1;
    }
    pthread_mutex_unlock(&s_meta_lock);
    return found || (!ready && meta_read_disk(id, m) == 0);
}

int plugin_mgr_is_on_demand(const char *plugin_id) {
    plugin_meta_t m;
    return meta_get(plugin_id, &m) && m.on_demand;
}

static int meta_is_enabled(const char *plugin_id) {
    plugin_meta_t m;
    return meta_get(plugin_id, &m) && m.enabled;
}

/* On-demand async command dispatcher: one worker thread handles all queued commands
 * without blocking the caller's send lock, serializing invocations per plugin_id so
 * back-to-back commands wait for the previous instance to exit before spawning the next. */
#define OD_QUEUE_LEN 16
#ifndef OD_QUEUE_MAX_AGE_MS /* shorter in host tests */
#define OD_QUEUE_MAX_AGE_MS 10000
#endif
#define OD_START_TIMEOUT_MS 3000

typedef enum { OD_IDLE = 0, OD_STARTING, OD_RUNNING } od_state_t;

typedef struct {
    char id[64];
    char *json;
    uint64_t queued_ms;
    plugin_drop_fn drop; /* told when it never reaches the plugin, NULL: nobody */
    char req_id[32];
    unsigned seq;
    int *done; /* plugin_mgr_send_on_demand_wait(): 1 delivered, -1 dropped (s_od_lock) */
} od_job_t;

static pthread_mutex_t s_od_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_od_cond;
static int s_od_cond_inited = 0;
static int s_od_thread_up = 0;
static int s_od_stop = 0;
static pthread_t s_od_thread;
static od_job_t s_od_queue[OD_QUEUE_LEN];
static int s_od_head = 0, s_od_count = 0;

static uint64_t od_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* Takes the queued jobs of a plugin (NULL: of all) that are min_age_ms old at now_ms into out
 * (OD_QUEUE_LEN), the others keep their order. s_od_lock held; the caller ends them without it. */
static int od_take_locked(const char *plugin_id, uint64_t now_ms, uint64_t min_age_ms, od_job_t *out) {
    int keep = 0, n = 0;
    for (int i = 0; i < s_od_count; i++) {
        od_job_t *job = &s_od_queue[(s_od_head + i) % OD_QUEUE_LEN];
        if ((!plugin_id || strcmp(job->id, plugin_id) == 0) && now_ms >= job->queued_ms + min_age_ms) {
            out[n++] = *job;
        } else {
            if (keep != i) s_od_queue[(s_od_head + keep) % OD_QUEUE_LEN] = *job;
            keep++;
        }
    }
    s_od_count = keep;
    if (keep == 0) s_od_head = 0;
    return n;
}

/* A job is over: reason NULL when the plugin has it, else why it never will. Without s_od_lock:
 * the sender's drop function takes locks of its own. */
static void od_job_end(od_job_t *job, const char *reason) {
    free(job->json);
    job->json = NULL;
    if (reason) {
        printf("[-] On-demand plugin '%s': command dropped: %s\n", job->id, reason);
        if (job->drop) job->drop(job->req_id, job->seq, reason);
    }
    if (job->done) {
        pthread_mutex_lock(&s_od_lock);
        *job->done = reason ? -1 : 1;
        pthread_cond_broadcast(&s_od_cond);
        pthread_mutex_unlock(&s_od_lock);
        job->done = NULL;
    }
}

static void od_purge_id(const char *plugin_id, const char *reason) {
    od_job_t gone[OD_QUEUE_LEN];
    pthread_mutex_lock(&s_od_lock);
    int n = od_take_locked(plugin_id, UINT64_MAX, 0, gone);
    pthread_mutex_unlock(&s_od_lock);
    for (int i = 0; i < n; i++) od_job_end(&gone[i], reason);
}

static int od_try_sendto(const char *plugin_id, const char *json) {
    char sock_path[128];
    snprintf(sock_path, sizeof(sock_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", sock_path);
    ssize_t sent = sendto(s, json, strlen(json), MSG_DONTWAIT, (struct sockaddr *)&sun, sizeof(sun));
    close(s);
    return sent > 0 ? 0 : -1;
}

static void *od_worker_thread(void *arg) {
    (void)arg;
    struct {
        od_job_t job;
        od_state_t state;
        int need_start;
        pid_t pid; /* OD_RUNNING: the instance that got the command */
        uint64_t deadline_ms;
    } slots[MAX_CHILDREN];
    memset(slots, 0, sizeof(slots));

    for (;;) {
        uint64_t now = od_mono_ms();

        /* 1. Advance active per-plugin slots (without s_od_lock). running_pid(), not
         * plugin_mgr_is_running(): that one reads the manifest, and this runs every 20 ms */
        int active = 0;
        for (int i = 0; i < MAX_CHILDREN; i++) {
            const char *id = slots[i].job.id;
            if (slots[i].state == OD_STARTING) {
                const char *why = NULL;
                if (slots[i].need_start) {
                    int rc = meta_is_enabled(id) ? plugin_mgr_start(id) : -1;
                    if (rc == 0) slots[i].need_start = 0;
                    else if (rc != PLUGIN_ERR_BUSY) why = "the plugin could not start";
                }
                if (!why && !slots[i].need_start) {
                    pid_t pid = running_pid(id);
                    if (od_try_sendto(id, slots[i].job.json) == 0) {
                        slots[i].pid = pid;
                        slots[i].state = OD_RUNNING;
                        od_job_end(&slots[i].job, NULL);
                    } else if (pid <= 0) {
                        why = "the plugin exited before it took the command";
                    }
                }
                if (!why && slots[i].state == OD_STARTING && now >= slots[i].deadline_ms)
                    why = "the plugin did not take the command in time";
                if (why) {
                    slots[i].pid = running_pid(id);
                    slots[i].state = slots[i].pid > 0 ? OD_RUNNING : OD_IDLE;
                    od_job_end(&slots[i].job, why);
                }
            }
            /* another pid: that instance is gone, somebody restarted the plugin */
            if (slots[i].state == OD_RUNNING && (slots[i].pid <= 0 || running_pid(id) != slots[i].pid))
                slots[i].state = OD_IDLE;
            if (slots[i].state != OD_IDLE) active++;
        }

        /* 2. Pop up to one ready job from s_od_queue whose plugin_id is currently OD_IDLE */
        od_job_t gone[OD_QUEUE_LEN];
        pthread_mutex_lock(&s_od_lock);
        if (s_od_stop) {
            pthread_mutex_unlock(&s_od_lock);
            break;
        }
        int expired = od_take_locked(NULL, now, OD_QUEUE_MAX_AGE_MS, gone);
        if (expired) {
            pthread_mutex_unlock(&s_od_lock);
            for (int i = 0; i < expired; i++) od_job_end(&gone[i], "the plugin was busy with another command");
            continue;
        }

        int popped = 0;
        for (int i = 0; i < s_od_count; i++) {
            int idx = (s_od_head + i) % OD_QUEUE_LEN;
            int busy_slot = 0, free_slot = -1;
            for (int k = 0; k < MAX_CHILDREN; k++) {
                if (slots[k].state != OD_IDLE && strcmp(slots[k].job.id, s_od_queue[idx].id) == 0) {
                    busy_slot = 1;
                    break;
                }
                if (slots[k].state == OD_IDLE && free_slot < 0) free_slot = k;
            }
            if (busy_slot || free_slot < 0) continue;

            slots[free_slot].job = s_od_queue[idx];
            slots[free_slot].state = OD_STARTING;
            slots[free_slot].need_start = 1;
            slots[free_slot].pid = 0;
            slots[free_slot].deadline_ms = now + OD_START_TIMEOUT_MS;
            /* Remove idx from ring buffer preserving order */
            for (int m = i; m + 1 < s_od_count; m++) {
                s_od_queue[(s_od_head + m) % OD_QUEUE_LEN] = s_od_queue[(s_od_head + m + 1) % OD_QUEUE_LEN];
            }
            s_od_count--;
            if (s_od_count == 0) s_od_head = 0;
            popped = 1;
            break;
        }
        if (popped) {
            pthread_mutex_unlock(&s_od_lock);
            continue;
        }
        if (active > 0 || s_od_count > 0) {
            struct timespec dl = mono_deadline(20);
            pthread_cond_timedwait(&s_od_cond, &s_od_lock, &dl);
        } else {
            pthread_cond_wait(&s_od_cond, &s_od_lock);
        }
        pthread_mutex_unlock(&s_od_lock);
    }

    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (slots[i].state == OD_STARTING) od_job_end(&slots[i].job, "hub shutting down");
    }
    return NULL;
}

/* Queues a job; done: where od_job_end() leaves the outcome, NULL */
static int od_queue(const char *plugin_id, const char *json_payload, plugin_drop_fn drop,
                    const char *req_id, unsigned seq, int *done) {
    plugin_meta_t m;
    if (!json_payload || !json_payload[0] || !meta_get(plugin_id, &m) || !m.enabled) return -1;
    if (!m.runnable) return PLUGIN_ERR_CANNOT_RUN;
    char *copy = strdup(json_payload);
    if (!copy) return -1;

    int rc = -1, full = 0;
    pthread_mutex_lock(&s_od_lock);
    if (!s_od_thread_up && !s_od_stop) {
        if (!s_od_cond_inited) {
            mono_cond_init(&s_od_cond);
            s_od_cond_inited = 1;
        }
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 128 * 1024);
        if (pthread_create(&s_od_thread, &attr, od_worker_thread, NULL) == 0) s_od_thread_up = 1;
        pthread_attr_destroy(&attr);
    }
    if (s_od_thread_up && !s_od_stop) {
        full = s_od_count >= OD_QUEUE_LEN;
        if (full) {
            rc = PLUGIN_ERR_BUSY;
        } else {
            od_job_t *job = &s_od_queue[(s_od_head + s_od_count) % OD_QUEUE_LEN];
            memset(job, 0, sizeof(*job));
            snprintf(job->id, sizeof(job->id), "%s", plugin_id);
            snprintf(job->req_id, sizeof(job->req_id), "%s", req_id ? req_id : "");
            job->json = copy;
            job->queued_ms = od_mono_ms();
            job->drop = drop;
            job->seq = seq;
            job->done = done;
            s_od_count++;
            pthread_cond_broadcast(&s_od_cond);
            rc = 0;
        }
    }
    pthread_mutex_unlock(&s_od_lock);
    if (rc != 0) free(copy);
    if (full) printf("[!] On-demand queue full: '%s' dropped\n", plugin_id);
    return rc;
}

int plugin_mgr_send_on_demand(const char *plugin_id, const char *json_payload, plugin_drop_fn drop,
                              const char *req_id, unsigned seq) {
    return od_queue(plugin_id, json_payload, drop, req_id, seq, NULL);
}

int plugin_mgr_send_on_demand_wait(const char *plugin_id, const char *json_payload) {
    int done = 0;
    int rc = od_queue(plugin_id, json_payload, NULL, NULL, 0, &done);
    if (rc != 0) return rc;
    /* every job ends: delivered, too old, purged or at the shutdown */
    pthread_mutex_lock(&s_od_lock);
    while (!done) pthread_cond_wait(&s_od_cond, &s_od_lock);
    pthread_mutex_unlock(&s_od_lock);
    return done > 0 ? 0 : -1;
}

/* s_od_stop stays set until plugin_mgr_init(): the HTTP server and the activity thread stop after
 * this, and a command of theirs would start a plugin that nobody stops */
static void od_shutdown(void) {
    pthread_t th;
    int join = 0;
    pthread_mutex_lock(&s_od_lock);
    s_od_stop = 1;
    if (s_od_thread_up) {
        th = s_od_thread;
        join = 1;
        pthread_cond_broadcast(&s_od_cond);
    }
    pthread_mutex_unlock(&s_od_lock);

    if (join) pthread_join(th, NULL);
    od_purge_id(NULL, "hub shutting down");

    pthread_mutex_lock(&s_od_lock);
    s_od_thread_up = 0;
    pthread_mutex_unlock(&s_od_lock);
}

static int do_start(const char *plugin_id);
static int do_stop(const char *plugin_id);
static void ipv6_marker_refresh(void);

int plugin_mgr_set_enabled(const char *plugin_id, int enabled) {
    if (!is_safe_plugin_id(plugin_id)) return -1;
    char dis_path[256];
    snprintf(dis_path, sizeof(dis_path), "%s/%s", HARMONY_PLUGINS_DIR, plugin_id);
    if (access(dis_path, F_OK) != 0) return PLUGIN_ERR_NOT_FOUND;
    snprintf(dis_path, sizeof(dis_path), "%s/%s/disabled", HARMONY_PLUGINS_DIR, plugin_id);
    /* busy first: a disable during a restart wrote the marker, answered busy and left the
     * plugin running, then not started after the next boot */
    if (!busy_take(plugin_id)) return PLUGIN_ERR_BUSY;
    int on_demand = is_plugin_on_demand_disk(plugin_id);
    int rc;
    if (enabled) {
        if (unlink(dis_path) != 0 && errno != ENOENT) {
            busy_drop(plugin_id);
            return -1;
        }
        meta_load(plugin_id);
        rc = on_demand ? 0 : do_start(plugin_id);
    } else {
        int fd = open(dis_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            busy_drop(plugin_id);
            return -1;
        }
        close(fd);
        meta_load(plugin_id);
        od_purge_id(plugin_id, "the plugin was disabled");
        rc = do_stop(plugin_id);
        ipv6_marker_refresh();
    }
    busy_drop(plugin_id);
    return rc;
}

/* The platform a manifest's binaries were built for ("platform", ota_source.h); no field means
 * "v4". v4-time64's 64-bit time_t is an ABI break: a plugin of one platform on the other's
 * libc.so.0 reads garbage times and oversized structs, and the SONAMEs match so the loader cannot
 * catch it. The Hub's own platform is HARMONY_OTA_PLATFORM, a constant of this build
 * (PLATFORM_PLUGIN_ABI, platform.h). */
static const char *manifest_platform(const cJSON *m) {
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(m, "platform");
    return (j && cJSON_IsString(j) && j->valuestring[0]) ? j->valuestring : "v4";
}

/* "any": a plugin with no binary of its own (shell only) runs on every platform */
static int platform_ok(const char *p) {
    return strcmp(p, PLATFORM_PLUGIN_ABI) == 0 || strcmp(p, "any") == 0;
}

int plugin_mgr_platform_ok(const cJSON *entry, char *err_msg, size_t err_msg_sz) {
    if (platform_ok(manifest_platform(entry))) return 0;
    if (err_msg) snprintf(err_msg, err_msg_sz, "This plugin is built for platform %.20s but this Hub runs %s",
                          manifest_platform(entry), PLATFORM_PLUGIN_ABI);
    return -1;
}

/* Whether the store lists an entry here: one this box can run, or one built for another platform
 * of the same kind ("v4" and "v4-time64" are Hubs, "linux-arm64" and "linux-x86_64" are Linux
 * boxes; the part before the first '-'), which it lists as not installable. An entry for another
 * kind of box (hdmi-cec, Linux only, on a Hub) is left out (harmony-ng-plugins#80). */
int plugin_mgr_platform_listed(const cJSON *entry) {
    const char *p = manifest_platform(entry);
    if (platform_ok(p)) return 1;
    size_t n = strcspn(p, "-");
    return n == strcspn(PLATFORM_PLUGIN_ABI, "-") && strncmp(p, PLATFORM_PLUGIN_ABI, n) == 0;
}

/* The platform a plugin directory's manifest declares, read from disk; v4 when absent. */
static void plugin_dir_platform(const char *plug_dir, char *out, size_t out_sz) {
    snprintf(out, out_sz, "v4");
    char mpath[300];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", plug_dir);
    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    if (!mtxt) return;
    cJSON *root = cJSON_Parse(mtxt);
    free(mtxt);
    if (!root) return;
    snprintf(out, out_sz, "%s", manifest_platform(root));
    cJSON_Delete(root);
}

/* What a manifest's "needs" may name: parts of the system that stay off until a plugin needs
 * them. Anything else is refused at install (validate_manifest): the plugin would not work. */
static const char *const s_known_needs[] = { "ipv6", NULL };

static int is_known_need(const char *what) {
    for (int i = 0; s_known_needs[i]; i++)
        if (strcmp(s_known_needs[i], what) == 0) return 1;
    return 0;
}

/* The manifest in a plugin directory, NULL when it cannot be read; the caller deletes it */
static cJSON *dir_manifest(const char *plug_dir) {
    char mpath[300];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", plug_dir);
    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    cJSON *root = mtxt ? cJSON_Parse(mtxt) : NULL;
    free(mtxt);
    return root;
}

static const char *const s_event_names[PLUGIN_EV_COUNT] = {
    [PLUGIN_EV_CONFIG_CHANGED] = "config_changed",
    [PLUGIN_EV_ACTIVITY_STATE] = "activity_state",
    [PLUGIN_EV_DEVICE_STATE] = "device_state",
    [PLUGIN_EV_COMMAND_SENT] = "command_sent",
};

const char *plugin_mgr_event_name(plugin_event_t ev) {
    return s_event_names[ev];
}

/* The events a starting plugin asks for: the masks of s_kids, and text for HARMONY_EVENTS (each name once,
 * as the manifest writes it). One this Hub does not know is left out and logged: the plugin was made
 * for a newer one, and sees in HARMONY_EVENTS that it has to go without. */
static void dir_events(const char *plug_dir, const char *plugin_id, unsigned *events, unsigned *all, char *text, size_t text_sz) {
    cJSON *root = dir_manifest(plug_dir);
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "events"), *e = NULL;
    unsigned bare = 0;
    size_t len = 0;
    *events = *all = 0;
    text[0] = '\0';
    if (!cJSON_IsArray(list)) list = NULL;
    cJSON_ArrayForEach(e, list) {
        const char *name = cJSON_GetStringValue(e);
        if (!name) continue;
        const char *colon = strchr(name, ':');
        size_t n = colon ? (size_t)(colon - name) : strlen(name);
        int ev = 0;
        while (ev < PLUGIN_EV_COUNT && (strlen(s_event_names[ev]) != n || strncmp(s_event_names[ev], name, n) != 0)) ev++;
        if (ev == PLUGIN_EV_COUNT || (colon && strcmp(colon, ":all") != 0)) {
            printf("[!] Plugin '%s': this Hub has no event \"%.63s\"\n", plugin_id, name);
            continue;
        }
        unsigned *seen = colon ? all : &bare;
        if (*seen & (1u << ev)) continue;
        *seen |= 1u << ev;
        *events |= 1u << ev;
        len += (size_t)snprintf(text + len, text_sz - len, "%s%s", len ? "," : "", name);
    }
    cJSON_Delete(root);
}

/* Whether the manifest in a plugin directory "needs" `what` */
static int dir_needs(const char *plug_dir, const char *what) {
    cJSON *root = dir_manifest(plug_dir);
    if (!root) return 0;
    int found = 0;
    const cJSON *needs = cJSON_GetObjectItemCaseSensitive(root, "needs"), *n = NULL;
    if (cJSON_IsArray(needs)) {
        cJSON_ArrayForEach(n, needs) {
            if (cJSON_IsString(n) && strcmp(n->valuestring, what) == 0) found = 1;
        }
    }
    cJSON_Delete(root);
    return found;
}

/* The text plugin_mgr writes in HARMONY_IPV6_MARKER. A marker with other text (or none: written by
 * hand) is someone else's, and stays when the last plugin that needed IPv6 goes. */
#define IPV6_MARKER_TEXT "a plugin needs IPv6 (plugin_mgr)\n"
#define IPV6_MARKER_TMP  HARMONY_IPV6_MARKER ".tmp"

/* One marker decision at a time: a disable (no install lock) scanned the plugins and removed the
 * marker while a start of a plugin that needs IPv6 saw it still there and wrote none, so IPv6 was
 * gone after the next boot. ipv6_enable and ipv6_marker_refresh hold this over the check, the scan
 * and the write or unlink. Taken last: nothing else is locked while it is held. */
static pthread_mutex_t s_ipv6_lock = PTHREAD_MUTEX_INITIALIZER;

/* Whether this Hub can load IPv6 (HARMONY_IPV6_PROC, HARMONY_MODULES_DEP in plugin_mgr.h): stock
 * and older firmware has no ipv6.ko, and a plugin that needs it would start without it */
static int ipv6_available(void) {
    if (access(HARMONY_IPV6_PROC, F_OK) == 0) return 1;  /* built in, or loaded already */
    if (access(HARMONY_MODPROBE, X_OK) != 0) return 0;
    char dep[160];
#ifdef HARMONY_MODULES_DEP
    snprintf(dep, sizeof(dep), "%s", HARMONY_MODULES_DEP);
#else
    struct utsname u;
    if (uname(&u) != 0) return 0;
    snprintf(dep, sizeof(dep), "/lib/modules/%s/modules.dep", u.release);
#endif
    FILE *f = fopen(dep, "r");
    if (!f) return 0;
    char line[512];
    int found = 0;
    /* "kernel/net/ipv6/ipv6.ko: kernel/lib/crypto/libsha1.ko": the file before the colon */
    while (!found && fgets(line, sizeof(line), f)) {
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        const char *base = strrchr(line, '/');
        found = strcmp(base ? base + 1 : line, "ipv6.ko") == 0;
    }
    fclose(f);
    return found;
}

/* The marker, complete or not at all: written to a temporary file and renamed over. A cut write
 * (power, a full data partition) left an empty marker, which counts as written by hand and so was
 * never removed. Caller holds s_ipv6_lock. */
static int ipv6_marker_write(void) {
    int fd = open(IPV6_MARKER_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(IPV6_MARKER_TEXT);
    int ok = write(fd, IPV6_MARKER_TEXT, len) == (ssize_t)len && fsync(fd) == 0;
    if (close(fd) != 0) ok = 0;
    if (!ok || rename(IPV6_MARKER_TMP, HARMONY_IPV6_MARKER) != 0) {
        unlink(IPV6_MARKER_TMP);
        return -1;
    }
    return 0;
}

/* A plugin that needs IPv6 starts: the marker, so that modprobe.sh loads the module at every boot
 * (at the first socket(AF_INET6): wpa_supplicant's at the Wi-Fi connect), and the module now. SLAAC
 * then configures itself at the next router advertisement. A Hub Pro 2400 that loaded it disabled
 * for its bridge (modprobe.sh) gets IPv6 at the next boot. */
static void ipv6_enable(const char *plugin_id) {
    pthread_mutex_lock(&s_ipv6_lock);
    if (access(HARMONY_IPV6_MARKER, F_OK) != 0) {
        if (ipv6_marker_write() == 0)
            printf("[i] IPv6 on: plugin %s needs it\n", plugin_id);
        else
            printf("[!] IPv6 marker not written for plugin %s (data partition full?): IPv6 will not load after a reboot\n",
                   plugin_id);
    }
    pthread_mutex_unlock(&s_ipv6_lock);
    int rc = system(HARMONY_MODPROBE " -q ipv6");
    if (rc != 0) printf("[!] IPv6 did not load for plugin %s (modprobe: %d)\n", plugin_id, rc);
    fflush(stdout);
}

/* After a plugin is disabled, uninstalled or updated: the marker plugin_mgr wrote goes once no
 * enabled plugin needs IPv6. The module stays loaded until the next boot (it cannot be removed). */
static void ipv6_marker_refresh(void) {
    pthread_mutex_lock(&s_ipv6_lock);
    size_t len = 0;
    char *txt = read_file_text_alloc(HARMONY_IPV6_MARKER, 256, &len);
    int ours = txt && strcmp(txt, IPV6_MARKER_TEXT) == 0;
    free(txt);
    DIR *d = ours ? opendir(HARMONY_PLUGINS_DIR) : NULL;
    if (d) {
        int needed = 0;
        struct dirent *e;
        while (!needed && (e = readdir(d)) != NULL) {
            if (!is_safe_plugin_id(e->d_name) || !is_plugin_enabled(e->d_name)) continue;
            char dir[300];
            snprintf(dir, sizeof(dir), "%s/%s", HARMONY_PLUGINS_DIR, e->d_name);
            needed = dir_needs(dir, "ipv6");
        }
        closedir(d);
        if (!needed) {
            unlink(HARMONY_IPV6_MARKER);
            printf("[i] IPv6 off from the next boot: no plugin needs it\n");
            fflush(stdout);
        }
    }
    pthread_mutex_unlock(&s_ipv6_lock);
}

/* A daemon can start with some standard descriptors closed. Keep the write
 * end out of the range the child redirects before exec. */
static int launch_pipe(int ack[2]) {
    if (pipe2(ack, O_CLOEXEC)) return -1;
    if (ack[1] > STDERR_FILENO) return 0;
    int fd = fcntl(ack[1], F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    close(ack[1]);
    if (fd < 0) { close(ack[0]); return -1; }
    ack[1] = fd;
    return 0;
}

/* A successful fork alone does not mean the program was executable. A child
 * reports a setup/exec error on this close-on-exec pipe. This acknowledges
 * launch only, not a plugin's later service health or pairing status. */
static void launch_failed(int fd) {
    char failed = 1;
    ssize_t n;
    do { n = write(fd, &failed, 1); } while (n < 0 && errno == EINTR);
    _exit(127);
}

static int launch_confirmed(pid_t pid, int fd) {
    struct pollfd p = { .fd = fd, .events = POLLIN };
    int rc;
    do { rc = poll(&p, 1, 5000); } while (rc < 0 && errno == EINTR);
    if (rc > 0 && (p.revents & (POLLHUP | POLLIN))) {
        char failed;
        ssize_t n;
        do { n = read(fd, &failed, 1); } while (n < 0 && errno == EINTR);
        if (!n) return 1;
    }
    /* Still our unreaped child, never a pid from a file or another plugin. */
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return 0;
}

/* The profile is the plugin. Never fork, even for a damaged on-disk manifest. One remote
 * plugin holds the BD channel at a time. Another valid one is queued, not failed: its start
 * succeeds without the channel (an install or update keeps it), it reports running false, and
 * the watchdog gives it the channel once the holder stops. */
static int start_classic_input(const char *plugin_id) {
    if (!is_plugin_enabled(plugin_id)) return -1;
    cJSON *m = installed_manifest(plugin_id);
    remote_input_t profile;
    int ok = m && plugin_mgr_platform_ok(m, NULL, 0) == 0 &&
             plugin_mgr_version_ok(m, NULL, 0) == 0 && remote_input_parse(m, &profile);
    cJSON_Delete(m);
    if (!ok) return -1;
    pthread_mutex_lock(&s_classic_lock);
    char owner[64];
    classic_owner(owner, sizeof(owner));
    char marker[256];
    stopped_marker_path(plugin_id, marker, sizeof(marker));
    if (owner[0] && strcmp(owner, plugin_id)) {
        pthread_mutex_unlock(&s_classic_lock);
        unlink(marker);
        printf("[*] Remote plugin '%s' waits: '%s' uses the Classic HID input channel\n",
               plugin_id, owner);
        return 0;
    }
    int rc = atomic_file_write(CLASSIC_INPUT_PATH, &profile, sizeof(profile)) == 0 &&
             atomic_file_write(CLASSIC_OWNER_PATH, plugin_id, strlen(plugin_id)) == 0 ? 0 : -1;
    if (rc) unlink(CLASSIC_INPUT_PATH);
    pthread_mutex_unlock(&s_classic_lock);
    if (rc) return -1;
    unlink(marker);
    return 0;
}

static int stop_classic_input(const char *plugin_id) {
    int rc = 0;
    pthread_mutex_lock(&s_classic_lock);
    if (classic_owned_by(plugin_id)) {
        rc = unlink(CLASSIC_INPUT_PATH) == 0 || errno == ENOENT ? 0 : -1;
        unlink(CLASSIC_OWNER_PATH);
    }
    pthread_mutex_unlock(&s_classic_lock);
    return rc;
}

/* Start and stop with the plugin's busy flag held by the caller */
static int do_start(const char *plugin_id) {
    char plug_dir[256];
    snprintf(plug_dir, sizeof(plug_dir), "%s/%s", HARMONY_PLUGINS_DIR, plugin_id);
    if (access(plug_dir, F_OK) != 0) return PLUGIN_ERR_NOT_FOUND;
    if (plugin_mgr_id_reserved(plugin_id)) {
        /* installed by an older firmware: not started, logged once (13.4) */
        static int logged;
        if (!logged) {
            logged = 1;
            printf("[!] Plugin '%s' is not started: the id is reserved for the Hub; uninstall it\n",
                   plugin_id);
        }
        return -1;
    }
    if (installed_remote(plugin_id)) {
        mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
        return start_classic_input(plugin_id);
    }
    if (installed_output(plugin_id) || installed_app_theme(plugin_id)) {
        if (!is_plugin_enabled(plugin_id)) return -1;
        char marker[256];
        stopped_marker_path(plugin_id, marker, sizeof(marker));
        unlink(marker);
        return 0;
    }
    if (running_pid(plugin_id) > 0) return 0;
    /* what an earlier instance left: else each restart of a plugin that forks added a copy */
    sweep_leftovers(plugin_id, 0);

    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    char marker[128];
    stopped_marker_path(plugin_id, marker, sizeof(marker));
    unlink(marker);

    /* State that survives an update: the plugin directory is replaced on every install */
    char data_dir[256];
    snprintf(data_dir, sizeof(data_dir), "%s/%s", HARMONY_PLUGINS_DATA_DIR, plugin_id);
    mkdir(HARMONY_PLUGIN_ROOT, 0755);
    mkdir(HARMONY_PLUGINS_DATA_DIR, 0755);
    mkdir(data_dir, 0700);

    char entry[208];
    int on_demand = 0;
    if (read_manifest_launch(plug_dir, entry, sizeof(entry), &on_demand) != 0) return -1;

    /* Never run a plugin built for another platform than the Hub's: an OTA that switched the
     * platform leaves the plugins installed before it, and starting one crashes or corrupts it
     * (see manifest_platform). Install refuses a mismatch too (validate_manifest). */
    char p_pf[32];
    plugin_dir_platform(plug_dir, p_pf, sizeof(p_pf));
    if (!platform_ok(p_pf)) {
        printf("[!] plugin %s not started: built for platform %s, this Hub runs %s (update the plugin)\n",
               plugin_id, p_pf, PLATFORM_PLUGIN_ABI);
        fflush(stdout);
        return -1;
    }
    /* before the fork: the plugin finds IPv6 there when it starts */
    if (dir_needs(plug_dir, "ipv6")) ipv6_enable(plugin_id);

    /* Everything the child needs is built here: between fork() and exec() of a threaded
     * process only async-signal-safe calls are allowed (no malloc, no printf, no setenv) */
    char exe[512], log_path[160], sock_path[128];
    snprintf(exe, sizeof(exe), "%s/%s", plug_dir, entry);
    snprintf(log_path, sizeof(log_path), "%s/%s.log", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    snprintf(sock_path, sizeof(sock_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    if (access(exe, X_OK) != 0) return -1;

    char e_id[96], e_sock[160], e_hub_sock[160], e_data[288];
    snprintf(e_id, sizeof(e_id), "HARMONY_PLUGIN_ID=%s", plugin_id);
    snprintf(e_sock, sizeof(e_sock), "HARMONY_SOCKET=%s", sock_path);
    snprintf(e_hub_sock, sizeof(e_hub_sock), "HARMONY_HUB_SOCKET=%s/hub.sock", HARMONY_PLUGINS_RUN_DIR);
    snprintf(e_data, sizeof(e_data), "HARMONY_PLUGIN_DATA=%s", data_dir);
    unsigned events, all;
    char ev_names[192], e_events[sizeof(ev_names) + 16]; /* 8 names of at most 18 characters */
    dir_events(plug_dir, plugin_id, &events, &all, ev_names, sizeof(ev_names));
    snprintf(e_events, sizeof(e_events), "HARMONY_EVENTS=%s", ev_names);
    snapshot_env();
    if (!s_env_path || !s_env_ldpath) return -1;
    size_t n_env = 0;
    while (s_base_env && s_base_env[n_env]) n_env++;
    char **envp = calloc(n_env + 9, sizeof(char *));
    if (!envp) return -1;
    size_t k = 0;
    for (size_t i = 0; i < n_env; i++) envp[k++] = s_base_env[i];
    envp[k++] = s_env_path;
    envp[k++] = s_env_ldpath;
    envp[k++] = e_id;
    envp[k++] = e_sock;
    envp[k++] = e_hub_sock;
    envp[k++] = e_data;
    if (on_demand) envp[k++] = (char *)"HARMONY_ON_DEMAND=1";
    if (events) envp[k++] = e_events;
    envp[k] = NULL;
    char *argv[] = { exe, sock_path, NULL };
    /* hub_daemon ignores SIGPIPE: a plugin inherited that, and a shell plugin whose pipe
     * reader had exited looped on EPIPE */
    struct sigaction sa_dfl;
    memset(&sa_dfl, 0, sizeof(sa_dfl));
    sa_dfl.sa_handler = SIG_DFL;
    sigset_t no_mask;
    sigemptyset(&no_mask);

    int rc = 0;
    pthread_mutex_lock(&s_kids_lock);
    int slot = kid_find_locked(plugin_id);
    if (slot >= 0 && kid_alive_locked(slot)) {
        pthread_mutex_unlock(&s_kids_lock);
        free(envp);
        return 0; /* already running */
    }
    for (slot = 0; slot < MAX_CHILDREN && s_kids[slot].pid > 0; slot++) {}
    int ack[2];
    if (slot >= MAX_CHILDREN || launch_pipe(ack)) {
        rc = -1;
    } else {
        unlink(sock_path);
        pid_t pid = fork();
        if (pid == 0) {
            close(ack[0]);
            /* own session and process group: a stop signals the plugin and its helpers */
            setsid();
            for (int s = 1; s < 32; s++) sigaction(s, &sa_dfl, NULL);
            sigprocmask(SIG_SETMASK, &no_mask, NULL);
            if (chdir(plug_dir) != 0) launch_failed(ack[1]);
            int nul = open("/dev/null", O_RDONLY);
            /* O_APPEND: the watchdog empties a log that grows too large (/tmp is RAM) */
            int lg = open(log_path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
            if (nul >= 0) dup2(nul, 0);
            if (lg >= 0) { dup2(lg, 1); dup2(lg, 2); }
            /* hub_daemon's sockets and files stay with hub_daemon */
            for (int fd = 3; fd < 1024; fd++) if (fd != ack[1]) close(fd);
            execve(exe, argv, envp);
            launch_failed(ack[1]);
        }
        close(ack[1]);
        int launched = pid > 0 && launch_confirmed(pid, ack[0]);
        close(ack[0]);
        if (!launched) {
            rc = -1;
        } else {
            snprintf(s_kids[slot].id, sizeof(s_kids[slot].id), "%s", plugin_id);
            s_kids[slot].pid = pid;
            s_kids[slot].started = time(NULL);
            s_kids[slot].started_mono = mono_s();
            s_kids[slot].on_demand = on_demand;
            s_kids[slot].events = events;
            s_kids[slot].all = all;
            events_wanted_locked();
        }
    }
    pthread_mutex_unlock(&s_kids_lock);
    free(envp);
    return rc;
}

/* SIGTERM to each plugin's process group, up to 1 s for the leaders to exit, then SIGKILL to
 * the leaders that did not. Only the leaders: a helper of the group keeps its SIGTERM and
 * finishes its EXIT trap (ps5-wake restores the Bluetooth address, about 5 s); the caller
 * hands what is left of the group to the leftover table (SIGKILL after the grace). All at
 * once: one by one, each plugin that ignores SIGTERM cost 1 s of init.sh's 2 s. */
static void stop_pids(pid_t *pids, int n) {
    int status;
    for (int i = 0; i < n; i++) {
        kill(-pids[i], SIGTERM);
        kill(pids[i], SIGTERM);
    }
    for (int round = 0; round < 2; round++) {
        for (int t = 0; t < 20; t++) {
            int left = 0;
            for (int i = 0; i < n; i++) {
                if (pids[i] > 0 && waitpid(pids[i], &status, WNOHANG) != 0) pids[i] = 0;
                if (pids[i] > 0) left++;
            }
            if (!left) return;
            usleep(50000);
        }
        for (int i = 0; round == 0 && i < n; i++) {
            if (pids[i] > 0) kill(pids[i], SIGKILL);
        }
    }
}

static void write_stopped_marker(const char *plugin_id) {
    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    char marker[128];
    stopped_marker_path(plugin_id, marker, sizeof(marker));
    int mfd = open(marker, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (mfd >= 0) close(mfd);
}

/* Frees the plugin's slot and returns its pid (0 when none) */
static pid_t take_kid(const char *plugin_id) {
    pid_t pid = 0;
    pthread_mutex_lock(&s_kids_lock);
    int i = kid_find_locked(plugin_id);
    if (i >= 0) {
        pid = s_kids[i].pid;
        s_kids[i].pid = 0;
        s_kids[i].id[0] = '\0';
        events_wanted_locked();
    }
    pthread_mutex_unlock(&s_kids_lock);
    return pid;
}

static int do_stop(const char *plugin_id) {
    char plug_dir[256];
    snprintf(plug_dir, sizeof(plug_dir), "%s/%s", HARMONY_PLUGINS_DIR, plugin_id);
    pid_t pid = take_kid(plugin_id);
    /* not installed: nothing to stop, and no marker left in /tmp for any id a client names */
    if (pid <= 0 && access(plug_dir, F_OK) != 0) return PLUGIN_ERR_NOT_FOUND;
    write_stopped_marker(plugin_id);
    if (installed_remote(plugin_id)) return stop_classic_input(plugin_id);
    if (installed_output(plugin_id) || installed_app_theme(plugin_id)) return 0;

    char sock_path[128];
    snprintf(sock_path, sizeof(sock_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    unlink(sock_path);
    pid_t group = pid; /* the plugin's process group (setsid) */
    if (pid > 1) stop_pids(&pid, 1);
    /* with no slot too: helpers of a crashed leader, a copy that daemonized. The helpers of
     * this group got their SIGTERM above and finish their EXIT trap. */
    sweep_leftovers(plugin_id, group);
    unlink(sock_path);
    return 0;
}

int plugin_mgr_start(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return -1;
    if (!busy_take(plugin_id)) return PLUGIN_ERR_BUSY;
    int rc = do_start(plugin_id);
    busy_drop(plugin_id);
    return rc;
}

int plugin_mgr_stop(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return -1;
    if (!busy_take(plugin_id)) return PLUGIN_ERR_BUSY;
    int rc = do_stop(plugin_id);
    busy_drop(plugin_id);
    return rc;
}

int plugin_mgr_restart(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return -1;
    if (!busy_take(plugin_id)) return PLUGIN_ERR_BUSY;
    int rc = do_stop(plugin_id);
    if (rc == 0) rc = do_start(plugin_id);
    busy_drop(plugin_id);
    return rc;
}

static void delete_dir_recursive(const char *dir_path) {
    if (!dir_path || !dir_path[0]) return;
    struct stat root;
    if (lstat(dir_path, &root)) return;
    if (!S_ISDIR(root.st_mode)) { unlink(dir_path); return; }
    DIR *d = opendir(dir_path);
    if (!d) {
        unlink(dir_path);
        rmdir(dir_path);
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char subpath[512];
        int n = snprintf(subpath, sizeof(subpath), "%s/%s", dir_path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(subpath)) continue;
        struct stat st;
        if (lstat(subpath, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                delete_dir_recursive(subpath);
            } else {
                unlink(subpath);
            }
        }
    }
    closedir(d);
    rmdir(dir_path);
}

/* Space kept free on /data for the configuration: an install that leaves less is refused */
#ifndef PLUGIN_FLASH_RESERVE
#define PLUGIN_FLASH_RESERVE (256ULL * 1024)
#endif

/* a host test points these at /proc (0 blocks, like ramfs) and a meminfo file of its own */
#ifndef PLUGIN_TMP_STATFS_PATH
#define PLUGIN_TMP_STATFS_PATH "/tmp"
#endif
#ifndef PLUGIN_MEMINFO_PATH
#define PLUGIN_MEMINFO_PATH "/proc/meminfo"
#endif

/* Free RAM for an unpack in /tmp. The Hub's /tmp is ramfs, which reports 0 blocks in total
 * (and 0 free): statvfs refused every install there. Without a size, MemFree plus half of
 * Cached from /proc/meminfo. */
static uint64_t tmp_free_bytes(void) {
    struct statvfs vfs;
    if (statvfs(PLUGIN_TMP_STATFS_PATH, &vfs) == 0 && vfs.f_blocks > 0) return (uint64_t)vfs.f_bavail * vfs.f_frsize;
    FILE *f = fopen(PLUGIN_MEMINFO_PATH, "r");
    if (!f) return 0;
    unsigned long long mem_free = 0, cached = 0, v;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemFree: %llu", &v) == 1) mem_free = v;
        else if (sscanf(line, "Cached: %llu", &v) == 1) cached = v;
    }
    fclose(f);
    return (mem_free + cached / 2) * 1024ULL;
}

/* One install, pull or uninstall at a time: two at once ran the copy and the removal on the
 * same directory */
static pthread_mutex_t s_install_lock = PTHREAD_MUTEX_INITIALIZER;

int plugin_mgr_uninstall(const char *plugin_id) {
    if (!is_safe_plugin_id(plugin_id)) return -1;
    char plug_dir[256];
    snprintf(plug_dir, sizeof(plug_dir), "%s/%s", HARMONY_PLUGINS_DIR, plugin_id);
    struct stat st;
    if (stat(plug_dir, &st) != 0 || !S_ISDIR(st.st_mode)) return PLUGIN_ERR_NOT_FOUND;
    if (pthread_mutex_trylock(&s_install_lock) != 0) return PLUGIN_ERR_BUSY;
    /* no start of this plugin (watchdog, restart) while its folder goes */
    if (!busy_take(plugin_id)) {
        pthread_mutex_unlock(&s_install_lock);
        return PLUGIN_ERR_BUSY;
    }

    od_purge_id(plugin_id, "the plugin was uninstalled");
    if (do_stop(plugin_id) != 0) {
        busy_drop(plugin_id);
        pthread_mutex_unlock(&s_install_lock);
        return -1;
    }
    {
        char leftover[300];
        snprintf(leftover, sizeof(leftover), "%s/.%s.new", HARMONY_PLUGINS_DIR, plugin_id);
        delete_dir_recursive(leftover);
        snprintf(leftover, sizeof(leftover), "%s/.%s.old", HARMONY_PLUGINS_DIR, plugin_id);
        delete_dir_recursive(leftover);
    }
    delete_dir_recursive(plug_dir);
    meta_remove(plugin_id);
    output_ids_refresh(plugin_id);
    busy_drop(plugin_id);
    ipv6_marker_refresh();

    /* Its state (pairing keys) and its log go too */
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", HARMONY_PLUGINS_DATA_DIR, plugin_id);
    delete_dir_recursive(path);
    snprintf(path, sizeof(path), "%s/%s.log", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    unlink(path);
    snprintf(path, sizeof(path), "%s/%s.status", HARMONY_PLUGINS_RUN_DIR, plugin_id);
    unlink(path);
    stopped_marker_path(plugin_id, path, sizeof(path));
    unlink(path);
    pthread_mutex_unlock(&s_install_lock);
    return 0;
}

/* Writes where a plugin came from, for a later pull:
 * {"url": ..., "dev": true|false, "repository": <repository.json URL of its catalog entry>} */
static int write_source(const char *dir, const char *url, const char *repo, int dev) {
    if (!url || !url[0]) return 0;
    cJSON *o = cJSON_CreateObject();
    if (!o || !cJSON_AddStringToObject(o, "url", url) || !cJSON_AddBoolToObject(o, "dev", dev) ||
        (repo && repo[0] && !cJSON_AddStringToObject(o, "repository", repo))) {
        cJSON_Delete(o);
        return -1;
    }
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!txt) return -1;
    char path[300];
    snprintf(path, sizeof(path), "%s/.source.json", dir);
    int rc = atomic_file_write(path, txt, strlen(txt));
    free(txt);
    return rc;
}

static int plugin_space(uint64_t need, char *err, size_t cap) {
    uint64_t avail = free_bytes_at(HARMONY_PLUGINS_DIR);
    if (avail >= PLUGIN_FLASH_RESERVE && need <= avail - PLUGIN_FLASH_RESERVE) return 0;
    if (err) snprintf(err, cap, "Not enough flash space: %llu KB to write, %llu KB free "
                      "(%llu KB kept for configuration). No plugin data was removed.",
                      (unsigned long long)(need / 1024 + (need % 1024 != 0)),
                      (unsigned long long)(avail / 1024),
                      (unsigned long long)(PLUGIN_FLASH_RESERVE / 1024));
    return -1;
}

static void recover_replaced_dir(const char *id);
#define START_FAILED_MARK ".start-failed"

/* The install lock serializes package changes; the per-plugin lock also keeps
 * start/stop/disable and the watchdog out of this one replacement. */
static int replace_plugin_dir(const char *plug_id, const char *src_dir, const char *source_url,
                              const char *source_repo, int dev, char *err_msg, size_t err_msg_sz) {
    char dest_dir[256], new_dir[256], old_dir[256];
    snprintf(dest_dir, sizeof(dest_dir), "%s/%s", HARMONY_PLUGINS_DIR, plug_id);
    snprintf(new_dir, sizeof(new_dir), "%s/.%s.new", HARMONY_PLUGINS_DIR, plug_id);
    snprintf(old_dir, sizeof(old_dir), "%s/.%s.old", HARMONY_PLUGINS_DIR, plug_id);
    mkdir(HARMONY_PLUGIN_ROOT, 0755);
    mkdir(HARMONY_PLUGINS_DIR, 0755);
    /* The install and per-plugin locks protect recovery renames as well as replacement. */
    if (!busy_take(plug_id)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "The plugin is being started or stopped; try again");
        return PLUGIN_ERR_BUSY;
    }
    recover_replaced_dir(plug_id);
    struct stat st;
    int had_old = lstat(dest_dir, &st) == 0;
    if ((had_old ? !S_ISDIR(st.st_mode) : errno != ENOENT) ||
        !lstat(old_dir, &st) || errno != ENOENT || !lstat(new_dir, &st) || errno != ENOENT) {
        busy_drop(plug_id);
        if (err_msg) snprintf(err_msg, err_msg_sz, "A previous plugin update could not be recovered; check the plugin folder and try again");
        return -1;
    }
    int rc = -1;
    int was_disabled = had_old && !is_plugin_enabled(plug_id);
    int start = !was_disabled && !(had_old && is_stopped_by_request(plug_id));
    int on_demand = 0;
    struct plugin_stage stage;
    if (plugin_space(0, err_msg, err_msg_sz)) goto done;
    if (stage_plan(&stage, src_dir, new_dir, had_old ? dest_dir : NULL) ||
        write_source(new_dir, source_url, source_repo, dev)) goto write_failed;
    if (was_disabled) {
        char path[300];
        snprintf(path, sizeof(path), "%s/disabled", new_dir);
        if (atomic_file_write(path, "", 0)) goto write_failed;
    }
    if (plugin_space(stage.copy_bytes, NULL, 0)) {
        if (!had_old || !stage_window_available(HARMONY_PLUGINS_DIR) ||
            plugin_space(STAGE_WINDOW, NULL, 0)) {
            plugin_space(stage.copy_bytes, err_msg, err_msg_sz);
            goto done;
        }
        stage.protected_bytes = PLUGIN_FLASH_RESERVE;
    }
    if (stage_tree(&stage, STAGE_COPY, 0, 0)) {
        if (!stage.shortfall) goto write_failed;
        if (err_msg) snprintf(err_msg, err_msg_sz, "Not enough flash space after checking the update in batches. The installed version is unchanged.");
        goto done;
    }
    if (plugin_space(0, err_msg, err_msg_sz)) goto done;
    atomic_file_sync_dir(new_dir);

    if (had_old && do_stop(plug_id) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Could not stop the installed plugin");
        goto done;
    }
    if (stage.links && stage_tree(&stage, STAGE_CHECK, 0, 0)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Plugin files changed during update; try again");
        goto restart_old;
    }
    if (had_old && rename(dest_dir, old_dir)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Failed to replace the installed version");
        goto restart_old;
    }
    if (rename(new_dir, dest_dir)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Failed to put the new version in place");
        goto restore_old;
    }
    atomic_file_sync_dir(dest_dir);
    on_demand = is_plugin_on_demand_disk(plug_id);
    if (start && !on_demand && do_start(plug_id) != 0) {
        /* A first install stays installed and not running; the watchdog tries again, as before.
         * An update goes back to the installed version; the mark tells recovery which tree did
         * not start. */
        if (!had_old) {
            printf("[!] Plugin '%s' was installed but could not start\n", plug_id);
        } else {
            char mark[300];
            if (err_msg) snprintf(err_msg, err_msg_sz, "The new version could not start; the installed version was put back");
            snprintf(mark, sizeof(mark), "%s/" START_FAILED_MARK, dest_dir);
            if (atomic_file_write(mark, "", 0)) {
                printf("[!] Plugin '%s': could not write %s; rolling back anyway\n", plug_id, START_FAILED_MARK);
            }
            if (rename(dest_dir, new_dir)) goto recovery;
            goto restore_old;
        }
    }
    if (had_old) delete_dir_recursive(old_dir);
    meta_load(plug_id);
    rc = 0;
    goto done;

restore_old:
    if (had_old && rename(old_dir, dest_dir)) goto recovery;
restart_old:
    if (had_old) {
        meta_load(plug_id);
        if (start && !is_plugin_on_demand_disk(plug_id) && do_start(plug_id) != 0 && err_msg)
            snprintf(err_msg, err_msg_sz, "Update failed and the previous plugin could not start");
    }
    goto done;
recovery:
    if (err_msg) snprintf(err_msg, err_msg_sz, "Plugin switch failed; previous files kept for recovery");
    goto done;
write_failed:
    if (err_msg) snprintf(err_msg, err_msg_sz, "Failed to stage the plugin files; the installed version is unchanged");
done:
    if (rc != 0) delete_dir_recursive(new_dir);
    output_ids_refresh(plug_id);
    busy_drop(plug_id);
    ipv6_marker_refresh();
    return rc;
}

/* A power cut inside replace_plugin_dir() leaves .<id>.new and .<id>.old, and between the two
 * renames no <id>. .<id>.new is complete only then (.<id>.old exists): it is written in full
 * before the first rename. Without .<id>.old it is a first install cut during its copy
 * (half the files, maybe a cut script) and goes. Puts a version back in place, then removes
 * what is left. */
static int start_failed(const char *dir) {
    char mark[300];
    snprintf(mark, sizeof(mark), "%s/" START_FAILED_MARK, dir);
    return access(mark, F_OK) == 0;
}

static void recover_replaced_dir(const char *id) {
    char dest[256], nw[256], old[256];
    snprintf(dest, sizeof(dest), "%s/%s", HARMONY_PLUGINS_DIR, id);
    snprintf(nw, sizeof(nw), "%s/.%s.new", HARMONY_PLUGINS_DIR, id);
    snprintf(old, sizeof(old), "%s/.%s.old", HARMONY_PLUGINS_DIR, id);
    struct stat st;
    if (lstat(dest, &st) != 0) {
        if (errno != ENOENT) return;
        if (!lstat(old, &st)) {
            if (!S_ISDIR(st.st_mode)) {
                unlink(old);
                delete_dir_recursive(nw);
                return;
            }
            /* a marked .new is a version that did not start: the installed one goes back */
            int ready = !lstat(nw, &st) && S_ISDIR(st.st_mode) && !start_failed(nw);
            if ((!ready || rename(nw, dest)) && rename(old, dest)) return;
            atomic_file_sync_dir(dest);
            printf("[*] Plugin '%s' put back in place after an interrupted install\n", id);
        } else {
            if (errno == ENOENT) delete_dir_recursive(nw);
            return;
        }
    } else if (!S_ISDIR(st.st_mode)) {
        return;
    } else if (start_failed(dest) && !lstat(old, &st) && S_ISDIR(st.st_mode)) {
        /* cut after the mark, before the version that did not start left <id> */
        delete_dir_recursive(nw);
        if (rename(dest, nw) || rename(old, dest)) return;
        atomic_file_sync_dir(dest);
        printf("[*] Plugin '%s': the installed version put back after a failed update\n", id);
    }
    delete_dir_recursive(nw);
    delete_dir_recursive(old);
}

static void recover_replaced_dirs(void) {
    char names[32][80];
    int n = 0;
    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 32) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] != '.' || l < 6 || l >= sizeof(names[0])) continue;
        if (strcmp(de->d_name + l - 4, ".new") != 0 && strcmp(de->d_name + l - 4, ".old") != 0) continue;
        snprintf(names[n++], sizeof(names[0]), "%s", de->d_name);
    }
    closedir(d);
    for (int i = 0; i < n; i++) {
        char id[80];
        snprintf(id, sizeof(id), "%.*s", (int)strlen(names[i]) - 5, names[i] + 1);
        if (is_safe_plugin_id(id)) recover_replaced_dir(id);
    }
}

int plugin_mgr_init(void) {
    mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
    mkdir(HARMONY_PLUGIN_ROOT, 0755);
    mkdir(HARMONY_PLUGINS_DIR, 0755);
    snapshot_env();
    pthread_mutex_lock(&s_od_lock);
    s_od_stop = 0;
    pthread_mutex_unlock(&s_od_lock);
    /* the plugins of a hub_daemon that was killed (kill -9, crash) are no child of this one:
     * SIGTERM now, SIGKILL from plugin_mgr_tick() after the grace. No wait: this runs after
     * the sockets listen, and a helper's EXIT trap held the first answer up to 8 s. The new
     * copies start meanwhile, as at a watchdog restart. */
    sweep_leftovers(NULL, 0);
    recover_replaced_dirs();
    meta_refresh_all();
    unlink(CLASSIC_INPUT_PATH);
    unlink(CLASSIC_OWNER_PATH);

    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return 0;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!is_safe_plugin_id(de->d_name)) continue;
        output_ids_refresh(de->d_name);
        if (is_plugin_enabled(de->d_name) && !is_plugin_on_demand_disk(de->d_name) &&
            !plugin_mgr_is_running(de->d_name)) {
            plugin_mgr_start(de->d_name);
        }
    }
    closedir(d);
    return 0;
}

void plugin_mgr_shutdown(void) {
    od_shutdown();
    unlink(CLASSIC_INPUT_PATH);
    unlink(CLASSIC_OWNER_PATH);
    char ids[MAX_CHILDREN][64];
    pid_t pids[MAX_CHILDREN];
    int n = 0;
    pthread_mutex_lock(&s_kids_lock);
    for (int i = 0; i < MAX_CHILDREN; i++) {
        if (s_kids[i].pid <= 0) continue;
        memcpy(ids[n], s_kids[i].id, sizeof(ids[0]));
        pids[n++] = s_kids[i].pid;
        s_kids[i].pid = 0;
        s_kids[i].id[0] = '\0';
    }
    events_wanted_locked();
    pthread_mutex_unlock(&s_kids_lock);
    for (int i = 0; i < n; i++) write_stopped_marker(ids[i]);
    stop_pids(pids, n);
    for (int i = 0; i < n; i++) {
        char sock_path[128];
        snprintf(sock_path, sizeof(sock_path), "%s/%s.sock", HARMONY_PLUGINS_RUN_DIR, ids[i]);
        unlink(sock_path);
    }
}

/* Restarts of a plugin that keeps dying: 20 s, 40 s, ... up to 5 min apart */
#define WD_SLOTS 16
#define WD_MAX_DELAY_S 300
#define PLUGIN_LOG_MAX_BYTES (256 * 1024)
static struct {
    char id[64];
    int restarts;
    time_t next_try;
} s_wd[WD_SLOTS];

static int wd_slot(const char *id) {
    int free_slot = -1;
    for (int i = 0; i < WD_SLOTS; i++) {
        if (strcmp(s_wd[i].id, id) == 0) return i;
        if (!s_wd[i].id[0] && free_slot < 0) free_slot = i;
    }
    /* full: the slot of a plugin that is no longer installed (slots were never freed, and
     * after 16 ids a crashing plugin restarted every 10 s without backoff) */
    for (int i = 0; free_slot < 0 && i < WD_SLOTS; i++) {
        char dir[256];
        snprintf(dir, sizeof(dir), "%s/%s", HARMONY_PLUGINS_DIR, s_wd[i].id);
        if (access(dir, F_OK) != 0) free_slot = i;
    }
    if (free_slot >= 0) {
        snprintf(s_wd[free_slot].id, sizeof(s_wd[free_slot].id), "%s", id);
        s_wd[free_slot].restarts = 0;
        s_wd[free_slot].next_try = 0;
    }
    return free_slot;
}

static int wd_restarts(const char *id) {
    for (int i = 0; i < WD_SLOTS; i++) {
        if (strcmp(s_wd[i].id, id) == 0) return s_wd[i].restarts;
    }
    return 0;
}

/* Every second from the main loop: nothing here waits */
void plugin_mgr_tick(void) {
    reap_leftovers(0);
    /* /tmp is RAM: a log over the limit starts again (plugins write it with O_APPEND). At the
     * 10 s watchdog tick a plugin writing 2 MB/s reached 19 MB first. Every log of the run
     * folder, not only those of running slots: a helper writes on while its leader is dead
     * and waits for the next backoff restart. */
    DIR *d = opendir(HARMONY_PLUGINS_RUN_DIR);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        if (l < 5 || strcmp(de->d_name + l - 4, ".log") != 0) continue;
        char log_path[400];
        struct stat lst;
        snprintf(log_path, sizeof(log_path), "%s/%s", HARMONY_PLUGINS_RUN_DIR, de->d_name);
        if (stat(log_path, &lst) == 0 && S_ISREG(lst.st_mode) && lst.st_size > PLUGIN_LOG_MAX_BYTES && truncate(log_path, 0) == 0) {
            printf("[*] Plugin log %s over %d KB: emptied\n", de->d_name, PLUGIN_LOG_MAX_BYTES / 1024);
        }
    }
    closedir(d);
}

/* Safety runtime cap for on-demand plugins (overridden in host tests) */
#ifndef PLUGIN_ON_DEMAND_MAX_RUN_S
#define PLUGIN_ON_DEMAND_MAX_RUN_S 120
#endif

void plugin_mgr_watchdog_tick(void) {
    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return;

    time_t now = time(NULL);
    time_t now_mono = mono_s();
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!is_safe_plugin_id(de->d_name)) continue;
        plugin_meta_t meta;
        if (!meta_get(de->d_name, &meta)) meta_load(de->d_name); /* a folder put there by hand */
        if (plugin_mgr_is_on_demand(de->d_name)) {
            if (running_pid(de->d_name) > 0) { /* also reaps exited child */
                time_t started_mono = 0;
                pthread_mutex_lock(&s_kids_lock);
                int idx = kid_find_locked(de->d_name);
                if (idx >= 0) started_mono = s_kids[idx].started_mono;
                pthread_mutex_unlock(&s_kids_lock);
                if (started_mono > 0 && now_mono - started_mono >= PLUGIN_ON_DEMAND_MAX_RUN_S) {
                    printf("[!] On-demand plugin '%s' ran over %d s: stopping\n",
                           de->d_name, PLUGIN_ON_DEMAND_MAX_RUN_S);
                    /* no stop on request: "stopped" of GET /api/plugins stays false */
                    if (plugin_mgr_stop(de->d_name) == 0) {
                        char marker[256];
                        stopped_marker_path(de->d_name, marker, sizeof(marker));
                        unlink(marker);
                    }
                }
            }
            continue;
        }
        if (!is_plugin_enabled(de->d_name) || is_stopped_by_request(de->d_name)) continue;
        if (plugin_mgr_id_reserved(de->d_name)) continue; /* never started (do_start): no restart line */
        char pdir[256], pf[32];
        snprintf(pdir, sizeof(pdir), "%s/%s", HARMONY_PLUGINS_DIR, de->d_name);
        plugin_dir_platform(pdir, pf, sizeof(pf));
        if (!platform_ok(pf)) continue; /* needs an update; the installed list says so */
        if (installed_remote(de->d_name)) {
            /* data only: nothing crashes, and a second remote waits for the channel quietly */
            char owner[64];
            classic_owner(owner, sizeof(owner));
            if (!owner[0]) plugin_mgr_start(de->d_name);
            continue;
        }
        if (installed_output(de->d_name) || installed_app_theme(de->d_name)) continue;
        int slot = wd_slot(de->d_name);
        if (plugin_mgr_is_running(de->d_name)) {
            /* ran a whole watchdog period: no longer counted as crashing */
            if (slot >= 0) s_wd[slot].restarts = 0;
            continue;
        }
        if (slot >= 0) {
            if (now < s_wd[slot].next_try) continue;
            int n = s_wd[slot].restarts < 5 ? s_wd[slot].restarts : 5;
            int delay = 10 << (n + 1);
            if (delay > WD_MAX_DELAY_S) delay = WD_MAX_DELAY_S;
            s_wd[slot].restarts++;
            s_wd[slot].next_try = now + delay;
            printf("[!] Plugin '%s' is not running: restart %d (next one not before %d s)\n",
                   de->d_name, s_wd[slot].restarts, delay);
        }
        plugin_mgr_start(de->d_name);
    }
    closedir(d);
}

cJSON *plugin_mgr_get_installed_json(void) {
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;

    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return arr;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!is_safe_plugin_id(de->d_name)) continue;

        char mpath[256];
        snprintf(mpath, sizeof(mpath), "%s/%s/manifest.json", HARMONY_PLUGINS_DIR, de->d_name);
        size_t flen = 0;
        char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
        if (!mtxt) continue;

        cJSON *manifest = cJSON_Parse(mtxt);
        free(mtxt);
        if (!manifest) continue;

        cJSON *p_obj = cJSON_CreateObject();
        cJSON_AddStringToObject(p_obj, "id", de->d_name);

        cJSON *j_name = cJSON_GetObjectItemCaseSensitive(manifest, "name");
        cJSON_AddStringToObject(p_obj, "name", (j_name && cJSON_IsString(j_name)) ? j_name->valuestring : de->d_name);

        cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(manifest, "version");
        cJSON_AddStringToObject(p_obj, "version", (j_ver && cJSON_IsString(j_ver)) ? j_ver->valuestring : "1.0.0");

        cJSON *j_desc = cJSON_GetObjectItemCaseSensitive(manifest, "description");
        if (j_desc && cJSON_IsString(j_desc)) cJSON_AddStringToObject(p_obj, "description", j_desc->valuestring);

        int enabled = is_plugin_enabled(de->d_name);
        cJSON_AddBoolToObject(p_obj, "enabled", enabled);

        pid_t pid = running_pid(de->d_name);
        int input = is_remote_manifest(manifest);
        int output = is_output_manifest(manifest);
        int theme = is_app_theme_manifest(manifest);
        int running = input ? classic_owned_by(de->d_name)
                    : (output || theme) ? (enabled && !is_stopped_by_request(de->d_name)) : (pid > 0);
        cJSON_AddStringToObject(p_obj, "kind", input ? "remote" : theme ? "app-theme" : "device");
        cJSON_AddBoolToObject(p_obj, "running", running);
        cJSON_AddBoolToObject(p_obj, "on_demand", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(manifest, "on_demand")));
        cJSON_AddBoolToObject(p_obj, "stopped", is_stopped_by_request(de->d_name));
        cJSON_AddNumberToObject(p_obj, "restarts", wd_restarts(de->d_name));
        char why[128];
        int compatible = plugin_mgr_platform_ok(manifest, why, sizeof(why)) == 0;
        cJSON_AddBoolToObject(p_obj, "compatible", compatible);   /* false: not started, update it */
        if (!compatible) cJSON_AddStringToObject(p_obj, "incompatible_reason", why);
        if (pid > 0) cJSON_AddNumberToObject(p_obj, "pid", (double)pid);

        cJSON *dev_def = cJSON_GetObjectItemCaseSensitive(manifest, "device_definition");
        if (dev_def) {
            cJSON_AddItemReferenceToObject(p_obj, "device_definition", dev_def);
        }
        cJSON_AddItemToObject(p_obj, "manifest", manifest);

        char plug_dir[256];
        snprintf(plug_dir, sizeof(plug_dir), "%s/%s", HARMONY_PLUGINS_DIR, de->d_name);
        uint64_t sz_b = compute_dir_size_bytes(plug_dir);
        cJSON_AddNumberToObject(p_obj, "size_bytes", (double)sz_b);
        char sz_fmt[32];
        format_bytes(sz_b, sz_fmt, sizeof(sz_fmt));
        cJSON_AddStringToObject(p_obj, "size_formatted", sz_fmt);

        cJSON_AddItemToArray(arr, p_obj);
    }
    closedir(d);
    return arr;
}

cJSON *plugin_mgr_app_themes_json(void) {
    cJSON *arr = cJSON_CreateArray();
    DIR *d = opendir(HARMONY_PLUGINS_DIR);
    if (!d) return arr;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' || !is_safe_plugin_id(de->d_name)) continue;
        if (!is_plugin_enabled(de->d_name) || is_stopped_by_request(de->d_name)) continue;
        cJSON *m = installed_manifest(de->d_name);
        const char *why = NULL;
        /* checked again: a theme from a file changed by hand never reaches the app */
        if (!m || !is_app_theme_manifest(m) || !app_theme_definition_ok(m, &why) ||
            plugin_mgr_platform_ok(m, NULL, 0) != 0) {
            cJSON_Delete(m);
            continue;
        }
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(m, "app_theme");
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(m, "name");
        const cJSON *ver = cJSON_GetObjectItemCaseSensitive(m, "version");
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", de->d_name);
        cJSON_AddStringToObject(o, "name", cJSON_IsString(name) ? name->valuestring : de->d_name);
        cJSON_AddStringToObject(o, "version", cJSON_IsString(ver) ? ver->valuestring : "");
        cJSON_AddStringToObject(o, "base", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(t, "base")));
        cJSON_AddItemToObject(o, "tokens", cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(t, "tokens"), 1));
        cJSON_AddItemToArray(arr, o);
        cJSON_Delete(m);
    }
    closedir(d);
    return arr;
}

/* The plugin's "min_harmony_version" (manifest or repository entry, optional): 0 when this
 * Harmony-NG is that version or newer (or no minimum is set), else -1 with the reason. A minimum
 * that is not a version string (digits and dots) is refused: a typo must not remove it. */
int plugin_mgr_version_ok(const cJSON *entry, char *err_msg, size_t err_msg_sz) {
    const cJSON *mv = cJSON_GetObjectItemCaseSensitive(entry, "min_harmony_version");
    if (!mv) return 0;
    const char *want = cJSON_IsString(mv) ? mv->valuestring : "";
    if (want[0] == 'v' || want[0] == 'V') want++;
    if (!want[0] || !isdigit((unsigned char)want[0]) || strspn(want, "0123456789.") != strlen(want)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest has an invalid min_harmony_version");
        return -1;
    }
    if (harmony_version_compare(HARMONY_VERSION, want) >= 0) return 0;
    if (err_msg) snprintf(err_msg, err_msg_sz, "This plugin needs Harmony-NG %.20s or newer (this Hub runs %s)", want,
                          HARMONY_VERSION);
    return -1;
}

/* A release block of a repository entry: {"version", "download_url", "sha256"[, "min_harmony_version",
 * "platform", "unpacked_bytes"]}, for this Hub's version and platform (no "platform": v4) */
static int release_block_ok(const cJSON *r) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(r, "version");
    const cJSON *u = cJSON_GetObjectItemCaseSensitive(r, "download_url");
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(r, "sha256");
    return cJSON_IsObject(r) && cJSON_IsString(v) && cJSON_IsString(u) && is_safe_url(u->valuestring) &&
           cJSON_IsString(h) && strlen(h->valuestring) == 64 && plugin_mgr_version_ok(r, NULL, 0) == 0 &&
           plugin_mgr_platform_ok(r, NULL, 0) == 0;
}

/* The top level of a repository entry is the release every Hub can run: Hubs that do not know
 * "next" (3.0.0 and older) read only that. "next" (one release block or a list of them,
 * scripts/gen_repository.py of the plugin repository writes it when a release raises
 * min_harmony_version) holds the releases that need a newer Harmony-NG. The newest one this Hub
 * meets stands in for the entry everywhere (marketplace, install and pull by id) when it is newer
 * than the top level, or when the top level itself is not for this Hub. */
static void apply_next_release(cJSON *e) {
    const cJSON *nx = cJSON_GetObjectItemCaseSensitive(e, "next");
    const cJSON *best = NULL;
    if (cJSON_IsObject(nx)) {
        if (release_block_ok(nx)) best = nx;
    } else if (cJSON_IsArray(nx)) {
        const cJSON *r = NULL;
        cJSON_ArrayForEach(r, nx) {
            if (release_block_ok(r) && (!best || harmony_version_compare(
                    cJSON_GetObjectItemCaseSensitive(r, "version")->valuestring,
                    cJSON_GetObjectItemCaseSensitive(best, "version")->valuestring) > 0))
                best = r;
        }
    }
    const cJSON *cur = cJSON_GetObjectItemCaseSensitive(e, "version");
    if (best && (plugin_mgr_version_ok(e, NULL, 0) != 0 || plugin_mgr_platform_ok(e, NULL, 0) != 0 ||
                 !cJSON_IsString(cur) ||
                 harmony_version_compare(cJSON_GetObjectItemCaseSensitive(best, "version")->valuestring,
                                         cur->valuestring) > 0)) {
        /* a key the block lacks is removed: no "platform" there means v4, and an "unpacked_bytes"
         * of the top level does not describe the block's archive */
        const char *keys[] = {"version", "download_url", "sha256", "min_harmony_version", "platform", "unpacked_bytes"};
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
            const cJSON *src = cJSON_GetObjectItemCaseSensitive(best, keys[i]);
            cJSON *copy = cJSON_IsString(src) ? cJSON_CreateString(src->valuestring)
                        : cJSON_IsNumber(src) && !strcmp(keys[i], "unpacked_bytes")
                              ? cJSON_CreateNumber(src->valuedouble) : NULL;
            cJSON_DeleteItemFromObjectCaseSensitive(e, keys[i]);
            if (copy) cJSON_AddItemToObject(e, keys[i], copy);
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(e, "next");
}

/* A sequence among the manifest's commands (docs/PLUGINS.md "Command sequences"). Its steps name
 * default_commands, which every new device has: a step with no command on the device would be left
 * out of the saved sequence without a word. */
static int check_manifest_macro(const cJSON *defaults, const cJSON *c, const char *list, char *err_msg, size_t err_msg_sz) {
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "name"));
    const char *tr = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "transport"));
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(c, "macroSteps");
    int nsteps = cJSON_IsArray(ms) ? cJSON_GetArraySize(ms) : 0;
    char why[160] = "";
    if (!name) name = "";
    if (!tr || strcmp(tr, "macro") != 0) snprintf(why, sizeof(why), "macroSteps needs \"transport\": \"macro\"");
    else if (nsteps <= 0 || nsteps > MACRO_STEPS_MAX) snprintf(why, sizeof(why), "needs 1 to %d macroSteps", MACRO_STEPS_MAX);

    const cJSON *st = NULL;
    cJSON_ArrayForEach(st, (why[0] ? NULL : ms)) {
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "type"));
        const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(st, "command"));
        const cJSON *delay = cJSON_GetObjectItemCaseSensitive(st, "delay");
        const cJSON *stop = cJSON_GetObjectItemCaseSensitive(st, "stopOnError");
        if (!cJSON_IsObject(st)) {
            snprintf(why, sizeof(why), "every step must be an object");
            break;
        }
        if (type && strcmp(type, "delay") == 0) {
            if (!cJSON_IsNumber(delay) || delay->valuedouble <= 0 || delay->valuedouble > STEP_DELAY_MAX_MS)
                snprintf(why, sizeof(why), "a delay step needs a delay of 1 to %d ms", STEP_DELAY_MAX_MS);
        } else if (!cmd || !cmd[0]) {
            snprintf(why, sizeof(why), "a step names no command");
        } else if (stop && !cJSON_IsBool(stop)) {
            snprintf(why, sizeof(why), "stopOnError must be true or false");
        } else {
            const cJSON *d = NULL, *target = NULL;
            cJSON_ArrayForEach(d, (cJSON_IsArray(defaults) ? defaults : NULL)) {
                const char *dn = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(d, "name"));
                if (dn && strcasecmp(dn, cmd) == 0) {
                    target = d;
                    break;
                }
            }
            if (!target) snprintf(why, sizeof(why), "its step '%.40s' is not in default_commands", cmd);
            else if (device_command_is_macro(target)) snprintf(why, sizeof(why), "its step '%.40s' is a macro too", cmd);
        }
        if (why[0]) break;
    }
    if (!why[0]) return 0;
    if (err_msg) snprintf(err_msg, err_msg_sz, "Macro '%.40s' in %s: %s", name, list, why);
    return -1;
}

/* What the Hub needs from a manifest before it installs it */
static int validate_manifest(const cJSON *m, const char *src_dir, char *err_msg, size_t err_msg_sz) {
    const cJSON *j_id = cJSON_GetObjectItemCaseSensitive(m, "id");
    if (!cJSON_IsObject(m) || !cJSON_IsString(j_id) || !is_safe_plugin_id(j_id->valuestring)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest missing valid alphanumeric plugin id");
        return -1;
    }
    if (plugin_mgr_id_reserved(j_id->valuestring)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Plugin id '%s' is reserved for the Hub", j_id->valuestring);
        return -1;
    }
    /* a package for the screen remotes (docs/REMOTE_PLUGINS.md) goes through /api/remote-plugins */
    const cJSON *j_target = cJSON_GetObjectItemCaseSensitive(m, "target");
    if (j_target && !(cJSON_IsString(j_target) && strcmp(j_target->valuestring, "hub") == 0)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "This package is for the screen remotes: install it under Remote plugins");
        return -1;
    }
    const cJSON *j_ver = cJSON_GetObjectItemCaseSensitive(m, "version");
    if (!cJSON_IsString(j_ver) || !j_ver->valuestring[0]) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest missing version");
        return -1;
    }
    if (plugin_mgr_version_ok(m, err_msg, err_msg_sz) != 0) return -1;
    /* The plugin's binaries must match the Hub's platform (see manifest_platform) */
    if (plugin_mgr_platform_ok(m, err_msg, err_msg_sz) != 0) return -1;
    if (is_remote_manifest(m)) {
        remote_input_t profile;
        if (!remote_input_parse(m, &profile)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Invalid or unsupported remote input profile");
            return -1;
        }
        const cJSON *def = cJSON_GetObjectItemCaseSensitive(m, "remote_definition");
        const cJSON *mapper = cJSON_GetObjectItemCaseSensitive(def, "mapper");
        if (mapper) {
            uint8_t version = 0;
            const cJSON *j_img = cJSON_GetObjectItemCaseSensitive(mapper, "image");
            if (!cJSON_IsObject(mapper) || !input_byte(mapper, "version", &version) || version != 1) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Missing or invalid remote image");
                return -1;
            }
            if (j_img) {
                const char *image = cJSON_GetStringValue(j_img);
                if (!image || strlen(image) != 64 || strspn(image, "0123456789abcdef") != 64) {
                    if (err_msg) snprintf(err_msg, err_msg_sz, "Missing or invalid remote image");
                    return -1;
                }
            }
        }
        if (src_dir) {
            DIR *dir = opendir(src_dir);
            if (!dir) return -1;
            struct dirent *de;
            int extra = 0;
            while ((de = readdir(dir))) {
                if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") &&
                    strcmp(de->d_name, "manifest.json")) extra = 1;
            }
            closedir(dir);
            if (extra) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Remote input plugins contain only manifest.json");
                return -1;
            }
        }
        return 0;
    }
    if (is_app_theme_manifest(m)) {
        const char *why = NULL;
        if (!app_theme_definition_ok(m, &why)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "%s", why);
            return -1;
        }
        if (src_dir) {
            DIR *dir = opendir(src_dir);
            if (!dir) return -1;
            struct dirent *de;
            int extra = 0;
            while ((de = readdir(dir))) {
                if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") &&
                    strcmp(de->d_name, "manifest.json")) extra = 1;
            }
            closedir(dir);
            if (extra) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "App themes contain only manifest.json");
                return -1;
            }
        }
        return 0;
    }
    if (is_output_manifest(m)) {
        const char *why = NULL;
        if (!output_definition_ok(m, &why)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "%s", why);
            return -1;
        }
        if (src_dir) {
            DIR *dir = opendir(src_dir);
            if (!dir) return -1;
            struct dirent *de;
            int extra = 0;
            while ((de = readdir(dir))) {
                if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") &&
                    strcmp(de->d_name, "manifest.json")) extra = 1;
            }
            closedir(dir);
            if (extra) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Output plugins contain only manifest.json");
                return -1;
            }
        }
        return 0;
    }
    const cJSON *j_ep = cJSON_GetObjectItemCaseSensitive(m, "entrypoint");
    if (!cJSON_IsString(j_ep) || !is_safe_rel_path(j_ep->valuestring) ||
        !strcmp(j_ep->valuestring, "disabled") || !strncmp(j_ep->valuestring, "disabled/", 9)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest missing a valid entrypoint (relative path)");
        return -1;
    }
    const cJSON *j_od = cJSON_GetObjectItemCaseSensitive(m, "on_demand");
    if (j_od && !cJSON_IsBool(j_od)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest on_demand must be a boolean");
        return -1;
    }
    if (cJSON_IsTrue(j_od) && cJSON_GetObjectItemCaseSensitive(m, "events")) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "An on_demand plugin cannot have events: it does not run when they come");
        return -1;
    }
    if (src_dir) {
        char ep_path[512];
        snprintf(ep_path, sizeof(ep_path), "%s/%s", src_dir, j_ep->valuestring);
        struct stat st;
        if (stat(ep_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Entrypoint '%.60s' is not in the plugin", j_ep->valuestring);
            return -1;
        }
    }
    /* Shared libraries the plugin links (e.g. "libbearssl.so.0", docs/PLUGINS.md): each must be
     * in HARMONY_PLUGIN_LIB_DIR, else the plugin would be installed and then fail to start */
    const cJSON *libs = cJSON_GetObjectItemCaseSensitive(m, "requires_libs");
    if (libs) {
        const cJSON *l = NULL;
        if (!cJSON_IsArray(libs)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest requires_libs must be an array");
            return -1;
        }
        cJSON_ArrayForEach(l, libs) {
            if (!cJSON_IsString(l) || !is_safe_rel_path(l->valuestring) || strchr(l->valuestring, '/')) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest requires_libs holds a bad library name");
                return -1;
            }
            char lib_path[512];
            snprintf(lib_path, sizeof(lib_path), "%s/%s", HARMONY_PLUGIN_LIB_DIR, l->valuestring);
            if (access(lib_path, R_OK) != 0) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "The plugin needs %.60s, which this Hub does not have (update the Hub software)",
                                      l->valuestring);
                return -1;
            }
        }
    }
    /* Parts of the system the plugin needs that are off until a plugin does (s_known_needs) */
    const cJSON *needs = cJSON_GetObjectItemCaseSensitive(m, "needs");
    if (needs) {
        const cJSON *n = NULL;
        if (!cJSON_IsArray(needs)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest needs must be an array");
            return -1;
        }
        cJSON_ArrayForEach(n, needs) {
            if (!cJSON_IsString(n)) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest needs holds a bad entry");
                return -1;
            }
            /* a known need this Hub cannot meet is refused too: "ipv6" on stock or older firmware
             * (no ipv6.ko), else the plugin would start without it */
            if (!is_known_need(n->valuestring) || (strcmp(n->valuestring, "ipv6") == 0 && !ipv6_available())) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "The plugin needs %.40s, which this Hub does not provide (update the Hub software)",
                                      n->valuestring);
                return -1;
            }
        }
    }
    /* Events from the Hub: a name this Hub does not know is no error, the plugin runs without it */
    const cJSON *events = cJSON_GetObjectItemCaseSensitive(m, "events");
    if (events) {
        const cJSON *e = NULL;
        int n = cJSON_IsArray(events) ? cJSON_GetArraySize(events) : 0, ok = n >= 1 && n <= 16;
        if (!ok) events = NULL;
        cJSON_ArrayForEach(e, events) {
            const char *name = cJSON_GetStringValue(e);
            if (!name || !name[0] || strlen(name) > 63) ok = 0;
        }
        if (!ok) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest events must be an array of 1 to 16 names of at most 63 bytes");
            return -1;
        }
    }
    const cJSON *dd = cJSON_GetObjectItemCaseSensitive(m, "device_definition");
    if (dd && !cJSON_IsObject(dd)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest device_definition must be an object");
        return -1;
    }
    const cJSON *cf = dd ? cJSON_GetObjectItemCaseSensitive(dd, "config_fields") : NULL;
    if (cf) {
        const cJSON *f = NULL;
        if (!cJSON_IsArray(cf)) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest config_fields must be an array");
            return -1;
        }
        cJSON_ArrayForEach(f, cf) {
            const cJSON *k = cJSON_GetObjectItemCaseSensitive(f, "key");
            if (!cJSON_IsObject(f) || !cJSON_IsString(k) || !k->valuestring[0]) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Every config_fields entry needs a string key");
                return -1;
            }
        }
    }
    static const char *const cmd_keys[2] = { "default_commands", "optional_commands" };
    for (int i = 0; i < 2; i++) {
        const cJSON *dc = dd ? cJSON_GetObjectItemCaseSensitive(dd, cmd_keys[i]) : NULL;
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, (cJSON_IsArray(dc) ? dc : NULL)) {
            const cJSON *r = cJSON_GetObjectItemCaseSensitive(c, "range");
            if (r && !cmd_range_valid(r)) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "An entry in %s has a range that must be [min, max] (integers, min <= max)", cmd_keys[i]);
                return -1;
            }
            /* the infrared alternative of a command (cmd_ir_alt.h) */
            const cJSON *ikc = cJSON_GetObjectItemCaseSensitive(c, "irKeyCode");
            if (ikc && !cmd_ir_keycode_ok(ikc)) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "An entry in %s has an irKeyCode that must be a non-empty string", cmd_keys[i]);
                return -1;
            }
            const cJSON *iw = cJSON_GetObjectItemCaseSensitive(c, "irWhen");
            if (iw && !cmd_ir_when_ok(iw)) {
                if (err_msg) snprintf(err_msg, err_msg_sz, "An entry in %s has an irWhen that must be a config key (letters, digits, _ or -, at most 63)", cmd_keys[i]);
                return -1;
            }
            if (device_command_is_macro(c) &&
                check_manifest_macro(cJSON_GetObjectItemCaseSensitive(dd, "default_commands"), c, cmd_keys[i],
                                     err_msg, err_msg_sz) != 0)
                return -1;
        }
    }
    return 0;
}

static int check_sha256(const char *path, const char *want, char *err_msg, size_t err_msg_sz) {
    char got[65];
    if (strlen(want) != 64 || file_sha256_hex(path, got) != 0 || strcasecmp(got, want) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Archive SHA-256 does not match the published checksum");
        return -1;
    }
    return 0;
}

/* /tmp is RAM: an unpack that leaves less than this free has taken hub_rf and hub_daemon
 * down with it (OOM killer) */
#define TMP_RAM_MARGIN (2ULL * 1024 * 1024)

static int pm_fail(char *err, size_t cap, const char *why) {
    if (err) snprintf(err, cap, "%s", why);
    return -1;
}

/* The official repository's old URL is its current one: else a Hub that saved it would take the
 * official catalog as an unsigned community one, and plugins installed from it got no updates */
static const char *current_repo_url(const char *url) {
    return url && strcmp(url, HARMONY_OLD_REPO_URL) == 0 ? HARMONY_DEFAULT_REPO_URL : url;
}

/* Renames the old URL in the "repository" of a .source.json or a catalog entry */
static void update_repo_field(cJSON *o) {
    const char *r = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "repository"));
    const char *now = current_repo_url(r);
    if (now != r) cJSON_ReplaceItemInObjectCaseSensitive(o, "repository", cJSON_CreateString(now));
}

static cJSON *installed_source(const char *plugin_id) {
    char src_path[300];
    snprintf(src_path, sizeof(src_path), "%s/%s/.source.json", HARMONY_PLUGINS_DIR, plugin_id);
    size_t flen = 0;
    char *txt = read_file_text_alloc(src_path, 4096, &flen);
    cJSON *src = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    update_repo_field(src);
    return src;
}

static int installed_repo(const char *id, char repo[512]) {
    repo[0] = '\0';
    cJSON *src = installed_source(id);
    const char *r = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(src, "repository"));
    int ok = r && *r && strlen(r) < 512;
    if (ok) strcpy(repo, r);
    cJSON_Delete(src);
    return ok;
}

static int repo_is_configured(const char *repo) {
    if (!repo || !*repo) return 0;
    cJSON *repos = plugin_mgr_get_repositories();
    int found = 0;
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, repos) {
        if (cJSON_IsString(it) && it->valuestring && strcmp(it->valuestring, repo) == 0) {
            found = 1;
            break;
        }
    }
    cJSON_Delete(repos);
    return found;
}

/* An installed catalog package stays bound to its repository while that
 * repository is still configured. Switching to another configured repository is
 * allowed once the previous repository has been removed. This does not promote a
 * checksum-only file to a trusted marketplace release. */
static int check_repository(const char *id, const char *repo, char *err, size_t size) {
    char old[512];
    if (!installed_repo(id, old)) return 0;
    if (repo && *repo && strcmp(old, repo) == 0) return 0;
    if (repo && *repo && !repo_is_configured(old)) return 0;
    char msg[256];
    snprintf(msg, sizeof(msg), "Installed plugin has another source (%.160s)", old);
    return pm_fail(err, size, msg);
}

/* Browser proxy installs only carry the verified bytes and digest. Recover the
 * matching catalog source so the next pull can use the same repository. */
enum { CATALOG_MIRRORED = -4, CATALOG_SHARED = -3, CATALOG_AMBIGUOUS = -2 };
static cJSON *read_catalog_cache(const char *cache_path);
static int proxy_source(const char *id, const char *version, const char *sha,
                         char url[512], char repo[512]) {
    cJSON *cat = read_catalog_cache(HARMONY_PLUGINS_RUN_DIR "/marketplace_cache.json");
    char rec_repo[512];
    int has_rec = installed_repo(id, rec_repo);
    int mismatch = 0, bad_entry = 0, matched_rec = 0, saw_sha = 0, matched_id_ver = 0;
    const cJSON *e;
    cJSON_ArrayForEach(e, cat) {
        const char *i = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "id"));
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "version"));
        const char *h = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "sha256"));
        const char *u = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "download_url"));
        const char *r = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "repository"));
        if (!h || strcasecmp(sha, h)) continue;
        saw_sha = 1;
        /* Skip entries for other plugin IDs or versions sharing the same archive. */
        if (!i || !v || strcmp(id, i) || strcmp(version, v)) continue;
        matched_id_ver = 1;
        if (!is_safe_url(u) || !r || !*r || strlen(r) >= 512) {
            bad_entry = 1;
            break;
        }
        /* When mirrored repositories list the same release, use the installed plugin's
         * recorded repository as a tie-breaker instead of catalog order. */
        if (has_rec && strcmp(r, rec_repo) == 0) {
            if (matched_rec && strcmp(url, u)) {
                mismatch = 1;
                break;
            }
            strcpy(url, u);
            strcpy(repo, r);
            matched_rec = 1;
            mismatch = 0;
            continue;
        }
        if (matched_rec) continue;
        if (url[0] && (strcmp(url, u) || strcmp(repo, r))) {
            mismatch = 1;
            continue;
        }
        strcpy(url, u);
        strcpy(repo, r);
    }
    cJSON_Delete(cat);
    if (bad_entry || (saw_sha && !matched_id_ver)) return -1;
    if (mismatch) return CATALOG_MIRRORED;
    return 0;
}

/* Pin one marketplace selection for the entire download. Never re-resolve a
 * URL against a different catalog between choosing the release and installing. */
struct plugin_release {
    char id[64], version[128], url[512], repo[512], sha[65];
    /* set when several plugins list this one archive: the manifest inside picks
     * the entry, from this same catalog */
    const cJSON *catalog;
};

/* A pull is by repository and id, not by the first URL that happens to
 * occur in the catalog. An explicit checksum also pins direct URL requests.
 * NULL matches anything. SHARED: the matches are one archive (URL and SHA-256)
 * under more than one plugin id or version; AMBIGUOUS: anything else that leaves
 * more than one choice. */
static int catalog_lookup(const cJSON *cat, const char *url, const char *id, const char *version,
                          const char *repo, const char *sha, struct plugin_release *out) {
    int found = 0, plugins = 0, repos = 0;
    const cJSON *p;
    cJSON_ArrayForEach(p, cat) {
        const char *u = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "download_url"));
        const char *h = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "sha256"));
        const char *i = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "id"));
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "version"));
        const char *r = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "repository"));
        if (!r) r = "";
        if (!is_safe_url(u) || !is_safe_plugin_id(i) || !h || strlen(h) != 64 ||
            !v || !*v || strlen(v) >= sizeof(out->version) || strlen(r) >= sizeof(out->repo) ||
            (url && strcmp(u, url)) || (id && strcmp(i, id)) || (version && strcmp(v, version)) ||
            (repo && strcmp(r, repo)) || (sha && *sha && strcasecmp(h, sha))) continue;
        if (found) {
            if (strcmp(out->url, u) || strcasecmp(out->sha, h)) return CATALOG_AMBIGUOUS;
            if (strcmp(out->id, i) || strcmp(out->version, v)) plugins = 1;
            else if (strcmp(out->repo, r)) repos = 1;
            continue;
        }
        strcpy(out->id, i);
        strcpy(out->version, v);
        strcpy(out->url, u);
        strcpy(out->sha, h);
        strcpy(out->repo, r);
        found = 1;
    }
    if (plugins) return CATALOG_SHARED;
    if (repos) return CATALOG_MIRRORED;
    return found ? 0 : -1;
}

#define AMBIGUOUS_RELEASE "Multiple catalog entries match this release; choose one repository"
#define REPO_MULTIPLE_RELEASES "Multiple releases for this plugin in its repository"

static int install_archive_unlocked(const char *archive_path, const char *sha256_hex,
                                    const struct plugin_release *download, int dev,
                                    char *err_msg, size_t err_msg_sz) {
    const char *source_url = download ? download->url : NULL;
    const char *source_repo = download ? download->repo : NULL;
    if (!archive_path || access(archive_path, R_OK) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Plugin archive not readable");
        return -1;
    }
    if (sha256_hex && sha256_hex[0] && check_sha256(archive_path, sha256_hex, err_msg, err_msg_sz) != 0) return -1;

    char tmp_unpack[128];
    tmp_name(tmp_unpack, sizeof(tmp_unpack), "/tmp/p_unpack", "");

    char list_path[160];
    snprintf(list_path, sizeof(list_path), "%s.list", tmp_unpack);
    uint64_t unpacked = 0;
    if (!archive_entries_safe(archive_path, list_path, &unpacked)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Archive unreadable, or has a link, absolute or '..' entry");
        return -1;
    }
    if (unpacked + TMP_RAM_MARGIN > tmp_free_bytes()) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Not enough free RAM in /tmp to unpack %llu KB",
                              (unsigned long long)(unpacked / 1024));
        return -1;
    }
    mkdir(HARMONY_PLUGIN_ROOT, 0755);
    mkdir(HARMONY_PLUGINS_DIR, 0755);
    /* The full unpacked size is a RAM cost. The flash cost depends on which
     * files in this verified release can be linked from the existing version. */
    if (plugin_space(0, err_msg, err_msg_sz)) return -1;
    mkdir(tmp_unpack, 0755);

    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "export PATH=/cache/bin:/data/harmony/bin:$PATH; "
             "tar -xzf \"%s\" -C \"%s\" 2>/dev/null",
             archive_path, tmp_unpack);
    if (system(cmd) != 0) {
        delete_dir_recursive(tmp_unpack);
        if (err_msg) snprintf(err_msg, err_msg_sz, "Failed to unpack tar.gz archive");
        return -1;
    }

    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", tmp_unpack);
    if (access(mpath, R_OK) != 0) {
        /* Check if subfolder has manifest */
        DIR *td = opendir(tmp_unpack);
        if (td) {
            struct dirent *tde;
            while ((tde = readdir(td)) != NULL) {
                if (tde->d_name[0] == '.') continue;
                char sub_m[256];
                snprintf(sub_m, sizeof(sub_m), "%s/%s/manifest.json", tmp_unpack, tde->d_name);
                if (access(sub_m, R_OK) == 0) {
                    snprintf(mpath, sizeof(mpath), "%s", sub_m);
                    break;
                }
            }
            closedir(td);
        }
    }

    struct stat mst;
    if (stat(mpath, &mst) == 0 && mst.st_size > 32768) {
        delete_dir_recursive(tmp_unpack);
        if (err_msg) snprintf(err_msg, err_msg_sz, "manifest.json is larger than 32 KB");
        return -1;
    }
    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    cJSON *manifest = mtxt ? cJSON_Parse(mtxt) : NULL;
    free(mtxt);
    if (!manifest) {
        delete_dir_recursive(tmp_unpack);
        if (err_msg) snprintf(err_msg, err_msg_sz, "Archive missing valid manifest.json");
        return -1;
    }

    char src_dir[256];
    snprintf(src_dir, sizeof(src_dir), "%s", mpath);
    char *last_slash = strrchr(src_dir, '/');
    if (last_slash) *last_slash = '\0';

    int rc = validate_manifest(manifest, src_dir, err_msg, err_msg_sz);
    if (rc == 0) {
        char plug_id[64];
        snprintf(plug_id, sizeof(plug_id), "%s", cJSON_GetObjectItemCaseSensitive(manifest, "id")->valuestring);
        char proxy_url[512] = {0}, proxy_repo[512] = {0};
        if (!dev) {
            const char *version = cJSON_GetObjectItemCaseSensitive(manifest, "version")->valuestring;
            struct plugin_release listed = {0};
            int match = 0;
            if (download && download->catalog) {
                if (download->id[0] && strcmp(download->id, plug_id)) {
                    rc = -1;
                } else {
                    const char *pinned_repo = download->repo[0] ? download->repo : NULL;
                    match = catalog_lookup(download->catalog, download->url, plug_id, version,
                                           pinned_repo, download->sha, &listed);
                    if (match == CATALOG_MIRRORED && !pinned_repo) {
                        char rec_repo[512];
                        struct plugin_release narrowed_rel = {0};
                        if (installed_repo(plug_id, rec_repo)) {
                            int narrowed = catalog_lookup(download->catalog, download->url, plug_id, version,
                                                          rec_repo, download->sha, &narrowed_rel);
                            if (narrowed != -1) {
                                match = narrowed;
                                listed = narrowed_rel;
                            }
                        }
                    }
                    if (match) rc = -1;
                    else {
                        strcpy(proxy_repo, listed.repo);
                        source_repo = proxy_repo;
                    }
                }
            } else if (download && download->id[0]) {
                if (strcmp(download->id, plug_id) || strcmp(download->version, version)) rc = -1;
            } else if (!download && sha256_hex) {
                match = proxy_source(plug_id, version, sha256_hex, proxy_url, proxy_repo);
                rc = match;
                source_url = proxy_url;
                source_repo = proxy_repo;
            }
            if (rc) rc = pm_fail(err_msg, err_msg_sz, (match == CATALOG_AMBIGUOUS || match == CATALOG_MIRRORED)
                                 ? AMBIGUOUS_RELEASE : "Plugin ID or version differs from the selected release");
            else rc = check_repository(plug_id, source_repo, err_msg, err_msg_sz);
            if (rc == 0 && is_remote_manifest(manifest) && source_repo && source_repo[0] &&
                !is_official_repo_url(source_repo))
                rc = pm_fail(err_msg, err_msg_sz, "Remote plugins install only from the official Harmony-NG plugin catalog");
        }
        if (rc == 0)
            rc = replace_plugin_dir(plug_id, src_dir, source_url, source_repo, dev, err_msg, err_msg_sz);
    }
    cJSON_Delete(manifest);
    delete_dir_recursive(tmp_unpack);
    return rc;
}

int plugin_mgr_install_archive(const char *archive_path, const char *sha256_hex, char *err_msg, size_t err_msg_sz) {
    if (pthread_mutex_trylock(&s_install_lock) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Another plugin install is running");
        return PLUGIN_ERR_BUSY;
    }
    int rc = install_archive_unlocked(archive_path, sha256_hex, NULL, sha256_hex && sha256_hex[0] ? 0 : 1,
                                      err_msg, err_msg_sz);
    pthread_mutex_unlock(&s_install_lock);
    return rc;
}

static int download_release(const struct plugin_release *selected, char *err_msg, size_t err_msg_sz) {
    char tmp_tar[128];
    tmp_name(tmp_tar, sizeof(tmp_tar), "/tmp/plug_dl", ".tar.gz");

    int rc = fetch_url(selected->url, tmp_tar, FETCH_ARCHIVE_MAX_BYTES, FETCH_ARCHIVE_MAX_MS);
    if (rc != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, rc == RUN_TOO_BIG ? "Archive larger than 1 MB" :
                                                   rc == RUN_TOO_SLOW ? "Archive download took too long" :
                                                   "Failed to download archive from URL");
        return rc == RUN_TOO_BIG ? -1 : PLUGIN_ERR_DOWNLOAD;
    }

    int res = install_archive_unlocked(tmp_tar, selected->sha, selected, 0, err_msg, err_msg_sz);
    unlink(tmp_tar);
    return res;
}

int plugin_mgr_install_from_url(const char *url, const char *sha256_hex, char *err_msg, size_t err_msg_sz) {
    if (pthread_mutex_trylock(&s_install_lock) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Another plugin install is running");
        return PLUGIN_ERR_BUSY;
    }
    struct plugin_release selected = {0};
    cJSON *cat = NULL;
    int rc, match = -1;
    if (is_safe_url(url)) {
        cat = plugin_mgr_get_marketplace_catalog(0);
        match = catalog_lookup(cat, url, NULL, NULL, NULL, sha256_hex, &selected);
        if (match == CATALOG_MIRRORED) {
            char rec_repo[512];
            struct plugin_release narrowed_rel = {0};
            if (installed_repo(selected.id, rec_repo)) {
                int narrowed = catalog_lookup(cat, url, selected.id, selected.version, rec_repo, sha256_hex, &narrowed_rel);
                if (narrowed != -1) {
                    match = narrowed;
                    selected = narrowed_rel;
                }
            }
        }
    }
    if (!is_safe_url(url)) rc = pm_fail(err_msg, err_msg_sz, "Invalid URL (http/https, plain characters only)");
    else if (!match || match == CATALOG_SHARED) {
        if (match) {
            selected.id[0] = selected.version[0] = selected.repo[0] = '\0';
            selected.catalog = cat;
        }
        rc = download_release(&selected, err_msg, err_msg_sz);
    } else if (match == CATALOG_AMBIGUOUS || match == CATALOG_MIRRORED)
        rc = pm_fail(err_msg, err_msg_sz, AMBIGUOUS_RELEASE);
    else if (sha256_hex && strlen(sha256_hex) == 64) {
        /* Direct checksum-pinned download. It has no catalog authority. */
        strcpy(selected.url, url);
        strcpy(selected.sha, sha256_hex);
        rc = download_release(&selected, err_msg, err_msg_sz);
    } else rc = pm_fail(err_msg, err_msg_sz, "No SHA-256 for this archive: pass sha256, or install it from a repository that lists one");
    cJSON_Delete(cat);
    pthread_mutex_unlock(&s_install_lock);
    return rc;
}

static int install_dev_raw_unlocked(const char *url, const char *expected_id,
                                    char *err_msg, size_t err_msg_sz) {
    if (!is_safe_url(url)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Invalid URL (http/https, plain characters only)");
        return -1;
    }

    char manifest_url[512] = {0};
    char base_url[512] = {0};

    size_t ulen = strlen(url);
    if (ulen > sizeof(manifest_url) - 32) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "URL too long");
        return -1;
    }

    if (strstr(url, "manifest.json") != NULL) {
        snprintf(manifest_url, sizeof(manifest_url), "%s", url);
        snprintf(base_url, sizeof(base_url), "%s", url);
        char *slash = strrchr(base_url, '/');
        if (slash) *slash = '\0';
    } else {
        if (url[ulen - 1] == '/') {
            snprintf(manifest_url, sizeof(manifest_url), "%smanifest.json", url);
            snprintf(base_url, sizeof(base_url), "%s", url);
            base_url[ulen - 1] = '\0';
        } else {
            snprintf(manifest_url, sizeof(manifest_url), "%s/manifest.json", url);
            snprintf(base_url, sizeof(base_url), "%s", url);
        }
    }

    char tmp_dev[128];
    tmp_name(tmp_dev, sizeof(tmp_dev), "/tmp/p_dev", "");
    mkdir(tmp_dev, 0755);

    /* 1. Download manifest.json */
    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", tmp_dev);
    int rc = fetch_url(manifest_url, mpath, FETCH_SMALL_MAX_BYTES, FETCH_SMALL_MAX_MS);
    if (rc != 0 || access(mpath, R_OK) != 0) {
        delete_dir_recursive(tmp_dev);
        if (err_msg) snprintf(err_msg, err_msg_sz, "Failed to download manifest.json from URL");
        return -1;
    }
    struct stat dmst;
    if (stat(mpath, &dmst) == 0 && dmst.st_size > 32768) {
        delete_dir_recursive(tmp_dev);
        if (err_msg) snprintf(err_msg, err_msg_sz, "manifest.json is larger than 32 KB");
        return -1;
    }

    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    cJSON *manifest = mtxt ? cJSON_Parse(mtxt) : NULL;
    free(mtxt);
    if (!manifest || validate_manifest(manifest, NULL, err_msg, err_msg_sz) != 0) {
        if (!manifest && err_msg) snprintf(err_msg, err_msg_sz, "Invalid manifest.json syntax");
        cJSON_Delete(manifest);
        delete_dir_recursive(tmp_dev);
        return -1;
    }
    if (is_remote_manifest(manifest) || is_output_manifest(manifest) || is_app_theme_manifest(manifest)) {
        cJSON_Delete(manifest);
        delete_dir_recursive(tmp_dev);
        return pm_fail(err_msg, err_msg_sz, "Data-only plugins install from an archive");
    }

    char plug_id[64] = {0};
    snprintf(plug_id, sizeof(plug_id), "%s", cJSON_GetObjectItemCaseSensitive(manifest, "id")->valuestring);
    const char *entry = cJSON_GetObjectItemCaseSensitive(manifest, "entrypoint")->valuestring;

    if (expected_id && strcmp(expected_id, plug_id)) {
        cJSON_Delete(manifest);
        delete_dir_recursive(tmp_dev);
        return pm_fail(err_msg, err_msg_sz, "Plugin ID differs from the selected update");
    }

    /* 2. Download the files the manifest lists, or the entrypoint alone */
    cJSON *j_files = cJSON_GetObjectItemCaseSensitive(manifest, "files");
    if (!j_files || !cJSON_IsArray(j_files)) {
        j_files = cJSON_GetObjectItemCaseSensitive(manifest, "dev_files");
    }
    cJSON *only_entry = NULL;
    if (!j_files || !cJSON_IsArray(j_files) || cJSON_GetArraySize(j_files) == 0) {
        only_entry = cJSON_CreateArray();
        cJSON_AddItemToArray(only_entry, cJSON_CreateString(entry));
        j_files = only_entry;
    }

    /* A file that is unsafe to name or fails to download stops the install: installed
     * without it, the plugin was left broken */
    const char *bad_file = NULL;
    uint64_t total = 0;
    cJSON *f_item = NULL;
    cJSON_ArrayForEach(f_item, j_files) {
        if (!f_item || !cJSON_IsString(f_item) || !f_item->valuestring[0]) continue;
        const char *fname = f_item->valuestring;
        if (strcmp(fname, "manifest.json") == 0) continue;
        if (!is_safe_rel_path(fname)) {
            bad_file = fname;
            break;
        }

        char local_path[384];
        snprintf(local_path, sizeof(local_path), "%s/%s", tmp_dev, fname);
        /* the parent directories, without a shell */
        for (char *c = local_path + strlen(tmp_dev) + 1; *c; c++) {
            if (*c == '/') {
                *c = '\0';
                mkdir(local_path, 0755);
                *c = '/';
            }
        }

        char file_url[768];
        snprintf(file_url, sizeof(file_url), "%s/%s", base_url, fname);
        if (fetch_url(file_url, local_path, FETCH_FILE_MAX_BYTES, FETCH_ARCHIVE_MAX_MS) != 0) {
            bad_file = fname;
            break;
        }
        struct stat st;
        if (stat(local_path, &st) == 0) total += (uint64_t)st.st_size;
        /* the downloads sit in /tmp (RAM) until the copy */
        if (total > FETCH_ARCHIVE_MAX_BYTES) {
            bad_file = fname;
            break;
        }
    }

    if (bad_file) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Manifest file '%.60s' is unsafe, too large or failed to download", bad_file);
        cJSON_Delete(only_entry);
        cJSON_Delete(manifest);
        delete_dir_recursive(tmp_dev);
        return -1;
    }
    cJSON_Delete(only_entry);
    /* the entrypoint must be among the downloaded files */
    rc = validate_manifest(manifest, tmp_dev, err_msg, err_msg_sz);
    cJSON_Delete(manifest);
    if (rc != 0) {
        delete_dir_recursive(tmp_dev);
        return -1;
    }

    /* 3. Install into /data/harmony/plugins/<plug_id> */
    rc = replace_plugin_dir(plug_id, tmp_dev, url, NULL, 1, err_msg, err_msg_sz);
    delete_dir_recursive(tmp_dev);
    return rc;
}

int plugin_mgr_install_dev_raw(const char *url, char *err_msg, size_t err_msg_sz) {
    if (pthread_mutex_trylock(&s_install_lock) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Another plugin install is running");
        return PLUGIN_ERR_BUSY;
    }
    int rc = install_dev_raw_unlocked(url, NULL, err_msg, err_msg_sz);
    pthread_mutex_unlock(&s_install_lock);
    return rc;
}

/* Updates an installed plugin from where it came from (.source.json): the same dev URL again,
 * or the current marketplace entry of its id, checked against that entry's SHA-256 */
int plugin_mgr_pull(const char *plugin_id, char *err_msg, size_t err_msg_sz) {
    if (!plugin_id || !is_safe_plugin_id(plugin_id)) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Invalid plugin ID");
        return -1;
    }
    if (pthread_mutex_trylock(&s_install_lock) != 0) {
        if (err_msg) snprintf(err_msg, err_msg_sz, "Another plugin install is running");
        return PLUGIN_ERR_BUSY;
    }
    cJSON *src = installed_source(plugin_id);
    const cJSON *j_url = cJSON_GetObjectItemCaseSensitive(src, "url");
    int dev = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(src, "dev"));
    const cJSON *j_repo = cJSON_GetObjectItemCaseSensitive(src, "repository");
    char url[512] = {0}, repo[512] = {0};
    if (cJSON_IsString(j_url)) snprintf(url, sizeof(url), "%s", j_url->valuestring);
    if (cJSON_IsString(j_repo)) snprintf(repo, sizeof(repo), "%s", j_repo->valuestring);
    cJSON_Delete(src);

    int rc;
    struct plugin_release selected = {0};
    cJSON *cat = NULL;
    if (dev && url[0]) {
        rc = install_dev_raw_unlocked(url, plugin_id, err_msg, err_msg_sz);
    } else {
        cat = plugin_mgr_get_marketplace_catalog(0);
        if (!repo[0] && url[0] && !catalog_lookup(cat, url, plugin_id, NULL, NULL, NULL, &selected))
            strcpy(repo, selected.repo);
        if (!repo[0]) {
            if (err_msg) snprintf(err_msg, err_msg_sz, "Where '%s' came from is not known (uploaded, or installed by an older version): install it again from the marketplace", plugin_id);
            rc = -1;
        } else {
            int pmatch = catalog_lookup(cat, NULL, plugin_id, NULL, repo, NULL, &selected);
            if (!pmatch || pmatch == CATALOG_SHARED) {
                if (pmatch == CATALOG_SHARED) {
                    selected.version[0] = '\0';
                    strcpy(selected.repo, repo);
                    selected.catalog = cat;
                }
                rc = download_release(&selected, err_msg, err_msg_sz);
            } else if (pmatch == CATALOG_AMBIGUOUS || pmatch == CATALOG_MIRRORED) {
                rc = pm_fail(err_msg, err_msg_sz, REPO_MULTIPLE_RELEASES);
            } else {
                if (err_msg) snprintf(err_msg, err_msg_sz, "Its repository no longer lists '%s'", plugin_id);
                rc = -1;
            }
        }
    }
    cJSON_Delete(cat);
    pthread_mutex_unlock(&s_install_lock);
    return rc;
}

cJSON *plugin_mgr_get_device_definition(const char *plugin_id) {
    return plugin_mgr_get_manifest_item(plugin_id, "device_definition");
}

cJSON *plugin_mgr_get_manifest_item(const char *plugin_id, const char *key) {
    if (!plugin_id || !is_safe_plugin_id(plugin_id) || !key) return NULL;

    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s/%s/manifest.json", HARMONY_PLUGINS_DIR, plugin_id);
    size_t flen = 0;
    char *mtxt = read_file_text_alloc(mpath, 32768, &flen);
    if (!mtxt) return NULL;

    cJSON *manifest = cJSON_Parse(mtxt);
    free(mtxt);
    if (!manifest) return NULL;

    cJSON *item = cJSON_GetObjectItemCaseSensitive(manifest, key);
    cJSON *copy = item ? cJSON_Duplicate(item, 1) : NULL;
    cJSON_Delete(manifest);
    return copy;
}

int plugin_mgr_is_in_use_by_device(const char *plugin_id, char *device_name_out, size_t dev_name_sz) {
    if (!plugin_id || !plugin_id[0]) return 0;
    if (device_name_out && dev_name_sz > 0) device_name_out[0] = '\0';

    cJSON *root = config_store_devices_copy();
    if (!root) return 0;

    int in_use = 0;
    cJSON *devs = cJSON_GetObjectItemCaseSensitive(root, "devices");
    if (devs && cJSON_IsArray(devs)) {
        cJSON *dev = NULL;
        cJSON_ArrayForEach(dev, devs) {

            char res_id[64] = {0};
            int match = plugin_mgr_device_plugin_id(dev, res_id, sizeof(res_id)) && strcmp(res_id, plugin_id) == 0;
            if (!match) {
                const cJSON *dplugins = cJSON_GetObjectItemCaseSensitive(dev, "plugins");
                if (cJSON_IsObject(dplugins) && cJSON_GetObjectItemCaseSensitive(dplugins, plugin_id)) {
                    match = 1;
                }
            }

            if (!match) {
                cJSON *cmds = cJSON_GetObjectItemCaseSensitive(dev, "commands");
                if (cmds && cJSON_IsArray(cmds)) {
                    cJSON *cmd = NULL;
                    cJSON_ArrayForEach(cmd, cmds) {
                        cJSON *raw = cJSON_GetObjectItemCaseSensitive(cmd, "raw");
                        cJSON *kc = cJSON_GetObjectItemCaseSensitive(cmd, "keyCode");
                        const char *r_str = (raw && cJSON_IsString(raw)) ? raw->valuestring : "";
                        const char *k_str = (kc && cJSON_IsString(kc)) ? kc->valuestring : "";

                        char prefix[128];
                        snprintf(prefix, sizeof(prefix), "PLUGIN:%s:", plugin_id);
                        if (strncasecmp(r_str, prefix, strlen(prefix)) == 0 ||
                            strncasecmp(k_str, prefix, strlen(prefix)) == 0) {
                            match = 1;
                            break;
                        }
                    }
                }
            }

            if (match) {
                in_use = 1;
                if (device_name_out && dev_name_sz > 0) {
                    cJSON *j_name = cJSON_GetObjectItemCaseSensitive(dev, "name");
                    const char *n_str = (j_name && cJSON_IsString(j_name) && j_name->valuestring[0]) ?
                                        j_name->valuestring : NULL;
                    if (!n_str) {
                        cJSON *j_id = cJSON_GetObjectItemCaseSensitive(dev, "id");
                        n_str = (j_id && cJSON_IsString(j_id)) ? j_id->valuestring : "Device";
                    }
                    snprintf(device_name_out, dev_name_sz, "%s", n_str);
                }
                break;
            }
        }
    }

    cJSON_Delete(root);
    return in_use;
}

cJSON *plugin_mgr_get_storage_json(void) {
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;

    struct statvfs vfs;
    const char *check_path = HARMONY_PLUGINS_DIR;
    if (statvfs(check_path, &vfs) != 0) {
        check_path = "/data";
        if (statvfs(check_path, &vfs) != 0) {
            check_path = "/";
            if (statvfs(check_path, &vfs) != 0) {
                memset(&vfs, 0, sizeof(vfs));
            }
        }
    }

    uint64_t total_bytes = (uint64_t)vfs.f_blocks * vfs.f_frsize;
    uint64_t free_bytes = (uint64_t)vfs.f_bavail * vfs.f_frsize;
    uint64_t used_bytes = (total_bytes >= free_bytes) ? (total_bytes - free_bytes) : 0;

    cJSON_AddBoolToObject(obj, "reuse_unchanged", 1);
    cJSON_AddNumberToObject(obj, "reserve_bytes", (double)PLUGIN_FLASH_RESERVE);
    if (stage_window_available(HARMONY_PLUGINS_DIR))
        cJSON_AddNumberToObject(obj, "update_window_bytes", STAGE_WINDOW);
    cJSON_AddNumberToObject(obj, "total_bytes", (double)total_bytes);
    cJSON_AddNumberToObject(obj, "free_bytes", (double)free_bytes);
    cJSON_AddNumberToObject(obj, "used_bytes", (double)used_bytes);

    char fmt[32];
    format_bytes(total_bytes, fmt, sizeof(fmt));
    cJSON_AddStringToObject(obj, "total_formatted", fmt);
    format_bytes(free_bytes, fmt, sizeof(fmt));
    cJSON_AddStringToObject(obj, "free_formatted", fmt);
    format_bytes(used_bytes, fmt, sizeof(fmt));
    cJSON_AddStringToObject(obj, "used_formatted", fmt);

    return obj;
}

cJSON *plugin_mgr_get_repositories(void) {
    size_t flen = 0;
    char *txt = read_file_text_alloc(HARMONY_REPOSITORIES_FILE, 32768, &flen);
    cJSON *root = txt ? cJSON_Parse(txt) : NULL;
    if (txt) free(txt);

    if (root && cJSON_IsArray(root)) {
        int official = 0; /* listed once, also when both its URLs were saved */
        for (int i = 0; i < cJSON_GetArraySize(root); i++) {
            const char *url = cJSON_GetStringValue(cJSON_GetArrayItem(root, i));
            const char *now = current_repo_url(url);
            if (!url || strcmp(now, HARMONY_DEFAULT_REPO_URL) != 0) continue;
            if (official++) cJSON_DeleteItemFromArray(root, i--);
            else if (now != url) cJSON_ReplaceItemInArray(root, i, cJSON_CreateString(now));
        }
        return root;
    }
    if (root) cJSON_Delete(root);

    cJSON *def = cJSON_CreateArray();
    cJSON_AddItemToArray(def, cJSON_CreateString(HARMONY_DEFAULT_REPO_URL));
    return def;
}

static int save_repositories(cJSON *arr) {
    if (!arr) return -1;
    char *out = cJSON_Print(arr);
    if (!out) return -1;
    mkdir(HARMONY_PLUGIN_ROOT, 0755);
    mkdir(HARMONY_PLUGIN_ROOT "/config", 0755);
    int ret = write_file_atomic_sized(HARMONY_REPOSITORIES_FILE, out, strlen(out));
    free(out);
    return ret;
}

int plugin_mgr_add_repository(const char *url) {
    if (!is_safe_url(url)) return -1;
    url = current_repo_url(url);
    cJSON *repos = plugin_mgr_get_repositories();
    cJSON *it = NULL;
    cJSON_ArrayForEach(it, repos) {
        if (it->valuestring && strcmp(it->valuestring, url) == 0) {
            cJSON_Delete(repos);
            return 0; /* already present */
        }
    }
    cJSON_AddItemToArray(repos, cJSON_CreateString(url));
    int res = save_repositories(repos);
    cJSON_Delete(repos);
    return res;
}

int plugin_mgr_remove_repository(const char *url) {
    if (!url) return -1;
    url = current_repo_url(url);
    cJSON *repos = plugin_mgr_get_repositories();
    cJSON *new_repos = cJSON_CreateArray();
    cJSON *it = NULL;
    cJSON_ArrayForEach(it, repos) {
        if (it->valuestring && strcmp(it->valuestring, url) != 0) {
            cJSON_AddItemToArray(new_repos, cJSON_CreateString(it->valuestring));
        }
    }
    cJSON_Delete(repos);
    int res = save_repositories(new_repos);
    cJSON_Delete(new_repos);
    return res;
}

static int is_official_repo_url(const char *url);

/* Whatever its catalog entry says, a remote plugin from a repository must come from
 * the official catalog (signed). A local upload, dev install, or checksum-pinned URL
 * names no repository. */
static int allowed_catalog_entry(const cJSON *entry) {
    if (!cJSON_IsObject(entry) || !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(entry, "id"))) return 0;
    if (!is_remote_manifest(entry) && !input_string_is(entry, "kind", "remote")) return 1;
    const char *repo = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "repository"));
    return is_official_repo_url(repo) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "verified"));
}

static cJSON *read_catalog_cache(const char *cache_path) {
    size_t flen = 0;
    char *cached = read_file_text_alloc(cache_path, FETCH_SMALL_MAX_BYTES * 4, &flen);
    if (!cached) return NULL;
    cJSON *c_root = cJSON_Parse(cached);
    free(cached);
    if (!cJSON_IsArray(c_root)) {
        cJSON_Delete(c_root);
        return NULL;
    }
    cJSON *entry = c_root->child;
    while (entry) {
        cJSON *next = entry->next;
        update_repo_field(entry);
        if (!allowed_catalog_entry(entry)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(c_root, entry));
        }
        entry = next;
    }
    return c_root;
}

int plugin_mgr_verify_repo_sig(const char *repo_bytes, size_t repo_len, const char *sig_bytes, size_t sig_len) {
    if (!repo_bytes || repo_len == 0 || !sig_bytes || sig_len == 0) return 0;
    unsigned char sig[OTA_SIG_BYTES];
    if (sig_len == OTA_SIG_BYTES) {
        memcpy(sig, sig_bytes, OTA_SIG_BYTES);
    } else {
        /* sig_bytes is NUL-terminated when read via read_file_text_alloc, or caller passes text */
        char sig_buf[256];
        size_t copy_len = sig_len < sizeof(sig_buf) - 1 ? sig_len : sizeof(sig_buf) - 1;
        memcpy(sig_buf, sig_bytes, copy_len);
        sig_buf[copy_len] = '\0';
        if (!ota_parse_sig_hex(sig_buf, sig)) return 0;
    }
    return ota_verify_signature((const unsigned char *)repo_bytes, repo_len, sig) == 1 ? 1 : 0;
}

static int is_official_repo_url(const char *url) {
    return url && strcmp(url, HARMONY_DEFAULT_REPO_URL) == 0;
}

/* Adds the official entries of a cached catalog whose signature was valid to out (NULL: only
 * counts them). Returns how many there are. */
static int verified_official_entries(const cJSON *cache, cJSON *out) {
    int n = 0;
    const cJSON *e = NULL;
    if (!cJSON_IsArray(cache)) return 0;
    cJSON_ArrayForEach(e, cache) {
        const cJSON *repo = cJSON_GetObjectItemCaseSensitive(e, "repository");
        if (!cJSON_IsString(repo) || !is_official_repo_url(repo->valuestring) ||
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "verified"))) continue;
        n++;
        if (out) cJSON_AddItemToArray(out, cJSON_Duplicate(e, 1));
    }
    return n;
}

cJSON *plugin_mgr_get_marketplace_catalog(int force_reload) {
    const char *cache_path = HARMONY_PLUGINS_RUN_DIR "/marketplace_cache.json";
    struct stat st;
    if (!force_reload && stat(cache_path, &st) == 0 && (time(NULL) - st.st_mtime) < 600) {
        cJSON *c_root = read_catalog_cache(cache_path);
        if (c_root) return c_root;
    }

    cJSON *stale_cache = read_catalog_cache(cache_path);
    cJSON *repos = plugin_mgr_get_repositories();
    cJSON *catalog = cJSON_CreateArray();
    int n_repos = cJSON_GetArraySize(repos);

    cJSON *repo_url = NULL;
    cJSON_ArrayForEach(repo_url, repos) {
        if (!repo_url->valuestring) continue;
        char tmp_repo[128];
        tmp_name(tmp_repo, sizeof(tmp_repo), HARMONY_PLUGINS_RUN_DIR "/repo_tmp", ".json");

        int official = is_official_repo_url(repo_url->valuestring);
        int listed = 0; /* its plugin list was read and accepted */

        if (fetch_url(repo_url->valuestring, tmp_repo, FETCH_SMALL_MAX_BYTES, FETCH_SMALL_MAX_MS) == 0 &&
            access(tmp_repo, R_OK) == 0) {
            size_t rlen = 0;
            char *rtxt = read_file_text_alloc(tmp_repo, FETCH_SMALL_MAX_BYTES, &rlen);
            if (rtxt) {
                int verified = 0;
                int sig_ok = !official;
                if (official) {
                    char sig_url[600], tmp_sig[128];
                    snprintf(sig_url, sizeof(sig_url), "%s.sig", repo_url->valuestring);
                    tmp_name(tmp_sig, sizeof(tmp_sig), HARMONY_PLUGINS_RUN_DIR "/repo_sig", ".sig");
                    if (fetch_url(sig_url, tmp_sig, 512, FETCH_SMALL_MAX_MS) == 0 &&
                        access(tmp_sig, R_OK) == 0) {
                        size_t slen = 0;
                        char *stxt = read_file_text_alloc(tmp_sig, 512, &slen);
                        if (stxt) {
                            if (plugin_mgr_verify_repo_sig(rtxt, rlen, stxt, slen)) {
                                sig_ok = 1;
                                verified = 1;
                            }
                            free(stxt);
                        }
                        if (!sig_ok) {
                            printf("[!] Official plugin repository signature verification failed; catalog rejected\n");
                        }
                    } else {
                        printf("[!] Official plugin repository signature could not be downloaded; catalog rejected\n");
                    }
                    unlink(tmp_sig);
                }
                cJSON *rjson = sig_ok ? cJSON_Parse(rtxt) : NULL;
                free(rtxt);
                if (rjson) {
                    cJSON *plugs = cJSON_GetObjectItemCaseSensitive(rjson, "plugins");
                    if (plugs && cJSON_IsArray(plugs)) {
                        listed = 1;
                        cJSON *p = NULL;
                        cJSON_ArrayForEach(p, plugs) {
                            /* a null or malformed entry broke the whole list in the UIs */
                            if (!cJSON_IsObject(p) || !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(p, "id"))) continue;
                            cJSON *e = cJSON_Duplicate(p, 1);
                            /* the repository it was read from, never one the entry names */
                            cJSON_DeleteItemFromObjectCaseSensitive(e, "repository");
                            cJSON_AddStringToObject(e, "repository", repo_url->valuestring);
                            cJSON_DeleteItemFromObjectCaseSensitive(e, "verified");
                            cJSON_AddBoolToObject(e, "verified", verified);
                            apply_next_release(e);
                            if (allowed_catalog_entry(e)) cJSON_AddItemToArray(catalog, e);
                            else cJSON_Delete(e);
                        }
                    }
                    cJSON_Delete(rjson);
                }
            }
        }
        unlink(tmp_repo);

        /* The official list could not be read or was refused (the CDN can serve a new catalog with
         * the old signature for a while): its last verified entries stay */
        if (official && !listed) verified_official_entries(stale_cache, catalog);
    }
    cJSON_Delete(repos);

    /* Every repository failed (offline): the last catalog, even old, beats an empty one. With
     * no repository at all the catalog is empty. */
    if (cJSON_GetArraySize(catalog) == 0) {
        if (n_repos == 0) {
            if (stale_cache) cJSON_Delete(stale_cache);
            unlink(cache_path);
            return catalog;
        }
        if (stale_cache) {
            cJSON_Delete(catalog);
            return stale_cache;
        }
        return catalog;
    }
    if (stale_cache) cJSON_Delete(stale_cache);

    char *cat_str = cJSON_PrintUnformatted(catalog);
    if (cat_str) {
        mkdir(HARMONY_PLUGINS_RUN_DIR, 0755);
        (void)atomic_file_write_str(cache_path, cat_str);
        free(cat_str);
    }

    return catalog;
}
