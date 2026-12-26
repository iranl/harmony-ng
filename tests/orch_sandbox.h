/* For the C tests that include orchestrator.c: a simulated clock, and a folder of the test's own for
 * the files the orchestrator writes. Include it before orchestrator.c.
 *
 * The clock: s_now_ms is CLOCK_MONOTONIC in ms and moves only when the test moves it, so a check of a
 * time is exact however loaded the machine is. Build with -Wl,--wrap=clock_gettime (hw_hold.c reads
 * the clock too). While s_real_clock is set, it is the real clock: for the machine on its own thread.
 *
 * The files: orchestrator.c writes /tmp/activity_target, /tmp/current_activity and others, and
 * /data/harmony/current_activity: names that other tests and a Hub simulator on this machine use too.
 * sandbox_path() says where they are here: <folder>/<the last part of the name>, with "data_" before
 * it for /data. */
#ifndef ORCH_SANDBOX_H
#define ORCH_SANDBOX_H

#include "../payload/source/atomic_file.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t s_now_ms = 1000000;
static int s_real_clock;

int __real_clock_gettime(clockid_t clk, struct timespec *ts);
int __wrap_clock_gettime(clockid_t clk, struct timespec *ts) {
    if (clk != CLOCK_MONOTONIC || s_real_clock) return __real_clock_gettime(clk, ts);
    ts->tv_sec = (time_t)(s_now_ms / 1000);
    ts->tv_nsec = (long)(s_now_ms % 1000) * 1000000L;
    return 0;
}

static char s_sandbox[] = "/tmp/orch_test.XXXXXX";

static void sandbox_make(void) {
    if (!mkdtemp(s_sandbox)) {
        perror(s_sandbox);
        exit(2);
    }
}

static const char *sandbox_path(const char *path) {
    static __thread char out[128];
    const char *name = strrchr(path, '/');
    snprintf(out, sizeof(out), "%s/%s%s", s_sandbox, strncmp(path, "/data/", 6) == 0 ? "data_" : "", name ? name + 1 : path);
    return out;
}

/* A file the orchestrator writes that is not named here stays, and so does the folder: 0 then */
static int sandbox_remove(void) {
    static const char *const names[] = {"/tmp/activity_target", "/tmp/activity_state", "/tmp/current_activity",
                                        "/tmp/activity_switches", "/data/harmony/current_activity",
                                        "/tmp/activity_beside", "/data/harmony/activity_beside"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) unlink(sandbox_path(names[i]));
    return rmdir(s_sandbox) == 0;
}

/* what orchestrator.c calls, from here on */
#define fopen(path, mode) fopen(sandbox_path(path), mode)
#define unlink(path) unlink(sandbox_path(path))
#define access(path, mode) access(sandbox_path(path), mode)
#define atomic_file_write_str(path, text) atomic_file_write_str(sandbox_path(path), text)

#endif
