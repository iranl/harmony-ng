/* The step of a running switch to the remotes (rf_step_state.h).
 *
 * A step frame must never be in the way of a key, a start or end notice or a config push: it is
 * not acknowledged, only the newest step is sent, a remote that was not heard for some seconds
 * gets none, and none goes out during a config push, a plugin transfer or the push of a remote's IR
 * config. Each change is sent once.
 * The step goes again with every answer to the remote's query (every 0.8 s while its screen is on):
 * a remote in its cradle asks with the screen off too, and must not use up a repeat. */
#define _GNU_SOURCE
#include "rf_step_state.h"
#include "activity_step_file.h"
#include "rf_blob.h"
#include "rf_plugin.h"
#include "rf_spi.h"
#include "utf8_cut.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The remote asks every 0.8 s while its screen is on (whole seconds: 2 to 3) */
#define STEP_HEARD_S 2

/* The poll and the end run on the sync thread, a remote's question on the receive thread */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *s_path = ACTIVITY_STEP_FILE;
static rf_step_t s_now, s_failed;               /* what the file said last, serial 0: nothing */
static unsigned long long s_over;               /* the newest serial of a switch that is over */
static char s_target[32];                       /* the switch the last poll was about, "": none */
static bool s_owe_failed[MAX_PAIRED_REMOTES + 1]; /* the failure goes with the slot's next answer */

void rf_step_set_file(const char *path) {
    pthread_mutex_lock(&s_lock);
    s_path = path ? path : ACTIVITY_STEP_FILE;
    memset(&s_now, 0, sizeof(s_now));
    memset(&s_failed, 0, sizeof(s_failed));
    memset(s_owe_failed, 0, sizeof(s_owe_failed));
    s_target[0] = '\0';
    s_over = 0;
    pthread_mutex_unlock(&s_lock);
}

static uint8_t state_of(const char *result, int ask) {
    static const struct { const char *name; uint8_t state; } k[] = {
        { "waiting", RF_STEP_WAITING }, { "sent", RF_STEP_SENT },       { "acked", RF_STEP_ACKED },
        { "verified", RF_STEP_VERIFIED }, { "skipped", RF_STEP_SKIPPED }, { "failed", RF_STEP_FAILED },
    };
    if (ask) return RF_STEP_ASK;
    if (!result[0]) return RF_STEP_PAUSE;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (strcmp(result, k[i].name) == 0) return k[i].state;
    }
    return RF_STEP_SENT; /* a result of a newer daemon */
}

/* The daemon's reason as a code, which the remote shows in its language. The texts are those of
 * hw_action.c, bt_ack.c and the orchestrator; another one gives none (the result alone). */
static uint8_t why_of(const char *reason) {
    static const struct { const char *part; uint8_t why; } k[] = {
        { "already", RF_STEP_WHY_ALREADY_SET }, /* "already on HDMI 2" */
        { "not connected", RF_STEP_WHY_NOT_CONNECTED },
        { "link closed", RF_STEP_WHY_NOT_CONNECTED },
        { "no Bluetooth link", RF_STEP_WHY_NOT_CONNECTED },
        { "cannot be used", RF_STEP_WHY_NOT_CONNECTED },
        { "refused", RF_STEP_WHY_REFUSED },
        { "device state says", RF_STEP_WHY_NOT_CONFIRMED },
        { "no acknowledgement", RF_STEP_WHY_NO_ANSWER },
        { "no reply", RF_STEP_WHY_NO_ANSWER },
        { "still waiting", RF_STEP_WHY_NO_ANSWER },
    };
    if (strcmp(reason, "already on") == 0) return RF_STEP_WHY_ALREADY_ON;
    if (strcmp(reason, "already off") == 0) return RF_STEP_WHY_ALREADY_OFF;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (strstr(reason, k[i].part)) return k[i].why;
    }
    return RF_STEP_WHY_NONE;
}

int rf_step_parse(const char *line, rf_step_t *out) {
    memset(out, 0, sizeof(*out));
    char buf[400];
    if (!line || utf8_copy(buf, sizeof(buf), line) == 0) return -1;
    buf[strcspn(buf, "\r\n")] = '\0';
    char *f[9], *rest = buf;
    for (int i = 0; i < 9; i++) {
        f[i] = strsep(&rest, "\t");
        if (!f[i]) return -1;
    }
    unsigned long long serial = strtoull(f[0], NULL, 10);
    if (!serial || !f[1][0]) return -1;
    utf8_copy(out->activity, sizeof(out->activity), f[1]);
    out->step = atoi(f[2]);
    out->total = atoi(f[3]);
    out->state = state_of(f[4], atoi(f[5]));
    utf8_copy(out->device, sizeof(out->device), f[6]);
    utf8_copy(out->command, sizeof(out->command), f[7]);
    out->why = why_of(f[8]);
    out->serial = serial;
    return 0;
}

static uint8_t as_byte(int n) {
    return (uint8_t)(n < 0 ? 0 : n > 255 ? 255 : n);
}

void rf_step_payload(const rf_step_t *s, uint8_t payload[25]) {
    memset(payload, 0, 25);
    payload[0] = s->state;
    payload[1] = rf_step_tag(s->activity);
    payload[2] = as_byte(s->step);
    payload[3] = as_byte(s->total);
    payload[4] = s->why;
    memcpy(&payload[5], s->device, strnlen(s->device, RF_STEP_DEV_LEN));
    memcpy(&payload[5 + RF_STEP_DEV_LEN], s->command, strnlen(s->command, RF_STEP_CMD_LEN));
}

static int slot_shows_steps(int slot) {
    const paired_remote_t *r = &g_paired_remotes[slot - 1];
    return r->active && !is_companion_slot((uint8_t)slot) &&
           (g_remote_versions[slot - 1].caps9 & RF_CAP9_STEP_STATE);
}

static int slot_listens(int slot) {
    const paired_remote_t *r = &g_paired_remotes[slot - 1];
    uint32_t seen = __atomic_load_n(&r->last_seen_mono_s, __ATOMIC_RELAXED);
    uint32_t now = (uint32_t)(get_monotonic_ms() / 1000);
    return !r->link_lost && !g_config_push_running && !rf_plugin_busy() && !rf_blob_busy() && seen &&
           now - seen <= STEP_HEARD_S;
}

static void send_step(int slot, const rf_step_t *s) {
    if (g_rf_fd < 0) return;
    uint8_t p[25];
    rf_frame_t f;
    rf_step_payload(s, p);
    rf_build_frame(&f, (uint8_t)slot, RF_MSG_STEP_STATE, ++g_tx_seq, 0, p, sizeof(p));
    rf_send_frame(&f);
}

/* Where the switch is; the last failure before it, as the step after it is the newer one. s_lock
 * held. */
static void send_now(int slot, bool with_failed) {
    if (with_failed && s_failed.serial && s_failed.serial != s_now.serial) send_step(slot, &s_failed);
    bool only_begins = s_now.state == RF_STEP_PAUSE && s_now.step == 0;
    if (s_now.serial && !only_begins) send_step(slot, &s_now);
}

/* Both lines of the file when they are about the switch to target; 0 when there is no news */
static int read_steps(const char *target, rf_step_t *now, rf_step_t *failed) {
    char line[400];
    memset(now, 0, sizeof(*now));
    memset(failed, 0, sizeof(*failed));
    FILE *f = fopen(s_path, "r");
    if (!f) return 0;
    if (!fgets(line, sizeof(line), f) || rf_step_parse(line, now) != 0) now->serial = 0;
    else if (fgets(line, sizeof(line), f)) rf_step_parse(line, failed);
    fclose(f);
    if (!now->serial || now->serial == s_over || strcmp(now->activity, target) != 0) return 0;
    return now->serial != s_now.serial;
}

static void take_news(const char *target) {
    rf_step_t now, failed;
    if (!read_steps(target, &now, &failed)) return;
    bool new_failure = failed.serial && failed.serial != s_failed.serial;
    s_now = now;
    s_failed = failed;
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!slot_shows_steps(slot)) continue;
        if (new_failure) s_owe_failed[slot] = true;
        if (slot_listens(slot)) send_now(slot, new_failure);
    }
}

/* The switch is over: the steps that came and went since the last look, then its failure. Also to
 * a remote that was sent it before: it may not have shown it. s_lock held. */
static void send_last_failure(int first_slot, int last_slot) {
    rf_step_t now, failed;
    if (read_steps(s_target, &now, &failed)) {
        s_now = now;
        s_failed = failed;
    }
    for (int slot = first_slot; slot <= last_slot && s_failed.serial; slot++) {
        if (slot_shows_steps(slot) && slot_listens(slot)) send_step(slot, &s_failed);
    }
}

static void forget(void) {
    if (s_now.serial) s_over = s_now.serial;
    memset(&s_now, 0, sizeof(s_now));
    memset(&s_failed, 0, sizeof(s_failed));
    memset(s_owe_failed, 0, sizeof(s_owe_failed));
    s_target[0] = '\0';
}

void rf_step_poll(const char *target) {
    if (!target[0]) return;
    pthread_mutex_lock(&s_lock);
    if (strcmp(s_target, target) != 0) forget(); /* another switch took over */
    snprintf(s_target, sizeof(s_target), "%s", target);
    take_news(target);
    pthread_mutex_unlock(&s_lock);
}

void rf_step_end(void) {
    pthread_mutex_lock(&s_lock);
    if (s_target[0]) send_last_failure(1, MAX_PAIRED_REMOTES);
    forget();
    pthread_mutex_unlock(&s_lock);
}

void rf_step_before_plain_answer(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    if (s_target[0]) send_last_failure(slot, slot);
    pthread_mutex_unlock(&s_lock);
}

void rf_step_after_switch_answer(uint8_t slot) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    if (slot_shows_steps(slot) && slot_listens(slot)) {
        send_now(slot, s_owe_failed[slot]);
        s_owe_failed[slot] = false;
    }
    pthread_mutex_unlock(&s_lock);
}
