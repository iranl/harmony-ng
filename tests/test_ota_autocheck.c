/* The plan of the Hub's own update checks (ota_autocheck.h), on a fake clock with a fake update
 * source. Built by tests/suite.d/36-update-state.sh.
 *
 * Checks: the daily time is in the day, stable per Hub and spread over the day; the start check
 * waits for the clock and comes 3 to 8 minutes after the start; a failed check is tried again
 * after 30 min, doubled up to 6 h; never two checks less than an hour apart (a manual check
 * counts); one check a day while the source answers; none while the setting is off. */
#include <stdio.h>
#include <string.h>
#include "ota_autocheck.h"

static int failed;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failed++; } } while (0)

#define DAY OTA_AUTOCHECK_DAY
#define WALL0 1766275200L /* 2025-12-21 00:00:00 UTC: the fake clock's wall time at uptime 0 */

/* The fake source, the setting and the record of the last check, as ota_autocheck_daemon.c has them */
static long g_last_try = -1;
static long last_try(void) { return g_last_try; }

typedef int (*source_fn)(long up);
static int always_ok(long up) { (void)up; return 1; }
/* no network on the second day from midnight to 13:00 */
static int outage(long up) { return !(up >= DAY && up < DAY + 13 * 3600); }

/* Runs the daemon's tick once per fake second from uptime from to end; returns the checks made,
 * their uptimes in at[] (up to max). clock_from: the uptime the clock gets set. */
static int simulate_from(ota_autocheck_t *s, long from, long end, long clock_from, int enabled, source_fn src,
                         long *at, int max) {
    int n = 0;
    for (long up = from; up < end; up++) {
        if (!ota_autocheck_due(s, up, up >= clock_from, last_try)) continue;
        if (!enabled) {
            ota_autocheck_done(s, up, WALL0 + up, 1);
            continue;
        }
        if (n < max) at[n] = up;
        n++;
        g_last_try = up;
        ota_autocheck_done(s, up, WALL0 + up, src(up));
    }
    return n;
}

static int simulate(ota_autocheck_t *s, long end, long clock_from, int enabled, source_fn src, long *at, int max) {
    g_last_try = -1;
    return simulate_from(s, 0, end, clock_from, enabled, src, at, max);
}

static int min_gap(const long *at, int n) {
    long g = DAY * 10;
    for (int i = 1; i < n; i++) if (at[i] - at[i - 1] < g) g = at[i] - at[i - 1];
    return (int)g;
}

static void test_slot(void) {
    unsigned a = ota_autocheck_slot("20140101120000-000001");
    CHECK(a < DAY && a == ota_autocheck_slot("20140101120000-000001"), "the daily time is in the day and the same for one Hub");
    CHECK(a != ota_autocheck_slot("20140101120000-000002"), "two Hubs get two times");
    int hours[24] = {0};
    char id[32];
    for (int i = 0; i < 2400; i++) {
        snprintf(id, sizeof(id), "20140101120000-%06d", i);
        hours[ota_autocheck_slot(id) / 3600]++;
    }
    int lo = 2400, hi = 0;
    for (int h = 0; h < 24; h++) {
        if (hours[h] < lo) lo = hours[h];
        if (hours[h] > hi) hi = hours[h];
    }
    CHECK(lo >= 50 && hi <= 150, "2400 Hubs with serial ids spread over every hour (no wave at one minute)");
    ota_autocheck_t s;
    ota_autocheck_init(&s, NULL, 0, 12345);
    CHECK(s.slot < DAY, "without an id the time comes from the seed");
    ota_autocheck_init(&s, "", 0, 12345);
    CHECK(s.slot < DAY, "an empty id is no id");
}

static void test_waits(void) {
    CHECK(ota_autocheck_daily_wait(WALL0, 3600) == 3600, "daily wait: later today");
    CHECK(ota_autocheck_daily_wait(WALL0 + 7200, 3600) == DAY - 3600, "daily wait: past today, tomorrow");
    CHECK(ota_autocheck_daily_wait(WALL0 + 3600, 3600) == DAY, "daily wait: at the time, the next day");
    int ok = 1;
    for (unsigned r = 0; r < 1000; r++) {
        long d1 = ota_autocheck_retry_delay(1, r * 7919), d2 = ota_autocheck_retry_delay(2, r * 7919);
        long d5 = ota_autocheck_retry_delay(5, r * 7919), d9 = ota_autocheck_retry_delay(9, r * 7919);
        ok &= d1 >= 1800 && d1 <= 1980 && d2 >= 3600 && d2 <= 3960;
        ok &= d5 >= 21600 && d5 <= 23760 && d9 >= 21600 && d9 <= 23760;
    }
    CHECK(ok, "retry: 30 min, doubled, at most 6 h, plus up to a tenth");
}

static void test_start_check(void) {
    ota_autocheck_t s;
    long at[64];
    int ok = 1;
    for (unsigned seed = 1; seed < 200; seed++) {
        ota_autocheck_init(&s, "hub", 20, seed);
        int n = simulate(&s, 1200, 60, 1, always_ok, at, 64);
        ok &= n == 1 && at[0] >= 20 + 180 && at[0] <= 20 + 480;
    }
    CHECK(ok, "start check 3 to 8 minutes after the daemon starts, once the clock is set");
    ota_autocheck_init(&s, "hub", 0, 7);
    CHECK(simulate(&s, 2 * 3600, DAY, 1, always_ok, at, 64) == 0, "no check while the clock is not set");
    ota_autocheck_init(&s, "hub", 0, 7);
    int n = simulate(&s, 3000, 2000, 1, always_ok, at, 64);
    CHECK(n == 1 && at[0] == 2000, "a clock set late: the start check at once");
}

static void test_daily(void) {
    ota_autocheck_t s;
    long at[64];
    ota_autocheck_init(&s, "20140101120000-000001", 0, 3);
    int n = simulate(&s, 10 * DAY, 30, 1, always_ok, at, 64);
    int on_time = 1;
    for (int i = 1; i < n; i++) on_time &= (WALL0 + at[i]) % DAY == s.slot;
    CHECK(n >= 10 && n <= 11, "the source answers: the start check, then one a day");
    CHECK(on_time, "each daily check at the Hub's time");
    CHECK(min_gap(at, n) >= OTA_AUTOCHECK_GAP, "never two checks within an hour");
}

static void test_backoff(void) {
    ota_autocheck_t s;
    long at[64];
    /* the daily time at 06:00 falls in the outage; the next one (06:00 the day after) is far */
    ota_autocheck_init(&s, NULL, 0, 1);
    s.slot = 6 * 3600;
    int n = simulate(&s, 3 * DAY, 30, 1, outage, at, 64);
    int in_outage = 0, steps_ok = 1, first_after = -1;
    long prev_gap = 0;
    for (int i = 0; i < n; i++) {
        if (at[i] >= DAY && at[i] < DAY + 13 * 3600) {
            in_outage++;
            if (i > 0 && at[i - 1] >= DAY) {
                long gap = at[i] - at[i - 1];
                steps_ok &= gap >= prev_gap && gap <= 23760;
                prev_gap = gap;
            }
        } else if (at[i] >= DAY + 13 * 3600 && first_after < 0) {
            first_after = i;
        }
    }
    CHECK(in_outage >= 4 && in_outage <= 6, "no network for 13 h: a few retries, not one a minute");
    CHECK(steps_ok, "the retries grow further apart, at most 6 h (plus a tenth)");
    CHECK(first_after > 0 && at[first_after] - (DAY + 13 * 3600) <= 23760, "the first retry after the outage finds the source");
    CHECK(s.failures == 0, "an answer ends the back-off");
    CHECK(min_gap(at, n) >= OTA_AUTOCHECK_GAP, "never two checks within an hour, also while retrying");

    /* a failure just before the daily time: the daily time does not come within the hour */
    ota_autocheck_init(&s, NULL, 0, 1);
    s.slot = 600;
    s.next_up = 0;
    ota_autocheck_done(&s, 0, WALL0, 0);
    CHECK(s.next_up >= 1800, "a retry is never less than 30 min away");
}

static void test_off_and_manual(void) {
    ota_autocheck_t s;
    long at[64];
    ota_autocheck_init(&s, "hub", 0, 5);
    CHECK(simulate(&s, 5 * DAY, 30, 0, always_ok, at, 64) == 0, "setting off: no check, for days");
    /* turned on again: the next daily time checks */
    int n = simulate_from(&s, 5 * DAY, 7 * DAY, 30, 1, always_ok, at, 64);
    CHECK(n >= 1 && (WALL0 + at[0]) % DAY == s.slot, "turned on again: the next daily time checks");

    /* a manual check 10 minutes before a due check moves it an hour after the manual one */
    ota_autocheck_init(&s, "hub", 0, 5);
    s.next_up = 5000;
    g_last_try = 4400;
    CHECK(!ota_autocheck_due(&s, 5000, 1, last_try) && s.next_up == 4400 + OTA_AUTOCHECK_GAP,
          "a manual check counts: the next one an hour after it");
    CHECK(ota_autocheck_due(&s, 8000, 1, last_try), "then it runs");
    /* a daemon restart 20 minutes after a check (the record is in RAM, it survives the restart) */
    ota_autocheck_init(&s, "hub", 1200, 9);
    g_last_try = 0;
    long up = 1200;
    while (!ota_autocheck_due(&s, up, 1, last_try)) up++;
    CHECK(up == OTA_AUTOCHECK_GAP, "a restarted daemon waits for the hour since the last check");
    ota_autocheck_later(&s, 4000, 600);
    CHECK(s.next_up == 4600, "a check that cannot run now waits");
}

int main(void) {
    printf("[test_ota_autocheck]\n");
    test_slot();
    test_waits();
    test_start_check();
    test_daily();
    test_backoff();
    test_off_and_manual();
    printf(failed ? "[-] %d failed\n" : "[+] all passed\n", failed);
    return failed ? 1 : 0;
}
