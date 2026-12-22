/* The app runtime of remote plugins (docs/REMOTE_PLUGINS.md "App runtime"): one app at a time,
 * as its own process beside remote_ui, under its own uid with limits, talking over a
 * SOCK_SEQPACKET socket (remote_app_proto.h). It never opens the radio, input or display:
 * remote_ui passes it the keys it asked for, draws its canvas, and relays its gateway messages
 * to the Hub, stamped with its id. Also the Apps picker (status bar menu > Apps). */
#define _GNU_SOURCE
#include "remote_plugin_app.h"
#include "remote_app_proto.h"
#include "remote_plugin.h"
#include "remote_plugin_view.h"
#include "remote_state.h"
#include "remote_rf.h"
#include "remote_ui.h"
#include "remote_fb.h"
#include "remote_i18n.h"
#include "remote_input.h"

#include <dirent.h>
#include <ftw.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define APP_UID_BASE        20000
#define APP_UID_SPAN        10000
#define APP_NICE            10
#define APP_FSIZE_MAX       (4L * 1024 * 1024)  /* a file the app writes: its data and its log */
#define APP_NPROC_MAX       16
#define APP_NOFILE_MAX      32
#define APP_CHECK_MS        3000                /* "--check" before an install */
#define APP_CANVAS_PATH     "/tmp/rplugin.canvas"
#define APP_UID_TABLE       RPLUGIN_DATA_DIR "/.uids"   /* "<id> <uid>" lines, root only */
#define APP_UID_TABLE_MAX   64
#define APP_SPACE_CHECK_MS  2000                /* free space on /data and /tmp while an app runs */
#define APP_DATA_KEEP       (RPLUGIN_DATA_RESERVE / 2)
#define APP_TMP_KEEP        (RPLUGIN_TMP_RESERVE / 2)
#define APP_LIST_MAX        24
#define TX_QUEUE            4

typedef enum { APP_NONE = 0, APP_STARTING, APP_RUNNING, APP_STOPPING } app_phase_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    app_phase_t phase;
    pid_t pid;
    uid_t uid;                    /* its own (app_uid()) */
    int fd;                       /* our end of the socket */
    char id[RF_PLUGIN_ID_MAX + 1];
    rpkg_manifest_t m;
    bool foreground;
    bool paused;
    bool stop_asked;              /* by us: its end is no crash */
    bool failed;                  /* stopped by us for what it did (the storage it filled): a crash */
    uint64_t started_ms, last_msg_ms, paused_ms, stop_ms, space_ms;
    uint16_t *canvas;             /* HNG_CANVAS_BUFFERS images, shared with the app */
    int ready;                    /* the buffer the app finished last, -1 none */
    bool hello;
} s_app = { .fd = -1, .ready = -1 };

static uint8_t s_keys_taken[KEY_CNT / 8 + 1];  /* presses the app (or leaving it) used */

/* ---------------------------------------------------------------- helpers */

/* Each installed app has a uid of its own, the first free one of the range, kept in a table
 * (APP_UID_TABLE): no two apps share a uid, and so neither their data nor their processes.
 * assign: give the id one when it has none. (uid_t)-1 when the table cannot be read or written. */
typedef struct { char id[RF_PLUGIN_ID_MAX + 1]; uid_t uid; } uid_row_t;

/* -1 when the table cannot be read. A line that is not "<id> <uid in the range>" is skipped and
 * logged (the next write drops it): its uid is still not given out while a data folder has it
 * (uid_owns_data()), and its app gets a new uid at its next start, which takes over its files
 * (remote_plugin_app_prepare_data()) */
static int uid_table_read(uid_row_t *rows, int max) {
    FILE *f = fopen(APP_UID_TABLE, "re");
    if (!f) return errno == ENOENT ? 0 : -1;
    int n = 0, lineno = 0;
    char line[128], id[64];
    unsigned u;
    char extra;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '\n' || line[0] == '\0') continue;
        lineno++;
        bool whole = strchr(line, '\n') != NULL;
        if (!whole) { /* the rest of a line too long: skipped with it */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
        }
        if (n >= max || !whole || sscanf(line, "%63s %u %c", id, &u, &extra) != 2 ||
            strlen(id) > RF_PLUGIN_ID_MAX || !rf_plugin_id_valid(id) || u < APP_UID_BASE ||
            u >= APP_UID_BASE + APP_UID_SPAN) {
            printf("[-] Remote apps: %s line %d is damaged, skipped\n", APP_UID_TABLE, lineno);
            continue;
        }
        memcpy(rows[n].id, id, strlen(id) + 1);
        rows[n++].uid = (uid_t)u;
    }
    bool err = ferror(f) != 0;
    fclose(f);
    return err ? -1 : n;
}

/* Whether a folder in the apps' data folder belongs to uid: a uid that still owns data is not
 * free, whatever the table says */
static bool uid_owns_data(uid_t uid) {
    DIR *d = opendir(RPLUGIN_DATA_DIR);
    if (!d) return false;
    bool owns = false;
    struct dirent *e;
    while (!owns && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char p[sizeof(RPLUGIN_DATA_DIR) + 300];
        snprintf(p, sizeof(p), "%s/%s", RPLUGIN_DATA_DIR, e->d_name);
        struct stat st;
        owns = lstat(p, &st) == 0 && st.st_uid == uid;
    }
    closedir(d);
    return owns;
}

static int uid_table_write(const uid_row_t *rows, int n) {
    mkdir(RPLUGIN_DATA_DIR, 0755);
    char tmp[sizeof(APP_UID_TABLE) + 8];
    snprintf(tmp, sizeof(tmp), "%s.new", APP_UID_TABLE);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    FILE *f = fdopen(fd, "w");
    // cppcheck-suppress doubleFree ; fdopen() failed, so fd is still ours to close, once
    if (!f) { close(fd); unlink(tmp); return -1; }
    for (int i = 0; i < n; i++) fprintf(f, "%s %u\n", rows[i].id, (unsigned)rows[i].uid);
    bool ok = fflush(f) == 0 && fsync(fd) == 0;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, APP_UID_TABLE) != 0) { unlink(tmp); return -1; }
    return 0;
}

static uid_t app_uid_lookup(const char *id, bool assign) {
    uid_row_t rows[APP_UID_TABLE_MAX];
    int n = uid_table_read(rows, APP_UID_TABLE_MAX);
    if (n < 0) return (uid_t)-1;
    for (int i = 0; i < n; i++)
        if (strcmp(rows[i].id, id) == 0) return rows[i].uid;
    if (!assign || n >= APP_UID_TABLE_MAX) return (uid_t)-1;
    uid_t uid = APP_UID_BASE;
    for (bool taken = true; taken && uid < APP_UID_BASE + APP_UID_SPAN;) {
        taken = uid_owns_data(uid);
        for (int i = 0; !taken && i < n; i++)
            if (rows[i].uid == uid) taken = true;
        if (taken) uid++;
    }
    if (uid >= APP_UID_BASE + APP_UID_SPAN) return (uid_t)-1;
    snprintf(rows[n].id, sizeof(rows[n].id), "%s", id);
    rows[n].uid = uid;
    return uid_table_write(rows, n + 1) == 0 ? uid : (uid_t)-1;
}

static uid_t app_uid(const char *id) { return app_uid_lookup(id, true); }

uid_t remote_plugin_app_uid(const char *id) { return rf_plugin_id_valid(id) ? app_uid(id) : (uid_t)-1; }

/* The uid of a process, (uid_t)-1 when it is gone or a zombie (what is left of it can do
 * nothing). Weak: the host test tells its fake app's processes apart. */
__attribute__((weak)) uid_t remote_plugin_proc_uid(pid_t pid) {
    char path[48], line[128];
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    FILE *f = fopen(path, "re");
    if (!f) return (uid_t)-1;
    uid_t uid = (uid_t)-1;
    bool zombie = false;
    unsigned u;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "State:", 6) == 0) zombie = strchr(line, 'Z') != NULL;
        else if (sscanf(line, "Uid: %u", &u) == 1) { uid = (uid_t)u; break; }
    }
    fclose(f);
    return zombie ? (uid_t)-1 : uid;
}

/* Sends sig to every process of an app's uid (0: only counts them). A child of the app that
 * left its process group (setsid()) is one of them. Returns how many there were. */
static int uid_signal(uid_t uid, int sig) {
    if (uid < APP_UID_BASE || uid >= APP_UID_BASE + APP_UID_SPAN) return 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    int n = 0;
    pid_t self = getpid();
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 1 || pid == self) continue;
        if (remote_plugin_proc_uid((pid_t)pid) != uid) continue;
        n++;
        if (sig) kill((pid_t)pid, sig);
    }
    closedir(d);
    return n;
}

/* Kills every process of the uid; true when none is left */
static bool uid_kill_all(uid_t uid) {
    for (int round = 0; round < 50; round++) {
        if (uid_signal(uid, SIGKILL) == 0) return true;
        usleep(4000); /* a fork in between shows in the next round; RLIMIT_NPROC bounds them */
    }
    return uid_signal(uid, 0) == 0;
}

static uint64_t app_free_bytes(const char *path) {
    struct statvfs vfs;
    if (statvfs(path, &vfs) != 0) return UINT64_MAX; /* unknown: no reason to stop */
    return (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
}

/* An app being removed: every process of its uid ends, the uid stays its own */
bool remote_plugin_app_kill(const char *id) {
    uid_t uid = app_uid_lookup(id, false);
    return uid == (uid_t)-1 || uid_kill_all(uid);
}

#ifndef RPLUGIN_APP_TMP_DIR /* the apps' HOME; the host test puts it elsewhere */
#define RPLUGIN_APP_TMP_DIR "/tmp"
#endif
static uid_t s_clean_uid;
/* What the uid owns goes, never following a link (a link itself is removed, not its target) */
static int clean_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    if (ftw->level == 0 || st->st_uid != s_clean_uid) return 0;
    if (flag == FTW_DP ? rmdir(path) != 0 : unlink(path) != 0)
        printf("[-] Remote apps: %s of uid %u not removed\n", path, (unsigned)s_clean_uid);
    return 0;
}

/* Everything uid left in the apps' /tmp, before the uid goes to another app */
static void uid_clean_tmp(uid_t uid) {
    s_clean_uid = uid;
    nftw(RPLUGIN_APP_TMP_DIR, clean_entry, 8, FTW_PHYS | FTW_MOUNT | FTW_DEPTH);
}

/* An app removed: its processes end, what it left in /tmp goes, and its uid is free again */
void remote_plugin_app_forget(const char *id) {
    uid_row_t rows[APP_UID_TABLE_MAX];
    int n = uid_table_read(rows, APP_UID_TABLE_MAX);
    for (int i = 0; i < n; i++) {
        if (strcmp(rows[i].id, id) != 0) continue;
        uid_kill_all(rows[i].uid);
        uid_clean_tmp(rows[i].uid);
        rows[i] = rows[--n];
        if (uid_table_write(rows, n) != 0) printf("[-] Remote app %s: uid table not written\n", id);
        return;
    }
}

static void send_ui(const uint8_t *msg, size_t len) {
    if (s_app.fd < 0) return;
    /* never wait on the app: a full queue drops the message */
    if (send(s_app.fd, msg, len, MSG_DONTWAIT | MSG_NOSIGNAL) < 0 && errno != EAGAIN)
        printf("[-] Remote app %s: send failed (%s)\n", s_app.id, strerror(errno));
}

static void send_ui_type(uint8_t type) { send_ui(&type, 1); }

static void report_state(const char *id, uint8_t state) {
    uint8_t p[25] = { 0 };
    p[0] = RF_PLUGIN_OP_APP_STATE;
    p[1] = state;
    memcpy(&p[2], id, strnlen(id, RF_PLUGIN_ID_MAX));
    rf_frame_t f;
    rf_build_frame(&f, g_remote_slot, RF_MSG_PLUGIN_CTRL, ++g_tx_seq, 0, p, sizeof(p));
    rf_send_frame(&f);
}

/* A file's first bytes: a 32-bit little-endian ARM ELF executable */
static bool elf_arm_ok(const char *path) {
    unsigned char h[20];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(h, 1, sizeof(h), f);
    fclose(f);
    return n == sizeof(h) && memcmp(h, "\x7f" "ELF", 4) == 0 && h[4] == 1 /* 32-bit */ && h[5] == 1 /* LE */ &&
           (h[16] == 2 || h[16] == 3) /* EXEC, DYN */ && h[18] == 40 /* EM_ARM */ && h[19] == 0;
}

/* Child side of a start: limits, uid, the inherited descriptors, then the program */
static void child_exec(const char *exe, const char *cwd, uid_t uid, unsigned memory_kb, int sock, int canvas,
                       const char *log_path, char *const envp[], const char *arg) {
    setsid();
    setpriority(PRIO_PROCESS, 0, APP_NICE);
    /* the kernel picks an app first when the remote runs out of memory, never remote_ui */
    int oom = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
    if (oom >= 0) {
        if (write(oom, "1000", 4) != 4) { /* the limits still hold */ }
        close(oom);
    }
    struct rlimit r;
    r.rlim_cur = r.rlim_max = (rlim_t)memory_kb * 1024;
    setrlimit(RLIMIT_AS, &r);
    r.rlim_cur = r.rlim_max = 0;
    setrlimit(RLIMIT_CORE, &r);
    r.rlim_cur = r.rlim_max = APP_FSIZE_MAX;
    setrlimit(RLIMIT_FSIZE, &r);
    r.rlim_cur = r.rlim_max = APP_NPROC_MAX;
    setrlimit(RLIMIT_NPROC, &r);
    r.rlim_cur = r.rlim_max = APP_NOFILE_MAX;
    setrlimit(RLIMIT_NOFILE, &r);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);

    int nul = open("/dev/null", O_RDWR);
    /* a fresh file: whatever an app left at that name in /tmp (a link) is not opened as root */
    if (log_path) unlink(log_path);
    int log = log_path ? open(log_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600) : -1;
    if (log >= 0 && fchown(log, uid, uid) != 0) {
        close(log);
        log = -1;
    }
    int out = log >= 0 ? log : nul;
    if (nul >= 0) dup2(nul, 0);
    if (out >= 0) {
        dup2(out, 1);
        dup2(out, 2);
    }
    /* the socket to fd 3 and the canvas to fd 4, through a free number above both */
    int s = sock >= 0 ? fcntl(sock, F_DUPFD, 10) : -1;
    int c = canvas >= 0 ? fcntl(canvas, F_DUPFD, 10) : -1;
    if ((sock >= 0 && s < 0) || (canvas >= 0 && c < 0)) _exit(126);
    if (s >= 0 && dup2(s, HNG_APP_FD) < 0) _exit(126);
    if (c >= 0 && dup2(c, HNG_CANVAS_FD) < 0) _exit(126);
    for (int fd = 3; fd < 1024; fd++) {
        if ((fd == HNG_APP_FD && s >= 0) || (fd == HNG_CANVAS_FD && c >= 0)) continue;
        close(fd);
    }
    if (s >= 0) fcntl(HNG_APP_FD, F_SETFD, 0);
    if (c >= 0) fcntl(HNG_CANVAS_FD, F_SETFD, 0);

    if (chdir(cwd) != 0) _exit(126);
    if (setgroups(0, NULL) != 0 || setgid(uid) != 0 || setuid(uid) != 0) _exit(126);
    if (getuid() != uid || geteuid() != uid || setuid(0) == 0) _exit(126); /* root must be gone for good */
    char *argv[3] = { (char *)exe, (char *)arg, NULL };
    execve(exe, argv, envp);
    _exit(127);
}

/* ---------------------------------------------------------------- install */

static int install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz);

/* The check of an app before its install. A refused app that was not installed before gives
 * back the uid the check took: 64 refused ids no longer fill the table */
int remote_plugin_app_install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz) {
    bool had_uid = app_uid_lookup(m->id, false) != (uid_t)-1;
    int rc = install_check(dir, m, err, err_sz);
    if (rc && !had_uid) remote_plugin_app_forget(m->id);
    return rc;
}

static int install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz) {
    if (!remote_plugin_api_version()) {
        snprintf(err, err_sz, "apps need the Linux 6.18 system");
        return RF_PLUGIN_ERR_TYPE;
    }
    if (strcmp(m->platform, "v4-time64") != 0) {
        snprintf(err, err_sz, "built for %s", m->platform);
        return RF_PLUGIN_ERR_PLATFORM;
    }
    char exe[256];
    snprintf(exe, sizeof(exe), "%s/%s", dir, m->entrypoint);
    if (!elf_arm_ok(exe)) {
        snprintf(err, err_sz, "%s is not an ARM program", m->entrypoint);
        return RF_PLUGIN_ERR_PLATFORM;
    }
    /* every file readable by the app's uid, the programs in bin/ runnable; nothing writable */
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "chmod -R a+rX,go-w '%s' && chmod a+x '%s'/bin/* 2>/dev/null", dir, dir);
    if (system(cmd) != 0) { /* the check below tells */ }
    /* "--check": the program starts here (its C library, its loader) and exits 0 */
    uid_t uid = app_uid(m->id);
    if (uid == (uid_t)-1 || !uid_kill_all(uid)) {
        snprintf(err, err_sz, "no uid for the app");
        return RF_PLUGIN_ERR_IO;
    }
    char *envp[] = { "PATH=/bin:/usr/bin", "HNG_CHECK=1", NULL };
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, err_sz, "cannot start the check");
        return RF_PLUGIN_ERR_CHECK;
    }
    if (pid == 0) child_exec(exe, dir, uid, m->memory_kb, -1, -1, NULL, envp, "--check");
    int status = 0;
    uint64_t t0 = get_monotonic_ms();
    pid_t w;
    while ((w = waitpid(pid, &status, WNOHANG)) == 0 && ms_since(get_monotonic_ms(), t0) < APP_CHECK_MS) usleep(20000);
    uid_kill_all(uid); /* anything the check started */
    if (w == 0) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        snprintf(err, err_sz, "%s --check did not finish", m->entrypoint);
        return RF_PLUGIN_ERR_CHECK;
    }
    if (w < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(err, err_sz, "%s --check failed (%s %d)", m->entrypoint,
                 WIFSIGNALED(status) ? "signal" : "status", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
        return RF_PLUGIN_ERR_CHECK;
    }
    return 0;
}

static uid_t s_chown_from, s_chown_to;
/* Only what the previous uid of this app owned moves: lchown never follows a link, and a file
 * another uid owns (a hard link to one of root's) stays as it is */
static int chown_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)flag;
    (void)ftw;
    if (st->st_uid == s_chown_from && lchown(path, s_chown_to, s_chown_to) != 0)
        printf("[-] Remote app: %s not given to uid %u\n", path, (unsigned)s_chown_to);
    return 0;
}

void remote_plugin_app_prepare_data(const char *data_dir) {
    const char *id = strrchr(data_dir, '/');
    id = id ? id + 1 : data_dir;
    if (!rf_plugin_id_valid(id)) return;
    uid_t uid = app_uid(id);
    struct stat st;
    if (uid == (uid_t)-1 || lstat(data_dir, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    /* a folder of the app's former uid (before the uid table) */
    if (st.st_uid != uid && st.st_uid >= APP_UID_BASE && st.st_uid < APP_UID_BASE + APP_UID_SPAN) {
        s_chown_from = st.st_uid;
        s_chown_to = uid;
        /* the files before their folder: cut off in the middle, the folder still has the old uid
         * and the next start hands over the rest */
        nftw(data_dir, chown_entry, 8, FTW_PHYS | FTW_MOUNT | FTW_DEPTH);
    }
    if (chown(data_dir, uid, uid) != 0 || chmod(data_dir, 0700) != 0)
        printf("[-] Remote app %s: data folder not given to uid %u\n", id, (unsigned)uid);
}

/* ---------------------------------------------------------------- start and stop */

bool remote_plugin_app_running(const char *id) {
    pthread_mutex_lock(&s_lock);
    bool r = s_app.phase != APP_NONE && (!id || strcmp(id, s_app.id) == 0);
    pthread_mutex_unlock(&s_lock);
    return r;
}

static void canvas_free_locked(void) {
    if (s_app.canvas) munmap(s_app.canvas, HNG_CANVAS_BYTES);
    s_app.canvas = NULL;
    s_app.ready = -1;
    rview_clear();
}

/* After the process is gone */
static void app_cleanup_locked(void) {
    if (s_app.fd >= 0) close(s_app.fd);
    s_app.fd = -1;
    canvas_free_locked();
    s_app.phase = APP_NONE;
    s_app.pid = 0;
    s_app.foreground = false;
    s_app.paused = false;
    s_app.hello = false;
    g_screen_dirty = true;
}

static int launch_locked(const char *id, int entry, const char *args) {
    if (!remote_plugin_api_version()) return RF_PLUGIN_ERR_TYPE;
    if (!rf_plugin_id_valid(id)) return RF_PLUGIN_ERR_BAD_ID;
    if (s_app.phase != APP_NONE) {
        if (strcmp(s_app.id, id) == 0 && s_app.phase != APP_STOPPING) {
            s_app.foreground = true; /* already there: bring it to the front */
            g_screen_dirty = true;
            return 0;
        }
        return RF_PLUGIN_ERR_BUSY;
    }
    char dir[96], data[96], exe[200], err[96];
    snprintf(dir, sizeof(dir), RPLUGIN_APP_DIR "/%s", id);
    snprintf(data, sizeof(data), RPLUGIN_DATA_DIR "/%s", id);
    rpkg_manifest_t m;
    if (rpkg_read_manifest(dir, &m, err, sizeof(err)) != 0 || m.type != RF_PLUGIN_TYPE_APP || strcmp(m.id, id) != 0)
        return RF_PLUGIN_ERR_NOT_FOUND;
    snprintf(exe, sizeof(exe), "%s/%s", dir, m.entrypoint);
    mkdir(RPLUGIN_DATA_DIR, 0755);
    if (mkdir(data, 0700) == 0 || errno == EEXIST) remote_plugin_app_prepare_data(data);

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) return RF_PLUGIN_ERR_IO;
    int canvas = -1;
    if (m.draw == RPKG_DRAW_CANVAS) {
        unlink(APP_CANVAS_PATH);
        canvas = open(APP_CANVAS_PATH, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (canvas >= 0) unlink(APP_CANVAS_PATH); /* only the descriptors keep it */
        void *map = MAP_FAILED;
        if (canvas >= 0 && ftruncate(canvas, HNG_CANVAS_BYTES) == 0)
            map = mmap(NULL, HNG_CANVAS_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, canvas, 0);
        if (map == MAP_FAILED) {
            if (canvas >= 0) close(canvas);
            close(sv[0]);
            close(sv[1]);
            return RF_PLUGIN_ERR_SPACE;
        }
        s_app.canvas = map;
        memset(s_app.canvas, 0, HNG_CANVAS_BYTES);
    }
    static const char *const entries[] = { "apps", "settings", "device", "activity" };
    char e_id[48], e_dir[128], e_lang[24], e_entry[32], e_args[96];
    snprintf(e_id, sizeof(e_id), "HNG_APP_ID=%s", id);
    snprintf(e_dir, sizeof(e_dir), "HNG_DATA_DIR=%s", data);
    snprintf(e_lang, sizeof(e_lang), "HNG_LANG=%s", remote_lang_code(g_language));
    snprintf(e_entry, sizeof(e_entry), "HNG_ENTRY=%s", entries[entry >= 0 && entry < 4 ? entry : 0]);
    snprintf(e_args, sizeof(e_args), "HNG_ARGS=%.80s", args ? args : "");
    char *envp[] = { "PATH=/bin:/usr/bin", "HOME=/tmp", "HNG_APP_FD=3",
                     canvas >= 0 ? "HNG_CANVAS_FD=4" : "HNG_CANVAS_FD=",
                     e_id, e_dir, e_lang, e_entry, e_args, NULL };
    char log_path[64];
    snprintf(log_path, sizeof(log_path), "/tmp/rplugin-%s.log", id);
    uid_t uid = app_uid(id);
    /* no process of the app's uid may be left from before (one that left its group) */
    if (uid == (uid_t)-1 || !uid_kill_all(uid)) {
        printf("[-] Remote app %s: %s\n", id, uid == (uid_t)-1 ? "no uid" : "processes of its uid do not end");
        close(sv[0]);
        close(sv[1]);
        if (canvas >= 0) close(canvas);
        canvas_free_locked();
        return RF_PLUGIN_ERR_BUSY;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        if (canvas >= 0) close(canvas);
        canvas_free_locked();
        return RF_PLUGIN_ERR_IO;
    }
    if (pid == 0) {
        close(sv[0]);
        child_exec(exe, data, uid, m.memory_kb, sv[1], canvas, log_path, envp, NULL);
    }
    close(sv[1]);
    if (canvas >= 0) close(canvas);
    fcntl(sv[0], F_SETFL, fcntl(sv[0], F_GETFL) | O_NONBLOCK);
    s_app.phase = APP_STARTING;
    s_app.pid = pid;
    s_app.uid = uid;
    s_app.space_ms = 0;
    s_app.fd = sv[0];
    snprintf(s_app.id, sizeof(s_app.id), "%s", id);
    s_app.m = m;
    s_app.foreground = true;
    s_app.paused = false;
    s_app.stop_asked = false;
    s_app.failed = false;
    s_app.hello = false;
    s_app.ready = -1;
    rview_clear();
    s_app.started_ms = s_app.last_msg_ms = get_monotonic_ms();
    memset(s_keys_taken, 0, sizeof(s_keys_taken));
    uint8_t start[8] = { HNG_UI_START, HNG_APP_PROTO, HNG_SCREEN_W & 0xFF, HNG_SCREEN_W >> 8,
                         HNG_SCREEN_H & 0xFF, HNG_SCREEN_H >> 8, 1, remote_lang_is_rtl() ? 1 : 0 };
    send_ui(start, sizeof(start));
    printf("[+] Remote app %s started (pid %d, uid %u, %u KB)\n", id, (int)pid, (unsigned)uid, m.memory_kb);
    g_screen_dirty = true;
    return 0;
}

int remote_plugin_app_launch(const char *id, int entry, const char *args, bool from_hub) {
    pthread_mutex_lock(&s_lock);
    int rc = launch_locked(id, entry, args);
    pthread_mutex_unlock(&s_lock);
    if (rc == 0) {
        report_state(id, RF_APP_STATE_RUNNING);
        reset_idle_timer();
    } else if (!from_hub) {
        show_notice(tr(STR_APP_FAILED), 2500);
    }
    return rc;
}

static void stop_locked(void) {
    if (s_app.phase == APP_NONE || s_app.phase == APP_STOPPING) return;
    s_app.stop_asked = true;
    s_app.phase = APP_STOPPING;
    s_app.stop_ms = get_monotonic_ms();
    s_app.foreground = false;
    if (s_app.paused) {
        kill(-s_app.pid, SIGCONT);
        uid_signal(s_app.uid, SIGCONT);
    }
    send_ui_type(HNG_UI_STOP);
    kill(-s_app.pid, SIGTERM);
    g_screen_dirty = true;
}

int remote_plugin_app_stop_id(const char *id) {
    pthread_mutex_lock(&s_lock);
    int rc = 0;
    if (s_app.phase == APP_NONE || (id && strcmp(id, s_app.id) != 0)) rc = RF_PLUGIN_ERR_NOT_FOUND;
    else stop_locked();
    pthread_mutex_unlock(&s_lock);
    return rc;
}

void remote_plugin_app_leave(void) {
    pthread_mutex_lock(&s_lock);
    if (s_app.phase != APP_NONE && s_app.foreground) stop_locked();
    pthread_mutex_unlock(&s_lock);
}

bool remote_plugin_app_foreground(void) {
    pthread_mutex_lock(&s_lock);
    bool fg = s_app.phase != APP_NONE && s_app.phase != APP_STOPPING && s_app.foreground;
    pthread_mutex_unlock(&s_lock);
    return fg;
}

int remote_plugin_app_fd(void) {
    pthread_mutex_lock(&s_lock);
    int fd = s_app.fd;
    pthread_mutex_unlock(&s_lock);
    return fd;
}

/* ---------------------------------------------------------------- keys, touch, drawing */

static unsigned key_class(int code) {
    switch (code) {
        case 103: case 108: case 105: case 106: return RPKG_KEY_DPAD;
        case 28: case 352: return RPKG_KEY_OK;
        case 158: case 174: return RPKG_KEY_BACK;
        case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
        case 512: case 513: case 514: case 515: case 516: case 517: case 518: case 519: case 520: case 521:
            return RPKG_KEY_DIGITS;
        case 207: case 119: case 164: case 167: case 159: case 168: case 128: case 163: case 165:
            return RPKG_KEY_MEDIA;
        case 398: case 399: case 400: case 401: return RPKG_KEY_COLOURS;
        case 402: case 403: case 412: case 104: case 109: return RPKG_KEY_CHANNEL;
        default: return 0;
    }
}

static void send_key_locked(int code, int value) {
    uint16_t rf = linux_to_harmony_rf_key(code);
    uint8_t k[6] = { HNG_UI_KEY, (uint8_t)value, (uint8_t)(code & 0xFF), (uint8_t)(code >> 8),
                     (uint8_t)(rf & 0xFF), (uint8_t)(rf >> 8) };
    send_ui(k, sizeof(k));
}

bool remote_plugin_app_key(int code, int value) {
    if (code < 0 || code >= KEY_CNT) return false;
    pthread_mutex_lock(&s_lock);
    bool fg = s_app.phase != APP_NONE && s_app.phase != APP_STOPPING && s_app.foreground && !s_app.paused;
    bool taken = s_keys_taken[code / 8] & (1u << (code % 8));
    bool used = false;
    static char view_ev[256];
    static uint8_t s_view_taken[KEY_CNT / 8 + 1]; /* pressed keys the view used */
    bool view_taken = s_view_taken[code / 8] & (1u << (code % 8));
    if (value != HNG_KEY_PRESS && view_taken) {
        /* a held arrow keeps moving the focus; the release ends it, sent to no one */
        if (value == HNG_KEY_REPEAT && fg && (code == 103 || code == 108) &&
            rview_key(code, view_ev + 1, sizeof(view_ev) - 1))
            g_screen_dirty = true;
        if (value == HNG_KEY_RELEASE) s_view_taken[code / 8] &= (uint8_t)~(1u << (code % 8));
        used = true;
    } else if (value != HNG_KEY_PRESS) {
        /* a repeat or the release of a press the app or the way out used; a key held when the
         * app started goes on as it began (its release to the Hub) */
        if (taken) {
            if (fg && (key_class(code) & s_app.m.keys)) send_key_locked(code, value);
            if (value == HNG_KEY_RELEASE) s_keys_taken[code / 8] &= (uint8_t)~(1u << (code % 8));
            used = true;
        }
    } else if (fg && s_app.m.draw == RPKG_DRAW_VIEW && rview_key(code, view_ev + 1, sizeof(view_ev) - 1)) {
        /* the view moves its focus and types its PIN itself; the app hears what was picked */
        s_view_taken[code / 8] |= (uint8_t)(1u << (code % 8));
        if (view_ev[1]) {
            view_ev[0] = (char)HNG_UI_VIEW_EVENT;
            send_ui((const uint8_t *)view_ev, strlen(view_ev + 1) + 1);
        }
        g_screen_dirty = true;
        used = true;
    } else if (fg) {
        unsigned cls = key_class(code);
        if (cls & s_app.m.keys) {
            s_keys_taken[code / 8] |= (uint8_t)(1u << (code % 8));
            send_key_locked(code, value);
            used = true;
        } else if (cls == RPKG_KEY_BACK) {
            /* Back (or Exit) the app does not take: leaves it; the press is not sent on */
            s_keys_taken[code / 8] |= (uint8_t)(1u << (code % 8));
            stop_locked();
            used = true;
        }
        /* any other key (volume, power, menu) goes to the Hub as always */
    }
    pthread_mutex_unlock(&s_lock);
    if (used) reset_idle_timer();
    return used;
}

bool remote_plugin_app_touch(int action, int x, int y) {
    pthread_mutex_lock(&s_lock);
    bool fg = s_app.phase != APP_NONE && s_app.phase != APP_STOPPING && s_app.foreground;
    if (fg && !s_app.paused && s_app.m.draw == RPKG_DRAW_VIEW && action == HNG_TOUCH_UP) {
        static char ev[256];
        int r = rview_tap(x, y, ev + 1, sizeof(ev) - 1);
        if (r < 0) {
            /* the back arrow: as the Back key */
            if (s_app.m.keys & RPKG_KEY_BACK) {
                static const char back[] = "\x89{\"event\":\"back\"}";
                send_ui((const uint8_t *)back, sizeof(back) - 1);
            } else {
                stop_locked();
            }
        } else if (r > 0 && ev[1]) {
            ev[0] = (char)HNG_UI_VIEW_EVENT;
            send_ui((const uint8_t *)ev, strlen(ev + 1) + 1);
        }
        g_screen_dirty = true;
    } else if (fg && !s_app.paused && (s_app.m.keys & RPKG_KEY_TOUCH)) {
        uint8_t t[6] = { HNG_UI_TOUCH, (uint8_t)action, (uint8_t)(x & 0xFF), (uint8_t)(x >> 8),
                         (uint8_t)(y & 0xFF), (uint8_t)(y >> 8) };
        send_ui(t, sizeof(t));
    }
    pthread_mutex_unlock(&s_lock);
    return fg; /* in front, the screen belongs to the app: no tap reaches the view under it */
}

void remote_plugin_app_draw(void) {
    pthread_mutex_lock(&s_lock);
    if (s_app.m.draw == RPKG_DRAW_VIEW && rview_active()) {
        rview_draw();
    } else if (s_app.canvas && s_app.ready >= 0) {
        const uint16_t *src = s_app.canvas + (size_t)s_app.ready * HNG_SCREEN_W * HNG_SCREEN_H;
        memcpy(g_backbuffer, src, sizeof(uint16_t) * HNG_SCREEN_W * HNG_SCREEN_H);
        uint8_t done[2] = { HNG_UI_FRAME_DONE, (uint8_t)s_app.ready };
        send_ui(done, sizeof(done));
    } else {
        /* no frame or view yet (starting): the app's name on a plain screen */
        fb_fill_rect(0, 0, FB_WIDTH, FB_HEIGHT, RGB_BG);
        ui_label(12, FB_HEIGHT / 2 - 20, FB_WIDTH - 24, 40, s_app.m.name, &g_font_title, RGB_WHITE, true);
    }
    pthread_mutex_unlock(&s_lock);
}

/* ---------------------------------------------------------------- the Hub */

/* From the app to the Hub: "<id>\0<json>" in RF_MSG_PLUGIN_DATA fragments, sent by a thread so
 * that the main loop (and its watchdog) never waits on the radio */
static pthread_mutex_t s_tx_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_tx_cond = PTHREAD_COND_INITIALIZER;
static struct {
    size_t len;
    uint8_t buf[RF_PLUGIN_ID_MAX + 1 + RF_PLUGIN_MSG_MAX];
} s_txq[TX_QUEUE];
static int s_tx_head, s_tx_count;
static bool s_tx_thread;

static void *tx_worker(void *arg) {
    (void)arg;
    static uint8_t msg_id;
    static uint8_t buf[sizeof(s_txq[0].buf)];
    for (;;) {
        pthread_mutex_lock(&s_tx_lock);
        while (s_tx_count == 0) pthread_cond_wait(&s_tx_cond, &s_tx_lock);
        size_t len = s_txq[s_tx_head].len;
        memcpy(buf, s_txq[s_tx_head].buf, len);
        s_tx_head = (s_tx_head + 1) % TX_QUEUE;
        s_tx_count--;
        pthread_mutex_unlock(&s_tx_lock);
        size_t count = (len + RF_PLUGIN_DATA_BYTES - 1) / RF_PLUGIN_DATA_BYTES;
        if (count == 0 || count > 255) continue;
        uint8_t mid = ++msg_id;
        for (size_t i = 0; i < count; i++) {
            /* a key press waits for no plugin data: hold back while a key is down */
            for (int w = 0; w < 50 && remote_key_held(); w++) usleep(10000);
            uint8_t p[25] = { 0 };
            size_t n = len - i * RF_PLUGIN_DATA_BYTES;
            if (n > RF_PLUGIN_DATA_BYTES) n = RF_PLUGIN_DATA_BYTES;
            p[0] = mid;
            p[1] = (uint8_t)i;
            p[2] = (uint8_t)count;
            p[3] = (uint8_t)n;
            memcpy(&p[4], buf + i * RF_PLUGIN_DATA_BYTES, n);
            rf_frame_t f;
            rf_build_frame(&f, g_remote_slot, RF_MSG_PLUGIN_DATA, ++g_tx_seq, 0, p, sizeof(p));
            rf_send_frame(&f);
            usleep(8000);
        }
    }
    return NULL;
}

static void queue_to_hub(const char *id, const uint8_t *json, size_t len) {
    size_t idl = strlen(id);
    if (len == 0 || idl + 1 + len > sizeof(s_txq[0].buf)) return;
    pthread_mutex_lock(&s_tx_lock);
    if (!s_tx_thread) {
        pthread_t th;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 64 * 1024);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        s_tx_thread = pthread_create(&th, &a, tx_worker, NULL) == 0;
        pthread_attr_destroy(&a);
    }
    if (s_tx_thread && s_tx_count < TX_QUEUE) {
        int slot = (s_tx_head + s_tx_count) % TX_QUEUE;
        memcpy(s_txq[slot].buf, id, idl);
        s_txq[slot].buf[idl] = '\0';
        memcpy(s_txq[slot].buf + idl + 1, json, len);
        s_txq[slot].len = idl + 1 + len;
        s_tx_count++;
        pthread_cond_signal(&s_tx_cond);
    } else {
        printf("[-] Remote app %s: gateway queue full, message dropped\n", id);
    }
    pthread_mutex_unlock(&s_tx_lock);
}

/* From the Hub: fragments of "<id>\0<json>" (RF thread) */
static struct {
    uint8_t msg_id, count, got, have[32];
    size_t len;
    uint64_t last_ms;
    uint8_t buf[RF_PLUGIN_ID_MAX + 1 + RF_PLUGIN_MSG_MAX];
} s_rx;

void remote_plugin_app_rf_data(const rf_frame_t *f) {
    uint8_t mid = f->payload[0], idx = f->payload[1], count = f->payload[2], len = f->payload[3];
    size_t max_frags = (sizeof(s_rx.buf) + RF_PLUGIN_DATA_BYTES - 1) / RF_PLUGIN_DATA_BYTES;
    if (count == 0 || count > max_frags || idx >= count || len == 0 || len > RF_PLUGIN_DATA_BYTES) return;
    uint64_t now = get_monotonic_ms();
    if (s_rx.msg_id != mid || s_rx.count != count || ms_since(now, s_rx.last_ms) > 5000) {
        memset(&s_rx, 0, offsetof(__typeof__(s_rx), buf));
        s_rx.msg_id = mid;
        s_rx.count = count;
    }
    s_rx.last_ms = now;
    if (s_rx.have[idx / 8] & (1u << (idx % 8))) return;
    size_t off = (size_t)idx * RF_PLUGIN_DATA_BYTES;
    if (off + len > sizeof(s_rx.buf)) return;
    memcpy(s_rx.buf + off, &f->payload[4], len);
    s_rx.have[idx / 8] |= (uint8_t)(1u << (idx % 8));
    s_rx.got++;
    if (idx + 1 == count) s_rx.len = off + len;
    if (s_rx.got != count || !s_rx.len) return;
    s_rx.count = 0;
    s_rx.got = 0;
    size_t idl = strnlen((const char *)s_rx.buf, RF_PLUGIN_ID_MAX + 1);
    if (idl > RF_PLUGIN_ID_MAX || idl + 1 >= s_rx.len) return;
    static uint8_t msg[HNG_MSG_MAX];
    size_t jl = s_rx.len - idl - 1;
    if (jl + 1 > sizeof(msg)) return;
    pthread_mutex_lock(&s_lock);
    if (s_app.phase == APP_RUNNING && strcmp((const char *)s_rx.buf, s_app.id) == 0 && !s_app.paused) {
        msg[0] = HNG_UI_HUB;
        memcpy(msg + 1, s_rx.buf + idl + 1, jl);
        send_ui(msg, jl + 1);
    }
    pthread_mutex_unlock(&s_lock);
}

/* ---------------------------------------------------------------- main loop */

static void read_app_locked(void) {
    static uint8_t msg[HNG_MSG_MAX + 1];
    for (int i = 0; i < 64 && s_app.fd >= 0; i++) {
        ssize_t n = recv(s_app.fd, msg, sizeof(msg), MSG_DONTWAIT);
        if (n == 0) { /* the app closed its end: it is going */
            close(s_app.fd);
            s_app.fd = -1;
            return;
        }
        if (n < 0) return;
        if ((size_t)n > HNG_MSG_MAX) continue; /* too large: dropped (a SEQPACKET truncates) */
        s_app.last_msg_ms = get_monotonic_ms();
        switch (msg[0]) {
            case HNG_APP_HELLO:
                s_app.hello = true;
                if (s_app.phase == APP_STARTING) s_app.phase = APP_RUNNING;
                break;
            case HNG_APP_FRAME:
                if (n >= 2 && msg[1] < HNG_CANVAS_BUFFERS && s_app.canvas) {
                    s_app.ready = msg[1];
                    if (s_app.foreground && !s_app.paused) g_screen_dirty = true;
                }
                break;
            case HNG_APP_HUB:
                if (n > 1 && s_app.phase == APP_RUNNING) queue_to_hub(s_app.id, msg + 1, (size_t)n - 1);
                break;
            case HNG_APP_EXIT:
                stop_locked();
                break;
            case HNG_APP_VIEW:
                if (n > 1 && s_app.m.draw == RPKG_DRAW_VIEW) {
                    char dir[96];
                    snprintf(dir, sizeof(dir), "%s/%s", RPLUGIN_APP_DIR, s_app.id);
                    if (rview_set(dir, remote_lang_code(g_language), (const char *)msg + 1, (size_t)n - 1) &&
                        s_app.foreground && !s_app.paused)
                        g_screen_dirty = true;
                }
                break;
            default: /* HNG_APP_PING */
                break;
        }
    }
}

void remote_plugin_app_tick(void) {
    char ended_id[RF_PLUGIN_ID_MAX + 1] = "";
    uint8_t ended_state = RF_APP_STATE_STOPPED;
    pthread_mutex_lock(&s_lock);
    if (s_app.phase != APP_NONE) {
        uint64_t now = get_monotonic_ms();
        read_app_locked();
        /* the screen went off: pause; on: continue */
        if (!s_app.paused && !g_screen_on && s_app.phase != APP_STOPPING) {
            send_ui_type(HNG_UI_PAUSE);
            kill(-s_app.pid, SIGSTOP);
            uid_signal(s_app.uid, SIGSTOP); /* those that left its group too */
            s_app.paused = true;
            s_app.paused_ms = now;
        } else if (s_app.paused && g_screen_on) {
            kill(-s_app.pid, SIGCONT);
            uid_signal(s_app.uid, SIGCONT);
            s_app.paused = false;
            s_app.last_msg_ms = now;
            send_ui_type(HNG_UI_RESUME);
        }
        if (s_app.paused && ms_since(now, s_app.paused_ms) > HNG_PAUSED_MAX_MS) stop_locked();
        /* an app fills neither /data (the remote's settings and themes) nor /tmp (transfers):
         * RLIMIT_FSIZE bounds one file, not how many */
        if (s_app.phase != APP_STOPPING && (!s_app.space_ms || ms_since(now, s_app.space_ms) >= APP_SPACE_CHECK_MS)) {
            s_app.space_ms = now;
            uint64_t data_free = app_free_bytes("/data"), tmp_free = app_free_bytes("/tmp");
            if (data_free < APP_DATA_KEEP || tmp_free < APP_TMP_KEEP) {
                printf("[-] Remote app %s: stopped, %s has %llu KB free\n", s_app.id,
                       data_free < APP_DATA_KEEP ? "/data" : "/tmp",
                       (unsigned long long)((data_free < APP_DATA_KEEP ? data_free : tmp_free) / 1024));
                stop_locked();
                s_app.failed = true; /* the user sees it fail, the log says why */
            }
        }
        /* silent too long: hung */
        if (!s_app.paused && s_app.phase != APP_STOPPING &&
            ms_since(now, s_app.last_msg_ms) > HNG_HEARTBEAT_TIMEOUT_MS) {
            printf("[-] Remote app %s: no message for %d s, stopped\n", s_app.id, HNG_HEARTBEAT_TIMEOUT_MS / 1000);
            s_app.stop_asked = false; /* counts as a crash */
            kill(-s_app.pid, SIGKILL);
            s_app.phase = APP_STOPPING;
            s_app.stop_ms = now;
        }
        if (s_app.phase == APP_STOPPING && ms_since(now, s_app.stop_ms) > HNG_STOP_GRACE_MS) {
            kill(-s_app.pid, SIGKILL);
            uid_signal(s_app.uid, SIGKILL);
        }
        int status = 0;
        pid_t w = waitpid(s_app.pid, &status, WNOHANG);
        if (w == s_app.pid || (w < 0 && errno == ECHILD)) {
            kill(-s_app.pid, SIGKILL); /* anything it started, */
            if (!uid_kill_all(s_app.uid))  /* also what left its group */
                printf("[-] Remote app %s: processes of uid %u do not end\n", s_app.id, (unsigned)s_app.uid);
            bool crashed = s_app.failed ||
                           (!s_app.stop_asked && !(w == s_app.pid && WIFEXITED(status) && WEXITSTATUS(status) == 0));
            printf("[*] Remote app %s ended (%s %d)\n", s_app.id, WIFSIGNALED(status) ? "signal" : "status",
                   WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
            snprintf(ended_id, sizeof(ended_id), "%s", s_app.id);
            ended_state = crashed ? RF_APP_STATE_CRASHED : RF_APP_STATE_STOPPED;
            app_cleanup_locked();
        }
    }
    pthread_mutex_unlock(&s_lock);
    if (ended_id[0]) {
        report_state(ended_id, ended_state);
        if (ended_state == RF_APP_STATE_CRASHED) show_notice(tr(STR_APP_FAILED), 2500);
        g_screen_dirty = true;
    }
}

/* ---------------------------------------------------------------- the Apps picker */

typedef struct {
    char id[RF_PLUGIN_ID_MAX + 1];
    char name[RPKG_NAME_MAX * 4 + 1];
    bool activity; /* opens as a page of the running activity (entry "activity") */
} app_entry_t;

static struct {
    bool open;
    int sel;
    int n;
    app_entry_t apps[APP_LIST_MAX];
} s_pick;

/* The apps of the picker: those with the "apps" entry, and while an activity runs those with
 * the "activity" entry, first (they open with that activity) */
static int scan_apps(app_entry_t *out, int max) {
    int n = 0;
    bool in_activity = remote_activity_running();
    DIR *d = opendir(RPLUGIN_APP_DIR);
    struct dirent *e;
    while (d && n < max && (e = readdir(d)) != NULL) {
        if (!rf_plugin_id_valid(e->d_name)) continue;
        char dir[96], err[64];
        rpkg_manifest_t m;
        snprintf(dir, sizeof(dir), RPLUGIN_APP_DIR "/%.16s", e->d_name);
        if (rpkg_read_manifest(dir, &m, err, sizeof(err)) != 0 || m.type != RF_PLUGIN_TYPE_APP ||
            strcmp(m.id, e->d_name) != 0) continue;
        bool act = in_activity && (m.entries & RPKG_ENTRY_ACTIVITY);
        if (!act && !(m.entries & RPKG_ENTRY_APPS)) continue;
        if (out) {
            int at = n;
            if (act) { /* after the other activity pages, before the plain apps */
                at = 0;
                while (at < n && out[at].activity) at++;
                memmove(&out[at + 1], &out[at], sizeof(out[0]) * (size_t)(n - at));
            }
            snprintf(out[at].id, sizeof(out[at].id), "%s", m.id);
            snprintf(out[at].name, sizeof(out[at].name), "%s", m.name);
            out[at].activity = act;
        }
        n++;
    }
    if (d) closedir(d);
    return n;
}

int remote_plugin_app_count(void) {
    static uint64_t s_at;
    static int s_n;
    uint64_t now = get_monotonic_ms();
    if (!remote_plugin_api_version()) return 0;
    static bool s_in_activity;
    bool in_activity = remote_activity_running();
    if (s_at == 0 || ms_since(now, s_at) > 5000 || in_activity != s_in_activity) {
        s_n = scan_apps(NULL, APP_LIST_MAX);
        s_at = now;
        s_in_activity = in_activity;
    }
    return s_n;
}

void ui_apps_open(void) {
    s_pick.n = scan_apps(s_pick.apps, APP_LIST_MAX);
    s_pick.sel = 0;
    s_pick.open = true;
    g_screen_dirty = true;
}

void ui_apps_close(void) {
    s_pick.open = false;
    g_screen_dirty = true;
}

bool ui_apps_active(void) { return s_pick.open; }

#define PICK_ROW_H 44
#define PICK_Y (UI_CONTENT_Y + 36)

void render_apps(void) {
    ui_panel_heading(tr(STR_APPS));
    if (s_pick.n == 0) {
        ui_label(12, PICK_Y + 8, FB_WIDTH - 24, 30, tr(STR_APPS_NONE), &g_font_main, RGB_TEXT_MUTED, false);
        return;
    }
    for (int i = 0; i < s_pick.n; i++) {
        int y = PICK_Y + i * PICK_ROW_H;
        if (y + PICK_ROW_H > FB_HEIGHT) break;
        ui_cell(8, y + 2, FB_WIDTH - 16, PICK_ROW_H - 4, i == s_pick.sel,
                ui_panel_pressed(8, y + 2, FB_WIDTH - 16, PICK_ROW_H - 4));
        ui_label(18, y + 2, FB_WIDTH - 36, PICK_ROW_H - 4, s_pick.apps[i].name, &g_font_title, RGB_WHITE, false);
    }
}

static void pick(int i) {
    if (i < 0 || i >= s_pick.n) return;
    char id[RF_PLUGIN_ID_MAX + 1];
    snprintf(id, sizeof(id), "%s", s_pick.apps[i].id);
    s_pick.open = false;
    if (s_pick.apps[i].activity) /* HNG_ENTRY "activity", HNG_ARGS the activity's id */
        remote_plugin_app_launch(id, RF_PLUGIN_ENTRY_ACTIVITY, g_active_activity_id, false);
    else
        remote_plugin_app_launch(id, RF_PLUGIN_ENTRY_APPS, NULL, false);
}

bool ui_apps_handle_key(int code) {
    switch (code) {
        case 103: case 78:
            if (s_pick.n) s_pick.sel = (s_pick.sel + s_pick.n - 1) % s_pick.n;
            break;
        case 108: case 74:
            if (s_pick.n) s_pick.sel = (s_pick.sel + 1) % s_pick.n;
            break;
        case 28: case 352: case 148:
            pick(s_pick.sel);
            break;
        case 158: case 149: case 202: case 174: /* Back, Light Off, Plug On, Exit */
            ui_apps_close();
            break;
        default:
            return false;
    }
    g_screen_dirty = true;
    render_screen();
    return true;
}

void ui_apps_handle_tap(int x, int y) {
    if (y >= UI_CONTENT_Y && y < PICK_Y && x < FB_WIDTH / 2) {
        ui_apps_close(); /* the back button of the heading */
    } else if (y >= PICK_Y) {
        int i = (y - PICK_Y) / PICK_ROW_H;
        if (i < s_pick.n && x >= 8 && x < FB_WIDTH - 8) {
            s_pick.sel = i;
            pick(i);
        }
    }
    render_screen();
}

/* The Hub asks to open an app (RF_PLUGIN_OP_PROMPT, "this device has no paired host"): the
 * picker opens on it; the user decides */
int remote_plugin_app_prompt(const char *id, int reason) {
    (void)reason;
    if (!remote_plugin_api_version()) return RF_PLUGIN_ERR_TYPE;
    ui_apps_open();
    for (int i = 0; i < s_pick.n; i++) {
        if (strcmp(s_pick.apps[i].id, id) == 0) {
            s_pick.sel = i;
            reset_idle_timer();
            return 0;
        }
    }
    ui_apps_close();
    return RF_PLUGIN_ERR_NOT_FOUND;
}
