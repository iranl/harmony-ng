/* The remote's emitter: remote_ir_tx.h. The encoder is patykolak's (remote_ir.c of that fork). */
#define _GNU_SOURCE
#include "remote_ir_tx.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define HOLD_MAX_MS 60000 /* as KEY_REPEAT_MAX_MS and the Hub's held-key player */

unsigned remote_ir_pulse_bits(uint32_t period_ns, uint32_t *bit_ns) {
    if (bit_ns) *bit_ns = 0;
    if (period_ns == 0) return 0;
    uint32_t ir_freq = 1000000000u / period_ns;
    unsigned best_n = 0;
    uint32_t best_err = 0x7fffffffu;
    for (unsigned n = 2; n <= 72; n += 2) {
        uint32_t bp = (period_ns + n - 1) / n;
        if (bp == 0) continue;
        uint32_t r2 = 31250000u / bp;
        if (r2 == 0) continue;
        uint32_t div = (uint32_t)((149999999ull + r2) / (32ull * r2));
        if (div == 0 || div > 255) continue;
        uint32_t bitclk = REMOTE_IR_MCBSP_HZ / div;
        if (bitclk > REMOTE_IR_BITCLK_MAX) continue;
        uint32_t f = bitclk / n;
        uint32_t err = f > ir_freq ? f - ir_freq : ir_freq - f;
        if (err >= best_err) continue;
        best_err = err;
        best_n = n;
        if (err == 0) break;
    }
    if (best_n && bit_ns) *bit_ns = (period_ns + best_n - 1) / best_n;
    return best_n;
}

/* ---- the bit writer: most significant bit of each byte first ---- */

typedef struct {
    uint8_t *buf;
    size_t cap, bits;
    int failed;
} bitw_t;

static void put_bits(bitw_t *w, int one, unsigned count) {
    if (w->failed || count == 0) return;
    size_t need = (w->bits + count + 7) / 8;
    if (need > REMOTE_IR_MAX_BYTES) {
        w->failed = 1;
        return;
    }
    if (need > w->cap) {
        size_t cap = w->cap ? w->cap : 4096;
        while (cap < need) cap *= 2;
        uint8_t *nb = realloc(w->buf, cap);
        if (!nb) {
            w->failed = 1;
            return;
        }
        memset(nb + w->cap, 0, cap - w->cap);
        w->buf = nb;
        w->cap = cap;
    }
    if (one) {
        for (unsigned i = 0; i < count; i++) {
            size_t b = w->bits + i;
            w->buf[b >> 3] |= (uint8_t)(0x80u >> (b & 7));
        }
    }
    w->bits += count;
}

static void pad_byte(bitw_t *w) {
    if (w->bits & 7) put_bits(w, 0, 8 - (unsigned)(w->bits & 7));
}

typedef struct {
    uint32_t period_ns;
    unsigned on_bits, off_bits;
} carrier_t;

/* One sequence at loc; *us adds its length on air */
static int put_sequence(bitw_t *w, const carrier_t *c, const uint8_t *blob, size_t len, size_t loc, uint64_t *us) {
    if (loc + 2 > len) return -1;
    size_t count = ((size_t)blob[loc] << 8) | blob[loc + 1];
    if (loc + 2 + count * 2 > len) return -1;
    for (size_t i = 0; i < count; i++) {
        uint16_t word = (uint16_t)((blob[loc + 2 + i * 2] << 8) | blob[loc + 3 + i * 2]);
        uint64_t dur_ns = (uint64_t)(word & 0x7fff) * 1000u;
        int mark = (word & 0x8000) != 0;
        if (us) *us += word & 0x7fff;
        /* hal: a carrier period goes out while what is left reaches half a period */
        if (dur_ns < c->period_ns / 2) continue;
        for (uint64_t sent = 0; dur_ns - c->period_ns / 2 >= sent; sent += c->period_ns) {
            put_bits(w, mark, c->on_bits);
            put_bits(w, 0, c->off_bits);
        }
    }
    pad_byte(w);
    return w->failed ? -1 : 0;
}

static size_t seq_loc(const uint8_t *blob, size_t len, int at, size_t fallback, int need_words) {
    size_t loc = ((size_t)blob[at] << 8) | blob[at + 1];
    if (loc < 16 || loc + 2 > len) return fallback;
    if (need_words && !blob[loc] && !blob[loc + 1]) return fallback;
    return loc;
}

void remote_ir_bits_free(remote_ir_bits_t *b) {
    if (!b) return;
    free(b->head);
    free(b->rep);
    free(b->tail);
    memset(b, 0, sizeof(*b));
}

int remote_ir_bits_make(const uint8_t *blob, size_t blob_len, remote_ir_bits_t *out) {
    if (!blob || blob_len < 16 || !out) return -1;
    memset(out, 0, sizeof(*out));
    carrier_t c;
    c.period_ns = ((uint32_t)blob[1] << 24) | ((uint32_t)blob[2] << 16) | ((uint32_t)blob[3] << 8) | blob[4];
    if (c.period_ns == 0) c.period_ns = 1000000000u / 38000u;
    uint32_t bit_ns = 0;
    unsigned n = remote_ir_pulse_bits(c.period_ns, &bit_ns);
    if (!n || !bit_ns) return -1;
    unsigned duty = blob[5];
    if (duty < 1 || duty > 50) duty = 50;
    c.on_bits = (n * duty + 99) / 100;
    c.off_bits = n - c.on_bits;
    out->clock = 31250000u / bit_ns;

    size_t start = seq_loc(blob, blob_len, 10, 16, 0);
    size_t repeat = seq_loc(blob, blob_len, 12, 0, 1); /* 0: none of its own */
    size_t finish = seq_loc(blob, blob_len, 14, 0, 1);

    bitw_t h = { 0 }, r = { 0 }, t = { 0 };
    uint32_t pre_ns = (uint32_t)((blob[6] << 8) | blob[7]) * 1000u;
    for (uint32_t x = 0; x < pre_ns; x += c.period_ns) put_bits(&h, 0, n);
    pad_byte(&h);
    int rc = put_sequence(&h, &c, blob, blob_len, start, NULL);
    uint64_t rep_us = 0;
    if (rc == 0) rc = put_sequence(&r, &c, blob, blob_len, repeat ? repeat : start, &rep_us);
    if (rc == 0 && finish) rc = put_sequence(&t, &c, blob, blob_len, finish, NULL);
    put_bits(&t, 0, 32);
    pad_byte(&t);
    if (rc != 0 || h.failed || r.failed || t.failed) {
        free(h.buf);
        free(r.buf);
        free(t.buf);
        return -1;
    }
    out->head = h.buf;
    out->head_len = h.bits / 8;
    out->rep = r.buf;
    out->rep_len = r.bits / 8;
    out->tail = t.buf;
    out->tail_len = t.bits / 8;
    out->rep_us = (uint32_t)(rep_us ? rep_us : 1);
    return 0;
}

/* ---- the device ---- */

static int s_fd = -1;
static pthread_mutex_t s_dev_lock = PTHREAD_MUTEX_INITIALIZER;

static int dev_open_locked(void) {
    if (s_fd >= 0) return 0;
    s_fd = open(REMOTE_IR_DEVICE, O_WRONLY | O_CLOEXEC);
    if (s_fd < 0) {
        printf("[!] IR: cannot open %s: %s\n", REMOTE_IR_DEVICE, strerror(errno));
        return -1;
    }
    return 0;
}

int remote_ir_tx_available(void) {
    return access(REMOTE_IR_DEVICE, W_OK) == 0;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static int dev_write(const uint8_t *p, size_t n) {
    while (1) {
        ssize_t w = write(s_fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w != (ssize_t)n) {
            printf("[!] IR: write: %s\n", w < 0 ? strerror(errno) : "short write");
            return -1;
        }
        return 0;
    }
}

/* Start what was written; a transfer already running takes a buffer written meanwhile itself */
static int dev_start(void) {
    if (ioctl(s_fd, REMOTE_IR_START, 0) == 0 || errno == EBUSY) return 0;
    if (errno == ENODATA) return 0; /* everything written went out already */
    printf("[!] IR: cannot start: %s\n", strerror(errno));
    return -1;
}

/* A part written in one write(), up to REMOTE_IR_MAX_BYTES: the 6.18 driver joins only what is
 * queued before IR_START; more than one buffer per transfer is what #786 was about */
static int press_locked(const remote_ir_bits_t *b, int min_parts, volatile int *held) {
    if (ioctl(s_fd, REMOTE_IR_SET_FREQ, b->clock) < 0) {
        printf("[!] IR: cannot set the bit clock %u: %s\n", b->clock, strerror(errno));
        return -1;
    }
    /* the head and the press's repeat parts as one buffer: one transfer, no gaps */
    size_t first = b->head_len + (size_t)min_parts * b->rep_len;
    int whole = !held; /* a tap: the tail goes in the same buffer */
    if (whole) first += b->tail_len;
    if (first > REMOTE_IR_MAX_BYTES) return -1;
    uint8_t *buf = malloc(first ? first : 1);
    if (!buf) return -1;
    size_t o = 0;
    memcpy(buf, b->head, b->head_len);
    o += b->head_len;
    for (int i = 0; i < min_parts; i++) {
        memcpy(buf + o, b->rep, b->rep_len);
        o += b->rep_len;
    }
    if (whole) {
        memcpy(buf + o, b->tail, b->tail_len);
        o += b->tail_len;
    }
    int rc = dev_write(buf, o);
    free(buf);
    if (rc == 0) rc = dev_start();
    if (rc != 0 || whole) goto done;

    /* held: keep two repeat parts ahead of the air until the release */
    uint64_t t0 = now_ms();
    /* when what was written ends on air: the driver's start-up (about 35 ms), then the bits at
     * the bit clock (31250000 / clock ns each) */
    uint64_t bit_ns = b->clock ? 31250000u / b->clock : 1000;
    uint64_t ahead_until = t0 + 35 + (uint64_t)b->head_len * 8u * bit_ns / 1000000u +
                           (uint64_t)min_parts * b->rep_us / 1000u;
    uint64_t rep_ms = b->rep_us / 1000u ? b->rep_us / 1000u : 1;
    while (rc == 0 && *held && now_ms() - t0 < HOLD_MAX_MS) {
        uint64_t now = now_ms();
        if (ahead_until < now + 2 * rep_ms) {
            rc = dev_write(b->rep, b->rep_len);
            if (rc == 0) rc = dev_start();
            ahead_until = (ahead_until > now ? ahead_until : now) + rep_ms;
            continue;
        }
        usleep(5000);
    }
    if (rc == 0) rc = dev_write(b->tail, b->tail_len);
    if (rc == 0) rc = dev_start();
done:
    if (rc == 0 && ioctl(s_fd, REMOTE_IR_WAIT, 0) < 0 && errno != EINTR) {
        printf("[!] IR: did not complete: %s\n", strerror(errno));
        rc = -1;
    }
    return rc;
}

int remote_ir_tx_press(const remote_ir_bits_t *b, int min_parts, volatile int *held) {
    if (!b || !b->head || !b->rep || !b->tail) return -1;
    if (min_parts < 0) min_parts = 0;
    pthread_mutex_lock(&s_dev_lock);
    int rc = dev_open_locked();
    if (rc == 0) rc = press_locked(b, min_parts, held);
    if (rc != 0 && s_fd >= 0) {
        close(s_fd); /* opened again for the next code */
        s_fd = -1;
    }
    pthread_mutex_unlock(&s_dev_lock);
    return rc;
}
