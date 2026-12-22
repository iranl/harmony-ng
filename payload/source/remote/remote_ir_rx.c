/* The remote's IR receiver (learning): remote_ir_rx.h.
 *
 * The receiver's output is wired to McASP0's AXR2 and captured as audio (the stock "Juniper"
 * card; build/kernel6_remote/da850-logitech-juniper.dts): DSP_A, 2 slots of 16 bits, so the
 * capture is one continuous bitstream, one bit per bit clock, carrier included, as the Hub's
 * /dev/i2s receiver gives it. It is read with raw ALSA ioctls (no alsa-lib on the remote) and
 * decoded with the Hub's decoder (ir_rx_decode.h).
 *
 * Not verified on hardware yet (plan-remote-ir.md, phase 0): the rate, the byte order and the
 * polarity. REMOTE_IR_RX_FORMAT_FILE overrides them without a new build:
 *   "<rate Hz> <swap16 0|1> <invert 0|1>"   e.g. "22050 1 1"
 */
#define _GNU_SOURCE
#include "remote_ir_rx.h"
#include "remote_ir.h"
#include "../ir_encoder.h"
#include "../ir_rx_decode.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sound/asound.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define RX_DEFAULT_RATE   22050u  /* a rate the S/PDIF receiver codec takes: 32 bits a frame, 1.42 us a bit */
#define RX_PRESS_MAX_MS   1500u   /* the longest press kept */
#define RX_QUIET_END_MS   250u    /* no light this long after the last ends the press */
#define RX_MIN_LIGHT_BITS 64u     /* fewer lit samples in 20 ms than this is noise */
#define RX_NO_DATA_MS     1000u   /* no samples at all this long: the receiver is not clocked */

typedef struct {
    unsigned rate;
    ir_rx_format_t fmt;
} rx_cfg_t;

static void rx_cfg_read(rx_cfg_t *c) {
    c->rate = RX_DEFAULT_RATE;
    c->fmt.swap16 = 1; /* S16_LE in memory: the earlier byte of a sample is its low one */
    c->fmt.invert = 1; /* IR receivers pull their output low on light */
    FILE *f = fopen(REMOTE_IR_RX_FORMAT_FILE, "r");
    if (f) {
        unsigned r = 0, s = 1, i = 1;
        if (fscanf(f, "%u %u %u", &r, &s, &i) >= 1 && r >= 8000 && r <= 192000) {
            c->rate = r;
            c->fmt.swap16 = (uint8_t)(s != 0);
            c->fmt.invert = (uint8_t)(i != 0);
        }
        fclose(f);
    }
}

bool remote_ir_rx_available(void) {
    struct utsname un;
    if (uname(&un) != 0 || strncmp(un.release, "2.", 2) == 0) return false; /* stock kernel: not known */
    /* not verified yet: only where the format file was put by hand (remote_ir_rx.h) */
    return access(REMOTE_IR_RX_DEVICE, R_OK) == 0 && access(REMOTE_IR_RX_FORMAT_FILE, R_OK) == 0;
}

/* ---- raw ALSA ---- */

static struct snd_mask *hw_mask(struct snd_pcm_hw_params *p, int n) {
    return &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];
}

static struct snd_interval *hw_interval(struct snd_pcm_hw_params *p, int n) {
    return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
}

static void hw_any(struct snd_pcm_hw_params *p) {
    memset(p, 0, sizeof(*p));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++)
        memset(hw_mask(p, n)->bits, 0xff, sizeof(hw_mask(p, n)->bits));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) {
        hw_interval(p, n)->min = 0;
        hw_interval(p, n)->max = ~0u;
    }
    p->rmask = ~0u;
    p->info = ~0u;
}

static void hw_set_mask(struct snd_pcm_hw_params *p, int n, unsigned bit) {
    struct snd_mask *m = hw_mask(p, n);
    memset(m->bits, 0, sizeof(m->bits));
    m->bits[bit >> 5] = 1u << (bit & 31);
}

static void hw_set_int(struct snd_pcm_hw_params *p, int n, unsigned v) {
    struct snd_interval *i = hw_interval(p, n);
    i->min = i->max = v;
    i->openmin = i->openmax = 0;
    i->integer = 1;
}

static void hw_set_range(struct snd_pcm_hw_params *p, int n, unsigned lo, unsigned hi) {
    struct snd_interval *i = hw_interval(p, n);
    i->min = lo;
    i->max = hi;
}

/* Opens and starts the capture; *rate gets the rate it runs at. The fd, or -1. */
static int pcm_open(unsigned want_rate, unsigned *rate) {
    int fd = open(REMOTE_IR_RX_DEVICE, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        printf("[!] IR learn: cannot open %s: %s\n", REMOTE_IR_RX_DEVICE, strerror(errno));
        return -1;
    }
    struct snd_pcm_hw_params hw;
    hw_any(&hw);
    hw_set_mask(&hw, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    hw_set_mask(&hw, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    hw_set_mask(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    hw_set_int(&hw, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
    hw_set_int(&hw, SNDRV_PCM_HW_PARAM_RATE, want_rate);
    /* about 20 ms periods, up to a second of buffer: a press is read while it comes */
    hw_set_range(&hw, SNDRV_PCM_HW_PARAM_PERIOD_TIME, 10000, 30000);
    hw_set_range(&hw, SNDRV_PCM_HW_PARAM_BUFFER_TIME, 200000, 1000000);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0) {
        printf("[!] IR learn: capture parameters refused (rate %u): %s\n", want_rate, strerror(errno));
        close(fd);
        return -1;
    }
    *rate = hw_interval(&hw, SNDRV_PCM_HW_PARAM_RATE)->min;
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0 || (ioctl(fd, SNDRV_PCM_IOCTL_START) < 0 && errno != EBADFD)) {
        printf("[!] IR learn: capture does not start: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

/* Reads up to frames frames (4 bytes each); the count read, 0 after an overrun (restarted), -1 */
static long pcm_read(int fd, uint8_t *buf, unsigned long frames) {
    struct snd_xferi x = { .result = 0, .buf = buf, .frames = frames };
    if (ioctl(fd, SNDRV_PCM_IOCTL_READI_FRAMES, &x) == 0) return (long)x.result;
    if (errno == EPIPE || errno == ESTRPIPE) {
        ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
        ioctl(fd, SNDRV_PCM_IOCTL_START);
        return 0;
    }
    if (errno == EINTR || errno == EAGAIN) return 0;
    printf("[!] IR learn: read: %s\n", strerror(errno));
    return -1;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static size_t count_light(const ir_rx_format_t *fmt, const uint8_t *b, size_t bytes) {
    size_t n = 0;
    for (size_t i = 0; i < bytes; i++) {
        uint8_t v = b[i];
        if (fmt->invert) v = (uint8_t)~v;
        n += (size_t)__builtin_popcount(v);
    }
    return n;
}

int remote_ir_rx_capture(char *out, size_t outlen, int timeout_ms, volatile int *cancel, uint32_t *carrier_hz) {
    if (!out || outlen < 64) return REMOTE_IR_RX_ERR;
    out[0] = '\0';
    if (carrier_hz) *carrier_hz = 0;
    rx_cfg_t cfg;
    rx_cfg_read(&cfg);
    unsigned rate = 0;
    int fd = pcm_open(cfg.rate, &rate);
    if (fd < 0) return REMOTE_IR_RX_ERR;
    if (!rate) rate = cfg.rate;
    cfg.fmt.sample_ns = (uint32_t)(1000000000ull / ((uint64_t)rate * 32u));

    const size_t bytes_per_ms = (size_t)rate * 4u / 1000u + 1u;
    const size_t cap = bytes_per_ms * (RX_PRESS_MAX_MS + RX_QUIET_END_MS + 50);
    const unsigned long chunk_frames = rate / 50u ? rate / 50u : 64u; /* 20 ms */
    uint8_t *rec = malloc(cap);
    uint8_t *chunk = malloc(chunk_frames * 4u);
    if (!rec || !chunk) {
        free(rec);
        free(chunk);
        close(fd);
        return REMOTE_IR_RX_ERR;
    }
    size_t len = 0;
    int started = 0, any_data = 0, rc = REMOTE_IR_RX_TIMEOUT;
    uint64_t t0 = mono_ms(), started_ms = 0, last_light_ms = 0;
    while (1) {
        if (cancel && *cancel) {
            rc = REMOTE_IR_RX_CANCELLED;
            break;
        }
        uint64_t now = mono_ms();
        if (!started && (int64_t)(now - t0) >= timeout_ms) break;
        if (!any_data && now - t0 >= RX_NO_DATA_MS) {
            printf("[!] IR learn: no samples from %s in %u ms (no bit clock?)\n", REMOTE_IR_RX_DEVICE, RX_NO_DATA_MS);
            rc = REMOTE_IR_RX_NO_DATA;
            break;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        if (poll(&pfd, 1, 100) <= 0) continue;
        long got = pcm_read(fd, chunk, chunk_frames);
        if (got < 0) {
            rc = REMOTE_IR_RX_ERR;
            break;
        }
        size_t nb = (size_t)got * 4u;
        if (!nb) continue;
        any_data = 1;
        size_t light = count_light(&cfg.fmt, chunk, nb);
        now = mono_ms();
        if (!started) {
            if (light < RX_MIN_LIGHT_BITS) continue;
            started = 1;
            started_ms = now;
        }
        if (light >= RX_MIN_LIGHT_BITS / 4) last_light_ms = now;
        size_t room = cap - len;
        if (nb > room) nb = room;
        memcpy(rec + len, chunk, nb);
        len += nb;
        if (now - last_light_ms >= RX_QUIET_END_MS || now - started_ms >= RX_PRESS_MAX_MS || len >= cap) {
            rc = 0;
            break;
        }
    }
    close(fd);
    free(chunk);
    if (rc == 0) {
        uint32_t hz = 0;
        int d = ir_rx_decode_bits(&cfg.fmt, rec, len, out, outlen, &hz, 1);
        if (d == 0) {
            if (carrier_hz) *carrier_hz = hz;
            printf("[+] IR learn: %zu bytes at %u Hz decoded, carrier %u Hz, %zu characters\n", len, rate, hz, strlen(out));
        } else {
            printf("[-] IR learn: %zu bytes not decoded (%d): %s\n", len, d, out);
            rc = (d == -5 || d == -6) ? REMOTE_IR_RX_WEAK : REMOTE_IR_RX_ERR;
            out[0] = '\0';
        }
    }
    free(rec);
    return rc;
}

/* ---- comparing two presses ---- */

/* The marks and spaces of the first frame (up to the first space of a frame gap, not counted) */
static int first_frame(const char *code, uint32_t *carrier, int32_t *t, size_t max) {
    int n = ir_parse_harmony_raw(code, carrier, t, max);
    if (n <= 0) return n;
    for (int i = 1; i < n; i++) {
        if (t[i] < 0 && (uint32_t)(-t[i]) >= IR_RX_FRAME_GAP_US) return i;
    }
    return n;
}

int remote_ir_rx_same(const char *a, const char *b) {
    static int32_t ta[IR_RX_LEARN_MAX_TIMINGS], tb[IR_RX_LEARN_MAX_TIMINGS];
    uint32_t ca = 0, cb = 0;
    int na = first_frame(a, &ca, ta, IR_RX_LEARN_MAX_TIMINGS);
    int nb = first_frame(b, &cb, tb, IR_RX_LEARN_MAX_TIMINGS);
    if (na < 4 || na != nb) return 0;
    if (ca && cb) {
        uint32_t d = ca > cb ? ca - cb : cb - ca;
        if (d * 10u > (ca > cb ? ca : cb)) return 0; /* carriers 10 % apart */
    }
    for (int i = 0; i < na; i++) {
        if ((ta[i] < 0) != (tb[i] < 0)) return 0;
        int32_t x = ta[i] < 0 ? -ta[i] : ta[i], y = tb[i] < 0 ? -tb[i] : tb[i];
        int32_t d = x > y ? x - y : y - x;
        int32_t big = x > y ? x : y;
        if (d > 200 && d * 4 > big) return 0; /* 200 us and 25 % apart */
    }
    return 1;
}
