/* The app runtime on the remote (payload/source/remote/remote_plugin_app.c), with a real app:
 * this test binary, started by remote_ui's own launch code (fork, limits, fd 3 and 4, the
 * environment, the working directory). The uid switch is wrapped (the test does not run as
 * root: the child records the uid it would run as); everything else is real.
 *
 * As the app (HNG_APP_ID set) it says hello, pings, and writes every message it gets to
 * events.log in its data folder; HNG_ARGS picks a way to end. The test checks:
 *   - the start: the environment, fd 3 a SOCK_SEQPACKET socket, the canvas on fd 4, the start
 *     message, its own data folder as the working directory, "running" reported to the Hub
 *   - keys: the classes the manifest takes are sent (press, repeat, release), others go to the
 *     Hub; Back the app does not take leaves it; a key held from before the start is not sent
 *   - touch only with the "touch" key class
 *   - the screen off pauses the app (SIGSTOP after HNG_UI_PAUSE), on resumes it
 *   - stop: HNG_UI_STOP, the app exits, "stopped" reported; an app that exits on its own with an
 *     error is "crashed"; an app that says exit is stopped
 *   - one app at a time, and an unknown id is refused
 *   - a child of the app that left its process group (setsid()) ends with the app
 *   - every app its own uid: ids that shared one under the old hash ("a34", "qay") do not
 *   - an app that leaves too little room on /data or /tmp is stopped
 *   - its limits as the app sees them (oom_score_adj 1000, RLIMIT_AS), a process of its uid left
 *     from before ends at the start, a former uid's data folder is handed over files first
 *   - the uid table: a refused install gives its row back, a damaged table gives out no uid,
 *     a uid owning a data folder is skipped, a removal takes the data, the log and then the row */
#define _GNU_SOURCE /* nftw(), struct FTW */
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>

#include "rf_proto.h"
#include "remote_app_proto.h"
#include "remote_plugin.h"
#include "remote_plugin_app.h"
#include "remote_state.h"
#include "remote_ui.h"

#ifndef TEST_ROOT
#error "build with -DTEST_ROOT=\"/tmp/...\" and the RPLUGIN_*_DIR inside it"
#endif

static int failed;
#define CHECK(c, what) do { if (c) printf("  PASS %s\n", what); else { printf("  FAIL %s (line %d)\n", what, __LINE__); failed++; } } while (0)

/* ---------------------------------------------------------------- wraps */

int __real_uname(struct utsname *u);
int __wrap_uname(struct utsname *u) {
    int rc = __real_uname(u);
    if (rc == 0) snprintf(u->release, sizeof(u->release), "6.18.0-harmony");
    return rc;
}

#define SENT_MAX 64
static rf_frame_t s_sent[SENT_MAX];
static int s_nsent;
void __wrap_rf_send_frame(const rf_frame_t *f) {
    if (s_nsent < SENT_MAX) s_sent[s_nsent++] = *f;
}

/* the child's uid switch: what the app's uid would be, without root */
static uid_t s_child_uid = (uid_t)-1;
uid_t __real_getuid(void);
uid_t __real_geteuid(void);
int __wrap_setgroups(size_t n, const gid_t *g) { (void)n; (void)g; return 0; }
int __wrap_setgid(gid_t g) { (void)g; return 0; }
int __wrap_setuid(uid_t u) {
    if (u == 0) { errno = EPERM; return -1; } /* root is gone for good */
    s_child_uid = u;
    FILE *f = fopen(TEST_ROOT "/child_uid", "w"); /* the child's memory is gone after its exec */
    if (f) { fprintf(f, "%u\n", (unsigned)u); fclose(f); }
    return 0;
}
uid_t __wrap_getuid(void) { return s_child_uid != (uid_t)-1 ? s_child_uid : __real_getuid(); }
uid_t __wrap_geteuid(void) { return s_child_uid != (uid_t)-1 ? s_child_uid : __real_geteuid(); }
int __wrap_fchown(int fd, uid_t u, gid_t g) { (void)fd; (void)u; (void)g; return 0; }
/* the data folder handed to the app's uid: recorded */
static uid_t s_data_uid = (uid_t)-1;
int __wrap_chown(const char *path, uid_t u, gid_t g) { (void)path; (void)g; s_data_uid = u; return 0; }

/* The hand-over of a data folder from an app's former uid, without root: lstat() and the walk
 * show what the test's own user owns as the former uid s_fake_from (a file named "rootfile"
 * excepted, as another uid's), and lchown() records what it is asked, in order */
static uid_t s_me = (uid_t)-1, s_fake_from = (uid_t)-1;
static uid_t s_orphan_uid = (uid_t)-1; /* the owner lstat() gives a folder named "orphan" */
static char s_lchowned[2048];
static uid_t s_lchown_to = (uid_t)-1;
int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st) {
    int r = __real_lstat(path, st);
    if (r == 0 && s_fake_from != (uid_t)-1 && st->st_uid == s_me) st->st_uid = s_fake_from;
    if (r == 0 && s_orphan_uid != (uid_t)-1 && strstr(path, "/plugin-data/orphan")) st->st_uid = s_orphan_uid;
    return r;
}
int __wrap_lchown(const char *path, uid_t u, gid_t g) {
    (void)g;
    const char *rel = strstr(path, "/plugin-data/");
    size_t n = strlen(s_lchowned);
    snprintf(s_lchowned + n, sizeof(s_lchowned) - n, "%s;", rel ? rel + 13 : path);
    s_lchown_to = u;
    return 0;
}
typedef int (*nftw_fn)(const char *, const struct stat *, int, struct FTW *);
static nftw_fn s_walk_fn;
static int fake_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    struct stat f = *st;
    if (s_fake_from != (uid_t)-1 && f.st_uid == s_me && !strstr(path, "rootfile")) f.st_uid = s_fake_from;
    return s_walk_fn(path, &f, flag, ftw);
}
int __real_nftw(const char *dir, nftw_fn fn, int fds, int flags);
int __wrap_nftw(const char *dir, nftw_fn fn, int fds, int flags) {
    s_walk_fn = fn;
    return __real_nftw(dir, fake_entry, fds, flags);
}

/* RLIMIT_NPROC counts the processes of the real uid, here the test's user with its others: the
 * app's limit of 16 is left out (the other limits are set). Under ASan the shadow mapping needs
 * terabytes of virtual address space, so RLIMIT_AS is also skipped there. */
int __real_setrlimit(int res, const struct rlimit *r);
int __wrap_setrlimit(int res, const struct rlimit *r) {
    if (res == RLIMIT_NPROC) return 0;
#if defined(__SANITIZE_ADDRESS__)
    if (res == RLIMIT_AS) return 0;
#endif
    return __real_setrlimit(res, r);
}

/* the free space the runtime sees: real, or almost none */
static bool s_space_low;
int __real_statvfs(const char *path, struct statvfs *v);
int __wrap_statvfs(const char *path, struct statvfs *v) {
    int rc = __real_statvfs(path, v);
    if (rc == 0 && s_space_low) v->f_bavail = 0;
    return rc;
}

/* The fake app's processes run as the test's user: those with the test's data folder in their
 * environment count as the uid the child switched to */
static uid_t s_child_uid_seen(void);
uid_t remote_plugin_proc_uid(pid_t pid) {
    char path[64], env[4096], st[256];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return (uid_t)-1;
    size_t n = fread(st, 1, sizeof(st) - 1, f);
    fclose(f);
    st[n] = '\0';
    const char *close_paren = strrchr(st, ')');
    if (!close_paren || close_paren[1] != ' ' || close_paren[2] == 'Z') return (uid_t)-1;
    snprintf(path, sizeof(path), "/proc/%d/environ", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return (uid_t)-1;
    ssize_t len = read(fd, env, sizeof(env) - 1);
    close(fd);
    if (len <= 0) return (uid_t)-1;
    for (ssize_t i = 0; i < len; i++) if (!env[i]) env[i] = '\n';
    env[len] = '\0';
    return strstr(env, "HNG_DATA_DIR=" RPLUGIN_DATA_DIR "/") ? s_child_uid_seen() : (uid_t)-1;
}

/* a process that is gone, or a zombie */
static bool gone(pid_t pid) {
    char path[64], st[256];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return true;
    size_t n = fread(st, 1, sizeof(st) - 1, f);
    fclose(f);
    st[n] = '\0';
    const char *p = strrchr(st, ')');
    return p && p[1] == ' ' && p[2] == 'Z';
}

/* ---------------------------------------------------------------- the app */

static void app_log(const char *line) {
    FILE *f = fopen("events.log", "a");
    if (!f) return;
    fprintf(f, "%s\n", line);
    fclose(f);
}

static int app_main(void) {
    char line[256];
    const char *args = getenv("HNG_ARGS");
    struct stat st;
    int type = 0;
    socklen_t tl = sizeof(type);
    char cwd[256] = "";
    if (!getcwd(cwd, sizeof(cwd))) cwd[0] = '\0';
    snprintf(line, sizeof(line), "env id=%s lang=%s entry=%s fd=%s canvas=%s cwd=%s",
             getenv("HNG_APP_ID"), getenv("HNG_LANG"), getenv("HNG_ENTRY"), getenv("HNG_APP_FD"),
             getenv("HNG_CANVAS_FD"), cwd);
    app_log(line);
    bool seq = getsockopt(HNG_APP_FD, SOL_SOCKET, SO_TYPE, &type, &tl) == 0 && type == SOCK_SEQPACKET;
    bool canvas = fstat(HNG_CANVAS_FD, &st) == 0 && st.st_size == HNG_CANVAS_BYTES;
    int open_fds = 0;
    for (int fd = 0; fd < 64; fd++) open_fds += fcntl(fd, F_GETFD) != -1;
    snprintf(line, sizeof(line), "fds seq=%d canvas=%d open=%d", seq, canvas, open_fds);
    app_log(line);
    /* the limits it got: its address space, and the kernel's first pick when memory runs out */
    struct rlimit as;
    char oom[16] = "?";
    int ofd = open("/proc/self/oom_score_adj", O_RDONLY);
    if (ofd >= 0) {
        ssize_t on = read(ofd, oom, sizeof(oom) - 1);
        oom[on > 0 ? on : 0] = '\0';
        oom[strcspn(oom, "\n")] = '\0';
        close(ofd);
    }
    if (getrlimit(RLIMIT_AS, &as) != 0) as.rlim_cur = 0;
    snprintf(line, sizeof(line), "limits as=%s oom=%s", as.rlim_cur == RLIM_INFINITY ? "none" : "set", oom);
    app_log(line);

    uint8_t hello[2] = { HNG_APP_HELLO, HNG_APP_PROTO };
    send(HNG_APP_FD, hello, 2, MSG_NOSIGNAL);
    if (args && strcmp(args, "crash") == 0) { usleep(300000); return 3; }
    if (args && strcmp(args, "escape") == 0) {
        /* a child that leaves the app's process group and stays */
        pid_t c = fork();
        if (c == 0) {
            setsid();
            signal(SIGTERM, SIG_IGN);
            FILE *pf = fopen(TEST_ROOT "/escaped.pid", "w");
            if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }
            for (;;) pause();
        }
    }
    if (args && strcmp(args, "exit") == 0) {
        usleep(300000);
        uint8_t bye = HNG_APP_EXIT;
        send(HNG_APP_FD, &bye, 1, MSG_NOSIGNAL);
    }
    signal(SIGTERM, SIG_IGN); /* ends on HNG_UI_STOP itself (SIGTERM comes too) */
    struct timespec last;
    clock_gettime(CLOCK_MONOTONIC, &last);
    for (;;) {
        struct pollfd p = { HNG_APP_FD, POLLIN, 0 };
        int r = poll(&p, 1, 200);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000 >= 400) {
            uint8_t ping = HNG_APP_PING;
            send(HNG_APP_FD, &ping, 1, MSG_NOSIGNAL);
            last = now;
        }
        if (r <= 0) continue;
        uint8_t m[HNG_MSG_MAX];
        ssize_t n = recv(HNG_APP_FD, m, sizeof(m), 0);
        if (n <= 0) return 0;
        int o = snprintf(line, sizeof(line), "msg");
        for (ssize_t i = 0; i < n && i < 8; i++) o += snprintf(line + o, sizeof(line) - (size_t)o, " %02x", m[i]);
        app_log(line);
        if (m[0] == HNG_UI_STOP) return 0;
    }
}

/* ---------------------------------------------------------------- the test */

/* The uid table as text */
static const char *uid_table(void) {
    static char buf[2048];
    FILE *f = fopen(RPLUGIN_DATA_DIR "/.uids", "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static void put(const char *path, const char *text) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        mkdir(tmp, 0755);
        *p = '/';
    }
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

static char s_log[8192];
static const char *events(void) {
    FILE *f = fopen(RPLUGIN_DATA_DIR "/game/events.log", "r");
    s_log[0] = '\0';
    if (!f) return s_log;
    size_t n = fread(s_log, 1, sizeof(s_log) - 1, f);
    fclose(f);
    s_log[n] = '\0';
    return s_log;
}

static void clear_events(void) { unlink(RPLUGIN_DATA_DIR "/game/events.log"); }

/* runs the main loop's part until cond or ms */
#define RUN_UNTIL(cond, ms) do { \
    for (int _i = 0; _i < (ms) / 20 && !(cond); _i++) { remote_plugin_app_tick(); usleep(20000); } \
    remote_plugin_app_tick(); \
} while (0)

static int last_state(const char *id) {
    for (int i = s_nsent - 1; i >= 0; i--) {
        const rf_frame_t *f = &s_sent[i];
        if (f->msg_type == RF_MSG_PLUGIN_CTRL && f->payload[0] == RF_PLUGIN_OP_APP_STATE &&
            strncmp((const char *)&f->payload[2], id, RF_PLUGIN_ID_MAX) == 0)
            return f->payload[1];
    }
    return -1;
}

static void manifest(const char *keys) {
    char m[700], self[512];
    snprintf(m, sizeof(m),
             "{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"game\",\"name\":\"Game\",\"version\":\"1.0.0\","
             "\"platform\":\"v4-time64\",\"libc\":\"static\",\"entrypoint\":\"bin/app\",\"draw\":\"canvas\","
             "\"entries\":[\"apps\"],\"keys\":[%s],\"memory_kb\":16384,\"permissions\":[]}",
             keys);
    put(RPLUGIN_APP_DIR "/game/manifest.json", m);
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n <= 0) { perror("readlink"); exit(2); }
    self[n] = '\0';
    unlink(RPLUGIN_APP_DIR "/game/bin/app");
    mkdir(RPLUGIN_APP_DIR "/game/bin", 0755);
    if (symlink(self, RPLUGIN_APP_DIR "/game/bin/app") != 0) { perror("symlink"); exit(2); }
}

static bool has(const char *s) { return strstr(events(), s) != NULL; }

/* the uid the child switched to before it ran the app */
static uid_t s_child_uid_seen(void) {
    unsigned u = 0;
    FILE *f = fopen(TEST_ROOT "/child_uid", "r");
    if (!f) return (uid_t)-1;
    int ok = fscanf(f, "%u", &u);
    fclose(f);
    return ok == 1 ? (uid_t)u : (uid_t)-1;
}

int main(void) {
    if (getenv("HNG_APP_ID")) return app_main();

    if (system("rm -rf '" TEST_ROOT "'") != 0) { /* nothing to remove */ }
    manifest("\"dpad\",\"ok\"");
    g_screen_on = true;
    g_remote_slot = 1;

    /* a remote driven by its hard keys only reaches the apps through Settings */
    g_current_view = VIEW_SETTINGS;
    g_settings_subview = SETTINGS_VIEW_CATEGORIES;
    CHECK(settings_category_count() == 7 && get_settings_sub_count() == 7, "with an app installed, Settings has an Apps row");
    execute_settings_action(SETTINGS_CATEGORY_APPS);
    CHECK(ui_apps_active() && g_current_view == VIEW_SETTINGS && g_settings_subview == SETTINGS_VIEW_CATEGORIES,
          "the Apps row opens the picker over Settings");
    CHECK(ui_apps_handle_key(149) && !ui_apps_active(), "Light Off closes the picker, back to Settings");
    execute_settings_action(SETTINGS_CATEGORY_APPS);
    CHECK(ui_apps_handle_key(148) && !ui_apps_active() && remote_plugin_app_running("game"),
          "Light On starts the chosen app");
    CHECK(remote_plugin_app_stop_id("game") == 0, "stopped again");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    clear_events();
    s_nsent = 0;

    /* the start */
    CHECK(remote_plugin_app_launch("nothing", 0, NULL, true) == RF_PLUGIN_ERR_NOT_FOUND, "an unknown app is refused");
    CHECK(remote_plugin_app_launch("Bad/Id", 0, NULL, true) == RF_PLUGIN_ERR_BAD_ID, "a bad id is refused");
    CHECK(remote_plugin_app_key(KEY_LEFT, HNG_KEY_PRESS) == false, "no app: keys are not taken");
    CHECK(remote_plugin_app_launch("game", 0, NULL, true) == 0, "the app starts");
    CHECK(remote_plugin_app_running("game") && remote_plugin_app_foreground(), "it runs, in front");
    CHECK(last_state("game") == RF_APP_STATE_RUNNING, "running is reported to the Hub");
    CHECK(remote_plugin_app_launch("other", 0, NULL, true) == RF_PLUGIN_ERR_BUSY, "another app does not start meanwhile");
    CHECK(remote_plugin_app_launch("game", 0, NULL, true) == 0, "starting it again brings it to the front");
    RUN_UNTIL(has("msg 81"), 3000);
    CHECK(has("env id=game lang=") && has("entry=apps fd=3 canvas=4 cwd=" RPLUGIN_DATA_DIR "/game"),
          "the environment, and its data folder as the working directory");
    CHECK(s_data_uid >= 20000 && s_data_uid < 30000 && s_data_uid == s_child_uid_seen(),
          "its data folder is given to the app's own uid, the uid it runs as");
    CHECK(has("fds seq=1 canvas=1 open=5"), "fd 3 a SOCK_SEQPACKET socket, the canvas on fd 4, nothing else open");
    CHECK(has("oom=1000"), "the app is the kernel's first pick when memory runs out (oom_score_adj 1000)");
#if !defined(__SANITIZE_ADDRESS__)
    CHECK(has("limits as=set"), "its address space is limited (RLIMIT_AS)");
#endif
    CHECK(has("msg 81 01 f0 00 40 01 01"), "the start message: protocol, 240 x 320, RGB565");

    /* keys */
    clear_events();
    CHECK(remote_plugin_app_key(KEY_LEFT, HNG_KEY_PRESS), "a D-pad key is the app's");
    CHECK(remote_plugin_app_key(KEY_LEFT, HNG_KEY_REPEAT) && remote_plugin_app_key(KEY_LEFT, HNG_KEY_RELEASE),
          "its repeat and release too");
    CHECK(remote_plugin_app_key(KEY_ENTER, HNG_KEY_PRESS) && remote_plugin_app_key(KEY_ENTER, HNG_KEY_RELEASE), "OK");
    CHECK(!remote_plugin_app_key(KEY_VOLUMEUP, HNG_KEY_PRESS) && !remote_plugin_app_key(KEY_VOLUMEUP, HNG_KEY_RELEASE),
          "volume goes to the Hub");
    CHECK(!remote_plugin_app_key(KEY_RED, HNG_KEY_PRESS), "a class the app did not ask for goes to the Hub");
    CHECK(!remote_plugin_app_key(KEY_UP, HNG_KEY_RELEASE), "the release of a key held from before is not the app's");
    CHECK(remote_plugin_app_touch(HNG_TOUCH_DOWN, 10, 20), "a touch: the screen is the app's (not sent without the touch class)");
    RUN_UNTIL(has("msg 82 00 1c"), 2000);
    CHECK(has("msg 82 01 69 00") && has("msg 82 02 69 00") && has("msg 82 00 69 00"),
          "the app got the press, repeat and release of Left (105)");
    CHECK(has("msg 82 01 1c 00") && has("msg 82 00 1c 00"), "and OK (28)");
    CHECK(!has("msg 82 01 73") && !has("msg 82 01 8e") && !has("msg 83"), "not volume, red or a touch");

    /* the screen off pauses it, on resumes it */
    clear_events();
    g_screen_on = false;
    remote_plugin_app_tick();
    CHECK(!remote_plugin_app_key(KEY_LEFT, HNG_KEY_PRESS), "paused: keys are not sent");
    usleep(300000);
    g_screen_on = true;
    RUN_UNTIL(has("msg 86"), 2000);
    CHECK(has("msg 85") && has("msg 86"), "pause, then resume");
    remote_plugin_app_key(KEY_LEFT, HNG_KEY_RELEASE);

    /* Back the app does not take leaves it */
    s_nsent = 0;
    CHECK(remote_plugin_app_key(KEY_BACK, HNG_KEY_PRESS), "Back is used: it leaves the app");
    CHECK(!remote_plugin_app_foreground(), "the app is going");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    CHECK(!remote_plugin_app_running("game") && has("msg 87"), "the app got stop and ended");
    CHECK(last_state("game") == RF_APP_STATE_STOPPED, "stopped is reported");
    CHECK(remote_plugin_app_key(KEY_BACK, HNG_KEY_RELEASE), "the release of that Back is not sent to the Hub");

    /* touch with the touch class; stop from the Hub */
    manifest("\"dpad\",\"back\",\"touch\"");
    clear_events();
    CHECK(remote_plugin_app_launch("game", 0, NULL, true) == 0, "it starts again");
    RUN_UNTIL(has("msg 81"), 3000);
    CHECK(remote_plugin_app_key(KEY_BACK, HNG_KEY_PRESS) && remote_plugin_app_foreground(),
          "an app that takes Back gets it and stays");
    remote_plugin_app_key(KEY_BACK, HNG_KEY_RELEASE);
    CHECK(remote_plugin_app_touch(HNG_TOUCH_DOWN, 300, 200), "a touch");
    RUN_UNTIL(has("msg 83"), 2000);
    CHECK(has("msg 82 01 9e 00") && has("msg 83 01 2c 01 c8 00"), "Back (158) and the touch at 300, 200 reach it");
    s_nsent = 0;
    CHECK(remote_plugin_app_stop_id("other") == RF_PLUGIN_ERR_NOT_FOUND, "stopping another id: not found");
    CHECK(remote_plugin_app_stop_id("game") == 0, "the Hub stops it");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    CHECK(!remote_plugin_app_running("game") && last_state("game") == RF_APP_STATE_STOPPED, "stopped");
    CHECK(remote_plugin_app_stop_id(NULL) == RF_PLUGIN_ERR_NOT_FOUND, "nothing runs: nothing to stop");

    /* an app that fails, and one that says exit */
    s_nsent = 0;
    CHECK(remote_plugin_app_launch("game", 0, "crash", true) == 0, "an app that will fail starts");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    CHECK(!remote_plugin_app_running("game") && last_state("game") == RF_APP_STATE_CRASHED, "it is reported crashed");
    s_nsent = 0;
    CHECK(remote_plugin_app_launch("game", 0, "exit", true) == 0, "an app that will say exit starts");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    CHECK(!remote_plugin_app_running("game") && last_state("game") == RF_APP_STATE_STOPPED, "it is stopped, not crashed");

    /* a child that left the app's process group ends with the app */
    unlink(TEST_ROOT "/escaped.pid");
    CHECK(remote_plugin_app_launch("game", 0, "escape", true) == 0, "an app whose child leaves its group starts");
    pid_t escaped = 0;
    for (int i = 0; i < 100 && !escaped; i++) {
        FILE *pf = fopen(TEST_ROOT "/escaped.pid", "r");
        int v = 0;
        if (pf) { if (fscanf(pf, "%d", &v) != 1) v = 0; fclose(pf); }
        escaped = v;
        remote_plugin_app_tick();
        usleep(20000);
    }
    CHECK(escaped > 0 && !gone(escaped), "its child runs in a session of its own");
    CHECK(remote_plugin_app_stop_id("game") == 0, "the Hub stops the app");
    RUN_UNTIL(!remote_plugin_app_running("game"), 4000);
    for (int i = 0; i < 50 && escaped > 0 && !gone(escaped); i++) usleep(20000);
    CHECK(!remote_plugin_app_running("game") && escaped > 0 && gone(escaped), "the child is gone too");
    if (escaped > 0 && !gone(escaped)) kill(escaped, SIGKILL);

    /* every app its own uid */
    uid_t game = remote_plugin_app_uid("game"), a34 = remote_plugin_app_uid("a34"), qay = remote_plugin_app_uid("qay");
    CHECK(game == s_child_uid_seen(), "the uid an app ran as is the one it keeps");
    CHECK(a34 >= 20000 && a34 < 30000 && qay >= 20000 && qay < 30000 && a34 != qay && a34 != game && qay != game,
          "two ids that shared a uid under the old hash get one each");
    CHECK(remote_plugin_app_uid("a34") == a34, "an app keeps its uid");
    struct stat ut;
    CHECK(stat(RPLUGIN_DATA_DIR "/.uids", &ut) == 0 && (ut.st_mode & 0777) == 0600, "the uid table is root's only");
    remote_plugin_app_forget("a34");
    CHECK(remote_plugin_app_uid("hnw") == a34, "a removed app's uid goes to the next one");
    CHECK(remote_plugin_app_uid("Bad/Id") == (uid_t)-1, "a bad id gets none");

    /* a process of the app's uid left from before (remote_ui restarted while it ran) ends
     * before the app starts again */
    pid_t left = fork();
    if (left == 0) {
        char *envp[] = { "HNG_DATA_DIR=" RPLUGIN_DATA_DIR "/game", NULL };
        execle("/bin/sleep", "sleep", "30", (char *)NULL, envp);
        _exit(127);
    }
    for (int i = 0; i < 50 && remote_plugin_proc_uid(left) != game; i++) usleep(20000);
    CHECK(left > 0 && remote_plugin_proc_uid(left) == game, "a process of the app's uid is left over");

    /* too little room on /data or /tmp stops the app */
    s_nsent = 0;
    CHECK(remote_plugin_app_launch("game", 0, NULL, true) == 0, "an app starts");
    for (int i = 0; i < 50 && left > 0 && !gone(left); i++) usleep(20000);
    CHECK(left > 0 && gone(left), "the start ended the leftover process of its uid");
    if (left > 0) { kill(left, SIGKILL); waitpid(left, NULL, 0); }
    RUN_UNTIL(has("msg 81"), 3000);
    s_space_low = true;
    RUN_UNTIL(!remote_plugin_app_running("game"), 6000);
    s_space_low = false;
    CHECK(!remote_plugin_app_running("game") && last_state("game") == RF_APP_STATE_CRASHED,
          "with the storage nearly full it is stopped, and that is no normal end");

    /* a data folder of the app's former uid (before the uid table) is handed to its uid now:
     * what that uid owned, files before their folder; another uid's file stays */
    {
        struct stat me;
        __real_lstat(TEST_ROOT, &me);
        s_me = me.st_uid;
        mkdir(RPLUGIN_DATA_DIR "/game", 0700);
        mkdir(RPLUGIN_DATA_DIR "/game/sub", 0700);
        put(RPLUGIN_DATA_DIR "/game/sub/level.dat", "x");
        put(RPLUGIN_DATA_DIR "/game/rootfile", "x");
        /* a link the app made to a folder outside its data: the link moves, never what it names */
        mkdir(TEST_ROOT "/outside", 0700);
        put(TEST_ROOT "/outside/secret", "x");
        if (symlink(TEST_ROOT "/outside", RPLUGIN_DATA_DIR "/game/outlink") != 0) perror("symlink");
        s_lchowned[0] = '\0';
        s_fake_from = game + 1;
        s_data_uid = (uid_t)-1;
        remote_plugin_app_prepare_data(RPLUGIN_DATA_DIR "/game");
        const char *lv = strstr(s_lchowned, "game/sub/level.dat;"), *sb = strstr(s_lchowned, "game/sub;");
        CHECK(lv && sb && lv < sb && s_lchown_to == game && s_data_uid == game,
              "the former uid's files go to the app's uid, each file before its folder");
        CHECK(!strstr(s_lchowned, "rootfile"), "a file another uid owns is not handed over");
        CHECK(strstr(s_lchowned, "game/outlink;") && !strstr(s_lchowned, "outlink/") && !strstr(s_lchowned, "secret"),
              "a link is handed over itself, not followed (FTW_PHYS)");
        unlink(RPLUGIN_DATA_DIR "/game/outlink");
        s_lchowned[0] = '\0';
        s_fake_from = 0; /* root's, not an app uid */
        remote_plugin_app_prepare_data(RPLUGIN_DATA_DIR "/game");
        CHECK(s_lchowned[0] == '\0', "a folder of a uid outside the app range is not walked");
        s_fake_from = (uid_t)-1;
    }

    /* a refused install gives back the uid its check took; an installed app keeps its own */
    {
        static const unsigned char elf[52] = { 0x7f, 'E', 'L', 'F', 1, 1, 1, 0, [16] = 2, [18] = 40, [19] = 0 };
        mkdir(TEST_ROOT "/refused", 0755);
        FILE *ef = fopen(TEST_ROOT "/refused/app", "wb");
        if (ef) { fwrite(elf, 1, sizeof(elf), ef); fclose(ef); }
        chmod(TEST_ROOT "/refused/app", 0755);
        rpkg_manifest_t rm;
        memset(&rm, 0, sizeof(rm));
        snprintf(rm.id, sizeof(rm.id), "refused1");
        snprintf(rm.platform, sizeof(rm.platform), "v4-time64");
        snprintf(rm.entrypoint, sizeof(rm.entrypoint), "app");
        rm.memory_kb = 8192;
        char err[128] = "";
        CHECK(remote_plugin_app_install_check(TEST_ROOT "/refused", &rm, err, sizeof(err)) == RF_PLUGIN_ERR_CHECK,
              "a program that does not start is refused by its --check");
        const char *table = NULL;
        static char tbuf[2048];
        FILE *tf = fopen(RPLUGIN_DATA_DIR "/.uids", "r");
        size_t tn = tf ? fread(tbuf, 1, sizeof(tbuf) - 1, tf) : 0;
        if (tf) fclose(tf);
        tbuf[tn] = '\0';
        table = tbuf;
        CHECK(!strstr(table, "refused1 ") && strstr(table, "game "), "the refused id has no row left; the others stay");
        snprintf(rm.id, sizeof(rm.id), "game");
        char row[48];
        snprintf(row, sizeof(row), "game %u\n", (unsigned)game);
        CHECK(remote_plugin_app_install_check(TEST_ROOT "/refused", &rm, err, sizeof(err)) != 0 &&
              strstr(uid_table(), row) != NULL, "a refused update of an installed app keeps its row (read before asking)");
    }

    /* a damaged line in the uid table is skipped: the others keep their uids, a new app gets one,
     * and the next write drops the line */
    {
        FILE *wf = fopen(RPLUGIN_DATA_DIR "/.uids", "a");
        if (wf) { fputs("broken 12\nalso bad\n", wf); fclose(wf); }
        CHECK(remote_plugin_app_uid("game") == game, "with a damaged line, game keeps its uid");
        uid_t nu = remote_plugin_app_uid("newone");
        CHECK(nu != (uid_t)-1 && nu != game, "and a new app still gets its own uid");
        CHECK(!strstr(uid_table(), "broken") && !strstr(uid_table(), "also bad"), "the next write drops the damaged lines");
        remote_plugin_app_forget("newone");
    }

    /* what a uid leaves in the apps' /tmp goes when the uid is freed: its files, its folders and
     * its links (not what they name); another uid's file and the folder itself stay */
    {
        uid_t pu = remote_plugin_app_uid("tmpuser");
        mkdir(RPLUGIN_APP_TMP_DIR, 0777);
        put(RPLUGIN_APP_TMP_DIR "/notes.txt", "x");
        mkdir(RPLUGIN_APP_TMP_DIR "/cache", 0700);
        put(RPLUGIN_APP_TMP_DIR "/cache/a", "x");
        put(RPLUGIN_APP_TMP_DIR "/rootfile", "x");
        put(TEST_ROOT "/outside/kept", "x");
        if (symlink(TEST_ROOT "/outside", RPLUGIN_APP_TMP_DIR "/link") != 0) perror("symlink");
        s_fake_from = pu; /* the test's files show as tmpuser's, "rootfile" excepted */
        remote_plugin_app_forget("tmpuser");
        s_fake_from = (uid_t)-1;
        struct stat ts;
        CHECK(pu != (uid_t)-1 && __real_lstat(RPLUGIN_APP_TMP_DIR "/notes.txt", &ts) != 0 &&
                  __real_lstat(RPLUGIN_APP_TMP_DIR "/cache", &ts) != 0 && __real_lstat(RPLUGIN_APP_TMP_DIR "/link", &ts) != 0,
              "a freed uid's files, folders and links in /tmp are removed");
        CHECK(__real_lstat(RPLUGIN_APP_TMP_DIR "/rootfile", &ts) == 0 && __real_lstat(TEST_ROOT "/outside/kept", &ts) == 0 &&
                  __real_lstat(RPLUGIN_APP_TMP_DIR, &ts) == 0,
              "another uid's file, what a link names, and /tmp itself stay");
    }

    /* a removal whose data cannot all be deleted: every process of the uid ended first, the row
     * stays, the answer is an error, and once the data can go a second removal finishes */
    if (s_me != 0) {
        pid_t lp = fork();
        if (lp == 0) {
            char *envp[] = { "HNG_DATA_DIR=" RPLUGIN_DATA_DIR "/game", NULL };
            execle("/bin/sleep", "sleep", "30", (char *)NULL, envp);
            _exit(127);
        }
        for (int i = 0; i < 50 && remote_plugin_proc_uid(lp) != game; i++) usleep(20000);
        mkdir(RPLUGIN_DATA_DIR "/game/locked", 0700);
        put(RPLUGIN_DATA_DIR "/game/locked/f", "x");
        chmod(RPLUGIN_DATA_DIR "/game/locked", 0500);
        char row[48];
        snprintf(row, sizeof(row), "game %u\n", (unsigned)game);
        CHECK(remote_plugin_remove("game") == RF_PLUGIN_ERR_IO, "data that cannot be deleted: the removal says so");
        for (int i = 0; i < 50 && !gone(lp); i++) usleep(20000);
        CHECK(gone(lp), "the app's processes ended before the delete");
        CHECK(strstr(uid_table(), row) != NULL, "its uid row stays while the data is there");
        kill(lp, SIGKILL);
        waitpid(lp, NULL, 0);
        chmod(RPLUGIN_DATA_DIR "/game/locked", 0700);
    }

    /* data nested past PATH_MAX is deleted too (relative to each folder) */
    {
        char deep[64];
        memset(deep, 'd', 60);
        deep[60] = '\0';
        int dfd = open(RPLUGIN_DATA_DIR "/game", O_RDONLY | O_DIRECTORY);
        for (int i = 0; dfd >= 0 && i < 80; i++) { /* 80 levels of 61 characters: past 4096 */
            mkdirat(dfd, deep, 0700);
            int nfd = openat(dfd, deep, O_RDONLY | O_DIRECTORY);
            close(dfd);
            dfd = nfd;
        }
        if (dfd >= 0) {
            int ff = openat(dfd, "big", O_WRONLY | O_CREAT, 0600);
            if (ff >= 0) close(ff);
            close(dfd);
        }
        /* and 1200 levels deep, more than the descriptors the removal may hold (256 below) */
        mkdir(RPLUGIN_DATA_DIR "/game/many", 0700);
        dfd = open(RPLUGIN_DATA_DIR "/game/many", O_RDONLY | O_DIRECTORY);
        for (int i = 0; dfd >= 0 && i < 1200; i++) {
            mkdirat(dfd, "n", 0700);
            if (i % 100 == 0) {
                int ff = openat(dfd, "f", O_WRONLY | O_CREAT, 0600);
                if (ff >= 0) close(ff);
            }
            int nfd = openat(dfd, "n", O_RDONLY | O_DIRECTORY);
            close(dfd);
            dfd = nfd;
        }
        if (dfd >= 0) close(dfd);
    }

    /* removing an app: its data and log go, then its uid row */
    {
        put("/tmp/rplugin-game.log", "x\n");
        put(RPLUGIN_DATA_DIR "/game/save.dat", "x");
        struct rlimit nofile, low;
        getrlimit(RLIMIT_NOFILE, &nofile);
        low = nofile;
        low.rlim_cur = 256;
        __real_setrlimit(RLIMIT_NOFILE, &low);
        int rr = remote_plugin_remove("game");
        __real_setrlimit(RLIMIT_NOFILE, &nofile);
        CHECK(rr == 0, "the app is removed again: also when only its data folder was left, nested past PATH_MAX "
                       "and 1200 levels deep with 256 descriptors");
        struct stat rs;
        static char tbuf2[2048];
        FILE *tf = fopen(RPLUGIN_DATA_DIR "/.uids", "r");
        size_t tn = tf ? fread(tbuf2, 1, sizeof(tbuf2) - 1, tf) : 0;
        if (tf) fclose(tf);
        tbuf2[tn] = '\0';
        CHECK(stat(RPLUGIN_DATA_DIR "/game", &rs) != 0 && stat("/tmp/rplugin-game.log", &rs) != 0 && !strstr(tbuf2, "game "),
              "its data folder, its log and its uid row are gone");
    }

    /* a uid that still owns a data folder (its row lost) is not given out again */
    {
        uid_t next = remote_plugin_app_uid("probe1");
        remote_plugin_app_forget("probe1");
        mkdir(RPLUGIN_DATA_DIR "/orphan", 0700);
        s_orphan_uid = next;
        uid_t got = remote_plugin_app_uid("probe2");
        CHECK(next != (uid_t)-1 && got != (uid_t)-1 && got != next,
              "a uid that owns a data folder is skipped when a new app gets one");
        s_orphan_uid = (uid_t)-1;
        remote_plugin_app_forget("probe2");
        rmdir(RPLUGIN_DATA_DIR "/orphan");
    }

    if (system("rm -rf '" TEST_ROOT "'") != 0) { /* nothing to remove */ }
    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] remote_plugin_app: all passed\n");
    return 0;
}
