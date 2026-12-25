/* Blob transfer over RF: rf_blob.h. The sender follows the remote plugin package transfer
 * (rf_plugin.c of plan-remote-plugins.md) frame for frame, so both kinds share one receiver on
 * the remote (remote_blob.c). */
#define _GNU_SOURCE
#include "rf_blob.h"
#include "rf_state.h"
#include "rf_spi.h"
#include "rf_ota.h"
#include "rf_ir_push.h"
#include "rf_plugin.h"
#include "sha256.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BLOB_START_TRIES   10
#define BLOB_END_ATTEMPTS  3
#define BLOB_END_WAIT_MS   8000
#define LEARNED_MAX_BYTES  16384

static pthread_mutex_t s_send_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int s_sending;

/* rf_plugin.c's (the plugin packages); this default for the tests that link rf_blob.c without it */
__attribute__((weak)) bool rf_plugin_busy(void) {
    return false;
}

bool rf_blob_busy(void) {
    return s_sending != 0;
}

const char *rf_blob_status_text(uint8_t st) {
    switch (st) {
        case RF_BLOB_OK: return "ok";
        case RF_BLOB_BUSY: return "the remote is busy (an update or another blob)";
        case RF_BLOB_NO_SPACE: return "not enough free space on the remote";
        case RF_BLOB_TOO_LARGE: return "too large for the remote";
        case RF_BLOB_BAD_KIND: return "the remote does not take this kind (Linux 6.18 remotes only)";
        case RF_BLOB_BAD_DIGEST: return "arrived damaged (SHA-256)";
        case RF_BLOB_INSTALL_FAILED: return "the remote could not install it";
        case RF_BLOB_HAVE: return "the remote has it already";
        case RF_BLOB_NO_POWER: return "the remote must be on its cradle or a charger";
        default: return "unknown status";
    }
}

static void put_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool file_digests(FILE *f, uint32_t size, uint32_t *crc_out, uint8_t digest[32]) {
    uint8_t buf[4096];
    size_t n;
    uint32_t total = 0;
    uint32_t crc = 0xFFFFFFFFu;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    rewind(f);
    while (total < size && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (n > size - total) n = size - total;
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
        }
        sha256_update(&ctx, buf, n);
        total += (uint32_t)n;
    }
    bool ok = !ferror(f) && total == size;
    sha256_final(digest, &ctx);
    *crc_out = ~crc;
    rewind(f);
    return ok;
}

/* the progress callback of rf_send_windowed() has no user pointer: one transfer at a time */
static void (*s_progress)(uint32_t sent, uint32_t total);

static void windowed_progress(uint32_t contig, uint32_t tot_chunks, uint32_t tot_bytes) {
    (void)tot_chunks;
    uint64_t done = (uint64_t)contig * RF_OTA_DATA_BYTES;
    if (s_progress) s_progress(done > tot_bytes ? tot_bytes : (uint32_t)done, tot_bytes);
}

/* The stop-and-wait transfer (RF_MSG_BLOB_CHUNK) for a remote that takes no windowed frames */
static bool send_stop_and_wait(FILE *f, uint8_t slot, uint32_t start, uint32_t size, char *err, size_t err_sz) {
    uint32_t chunks = (size + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES;
    for (uint32_t c = start; c < chunks && g_running; c++) {
        uint8_t p[25] = { 0 };
        if (fseek(f, (long)c * RF_BLOB_CHUNK_BYTES, SEEK_SET) != 0) break;
        size_t want = size - c * RF_BLOB_CHUNK_BYTES < RF_BLOB_CHUNK_BYTES ? size - c * RF_BLOB_CHUNK_BYTES : RF_BLOB_CHUNK_BYTES;
        size_t rd = fread(&p[3], 1, want, f);
        if (rd == 0) {
            snprintf(err, err_sz, "read error");
            return false;
        }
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
        if (!acked) {
            snprintf(err, err_sz, "chunk %u not acknowledged (can resume)", c);
            return false;
        }
        if (s_progress) s_progress((c + 1) * RF_BLOB_CHUNK_BYTES > size ? size : (c + 1) * RF_BLOB_CHUNK_BYTES, size);
    }
    return g_running;
}

rf_blob_result_t rf_blob_send(FILE *f, uint32_t size, uint8_t slot, uint8_t kind, uint8_t fmt,
                              void (*progress)(uint32_t sent, uint32_t total), const char *label,
                              uint8_t *status, uint8_t *detail, char *err, size_t err_sz) {
    char scratch[8];
    if (!err) {
        err = scratch;
        err_sz = sizeof(scratch);
    }
    err[0] = '\0';
    if (status) *status = 0;
    if (detail) *detail = 0;
    if (!label) label = "blob";
    if (!f || size == 0 || size > RF_BLOB_MAX_BYTES) {
        snprintf(err, err_sz, "empty or larger than %u KB", RF_BLOB_MAX_BYTES / 1024);
        return RF_BLOB_LOCAL;
    }
    uint32_t crc = 0;
    uint8_t digest[32];
    if (!file_digests(f, size, &crc, digest)) {
        snprintf(err, err_sz, "read error");
        return RF_BLOB_LOCAL;
    }
    if (pthread_mutex_trylock(&s_send_lock) != 0) {
        snprintf(err, err_sz, "another blob transfer runs");
        return RF_BLOB_LOCAL;
    }
    if (is_ota_busy() && kind != RF_BLOB_KIND_SYSTEM) { /* the system update is the OTA that runs */
        pthread_mutex_unlock(&s_send_lock);
        snprintf(err, err_sz, "a remote update runs");
        return RF_BLOB_LOCAL;
    }
    if (rf_plugin_busy()) { /* the remote takes one blob at a time */
        pthread_mutex_unlock(&s_send_lock);
        snprintf(err, err_sz, "a plugin transfer runs");
        return RF_BLOB_LOCAL;
    }
    s_sending = 1;
    s_progress = progress;
    rf_set_power_mode(RF_PM_TRANSFER);

    uint8_t sp[25] = { 0 };
    sp[0] = kind;
    sp[1] = fmt;
    put_le32(&sp[2], size);
    put_le32(&sp[6], crc);
    rf_frame_t fr;
    int ack = -1;
    for (int t = 1; t <= BLOB_START_TRIES && g_running && ack != 0; t++) {
        rf_build_frame(&fr, slot, RF_MSG_BLOB_START, ++g_tx_seq, RF_FLAG_ACK_REQ, sp, 10);
        ack = rf_send_frame_acked(&fr, 1000);
        if (ack != 0) usleep(t < 3 ? 100000 : 500000);
    }
    rf_blob_result_t res = RF_BLOB_SENT;
    bool ok = false;
    if (ack != 0) {
        snprintf(err, err_sz, "the remote did not answer (asleep or out of range)");
        res = RF_BLOB_NO_ANSWER;
    } else if (g_ack_status == RF_BLOB_HAVE) {
        res = RF_BLOB_HELD;
    } else if (g_ack_status != RF_BLOB_OK) {
        if (status) *status = (uint8_t)g_ack_status;
        snprintf(err, err_sz, "%s", rf_blob_status_text((uint8_t)g_ack_status));
        res = RF_BLOB_REFUSED;
    } else if (g_ack_payload[4] == RF_OTA_WINDOWED) {
        uint32_t tot = (size + RF_OTA_DATA_BYTES - 1) / RF_OTA_DATA_BYTES;
        uint32_t resume = rf_get_resume(g_ack_payload);
        if (resume > tot) resume = 0;
        if (resume) printf("[*] Hub RF %s: resuming at chunk %u of %u\n", label, resume, tot);
        ok = rf_send_windowed(f, slot, resume, tot, size, windowed_progress, label, err, err_sz);
    } else if (size > RF_BLOB_STOP_WAIT_MAX_BYTES) {
        snprintf(err, err_sz, "%s", rf_blob_status_text(RF_BLOB_TOO_LARGE));
    } else {
        uint32_t resume = (uint32_t)g_ack_payload[2] | ((uint32_t)g_ack_payload[3] << 8);
        ok = send_stop_and_wait(f, slot, resume, size, err, err_sz);
    }
    if (res == RF_BLOB_SENT && !ok) {
        res = RF_BLOB_NO_ANSWER;
        if (!err[0]) snprintf(err, err_sz, "hub_rf is stopping");
    }

    if (res == RF_BLOB_SENT) {
        uint8_t ep[25] = { 0 };
        ep[0] = 0x01; /* SHA-256, first 20 bytes */
        memcpy(&ep[1], digest, 20);
        rf_build_frame(&fr, slot, RF_MSG_BLOB_END, ++g_tx_seq, RF_FLAG_ACK_REQ, ep, 21);
        ack = -1;
        /* the same frame again: a late ACK of the first still counts, and a remote that
         * installed it answers a repeat with the same result */
        for (int t = 1; t <= BLOB_END_ATTEMPTS && g_running && ack != 0; t++) ack = rf_send_frame_acked(&fr, BLOB_END_WAIT_MS);
        if (ack != 0) {
            snprintf(err, err_sz, "the remote did not confirm the blob");
            res = RF_BLOB_NO_ANSWER;
        } else if (g_ack_status != RF_BLOB_OK) {
            if (status) *status = (uint8_t)g_ack_status;
            if (detail) *detail = g_ack_payload[2];
            snprintf(err, err_sz, "%s", rf_blob_status_text((uint8_t)g_ack_status));
            res = RF_BLOB_REFUSED;
        }
    }
    if (!is_ota_busy()) rf_set_power_mode(RF_PM_ACTIVE);
    s_progress = NULL;
    s_sending = 0;
    pthread_mutex_unlock(&s_send_lock);
    if (res == RF_BLOB_SENT)
        printf("[+] Hub RF %s to slot %u: %u bytes\n", label, (unsigned)slot, size);
    else if (res != RF_BLOB_HELD)
        printf("[-] Hub RF %s to slot %u: %s\n", label, (unsigned)slot, err);
    return res;
}

rf_blob_result_t rf_blob_send_buf(const uint8_t *data, size_t len, uint8_t slot, uint8_t kind, uint8_t fmt,
                                  const char *label, uint8_t *status, char *err, size_t err_sz) {
    char path[64];
    snprintf(path, sizeof(path), "/tmp/rf_blob_%u_%u.bin", (unsigned)slot, (unsigned)kind);
    FILE *f = fopen(path, "w+b");
    if (!f) {
        if (err) snprintf(err, err_sz, "no room in /tmp");
        return RF_BLOB_LOCAL;
    }
    unlink(path); /* gone once closed */
    if (!data || len == 0 || fwrite(data, 1, len, f) != len || fflush(f) != 0) {
        fclose(f);
        if (err) snprintf(err, err_sz, "no room in /tmp");
        return RF_BLOB_LOCAL;
    }
    rf_blob_result_t r = rf_blob_send(f, (uint32_t)len, slot, kind, fmt, NULL, label, status, NULL, err, err_sz);
    fclose(f);
    return r;
}

/* ---- remote -> Hub ---- */

static struct {
    uint8_t *buf;
    uint8_t kind;
    uint32_t size, crc, chunks;
    uint8_t *have;          /* a byte per chunk */
    uint8_t end_status;     /* the answer to the last END, for a repeat */
    bool ended;             /* end_status belongs to a blob of this run of hub_rf */
} s_rx[MAX_PAIRED_REMOTES];

static void rx_free(int i) {
    free(s_rx[i].buf);
    free(s_rx[i].have);
    s_rx[i].buf = NULL;
    s_rx[i].have = NULL;
    s_rx[i].size = 0;
}

static void blob_ack(uint8_t slot, uint8_t seq, uint8_t status, uint32_t resume) {
    rf_frame_t ack;
    rf_build_ack(&ack, slot, seq, status);
    ack.payload[2] = (uint8_t)(resume & 0xFF);
    ack.payload[3] = (uint8_t)(resume >> 8);
    rf_send_frame(&ack);
}

static uint32_t rx_contig(int i) {
    uint32_t c = 0;
    while (c < s_rx[i].chunks && s_rx[i].have[c]) c++;
    return c;
}

void rf_blob_handle_frame(uint8_t slot, uint8_t type, uint8_t seq, uint8_t flags, const uint8_t *p) {
    if (slot < 1 || slot > MAX_PAIRED_REMOTES || !p) return;
    int i = slot - 1;
    bool want_ack = (flags & RF_FLAG_ACK_REQ) != 0;
    if (type == RF_MSG_BLOB_START) {
        uint8_t kind = p[0], fmt = p[1];
        uint32_t size = get_le32(&p[2]), crc = get_le32(&p[6]);
        if (kind != RF_BLOB_KIND_IR_LEARNED || fmt != RF_BLOB_FMT_RAW) {
            if (want_ack) blob_ack(slot, seq, RF_BLOB_BAD_KIND, 0);
            return;
        }
        if (size == 0 || size > LEARNED_MAX_BYTES) {
            if (want_ack) blob_ack(slot, seq, RF_BLOB_TOO_LARGE, 0);
            return;
        }
        /* a START again for the blob that is coming in (its ACK was lost): resume */
        if (s_rx[i].buf && s_rx[i].kind == kind && s_rx[i].size == size && s_rx[i].crc == crc) {
            if (want_ack) blob_ack(slot, seq, RF_BLOB_OK, rx_contig(i));
            return;
        }
        rx_free(i);
        s_rx[i].ended = false;
        s_rx[i].chunks = (size + RF_BLOB_CHUNK_BYTES - 1) / RF_BLOB_CHUNK_BYTES;
        s_rx[i].buf = malloc(size);
        s_rx[i].have = calloc(s_rx[i].chunks, 1);
        if (!s_rx[i].buf || !s_rx[i].have) {
            rx_free(i);
            if (want_ack) blob_ack(slot, seq, RF_BLOB_NO_SPACE, 0);
            return;
        }
        s_rx[i].kind = kind;
        s_rx[i].size = size;
        s_rx[i].crc = crc;
        if (want_ack) blob_ack(slot, seq, RF_BLOB_OK, 0);
    } else if (type == RF_MSG_BLOB_CHUNK) {
        uint32_t c = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
        uint32_t len = p[2];
        uint32_t off = c * RF_BLOB_CHUNK_BYTES;
        bool ok = s_rx[i].buf && c < s_rx[i].chunks && len >= 1 && len <= RF_BLOB_CHUNK_BYTES && off + len <= s_rx[i].size;
        if (ok) {
            memcpy(s_rx[i].buf + off, &p[3], len);
            s_rx[i].have[c] = 1;
        }
        if (want_ack) blob_ack(slot, seq, ok ? RF_BLOB_OK : RF_BLOB_BUSY, ok ? rx_contig(i) : 0);
    } else if (type == RF_MSG_BLOB_END) {
        if (!s_rx[i].buf) {
            /* END again after its ACK was lost: the same answer. With no blob (hub_rf restarted
             * during the transfer) it is no success: the remote sends the code again */
            if (want_ack) blob_ack(slot, seq, s_rx[i].ended ? s_rx[i].end_status : RF_BLOB_BUSY, 0);
            return;
        }
        uint8_t digest[32];
        sha256_ctx_t ctx;
        sha256_init(&ctx);
        sha256_update(&ctx, s_rx[i].buf, s_rx[i].size);
        sha256_final(digest, &ctx);
        bool ok = p[0] == 1 && rx_contig(i) == s_rx[i].chunks && rf_crc32(s_rx[i].buf, s_rx[i].size) == s_rx[i].crc &&
                  memcmp(digest, &p[1], 20) == 0;
        s_rx[i].end_status = ok ? RF_BLOB_OK : RF_BLOB_BAD_DIGEST;
        s_rx[i].ended = true;
        if (want_ack) blob_ack(slot, seq, s_rx[i].end_status, 0);
        if (ok) rf_ir_learned_received(slot, s_rx[i].buf, s_rx[i].size);
        rx_free(i);
    }
}
