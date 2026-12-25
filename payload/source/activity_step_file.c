/* The step of a running activity switch in a file for hub_rf (activity_step_file.h) */
#define _GNU_SOURCE
#include "activity_step_file.h"
#include "atomic_file.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STEP_LINE_MAX 384

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *s_path = ACTIVITY_STEP_FILE;
static unsigned long long s_serial;
static char s_failed[STEP_LINE_MAX]; /* the second line, "" while no step of the switch has failed */

/* Never a number of an earlier run of the daemon: hub_rf outlives it and compares */
static unsigned long long next_serial(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    unsigned long long now = (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL;
    s_serial = now > s_serial ? now : s_serial + 1;
    return s_serial;
}

/* One field: cut on a character, no control character (a tab or a line end would break the line) */
static void field(char *out, size_t size, const char *text) {
    utf8_copy(out, size, text ? text : "");
    for (char *c = out; *c; c++) {
        if ((unsigned char)*c < 0x20 || *c == 0x7f) *c = ' ';
    }
}

static void write_locked(const char *line) {
    char both[2 * STEP_LINE_MAX];
    snprintf(both, sizeof(both), "%s%s", line, s_failed);
    if (atomic_file_write_str(s_path, both) != 0) {
        fprintf(stderr, "[-] Switch step: could not write %s\n", s_path);
    }
}

void activity_step_note(const char *activity_id, orch_state_t state, int step, int total, int step_error,
                        const orch_frame_t *frame) {
    int begins = !frame && step == 0 && (state == ORCH_STATE_STARTING || state == ORCH_STATE_STOPPING);
    /* The end of a switch leaves the file as it is: hub_rf looks a last time for a failure */
    if (!begins && (!frame || frame->tail)) return;
    /* the steps of a branch that does not run: the next step's frame moves the number on */
    if (frame && frame->last_step) return;
    char act[32], result[16] = "", device[32] = "", command[64] = "", reason[96] = "";
    field(act, sizeof(act), activity_id && activity_id[0] ? activity_id : "-1");
    if (frame) {
        /* left out because its host is not connected, though it must be acknowledged: it has failed */
        int failed = step_error && frame->result && strcmp(frame->result, "skipped") == 0;
        const int decided = frame->branch != NULL; /* an If step sends nothing, but it can have waited for a device */
        field(result, sizeof(result), failed ? "failed" : decided ? "" : frame->result);
        field(device, sizeof(device), decided ? "" : frame->device);
        field(command, sizeof(command), frame->command);
        field(reason, sizeof(reason), frame->reason);
    }
    char line[STEP_LINE_MAX];
    pthread_mutex_lock(&s_lock);
    if (begins) s_failed[0] = '\0';
    snprintf(line, sizeof(line), "%llu\t%s\t%d\t%d\t%s\t%d\t%s\t%s\t%s\n", next_serial(), act, step, total, result,
             frame && frame->ask_ms ? 1 : 0, device, command, reason);
    if (strcmp(result, "failed") == 0) snprintf(s_failed, sizeof(s_failed), "%s", line);
    write_locked(line);
    pthread_mutex_unlock(&s_lock);
}

void activity_step_set_file(const char *path) {
    pthread_mutex_lock(&s_lock);
    s_path = path ? path : ACTIVITY_STEP_FILE;
    s_failed[0] = '\0';
    pthread_mutex_unlock(&s_lock);
}

void activity_step_clear(void) {
    pthread_mutex_lock(&s_lock);
    s_failed[0] = '\0';
    unlink(s_path);
    pthread_mutex_unlock(&s_lock);
}
