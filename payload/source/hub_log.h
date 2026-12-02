#ifndef HUB_LOG_H
#define HUB_LOG_H

#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>

/*
 * Harmony log levels, one scale for hub_daemon and hub_rf (rf_state.h LOG_LEVEL_*):
 * 0 = errors and warnings only
 * 1 = default: start/stop, activity switch steps and who asked for them, links, battery
 *     reports, errors. No line per key press.
 * 2 = developer: also one line per key (hub_rf key and dispatch lines, Bluetooth reconnect
 *     triggers), MQTT and HBUS details
 * 3 = debug: also wire traces (hub_rf frames, sync requests) and the debug flag
 *     (/data/harmony/debug_logging.conf) of hub_btstack and the key trace
 * hub_daemon owns the level: it saves it and sends it to hub_rf; hub_rf reads it at start.
 * hub_btstack only knows the debug flag. The flag wins over the saved level: while the file
 * exists the level is 3, so every part agrees.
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

#define HUB_LOG_ERROR(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_ERROR) { \
        printf("[-] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define HUB_LOG_WARN(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_ERROR) { \
        printf("[!] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define HUB_LOG_NOTICE(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEFAULT) { \
        printf("[+] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

/* A default-level line that keeps the "[*]" mark of a step or a request */
#define HUB_LOG_INFO(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEFAULT) { \
        printf("[*] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define HUB_LOG_DEV(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEV) { \
        printf("[*] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

#define HUB_LOG_DEBUG(fmt, ...) do { \
    if (g_log_level >= LOG_LVL_DEBUG) { \
        printf("[DBG] " fmt "\n", ##__VA_ARGS__); \
        fflush(stdout); \
    } \
} while (0)

/* The debug flag first (made by hand over SSH, docs/API.md 1.7), then the saved level */
static inline int hub_log_read_saved_level(void) {
    if (access(DEBUG_LOG_CONFIG, F_OK) == 0) return LOG_LVL_DEBUG;
    FILE *f = fopen(LOG_CONFIG_PATH, "r");
    if (f) {
        int lvl = LOG_LVL_DEFAULT;
        int ok = fscanf(f, "%d", &lvl) == 1 && lvl >= LOG_LVL_ERROR && lvl <= LOG_LVL_DEBUG;
        fclose(f);
        if (ok) return lvl;
    }
    return LOG_LVL_DEFAULT;
}

/* Make (on != 0) or remove the debug flag; 0 when it is as asked */
static inline int hub_log_set_flag(int on) {
    if (on) {
        FILE *df = fopen(DEBUG_LOG_CONFIG, "w");
        if (!df) return -1;
        fclose(df);
        return 0;
    }
    return (unlink(DEBUG_LOG_CONFIG) != 0 && access(DEBUG_LOG_CONFIG, F_OK) == 0) ? -1 : 0;
}

/* 0 when the debug flag is made or removed to match and the level file is written, else -1
 * with both left as they were. The flag goes first: it wins over the file at the next start. */
static inline int hub_log_save_level(int lvl) {
    if (lvl < LOG_LVL_ERROR || lvl > LOG_LVL_DEBUG) return -1;
    int had_flag = access(DEBUG_LOG_CONFIG, F_OK) == 0;
    if (hub_log_set_flag(lvl >= LOG_LVL_DEBUG) != 0) return -1;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp", LOG_CONFIG_PATH);
    FILE *f = fopen(tmp, "w");
    int bad = !f;
    if (f) {
        bad = fprintf(f, "%d\n", lvl) < 0;
        bad |= fclose(f) != 0;
    }
    if (bad || rename(tmp, LOG_CONFIG_PATH) != 0) {
        unlink(tmp);
        hub_log_set_flag(had_flag);
        return -1;
    }
    return 0;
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

/* "0".."3" or a name of hub_log_level_name() ("quiet" for 0 too); -1 for anything else */
static inline int hub_log_parse_level(const char *s) {
    static const char *names[] = { "error", "default", "developer", "debug" };
    if (!s) return -1;
    if (s[0] >= '0' && s[0] <= '3' && s[1] == '\0') return s[0] - '0';
    for (int i = 0; i < 4; i++) {
        if (strcasecmp(s, names[i]) == 0) return i;
    }
    if (strcasecmp(s, "quiet") == 0) return LOG_LVL_ERROR;
    return -1;
}

#endif /* HUB_LOG_H */
