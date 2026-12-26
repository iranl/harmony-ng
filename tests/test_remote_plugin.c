/* Remote plugins on the remote (payload/source/remote/remote_plugin.c): installing, updating and
 * removing themes (plugin and bundled ones, the removal marker firmware updates honour), apps
 * staged beside the installed version, the room check, and the list the Hub asks for (with the
 * remote's free space at its end), the archive checks before root unpacks a package (no link,
 * no "../" or absolute name), file modes, and the owner of the work folder and of a USB request.
 * Also the idle check of the main loop while a blob starts, here and in remote_blob.c, and
 * remote_blob.c's resume: on battery (a kind that needs external power) and above chunk 65535.
 *
 * Built with the plugin folders in a test folder (-DRPLUGIN_THEME_DIR=... see the suite) and
 * -Wl,--wrap= for statvfs (the free space), uname (a Linux 6.18 kernel), rf_send_frame (what goes
 * to the Hub), get_monotonic_ms (the clock) and the app runtime calls that need root (the --check
 * under another uid). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "rf_proto.h"
#include "sha256.h"
#include "remote_blob.h"
#include "remote_plugin.h"
#include "remote_plugin_app.h"
#include "remote_plugin_pkg.h"

#ifndef RPLUGIN_OTA_PKG_THEMES
#error "build with -DRPLUGIN_OTA_PKG_THEMES inside TEST_ROOT"
#endif
#ifndef TEST_ROOT
#error "build with -DTEST_ROOT=\"/tmp/...\" and the RPLUGIN_*_DIR inside it"
#endif

static int failed;
#define CHECK(c, what) do { if (c) printf("  PASS %s\n", what); else { printf("  FAIL %s (line %d)\n", what, __LINE__); failed++; } } while (0)

/* ---------------------------------------------------------------- wraps */

static unsigned long long s_free_kb = 1024 * 1024; /* what statvfs reports free, in KB */

int __wrap_statvfs(const char *path, struct statvfs *v) {
    (void)path; /* /data and /tmp of the remote: whatever the host has, the test says what is free */
    memset(v, 0, sizeof(*v));
    v->f_frsize = 1024;
    v->f_bsize = 1024;
    v->f_bavail = (fsblkcnt_t)s_free_kb;
    v->f_bfree = (fsblkcnt_t)s_free_kb;
    v->f_blocks = (fsblkcnt_t)s_free_kb * 2;
    return 0;
}

int __real_uname(struct utsname *u);
int __wrap_uname(struct utsname *u) {
    int rc = __real_uname(u);
    if (rc == 0) snprintf(u->release, sizeof(u->release), "6.18.0-harmony");
    return rc;
}

#define SENT_MAX 80
static rf_frame_t s_sent[SENT_MAX];
static int s_nsent;
void __wrap_rf_send_frame(const rf_frame_t *f) {
    if (s_nsent < SENT_MAX) s_sent[s_nsent++] = *f;
}

static int s_check_rc;           /* what the app's --check gives */
static char s_checked[256];      /* where it ran */
static bool s_running;
int __wrap_remote_plugin_app_install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz) {
    (void)m;
    snprintf(s_checked, sizeof(s_checked), "%s", dir);
    if (s_check_rc) snprintf(err, err_sz, "bin/app --check failed");
    return s_check_rc;
}
bool __wrap_remote_plugin_app_running(const char *id) { (void)id; return s_running; }

/* a path that lstat reports as another uid's (an app made it) */
static const char *s_foreign;
int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st) {
    int rc = __real_lstat(path, st);
    if (rc == 0 && s_foreign && strcmp(path, s_foreign) == 0) st->st_uid = geteuid() + 1;
    return rc;
}
void __wrap_remote_plugin_app_prepare_data(const char *dir) { (void)dir; }

/* The clock: the real one, or s_clock when it is set. A blob START reads it between "the blob is
 * open" and "its time is set"; with s_gap_tick set the main loop's check runs once right there, in
 * a thread of its own as on the remote, so the test hits that gap every time. */
static uint64_t s_clock;
static void (*s_gap_tick)(void);
static bool (*s_gap_active)(void);
static bool s_gap_open; /* the check really ran with the blob open */
static void *gap_thread(void *tick) {
    (*(void (**)(void))tick)();
    return NULL;
}
uint64_t __real_get_monotonic_ms(void);
uint64_t __wrap_get_monotonic_ms(void) {
    if (s_gap_tick && s_gap_active()) {
        void (*tick)(void) = s_gap_tick;
        s_gap_tick = NULL; /* once: the check reads the clock too */
        pthread_t t;
        if (pthread_create(&t, NULL, gap_thread, &tick) != 0) { perror("pthread_create"); exit(2); }
        pthread_join(t, NULL);
        s_gap_open = true;
    }
    return s_clock ? s_clock : __real_get_monotonic_ms();
}

/* ---------------------------------------------------------------- files */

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

static bool exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static void rmrf(const char *path) {
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", path);
    if (system(cmd) != 0) { /* nothing to remove */ }
}

static bool file_has(const char *path, const char *needle) {
    char buf[2048] = "";
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

/* An unpacked package: a theme */
static void theme_pkg(const char *dir, const char *id, const char *version, const char *extra) {
    char p[300], m[600];
    rmrf(dir);
    snprintf(p, sizeof(p), "%s/manifest.json", dir);
    snprintf(m, sizeof(m),
             "{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"%s\",\"name\":\"T %s\","
             "\"version\":\"%s\",\"theme_api\":1%s}",
             id, id, version, extra ? extra : "");
    put(p, m);
    snprintf(p, sizeof(p), "%s/theme.json", dir);
    put(p, "{}");
}

/* An unpacked package: an app */
static void app_pkg(const char *dir, const char *id, const char *version) {
    char p[300], m[600];
    rmrf(dir);
    snprintf(p, sizeof(p), "%s/manifest.json", dir);
    snprintf(m, sizeof(m),
             "{\"target\":\"remote\",\"type\":\"app\",\"api\":1,\"id\":\"%s\",\"name\":\"A\",\"version\":\"%s\","
             "\"platform\":\"v4-time64\",\"libc\":\"static\",\"entrypoint\":\"bin/app\",\"draw\":\"canvas\","
             "\"entries\":[\"apps\"],\"keys\":[\"back\"],\"memory_kb\":1024,\"permissions\":[]}",
             id, version);
    put(p, m);
    /* a program is at least an ELF header (52 bytes): the version, padded */
    char prog[80];
    snprintf(prog, sizeof(prog), "%-64s", version);
    snprintf(p, sizeof(p), "%s/bin/app", dir);
    put(p, prog);
    chmod(p, 0755);
}

static int install(const char *dir, char *err, size_t sz) {
    err[0] = '\0';
    int rc = remote_plugin_install_dir(dir, err, sz);
    if (rc) printf("    (install: %d %s)\n", rc, err);
    return rc;
}

/* A package archive in the work folder, written with Python's tarfile: a valid theme "evil"
 * plus what kind adds (a symbolic or hard link, a "../" or an absolute name) */
static void archive(const char *kind) {
    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "python3 - '%s' '%s' <<'PY'\n"
             "import io, sys, tarfile\n"
             "kind = sys.argv[2]\n"
             "def add(t, name, data=b'', typ=None, link=''):\n"
             "    i = tarfile.TarInfo(name); i.size = len(data); i.mode = 0o644\n"
             "    if typ: i.type = typ; i.linkname = link\n"
             "    t.addfile(i, io.BytesIO(data) if data else None)\n"
             "with tarfile.open(sys.argv[1], 'w:gz') as t:\n"
             "    ident = b'dark' if kind == 'dark' else b'evil'\n"
             "    add(t, 'manifest.json', b'{\"target\":\"remote\",\"type\":\"theme\",\"api\":1,\"id\":\"evil\",\"name\":\"E\",\"version\":\"1.0.0\",\"theme_api\":1}'.replace(b'evil', ident))\n"
             "    add(t, 'theme.json', b'{}')\n"
             "    if kind == 'symlink': add(t, 'look', typ=tarfile.SYMTYPE, link='" TEST_ROOT "/outside')\n"
             "    if kind == 'hardlink': add(t, 'same', typ=tarfile.LNKTYPE, link='theme.json')\n"
             "    if kind == 'dotdot': add(t, '../../dotdot.txt', b'x')\n"
             "    if kind == 'absolute': add(t, '" TEST_ROOT "/absolute.txt', b'x')\n"
             "PY",
             RPLUGIN_WORK_DIR "/pkg.tar.gz", kind);
    if (system(cmd) != 0) { printf("  FAIL python3 tarfile for %s\n", kind); failed++; }
}

/* A "tar" first in PATH that lists as BusyBox tar does (the remote's and the Hub's): a hard link
 * as a plain file, "-rw-r--r-- ... same -> theme.json". Everything else goes to the real tar. */
static void busybox_tar_on(const char *dir, char *old_path, size_t old_sz) {
    char real[256] = "", cmd[1024];
    FILE *p = popen("command -v tar", "r");
    if (p) {
        if (!fgets(real, sizeof(real), p)) real[0] = '\0';
        pclose(p);
    }
    real[strcspn(real, "\n")] = '\0';
    mkdir(dir, 0755);
    snprintf(cmd, sizeof(cmd), "%s/tar", dir);
    FILE *f = fopen(cmd, "w");
    if (f) {
        fprintf(f, "#!/bin/sh\ncase \" $* \" in *\" -tvzf \"*) '%s' \"$@\" | sed -e 's/^h/-/' -e 's/ link to / -> /'; exit 0 ;; esac\n"
                   "exec '%s' \"$@\"\n", real, real);
        fclose(f);
    }
    chmod(cmd, 0755);
    const char *op = getenv("PATH");
    snprintf(old_path, old_sz, "%s", op ? op : "/usr/bin:/bin");
    char np[4096];
    snprintf(np, sizeof(np), "%s:%s", dir, old_path);
    setenv("PATH", np, 1);
}

/* A request over USB, as tools/remote_plugin.py makes it; the result file's text */
static const char *usb_install(void) {
    static char res[256];
    unlink(RPLUGIN_RESULT_PATH);
    put(RPLUGIN_TRIGGER_DIR "/trigger_plugin_install", RPLUGIN_WORK_DIR "/pkg.tar.gz\n");
    remote_plugin_local_triggers();
    res[0] = '\0';
    FILE *f = fopen(RPLUGIN_RESULT_PATH, "r");
    if (f) {
        if (!fgets(res, sizeof(res), f)) res[0] = '\0';
        fclose(f);
    }
    return res;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---------------------------------------------------------------- the checks */

uid_t remote_plugin_proc_uid(pid_t pid); /* remote_plugin_app.c, the real /proc reader */

static uint8_t gap_accept(uint8_t fmt, uint32_t size, uint32_t crc) {
    (void)fmt; (void)size; (void)crc;
    return RF_BLOB_OK;
}
static uint8_t gap_install(const char *path, uint8_t *detail) {
    (void)path; (void)detail;
    return RF_BLOB_OK;
}
static const remote_blob_kind_t s_gap_kind = { 0x7E, TEST_ROOT "/gap.blob", gap_accept, gap_install };
static void blob_tick(void) { remote_blob_tick(s_clock); }

/* A kind that takes a blob only on external power, as the system update */
static bool s_on_power = true;
static uint8_t pw_accept(uint8_t fmt, uint32_t size, uint32_t crc) {
    (void)fmt; (void)size; (void)crc;
    return s_on_power ? RF_BLOB_OK : RF_BLOB_NO_POWER;
}
static int s_pw_installed;
static uint8_t pw_install(const char *path, uint8_t *detail) {
    (void)path; (void)detail;
    if (!s_on_power) return RF_BLOB_NO_POWER;
    s_pw_installed++;
    return RF_BLOB_OK;
}
static const remote_blob_kind_t s_pw_kind = { 0x7D, TEST_ROOT "/pw.blob", pw_accept, pw_install };

static uint8_t *pw_data(uint32_t chunks) {
    uint8_t *d = malloc((size_t)chunks * RF_OTA_DATA_BYTES);
    for (uint32_t i = 0; i < chunks * RF_OTA_DATA_BYTES; i++) d[i] = (uint8_t)(i * 7 + (i >> 9));
    return d;
}
static uint32_t pw_crc(const uint8_t *d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int j = 0; j < 8; j++) c = (c >> 1) ^ ((c & 1) ? 0xEDB88320u : 0u);
    }
    return ~c;
}
/* the answer to a START (status, and the chunk to resume from) */
static uint8_t pw_start(uint32_t size, uint32_t crc, uint32_t *resume) {
    uint8_t sp[10] = { s_pw_kind.kind, RF_BLOB_FMT_RAW, (uint8_t)size, (uint8_t)(size >> 8), (uint8_t)(size >> 16),
                       (uint8_t)(size >> 24), (uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16), (uint8_t)(crc >> 24) };
    rf_frame_t f;
    rf_build_frame(&f, 1, RF_MSG_BLOB_START, 0x51, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    s_nsent = 0;
    remote_blob_handle_frame(&f);
    if (resume) *resume = s_nsent ? rf_get_resume(s_sent[0].payload) : 0xFFFFFFFFu;
    return s_nsent ? s_sent[0].payload[1] : 0xFF;
}
static void pw_chunks(const uint8_t *d, uint32_t from, uint32_t to) {
    uint8_t pkt[32] = { 0x20, 1, 0x12, 1 };
    for (uint32_t i = from; i < to; i++) {
        pkt[4] = (uint8_t)(0x60 | (i & 0x0F));
        pkt[5] = (uint8_t)((i >> 4) & 0xFF);
        memcpy(&pkt[6], &d[(size_t)i * RF_OTA_DATA_BYTES], RF_OTA_DATA_BYTES);
        remote_blob_data(pkt);
    }
}
static uint8_t pw_end(const uint8_t *d, size_t n) {
    uint8_t ep[21] = { 1 }, dg[32];
    sha256_hash(d, n, dg);
    memcpy(&ep[1], dg, 20);
    rf_frame_t f;
    rf_build_frame(&f, 1, RF_MSG_BLOB_END, 0x52, RF_FLAG_ACK_REQ, ep, sizeof(ep));
    s_nsent = 0;
    remote_blob_handle_frame(&f);
    return s_nsent ? s_sent[0].payload[1] : 0xFF;
}

/* A START while the main loop checks for a quiet blob: the check must not take the time of the blob
 * before for the new one's and close it, right after the Hub got its OK. idle_ms: a time after
 * which the check does close a quiet blob. */
static void start_in_the_gap(const char *who, uint8_t kind, bool (*handle)(const rf_frame_t *),
                             bool (*active)(void), void (*tick)(void), uint32_t idle_ms) {
    char what[128];
    uint8_t sp[10] = { kind, RF_BLOB_FMT_TGZ, 100, 0, 0, 0, 1, 2, 3, 4 };
    rf_frame_t f;
    rf_build_frame(&f, 1, RF_MSG_BLOB_START, 0x50, RF_FLAG_ACK_REQ, sp, sizeof(sp));
    s_clock = __real_get_monotonic_ms() + 3600 * 1000; /* the time of the blob before is long ago */
    s_nsent = 0;
    s_gap_open = false;
    s_gap_active = active;
    s_gap_tick = tick;
    handle(&f);
    s_gap_tick = NULL;
    snprintf(what, sizeof(what), "%s: the idle check runs while the START sets the blob's time", who);
    CHECK(s_gap_open, what);
    snprintf(what, sizeof(what), "%s: the START is taken and the new blob stays open", who);
    CHECK(s_nsent == 1 && s_sent[0].payload[1] == RF_BLOB_OK && active(), what);
    s_clock += idle_ms;
    tick();
    snprintf(what, sizeof(what), "%s: without data the check closes it later", who);
    CHECK(!active(), what);
    s_clock = 0;
}

int main(void) {
    char err[192], p[300];
    const char *pkg = TEST_ROOT "/pkg";
    rmrf(TEST_ROOT);
    mkdir(TEST_ROOT, 0755);
    mkdir(RPLUGIN_THEME_DIR, 0755);
    mkdir(RPLUGIN_APP_DIR, 0755);

    CHECK(remote_plugin_api_version() == RF_REMOTE_PLUGIN_API && remote_theme_api_version() == RF_REMOTE_THEME_API,
          "a Linux 6.18 remote reports the plugin and theme API");

    /* the private work folder is made at the first tick, before any app runs and can take its name */
    {
        struct stat ws;
        rmrf(RPLUGIN_WORK_DIR);
        remote_plugin_tick();
        CHECK(lstat(RPLUGIN_WORK_DIR, &ws) == 0 && S_ISDIR(ws.st_mode) && (ws.st_mode & 0777) == 0700,
              "the first tick makes the private work folder (0700)");
    }

    /* the /proc reader the uid-wide kill uses, as it ships: a process's uid, none for a zombie */
    {
        CHECK(remote_plugin_proc_uid(getpid()) == getuid(), "the /proc reader finds the uid of a process");
        pid_t z = fork();
        if (z == 0) _exit(0);
        usleep(100000); /* not reaped yet: a zombie */
        CHECK(remote_plugin_proc_uid(z) == (uid_t)-1, "a zombie has no uid (what is left of it can do nothing)");
        waitpid(z, NULL, 0);
        CHECK(remote_plugin_proc_uid(z) == (uid_t)-1, "nor a process that is gone");
    }

    /* a plugin theme */
    theme_pkg(pkg, "neon", "1.0.0", NULL);
    CHECK(install(pkg, err, sizeof(err)) == 0, "a theme installs");
    CHECK(remote_plugin_theme_installed("neon") && file_has(RPLUGIN_THEME_DIR "/neon/manifest.json", "\"1.0.0\""),
          "it is a plugin theme, with its manifest");
    theme_pkg(pkg, "neon", "1.1.0", NULL);
    CHECK(install(pkg, err, sizeof(err)) == 0 && file_has(RPLUGIN_THEME_DIR "/neon/manifest.json", "\"1.1.0\""),
          "a newer version replaces it");
    CHECK(!exists(RPLUGIN_THEME_DIR "/.neon.old") && !exists(RPLUGIN_THEME_DIR "/.neon.new"),
          "nothing of the swap is left");

    /* a built-in theme (a folder without manifest.json) is never replaced */
    put(RPLUGIN_THEME_DIR "/mine/theme.json", "{}");
    theme_pkg(pkg, "mine", "1.0.0", NULL);
    CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_RESERVED, "a folder without a manifest is the firmware's");
    CHECK(remote_plugin_remove("mine") == RF_PLUGIN_ERR_RESERVED, "and cannot be removed");
    theme_pkg(pkg, "colourful", "1.0.0", NULL);
    CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_RESERVED, "a reserved name is refused");

    /* a bundled theme: the firmware's copy with "bundled": true */
    theme_pkg(RPLUGIN_THEME_DIR "/dusk", "dusk", "1.0.0", ",\"bundled\":true");
    CHECK(remote_plugin_theme_installed("dusk"), "a bundled theme lists as a plugin theme");
    theme_pkg(pkg, "dusk", "1.0.1", NULL);
    CHECK(install(pkg, err, sizeof(err)) == 0 && file_has(RPLUGIN_THEME_DIR "/dusk/manifest.json", "\"1.0.1\"") &&
              !file_has(RPLUGIN_THEME_DIR "/dusk/manifest.json", "bundled"),
          "a package replaces the bundled copy");
    CHECK(remote_plugin_remove("dusk") == 0 && !exists(RPLUGIN_THEME_DIR "/dusk"), "it can be removed");
    CHECK(exists(RPLUGIN_THEME_DIR "/.dusk.removed"), "the removal is marked for firmware updates");
    theme_pkg(pkg, "dusk", "1.0.1", NULL);
    CHECK(install(pkg, err, sizeof(err)) == 0 && !exists(RPLUGIN_THEME_DIR "/.dusk.removed"),
          "installing it again clears the mark");
    /* a bundled id whose folder is gone: nothing to remove */
    CHECK(remote_plugin_remove("tide") == RF_PLUGIN_ERR_NOT_FOUND, "a bundled theme that is not there: not found");
    theme_pkg(RPLUGIN_THEME_DIR "/aurora", "aurora", "1.0.0", ",\"bundled\":true");
    CHECK(remote_plugin_remove("aurora") == 0 && exists(RPLUGIN_THEME_DIR "/.aurora.removed"),
          "an untouched bundled theme can be removed too");

    /* a package may not say it is bundled */
    theme_pkg(pkg, "tide", "1.0.0", ",\"bundled\":true");
    CHECK(install(pkg, err, sizeof(err)) != 0 && !exists(RPLUGIN_THEME_DIR "/tide"), "a package with \"bundled\" is refused");

    /* room on /data: the unpacked size and the reserve */
    s_free_kb = RPLUGIN_DATA_RESERVE / 1024 + 1;
    theme_pkg(pkg, "roomy", "1.0.0", NULL);
    {
        FILE *f = fopen(TEST_ROOT "/pkg/big.json", "w");
        fputc('[', f);
        for (int i = 0; i < 8192; i++) fputc(' ', f);
        fputc(']', f);
        fclose(f);
    }
    CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_SPACE && strstr(err, "kept free"),
          "a theme that does not fit beside the reserve is refused");
    s_free_kb = 1024 * 1024;
    CHECK(install(pkg, err, sizeof(err)) == 0, "with room it installs");

    /* apps: checked where they will run, then swapped in */
    app_pkg(pkg, "game", "1.0.0");
    s_check_rc = 0;
    CHECK(install(pkg, err, sizeof(err)) == 0 && file_has(RPLUGIN_APP_DIR "/game/bin/app", "1.0.0"), "an app installs");
    CHECK(strcmp(s_checked, RPLUGIN_APP_DIR "/.game.new") == 0, "its --check ran in the plugins folder, not in /tmp");
    CHECK(exists(RPLUGIN_DATA_DIR "/game"), "it has its data folder");
    put(RPLUGIN_DATA_DIR "/game/save.dat", "x");
    app_pkg(pkg, "game", "1.1.0");
    s_check_rc = RF_PLUGIN_ERR_FILES;
    CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_FILES, "a failed --check refuses the update");
    CHECK(file_has(RPLUGIN_APP_DIR "/game/bin/app", "1.0.0") && !exists(RPLUGIN_APP_DIR "/.game.new"),
          "the installed version stays and the staged one is gone");
    s_check_rc = 0;
    s_running = true;
    CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_BUSY, "a running app is not replaced");
    s_running = false;
    CHECK(install(pkg, err, sizeof(err)) == 0 && file_has(RPLUGIN_APP_DIR "/game/bin/app", "1.1.0") &&
              exists(RPLUGIN_DATA_DIR "/game/save.dat"),
          "the update keeps the app's data");

    /* checked but not committed (commit_new() cannot move the installed folder aside: an
     * undeletable .<id>.old is in the way): an installed app keeps its uid row, a new id gives
     * its row back. Needs a user other than root (root deletes the 0500 folder) */
    if (geteuid() != 0) {
        static char tb[2048];
        FILE *tf;
        size_t tn;
#define UID_TABLE_TEXT() (tf = fopen(RPLUGIN_DATA_DIR "/.uids", "r"), tn = tf ? fread(tb, 1, sizeof(tb) - 1, tf) : 0, \
                          tf ? fclose(tf) : 0, tb[tn] = '\0', tb)
        remote_plugin_app_uid("game");
        mkdir(RPLUGIN_APP_DIR "/.game.old", 0700);
        put(RPLUGIN_APP_DIR "/.game.old/f", "x");
        chmod(RPLUGIN_APP_DIR "/.game.old", 0500);
        app_pkg(pkg, "game", "1.2.0");
        CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_IO && file_has(RPLUGIN_APP_DIR "/game/bin/app", "1.1.0"),
              "an update that cannot be committed is refused, the installed version stays");
        CHECK(strstr(UID_TABLE_TEXT(), "game ") != NULL, "and the installed app keeps its uid row");
        chmod(RPLUGIN_APP_DIR "/.game.old", 0700);
        rmrf(RPLUGIN_APP_DIR "/.game.old");
        mkdir(RPLUGIN_APP_DIR "/fresh", 0755); /* a folder without manifest.json: the id is new */
        remote_plugin_app_uid("fresh");        /* the row its check took */
        mkdir(RPLUGIN_APP_DIR "/.fresh.old", 0700);
        put(RPLUGIN_APP_DIR "/.fresh.old/f", "x");
        chmod(RPLUGIN_APP_DIR "/.fresh.old", 0500);
        app_pkg(pkg, "fresh", "1.0.0");
        CHECK(install(pkg, err, sizeof(err)) == RF_PLUGIN_ERR_IO, "a new app that cannot be committed is refused");
        CHECK(strstr(UID_TABLE_TEXT(), "fresh ") == NULL, "and its uid row is given back");
        chmod(RPLUGIN_APP_DIR "/.fresh.old", 0700);
        rmrf(RPLUGIN_APP_DIR "/.fresh.old");
        rmrf(RPLUGIN_APP_DIR "/fresh");
#undef UID_TABLE_TEXT
    }

    /* the list the Hub asks for, and the remote's room at its end */
    s_free_kb = 30000;
    s_nsent = 0;
    rf_frame_t req;
    uint8_t pl[25] = { RF_PLUGIN_OP_LIST };
    rf_build_frame(&req, 1, RF_MSG_PLUGIN_CTRL, 7, RF_FLAG_ACK_REQ, pl, sizeof(pl));
    CHECK(remote_plugin_handle_frame(&req), "a list request is handled");
    int entries = 0;
    const rf_frame_t *end = NULL;
    bool saw_neon = false, saw_game = false, saw_mine = false;
    for (int i = 0; i < s_nsent; i++) {
        if (s_sent[i].msg_type != RF_MSG_PLUGIN_CTRL) continue;
        if (s_sent[i].payload[0] == RF_PLUGIN_OP_ENTRY) {
            entries++;
            const char *id = (const char *)&s_sent[i].payload[7];
            saw_neon |= strcmp(id, "neon") == 0 && (s_sent[i].payload[3] & RF_PLUGIN_TYPE_MASK) == RF_PLUGIN_TYPE_THEME &&
                        s_sent[i].payload[4] == 1 && s_sent[i].payload[5] == 1;
            saw_game |= strcmp(id, "game") == 0 && (s_sent[i].payload[3] & RF_PLUGIN_TYPE_MASK) == RF_PLUGIN_TYPE_APP;
            saw_mine |= strcmp(id, "mine") == 0;
        }
        if (s_sent[i].payload[0] == RF_PLUGIN_OP_LIST_END) end = &s_sent[i];
    }
    CHECK(saw_neon && saw_game && !saw_mine, "it lists plugin themes and apps, not built-in themes");
    CHECK(end && end->payload[2] == entries, "the end carries the count");
    CHECK(end && le32(&end->payload[3]) == 30000 && le32(&end->payload[7]) == RPLUGIN_DATA_RESERVE / 1024,
          "the end carries the free space on /data and what an install keeps free");
    CHECK(end && le32(&end->payload[11]) == 30000 &&
              le32(&end->payload[15]) == (RPKG_MAX_UNPACKED + RPLUGIN_TMP_RESERVE) / 1024,
          "and the free space in /tmp with what a package needs there");

    /* removing an app takes its data too */
    CHECK(remote_plugin_remove("game") == 0 && !exists(RPLUGIN_APP_DIR "/game") && !exists(RPLUGIN_DATA_DIR "/game"),
          "an app is removed with its data");
    CHECK(remote_plugin_remove("nothing") == RF_PLUGIN_ERR_NOT_FOUND, "an unknown id: not found");
    CHECK(remote_plugin_remove("../x") == RF_PLUGIN_ERR_BAD_ID, "a bad id is refused");

    /* the theme step of a firmware update over RF (RPLUGIN_OTA_THEME_SYNC_SH, the update's
     * themes in RPLUGIN_OTA_PKG_THEMES): it refreshes the firmware's copies only */
    rmrf(RPLUGIN_THEME_DIR);
    rmrf(RPLUGIN_OTA_PKG_THEMES);
    theme_pkg(RPLUGIN_OTA_PKG_THEMES "/aurora", "aurora", "1.0.1", ",\"bundled\": true");
    theme_pkg(RPLUGIN_OTA_PKG_THEMES "/dusk", "dusk", "1.0.1", ",\"bundled\": true");
    theme_pkg(RPLUGIN_OTA_PKG_THEMES "/tide", "tide", "1.0.1", ",\"bundled\": true");
    put(RPLUGIN_OTA_PKG_THEMES "/colourful/theme.json", "{\"v\":2}");
    theme_pkg(RPLUGIN_THEME_DIR "/aurora", "aurora", "1.0.0", ",\"bundled\": true");  /* untouched */
    theme_pkg(RPLUGIN_THEME_DIR "/dusk", "dusk", "2.0.0", NULL);                      /* a package */
    put(RPLUGIN_THEME_DIR "/.tide.removed", "");                                       /* removed */
    put(RPLUGIN_THEME_DIR "/colourful/theme.json", "{\"v\":1}");                       /* built in */
    put(RPLUGIN_THEME_DIR "/dark/theme.json", "{\"v\":1}");   /* an older update's copy, not in this one */
    put(RPLUGIN_THEME_DIR "/stray.tmp", "x");
    CHECK(system(RPLUGIN_OTA_THEME_SYNC_SH) == 0, "the update's theme step runs");
    CHECK(file_has(RPLUGIN_THEME_DIR "/aurora/manifest.json", "\"1.0.1\""), "an untouched bundled theme is updated");
    CHECK(file_has(RPLUGIN_THEME_DIR "/dusk/manifest.json", "\"2.0.0\""), "a theme installed from a package is kept");
    CHECK(!exists(RPLUGIN_THEME_DIR "/tide") && exists(RPLUGIN_THEME_DIR "/.tide.removed"),
          "a removed theme does not come back");
    CHECK(file_has(RPLUGIN_THEME_DIR "/colourful/theme.json", "\"v\":2"), "a built-in theme is updated");
    CHECK(file_has(RPLUGIN_THEME_DIR "/dark/theme.json", "\"v\":1"),
          "an older update's Dark, which this update does not ship, is left alone");
    CHECK(!exists(RPLUGIN_THEME_DIR "/stray.tmp"), "loose files go");

    /* the archive checks before root unpacks: a valid package goes through, and each unsafe one
     * is refused by the listing check itself ("archive refused"; the remote's BusyBox tar would
     * unpack what GNU tar refuses), with nothing written outside the unpack folder */
    mkdir(RPLUGIN_WORK_DIR, 0700);
    chmod(RPLUGIN_WORK_DIR, 0700);
    char refused[64];
    snprintf(refused, sizeof(refused), "error %d ", RF_PLUGIN_ERR_ARCHIVE);
    archive("plain");
    CHECK(strcmp(usb_install(), "ok\n") == 0 && remote_plugin_theme_installed("evil"),
          "over USB, a package in the work folder installs");
    /* the catalog's Dark replaces the copy an older update left (no manifest.json), then goes */
    CHECK(exists(RPLUGIN_THEME_DIR "/dark/theme.json") && !exists(RPLUGIN_THEME_DIR "/dark/manifest.json"),
          "the older update's Dark is still there");
    archive("dark");
    CHECK(strcmp(usb_install(), "ok\n") == 0 && exists(RPLUGIN_THEME_DIR "/dark/manifest.json"),
          "a Dark package replaces the copy without a manifest");
    CHECK(remote_plugin_remove("dark") == 0 && !exists(RPLUGIN_THEME_DIR "/dark"), "and is removed again");
    CHECK(remote_plugin_remove("evil") == 0, "and goes again");
    static const char *const unsafe[] = { "symlink", "hardlink", "dotdot", "absolute" };
    for (int i = 0; i < 4; i++) {
        archive(unsafe[i]);
        const char *r = usb_install();
        char what[96];
        snprintf(what, sizeof(what), "an archive with a %s entry is refused before it is unpacked", unsafe[i]);
        CHECK(strncmp(r, refused, strlen(refused)) == 0 && strstr(r, ": archive refused") && !remote_plugin_theme_installed("evil"),
              what);
    }
    {
        /* BusyBox tar lists a hard link as a plain file "... same -> theme.json": the " -> " check
         * refuses it before root unpacks it */
        char old_path[4096];
        busybox_tar_on(TEST_ROOT "/busybox", old_path, sizeof(old_path));
        archive("hardlink");
        const char *r = usb_install();
        CHECK(strncmp(r, refused, strlen(refused)) == 0 && strstr(r, ": archive refused") && !remote_plugin_theme_installed("evil"),
              "a hard link in BusyBox tar's listing is refused before it is unpacked");
        setenv("PATH", old_path, 1);
    }
    CHECK(!exists(TEST_ROOT "/dotdot.txt") && !exists(RPLUGIN_WORK_DIR "/dotdot.txt") && !exists(TEST_ROOT "/absolute.txt") &&
              !exists(TEST_ROOT "/outside") && !exists(RPLUGIN_WORK_DIR "/unpack"),
          "nothing landed outside the unpack folder, which is gone");

    /* A package over RF (RF_MSG_BLOB_*, 22-byte chunks): a damaged chunk, its retry, an END with
     * chunks missing (refused, kept for the resume), the START again resuming at the first missing
     * chunk, then the END with the right digest installs it */
    {
        archive("plain");
        static uint8_t pkgbuf[16384];
        FILE *af = fopen(RPLUGIN_WORK_DIR "/pkg.tar.gz", "rb");
        size_t plen = af ? fread(pkgbuf, 1, sizeof(pkgbuf), af) : 0;
        if (af) fclose(af);
        unlink(RPLUGIN_WORK_DIR "/pkg.tar.gz");
        uint32_t chunks = (uint32_t)((plen + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES);
        CHECK(plen > 0 && chunks >= 3, "a package to send");
        uint32_t crc = rf_crc32(pkgbuf, plen);
        uint8_t digest[32];
        sha256_hash(pkgbuf, plen, digest);
        rf_frame_t f;
        uint8_t seq = 0x30;
        uint8_t sp[25] = { RF_BLOB_KIND_PLUGIN, RF_BLOB_FMT_TGZ };
        for (int i = 0; i < 4; i++) {
            sp[2 + i] = (uint8_t)((uint32_t)plen >> (8 * i));
            sp[6 + i] = (uint8_t)(crc >> (8 * i));
        }
#define BLOB_ACK() (s_sent[s_nsent - 1])
#define SEND_CHUNK(c, corrupt) do { \
            uint8_t cp[25] = { 0 }; \
            size_t off = (size_t)(c) * RF_BLOB_CHUNK_BYTES; \
            size_t k = plen - off < RF_BLOB_CHUNK_BYTES ? plen - off : RF_BLOB_CHUNK_BYTES; \
            cp[0] = (uint8_t)(c); cp[1] = (uint8_t)((c) >> 8); cp[2] = (uint8_t)k; \
            memcpy(&cp[3], pkgbuf + off, k); \
            if (corrupt) cp[3] ^= 0xFF; \
            rf_build_frame(&f, 1, RF_MSG_BLOB_CHUNK, seq++, RF_FLAG_ACK_REQ, cp, 3 + k); \
            remote_plugin_handle_frame(&f); \
        } while (0)
        uint8_t ep[25] = { 1 };
        memcpy(&ep[1], digest, 20);

        s_nsent = 0;
        rf_build_frame(&f, 1, RF_MSG_BLOB_START, seq++, RF_FLAG_ACK_REQ, sp, 10);
        remote_plugin_handle_frame(&f);
        CHECK(s_nsent == 1 && BLOB_ACK().payload[1] == RF_BLOB_OK, "the remote takes a package START");
        SEND_CHUNK(0u, true);  /* damaged on the air */
        SEND_CHUNK(0u, false); /* the retry overwrites it */
        for (uint32_t c = 1; c + 1 < chunks; c++) SEND_CHUNK(c, false);
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_OK && BLOB_ACK().payload[2] == (uint8_t)(chunks - 1),
              "each chunk is acknowledged with the count received in a row");
        rf_build_frame(&f, 1, RF_MSG_BLOB_END, seq++, RF_FLAG_ACK_REQ, ep, 21);
        remote_plugin_handle_frame(&f);
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_BAD_DIGEST && !remote_plugin_theme_installed("evil"),
              "an END with the last chunk missing is refused");
        rf_build_frame(&f, 1, RF_MSG_BLOB_START, seq++, RF_FLAG_ACK_REQ, sp, 10);
        remote_plugin_handle_frame(&f);
        uint32_t resume = (uint32_t)BLOB_ACK().payload[2] | (uint32_t)BLOB_ACK().payload[3] << 8;
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_OK && resume == chunks - 1,
              "the START again resumes at the first missing chunk, the retried one kept");
        SEND_CHUNK(chunks - 1, false);
        uint8_t bad[25] = { 1 };
        memcpy(&bad[1], digest, 20);
        bad[1] ^= 1;
        rf_build_frame(&f, 1, RF_MSG_BLOB_END, seq++, RF_FLAG_ACK_REQ, bad, 21);
        remote_plugin_handle_frame(&f);
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_BAD_DIGEST && !remote_plugin_theme_installed("evil"),
              "a wrong SHA-256 in the END is refused");
        /* a complete blob whose digest failed is not kept: it is sent whole again */
        rf_build_frame(&f, 1, RF_MSG_BLOB_START, seq++, RF_FLAG_ACK_REQ, sp, 10);
        remote_plugin_handle_frame(&f);
        for (uint32_t c = 0; c < chunks; c++) SEND_CHUNK(c, false);
        rf_build_frame(&f, 1, RF_MSG_BLOB_END, seq++, RF_FLAG_ACK_REQ, ep, 21);
        remote_plugin_handle_frame(&f);
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_OK && remote_plugin_theme_installed("evil"),
              "with every chunk and the right digest the package installs");
        rf_build_frame(&f, 1, RF_MSG_BLOB_END, seq++, RF_FLAG_ACK_REQ, ep, 21);
        remote_plugin_handle_frame(&f);
        CHECK(BLOB_ACK().payload[1] == RF_BLOB_OK, "a repeated END (its ACK lost) gets the same answer");
        CHECK(!exists(RPLUGIN_BLOB_PATH), "the received blob is gone after the install");
        CHECK(remote_plugin_remove("evil") == 0, "and the theme goes again");
#undef SEND_CHUNK
#undef BLOB_ACK
    }

    /* the modes of an installed file: 0755 or 0644, never setuid, setgid or writable by others */
    theme_pkg(pkg, "modes", "1.0.0", NULL);
    put(TEST_ROOT "/pkg/run.sh", "#!/bin/sh\n");
    chmod(TEST_ROOT "/pkg/run.sh", 06777);
    put(TEST_ROOT "/pkg/data.bin", "x");
    chmod(TEST_ROOT "/pkg/data.bin", 0666);
    struct stat mst;
    CHECK(install(pkg, err, sizeof(err)) == 0, "a theme with a setuid file installs");
    CHECK(stat(RPLUGIN_THEME_DIR "/modes/run.sh", &mst) == 0 && (mst.st_mode & 07777) == 0755,
          "the setuid program is 0755");
    CHECK(stat(RPLUGIN_THEME_DIR "/modes/data.bin", &mst) == 0 && (mst.st_mode & 07777) == 0644,
          "a file others could write is 0644");

    /* the work folder and a USB request must be remote_ui's own: an app (another uid) may write /tmp */
    archive("plain");
    s_foreign = RPLUGIN_WORK_DIR;
    usb_install();
    s_foreign = NULL;
    CHECK(!remote_plugin_theme_installed("evil"), "a work folder of another uid: nothing is installed");
    chmod(RPLUGIN_WORK_DIR, 0755);
    usb_install();
    chmod(RPLUGIN_WORK_DIR, 0700);
    CHECK(!remote_plugin_theme_installed("evil"), "a work folder others can read: nothing is installed");
    s_foreign = RPLUGIN_TRIGGER_DIR "/trigger_plugin_install";
    usb_install();
    s_foreign = NULL;
    CHECK(!remote_plugin_theme_installed("evil") && !exists(RPLUGIN_TRIGGER_DIR "/trigger_plugin_install"),
          "a request file of another uid is ignored, and removed");
    CHECK(strcmp(usb_install(), "ok\n") == 0 && remote_plugin_theme_installed("evil"), "remote_ui's own request installs");

    /* last: the check of the USB requests, once a second, has seen the later clock after this */
    start_in_the_gap("a package", RF_BLOB_KIND_PLUGIN, remote_plugin_handle_frame, remote_plugin_blob_active,
                     remote_plugin_tick, RPLUGIN_BLOB_IDLE_MS + 1);
    remote_blob_register(&s_gap_kind);
    start_in_the_gap("another blob", s_gap_kind.kind, remote_blob_handle_frame, remote_blob_active, blob_tick, 60001);

    /* taken off the cradle before the end: the whole blob waits, and a resumed START is checked too */
    {
        remote_blob_register(&s_pw_kind);
        const uint32_t n = 40;
        uint8_t *d = pw_data(n);
        uint32_t crc = pw_crc(d, n * RF_OTA_DATA_BYTES), resume = 0;
        s_on_power = true;
        CHECK(pw_start(n * RF_OTA_DATA_BYTES, crc, &resume) == RF_BLOB_OK && resume == 0, "a blob on external power starts");
        pw_chunks(d, 0, n);
        s_on_power = false;
        CHECK(pw_end(d, n * RF_OTA_DATA_BYTES) == RF_BLOB_NO_POWER && exists(s_pw_kind.path),
              "END on battery: refused, the received blob is kept");
        CHECK(pw_start(n * RF_OTA_DATA_BYTES, crc, NULL) == RF_BLOB_NO_POWER, "a START that resumes is refused on battery");
        s_on_power = true;
        CHECK(pw_start(n * RF_OTA_DATA_BYTES, crc, &resume) == RF_BLOB_OK && resume == n,
              "back on the cradle: it resumes at its end");
        CHECK(pw_end(d, n * RF_OTA_DATA_BYTES) == RF_BLOB_OK && s_pw_installed == 1, "and installs");
        free(d);
    }
    /* a resume above chunk 65535 (a blob over 1.7 MB): 24 bits */
    {
        const uint32_t n = 70000, have = 65537;
        uint8_t *d = pw_data(n);
        uint32_t crc = pw_crc(d, (size_t)n * RF_OTA_DATA_BYTES), resume = 0;
        CHECK(pw_start(n * RF_OTA_DATA_BYTES, crc, &resume) == RF_BLOB_OK && resume == 0, "a 1.8 MB blob starts");
        pw_chunks(d, 0, have);
        CHECK(pw_end(d, (size_t)n * RF_OTA_DATA_BYTES) == RF_BLOB_BAD_DIGEST, "END before the last chunk: refused, kept");
        CHECK(pw_start(n * RF_OTA_DATA_BYTES, crc, &resume) == RF_BLOB_OK && resume == have,
              "the next START resumes at chunk 65537");
        pw_chunks(d, have, n);
        CHECK(pw_end(d, (size_t)n * RF_OTA_DATA_BYTES) == RF_BLOB_OK && s_pw_installed == 2, "the rest arrives whole");
        free(d);
    }

    snprintf(p, sizeof(p), "%s", TEST_ROOT);
    rmrf(p);
    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] remote_plugin: all passed\n");
    return 0;
}
