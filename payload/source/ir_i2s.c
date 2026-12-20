#include "ir_i2s.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include "mono_cond.h"
#include <poll.h>
#include <time.h>

#define I2S_DEVICE "/dev/i2s"
#define I2S_LOCK_FILE "/tmp/harmony_i2s.lock"

static int i2s_lock_acquire(void) {
    int lfd = open(I2S_LOCK_FILE, O_RDWR | O_CREAT, 0666);
    if (lfd < 0) return -1;
    fcntl(lfd, F_SETFD, FD_CLOEXEC); /* close-on-exec: helpers started with system() must not hold it */
    for (int i = 0; i < 50; i++) {
        if (flock(lfd, LOCK_EX | LOCK_NB) == 0) {
            return lfd;
        }
        usleep(100000);
    }
    close(lfd);
    return -1;
}

static void i2s_lock_release(int lfd) {
    if (lfd >= 0) {
        flock(lfd, LOCK_UN);
        close(lfd);
    }
}


/* ath_i2s ioctl commands: _IOW('N', nr, int) = 0x80044e00 | nr */
#define I2S_VOLUME 0x80044e20
#define I2S_FREQ   0x80044e21
#define I2S_DSIZE  0x80044e22
#define I2S_MODE   0x80044e23
#define I2S_START  0x80044e30
#define I2S_DRAIN  0x80044e31

/* Nominal ~666kHz sample clock (1.5us/sample before ~16x reference clock quirk) */
#define I2S_FREQ_CAP 0x00258000

static int s_i2s_tx_fd = -1;

/* ---- Hub Pro 2400: the IR port controller (issue #827) ------------------------------------
 * On a Pro the I2S signal reaches its 7 outputs (built-in emitters, jacks 1 to 6) only through
 * an STM32 on the internal USB hub, "Harmony Moosehead Port" (046d:c12e), which powers up with
 * every output off. The stock hal switched them before each send over the 4th CDC-ACM function
 * (/dev/ttyACM3); here over usbfs (no cdc_acm in the kernel): interfaces 6 + 7, bulk OUT 0x05,
 * IN 0x85. One command per output, 80 <pin> 01 <state>, state 00 on and 01 off; the STM32
 * answers each with a byte. Output bit i of the mask is pin s_mh_pins[i]. A standard Hub has no
 * such device: nothing is done. */
#include <dirent.h>
#include <linux/usbdevice_fs.h>

#define MH_VENDOR  "046d"
#define MH_PRODUCT "c12e"
#define MH_IF_COMM 6
#define MH_IF_DATA 7
#define MH_EP_OUT  0x05
#define MH_EP_IN   0x85
#define MH_OUTPUTS 7
#define MH_ALL     0x7f

static const uint8_t s_mh_pins[MH_OUTPUTS] = { 0x01, 0x03, 0x10, 0x11, 0x1f, 0x2d, 0x2e };
static int s_mh_fd = -1;
static int s_mh_state = -1;        /* the outputs last set, -1 unknown */
static time_t s_mh_next_scan;      /* no device: when to look again */
static int s_mh_required;          /* a Hub Pro 2400: no IR without the controller */
static time_t s_mh_missing_logged; /* a Pro's missing controller, last logged */

void ir_i2s_set_port_controller(int required) { s_mh_required = required ? 1 : 0; }

static int mh_read_attr(const char *dir, const char *name, char *buf, size_t len) {
    char path[300];
    snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/%s", dir, name);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int ok = fgets(buf, (int)len, f) != NULL;
    fclose(f);
    if (!ok) return -1;
    buf[strcspn(buf, "\r\n")] = '\0';
    return 0;
}

static void mh_close(void) {
    if (s_mh_fd >= 0) close(s_mh_fd);
    s_mh_fd = -1;
    s_mh_state = -1;
}

static int mh_bulk(unsigned int ep, void *data, unsigned int len, unsigned int timeout_ms) {
    struct usbdevfs_bulktransfer bt = { .ep = ep, .len = len, .timeout = timeout_ms, .data = data };
    return ioctl(s_mh_fd, USBDEVFS_BULK, &bt);
}

/* Finds and opens the controller: 0, or -1 when there is none (scanned again after 10 s) */
static int mh_open(void) {
    if (s_mh_fd >= 0) return 0;
    time_t now = time(NULL);
    if (now < s_mh_next_scan) return -1;
    s_mh_next_scan = now + 10;
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d) return -1;
    struct dirent *e;
    char path[64] = "";
    while ((e = readdir(d)) != NULL) {
        char v[16], p[16], bus[16], dev[16];
        if (e->d_name[0] == '.' || strchr(e->d_name, ':')) continue;
        if (mh_read_attr(e->d_name, "idVendor", v, sizeof(v)) || strcmp(v, MH_VENDOR)) continue;
        if (mh_read_attr(e->d_name, "idProduct", p, sizeof(p)) || strcmp(p, MH_PRODUCT)) continue;
        if (mh_read_attr(e->d_name, "busnum", bus, sizeof(bus)) ||
            mh_read_attr(e->d_name, "devnum", dev, sizeof(dev))) continue;
        snprintf(path, sizeof(path), "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(dev));
        break;
    }
    closedir(d);
    if (!path[0]) return -1;
    s_mh_fd = open(path, O_RDWR | O_CLOEXEC);
    if (s_mh_fd < 0) {
        fprintf(stderr, "[-] IR port controller %s: %s\n", path, strerror(errno));
        return -1;
    }
    unsigned int ifs[2] = { MH_IF_COMM, MH_IF_DATA };
    for (int i = 0; i < 2; i++) {
        if (ioctl(s_mh_fd, USBDEVFS_CLAIMINTERFACE, &ifs[i]) < 0) {
            fprintf(stderr, "[-] IR port controller: interface %u: %s\n", ifs[i], strerror(errno));
            mh_close();
            return -1;
        }
    }
    /* as cdc_acm would: 115200 8N1 (SET_LINE_CODING), DTR and RTS (SET_CONTROL_LINE_STATE) */
    uint8_t coding[7] = { 0x00, 0xc2, 0x01, 0x00, 0x00, 0x00, 0x08 };
    struct usbdevfs_ctrltransfer ct = { .bRequestType = 0x21, .bRequest = 0x20, .wValue = 0,
                                        .wIndex = MH_IF_COMM, .wLength = sizeof(coding),
                                        .timeout = 200, .data = coding };
    if (ioctl(s_mh_fd, USBDEVFS_CONTROL, &ct) < 0)
        fprintf(stderr, "[!] IR port controller: line coding: %s\n", strerror(errno));
    struct usbdevfs_ctrltransfer cl = { .bRequestType = 0x21, .bRequest = 0x22, .wValue = 3,
                                        .wIndex = MH_IF_COMM, .wLength = 0, .timeout = 200, .data = NULL };
    if (ioctl(s_mh_fd, USBDEVFS_CONTROL, &cl) < 0)
        fprintf(stderr, "[!] IR port controller: control lines: %s\n", strerror(errno));
    uint8_t junk[64];
    for (int i = 0; i < 8 && mh_bulk(MH_EP_IN, junk, sizeof(junk), 10) > 0; i++) {}
    printf("[+] IR port controller (Hub Pro 2400) at %s\n", path);
    return 0;
}

/* One output on or off; its answer read (3 tries of 100 ms, as stock) */
static int mh_set_pin(int i, int on) {
    uint8_t cmd[4] = { 0x80, s_mh_pins[i], 0x01, (uint8_t)(on ? 0x00 : 0x01) };
    if (mh_bulk(MH_EP_OUT, cmd, sizeof(cmd), 200) != (int)sizeof(cmd)) return -1;
    uint8_t reply[64];
    for (int t = 0; t < 3; t++) {
        if (mh_bulk(MH_EP_IN, reply, sizeof(reply), 100) > 0) return 0;
    }
    return -1;
}

/* The outputs of a send: mask bit i is output i. Only those that change are sent. 0 also when
 * there is no controller on a standard Hub; -1 when a Pro's controller is missing or did not
 * take them. */
static int mh_select(uint8_t mask) {
    if (mh_open() != 0) {
        if (!s_mh_required) return 0;
        time_t now = time(NULL);
        if (s_mh_missing_logged == 0 || now - s_mh_missing_logged >= 60) {
            s_mh_missing_logged = now;
            fprintf(stderr, "[-] IR port controller (Hub Pro 2400, 046d:c12e) not found: no IR sent "
                            "(is the internal USB hub up?)\n");
        }
        return -1;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        int failed = 0;
        for (int i = 0; i < MH_OUTPUTS && !failed; i++) {
            int on = (mask >> i) & 1;
            if (s_mh_state >= 0 && ((s_mh_state >> i) & 1) == on) continue;
            if (mh_set_pin(i, on) != 0) failed = 1;
        }
        if (!failed) {
            s_mh_state = mask;
            return 0;
        }
        /* unplugged or re-enumerated: open again and send every output */
        mh_close();
        s_mh_next_scan = 0;
        if (mh_open() != 0) break;
    }
    fprintf(stderr, "[-] IR port controller (Hub Pro 2400) did not take the outputs %02x: no IR sent\n", mask);
    return -1;
}

/* the capture mode drops what it reads during a send (defined with the receive code) */
static void ir_rx_tx_begin(void);
static void ir_rx_tx_end(void);

int ir_i2s_init(void) {
    if (s_i2s_tx_fd >= 0) return 0;
    s_i2s_tx_fd = open(I2S_DEVICE, O_WRONLY);
    if (s_i2s_tx_fd < 0) return -1;
    fcntl(s_i2s_tx_fd, F_SETFD, FD_CLOEXEC); /* close-on-exec: helpers started with system() must not hold it */
    if (ioctl(s_i2s_tx_fd, I2S_FREQ, I2S_FREQ_CAP) < 0) {
        close(s_i2s_tx_fd);
        s_i2s_tx_fd = -1;
        return -1;
    }
    return 0;
}

void ir_i2s_shutdown(void) {
    if (s_i2s_tx_fd >= 0) {
        close(s_i2s_tx_fd);
        s_i2s_tx_fd = -1;
    }
    mh_close();
}

/* Largest bit stream one send may build: the Linux 6.18 I2S driver's TX ring (512 x 768
 * bytes, build/kernel6/drivers/harmony_i2s.c), which is filled before the DMA starts: about
 * 6.9 s of IR at a 38 kHz carrier; real frames need a few KB. Without a limit a high carrier
 * or long durations built one of tens of MB (or GB) on the Hub's 64 MB, one bit at a time. */
#define IR_I2S_MAX_STREAM_BYTES (512 * 768)
/* Keep total TX air time (including lead-in, 45 ms final-mark silence, and 500 carrier cycles
 * of trailing silence) below harmony_i2s.c's 10 s I2S_DRAIN timeout even for slow carriers. */
#define IR_I2S_MAX_AIR_NS 9500000000ULL

static inline uint32_t get_spp(uint32_t period_ns) {
    if (period_ns >= 12000) return 12;
    if (period_ns >= 3000)  return 10;
    if (period_ns >= 2501)  return 8;
    if (period_ns >= 2251)  return 4;
    return 2;
}

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    uint8_t cur;
    uint8_t mask;
} bit_stream_t;

static int bs_init(bit_stream_t *bs, size_t initial_cap) {
    bs->cap = initial_cap ? initial_cap : 4096;
    bs->len = 0;
    bs->buf = (uint8_t *)malloc(bs->cap);
    if (!bs->buf) return -1;
    bs->cur = 0;
    bs->mask = 0x80;
    return 0;
}

static int bs_grow(bit_stream_t *bs, size_t need) {
    if (bs->len + need <= bs->cap) return 0;
    size_t ncap = bs->cap ? bs->cap * 2 : 4096;
    while (ncap < bs->len + need) ncap *= 2;
    uint8_t *nbuf = (uint8_t *)realloc(bs->buf, ncap);
    if (!nbuf) return -1;
    bs->buf = nbuf;
    bs->cap = ncap;
    return 0;
}

static inline void bs_push_bits(bit_stream_t *bs, int bit, uint32_t count) {
    if (!bit && count >= 8) {
        while (count > 0 && bs->mask != 0x80) {
            bs->mask >>= 1;
            count--;
            if (bs->mask == 0) {
                if (bs_grow(bs, 1) != 0) return;
                bs->buf[bs->len++] = bs->cur;
                bs->cur = 0;
                bs->mask = 0x80;
            }
        }
        size_t zbytes = count / 8;
        if (zbytes > 0) {
            if (bs_grow(bs, zbytes) != 0) return;
            memset(bs->buf + bs->len, 0, zbytes);
            bs->len += zbytes;
            count %= 8;
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        if (bit) {
            bs->cur |= bs->mask;
        }
        bs->mask >>= 1;
        if (bs->mask == 0) {
            if (bs_grow(bs, 1) != 0) return;
            bs->buf[bs->len++] = bs->cur;
            bs->cur = 0;
            bs->mask = 0x80;
        }
    }
}

static void bs_finish(bit_stream_t *bs) {
    if (bs->mask != 0x80) {
        if (bs_grow(bs, 1) == 0) {
            bs->buf[bs->len++] = bs->cur;
        }
    }
    /* Hardware consumes 16-bit samples; ensure even length */
    if (bs->len % 2 != 0) {
        if (bs_grow(bs, 1) == 0) {
            bs->buf[bs->len++] = 0;
        }
    }
    /* Swap the two bytes of every 16-bit word and nothing else, as the stock hal's
     * hornet_i2s_write does: a mark is 1 bits, silence 0 bits. (Only the receive side,
     * hornet_i2s_read, also inverts.) An inverted stream still works through the air, where a
     * receiver only looks for the carrier, but it lights the emitters through every space, and
     * a device wired to a jack reads it as noise: an Arcam amplifier on jack 2 ignored every
     * code until this matched stock. */
    for (size_t i = 0; i + 1 < bs->len; i += 2) {
        uint8_t b0 = bs->buf[i];
        bs->buf[i]     = bs->buf[i + 1];
        bs->buf[i + 1] = b0;
    }
}

struct ir_i2s_part {
    bit_stream_t bs;
    uint32_t stereo_clk;
};

struct ir_i2s_tx {
    int lock_fd;
    uint8_t port_mask;
    uint32_t cur_clk;
    int clk_valid;
    int queued;
    struct timespec start_ts;
    uint32_t last_air_us;
    size_t last_len;
};

/* Set while a stalled receive session is being closed in the background (see the receive
 * code below): the driver may hang in that close, so nothing else touches /dev/i2s meanwhile */
static volatile int s_rx_closing_stalled;

static int ir_i2s_build_words(uint32_t carrier_hz, uint8_t duty,
                              const uint16_t *words, size_t num_words,
                              ir_i2s_part_t **out) {
    if (!words || num_words == 0 || !out) return -1;
    *out = NULL;
    if (carrier_hz == 0) carrier_hz = 38000;
    if (duty < 1) duty = 1;
    if (duty > 50) duty = 50;

    uint32_t period_ns = 1000000000U / carrier_hz;
    if (period_ns == 0) return -1; /* above 1 GHz */
    uint32_t spp = get_spp(period_ns);
    uint32_t pulse_bclk_ns = (period_ns + spp - 1) / spp;
    uint64_t stereo_clk64 = ((uint64_t)pulse_bclk_ns * 65536ULL) / 40ULL;
    if (stereo_clk64 > UINT32_MAX) return -E2BIG;
    uint32_t stereo_clk = (uint32_t)stereo_clk64;

    uint32_t on_bits = ((uint32_t)duty * spp + 99) / 100;
    uint32_t off_bits = spp - on_bits;

    /* Size the stream first: refuse one over the limit, allocate the rest in one go */
    uint64_t total_bits = (uint64_t)spp * 500;
    for (size_t i = 0; i < num_words; i++) {
        uint64_t us = words[i] & 0x7FFF;
        total_bits += ((us * 1000ULL + period_ns / 2ULL) / period_ns) * spp;
    }
    uint64_t total_bytes = total_bits / 8 + 2;
    if (total_bytes > IR_I2S_MAX_STREAM_BYTES) return -E2BIG;
    uint64_t air_ns = (total_bits * ((uint64_t)stereo_clk * 40ULL)) / 65536ULL;
    if (air_ns > IR_I2S_MAX_AIR_NS) return -E2BIG;

    ir_i2s_part_t *p = (ir_i2s_part_t *)calloc(1, sizeof(*p));
    if (!p) return -2;
    if (bs_init(&p->bs, (size_t)total_bytes) != 0) {
        free(p);
        return -2;
    }

    for (size_t i = 0; i < num_words; i++) {
        uint16_t w = words[i];
        int is_mark = (w & 0x8000) != 0;
        uint32_t us = (w & 0x7FFF);

        uint32_t cycles = (uint32_t)(((uint64_t)us * 1000ULL + ((uint64_t)period_ns / 2ULL)) / (uint64_t)period_ns);
        for (uint32_t c = 0; c < cycles; c++) {
            if (is_mark) {
                bs_push_bits(&p->bs, 1, on_bits);
                bs_push_bits(&p->bs, 0, off_bits);
            } else {
                bs_push_bits(&p->bs, 0, spp);
            }
        }
    }

    /* Append trailing silence (idle level) to guarantee DMA FIFO flushes on quiet level */
    bs_push_bits(&p->bs, 0, spp * 500);
    bs_finish(&p->bs);
    p->stereo_clk = stereo_clk;
    *out = p;
    return 0;
}

void ir_i2s_part_free(ir_i2s_part_t *p) {
    if (!p) return;
    free(p->bs.buf);
    free(p);
}

uint32_t ir_i2s_part_air_us(const ir_i2s_part_t *p) {
    if (!p) return 0;
    /* a bit lasts stereo_clk * 40 / 65536 ns (ir_i2s_build_words()) */
    uint64_t us = (uint64_t)p->bs.len * 8ULL * (uint64_t)p->stereo_clk * 40ULL / 65536ULL / 1000ULL;
    return us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

int ir_i2s_tx_begin(ir_i2s_tx_t **out, uint8_t port_mask) {
    if (!out) return -1;
    *out = NULL;
    if (s_rx_closing_stalled) return -EBUSY; /* a stalled receiver close may hang the driver */

    int lock_fd = i2s_lock_acquire();
    if (lock_fd < 0) return -EBUSY;
    if (s_rx_closing_stalled) { /* a capture stalled while this send waited for the lock */
        i2s_lock_release(lock_fd);
        return -EBUSY;
    }

    ir_i2s_tx_t *tx = (ir_i2s_tx_t *)calloc(1, sizeof(*tx));
    if (!tx) {
        i2s_lock_release(lock_fd);
        return -2;
    }
    tx->lock_fd = lock_fd;
    tx->port_mask = port_mask;
    ir_rx_tx_begin();
    *out = tx;
    return 0;
}

int ir_i2s_tx_drain(ir_i2s_tx_t *tx) {
    if (!tx || !tx->queued || s_i2s_tx_fd < 0) {
        if (tx) tx->queued = 0;
        return 0;
    }
    /* Complete transmission and stop DMA ring loop (matches stock hal hornet_i2s_write_complete).
     * DO NOT call close(fd): ath_i2s_close enters an infinite while (desc->own) loop locking CPU core. */
    int rc = 0;
    while (ioctl(s_i2s_tx_fd, I2S_DRAIN, 0) < 0) {
        if (errno == EINTR) continue;
        rc = -errno;
        break;
    }
    struct timespec end_ts;
    clock_gettime(CLOCK_MONOTONIC, &end_ts);
    long drain_ms = (end_ts.tv_sec - tx->start_ts.tv_sec) * 1000L +
                    (end_ts.tv_nsec - tx->start_ts.tv_nsec) / 1000000L;
    fprintf(stderr, "[IR-DBG] tx_drain: len=%zu air_us=%u drain_ms=%ld rc=%d\n",
            tx->last_len, tx->last_air_us, drain_ms, rc);
    tx->queued = 0;
    return rc;
}

int ir_i2s_tx_queue(ir_i2s_tx_t *tx, const ir_i2s_part_t *p) {
    if (!tx || !p) return -1;
    if (s_rx_closing_stalled) return -EBUSY;

    if (s_i2s_tx_fd < 0) {
        s_i2s_tx_fd = open(I2S_DEVICE, O_WRONLY);
        if (s_i2s_tx_fd >= 0) fcntl(s_i2s_tx_fd, F_SETFD, FD_CLOEXEC);
    }
    int fd = s_i2s_tx_fd;
    if (fd < 0) return -3;

    if (!tx->clk_valid || tx->cur_clk != p->stereo_clk) {
        if (tx->queued) {
            /* Changing ST_CLK_DIV resets the stereo block; drain the running stream first */
            ir_i2s_tx_drain(tx);
        }
        if (ioctl(fd, I2S_FREQ, (int)p->stereo_clk) < 0) {
            close(s_i2s_tx_fd);
            s_i2s_tx_fd = -1;
            tx->clk_valid = 0;
            tx->queued = 0;
            return -4;
        }
        tx->cur_clk = p->stereo_clk;
        tx->clk_valid = 1;
    }

    /* Bits 0 to 2: the built-in emitters and jacks 1 and 2; 3 to 6: a Pro's jacks 3 to 6. None:
     * every output. On a Hub Pro 2400 the controller switches the outputs (mh_select); a standard
     * Hub picks its emitters with I2S_START, and a mask of only a Pro's jacks sends on all three. */
    uint8_t outputs = (uint8_t)(tx->port_mask & MH_ALL);
    if (outputs == 0) outputs = MH_ALL;
    uint32_t sel = outputs & IR_I2S_EMITTER_ALL;
    if (sel == 0) sel = IR_I2S_EMITTER_ALL;
    /* a Pro's outputs are the controller's: its I2S reaches them whatever the standard Hub's
     * emitter lines (GPIO 16/28/13) are, so those are left off (tested on a Pro, #840) */
    if (s_mh_required) sel = 0;
    if (mh_select(outputs) != 0) {
        return -7;
    }

    ssize_t written = write(fd, p->bs.buf, p->bs.len);
    if (written != (ssize_t)p->bs.len) {
        close(fd);
        s_i2s_tx_fd = -1;
        tx->clk_valid = 0;
        tx->queued = 0;
        return -5;
    }

    /* START's low word is a flag, not a length: 0 plays what was written once, anything else
     * makes ath_i2s play it again and again from where the last drain left off until the next
     * drain (the stock hal's held-key mode). */
    {
        char hex[49];
        size_t n = p->bs.len < 16 ? p->bs.len : 16;
        size_t pos = 0;
        for (size_t i = 0; i < n; i++) pos += (size_t)snprintf(hex + pos, sizeof(hex) - pos, "%02x ", p->bs.buf[i]);
        if (pos > 0) hex[pos - 1] = '\0'; else hex[0] = '\0';
        fprintf(stderr, "[IR-DBG] tx_queue: clk=0x%08x port=0x%02x sel=0x%02x len=%zu descs=%zu air_us=%u first16=[%s]\n",
                p->stereo_clk, tx->port_mask, sel, p->bs.len, (p->bs.len + 767) / 768,
                ir_i2s_part_air_us(p), hex);
        FILE *df = fopen("/tmp/ir_last_tx.bin", "wb");
        if (df) {
            size_t cap = p->bs.len < 65536 ? p->bs.len : 65536;
            fwrite(p->bs.buf, 1, cap, df);
            fclose(df);
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &tx->start_ts);
    tx->last_air_us = ir_i2s_part_air_us(p);
    tx->last_len = p->bs.len;
    int start_arg = (int)((sel & 0xffff) << 16);
    if (ioctl(fd, I2S_START, start_arg) < 0) {
        close(fd);
        s_i2s_tx_fd = -1;
        tx->clk_valid = 0;
        tx->queued = 0;
        return -6;
    }

    tx->queued = 1;
    return 0;
}

void ir_i2s_tx_end(ir_i2s_tx_t *tx) {
    if (!tx) return;
    ir_i2s_tx_drain(tx);
    ir_rx_tx_end();
    i2s_lock_release(tx->lock_fd);
    free(tx);
}

static int ir_i2s_blast_part(const ir_i2s_part_t *p, uint8_t port_mask) {
    ir_i2s_tx_t *tx = NULL;
    int rc = ir_i2s_tx_begin(&tx, port_mask);
    if (rc != 0) return rc;
    rc = ir_i2s_tx_queue(tx, p);
    if (rc == 0) rc = ir_i2s_tx_drain(tx);
    ir_i2s_tx_end(tx);
    return rc;
}

int ir_i2s_blast_words(uint32_t carrier_hz, uint8_t duty,
                       const uint16_t *words, size_t num_words,
                       uint8_t port_mask) {
    if (s_rx_closing_stalled) return -EBUSY; /* a stalled receiver close may hang the driver */
    ir_i2s_part_t *p = NULL;
    int rc = ir_i2s_build_words(carrier_hz, duty, words, num_words, &p);
    if (rc != 0) return rc;
    rc = ir_i2s_blast_part(p, port_mask);
    ir_i2s_part_free(p);
    return rc;
}

/* Encodes one timing sequence of a blob into a DMA bitstream: the word count at loc, then that
 * many duration words. chained: the lead-in and the tail silence every stream carries are taken out
 * of the sequence's last space, so the stream lasts as long as the sequence itself and the next
 * part of a held key follows with the code's own timing. */
static int ir_i2s_build_blob_sequence(const uint8_t *blob, size_t blob_len, uint16_t loc, int chained,
                                        ir_i2s_part_t **out) {
    /* Parse 16-byte Logitech IR header */
    uint32_t period_ns = ((uint32_t)blob[1] << 24) |
                         ((uint32_t)blob[2] << 16) |
                         ((uint32_t)blob[3] << 8)  |
                         ((uint32_t)blob[4]);
    uint8_t duty = blob[5];
    uint16_t pre_silence_us = ((uint16_t)blob[6] << 8) | (uint16_t)blob[7];
    /* the word count at loc must be inside the blob (a 16- or 17-byte blob has none) */
    if ((size_t)loc + 2 > blob_len) return -2;
    uint16_t word_count = ((uint16_t)blob[loc] << 8) | (uint16_t)blob[loc + 1];

    size_t words_offset = loc + 2;
    if (words_offset >= blob_len) return -2;

    size_t actual_words = (blob_len - words_offset) / 2;
    if (word_count > 0 && word_count < actual_words) actual_words = word_count;
    if (actual_words == 0) return -2;

    uint32_t carrier_hz = period_ns ? (1000000000U / period_ns) : 38000;
    if (duty < 1 || duty > 50) duty = 50;

    uint16_t *words = (uint16_t *)malloc((actual_words + 3) * sizeof(uint16_t));
    if (!words) return -3;

    size_t w_idx = 0;
    if (pre_silence_us > 0) {
        words[w_idx++] = (pre_silence_us & 0x7FFF); /* Space */
    }

    for (size_t i = 0; i < actual_words; i++) {
        size_t off = words_offset + (i * 2);
        uint16_t w = ((uint16_t)blob[off] << 8) | (uint16_t)blob[off + 1];
        words[w_idx++] = w;
    }

    /* Ensure waveform terminates with silence so carrier ceases */
    if (w_idx > 0 && (words[w_idx - 1] & 0x8000)) {
        words[w_idx++] = (45000 & 0x7FFF); /* Trailing space: 45ms */
    }

    if (chained && carrier_hz > 0) {
        /* the lead-in above and the 500 carrier periods of silence ir_i2s_build_words() appends */
        uint32_t cut_us = pre_silence_us + (uint32_t)((1000000000ULL / carrier_hz) * 500ULL / 1000ULL);
        while (cut_us > 0 && w_idx > 1 && !(words[w_idx - 1] & 0x8000)) {
            uint16_t us = words[w_idx - 1] & 0x7FFF;
            if (us > cut_us) {
                words[w_idx - 1] = (uint16_t)(us - cut_us);
                cut_us = 0;
            } else {
                cut_us -= us;   /* a short last space: the stream's own silence stands for it */
                w_idx--;
            }
        }
    }

    int rc = ir_i2s_build_words(carrier_hz, duty, words, w_idx, out);
    free(words);
    return rc;
}

/* Where the sequence sent at a press starts: the header's start location, or the first
 * sequence when the header has none (a Pronto code with a repeat sequence only) */
static uint16_t ir_blob_start_loc(const uint8_t *blob, size_t blob_len) {
    uint16_t start_loc = ((uint16_t)blob[10] << 8) | (uint16_t)blob[11];
    if (start_loc < 16 || (size_t)start_loc + 2 > blob_len) start_loc = 16;
    return start_loc;
}

static int ir_blob_part_loc(const uint8_t *blob, size_t blob_len, int part, uint16_t *loc_out) {
    if (!blob || blob_len < 16 || !loc_out) return -1;
    uint16_t loc = ir_blob_start_loc(blob, blob_len);
    if (part == IR_BLOB_REPEAT) {
        /* the code's repeat sequence; a code without one repeats its whole frame */
        uint16_t repeat_loc = ((uint16_t)blob[12] << 8) | (uint16_t)blob[13];
        if (repeat_loc >= 16 && (size_t)repeat_loc + 4 <= blob_len &&
            (blob[repeat_loc] || blob[repeat_loc + 1])) {
            loc = repeat_loc;
        }
    } else if (part == IR_BLOB_FINISH) {
        /* like the repeat: a sequence with a word count of 0 is none (the send would take
         * every byte after it as words) */
        uint16_t finish_loc = ((uint16_t)blob[14] << 8) | (uint16_t)blob[15];
        if (finish_loc < 16 || (size_t)finish_loc + 4 > blob_len ||
            (!blob[finish_loc] && !blob[finish_loc + 1])) return -ENOENT;
        loc = finish_loc;
    } else if (part != IR_BLOB_START) {
        return -1;
    }
    *loc_out = loc;
    return 0;
}

int ir_i2s_part_encode(const uint8_t *blob, size_t blob_len, int part, ir_i2s_part_t **out) {
    if (!out) return -1;
    *out = NULL;
    uint16_t loc = 0;
    int rc = ir_blob_part_loc(blob, blob_len, part, &loc);
    if (rc != 0) return rc;
    return ir_i2s_build_blob_sequence(blob, blob_len, loc, 1, out);
}

int ir_i2s_blast_blob(const uint8_t *blob, size_t blob_len, uint8_t port_mask) {
    if (!blob || blob_len < 16) return -1;
    if (s_rx_closing_stalled) return -EBUSY;
    ir_i2s_part_t *p = NULL;
    int rc = ir_i2s_build_blob_sequence(blob, blob_len, ir_blob_start_loc(blob, blob_len), 0, &p);
    if (rc != 0) return rc;
    rc = ir_i2s_blast_part(p, port_mask);
    ir_i2s_part_free(p);
    return rc;
}

int ir_i2s_blast_blob_part(const uint8_t *blob, size_t blob_len, int part, uint8_t port_mask) {
    uint16_t loc = 0;
    int rc = ir_blob_part_loc(blob, blob_len, part, &loc);
    if (rc != 0) return rc;
    if (s_rx_closing_stalled) return -EBUSY;
    ir_i2s_part_t *p = NULL;
    rc = ir_i2s_build_blob_sequence(blob, blob_len, loc, 1, &p);
    if (rc != 0) return rc;
    rc = ir_i2s_blast_part(p, port_mask);
    ir_i2s_part_free(p);
    return rc;
}

/*
 * IR receive (learning).
 *
 * Measured on a Harmony Hub (ath_i2s, fw 4.15.600) and matching stock hal:
 * - /dev/i2s opened read-only delivers the IR sensor's raw output, carrier
 *   included, one bit per 1.5 us (83,334 bytes/s; stock's IR table says 1500 ns).
 * - read() copies whole 768-byte DMA buffers whatever the count, so every read
 *   asks for a multiple of 768 into a buffer that size. The first read only
 *   starts the DMA and returns 0; later reads block until a buffer is ready
 *   (O_NONBLOCK is ignored).
 * - Stock inverts each byte and swaps the two bytes of every 16-bit sample;
 *   after that a 1 bit is light. Without the swap the carrier periods scatter.
 * - The sensor misses the start of the first burst, so the first frame of a
 *   press is often cut. The capture mode's decoder keeps the first complete
 *   frame after a frame gap and falls back to the first frame for a very short
 *   press. The learn keeps the whole press instead (see below).
 * - The stock Hub's capture (hal, thread 0x423994) reads until 200 ms without
 *   light or 1023 mark/space pairs and keeps every frame of the press; a learned
 *   code is then sent once per tap, so every frame goes out again. The
 *   learn does the same, except that a first frame shorter than the next one is
 *   dropped (the sensor cut it).
 */
#define IR_RX_SAMPLE_NS      1500u
#define IR_RX_BLOCK          768u
#define IR_RX_READ_BLOCKS    12u
#define IR_RX_BURST_GAP      60u      /* no light for 90 us ends a carrier burst */
#define IR_RX_MAX_PERIOD     28u      /* carrier periods up to 42 us (24 kHz); longer = a missed pulse */
#define IR_RX_FRAME_GAP_US   20000u   /* a space this long ends a frame */
#define IR_RX_DEFAULT_GAP_US 40000u   /* trailing space when the next frame was not seen */
#define IR_RX_MAX_GAP_US     100000u
#define IR_RX_RECORD_US      400000u  /* recorded after the first light */
#define IR_RX_QUIET_US       150000u  /* recording stops after this long without light */
#define IR_RX_MAX_TIMINGS    600u
/* learn (POST /api/capture): the whole press, as the stock capture keeps it */
#define IR_RX_LEARN_QUIET_US    200000u   /* stock: 200 ms without light ends the capture */
#define IR_RX_LEARN_RECORD_US   2000000u  /* a guard; the pair limit ends most long presses first */
#define IR_RX_LEARN_MAX_TIMINGS 2046u     /* stock: 1023 mark/space pairs */

static size_t ir_rx_bytes_for_us(unsigned long us) {
    return (size_t)(((unsigned long long)us * 1000u) / (IR_RX_SAMPLE_NS * 8u));
}

static int ir_rx_block_lit(const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (b[i] != 0xFF) return 1;
    }
    return 0;
}

/*
 * Stall guard. A read normally returns every ~9 ms, but once (2026-11-08, never
 * reproduced in 60+ sessions since) the receive DMA stopped: read() slept in
 * the driver for ever, and so did every later session until a reboot. The
 * driver's read sleeps interruptibly and returns 0 on a signal, so a watchdog
 * thread signals the capture thread when one read takes over 2 s. The driver's
 * close() waits for the DMA to hand back its buffers, which a dead DMA never
 * does, so the close of a stalled session runs in a detached thread; until it
 * returns, captures fail at once instead of queueing behind it.
 */
#define IR_RX_STALL_MS 2000

/*
 * Wakes between the threads: a flag under a mutex and a condition variable (CLOCK_MONOTONIC for
 * the timed waits). A thread that has to be waited for sets a flag as its last action, and the
 * waiter detaches it once the flag is set: a stalled session's close may never return, so no
 * thread is joined.
 */
typedef struct {
    pthread_mutex_t m;
    pthread_cond_t c;
    int pending;   /* a wake not yet taken */
    int open;      /* 0: not opened (or closed): waits sleep in short steps */
} ir_wake_t;
#define IR_WAKE_INIT { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0 }

static void ir_wake_open(ir_wake_t *w) {
    w->pending = 0;
    w->open = pthread_mutex_init(&w->m, NULL) == 0 && mono_cond_init(&w->c) == 0;
}

static void ir_wake_close(ir_wake_t *w) {
    if (!w->open) return;
    w->open = 0;
    pthread_cond_destroy(&w->c);
    pthread_mutex_destroy(&w->m);
}

static void ir_wake_signal(ir_wake_t *w) {
    if (!w->open) return;
    pthread_mutex_lock(&w->m);
    w->pending = 1;
    pthread_cond_signal(&w->c);
    pthread_mutex_unlock(&w->m);
}

/* Sleeps until a wake or timeout_ms (-1: no limit), and takes the wake: 1 when it took one */
static int ir_wake_wait(ir_wake_t *w, int timeout_ms) {
    if (!w->open) {
        usleep(timeout_ms >= 0 && timeout_ms < 5 ? (useconds_t)timeout_ms * 1000 : 5000);
        return 0;
    }
    struct timespec deadline = mono_deadline(timeout_ms > 0 ? timeout_ms : 0);
    pthread_mutex_lock(&w->m);
    while (!w->pending) {
        if (timeout_ms < 0) pthread_cond_wait(&w->c, &w->m);
        else if (pthread_cond_timedwait(&w->c, &w->m, &deadline) == ETIMEDOUT) break;
    }
    int took = w->pending;
    w->pending = 0;
    pthread_mutex_unlock(&w->m);
    return took;
}

typedef struct {
    pthread_t target;
    volatile int done;
    volatile int in_read;
    volatile long long read_started_ms;
    volatile int fired;
    ir_wake_t wake;           /* ends the watchdog's sleep when the session closes */
    volatile int exited;      /* the watchdog's last write: it no longer touches this struct */
} ir_rx_watch_t;

static long long ir_rx_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void ir_rx_wake(int sig) {
    (void)sig;   /* only interrupts the driver's sleep */
}

static void *ir_rx_watch(void *arg) {
    ir_rx_watch_t *w = (ir_rx_watch_t *)arg;
    long long last_kick = 0;
    while (!w->done) {
        ir_wake_wait(&w->wake, 100);
        if (w->done) break;
        long long now = ir_rx_now_ms();
        if (w->in_read && now - w->read_started_ms > IR_RX_STALL_MS && now - last_kick >= 1000) {
            w->fired = 1;
            last_kick = now;
            pthread_kill(w->target, SIGUSR2);
        }
    }
    __sync_synchronize();
    w->exited = 1;   /* nothing of w is touched after this */
    return NULL;
}

static void *ir_rx_close_stalled(void *arg) {
    int fd = (int)(long)arg;
    close(fd);   /* may never return if the DMA is dead */
    s_rx_closing_stalled = 0;
    fprintf(stderr, "[*] IR: stalled receive session closed\n");
    return NULL;
}

static void ir_rx_install_wake_handler(void) {
    static int handler_set = 0;
    if (handler_set) return;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = ir_rx_wake;   /* no SA_RESTART: the read must return */
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR2, &sa, NULL);
    handler_set = 1;
}

/* ---- Receive session: open with the setup ioctls, reads under the stall watchdog, close ---- */

typedef struct {
    int fd;
    uint8_t *chunk;              /* IR_RX_BLOCK * IR_RX_READ_BLOCKS: the driver copies whole buffers */
    ir_rx_watch_t watch;
    pthread_t watch_thread;
    int watching;
    int stalled;
} ir_rx_session_t;

#define IR_RX_CHUNK_LEN (IR_RX_BLOCK * IR_RX_READ_BLOCKS)

/* Opens the receiver; the calling thread is the one the watchdog wakes, so it must be the one
 * that reads. Returns 0, -2 (open), -3 (ioctls), -4 (memory) or -7 (a stalled close pending). */
static int ir_rx_session_open(ir_rx_session_t *s, char *err, size_t errlen) {
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    if (s_rx_closing_stalled) {
        snprintf(err, errlen, "IR receiver is not responding (a stalled capture has not closed yet); reboot the Hub if this persists");
        return -7;
    }
    ir_rx_install_wake_handler();
    s->chunk = (uint8_t *)malloc(IR_RX_CHUNK_LEN);
    if (!s->chunk) {
        snprintf(err, errlen, "Out of memory allocating capture buffer");
        return -4;
    }
    /* The transmit handle stays open: receive and transmit coexist (measured on a Hub), and
     * closing the transmit side can hang in ath_i2s_close (see ir_i2s_blast_words). */
    s->fd = open(I2S_DEVICE, O_RDONLY);
    if (s->fd >= 0) fcntl(s->fd, F_SETFD, FD_CLOEXEC);
    if (s->fd < 0) {
        snprintf(err, errlen, "Failed to open " I2S_DEVICE ": %s", strerror(errno));
        free(s->chunk);
        s->chunk = NULL;
        return -2;
    }
    if (ioctl(s->fd, I2S_DSIZE, 16) < 0 ||
        ioctl(s->fd, I2S_MODE, 2) < 0 ||
        ioctl(s->fd, I2S_VOLUME, 15) < 0 ||
        ioctl(s->fd, I2S_FREQ, I2S_FREQ_CAP) < 0) {
        snprintf(err, errlen, "Failed to configure I2S RX ioctls: %s", strerror(errno));
        close(s->fd);
        s->fd = -1;
        free(s->chunk);
        s->chunk = NULL;
        return -3;
    }
    ioctl(s->fd, I2S_START, 0);
    s->watch.target = pthread_self();
    ir_wake_open(&s->watch.wake);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    s->watching = pthread_create(&s->watch_thread, &attr, ir_rx_watch, &s->watch) == 0;
    pthread_attr_destroy(&attr);
    if (!s->watching) ir_wake_close(&s->watch.wake);
    return 0;
}

/* One read of whole buffers into s->chunk: bytes read, 0 for none yet (the first read only
 * starts the DMA), -1 on a read error, -7 when the watchdog found the DMA stalled. */
static ssize_t ir_rx_session_read(ir_rx_session_t *s) {
    s->watch.read_started_ms = ir_rx_now_ms();
    s->watch.in_read = 1;
    ssize_t n = read(s->fd, s->chunk, IR_RX_CHUNK_LEN);
    s->watch.in_read = 0;
    if (s->watch.fired) {
        s->stalled = 1;
        return -7;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) n = 0;
    return n < 0 ? -1 : n;
}

static void ir_rx_session_close(ir_rx_session_t *s) {
    if (s->watching) {
        s->watch.done = 1;
        ir_wake_signal(&s->watch.wake);
        /* the watchdog leaves its poll() at once and only checks the flags before it ends */
        while (!s->watch.exited) usleep(1000);
        __sync_synchronize();
        pthread_detach(s->watch_thread);
        ir_wake_close(&s->watch.wake);
        s->watching = 0;
    }
    if (s->fd >= 0) {
        if (s->stalled) {
            pthread_t closer;
            fprintf(stderr, "[!] IR: receive DMA stalled (no data for %d ms)\n", IR_RX_STALL_MS);
            s_rx_closing_stalled = 1;
            if (pthread_create(&closer, NULL, ir_rx_close_stalled, (void *)(long)s->fd) == 0) {
                pthread_detach(closer);
            } else {
                s_rx_closing_stalled = 0;
                close(s->fd);
            }
        } else {
            close(s->fd);
        }
        s->fd = -1;
    }
    free(s->chunk);
    s->chunk = NULL;
}

static int ir_rx_decode(const uint8_t *raw_buf, size_t raw_len, char *out, size_t outlen,
                        uint32_t *measured_hz, int whole);

/* Waits for light until deadline_ms, then records until IR_RX_QUIET_US without light or
 * IR_RX_RECORD_US after the first light, and decodes one frame. whole (the learn)
 * records until IR_RX_LEARN_QUIET_US without light (IR_RX_LEARN_RECORD_US at most) and keeps
 * every frame. stop (may be NULL) is asked before each read; a 1 ends the wait or the
 * recording. Returns 0 (out holds the raw string, *measured_hz the carrier or 0), -5 no light
 * before the deadline, -6 light that is not a code, -7 stalled, -1 read error, -4 memory, -9
 * stopped. *saw_light (may be NULL) is 1 when light was recorded, also when it was stopped. */
static int ir_rx_record(ir_rx_session_t *s, char *out, size_t outlen, uint32_t *measured_hz,
                        long long deadline_ms, int (*stop)(void), int whole, int *saw_light) {
    const size_t record_len = ir_rx_bytes_for_us(whole ? IR_RX_LEARN_RECORD_US : IR_RX_RECORD_US);
    const size_t quiet_len = ir_rx_bytes_for_us(whole ? IR_RX_LEARN_QUIET_US : IR_RX_QUIET_US);
    const size_t cap = IR_RX_CHUNK_LEN + record_len + IR_RX_CHUNK_LEN;
    uint8_t *prev = (uint8_t *)malloc(IR_RX_CHUNK_LEN);
    uint8_t *raw_buf = (uint8_t *)malloc(cap);
    if (!prev || !raw_buf) {
        free(prev);
        free(raw_buf);
        snprintf(out, outlen, "Out of memory allocating capture buffer");
        return -4;
    }
    size_t raw_len = 0, prev_len = 0, after_light = 0, since_light = 0;
    int active = 0, rc = 0;

    while (1) {
        if (stop && stop()) { rc = -9; break; }
        long long now = ir_rx_now_ms();
        if (!active && now >= deadline_ms) { rc = -5; break; }
        /* the recording itself is bounded by size; this only guards a stalled DMA */
        if (active && now >= deadline_ms + 2000) break;

        ssize_t n = ir_rx_session_read(s);
        if (n == -7) { rc = -7; break; }
        if (n < 0) { rc = -1; break; }
        if (n == 0) {
            /* the first read only starts the DMA; after that the driver blocks until a
             * buffer is ready, so a 0 once recording means the end (the test mock's EOF) */
            if (active) break;
            usleep(2000);
            continue;
        }
        int lit = ir_rx_block_lit(s->chunk, (size_t)n);
        if (!active) {
            if (!lit) {
                memcpy(prev, s->chunk, (size_t)n);
                prev_len = (size_t)n;
                continue;
            }
            active = 1;
            memcpy(raw_buf, prev, prev_len);   /* one quiet buffer before the light */
            raw_len = prev_len;
        }
        size_t c = (size_t)n;
        if (raw_len + c > cap) c = cap - raw_len;
        memcpy(raw_buf + raw_len, s->chunk, c);
        raw_len += c;
        after_light += (size_t)n;
        since_light = lit ? 0 : since_light + (size_t)n;
        if (after_light >= record_len || since_light >= quiet_len || raw_len >= cap) break;
    }
    free(prev);
    if (saw_light) *saw_light = active;
    if (rc == 0 && !active) rc = -5;
    if (rc == 0) {
        rc = ir_rx_decode(raw_buf, raw_len, out, outlen, measured_hz, whole);
    } else if (rc == -5) {
        snprintf(out, outlen, "No IR signal received: timeout waiting for remote button press");
    } else if (rc == -7) {
        snprintf(out, outlen, "IR receiver stopped delivering data; try again, and reboot the Hub if it keeps failing");
    } else if (rc == -1) {
        snprintf(out, outlen, "IR receiver read failed: %s", strerror(errno));
    }
    free(raw_buf);
    return rc;
}

/* Reads until the line has been dark for IR_RX_QUIET_US (a held button keeps it busy), so one
 * press gives one signal. Returns 0, -7 stalled, -1 read error, -9 stopped. */
static int ir_rx_wait_quiet(ir_rx_session_t *s, int (*stop)(void)) {
    const size_t quiet_len = ir_rx_bytes_for_us(IR_RX_QUIET_US);
    size_t dark = 0;
    while (dark < quiet_len) {
        if (stop && stop()) return -9;
        ssize_t n = ir_rx_session_read(s);
        if (n == -7) return -7;
        if (n < 0) return -1;
        if (n == 0) return 0;   /* nothing more (the test mock's EOF) */
        dark = ir_rx_block_lit(s->chunk, (size_t)n) ? 0 : dark + (size_t)n;
    }
    return 0;
}

/* ---- The receiver thread: capture mode (spec 3.14) and learning (POST /api/capture) ----
 *
 * One thread owns the receive session. It runs while the capture mode is on, and for the length
 * of a learn when the mode is off (started for the learn, stopped after it). Its states:
 *   CAPTURE       records one frame per press; an ir_received event when the mode is on
 *   LEARN_DRAIN   a learn was armed while the receiver already listened: reads until the line is
 *                 quiet, so a press begun before the request is not learned
 *   LEARN_LISTEN  records the whole press (ir_rx_record whole) for the learn, no event
 *   DOWN          the session failed: reopens every 5 s; a learn asked meanwhile fails at once
 *                 with the stored error
 * A learn is a request record under s_rx_lock (IDLE, PENDING, ARMED, DONE) with a generation.
 * The waiter (ir_i2s_capture, an HTTP worker) posts PENDING and sleeps on s_learn_wake; the
 * thread arms it (ARMED, the only acknowledgement, with the deadline), records, and writes the
 * result into the waiter's buffer under the lock only while the request is still ARMED with its
 * generation (DONE). A waiter that gives up sets IDLE under the lock: from then on the thread
 * never touches its buffer. Both ends are threads of one process, so nothing is lost on the way;
 * the lock settles a result crossing a timeout.
 */

static pthread_mutex_t s_rx_lock = PTHREAD_MUTEX_INITIALIZER;
static ir_wake_t s_mode_wake = IR_WAKE_INIT;  /* the thread reports its open and its end */
static int s_mode_exited = 0;             /* under s_rx_lock: the thread has ended */
static int s_thread_on = 0;               /* the receiver thread exists */
static int s_events_on = 0;               /* the capture mode is on: reported as ir_capture */
static volatile int s_mode_stop = 0;
static int s_mode_open_rc = 1;            /* 1 = the thread has not reported its open yet */
static char s_mode_open_err[160];
static char s_mode_error[160];            /* the receiver's last problem, "" when fine */
static int s_rx_down = 0;                 /* the session is closed: waiting to reopen */
static int s_rx_down_rc = 0;              /* why (an ir_rx_session_open or record code) */
static pthread_t s_mode_thread;
static ir_rx_signal_cb s_mode_cb = NULL;
static void *s_mode_user = NULL;

/* Learn requests */
enum { IR_LEARN_IDLE, IR_LEARN_PENDING, IR_LEARN_ARMED, IR_LEARN_DONE };
/* The waiter gives up when the thread has not armed the request after this long (a stalled read
 * is seen after 2 s, and the thread fails a request at once while the receiver is down) */
#ifndef IR_LEARN_ARM_MS
#define IR_LEARN_ARM_MS 3000
#endif
/* ... or has no result this long after the learn's deadline (a press that began just before the
 * deadline records up to 2 s more) */
#ifndef IR_LEARN_GRACE_MS
#define IR_LEARN_GRACE_MS 5000
#endif
/* The thread's learn result: a whole press, up to 1023 mark/space pairs of about 6 characters */
#define IR_LEARN_BUF_LEN 16384
static struct {
    int state;
    unsigned gen;
    unsigned timeout_ms;
    long long deadline_ms;    /* set by the thread when it arms the request */
    int drain;                /* the receiver was already listening: drain before recording */
    char *out;                /* the waiter's buffer, written only while ARMED with gen */
    size_t outlen;
    int rc;
} s_learn;
static int s_learn_busy = 0;          /* under s_mode_set_lock and s_rx_lock: a learn runs */
static unsigned s_learn_gen = 0;
static volatile unsigned s_learn_want = 0;   /* gen of a PENDING or ARMED request, 0 for none */
static ir_wake_t s_learn_wake = IR_WAKE_INIT;  /* thread -> waiter; opened once, never closed */
static int s_rx_shutdown = 0;         /* ir_i2s_capture_shutdown() ran: no more learns */
/* Only the receiver thread touches these */
static unsigned s_cur_gen = 0;        /* the request being served, 0 for none */
static long long s_cur_deadline = 0;
static char s_learn_buf[IR_LEARN_BUF_LEN];

/* Sends (ir_i2s_blast_words) while the thread listens: the receiver sees the Hub's own blaster,
 * and a send reprograms the shared I2S clock for its carrier (the receiver then samples at
 * ~2.1 us instead of 1.5 us until its clock is set again; measured on a Hub). The thread drops
 * what it reads during a send and IR_RX_TX_GUARD_MS after it, then sets its clock again. Sends
 * never wait for the receiver, also not during a learn. s_tx_count changes with every send, so
 * a recording a send overlapped is found even when the send began and ended within one read. */
#define IR_RX_TX_GUARD_MS 100
static volatile int s_tx_active = 0;
static volatile unsigned s_tx_count = 0;
static volatile long long s_rx_discard_until_ms = 0;
static volatile int s_rx_refreq = 0;
/* A held key marks the whole hold (ir_i2s_tx_hold) around the marks of its frames: the receiver
 * then stays deaf, and leaves the shared clock alone, in the few ms between two frames too. */
static pthread_mutex_t s_tx_mark_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_tx_depth = 0;

static void ir_rx_tx_begin(void) {
    pthread_mutex_lock(&s_tx_mark_lock);
    s_tx_depth++;
    s_tx_count++;
    s_tx_active = 1;
    pthread_mutex_unlock(&s_tx_mark_lock);
}

static void ir_rx_tx_end(void) {
    pthread_mutex_lock(&s_tx_mark_lock);
    if (s_tx_depth > 0 && --s_tx_depth == 0) {
        s_rx_discard_until_ms = ir_rx_now_ms() + IR_RX_TX_GUARD_MS;
        s_rx_refreq = 1;
        s_tx_active = 0;
    }
    pthread_mutex_unlock(&s_tx_mark_lock);
}

void ir_i2s_tx_hold(int on) {
    if (on) ir_rx_tx_begin();
    else ir_rx_tx_end();
}

/* Capture: a send, a stop, or a learn waiting to be armed ends the wait or the recording */
static int ir_mode_should_stop(void) {
    return s_mode_stop || s_tx_active || (s_learn_want != 0 && s_cur_gen == 0);
}

/* Learn: a send, a stop, or the waiter gave up */
static int ir_learn_should_stop(void) {
    return s_mode_stop || s_tx_active || s_learn_want != s_cur_gen;
}

/* Learn drain: as above, and the learn's deadline */
static int ir_learn_drain_should_stop(void) {
    return ir_learn_should_stop() || ir_rx_now_ms() >= s_cur_deadline;
}

static ir_capture_state_cb s_state_cb = NULL;
static void *s_state_user = NULL;

void ir_i2s_set_capture_state_listener(ir_capture_state_cb cb, void *user) {
    pthread_mutex_lock(&s_rx_lock);
    s_state_cb = cb;
    s_state_user = user;
    pthread_mutex_unlock(&s_rx_lock);
}

/* s_rx_lock must not be held */
static void ir_mode_notify(void) {
    pthread_mutex_lock(&s_rx_lock);
    ir_capture_state_cb cb = s_state_cb;
    void *user = s_state_user;
    pthread_mutex_unlock(&s_rx_lock);
    if (cb) cb(user);
}

/* Stores the receiver's problem ("" when fine); a change is reported only while the capture
 * mode is on (a thread started for a learn reports nothing) */
static void ir_mode_set_error(const char *msg) {
    if (!msg) msg = "";
    pthread_mutex_lock(&s_rx_lock);
    int changed = strncmp(s_mode_error, msg, sizeof(s_mode_error) - 1) != 0;
    snprintf(s_mode_error, sizeof(s_mode_error), "%s", msg);
    int on = s_events_on;
    pthread_mutex_unlock(&s_rx_lock);
    if (changed && on) ir_mode_notify();
}

/* Thread: arms a PENDING request (its deadline starts now) and wakes the waiter. Returns 1 when
 * one was armed; *drain tells whether to drain first. */
static int ir_learn_take(int *drain_out) {
    int took = 0;
    pthread_mutex_lock(&s_rx_lock);
    if (s_learn.state == IR_LEARN_PENDING && s_learn.gen == s_learn_want) {
        s_learn.state = IR_LEARN_ARMED;
        s_learn.deadline_ms = ir_rx_now_ms() + s_learn.timeout_ms;
        s_cur_gen = s_learn.gen;
        s_cur_deadline = s_learn.deadline_ms;
        took = 1;
    }
    int drain = s_learn.drain;
    unsigned ms = s_learn.timeout_ms;
    pthread_mutex_unlock(&s_rx_lock);
    *drain_out = drain;
    if (took) {
        ir_wake_signal(&s_learn_wake);
        fprintf(stderr, "[*] IR receiver: learn armed (%u ms%s)\n", ms, drain ? ", draining first" : "");
    }
    return took;
}

/* Thread: the result of the request being served (rc, and the raw string or the message in
 * s_learn_buf) into the waiter's buffer, if the waiter still waits for this request */
static void ir_learn_finish(int rc) {
    pthread_mutex_lock(&s_rx_lock);
    int delivered = 0;
    if (s_learn.state == IR_LEARN_ARMED && s_learn.gen == s_cur_gen && s_cur_gen != 0) {
        size_t n = strlen(s_learn_buf);
        if (n < s_learn.outlen) {
            memcpy(s_learn.out, s_learn_buf, n + 1);
            s_learn.rc = rc;
        } else {
            snprintf(s_learn.out, s_learn.outlen, "Captured signal too long for the output buffer");
            s_learn.rc = -1;
        }
        s_learn.state = IR_LEARN_DONE;
        s_learn_want = 0;
        delivered = 1;
    }
    pthread_mutex_unlock(&s_rx_lock);
    if (delivered) {
        ir_wake_signal(&s_learn_wake);
        fprintf(stderr, "[*] IR receiver: learn done (rc %d)\n", rc);
    }
    s_cur_gen = 0;
}

/* Thread, receiver DOWN: a learn asked meanwhile fails at once with the stored error */
static void ir_learn_fail_pending(void) {
    pthread_mutex_lock(&s_rx_lock);
    int failed = 0;
    if (s_learn.state == IR_LEARN_PENDING && s_learn.gen == s_learn_want) {
        snprintf(s_learn.out, s_learn.outlen, "%s", s_mode_error[0] ? s_mode_error : "IR receiver not available");
        s_learn.rc = s_rx_down_rc ? s_rx_down_rc : -7;
        s_learn.state = IR_LEARN_DONE;
        s_learn_want = 0;
        failed = 1;
    }
    pthread_mutex_unlock(&s_rx_lock);
    if (failed) ir_wake_signal(&s_learn_wake);
}

static void ir_rx_set_down(int rc) {
    pthread_mutex_lock(&s_rx_lock);
    s_rx_down = rc != 0;
    s_rx_down_rc = rc;
    pthread_mutex_unlock(&s_rx_lock);
}

/* Thread: sleeps 5 s before the receiver is opened again, failing learns asked meanwhile */
static void ir_rx_down_sleep(void) {
    for (int i = 0; i < 50 && !s_mode_stop; i++) {
        ir_learn_fail_pending();
        usleep(100000);
    }
    ir_learn_fail_pending();
}

static void ir_mode_run(void) {
    char out[8192];
    int first = 1;
    while (!s_mode_stop) {
        ir_rx_session_t s;
        char err[160] = {0};
        int orc = ir_rx_session_open(&s, err, sizeof(err));
        if (first) {
            pthread_mutex_lock(&s_rx_lock);
            s_mode_open_rc = orc;
            snprintf(s_mode_open_err, sizeof(s_mode_open_err), "%s", err);
            pthread_mutex_unlock(&s_rx_lock);
            ir_wake_signal(&s_mode_wake);
            first = 0;
            if (orc != 0) return;   /* the request that started the thread reports it */
        }
        if (orc != 0) {
            ir_mode_set_error(err);
            ir_rx_set_down(orc);
            fprintf(stderr, "[!] IR receiver: down (%s), reopening in 5 s\n", err);
            ir_rx_down_sleep();
            continue;
        }
        ir_mode_set_error("");
        ir_rx_set_down(0);
        fprintf(stderr, "[*] IR receiver: listening\n");
        int rc = 0;
        int drained = 1;      /* learn: the line was quiet after the request */
        int tx_lost = 0;      /* learn: a send overlapped a recording, which was not kept */
        while (!s_mode_stop) {
            /* a learn waiting to be armed, a learn given up, a learn past its deadline */
            int drain = 0;
            if (s_cur_gen == 0 && s_learn_want != 0 && ir_learn_take(&drain)) {
                drained = !drain;
                tx_lost = 0;
            }
            if (s_cur_gen != 0 && s_learn_want != s_cur_gen) {
                fprintf(stderr, "[*] IR receiver: learn given up by the waiter\n");
                s_cur_gen = 0;
            }
            if (s_cur_gen != 0 && ir_rx_now_ms() >= s_cur_deadline) {
                snprintf(s_learn_buf, sizeof(s_learn_buf), "%s", tx_lost
                         ? "No IR signal received: a press made while the Hub was sending IR was not kept; press the button again"
                         : "No IR signal received: timeout waiting for remote button press");
                ir_learn_finish(-5);
                continue;
            }
            unsigned tx_seen = s_tx_count;
            if (s_tx_active || ir_rx_now_ms() < s_rx_discard_until_ms) {
                if (!s_tx_active && s_rx_refreq) {
                    ioctl(s.fd, I2S_FREQ, I2S_FREQ_CAP);   /* the send left its own clock */
                    s_rx_refreq = 0;
                }
                ssize_t n = ir_rx_session_read(&s);   /* dropped: our own blaster */
                if (n == -7 || n < 0) { rc = (int)n; break; }
                if (n == 0) usleep(2000);
                drained = s_cur_gen == 0;   /* a press that overlapped the send is drained too */
                continue;
            }
            if (s_rx_refreq) {
                ioctl(s.fd, I2S_FREQ, I2S_FREQ_CAP);
                s_rx_refreq = 0;
            }
            uint32_t hz = 0;
            if (s_cur_gen != 0) {
                if (!drained) {   /* LEARN_DRAIN */
                    rc = ir_rx_wait_quiet(&s, ir_learn_drain_should_stop);
                    if (rc == -7 || rc == -1) break;
                    if (rc == 0) {
                        drained = 1;
                        fprintf(stderr, "[*] IR receiver: learn listening\n");
                    }
                    rc = 0;
                    continue;
                }
                int lit = 0;      /* LEARN_LISTEN */
                rc = ir_rx_record(&s, s_learn_buf, sizeof(s_learn_buf), &hz, s_cur_deadline,
                                  ir_learn_should_stop, 1, &lit);
                if (rc == -9 || ((rc == 0 || rc == -6) && s_tx_count != tx_seen)) {
                    /* a send overlapped the press: not kept, the learn goes on */
                    if (lit && (s_tx_active || s_tx_count != tx_seen)) {
                        tx_lost = 1;
                        drained = 0;
                        fprintf(stderr, "[*] IR receiver: a press during a send was not kept\n");
                    }
                    rc = 0;
                    continue;
                }
                if (rc == -5 && tx_lost) {
                    snprintf(s_learn_buf, sizeof(s_learn_buf), "%s",
                             "No IR signal received: a press made while the Hub was sending IR was not kept; press the button again");
                }
                ir_learn_finish(rc);
                if (rc == -7 || rc == -1 || rc == -4) break;
                if (rc == 0 || rc == -6) {
                    /* the rest of a held key is not an event */
                    rc = ir_rx_wait_quiet(&s, ir_mode_should_stop);
                    if (rc == -7 || rc == -1) break;
                }
                rc = 0;
                continue;
            }
            /* CAPTURE */
            rc = ir_rx_record(&s, out, sizeof(out), &hz, ir_rx_now_ms() + 1000, ir_mode_should_stop, 0, NULL);
            if (rc == 0) {
                /* the listener pair is replaced under the lock: take both together */
                pthread_mutex_lock(&s_rx_lock);
                ir_rx_signal_cb cb = s_events_on ? s_mode_cb : NULL;
                void *user = s_mode_user;
                pthread_mutex_unlock(&s_rx_lock);
                if (cb) cb(out, hz, user);
            }
            if (rc == 0 || rc == -6) {
                rc = ir_rx_wait_quiet(&s, ir_mode_should_stop);
            }
            if (rc == -7 || rc == -1 || rc == -4) break;
            rc = 0;   /* -5 (nothing yet) and -9 (a send, a learn or a stop) just go round */
        }
        ir_rx_session_close(&s);
        if (rc != 0 && !s_mode_stop) {
            const char *msg = rc == -7
                ? "IR receiver stopped delivering data (DMA stalled); reboot the Hub if it does not recover"
                : "IR receiver read failed";
            if (s_cur_gen != 0) {   /* the learn being served fails with it */
                snprintf(s_learn_buf, sizeof(s_learn_buf), "%s", rc == -7
                         ? "IR receiver stopped delivering data; try again, and reboot the Hub if it keeps failing"
                         : msg);
                ir_learn_finish(rc == -7 ? -7 : rc == -4 ? -4 : -1);
            }
            ir_mode_set_error(msg);
            ir_rx_set_down(rc == -7 ? -7 : -1);
            fprintf(stderr, "[!] IR receiver: down (%s), reopening in 5 s\n", msg);
            ir_rx_down_sleep();
        }
    }
    if (s_cur_gen != 0) {
        snprintf(s_learn_buf, sizeof(s_learn_buf), "IR capture stopped");
        ir_learn_finish(-9);
    }
    fprintf(stderr, "[*] IR receiver: stopped\n");
}

static void *ir_mode_thread(void *arg) {
    (void)arg;
    ir_mode_run();
    /* wake first, then the flag: once the flag is set the waiter closes the pipe */
    ir_wake_signal(&s_mode_wake);
    pthread_mutex_lock(&s_rx_lock);
    s_mode_exited = 1;
    pthread_mutex_unlock(&s_rx_lock);
    return NULL;
}

/* s_rx_lock held; returns with it held. Waits for the thread to end (a read returns within
 * ~10 ms, a stalled one within 3 s), then lets it go and closes the wake pipe. */
static void ir_mode_wait_exit_locked(pthread_t t) {
    int woke = 0;
    while (!s_mode_exited) {
        pthread_mutex_unlock(&s_rx_lock);
        /* the thread sends its last wake before it sets the flag, and must not touch the wake
         * once the flag is set: after a wake the flag follows at once, so look every 5 ms
         * instead of sleeping a full second (taken before the flag, that wake cost a stop of
         * the thread, the end of a learn among them, 1 s about one time in five) */
        if (ir_wake_wait(&s_mode_wake, woke ? 5 : 1000)) woke = 1;
        pthread_mutex_lock(&s_rx_lock);
    }
    pthread_detach(t);
    ir_wake_close(&s_mode_wake);
}

/* s_mode_set_lock and s_rx_lock held, the thread not running. Starts it and waits for its open:
 * 0, or the open's code (-2 no receiver, -3 setup, -4 memory or no thread, -7 a stalled session
 * has not closed) with a message in err. */
static int ir_thread_start_locked(char *err, size_t errlen) {
    s_mode_stop = 0;
    s_mode_open_rc = 1;
    s_mode_error[0] = '\0';
    s_rx_down = 0;
    s_rx_down_rc = 0;
    s_mode_exited = 0;
    s_cur_gen = 0;
    ir_wake_open(&s_mode_wake);
    pthread_attr_t mode_attr;
    pthread_attr_init(&mode_attr);
    pthread_attr_setstacksize(&mode_attr, 64 * 1024);
    int mode_th_rc = pthread_create(&s_mode_thread, &mode_attr, ir_mode_thread, NULL);
    pthread_attr_destroy(&mode_attr);
    if (mode_th_rc != 0) {
        ir_wake_close(&s_mode_wake);
        if (err) snprintf(err, errlen, "Could not start the capture thread");
        return -4;
    }
    while (s_mode_open_rc == 1) {
        pthread_mutex_unlock(&s_rx_lock);
        ir_wake_wait(&s_mode_wake, 1000);
        pthread_mutex_lock(&s_rx_lock);
    }
    int rc = s_mode_open_rc;
    if (rc != 0) {
        if (err) snprintf(err, errlen, "%s", s_mode_open_err);
        ir_mode_wait_exit_locked(s_mode_thread);   /* it ends right after reporting the error */
        return rc;
    }
    s_thread_on = 1;
    return 0;
}

/* s_mode_set_lock and s_rx_lock held. Stops the thread and waits for it. */
static void ir_thread_stop_locked(void) {
    if (!s_thread_on) return;
    s_mode_stop = 1;
    ir_mode_wait_exit_locked(s_mode_thread);
    s_thread_on = 0;
    s_mode_error[0] = '\0';
    s_rx_down = 0;
    s_rx_down_rc = 0;
}

/* Requests that start or stop the thread run one after the other (HTTP workers, the main loop,
 * shutdown, the end of a learn). A stop drops s_rx_lock while it waits for the thread: a start
 * asked meanwhile saw the thread still there and returned, then the stop marked it gone, and two
 * stops waited for the same thread. A holder can keep it for up to 3 s (a stalled read). */
static pthread_mutex_t s_mode_set_lock = PTHREAD_MUTEX_INITIALIZER;

static void ir_mode_set_lock(void) {
    pthread_mutex_lock(&s_mode_set_lock);
}

static int capture_mode_set(int enable, ir_rx_signal_cb cb, void *user, char *err, size_t errlen) {
    if (err && errlen) err[0] = '\0';
    pthread_mutex_lock(&s_rx_lock);
    if (!enable) {
        if (!s_events_on) {
            pthread_mutex_unlock(&s_rx_lock);
            return 0;
        }
        s_events_on = 0;
        /* during a learn the thread goes on and the learn stops it at its end: the caller (the
         * main loop) does not wait for the learn */
        if (!s_learn_busy) ir_thread_stop_locked();
        pthread_mutex_unlock(&s_rx_lock);
        ir_mode_notify();
        return 0;
    }
    s_mode_cb = cb;
    s_mode_user = user;
    if (s_events_on) {
        pthread_mutex_unlock(&s_rx_lock);
        return 0;
    }
    if (!s_thread_on) {
        int rc = ir_thread_start_locked(err, errlen);
        if (rc != 0) {
            pthread_mutex_unlock(&s_rx_lock);
            return rc;
        }
    }
    s_events_on = 1;   /* a thread already running for a learn goes on as the capture mode */
    pthread_mutex_unlock(&s_rx_lock);
    ir_mode_notify();
    return 0;
}

int ir_i2s_capture_mode_set(int enable, ir_rx_signal_cb cb, void *user, char *err, size_t errlen) {
    ir_mode_set_lock();
    int rc = capture_mode_set(enable, cb, user, err, errlen);
    pthread_mutex_unlock(&s_mode_set_lock);
    return rc;
}

int ir_i2s_capture_mode_enabled(void) {
    pthread_mutex_lock(&s_rx_lock);
    int on = s_events_on;
    pthread_mutex_unlock(&s_rx_lock);
    return on;
}

int ir_i2s_capture_mode_error(char *buf, size_t len) {
    pthread_mutex_lock(&s_rx_lock);
    int has = s_events_on && s_mode_error[0];
    if (buf && len) snprintf(buf, len, "%s", has ? s_mode_error : "");
    pthread_mutex_unlock(&s_rx_lock);
    return has;
}

void ir_i2s_capture_shutdown(void) {
    ir_mode_set_lock();
    pthread_mutex_lock(&s_rx_lock);
    s_rx_shutdown = 1;
    if (s_learn.state == IR_LEARN_PENDING || s_learn.state == IR_LEARN_ARMED) {
        snprintf(s_learn.out, s_learn.outlen, "The Hub is shutting down");
        s_learn.rc = -9;
        s_learn.state = IR_LEARN_DONE;
        s_learn_want = 0;
        ir_wake_signal(&s_learn_wake);
    }
    int was_on = s_events_on;
    s_events_on = 0;
    ir_thread_stop_locked();
    pthread_mutex_unlock(&s_rx_lock);
    pthread_mutex_unlock(&s_mode_set_lock);
    if (was_on) ir_mode_notify();
}

int ir_i2s_capture_ms(char *out, size_t outlen, unsigned int timeout_ms) {
    if (!out || outlen < 32) return -1;
    out[0] = '\0';
    if (timeout_ms == 0) timeout_ms = 5000;

    /* post the request, and start the thread for it when the capture mode is off */
    ir_mode_set_lock();
    pthread_mutex_lock(&s_rx_lock);
    if (s_rx_shutdown) {
        pthread_mutex_unlock(&s_rx_lock);
        pthread_mutex_unlock(&s_mode_set_lock);
        snprintf(out, outlen, "The Hub is shutting down");
        return -9;
    }
    if (s_learn_busy) {
        pthread_mutex_unlock(&s_rx_lock);
        pthread_mutex_unlock(&s_mode_set_lock);
        snprintf(out, outlen, "An IR capture is already running");
        return -EBUSY;
    }
    if (s_thread_on && s_rx_down) {   /* DOWN: fails at once with the stored error */
        int rc = s_rx_down_rc ? s_rx_down_rc : -7;
        snprintf(out, outlen, "%s", s_mode_error[0] ? s_mode_error : "IR receiver not available");
        pthread_mutex_unlock(&s_rx_lock);
        pthread_mutex_unlock(&s_mode_set_lock);
        return rc;
    }
    if (!s_learn_wake.open) ir_wake_open(&s_learn_wake);
    ir_wake_wait(&s_learn_wake, 0);   /* a stale wake of an earlier learn */
    if (++s_learn_gen == 0) s_learn_gen = 1;
    s_learn.state = IR_LEARN_PENDING;
    s_learn.gen = s_learn_gen;
    s_learn.timeout_ms = timeout_ms;
    s_learn.deadline_ms = 0;
    s_learn.drain = s_thread_on;   /* a fresh session has seen nothing from before the request */
    s_learn.out = out;
    s_learn.outlen = outlen;
    s_learn.rc = 0;
    s_learn_want = s_learn.gen;
    s_learn_busy = 1;
    if (!s_thread_on) {
        /* posted first: the new thread arms it before its first read */
        int rc = ir_thread_start_locked(out, outlen);
        if (rc != 0) {
            s_learn.state = IR_LEARN_IDLE;
            s_learn_want = 0;
            s_learn_busy = 0;
            pthread_mutex_unlock(&s_rx_lock);
            pthread_mutex_unlock(&s_mode_set_lock);
            return rc;
        }
    }
    pthread_mutex_unlock(&s_rx_lock);
    pthread_mutex_unlock(&s_mode_set_lock);

    /* wait: armed within IR_LEARN_ARM_MS, a result within the deadline + IR_LEARN_GRACE_MS */
    long long arm_by = ir_rx_now_ms() + IR_LEARN_ARM_MS;
    int rc;
    while (1) {
        pthread_mutex_lock(&s_rx_lock);
        if (s_learn.state == IR_LEARN_DONE) {
            rc = s_learn.rc;
            s_learn.state = IR_LEARN_IDLE;
            pthread_mutex_unlock(&s_rx_lock);
            break;
        }
        int armed = s_learn.state == IR_LEARN_ARMED;
        long long limit = armed ? s_learn.deadline_ms + IR_LEARN_GRACE_MS : arm_by;
        long long now = ir_rx_now_ms();
        if (now >= limit) {
            s_learn.state = IR_LEARN_IDLE;   /* from here on the thread leaves out alone */
            s_learn_want = 0;
            pthread_mutex_unlock(&s_rx_lock);
            snprintf(out, outlen, armed ? "IR receiver did not finish the capture; reboot the Hub if it keeps failing"
                                        : "IR receiver did not take the capture; reboot the Hub if it keeps failing");
            fprintf(stderr, "[!] IR receiver: learn %s\n", armed ? "result overdue" : "not armed");
            rc = -7;
            break;
        }
        pthread_mutex_unlock(&s_rx_lock);
        long long wait = limit - now;
        /* no wake is lost: one sent after the check above stays in the pipe */
        ir_wake_wait(&s_learn_wake, wait > 1000 ? 1000 : (int)wait);
    }

    /* the end of the learn: a thread the capture mode does not need stops */
    ir_mode_set_lock();
    pthread_mutex_lock(&s_rx_lock);
    s_learn_busy = 0;
    if (!s_events_on) ir_thread_stop_locked();
    pthread_mutex_unlock(&s_rx_lock);
    pthread_mutex_unlock(&s_mode_set_lock);
    return rc;
}

int ir_i2s_capture(char *out, size_t outlen, unsigned int timeout_sec) {
    if (timeout_sec == 0) timeout_sec = 5;
    return ir_i2s_capture_ms(out, outlen, timeout_sec * 1000u);
}

static inline int ir_rx_light(const uint8_t *raw_buf, size_t bit) {
    /* stock order: byte pairs swapped, inverted, MSB first */
    uint8_t byte = (uint8_t)~raw_buf[(bit / 8) ^ 1u];
    return (byte >> (7 - (bit % 8))) & 1;
}

static uint32_t ir_rx_us(size_t samples) {
    return (uint32_t)(((unsigned long long)samples * IR_RX_SAMPLE_NS + 500u) / 1000u);
}

int ir_i2s_decode_capture(const uint8_t *raw_buf, size_t raw_len, char *out, size_t outlen) {
    return ir_i2s_decode_capture_ex(raw_buf, raw_len, out, outlen, NULL);
}

int ir_i2s_decode_capture_ex(const uint8_t *raw_buf, size_t raw_len, char *out, size_t outlen, uint32_t *measured_hz) {
    return ir_rx_decode(raw_buf, raw_len, out, outlen, measured_hz, 0);
}

int ir_i2s_decode_capture_press(const uint8_t *raw_buf, size_t raw_len, char *out, size_t outlen, uint32_t *measured_hz) {
    return ir_rx_decode(raw_buf, raw_len, out, outlen, measured_hz, 1);
}

/* whole 0: one frame (the capture mode's events). whole 1: every frame of the press (the
 * learn), up to IR_RX_LEARN_MAX_TIMINGS. */
static int ir_rx_decode(const uint8_t *raw_buf, size_t raw_len, char *out, size_t outlen,
                        uint32_t *measured_hz, int whole) {
    if (measured_hz) *measured_hz = 0;
    if (!raw_buf || raw_len < 2 || !out || outlen < 32) return -1;
    out[0] = '\0';
    raw_len &= ~(size_t)1;   /* whole 16-bit samples */

    const size_t max_t = whole ? IR_RX_LEARN_MAX_TIMINGS : IR_RX_MAX_TIMINGS;
    uint32_t *t = (uint32_t *)malloc(max_t * sizeof(uint32_t));
    if (!t) {
        snprintf(out, outlen, "Out of memory allocating timing buffer");
        return -4;
    }

    /* Envelope: marks and spaces in samples, alternating, starting with a mark */
    size_t n = 0, bits = raw_len * 8;
    size_t burst_start = 0, last_light = 0;
    int in_signal = 0;
    unsigned long long period_sum = 0;
    unsigned long period_n = 0;
    size_t last_rise = 0, on_start = 0;
    unsigned long long on_sum = 0;
    unsigned long on_n = 0;
    int prev = 0;
    size_t i = 0;
    for (; i < bits && n + 2 < max_t; i++) {
        int v = ir_rx_light(raw_buf, i);
        if (v) {
            if (!in_signal) {
                in_signal = 1;
                burst_start = i;
            } else if (i - last_light - 1 > IR_RX_BURST_GAP) {
                t[n++] = (uint32_t)(last_light + 1 - burst_start);
                t[n++] = (uint32_t)(i - last_light - 1);
                burst_start = i;
            }
            if (!prev) {
                if (last_rise && i - last_rise <= IR_RX_MAX_PERIOD) {
                    period_sum += i - last_rise;
                    period_n++;
                }
                last_rise = i;
                on_start = i;
            }
            last_light = i;
        } else if (prev && i - on_start <= IR_RX_MAX_PERIOD) {
            on_sum += i - on_start;   /* one carrier pulse, light samples */
            on_n++;
        }
        prev = v;
    }
    if (!in_signal) {
        free(t);
        snprintf(out, outlen, "No IR signal received: timeout waiting for remote button press");
        return -5;
    }
    t[n++] = (uint32_t)(last_light + 1 - burst_start);
    /* the quiet tail after the last burst; none when the timing buffer filled up first */
    size_t tail = (i < bits) ? 0 : bits - last_light - 1;

    /* Frames end at a space of 20 ms or more. */
    size_t frame_samples = (size_t)((unsigned long long)IR_RX_FRAME_GAP_US * 1000u / IR_RX_SAMPLE_NS);
    size_t f_start = 0, f_end = n;   /* [f_start, f_end) timings, f_end at a mark */
    size_t first_gap = n;
    for (size_t k = 1; k < n; k += 2) {
        if (t[k] >= frame_samples) { first_gap = k; break; }
    }
    size_t second_gap = n;
    if (first_gap < n) {
        for (size_t k = first_gap + 2; k < n; k += 2) {
            if (t[k] >= frame_samples) { second_gap = k; break; }
        }
    }
    uint32_t gap_us = IR_RX_DEFAULT_GAP_US;
    if (whole) {
        /* Every frame of the press. A first frame shorter than the next one is a copy the
         * sensor cut; an NEC frame followed by its short repeat codes is longer and stays. */
        if (first_gap < n && first_gap < (second_gap < n ? second_gap : n) - (first_gap + 1))
            f_start = first_gap + 1;
        /* A recording that ended without quiet (a limit) cut its last frame: drop it when an
         * earlier frame stays. */
        size_t last_gap = n;
        for (size_t k = f_start + 1; k < n; k += 2) {
            if (t[k] >= frame_samples) last_gap = k;
        }
        if (tail < frame_samples && last_gap < n) f_end = last_gap;
        /* trailing space: the gap after the last frame kept, else the last gap inside, else a default */
        if (f_end < n) {
            gap_us = ir_rx_us(t[f_end]);
        } else {
            for (size_t k = f_start + 1; k < f_end; k += 2) {
                if (t[k] >= frame_samples) gap_us = ir_rx_us(t[k]);
            }
        }
    } else {
        /* Keep the first complete frame after a frame gap; with a single frame keep that one. */
        if (first_gap < n) {
            if (second_gap < n || tail >= frame_samples) {
                f_start = first_gap + 1;
                f_end = second_gap;
            } else {
                f_end = first_gap;
            }
        }
        /* trailing space: the measured frame gap, else a default */
        if (f_end < n) gap_us = ir_rx_us(t[f_end]);
        else if (first_gap < n) gap_us = ir_rx_us(t[first_gap]);
    }
    if (gap_us > IR_RX_MAX_GAP_US) gap_us = IR_RX_MAX_GAP_US;
    if (gap_us < IR_RX_FRAME_GAP_US) gap_us = IR_RX_FRAME_GAP_US;

    size_t pulses = f_end - f_start;   /* odd: mark, space, ..., mark */
    if (pulses < 3) {
        free(t);
        snprintf(out, outlen, "No valid IR signal detected (only %zu marks); hold the button closer to the Hub", (pulses + 1) / 2);
        return -6;
    }

    uint32_t carrier = 38000;
    uint32_t comp_us = 0;
    if (period_n >= 8) {
        unsigned long long hz = 1000000000ULL * period_n / (period_sum * IR_RX_SAMPLE_NS);
        if (hz >= 20000 && hz <= 60000) {
            carrier = (uint32_t)((hz + 50) / 100 * 100);
            if (measured_hz) *measured_hz = carrier;
        }
        /* A burst is measured from its first to its last light sample, so the
         * last carrier pulse's dark part counts as space: move it to the mark. */
        if (on_n >= 8) {
            unsigned long long per_ns = period_sum * IR_RX_SAMPLE_NS / period_n;
            unsigned long long on_ns = on_sum * IR_RX_SAMPLE_NS / on_n;
            if (per_ns > on_ns) comp_us = (uint32_t)((per_ns - on_ns + 500) / 1000);
            if (comp_us > 30) comp_us = 0;
        }
    }

    char *p = out;
    size_t rem = outlen;
    int w = snprintf(p, rem, "F%X", carrier);
    if (w < 0 || (size_t)w >= rem) { free(t); return -1; }
    p += w; rem -= (size_t)w;
    for (size_t k = f_start; k <= f_end && k < n + 1; k++) {
        uint32_t us = (k == f_end) ? gap_us : ir_rx_us(t[k]);
        char kind = ((k - f_start) % 2 == 0) ? 'P' : 'S';
        if (kind == 'P') us += comp_us;
        else if (k != f_end && us > comp_us) us -= comp_us;
        w = snprintf(p, rem, "%c%X", kind, us);
        if (w < 0 || (size_t)w >= rem) {
            free(t);
            snprintf(out, outlen, "Captured signal too long for the output buffer");
            return -1;
        }
        p += w; rem -= (size_t)w;
    }
    free(t);
    return 0;
}
