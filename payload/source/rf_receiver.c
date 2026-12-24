/* What the receiver on a remote's volume keys reports, sent to the remote (rf_receiver.h) */
#include "rf_receiver.h"
#include "rf_blob.h"
#include "rf_config_push.h"
#include "rf_keymap.h"
#include "rf_plugin.h"
#include "rf_spi.h"
#include "cJSON.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STATE_FILE_MAX 65536

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *s_path = RF_RECEIVER_STATE_FILE;
static cJSON *s_state;                                    /* the file as last read; NULL: none */
static struct { bool have; ino_t ino; time_t mtime; off_t size; } s_stat;
static rf_receiver_info_t s_want[MAX_PAIRED_REMOTES + 1]; /* what each slot should show */
static rf_receiver_info_t s_sent[MAX_PAIRED_REMOTES + 1]; /* what each slot acknowledged */
static bool s_known[MAX_PAIRED_REMOTES + 1];              /* s_sent is what the remote shows */
static bool s_kick[MAX_PAIRED_REMOTES + 1];               /* send when it differs */
static bool s_inflight[MAX_PAIRED_REMOTES + 1];
static bool s_silent[MAX_PAIRED_REMOTES + 1];             /* did not acknowledge: nothing until it is heard */
static unsigned s_reports[MAX_PAIRED_REMOTES + 1];        /* its version reports: one during a send makes it unknown again */
static uint8_t s_seq[MAX_PAIRED_REMOTES + 1];
static bool s_polled;

static void forget_locked(void) {
    cJSON_Delete(s_state);
    s_state = NULL;
    memset(&s_stat, 0, sizeof(s_stat));
    memset(s_want, 0, sizeof(s_want));
    memset(s_sent, 0, sizeof(s_sent));
    memset(s_known, 0, sizeof(s_known));
    memset(s_kick, 0, sizeof(s_kick));
    memset(s_silent, 0, sizeof(s_silent));
    s_polled = false;
}

void rf_receiver_set_state_file(const char *path) {
    pthread_mutex_lock(&s_lock);
    s_path = path ? path : RF_RECEIVER_STATE_FILE;
    forget_locked();
    pthread_mutex_unlock(&s_lock);
}

/* A push, a remote update, a remote plugin's transfer or another blob has the radio: the state
 * waits in the file. The same checks as rf_ha.c has for its frames. */
static bool radio_taken(void) {
    return is_ota_busy() || g_rf_ota.status_code == 3 || rf_plugin_busy() || rf_blob_busy() || rf_config_push_active();
}

/* hub_daemon replaces the file by rename: another inode, time or size is a new state */
static void read_state_locked(void) {
    struct stat st;
    bool have = stat(s_path, &st) == 0;
    if (have == s_stat.have && (!have || (st.st_ino == s_stat.ino && st.st_mtime == s_stat.mtime &&
                                          st.st_size == s_stat.size))) return;
    cJSON *next = NULL;
    if (have) {
        FILE *f = fopen(s_path, "r");
        /* the size of the file that is open: it may have been replaced since stat() */
        if (f && fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size < STATE_FILE_MAX) {
            char *buf = malloc((size_t)st.st_size + 1);
            if (buf) {
                size_t n = fread(buf, 1, (size_t)st.st_size, f);
                buf[n] = '\0';
                next = cJSON_Parse(buf);
                free(buf);
            }
        }
        if (f) fclose(f);
        s_stat.ino = st.st_ino;
        s_stat.mtime = st.st_mtime;
        s_stat.size = st.st_size;
    }
    s_stat.have = have;
    cJSON_Delete(s_state);
    s_state = next;
}

/* A text cut to max bytes on a UTF-8 character boundary */
static void copy_text(char *out, size_t max, const cJSON *entry, const char *key) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, key));
    size_t n = s ? strlen(s) : 0;
    if (n > max) {
        n = max;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(out, s, n);
    out[n] = '\0';
}

/* What the slot should show; all zero: nothing. Every byte of *out is set (compared with memcmp). */
static void wanted_locked(uint8_t slot, const char *act_id, rf_receiver_info_t *out) {
    memset(out, 0, sizeof(*out));
    char dev[64];
    if (!s_state || !act_id[0] || strcmp(act_id, "-1") == 0) return;
    if (!rf_keymap_volume_device(slot, act_id, dev, sizeof(dev))) return;
    const cJSON *e = NULL;
    cJSON_ArrayForEach(e, s_state) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "device"));
        if (id && strcmp(id, dev) == 0) break;
    }
    if (!e) return;
    out->flags = RF_RCV_SHOWN;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "muted"))) out->flags |= RF_RCV_MUTED;
    const cJSON *vol = cJSON_GetObjectItemCaseSensitive(e, "volume");
    out->percent = RF_RCV_NO_VOLUME;
    if (cJSON_IsNumber(vol) && vol->valuedouble >= 0.0 && vol->valuedouble <= 1.0)
        out->percent = (uint8_t)(vol->valuedouble * 100.0 + 0.5);
    snprintf(out->id, sizeof(out->id), "%.*s", RF_RCV_ID_LEN, dev);
    copy_text(out->level, RF_RCV_LEVEL_LEN, e, "volumeText");
    copy_text(out->mode, RF_RCV_TEXT_LEN, e, "soundMode");
    copy_text(out->signal, RF_RCV_TEXT_LEN, e, "signal");
    copy_text(out->input, RF_RCV_TEXT_LEN, e, "input");
}

typedef struct {
    uint8_t slot, seq;
    bool same_texts;
    unsigned reports;
    rf_receiver_info_t info;
} send_job_t;

enum { SEND_OK = 0, SEND_NO_ACK = -1, SEND_WAIT = -2 /* the radio was taken */ };

static int send_part(const send_job_t *job, const uint8_t *payload) {
    rf_frame_t f;
    rf_build_frame(&f, job->slot, RF_MSG_RECEIVER_INFO, ++g_tx_seq, RF_FLAG_ACK_REQ, payload, 25);
    for (int attempt = 0; attempt < 3; attempt++) {
        if (radio_taken()) return SEND_WAIT;
        if (rf_send_frame_acked(&f, 300) == 0) return SEND_OK;
    }
    return SEND_NO_ACK;
}

static int send_text(const send_job_t *job, uint8_t part, const char *text) {
    uint8_t p[25] = {0};
    p[0] = part;
    p[1] = job->seq;
    memcpy(&p[2], text, strlen(text));
    return send_part(job, p);
}

static int send_info(const send_job_t *job) {
    const rf_receiver_info_t *in = &job->info;
    uint8_t p[25] = {0};
    p[0] = RF_RCV_PART_LEVEL;
    p[1] = job->seq;
    p[2] = in->flags;
    if (in->flags & RF_RCV_SHOWN) {
        if (job->same_texts) p[2] |= RF_RCV_SAME_TEXTS;
        else p[2] |= (uint8_t)((in->mode[0] ? RF_RCV_HAS_MODE : 0) | (in->signal[0] ? RF_RCV_HAS_SIGNAL : 0) |
                                 (in->input[0] ? RF_RCV_HAS_INPUT : 0));
        p[3] = in->percent;
        memcpy(&p[4], in->id, strlen(in->id));
        memcpy(&p[4 + RF_RCV_ID_LEN], in->level, strlen(in->level));
    }
    int rc = send_part(job, p);
    if (rc == SEND_OK && (p[2] & RF_RCV_HAS_MODE)) rc = send_text(job, RF_RCV_PART_MODE, in->mode);
    if (rc == SEND_OK && (p[2] & RF_RCV_HAS_SIGNAL)) rc = send_text(job, RF_RCV_PART_SIGNAL, in->signal);
    if (rc == SEND_OK && (p[2] & RF_RCV_HAS_INPUT)) rc = send_text(job, RF_RCV_PART_INPUT, in->input);
    return rc;
}

static void *send_worker(void *arg) {
    send_job_t job = *(send_job_t *)arg;
    free(arg);
    int rc = send_info(&job);
    if (rc == SEND_NO_ACK) printf("[*] Receiver info to slot %d not acknowledged: again when the remote is heard\n", job.slot);
    pthread_mutex_lock(&s_lock);
    /* after a failure the remote may show the old state or, when only its ACK was lost, the new
     * one: the next send carries everything */
    s_known[job.slot] = rc == SEND_OK && job.reports == s_reports[job.slot];
    if (rc == SEND_OK) s_sent[job.slot] = job.info;
    else if (rc == SEND_WAIT) s_kick[job.slot] = true;
    else s_silent[job.slot] = true;
    s_inflight[job.slot] = false;
    pthread_mutex_unlock(&s_lock);
    return NULL;
}

static bool slot_shows_receiver(int slot) {
    return g_paired_remotes[slot - 1].active && (g_remote_versions[slot - 1].caps9 & RF_CAP9_RECEIVER);
}

static void dispatch_locked(void) {
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!s_kick[slot] || s_inflight[slot] || s_silent[slot]) continue;
        s_kick[slot] = false;
        const rf_receiver_info_t *want = &s_want[slot], *sent = &s_sent[slot];
        if (!slot_shows_receiver(slot) || (s_known[slot] && memcmp(want, sent, sizeof(*want)) == 0)) continue;
        send_job_t *job = malloc(sizeof(*job));
        if (!job) continue;
        job->slot = (uint8_t)slot;
        job->seq = ++s_seq[slot];
        job->reports = s_reports[slot];
        job->info = *want;
        /* turning the volume moves one frame, not four */
        job->same_texts = s_known[slot] && (sent->flags & RF_RCV_SHOWN) && strcmp(want->id, sent->id) == 0 &&
                          strcmp(want->mode, sent->mode) == 0 && strcmp(want->signal, sent->signal) == 0 &&
                          strcmp(want->input, sent->input) == 0;
        pthread_t th;
        if (rf_create_thread(&th, 64 * 1024, send_worker, job) == 0) {
            s_inflight[slot] = true;
            pthread_detach(th);
        } else {
            free(job);
        }
    }
}

void rf_receiver_poll(void) {
    if (radio_taken()) return;
    char act[32] = "-1";
    get_current_activity(act, sizeof(act));
    pthread_mutex_lock(&s_lock);
    read_state_locked();
    for (int slot = 1; slot <= MAX_PAIRED_REMOTES; slot++) {
        if (!slot_shows_receiver(slot)) continue;
        rf_receiver_info_t want;
        wanted_locked((uint8_t)slot, act, &want);
        /* At the start what a remote shows is not known (it may keep the state of before a Hub
         * restart): each remote gets it once, nothing to show included */
        if (s_polled && memcmp(&want, &s_want[slot], sizeof(want)) == 0) continue;
        s_want[slot] = want;
        s_kick[slot] = true;
    }
    s_polled = true;
    dispatch_locked();
    pthread_mutex_unlock(&s_lock);
}

void rf_receiver_remote_heard(uint8_t slot, int reported) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_lock);
    if (reported) {
        s_known[slot] = false;
        s_reports[slot]++;
    }
    s_silent[slot] = false;
    s_kick[slot] = true;
    pthread_mutex_unlock(&s_lock);
}
