#ifndef HUB_LOG_H
#define HUB_LOG_H

#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>

/*
 * Harmony unified log levels:
 * 0 = Errors and critical warnings only
 * 1 = Default: production quiet, lifecycle milestones (daemon start/stop, activity switches, link status)
 * 2 = Developer: verbose diagnostics (button presses, orchestrator intermediate steps, API, MQTT)
 * 3 = Debug: wire traces, raw CC2544 reports, BLE packet dumps, hex dumps
 */
#define LOG_LVL_ERROR   0
#define LOG_LVL_DEFAULT 1
#define LOG_LVL_DEV     2
#define LOG_LVL_DEBUG   3

#ifndef LOG_CONFIG_PATH
#define LOG_CONFIG_PATH "/data/harmony/config/log_level"
#endif
#ifndef DEBUG_LOG_CONFIG
#define DEBUG_LOG_CONFIG "/data/harmony/debug_logging.conf"
#endif

extern int g_log_level;

#define LOG_ERROR(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_ERROR) { \
        printf("[-] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define LOG_WARN(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_ERROR) { \
        printf("[!] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define LOG_NOTICE(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEFAULT) { \
        printf("[+] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define LOG_DEV(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEV) { \
        printf("[*] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define LOG_DEBUG(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEBUG) { \
        printf("[DBG] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

static inline int hub_log_read_saved_level(void) {
    FILE *f = fopen(LOG_CONFIG_PATH, "r");
    if (f) {
        int lvl = LOG_LVL_DEFAULT;
        if (fscanf(f, "%d", &lvl) == 1 && lvl >= LOG_LVL_ERROR && lvl <= LOG_LVL_DEBUG) {
            fclose(f);
            return lvl;
        }
        fclose(f);
    }
    if (access(DEBUG_LOG_CONFIG, F_OK) == 0) {
        return LOG_LVL_DEBUG;
    }
    return LOG_LVL_DEFAULT;
}

static inline void hub_log_save_level(int lvl) {
    if (lvl < LOG_LVL_ERROR || lvl > LOG_LVL_DEBUG) return;
    FILE *f = fopen(LOG_CONFIG_PATH ".tmp", "w");
    if (f) {
        fprintf(f, "%d\n", lvl);
        fclose(f);
        rename(LOG_CONFIG_PATH ".tmp", LOG_CONFIG_PATH);
    }
    if (lvl >= LOG_LVL_DEBUG) {
        FILE *df = fopen(DEBUG_LOG_CONFIG, "w");
        if (df) fclose(df);
    } else {
        unlink(DEBUG_LOG_CONFIG);
    }
}

static inline const char *hub_log_level_name(int lvl) {
    switch (lvl) {
        case LOG_LVL_ERROR:   return "error";
        case LOG_LVL_DEFAULT: return "default";
        case LOG_LVL_DEV:     return "developer";
        case LOG_LVL_DEBUG:   return "debug";
        default:              return "unknown";
    }
}

#endif /* HUB_LOG_H */
