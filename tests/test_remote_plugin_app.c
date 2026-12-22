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
 *   - one app at a time, and an unknown id is refused */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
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

    uint8_t hello[2] = { HNG_APP_HELLO, HNG_APP_PROTO };
    send(HNG_APP_FD, hello, 2, MSG_NOSIGNAL);
    if (args && strcmp(args, "crash") == 0) { usleep(300000); return 3; }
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

    if (system("rm -rf '" TEST_ROOT "'") != 0) { /* nothing to remove */ }
    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] remote_plugin_app: all passed\n");
    return 0;
}
