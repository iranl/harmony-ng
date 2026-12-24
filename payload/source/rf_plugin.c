#define _GNU_SOURCE
#include "rf_plugin.h"
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_ota.h"
#include "rf_config_push.h"
#include "rf_blob.h"
#include "sha256.h"
#include "cJSON.h"
#include "atomic_file.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* BLOB_END: the remote unpacks, checks and copies the package to its flash before it answers */
#define BLOB_END_ATTEMPTS  3
#define BLOB_END_WAIT_MS   8000
#define BLOB_START_TRIES   10

/* ---------------------------------------------------------------- transfer state */

typedef enum { JOB_IDLE, JOB_PREPARING, JOB_SENDING, JOB_INSTALLING, JOB_DONE, JOB_FAILED } job_state_t;

static pthread_mutex_t s_job_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    job_state_t state;
    int slot;
    char id[RF_PLUGIN_ID_MAX + 1];
    char path[160];
    uint32_t total, sent;
    uint8_t status, detail;   /* the remote's RF_BLOB_* and RF_PLUGIN_ERR_* */
    char error[160];
    uint64_t started_ms, ended_ms;
} s_job;

static const char *job_state_name(job_state_t s) {
    switch (s) {
        case JOB_PREPARING: return "preparing";
        case JOB_SENDING: return "sending";
        case JOB_INSTALLING: return "installing";
        case JOB_DONE: return "done";
        case JOB_FAILED: return "failed";
        default: return "idle";
    }
}

/* rf_blob.c's (the IR blobs); this default for the tests that link rf_plugin.c without it */
__attribute__((weak)) bool rf_blob_busy(void) {
    return false;
}

bool rf_plugin_busy(void) {
    pthread_mutex_lock(&s_job_lock);
    bool busy = s_job.state == JOB_PREPARING || s_job.state == JOB_SENDING || s_job.state == JOB_INSTALLING;
    pthread_mutex_unlock(&s_job_lock);
    return busy;
}

static void job_set(job_state_t st, const char *err) {
    pthread_mutex_lock(&s_job_lock);
    s_job.state = st;
    if (err) snprintf(s_job.error, sizeof(s_job.error), "%s", err);
    if (st == JOB_DONE || st == JOB_FAILED) s_job.ended_ms = get_monotonic_ms();
    pthread_mutex_unlock(&s_job_lock);
    if (st == JOB_FAILED) printf("[-] Remote plugin transfer to slot %d failed: %s\n", s_job.slot, err ? err : "?");
}

static void job_progress(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes) {
    (void)tot_chunks;
    uint64_t done = (uint64_t)contig * RF_OTA_DATA_BYTES;
    pthread_mutex_lock(&s_job_lock);
    s_job.sent = done > tot_bytes ? tot_bytes : (uint32_t)done;
    pthread_mutex_unlock(&s_job_lock);
}

int rf_plugin_status_json(char *buf, size_t len) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return -1;
    pthread_mutex_lock(&s_job_lock);
    cJSON_AddStringToObject(o, "state", job_state_name(s_job.state));
    cJSON_AddNumberToObject(o, "slot", s_job.slot);
    cJSON_AddStringToObject(o, "id", s_job.id);
    cJSON_AddNumberToObject(o, "total_bytes", s_job.total);
    cJSON_AddNumberToObject(o, "sent_bytes", s_job.sent);
    cJSON_AddNumberToObject(o, "remote_status", s_job.status);
    cJSON_AddNumberToObject(o, "remote_error", s_job.detail);
    cJSON_AddStringToObject(o, "error", s_job.error);
    uint64_t end = s_job.ended_ms ? s_job.ended_ms : get_monotonic_ms();
    cJSON_AddNumberToObject(o, "elapsed_ms", s_job.started_ms ? (double)(end - s_job.started_ms) : 0);
    pthread_mutex_unlock(&s_job_lock);
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!txt) return -1;
    int n = snprintf(buf, len, "%s", txt);
    free(txt);
    return (n < 0 || (size_t)n >= len) ? -1 : n;
}

bool rf_plugin_stage_path_ok(const char *path) {
    size_t pre = strlen(RF_PLUGIN_STAGE_DIR);
    if (!path || strncmp(path, RF_PLUGIN_STAGE_DIR "/", pre + 1) != 0) return false;
    const char *name = path + pre + 1;
    size_t n = strlen(name);
    if (n < 8 || n > 80 || strcmp(name + n - 7, ".tar.gz") != 0) return false;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    }
    if (strstr(name, "..")) return false;
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static const char *blob_status_text(uint8_t st) {
    switch (st) {
        case RF_BLOB_BUSY: return "the remote is busy (an update or another package)";
        case RF_BLOB_NO_SPACE: return "not enough free space on the remote";
        case RF_BLOB_TOO_LARGE: return "the package is too large";
        case RF_BLOB_BAD_KIND: return "the remote takes no plugin packages (Linux 6.18 remotes only)";
        case RF_BLOB_BAD_DIGEST: return "the package arrived damaged (SHA-256)";
        case RF_BLOB_INSTALL_FAILED: return "the remote refused the package";
        default: return "unknown status";
    }
}

/* ---------------------------------------------------------------- the transfer */

static bool file_digests(FILE *f, uint32_t *crc_out, uint8_t digest[32]) {
    uint8_t buf[4096];
    size_t n;
    uint32_t crc = 0xFFFFFFFFu;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    rewind(f);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
        }
        sha256_update(&ctx, buf, n);
    }
    bool ok = !ferror(f);
    sha256_final(digest, &ctx);
    *crc_out = ~crc;
    rewind(f);
    return ok;
}

/* The stop-and-wait transfer (RF_MSG_BLOB_CHUNK) for a remote that takes no windowed frames */
static bool send_stop_and_wait(FILE *f, uint8_t slot, uint32_t start, uint32_t size, char *err, size_t err_sz) {
    uint32_t chunks = (size + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES;
    for (uint32_t c = start; c < chunks && g_running; c++) {
        uint8_t p[25] = { 0 };
        if (fseek(f, (long)c * RF_BLOB_CHUNK_BYTES, SEEK_SET) != 0) break;
        size_t rd = fread(&p[3], 1, RF_BLOB_CHUNK_BYTES, f);
        if (rd == 0) { snprintf(err, err_sz, "package read error"); return false; }
        p[0] = (uint8_t)(c & 0xFF);
        p[1] = (uint8_t)(c >> 8);
        p[2] = (uint8_t)rd;
        rf_frame_t fr;
        bool acked = false;
        for (int t = 0; t < 8 && g_running && !acked; t++) {
            rf_build_frame(&fr, slot, RF_MSG_BLOB_CHUNK, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 3 + rd);
            acked = rf_send_frame_acked(&fr, 800) == 0 && g_ack_status == 0;
            if (!acked) usleep(50000);
        }
        if (!acked) { snprintf(err, err_sz, "chunk %u not acknowledged (can resume)", c); return false; }
        pthread_mutex_lock(&s_job_lock);
        s_job.sent = (c + 1) * RF_BLOB_CHUNK_BYTES > size ? size : (c + 1) * RF_BLOB_CHUNK_BYTES;
        pthread_mutex_unlock(&s_job_lock);
    }
    return g_running;
}

static void *install_worker(void *arg) {
    (void)arg;
    int slot;
    char path[160];
    pthread_mutex_lock(&s_job_lock);
    slot = s_job.slot;
    snprintf(path, sizeof(path), "%s", s_job.path);
    pthread_mutex_unlock(&s_job_lock);

    FILE *f = fopen(path, "rb");
    if (!f) { job_set(JOB_FAILED, "the staged package is gone"); return NULL; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size <= 0 || (unsigned long)size > RF_BLOB_MAX_BYTES) {
        fclose(f);
        job_set(JOB_FAILED, "the package is empty or larger than 1 MB");
        return NULL;
    }
    uint32_t crc = 0;
    uint8_t digest[32];
    if (!file_digests(f, &crc, digest)) {
        fclose(f);
        job_set(JOB_FAILED, "package read error");
        return NULL;
    }
    pthread_mutex_lock(&s_job_lock);
    s_job.total = (uint32_t)size;
    pthread_mutex_unlock(&s_job_lock);

    /* a config push or an IR blob that runs ends first (the radio's power mode, one blob at a
     * time on the remote); 60 s at most */
    for (int w = 0; w < 600 && (g_config_push_running || rf_blob_busy()) && g_running; w++) usleep(100000);
    if (g_config_push_running || rf_blob_busy() || is_ota_busy()) {
        fclose(f);
        job_set(JOB_FAILED, "a config push, an IR transfer or a remote update runs: try again when it ends");
        return NULL;
    }
    job_set(JOB_SENDING, NULL);
    printf("[*] Remote plugin transfer to slot %d: %ld bytes, CRC32 %08X\n", slot, size, crc);

    rf_set_power_mode(RF_PM_TRANSFER);
    rf_wake_remote((uint8_t)slot, 4);

    uint8_t sp[25] = { 0 };
    sp[0] = RF_BLOB_KIND_PLUGIN;
    sp[1] = RF_BLOB_FMT_TGZ;
    for (int i = 0; i < 4; i++) {
        sp[2 + i] = (uint8_t)((uint32_t)size >> (8 * i));
        sp[6 + i] = (uint8_t)(crc >> (8 * i));
    }
    rf_frame_t fr;
    int ack = -1;
    for (int t = 1; t <= BLOB_START_TRIES && g_running && ack != 0; t++) {
        rf_build_frame(&fr, (uint8_t)slot, RF_MSG_BLOB_START, ++g_tx_seq, RF_FLAG_ACK_REQ, sp, 10);
        ack = rf_send_frame_acked(&fr, 1000);
        if (ack != 0) usleep(500000);
    }
    char err[160] = "";
    bool ok = false;
    if (ack != 0) {
        snprintf(err, sizeof(err), "the remote did not answer (asleep or out of range)");
    } else if (g_ack_status != RF_BLOB_OK) {
        pthread_mutex_lock(&s_job_lock);
        s_job.status = (uint8_t)g_ack_status;
        pthread_mutex_unlock(&s_job_lock);
        snprintf(err, sizeof(err), "%s", blob_status_text((uint8_t)g_ack_status));
    } else if (g_ack_payload[4] == RF_OTA_WINDOWED) {
        uint32_t tot = ((uint32_t)size + RF_OTA_DATA_BYTES - 1) / RF_OTA_DATA_BYTES;
        uint32_t resume = (uint32_t)g_ack_payload[6] | ((uint32_t)g_ack_payload[7] << 8);
        if (resume > tot) resume = 0;
        if (resume) printf("[*] Remote plugin transfer: resuming at chunk %u of %u\n", resume, tot);
        ok = rf_send_windowed(f, (uint8_t)slot, resume, tot, (uint32_t)size, job_progress, "plugin", err, sizeof(err));
    } else {
        uint32_t resume = (uint32_t)g_ack_payload[2] | ((uint32_t)g_ack_payload[3] << 8);
        ok = send_stop_and_wait(f, (uint8_t)slot, resume, (uint32_t)size, err, sizeof(err));
    }
    fclose(f);

    if (ok) {
        job_set(JOB_INSTALLING, NULL);
        uint8_t ep[25] = { 0 };
        ep[0] = 0x01; /* SHA-256, first 20 bytes */
        memcpy(&ep[1], digest, 20);
        rf_build_frame(&fr, (uint8_t)slot, RF_MSG_BLOB_END, ++g_tx_seq, RF_FLAG_ACK_REQ, ep, 21);
        ack = -1;
        /* the same frame again: a late ACK of the first still counts, and a remote that
         * installed it answers a repeat with the same result */
        for (int t = 1; t <= BLOB_END_ATTEMPTS && g_running && ack != 0; t++) ack = rf_send_frame_acked(&fr, BLOB_END_WAIT_MS);
        if (ack != 0) {
            ok = false;
            snprintf(err, sizeof(err), "the remote did not confirm the install");
        } else if (g_ack_status != RF_BLOB_OK) {
            ok = false;
            pthread_mutex_lock(&s_job_lock);
            s_job.status = (uint8_t)g_ack_status;
            s_job.detail = g_ack_payload[2];
            pthread_mutex_unlock(&s_job_lock);
            if (g_ack_status == RF_BLOB_INSTALL_FAILED)
                snprintf(err, sizeof(err), "the remote refused the package (error %u)", g_ack_payload[2]);
            else
                snprintf(err, sizeof(err), "%s", blob_status_text((uint8_t)g_ack_status));
        }
    }
    if (!is_ota_busy()) rf_set_power_mode(RF_PM_ACTIVE);
    if (ok) {
        unlink(path); /* the Hub keeps no copy */
        pthread_mutex_lock(&s_job_lock);
        s_job.sent = s_job.total;
        pthread_mutex_unlock(&s_job_lock);
        job_set(JOB_DONE, "");
        printf("[+] Remote plugin %s installed on slot %d\n", s_job.id[0] ? s_job.id : "package", slot);
    } else {
        job_set(JOB_FAILED, err);
    }
    return NULL;
}

int rf_plugin_install_start(int slot, const char *path, const char *id) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || is_companion_slot((uint8_t)slot)) return -2;
    if (!g_remote_versions[slot - 1].theme_api && !g_remote_versions[slot - 1].plugin_api) return -2;
    if (!rf_plugin_stage_path_ok(path)) return -3;
    if (is_ota_busy() || g_config_push_running || rf_blob_busy()) return -1;
    pthread_mutex_lock(&s_job_lock);
    if (s_job.state == JOB_PREPARING || s_job.state == JOB_SENDING || s_job.state == JOB_INSTALLING) {
        pthread_mutex_unlock(&s_job_lock);
        return -1;
    }
    memset(&s_job, 0, sizeof(s_job));
    s_job.state = JOB_PREPARING;
    s_job.slot = slot;
    snprintf(s_job.path, sizeof(s_job.path), "%s", path);
    if (id && rf_plugin_id_valid(id)) snprintf(s_job.id, sizeof(s_job.id), "%s", id);
    s_job.started_ms = get_monotonic_ms();
    pthread_mutex_unlock(&s_job_lock);
    pthread_t th;
    if (rf_create_thread(&th, 96 * 1024, install_worker, NULL) != 0) {
        job_set(JOB_FAILED, "thread not started");
        return -1;
    }
    pthread_detach(th);
    return 0;
}

/* ---------------------------------------------------------------- control */

/* One CTRL request at a time per Hub: the list answer is collected for one slot */
static pthread_mutex_t s_ctrl_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t s_list_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_list_cond = PTHREAD_COND_INITIALIZER;
static struct {
    int slot;              /* the slot being listed, 0 = none */
    bool done;
    int count;
    rf_plugin_entry_t entries[RF_PLUGIN_LIST_MAX];
} s_list;
static rf_plugin_space_t s_space[MAX_PAIRED_REMOTES];

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void rf_plugin_space(int slot, rf_plugin_space_t *out) {
    memset(out, 0, sizeof(*out));
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    pthread_mutex_lock(&s_list_lock);
    *out = s_space[slot - 1];
    pthread_mutex_unlock(&s_list_lock);
}

static struct {
    char id[RF_PLUGIN_ID_MAX + 1];
    int state;
} s_app[MAX_PAIRED_REMOTES];

static void build_ctrl(uint8_t *p, uint8_t op, uint8_t arg, const char *id) {
    memset(p, 0, 25);
    p[0] = op;
    p[1] = arg;
    if (id) {
        size_t n = strlen(id);
        if (n > RF_PLUGIN_ID_MAX) n = RF_PLUGIN_ID_MAX;
        memcpy(&p[2], id, n);
    }
}

/* The theme the Hub keeps for the remote (remote_slot<N>_config.json "theme"): a settings push
 * sends a built-in theme by its id and keeps the remote's own choice for any other name, so a
 * plugin theme set by name is not undone by the next push */
static void note_hub_theme(int slot, const char *id, bool removed) {
    char path[64];
    snprintf(path, sizeof(path), "/data/harmony/remote_slot%d_config.json", slot);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    cJSON *o = cJSON_Parse(buf);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return; }
    cJSON *t = cJSON_GetObjectItemCaseSensitive(o, "theme");
    bool change = removed ? (cJSON_IsString(t) && strcmp(t->valuestring, id) == 0) : true;
    if (change) {
        cJSON_DeleteItemFromObjectCaseSensitive(o, "theme");
        cJSON_AddStringToObject(o, "theme", removed ? "classic" : id);
        char *txt = cJSON_PrintUnformatted(o);
        if (txt && atomic_file_write_str(path, txt) != 0) printf("[-] %s: theme not saved\n", path);
        free(txt);
    }
    cJSON_Delete(o);
}

int rf_plugin_ctrl(int slot, uint8_t op, uint8_t arg, const char *id, uint8_t *status) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return -1;
    uint8_t p[25];
    build_ctrl(p, op, arg, id);
    rf_frame_t fr;
    int ack = -1;
    pthread_mutex_lock(&s_ctrl_lock);
    for (int t = 0; t < 3 && g_running && ack != 0; t++) {
        rf_build_frame(&fr, (uint8_t)slot, RF_MSG_PLUGIN_CTRL, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 2 + RF_PLUGIN_ID_MAX + 1);
        /* a removal can take a moment on the remote's flash */
        ack = rf_send_frame_acked(&fr, op == RF_PLUGIN_OP_REMOVE ? 3000 : 1000);
    }
    uint8_t st = ack == 0 ? (uint8_t)g_ack_status : 0xFF;
    pthread_mutex_unlock(&s_ctrl_lock);
    if (ack != 0) return -1;
    if (status) *status = st;
    if (st == 0 && id && op == RF_PLUGIN_OP_SET_THEME && arg == RF_THEME_SLOT_NOW) note_hub_theme(slot, id, false);
    if (st == 0 && id && op == RF_PLUGIN_OP_REMOVE) note_hub_theme(slot, id, true);
    return 0;
}

int rf_plugin_list(int slot, rf_plugin_entry_t *out, int max, int timeout_ms) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return -1;
    pthread_mutex_lock(&s_list_lock);
    s_list.slot = slot;
    s_list.done = false;
    s_list.count = 0;
    pthread_mutex_unlock(&s_list_lock);
    uint8_t st = 0;
    if (rf_plugin_ctrl(slot, RF_PLUGIN_OP_LIST, 0, NULL, &st) != 0) {
        pthread_mutex_lock(&s_list_lock);
        s_list.slot = 0;
        pthread_mutex_unlock(&s_list_lock);
        return -1;
    }
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += timeout_ms / 1000;
    until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&s_list_lock);
    while (!s_list.done && g_running) {
        if (pthread_cond_timedwait(&s_list_cond, &s_list_lock, &until) == ETIMEDOUT) break;
    }
    int n = -1;
    if (s_list.done) {
        n = s_list.count < max ? s_list.count : max;
        memcpy(out, s_list.entries, (size_t)n * sizeof(*out));
    }
    s_list.slot = 0;
    pthread_mutex_unlock(&s_list_lock);
    return n;
}

int rf_plugin_app_state(int slot, char *id, size_t id_sz) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return RF_APP_STATE_STOPPED;
    pthread_mutex_lock(&s_list_lock);
    snprintf(id, id_sz, "%s", s_app[slot - 1].id);
    int st = s_app[slot - 1].state;
    pthread_mutex_unlock(&s_list_lock);
    return st;
}

static void copy_id(char *dst, const uint8_t *src) {
    size_t n = 0;
    while (n < RF_PLUGIN_ID_MAX && src[n]) { dst[n] = (char)src[n]; n++; }
    dst[n] = '\0';
}

static void post_app_ended(int slot, const char *id);

void rf_plugin_note_ctrl(uint8_t slot, const rf_frame_t *f) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    char ended[RF_PLUGIN_ID_MAX + 1] = "";
    pthread_mutex_lock(&s_list_lock);
    switch (f->payload[0]) {
        case RF_PLUGIN_OP_ENTRY:
            if (s_list.slot == slot && !s_list.done && s_list.count < RF_PLUGIN_LIST_MAX) {
                rf_plugin_entry_t *e = &s_list.entries[s_list.count];
                copy_id(e->id, &f->payload[7]);
                e->type = f->payload[3] & RF_PLUGIN_TYPE_MASK;
                e->flags = f->payload[3] & (uint8_t)~RF_PLUGIN_TYPE_MASK;
                memcpy(e->ver, &f->payload[4], 3);
                /* a repeated frame (the radio resent it) is not listed twice */
                bool dup = false;
                for (int i = 0; i < s_list.count; i++) dup = dup || strcmp(s_list.entries[i].id, e->id) == 0;
                if (rf_plugin_id_valid(e->id) && !dup) s_list.count++;
            }
            break;
        case RF_PLUGIN_OP_LIST_END:
            if (s_list.slot == slot) {
                /* a remote_ui from before the room was reported sends zeros there */
                s_space[slot - 1].data_free_kb = get_le32(&f->payload[3]);
                s_space[slot - 1].data_keep_kb = get_le32(&f->payload[7]);
                s_space[slot - 1].tmp_free_kb = get_le32(&f->payload[11]);
                s_space[slot - 1].tmp_need_kb = get_le32(&f->payload[15]);
                s_list.done = true;
                pthread_cond_broadcast(&s_list_cond);
            }
            break;
        case RF_PLUGIN_OP_APP_STATE:
            s_app[slot - 1].state = f->payload[1];
            copy_id(s_app[slot - 1].id, &f->payload[2]);
            if (f->payload[1] == RF_APP_STATE_STOPPED || f->payload[1] == RF_APP_STATE_CRASHED) {
                printf("[*] Remote plugin app %s on slot %d %s\n", s_app[slot - 1].id, slot,
                       f->payload[1] == RF_APP_STATE_CRASHED ? "crashed" : "stopped");
                snprintf(ended, sizeof(ended), "%s", s_app[slot - 1].id);
            }
            break;
        case RF_PLUGIN_OP_CHANGED:
        default:
            break;
    }
    pthread_mutex_unlock(&s_list_lock);
    if (f->flags & RF_FLAG_ACK_REQ) {
        rf_frame_t ack;
        rf_build_ack(&ack, slot, f->seq, 0x00);
        rf_send_frame(&ack);
    }
    if (ended[0]) post_app_ended(slot, ended); /* after the ACK: the remote does not wait on it */
}

/* ---------------------------------------------------------------- gateway messages */

/* Reassembles RF_MSG_PLUGIN_DATA fragments from one remote and posts the message to hub_daemon
 * (POST /api/rf/plugin-message, loopback only). The remote puts the app's id, a NUL and the
 * message; hub_daemon answers through POST /api/rf/plugin-send. */
static struct {
    uint8_t msg_id;
    uint8_t count;
    uint8_t got;
    uint8_t have[(RF_PLUGIN_MSG_MAX / RF_PLUGIN_DATA_BYTES + 8) / 8 + 1];
    size_t len;
    uint8_t buf[RF_PLUGIN_MSG_MAX + RF_PLUGIN_ID_MAX + 2];
    uint64_t last_ms;
} s_rx[MAX_PAIRED_REMOTES];

/* The message is "<plugin id>\0<JSON text>" (remote_ui puts the id of the app that sent it); it
 * goes to hub_daemon's gateway as {"slot", "plugin", "message"} (the body reader there stops at
 * a NUL byte, so no raw bytes) */
static void post_to_daemon(int slot, const uint8_t *msg, size_t len) {
    size_t idlen = strnlen((const char *)msg, len);
    if (idlen == len || idlen == 0 || idlen > RF_PLUGIN_ID_MAX) return;
    char id[RF_PLUGIN_ID_MAX + 1];
    memcpy(id, msg, idlen);
    id[idlen] = '\0';
    if (!rf_plugin_id_valid(id)) return;
    size_t tlen = len - idlen - 1;
    char *text = malloc(tlen + 1);
    if (!text) return;
    memcpy(text, msg + idlen + 1, tlen);
    text[tlen] = '\0';
    if (strlen(text) != tlen) { free(text); return; } /* a NUL inside: not text */
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "slot", slot);
    cJSON_AddStringToObject(o, "plugin", id);
    cJSON_AddStringToObject(o, "message", text);
    free(text);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!body) return;
    char resp[256];
    if (http_request_local(DAEMON_PORT, "POST", "/api/rf/plugin-message", body, resp, sizeof(resp), 1500) < 0)
        printf("[-] Remote plugin message from slot %d (%s) not delivered to hub_daemon\n", slot, id);
    free(body);
}

/* The app ended: hub_daemon's gateway ends its event subscriptions */
static void post_app_ended(int slot, const char *id) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "slot", slot);
    cJSON_AddStringToObject(o, "plugin", id);
    cJSON_AddBoolToObject(o, "ended", 1);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char resp[128];
    if (body) http_request_local(DAEMON_PORT, "POST", "/api/rf/plugin-message", body, resp, sizeof(resp), 1500);
    free(body);
}

void rf_plugin_note_data(uint8_t slot, const rf_frame_t *f) {
    if (f->flags & RF_FLAG_ACK_REQ) {
        rf_frame_t ack;
        rf_build_ack(&ack, slot, f->seq, 0x00);
        rf_send_frame(&ack);
    }
    if (slot < 1 || slot > MAX_PAIRED_REMOTES) return;
    uint8_t mid = f->payload[0], idx = f->payload[1], count = f->payload[2], len = f->payload[3];
    size_t max_frags = (sizeof(s_rx[0].buf) + RF_PLUGIN_DATA_BYTES - 1) / RF_PLUGIN_DATA_BYTES;
    if (count == 0 || count > max_frags || idx >= count || len == 0 || len > RF_PLUGIN_DATA_BYTES) return;
    __typeof__(s_rx[0]) *r = &s_rx[slot - 1];
    uint64_t now = get_monotonic_ms();
    if (r->msg_id != mid || r->count != count || now - r->last_ms > 5000) {
        memset(r, 0, sizeof(*r));
        r->msg_id = mid;
        r->count = count;
    }
    r->last_ms = now;
    if (r->have[idx / 8] & (1u << (idx % 8))) return; /* a resent fragment */
    size_t off = (size_t)idx * RF_PLUGIN_DATA_BYTES;
    if (off + len > sizeof(r->buf)) return;
    memcpy(r->buf + off, &f->payload[4], len);
    r->have[idx / 8] |= (uint8_t)(1u << (idx % 8));
    r->got++;
    if (idx + 1 == count) r->len = off + len;
    if (r->got == count && r->len) {
        post_to_daemon(slot, r->buf, r->len);
        r->count = 0; /* done: a late resend starts a new, incomplete message */
        r->got = 0;
    }
}

int rf_plugin_send_data(int slot, const uint8_t *msg, size_t len) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !msg || len == 0 || len > RF_PLUGIN_MSG_MAX + RF_PLUGIN_ID_MAX + 1)
        return -1;
    static uint8_t s_msg_id;
    size_t count = (len + RF_PLUGIN_DATA_BYTES - 1) / RF_PLUGIN_DATA_BYTES;
    if (count > 255) return -1;
    pthread_mutex_lock(&s_ctrl_lock);
    uint8_t mid = ++s_msg_id;
    int rc = 0;
    for (size_t i = 0; i < count && rc == 0; i++) {
        uint8_t p[25] = { 0 };
        size_t n = len - i * RF_PLUGIN_DATA_BYTES;
        if (n > RF_PLUGIN_DATA_BYTES) n = RF_PLUGIN_DATA_BYTES;
        p[0] = mid;
        p[1] = (uint8_t)i;
        p[2] = (uint8_t)count;
        p[3] = (uint8_t)n;
        memcpy(&p[4], msg + i * RF_PLUGIN_DATA_BYTES, n);
        rf_frame_t fr;
        int ack = -1;
        for (int t = 0; t < 4 && g_running && ack != 0; t++) {
            rf_build_frame(&fr, (uint8_t)slot, RF_MSG_PLUGIN_DATA, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 4 + n);
            ack = rf_send_frame_acked(&fr, 600);
        }
        if (ack != 0) rc = -1;
    }
    pthread_mutex_unlock(&s_ctrl_lock);
    return rc;
}
