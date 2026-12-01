/*
 * hub_log.h: the level file and the debug flag, the names, and which lines each level prints.
 *
 * Build: gcc -Wall -O2 -Ipayload/source tests/test_hub_log.c -o test_hub_log
 * The files live in a temporary folder made at start (LOG_CONFIG_PATH and DEBUG_LOG_CONFIG
 * point at it), so the test touches nothing of the machine.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_level_path[256];
static char g_flag_path[256];
#define LOG_CONFIG_PATH g_level_path
#define DEBUG_LOG_CONFIG g_flag_path
#include "hub_log.h"

int g_log_level = LOG_LVL_DEFAULT;
static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { g_failures++; fprintf(stderr, "  FAIL %s\n", msg); } \
    else fprintf(stderr, "  PASS %s\n", msg); \
} while (0)

/* What the five macros print at one level, stdout caught in a temporary file */
static void printed_at(int lvl, char *out, size_t outsz) {
    fflush(stdout);
    FILE *cap = tmpfile();
    int saved = dup(STDOUT_FILENO);
    dup2(fileno(cap), STDOUT_FILENO);
    g_log_level = lvl;
    HUB_LOG_ERROR("e");
    HUB_LOG_WARN("w");
    HUB_LOG_NOTICE("n");
    HUB_LOG_INFO("i");
    HUB_LOG_DEV("v");
    HUB_LOG_DEBUG("d");
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    rewind(cap);
    size_t n = fread(out, 1, outsz - 1, cap);
    out[n] = '\0';
    fclose(cap);
}

static int file_has(const char *path, const char *want) {
    char buf[32] = {0};
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strcmp(buf, want) == 0;
}

int main(void) {
    char dir[] = "/tmp/test_hub_log.XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    snprintf(g_level_path, sizeof(g_level_path), "%s/log_level", dir);
    snprintf(g_flag_path, sizeof(g_flag_path), "%s/debug_logging.conf", dir);

    /* Names and parsing */
    CHECK(strcmp(hub_log_level_name(LOG_LVL_ERROR), "error") == 0, "name of 0");
    CHECK(strcmp(hub_log_level_name(LOG_LVL_DEV), "developer") == 0, "name of 2");
    CHECK(strcmp(hub_log_level_name(99), "unknown") == 0, "name of 99");
    CHECK(hub_log_parse_level("2") == 2, "parse 2");
    CHECK(hub_log_parse_level("developer") == 2, "parse developer (the name the API returns)");
    CHECK(hub_log_parse_level("Debug") == 3, "parse Debug");
    CHECK(hub_log_parse_level("quiet") == 0, "parse quiet");
    CHECK(hub_log_parse_level("abc") == -1, "abc refused");
    CHECK(hub_log_parse_level("4") == -1, "4 refused");
    CHECK(hub_log_parse_level("-1") == -1, "-1 refused");
    CHECK(hub_log_parse_level("") == -1, "empty refused");
    CHECK(hub_log_parse_level(NULL) == -1, "NULL refused");

    /* Which lines each level prints */
    char out[256];
    printed_at(LOG_LVL_ERROR, out, sizeof(out));
    CHECK(strcmp(out, "[-] e\n[!] w\n") == 0, "level 0: errors and warnings");
    printed_at(LOG_LVL_DEFAULT, out, sizeof(out));
    CHECK(strcmp(out, "[-] e\n[!] w\n[+] n\n[*] i\n") == 0, "level 1: adds notices and default steps");
    printed_at(LOG_LVL_DEV, out, sizeof(out));
    CHECK(strcmp(out, "[-] e\n[!] w\n[+] n\n[*] i\n[*] v\n") == 0, "level 2: adds developer lines");
    printed_at(LOG_LVL_DEBUG, out, sizeof(out));
    CHECK(strcmp(out, "[-] e\n[!] w\n[+] n\n[*] i\n[*] v\n[DBG] d\n") == 0, "level 3: everything");

    /* Saved level and debug flag */
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEFAULT, "no file: default");
    CHECK(hub_log_save_level(LOG_LVL_DEV) == 0, "save 2");
    CHECK(file_has(g_level_path, "2\n"), "file holds 2");
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEV, "2 reads back");
    CHECK(access(g_flag_path, F_OK) != 0, "no debug flag at 2");

    /* A flag made by hand wins over a saved level below 3 (hub_btstack follows the flag) */
    FILE *df = fopen(g_flag_path, "w");
    if (df) fclose(df);
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEBUG, "flag made by hand: debug");

    CHECK(hub_log_save_level(LOG_LVL_DEBUG) == 0, "save 3");
    CHECK(access(g_flag_path, F_OK) == 0, "flag made at 3");
    CHECK(hub_log_save_level(LOG_LVL_ERROR) == 0, "save 0");
    CHECK(access(g_flag_path, F_OK) != 0, "flag removed below 3");
    CHECK(hub_log_read_saved_level() == LOG_LVL_ERROR, "0 reads back");
    CHECK(hub_log_save_level(4) == -1, "4 not saved");
    CHECK(file_has(g_level_path, "0\n"), "file still holds 0");

    /* A file that cannot be written is reported */
    char saved_path[256];
    snprintf(saved_path, sizeof(saved_path), "%s", g_level_path);
    snprintf(g_level_path, sizeof(g_level_path), "%s/missing/log_level", dir);
    CHECK(hub_log_save_level(LOG_LVL_DEV) == -1, "failed write reported");
    snprintf(g_level_path, sizeof(g_level_path), "%s", saved_path);

    unlink(g_level_path);
    unlink(g_flag_path);
    rmdir(dir);
    if (g_failures) {
        fprintf(stderr, "[-] test_hub_log: %d checks failed\n", g_failures);
        return 1;
    }
    fprintf(stderr, "[+] test_hub_log: all checks passed\n");
    return 0;
}
