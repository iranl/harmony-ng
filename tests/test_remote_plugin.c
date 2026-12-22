/* Remote plugins on the remote (payload/source/remote/remote_plugin.c): installing, updating and
 * removing themes (plugin and bundled ones, the removal marker firmware updates honour), apps
 * staged beside the installed version, the room check, and the list the Hub asks for (with the
 * remote's free space at its end).
 *
 * Built with the plugin folders in a test folder (-DRPLUGIN_THEME_DIR=... see the suite) and
 * -Wl,--wrap= for statvfs (the free space), uname (a Linux 6.18 kernel), rf_send_frame (what goes
 * to the Hub) and the app runtime calls that need root (the --check under another uid). */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "rf_proto.h"
#include "remote_plugin.h"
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
void __wrap_remote_plugin_app_prepare_data(const char *dir) { (void)dir; }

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

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---------------------------------------------------------------- the checks */

int main(void) {
    char err[192], p[300];
    const char *pkg = TEST_ROOT "/pkg";
    rmrf(TEST_ROOT);
    mkdir(TEST_ROOT, 0755);
    mkdir(RPLUGIN_THEME_DIR, 0755);
    mkdir(RPLUGIN_APP_DIR, 0755);

    CHECK(remote_plugin_api_version() == RF_REMOTE_PLUGIN_API && remote_theme_api_version() == RF_REMOTE_THEME_API,
          "a Linux 6.18 remote reports the plugin and theme API");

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
    put(RPLUGIN_OTA_PKG_THEMES "/dark/theme.json", "{\"v\":2}");
    theme_pkg(RPLUGIN_THEME_DIR "/aurora", "aurora", "1.0.0", ",\"bundled\": true");  /* untouched */
    theme_pkg(RPLUGIN_THEME_DIR "/dusk", "dusk", "2.0.0", NULL);                      /* a package */
    put(RPLUGIN_THEME_DIR "/.tide.removed", "");                                       /* removed */
    put(RPLUGIN_THEME_DIR "/dark/theme.json", "{\"v\":1}");                            /* built in */
    put(RPLUGIN_THEME_DIR "/stray.tmp", "x");
    CHECK(system(RPLUGIN_OTA_THEME_SYNC_SH) == 0, "the update's theme step runs");
    CHECK(file_has(RPLUGIN_THEME_DIR "/aurora/manifest.json", "\"1.0.1\""), "an untouched bundled theme is updated");
    CHECK(file_has(RPLUGIN_THEME_DIR "/dusk/manifest.json", "\"2.0.0\""), "a theme installed from a package is kept");
    CHECK(!exists(RPLUGIN_THEME_DIR "/tide") && exists(RPLUGIN_THEME_DIR "/.tide.removed"),
          "a removed theme does not come back");
    CHECK(file_has(RPLUGIN_THEME_DIR "/dark/theme.json", "\"v\":2"), "a built-in theme is updated");
    CHECK(!exists(RPLUGIN_THEME_DIR "/stray.tmp"), "loose files go");

    snprintf(p, sizeof(p), "%s", TEST_ROOT);
    rmrf(p);
    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] remote_plugin: all passed\n");
    return 0;
}
