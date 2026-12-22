#ifndef OTA_AUTOCHECK_H
#define OTA_AUTOCHECK_H

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * When the Hub checks for a new release by itself (docs/API.md 2.2, setting auto_update_check):
 * once a few minutes after the daemon starts, once the clock is set (the check of the server
 * certificate needs it, and a set clock means the network answers), then once a day at a second
 * of the UTC day of its own, derived from the Hub's id so that Hubs do not all ask at the same
 * minute. A check that fails is tried again after 30 minutes, then after twice as long each time
 * up to 6 hours (plus up to a tenth, at random), or at the daily time when that comes first.
 * Never two checks less than an hour apart, whoever started the last one (a manual check counts,
 * and so does one from before a daemon restart). The decisions only: no clock, file or network
 * here (ota_autocheck_daemon.c runs them), so tests drive them with a fake clock.
 */
#define OTA_AUTOCHECK_BOOT_MIN 180    /* the start check: 3 to 8 minutes after the daemon starts */
#define OTA_AUTOCHECK_BOOT_SPAN 300
#define OTA_AUTOCHECK_RETRY_MIN 1800  /* after a failed check: 30 min, doubled up to 6 h */
#define OTA_AUTOCHECK_RETRY_MAX 21600
#define OTA_AUTOCHECK_GAP 3600        /* the least time between two checks */
#define OTA_AUTOCHECK_DAY 86400

typedef struct {
    long start_up;  /* uptime (s) when the daemon started */
    unsigned slot;  /* the daily check's second of the UTC day */
    unsigned rnd;   /* state of the jitter */
    long next_up;   /* uptime of the next check; -1: the start check waits for the clock */
    int failures;   /* failed checks in a row */
} ota_autocheck_t;

/* hub_id: the Hub's id, which gives the daily time; NULL (no id): the time comes from seed,
 * which also seeds the jitter */
void ota_autocheck_init(ota_autocheck_t *s, const char *hub_id, long start_up, unsigned seed);
/* The daily check's second of the UTC day for this id (0 to 86399) */
unsigned ota_autocheck_slot(const char *hub_id);
/* Seconds from wall to the next slot of the UTC day, 1 to 86400 */
long ota_autocheck_daily_wait(time_t wall, unsigned slot);
/* The wait after the failures-th failed check in a row (failures >= 1), with its jitter */
long ota_autocheck_retry_delay(int failures, unsigned rnd);
/* 1 when a check is due at uptime up. clock_set: the wall clock is set. last_try: the uptime of
 * the last check of any kind, -1 for none; called only when the plan says a check is due. */
int ota_autocheck_due(ota_autocheck_t *s, long up, int clock_set, long (*last_try)(void));
/* After a due check at uptime up and wall time wall: ok 1 (it got an answer, or the check is
 * turned off: nothing to retry) plans the daily check, ok 0 the retry */
void ota_autocheck_done(ota_autocheck_t *s, long up, time_t wall, int ok);
/* A due check that cannot run now (an update runs, another check runs): again in secs */
void ota_autocheck_later(ota_autocheck_t *s, long up, long secs);

/* hub_daemon: ota_autocheck_daemon.c */
void ota_autocheck_daemon_init(void);
/* On the main loop, as often as it likes: does its work once a second */
void ota_autocheck_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* OTA_AUTOCHECK_H */
