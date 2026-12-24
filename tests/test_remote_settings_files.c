/*
 * test_remote_settings_files.c - the remote's settings, Hub config and usage files.
 *
 *  1. A write that fails part way (here: a file size limit, RLIMIT_FSIZE, as a stand-in for a
 *     reset or a full flash in the middle of the write) must leave the previous file whole.
 *     The files used to be truncated and rewritten in place.
 *  2. Settings read from the file are range checked like the Settings screens set them: key
 *     light mode 0-2, night hours 0-23, accelerometer rate 10/25/50/100 Hz, log level 0-3.
 *     A settings push from the Hub with an accelerometer rate the remote does not offer is
 *     ignored.
 *
 * Run with the mock library and a fresh mock root (the /data files live there):
 *   HARMONY_MOCK_DIR=<dir> LD_PRELOAD=libmock_hardware.so ./test_remote_settings_files
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <sys/stat.h>

#include "remote/remote_state.h"
#include "remote/remote_config.h"
#include "remote/remote_rf_sync.h"
#include "remote/remote_theme.h"

static int s_fail;
#define CHECK(cond, msg) do { if (!(cond)) { printf("[-] %s\n", msg); s_fail = 1; } else printf("[+] %s\n", msg); } while (0)

static char s_mock[256];

static size_t read_mock(const char *data_name, char *buf, size_t size) {
    char p[400];
    snprintf(p, sizeof(p), "%s/data/%s", s_mock, data_name);
    FILE *f = fopen(p, "r");
    if (!f) { buf[0] = '\0'; return 0; }
    size_t n = fread(buf, 1, size - 1, f);
    buf[n] = '\0';
    fclose(f);
    return n;
}

static void write_mock(const char *data_name, const char *text) {
    char p[400];
    snprintf(p, sizeof(p), "%s/data/%s", s_mock, data_name);
    FILE *f = fopen(p, "w");
    if (f) { fputs(text, f); fclose(f); }
}

/* Writes larger than the limit fail with EFBIG, as a write cut off by a reset would end */
static void limit_file_size(rlim_t bytes) {
    struct rlimit rl = { bytes, bytes };
    signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &rl);
}

static void unlimit_file_size(void) {
    struct rlimit rl;
    getrlimit(RLIMIT_FSIZE, &rl);
    rl.rlim_cur = rl.rlim_max;
    setrlimit(RLIMIT_FSIZE, &rl);
}

int main(void) {
    const char *md = getenv("HARMONY_MOCK_DIR");
    snprintf(s_mock, sizeof(s_mock), "%s", md && md[0] ? md : "/tmp/harmony_mock");
    g_rf_link_connected = false;
    g_rf_fd = -1;

    /* 1a. Settings file */
    g_brightness_val = 3;
    save_settings_conf();
    char before[4096], after[4096];
    size_t n_before = read_mock("remote_settings.conf", before, sizeof(before));
    CHECK(n_before > 200 && strstr(before, "brightness=3"), "settings saved");
    g_brightness_val = 4;
    /* hard limit can only go down: the rest of the test runs in a child */
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        limit_file_size(64);
        save_settings_conf();
        _exit(0);
    }
    int st;
    waitpid(pid, &st, 0);
    read_mock("remote_settings.conf", after, sizeof(after));
    CHECK(strcmp(before, after) == 0, "a settings write cut short leaves the previous file whole");

    /* 1b. Hub config file */
    g_rf_device_count = 1;
    snprintf(g_rf_devices[0].id, sizeof(g_rf_devices[0].id), "%s", "3");
    snprintf(g_rf_devices[0].name, sizeof(g_rf_devices[0].name), "%s", "TV");
    g_config_version = 5;
    save_rf_config();
    n_before = read_mock("remote_rf_config.json", before, sizeof(before));
    CHECK(n_before > 20, "Hub config saved");
    g_config_version = 6;
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        limit_file_size(16);
        save_rf_config();
        _exit(0);
    }
    waitpid(pid, &st, 0);
    read_mock("remote_rf_config.json", after, sizeof(after));
    CHECK(strcmp(before, after) == 0, "a Hub config write cut short leaves the previous file whole");

    /* 1c. Usage counts */
    record_activity_start("10");
    record_activity_start("11");
    flush_activity_usage();
    n_before = read_mock("remote_activity_usage.conf", before, sizeof(before));
    CHECK(strstr(before, "10=1") && strstr(before, "11=1"), "usage counts saved");
    record_activity_start("10");
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        limit_file_size(4);
        flush_activity_usage();
        _exit(0);
    }
    waitpid(pid, &st, 0);
    read_mock("remote_activity_usage.conf", after, sizeof(after));
    CHECK(strcmp(before, after) == 0, "a usage write cut short leaves the previous file whole");
    unlimit_file_size();

    /* 2. Range checks */
    write_mock("remote_settings.conf",
               "btn_backlight=3\nnight_start=30\nnight_end=-1\nlog_level=9\n");
    g_btn_backlight_mode = 1;
    load_settings_conf();
    CHECK(g_btn_backlight_mode >= 0 && g_btn_backlight_mode <= 2, "key light mode out of range is not taken");
    CHECK(g_night_start_hour >= 0 && g_night_start_hour <= 23 && g_night_end_hour >= 0 && g_night_end_hour <= 23,
          "night hours out of range are not taken");
    CHECK(g_log_level >= LOG_LEVEL_ERR && g_log_level <= LOG_LEVEL_DEBUG, "log level out of range is not taken");

    /* 3. A settings file without a theme gives Colourful; a named theme is kept */
    char theme_dir[400];
    snprintf(theme_dir, sizeof(theme_dir), "%s/data/themes", s_mock);
    mkdir(theme_dir, 0755);
    snprintf(theme_dir, sizeof(theme_dir), "%s/data/themes/colourful", s_mock);
    mkdir(theme_dir, 0755);
    write_mock("themes/colourful/theme.json", "{\"name\": \"Colourful\"}");
    write_mock("remote_settings.conf", "brightness=2\n");
    load_settings_conf();
    CHECK(strcmp(g_theme.name, "colourful") == 0, "settings without a theme load Colourful");
    snprintf(theme_dir, sizeof(theme_dir), "%s/data/themes/aurora", s_mock);
    mkdir(theme_dir, 0755);
    write_mock("themes/aurora/theme.json",
               "{\"name\":\"Aurora\",\"assets\":\"colourful\",\"palette\":{\"accent\":\"#00FF00\"}}");
    write_mock("remote_settings.conf", "theme=aurora\n");
    load_settings_conf();
    CHECK(!strcmp(g_theme.name, "aurora") && !strcmp(g_theme.label, "Aurora") &&
          !strcmp(g_theme_manual, "aurora") && g_theme.pal.accent == 0x07e0 &&
          !strcmp(g_theme.dir, THEME_DIR "/colourful"), "a palette keeps its own identity and shares artwork");
    write_mock("themes/aurora/theme.json", "{\"assets\":\"../other\"}");
    theme_load("aurora");
    CHECK(!strcmp(g_theme.dir, THEME_DIR "/aurora"), "shared artwork must come from a sibling theme");
    write_mock("remote_settings.conf", "theme=classic\n");
    load_settings_conf();
    CHECK(strcmp(g_theme.name, "classic") == 0, "a theme named in the settings is kept");

    rf_frame_t f;
    memset(&f, 0, sizeof(f));
    f.msg_type = RF_MSG_SETTINGS_PUSH;
    f.payload[0] = 3;
    f.payload[3] = 0;
    f.payload[4] = 30;
    f.payload[11] = 7; /* the accelerometer rate of older Hubs: ignored */
    g_no_screen_mode = false;
    handle_hub_frame_remote(&f);
    CHECK(g_timeout_seconds == 30, "a settings push with the old accelerometer rate byte is still applied");
    write_mock("themes/aurora/theme.json", "{\"name\":\"Aurora\",\"assets\":\"colourful\"}");
    f.payload[21] = 5;
    handle_hub_frame_remote(&f);
    CHECK(!strcmp(g_theme.name, "aurora") && !strcmp(g_theme.dir, THEME_DIR "/colourful"),
          "a settings push selects Aurora and shares the Colourful assets");
    f.payload[21] = 255;
    handle_hub_frame_remote(&f);
    CHECK(!strcmp(g_theme.name, "aurora"), "an unknown theme ID keeps the previous choice");
    f.payload[21] = rf_theme_id("dark"); /* a catalog package this remote does not have */
    handle_hub_frame_remote(&f);
    CHECK(!strcmp(g_theme.name, "aurora") && !strcmp(g_theme_manual, "aurora"),
          "a theme the remote does not have keeps the previous choice, not Classic");

    /* 4. Navigation keys: the Hub config keeps the keys of each activity and of "-1" (no activity
     * running), the settings file the mode (RF_NAV_KEYS_*); an older file's 1 is the old switch */
    g_rf_activity_count = 2;
    memset(&g_rf_activities[0], 0, sizeof(g_rf_activities[0]));
    memset(&g_rf_activities[1], 0, sizeof(g_rf_activities[1]));
    snprintf(g_rf_activities[0].id, sizeof(g_rf_activities[0].id), "%s", "40001");
    snprintf(g_rf_activities[0].name, sizeof(g_rf_activities[0].name), "%s", "Watch TV");
    snprintf(g_rf_activities[1].id, sizeof(g_rf_activities[1].id), "%s", "40002");
    snprintf(g_rf_activities[1].name, sizeof(g_rf_activities[1].name), "%s", "Music");
    const uint16_t watch_keys[RF_NAV_ROLE_COUNT] = {0x0052, 0x0051, 0x0050, 0x004F, 0x0058, 0x0225};
    const uint16_t off_keys[RF_NAV_ROLE_COUNT] = {0x0FF0, 0x0FF1, 0x0FF3, 0x0FF5, 0x0FF2, 0x0FF4};
    memcpy(g_rf_activities[0].nav_keys, watch_keys, sizeof(watch_keys));
    memcpy(g_off_nav_keys, off_keys, sizeof(off_keys));
    save_rf_config();
    memset(g_rf_activities[0].nav_keys, 0xAA, sizeof(g_rf_activities[0].nav_keys));
    memset(g_rf_activities[1].nav_keys, 0xAA, sizeof(g_rf_activities[1].nav_keys));
    memset(g_off_nav_keys, 0xAA, sizeof(g_off_nav_keys));
    load_rf_config();
    int keys_ok = g_rf_activity_count == 2 && memcmp(g_off_nav_keys, off_keys, sizeof(off_keys)) == 0;
    for (int i = 0; keys_ok && i < g_rf_activity_count; i++) {
        if (strcmp(g_rf_activities[i].id, "40001") == 0)
            keys_ok = memcmp(g_rf_activities[i].nav_keys, watch_keys, sizeof(watch_keys)) == 0;
        else
            for (int r = 0; r < RF_NAV_ROLE_COUNT; r++) keys_ok = keys_ok && g_rf_activities[i].nav_keys[r] == 0;
    }
    CHECK(keys_ok, "the Hub config keeps each activity's navigation keys and the no-activity keys");

    write_mock("remote_rf_config.json", "{\"version\": 9, \"activities\": [{\"id\": \"40001\", \"name\": \"Watch TV\"}]}");
    memset(g_off_nav_keys, 0xAA, sizeof(g_off_nav_keys));
    load_rf_config();
    keys_ok = g_rf_activity_count == 1;
    for (int r = 0; r < RF_NAV_ROLE_COUNT; r++)
        keys_ok = keys_ok && g_off_nav_keys[r] == 0 && g_rf_activities[0].nav_keys[r] == 0;
    CHECK(keys_ok, "a Hub config saved before navigation keys loads none");

    const struct { int mode; int legacy; int per_activity; } modes[] = {
        {RF_NAV_KEYS_NONE, 0, 0}, {RF_NAV_KEYS_LEGACY, 1, 0}, {RF_NAV_KEYS_PER_ACTIVITY, 0, 1}};
    int modes_ok = 1;
    for (int i = 0; i < 3; i++) {
        g_physical_nav_enabled = modes[i].legacy;
        g_nav_keys_per_activity = modes[i].per_activity;
        save_settings_conf();
        char conf[4096], want[32];
        read_mock("remote_settings.conf", conf, sizeof(conf));
        snprintf(want, sizeof(want), "\nphysical_nav=%d\n", modes[i].mode);
        g_physical_nav_enabled = !modes[i].legacy;
        g_nav_keys_per_activity = !modes[i].per_activity;
        load_settings_conf();
        modes_ok = modes_ok && strstr(conf, want) && g_physical_nav_enabled == (bool)modes[i].legacy &&
                   g_nav_keys_per_activity == (bool)modes[i].per_activity;
    }
    CHECK(modes_ok, "the settings file keeps the navigation key mode (physical_nav 0, 1 or 2)");

    if (s_fail) {
        printf("[-] test_remote_settings_files: FAILED\n");
        return 1;
    }
    printf("[+] test_remote_settings_files: all checks passed\n");
    return 0;
}
