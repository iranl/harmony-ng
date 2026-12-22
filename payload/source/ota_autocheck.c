/* The plan of the Hub's own update checks (ota_autocheck.h): decisions only */
#include "ota_autocheck.h"

#include <stddef.h>

/* FNV-1a: ids that differ in their last characters (serial numbers) still land far apart */
unsigned ota_autocheck_slot(const char *hub_id) {
    unsigned h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)hub_id; *p; p++) h = (h ^ *p) * 16777619u;
    return h % OTA_AUTOCHECK_DAY;
}

static unsigned next_rnd(ota_autocheck_t *s) {
    s->rnd = s->rnd * 1103515245u + 12345u;
    return s->rnd >> 8;
}

void ota_autocheck_init(ota_autocheck_t *s, const char *hub_id, long start_up, unsigned seed) {
    s->start_up = start_up;
    s->rnd = seed;
    s->slot = hub_id && hub_id[0] ? ota_autocheck_slot(hub_id) : next_rnd(s) % OTA_AUTOCHECK_DAY;
    s->next_up = -1;
    s->failures = 0;
}

long ota_autocheck_daily_wait(time_t wall, unsigned slot) {
    long now = (long)(wall % OTA_AUTOCHECK_DAY);
    if (now < 0) now += OTA_AUTOCHECK_DAY;
    long wait = (long)slot - now;
    return wait > 0 ? wait : wait + OTA_AUTOCHECK_DAY;
}

long ota_autocheck_retry_delay(int failures, unsigned rnd) {
    long d = OTA_AUTOCHECK_RETRY_MIN;
    for (int i = 1; i < failures && d < OTA_AUTOCHECK_RETRY_MAX; i++) d *= 2;
    if (d > OTA_AUTOCHECK_RETRY_MAX) d = OTA_AUTOCHECK_RETRY_MAX;
    return d + (long)(rnd % (unsigned)(d / 10 + 1));
}

int ota_autocheck_due(ota_autocheck_t *s, long up, int clock_set, long (*last_try)(void)) {
    if (s->next_up < 0) {
        if (!clock_set) return 0;
        long boot = s->start_up + OTA_AUTOCHECK_BOOT_MIN + (long)(next_rnd(s) % (OTA_AUTOCHECK_BOOT_SPAN + 1));
        s->next_up = boot > up ? boot : up;
    }
    if (up < s->next_up) return 0;
    long last = last_try ? last_try() : -1;
    /* a later uptime is from before a reboot (the record is in RAM, so it should not happen) */
    if (last >= 0 && last <= up && up < last + OTA_AUTOCHECK_GAP) {
        s->next_up = last + OTA_AUTOCHECK_GAP;
        return 0;
    }
    return 1;
}

void ota_autocheck_done(ota_autocheck_t *s, long up, time_t wall, int ok) {
    long daily = ota_autocheck_daily_wait(wall, s->slot);
    if (daily < OTA_AUTOCHECK_GAP) daily += OTA_AUTOCHECK_DAY; /* the start check was today's */
    if (ok) {
        s->failures = 0;
        s->next_up = up + daily;
        return;
    }
    s->failures++;
    long retry = ota_autocheck_retry_delay(s->failures, next_rnd(s));
    s->next_up = up + (retry < daily ? retry : daily);
}

void ota_autocheck_later(ota_autocheck_t *s, long up, long secs) {
    s->next_up = up + secs;
}
