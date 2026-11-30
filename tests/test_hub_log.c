/*
 * Unit test for hub_log.h logging levels and persistent configuration.
 *
 * Build: gcc -Wall -O2 -Ipayload/source -DLOG_CONFIG_PATH=\"/tmp/test_log_level\" \
 *            -DDEBUG_LOG_CONFIG=\"/tmp/test_debug_logging.conf\" tests/test_hub_log.c -o tests/test_hub_log
 */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <unistd.h>

#define LOG_CONFIG_PATH "/tmp/test_log_level"
#define DEBUG_LOG_CONFIG "/tmp/test_debug_logging.conf"
#include "hub_log.h"

int g_log_level = LOG_LVL_DEFAULT;
static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        g_failures++; \
        printf("  FAIL %s\n", msg); \
    } else { \
        printf("  PASS %s\n", msg); \
    } \
} while (0)

int main(void) {
    printf("[-] test_hub_log: testing log levels and config\n");

    /* 1. Level values and ordering */
    CHECK(LOG_LVL_ERROR == 0, "LOG_LVL_ERROR is 0");
    CHECK(LOG_LVL_DEFAULT == 1, "LOG_LVL_DEFAULT is 1");
    CHECK(LOG_LVL_DEV == 2, "LOG_LVL_DEV is 2");
    CHECK(LOG_LVL_DEBUG == 3, "LOG_LVL_DEBUG is 3");

    /* 2. Level names */
    CHECK(strcmp(hub_log_level_name(LOG_LVL_ERROR), "error") == 0, "name for error");
    CHECK(strcmp(hub_log_level_name(LOG_LVL_DEFAULT), "default") == 0, "name for default");
    CHECK(strcmp(hub_log_level_name(LOG_LVL_DEV), "developer") == 0, "name for developer");
    CHECK(strcmp(hub_log_level_name(LOG_LVL_DEBUG), "debug") == 0, "name for debug");
    CHECK(strcmp(hub_log_level_name(99), "unknown") == 0, "name for unknown level");

    /* 3. Default fallback when no config exists */
    unlink(LOG_CONFIG_PATH);
    unlink(DEBUG_LOG_CONFIG);
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEFAULT, "default fallback when no config file");

    /* 4. Legacy debug flag fallback */
    FILE *df = fopen(DEBUG_LOG_CONFIG, "w");
    if (df) {
        fclose(df);
        CHECK(hub_log_read_saved_level() == LOG_LVL_DEBUG, "fallback to debug when debug_logging.conf exists");
        unlink(DEBUG_LOG_CONFIG);
    }

    /* 5. Save and read back each level */
    hub_log_save_level(LOG_LVL_DEV);
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEV, "saved dev level reads back");
    CHECK(access(DEBUG_LOG_CONFIG, F_OK) != 0, "debug_logging.conf absent on dev level");

    hub_log_save_level(LOG_LVL_DEBUG);
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEBUG, "saved debug level reads back");
    CHECK(access(DEBUG_LOG_CONFIG, F_OK) == 0, "debug_logging.conf touched on debug level");

    hub_log_save_level(LOG_LVL_ERROR);
    CHECK(hub_log_read_saved_level() == LOG_LVL_ERROR, "saved error level reads back");
    CHECK(access(DEBUG_LOG_CONFIG, F_OK) != 0, "debug_logging.conf removed when dropping below debug");

    hub_log_save_level(LOG_LVL_DEFAULT);
    CHECK(hub_log_read_saved_level() == LOG_LVL_DEFAULT, "saved default level reads back");

    /* Cleanup */
    unlink(LOG_CONFIG_PATH);
    unlink(DEBUG_LOG_CONFIG);

    if (g_failures) {
        printf("[-] test_hub_log: %d checks failed\n", g_failures);
        return 1;
    }
    printf("[+] test_hub_log: all checks passed\n");
    return 0;
}
