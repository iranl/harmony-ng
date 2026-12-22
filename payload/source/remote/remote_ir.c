/* Infrared from the remote: remote_ir.h */
#define _GNU_SOURCE
#include "remote_ir.h"
#include "remote_ir_tx.h"
#include "remote_rf.h"
#include "remote_rf_ota.h"
#include "remote_state.h"
#include "mono_cond.h"
#include "../ir_encoder.h"
#include "../ir_tables.h"
#include "../ir_remote_config.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#define BLOB_QUIET_MS 5000 /* a transfer with no frame this long is dropped */

/* ---- what the Hub sent ---- */

static pthread_mutex_t s_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *s_cfg_blob;
static size_t s_cfg_len;
static ir_rcfg_t s_cfg;
static int s_cfg_ok;
static uint32_t s_cfg_crc;

static pthread_mutex_t s_codec_lock = PTHREAD_MUTEX_INITIALIZER; /* encodes and the table swap */
static ir_tables_t *s_tables;
static uint32_t s_tables_crc;
static size_t s_tables_len;

static int read_file(const char *path, uint8_t **out, size_t *len, size_t max) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > max) {
        fclose(f);
        return -1;
    }
    uint8_t *b = malloc((size_t)st.st_size);
    if (!b || fread(b, 1, (size_t)st.st_size, f) != (size_t)st.st_size) {
        free(b);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out = b;
    *len = (size_t)st.st_size;
    return 0;
}

static int write_file(const char *path, const uint8_t *data, size_t len) {
    mkdir(REMOTE_IR_DIR, 0755);
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, len, f) == len;
    ok = (fflush(f) == 0) && ok;
    if (ok) fsync(fileno(f));
    fclose(f);
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Takes buf */
static int tables_take(uint8_t *buf, size_t len) {
    ir_tables_t *t = calloc(1, sizeof(*t));
    if (!t || ir_tables_load(buf, len, t) != 0) {
        free(t);
        free(buf);
        return -1;
    }
    pthread_mutex_lock(&s_codec_lock);
    ir_encoder_set_tables(t);
    ir_tables_t *old = s_tables;
    s_tables = t;
    s_tables_crc = rf_crc32(buf, len);
    s_tables_len = len;
    pthread_mutex_unlock(&s_codec_lock);
    if (old) {
        ir_tables_free(old);
        free(old);
    }
    free(buf);
    return 0;
}

/* Takes buf */
static int config_take(uint8_t *buf, size_t len) {
    ir_rcfg_t c;
    if (ir_rcfg_parse(buf, len, &c) != 0) {
        free(buf);
        return -1;
    }
    pthread_mutex_lock(&s_cfg_lock);
    free(s_cfg_blob);
    s_cfg_blob = buf;
    s_cfg_len = len;
    s_cfg = c;
    s_cfg_ok = 1;
    s_cfg_crc = rf_crc32(buf, len);
    pthread_mutex_unlock(&s_cfg_lock);
    printf("[*] IR config v%u: %u code(s), %u binding(s)\n", (unsigned)c.version, (unsigned)c.code_count,
           (unsigned)c.bind_count);
    return 0;
}

/* ---- the codes ---- */

typedef struct {
    char keycode[IR_RCFG_CODE_MAX + 1];
    uint16_t dev;
    int pmr;
    uint8_t repeats, flags;
} code_t;

/* s_cfg_lock held; 0 when the config holds code i and counts now */
static int code_get_locked(unsigned i, code_t *out) {
    if (!s_cfg_ok || s_cfg.version != g_config_version || i >= s_cfg.code_count) return -1;
    const uint8_t *p = ir_rcfg_nth(&s_cfg, s_cfg.code_off, i, 1);
    out->dev = ir_rcfg_u16(p);
    out->pmr = p[2] == IR_RPMR_UNSET ? -1 : p[2];
    out->repeats = p[3];
    out->flags = p[4];
    size_t kl = ir_rcfg_u16(p + 5);
    memcpy(out->keycode, p + 7, kl);
    out->keycode[kl] = '\0';
    return 0;
}

/* An id the remote holds cut to max characters (rf_activity_t, rf_device_t) matches the whole */
static int id_match(const uint8_t *id, size_t len, const char *mine, size_t max) {
    size_t ml = strlen(mine);
    if (ml == len) return memcmp(id, mine, len) == 0;
    return ml == max && len > max && memcmp(id, mine, max) == 0;
}

/* The code a binding sends, -1 when none. s_cfg_lock held. */
static int binding_find_locked(uint8_t kind, uint8_t ctx_type, const char *ctx_id, size_t id_max, uint16_t key) {
    if (!s_cfg_ok || s_cfg.version != g_config_version || !ctx_id || !ctx_id[0]) return -1;
    int ctx = -1;
    size_t p = s_cfg.ctx_off;
    for (unsigned i = 0; i < s_cfg.ctx_count; i++) {
        const uint8_t *c = s_cfg.blob + p;
        if (c[0] == ctx_type && id_match(c + 2, c[1], ctx_id, id_max)) {
            ctx = (int)i;
            break;
        }
        p += 2 + c[1];
    }
    if (ctx < 0) return -1;
    const uint8_t *b = s_cfg.blob + s_cfg.bind_off;
    for (unsigned i = 0; i < s_cfg.bind_count; i++, b += 6) {
        if (b[0] == kind && b[1] == ctx && ir_rcfg_u16(b + 2) == key) return ir_rcfg_u16(b + 4);
    }
    return -1;
}

/* ---- toggle bits: per device and code, as the Hub keeps them ---- */

#define TOGGLE_MAX 32
static struct {
    uint16_t dev;
    char proto[48];
    uint8_t bit;
    uint8_t used;
} s_toggles[TOGGLE_MAX];
static pthread_mutex_t s_toggle_lock = PTHREAD_MUTEX_INITIALIZER;

/* The bit this press sends (forced: 0/1 from the Hub, -1 the remote's own), flipped for the
 * next one; -1 for a code without a toggle bit */
static int toggle_take(const code_t *c, int forced) {
    if (!ir_keycode_has_toggle(c->keycode)) return -1;
    char proto[48] = { 0 };
    const char *a = c->keycode + 2, *e = strchr(a, ':');
    size_t n = e ? (size_t)(e - a) : strlen(a);
    if (n >= sizeof(proto)) n = sizeof(proto) - 1;
    memcpy(proto, a, n);
    pthread_mutex_lock(&s_toggle_lock);
    int slot = -1;
    for (int i = 0; i < TOGGLE_MAX; i++) {
        if (s_toggles[i].used && s_toggles[i].dev == c->dev && strcmp(s_toggles[i].proto, proto) == 0) {
            slot = i;
            break;
        }
        if (slot < 0 && !s_toggles[i].used) slot = i;
    }
    int bit = 0;
    if (slot >= 0) {
        if (!s_toggles[slot].used) {
            s_toggles[slot].used = 1;
            s_toggles[slot].dev = c->dev;
            snprintf(s_toggles[slot].proto, sizeof(s_toggles[slot].proto), "%s", proto);
            s_toggles[slot].bit = 0;
        }
        bit = forced >= 0 ? (forced ? 1 : 0) : s_toggles[slot].bit;
        s_toggles[slot].bit = (uint8_t)!bit;
    }
    pthread_mutex_unlock(&s_toggle_lock);
    return bit;
}

/* ---- the worker: one press at a time ---- */

typedef struct {
    code_t code;
    int toggle;       /* -1: none */
    uint32_t key_id;  /* the key that holds it, 0: a tap */
    int slot;         /* its hold flag in s_hold */
} job_t;

static pthread_mutex_t s_job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_job_cv;
static job_t s_pending;
static int s_has_pending;
/* The hold flags of the running press and of the one waiting: a new press ends the held one
 * while the worker still sends it */
static volatile int s_hold[2];
static int s_run_slot;
static volatile uint32_t s_held_key; /* the key holding the running press */
static volatile int s_running;
static int s_worker_started;

static void run_job(const job_t *j) {
    uint8_t *blob = NULL;
    size_t blob_len = 0;
    pthread_mutex_lock(&s_codec_lock);
    int rc = j->toggle >= 0
             ? ir_encode_harmony_keycode_toggle(j->code.keycode, j->code.repeats ? j->code.repeats : 3, j->toggle,
                                                &blob, &blob_len)
             : ir_encode_harmony_keycode(j->code.keycode, j->code.repeats ? j->code.repeats : 3, &blob, &blob_len);
    int parts = rc == 0 && blob ? ir_press_repeat_parts(j->code.keycode, blob, blob_len, j->code.pmr) : 0;
    pthread_mutex_unlock(&s_codec_lock);
    if (rc != 0 || !blob) {
        printf("[-] IR: code not encoded (%.40s)\n", j->code.keycode);
        ir_free_encoded(blob);
        return;
    }
    remote_ir_bits_t bits;
    if (remote_ir_bits_make(blob, blob_len, &bits) != 0) {
        printf("[-] IR: no bitstream for the code (%.40s)\n", j->code.keycode);
        ir_free_encoded(blob);
        return;
    }
    ir_free_encoded(blob);
    /* a fire_once or per-hold command sends one press however long the key is held */
    int holds = j->key_id && !(j->code.flags & (IR_RCODE_FIRE_ONCE | IR_RCODE_PER_HOLD));
    rc = remote_ir_tx_press(&bits, parts, holds ? &s_hold[j->slot] : NULL);
    remote_ir_bits_free(&bits);
    if (rc != 0) printf("[-] IR: the emitter failed\n");
}

static void *worker(void *arg) {
    (void)arg;
    while (g_running) {
        pthread_mutex_lock(&s_job_lock);
        while (!s_has_pending && g_running) {
            struct timespec dl = mono_deadline(1000);
            pthread_cond_timedwait(&s_job_cv, &s_job_lock, &dl);
        }
        if (!s_has_pending) {
            pthread_mutex_unlock(&s_job_lock);
            continue;
        }
        job_t j = s_pending;
        s_has_pending = 0;
        s_running = 1;
        s_run_slot = j.slot;
        s_held_key = j.key_id;
        pthread_mutex_unlock(&s_job_lock);
        run_job(&j);
        pthread_mutex_lock(&s_job_lock);
        s_running = 0;
        s_held_key = 0;
        pthread_mutex_unlock(&s_job_lock);
    }
    return NULL;
}

/* Queues a press: a new one ends the press that is held now and takes the place of one waiting */
static void job_queue(const job_t *j) {
    pthread_mutex_lock(&s_job_lock);
    s_hold[s_run_slot] = 0;
    s_pending = *j;
    s_pending.slot = 1 - s_run_slot;
    s_hold[s_pending.slot] = j->key_id ? 1 : 0;
    s_has_pending = 1;
    pthread_cond_signal(&s_job_cv);
    pthread_mutex_unlock(&s_job_lock);
}

static void job_release(uint32_t key_id) {
    pthread_mutex_lock(&s_job_lock);
    if (s_has_pending && s_pending.key_id == key_id) s_hold[s_pending.slot] = 0;
    if (s_running && s_held_key == key_id) s_hold[s_run_slot] = 0;
    pthread_mutex_unlock(&s_job_lock);
}

void remote_ir_stop(void) {
    pthread_mutex_lock(&s_job_lock);
    s_hold[0] = s_hold[1] = 0;
    s_has_pending = 0;
    pthread_mutex_unlock(&s_job_lock);
}

/* ---- keys ---- */

static int ir_allowed(void) {
    return !g_is_ota_updating && remote_ir_tx_available();
}

/* A binding's press, release or hold; key_id names the key */
static uint8_t bound_action(int code_idx, uint32_t key_id, int value, int forced_toggle) {
    static int s_last_toggle = -1; /* the press's bit, for its hold and release frames */
    static uint32_t s_last_key;
    if (code_idx < 0) return 0;
    if (value == 0 || value == 2) {
        if (s_last_key != key_id) return 0;
        if (value == 0) job_release(key_id);
        else {
            /* per-hold: one more press per hold of the key */
            code_t c;
            pthread_mutex_lock(&s_cfg_lock);
            int ok = code_get_locked((unsigned)code_idx, &c) == 0;
            pthread_mutex_unlock(&s_cfg_lock);
            if (ok && (c.flags & IR_RCODE_PER_HOLD) && !s_running && !s_has_pending) {
                job_t j = { .code = c, .toggle = toggle_take(&c, -1), .key_id = 0 };
                job_queue(&j);
            }
        }
        return (uint8_t)(RF_FLAG_IR_SENT | (s_last_toggle == 1 ? RF_FLAG_IR_TOGGLE : 0));
    }
    if (!ir_allowed()) return 0;
    job_t j;
    memset(&j, 0, sizeof(j));
    pthread_mutex_lock(&s_cfg_lock);
    int ok = code_get_locked((unsigned)code_idx, &j.code) == 0;
    pthread_mutex_unlock(&s_cfg_lock);
    if (!ok) return 0;
    j.toggle = toggle_take(&j.code, forced_toggle);
    j.key_id = value == 1 ? key_id : 0;
    job_queue(&j);
    s_last_key = key_id;
    s_last_toggle = j.toggle;
    return (uint8_t)(RF_FLAG_IR_SENT | (j.toggle == 1 ? RF_FLAG_IR_TOGGLE : 0));
}

uint8_t remote_ir_key(uint16_t key_code, int value) {
    /* the device browser's keys are the device's: the Hub resolves those */
    if (g_current_view == VIEW_DEVICE_BROWSER) return 0;
    const char *act = g_active_activity_id[0] ? g_active_activity_id : "-1";
    pthread_mutex_lock(&s_cfg_lock);
    int code = binding_find_locked(IR_RBIND_KEY, IR_RCTX_ACTIVITY, act, 12, key_code);
    pthread_mutex_unlock(&s_cfg_lock);
    return bound_action(code, 0x10000u | key_code, value, -1);
}

uint8_t remote_ir_screen_button(const char *act_id, uint8_t idx, bool favorite, int value) {
    pthread_mutex_lock(&s_cfg_lock);
    int code = binding_find_locked(favorite ? IR_RBIND_FAVORITE : IR_RBIND_SCREEN, IR_RCTX_ACTIVITY, act_id, 12, idx);
    pthread_mutex_unlock(&s_cfg_lock);
    return bound_action(code, (favorite ? 0x20000u : 0x30000u) | idx, value, -1);
}

uint8_t remote_ir_device_cmd(const char *dev_id, uint8_t idx, int value) {
    pthread_mutex_lock(&s_cfg_lock);
    int code = binding_find_locked(IR_RBIND_DEVCMD, IR_RCTX_DEVICE, dev_id, 7, idx);
    pthread_mutex_unlock(&s_cfg_lock);
    return bound_action(code, 0x40000u | idx, value, -1);
}

int remote_ir_play_code(const char *keycode) {
    if (!keycode || !keycode[0] || strlen(keycode) > IR_RCFG_CODE_MAX || !ir_allowed()) return -1;
    job_t j;
    memset(&j, 0, sizeof(j));
    snprintf(j.code.keycode, sizeof(j.code.keycode), "%s", keycode);
    j.code.pmr = -1;
    j.code.repeats = 3;
    j.code.dev = 0xFFFF;
    j.toggle = -1;
    job_queue(&j);
    return 0;
}

volatile bool g_ir_learning;

bool remote_ir_busy(void) {
    return s_running || s_has_pending || g_ir_learning;
}

/* ---- frames from the Hub ---- */

static struct {
    uint8_t kind, format, cfg_ver;
    uint8_t *buf;
    uint32_t size, have, crc;
    uint64_t last_ms;
} s_rx;
static int s_rx_pm; /* the radio was put in RF_PM_TRANSFER for a transfer */

static void ack(const rf_frame_t *f, uint8_t status, uint32_t have) {
    if (!(f->flags & RF_FLAG_ACK_REQ)) return;
    rf_frame_t a;
    rf_build_ack(&a, g_remote_slot, f->seq, status);
    a.payload[2] = (uint8_t)have;
    a.payload[3] = (uint8_t)(have >> 8);
    a.payload[4] = (uint8_t)(have >> 16);
    a.payload[5] = (uint8_t)(have >> 24);
    rf_send_frame(&a);
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void rx_drop(void) {
    free(s_rx.buf);
    memset(&s_rx, 0, sizeof(s_rx));
    if (s_rx_pm) {
        s_rx_pm = 0;
        if (!g_is_ota_updating) remote_rf_set_power_mode(RF_PM_ACTIVE);
    }
}

static void blob_start(const rf_frame_t *f) {
    const uint8_t *p = f->payload;
    uint8_t kind = p[0], format = p[1];
    uint32_t size = get32(p + 2), crc = get32(p + 6);
    if (g_is_ota_updating) {
        ack(f, RF_BLOB_ST_BUSY, 0);
        return;
    }
    int ok = (kind == RF_BLOB_IR_PROTOCOLS && format == IR_TABLES_FORMAT && size <= IR_TABLES_MAX_BYTES) ||
             (kind == RF_BLOB_IR_CONFIG && format == IR_RCFG_FORMAT && size <= RF_BLOB_MAX_BYTES);
    if (!ok || size == 0 || !remote_ir_tx_available()) {
        ack(f, RF_BLOB_ST_REFUSED, 0);
        return;
    }
    /* the same blob as the one held: nothing to send */
    int have = 0;
    if (kind == RF_BLOB_IR_PROTOCOLS) {
        pthread_mutex_lock(&s_codec_lock);
        have = s_tables && s_tables_len == size && s_tables_crc == crc;
        pthread_mutex_unlock(&s_codec_lock);
    } else {
        pthread_mutex_lock(&s_cfg_lock);
        have = s_cfg_ok && s_cfg_len == size && s_cfg_crc == crc;
        pthread_mutex_unlock(&s_cfg_lock);
    }
    if (have) {
        ack(f, RF_BLOB_ST_HAVE, size);
        return;
    }
    /* a START again for the transfer that runs (its ACK was lost): go on from what is held */
    if (s_rx.buf && s_rx.kind == kind && s_rx.size == size && s_rx.crc == crc) {
        s_rx.last_ms = get_monotonic_ms();
        ack(f, RF_BLOB_ST_OK, 0);
        s_rx.have = 0;
        return;
    }
    rx_drop();
    s_rx.buf = malloc(size);
    if (!s_rx.buf) {
        ack(f, RF_BLOB_ST_REFUSED, 0);
        return;
    }
    s_rx.kind = kind;
    s_rx.format = format;
    s_rx.cfg_ver = p[10];
    s_rx.size = size;
    s_rx.crc = crc;
    s_rx.last_ms = get_monotonic_ms();
    if (!s_rx_pm) {
        s_rx_pm = 1;
        remote_rf_set_power_mode(RF_PM_TRANSFER);
    }
    printf("[*] IR blob %u from the Hub: %u bytes\n", (unsigned)kind, size);
    ack(f, RF_BLOB_ST_OK, 0);
}

static void blob_chunk(const rf_frame_t *f) {
    const uint8_t *p = f->payload;
    uint32_t off = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16);
    uint32_t n = p[4];
    if (!s_rx.buf || p[0] != s_rx.kind) {
        ack(f, RF_BLOB_ST_BAD, 0);
        return;
    }
    s_rx.last_ms = get_monotonic_ms();
    if (off == s_rx.have && n >= 1 && n <= RF_BLOB_CHUNK_BYTES && off + n <= s_rx.size) {
        memcpy(s_rx.buf + off, p + 5, n);
        s_rx.have += n;
    }
    ack(f, RF_BLOB_ST_OK, s_rx.have);
}

static void blob_end(const rf_frame_t *f) {
    if (!s_rx.buf || f->payload[0] != s_rx.kind) {
        /* the END again after its ACK was lost: the blob is held already */
        int held = 0;
        if (f->payload[0] == RF_BLOB_IR_CONFIG) {
            pthread_mutex_lock(&s_cfg_lock);
            held = s_cfg_ok && s_cfg_crc == get32(f->payload + 1);
            pthread_mutex_unlock(&s_cfg_lock);
        } else if (f->payload[0] == RF_BLOB_IR_PROTOCOLS) {
            pthread_mutex_lock(&s_codec_lock);
            held = s_tables && s_tables_crc == get32(f->payload + 1);
            pthread_mutex_unlock(&s_codec_lock);
        }
        ack(f, held ? RF_BLOB_ST_OK : RF_BLOB_ST_BAD, 0);
        return;
    }
    int ok = s_rx.have == s_rx.size && get32(f->payload + 1) == s_rx.crc && rf_crc32(s_rx.buf, s_rx.size) == s_rx.crc;
    if (ok) {
        const char *path = s_rx.kind == RF_BLOB_IR_PROTOCOLS ? REMOTE_IR_PROTO_FILE : REMOTE_IR_CFG_FILE;
        uint8_t *buf = s_rx.buf;
        size_t len = s_rx.size;
        int kept = write_file(path, buf, len) == 0;
        s_rx.buf = NULL;
        ok = (s_rx.kind == RF_BLOB_IR_PROTOCOLS ? tables_take(buf, len) : config_take(buf, len)) == 0;
        if (!ok) unlink(path);
        else if (!kept) printf("[!] IR blob %u not saved in %s: kept until the next restart\n", (unsigned)s_rx.kind, REMOTE_IR_DIR);
    }
    ack(f, ok ? RF_BLOB_ST_OK : RF_BLOB_ST_BAD, s_rx.have);
    printf("[%c] IR blob %u: %s\n", ok ? '+' : '-', (unsigned)s_rx.kind, ok ? "kept" : "size or CRC wrong");
    rx_drop();
}

static void ir_play(const rf_frame_t *f) {
    const uint8_t *p = f->payload;
    uint8_t ver = p[0], action = p[3], tog = p[4];
    unsigned idx = (unsigned)(p[1] | (p[2] << 8));
    if (g_is_ota_updating) {
        ack(f, RF_IR_ST_BUSY, 0);
        return;
    }
    uint32_t key_id = 0x50000u | idx;
    if (action == RF_IR_ACT_RELEASE) {
        job_release(key_id);
        ack(f, RF_IR_ST_PLAYING, 0);
        return;
    }
    code_t c;
    pthread_mutex_lock(&s_cfg_lock);
    int ok = s_cfg_ok && s_cfg.version == ver && code_get_locked(idx, &c) == 0;
    pthread_mutex_unlock(&s_cfg_lock);
    if (!ok) {
        ack(f, RF_IR_ST_UNKNOWN, 0);
        return;
    }
    if (!ir_allowed()) {
        ack(f, RF_IR_ST_FAILED, 0);
        return;
    }
    /* a frame sent again (its ACK was lost) is not a second press */
    static uint8_t s_last_seq = 0xFF;
    static uint64_t s_last_ms;
    uint64_t now = get_monotonic_ms();
    if (f->seq == s_last_seq && now - s_last_ms < 1500) {
        ack(f, RF_IR_ST_PLAYING, 0);
        return;
    }
    s_last_seq = f->seq;
    s_last_ms = now;
    job_t j;
    memset(&j, 0, sizeof(j));
    j.code = c;
    j.toggle = toggle_take(&c, tog == 0xFF ? -1 : tog);
    j.key_id = action == RF_IR_ACT_PRESS ? key_id : 0;
    ack(f, RF_IR_ST_PLAYING, 0); /* before the send: the Hub waits for it */
    job_queue(&j);
}

bool remote_ir_handle_frame(const rf_frame_t *f) {
    switch (f->msg_type) {
        case RF_MSG_BLOB_START: blob_start(f); return true;
        case RF_MSG_BLOB_CHUNK: blob_chunk(f); return true;
        case RF_MSG_BLOB_END: blob_end(f); return true;
        case RF_MSG_IR_PLAY: ir_play(f); return true;
        default: return false;
    }
}

/* ---- a learned code to the Hub ---- */

static pthread_mutex_t s_ack_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_ack_cv;
static uint8_t s_ack_seq;
static int s_ack_waiting, s_ack_got;
static uint8_t s_ack_status;
static uint32_t s_ack_have;

void remote_ir_note_ack(const rf_frame_t *f) {
    pthread_mutex_lock(&s_ack_lock);
    if (s_ack_waiting && f->payload[0] == s_ack_seq) {
        s_ack_got = 1;
        s_ack_status = f->payload[1];
        s_ack_have = get32(f->payload + 2);
        pthread_cond_signal(&s_ack_cv);
    }
    pthread_mutex_unlock(&s_ack_lock);
}

/* Sends f and waits for the Hub's ACK: 0 with its status in *status */
static int send_acked(rf_frame_t *f, int timeout_ms, int tries, uint8_t *status, uint32_t *have) {
    for (int t = 0; t < tries && g_running; t++) {
        pthread_mutex_lock(&s_ack_lock);
        s_ack_seq = f->seq;
        s_ack_got = 0;
        s_ack_waiting = 1;
        pthread_mutex_unlock(&s_ack_lock);
        rf_send_frame(f);
        pthread_mutex_lock(&s_ack_lock);
        struct timespec dl = mono_deadline(timeout_ms);
        while (!s_ack_got) {
            if (pthread_cond_timedwait(&s_ack_cv, &s_ack_lock, &dl) == ETIMEDOUT) break;
        }
        int got = s_ack_got;
        s_ack_waiting = 0;
        if (got) {
            if (status) *status = s_ack_status;
            if (have) *have = s_ack_have;
        }
        pthread_mutex_unlock(&s_ack_lock);
        if (got) return 0;
    }
    return -1;
}

int remote_ir_send_learned(const char *code) {
    if (!code || g_rf_fd < 0) return -1;
    size_t len = strlen(code);
    if (len == 0 || len > 16384) return -1;
    uint32_t crc = rf_crc32((const uint8_t *)code, len);
    uint8_t p[25] = { 0 };
    p[0] = RF_BLOB_IR_LEARNED;
    p[1] = 1;
    p[2] = (uint8_t)len;
    p[3] = (uint8_t)(len >> 8);
    p[6] = (uint8_t)crc;
    p[7] = (uint8_t)(crc >> 8);
    p[8] = (uint8_t)(crc >> 16);
    p[9] = (uint8_t)(crc >> 24);
    rf_frame_t f;
    uint8_t st = 0xFF;
    uint32_t have = 0;
    rf_build_frame(&f, g_remote_slot, RF_MSG_BLOB_START, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 11);
    if (send_acked(&f, 500, 4, &st, NULL) != 0 || st != RF_BLOB_ST_OK) return -1;
    size_t off = 0;
    unsigned n = 0;
    while (off < len) {
        size_t k = len - off < RF_BLOB_CHUNK_BYTES ? len - off : RF_BLOB_CHUNK_BYTES;
        memset(p, 0, sizeof(p));
        p[0] = RF_BLOB_IR_LEARNED;
        p[1] = (uint8_t)off;
        p[2] = (uint8_t)(off >> 8);
        p[3] = (uint8_t)(off >> 16);
        p[4] = (uint8_t)k;
        memcpy(p + 5, code + off, k);
        int want = off + k >= len || (++n % RF_BLOB_ACK_EVERY) == 0;
        rf_build_frame(&f, g_remote_slot, RF_MSG_BLOB_CHUNK, ++g_tx_seq, want ? RF_FLAG_ACK_REQ : 0, p, 5 + k);
        if (!want) {
            rf_send_frame(&f);
            off += k;
            usleep(5000);
            continue;
        }
        if (send_acked(&f, 500, 4, &st, &have) != 0 || st != RF_BLOB_ST_OK) return -1;
        off = have <= len ? have : off + k;
    }
    memset(p, 0, sizeof(p));
    p[0] = RF_BLOB_IR_LEARNED;
    p[1] = (uint8_t)crc;
    p[2] = (uint8_t)(crc >> 8);
    p[3] = (uint8_t)(crc >> 16);
    p[4] = (uint8_t)(crc >> 24);
    rf_build_frame(&f, g_remote_slot, RF_MSG_BLOB_END, ++g_tx_seq, RF_FLAG_ACK_REQ, p, 5);
    if (send_acked(&f, 1500, 3, &st, NULL) != 0 || st != RF_BLOB_ST_OK) return -1;
    printf("[+] Learned code (%zu bytes) sent to the Hub\n", len);
    return 0;
}

/* ---- set up, capabilities, the main loop ---- */

uint32_t remote_ir_caps(void) {
    uint32_t caps = 0;
    struct utsname un;
    /* Linux 6.18 only: the IR config needs a Harmony-NG kernel's driver (#786) */
    if (uname(&un) != 0 || strncmp(un.release, "2.", 2) == 0) return 0;
    if (remote_ir_tx_available()) caps |= RF_CAP_IR_TX;
    if (remote_ir_rx_available()) caps |= RF_CAP_IR_RX;
    return caps;
}

void remote_ir_init(void) {
    mono_cond_init(&s_job_cv);
    mono_cond_init(&s_ack_cv);
    uint8_t *b = NULL;
    size_t len = 0;
    if (read_file(REMOTE_IR_PROTO_FILE, &b, &len, IR_TABLES_MAX_BYTES) == 0 && tables_take(b, len) != 0)
        printf("[!] IR: %s is not a valid protocol table\n", REMOTE_IR_PROTO_FILE);
    b = NULL;
    if (read_file(REMOTE_IR_CFG_FILE, &b, &len, RF_BLOB_MAX_BYTES) == 0 && config_take(b, len) != 0)
        printf("[!] IR: %s is not a valid IR config\n", REMOTE_IR_CFG_FILE);
    if (!s_worker_started) {
        pthread_t t;
        if (pthread_create(&t, NULL, worker, NULL) == 0) {
            pthread_detach(t);
            s_worker_started = 1;
        }
    }
}

void remote_ir_tick(uint64_t now_ms) {
    if (s_rx.buf && now_ms - s_rx.last_ms > BLOB_QUIET_MS) {
        printf("[-] IR blob %u: the Hub went quiet at byte %u of %u\n", (unsigned)s_rx.kind, s_rx.have, s_rx.size);
        rx_drop();
    }
    /* while an activity switches, the Hub's IR_PLAY frames for its steps come at once only in
     * RF_PM_TRANSFER (in RF_PM_ACTIVE a frame waits for the remote's next own) */
    static int s_switch_pm;
    int want = g_is_switching_activity && s_cfg_ok && !g_is_ota_updating;
    if (want && !s_switch_pm) {
        s_switch_pm = 1;
        remote_rf_set_power_mode(RF_PM_TRANSFER);
    } else if (!want && s_switch_pm) {
        s_switch_pm = 0;
        if (!s_rx_pm && !g_is_ota_updating) remote_rf_set_power_mode(RF_PM_ACTIVE);
    }
    if (g_is_ota_updating && remote_ir_busy()) remote_ir_stop();
}
