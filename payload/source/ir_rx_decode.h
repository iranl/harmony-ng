#ifndef HARMONY_IR_RX_DECODE_H
#define HARMONY_IR_RX_DECODE_H

/*
 * The IR receive decoder: a recording of the IR sensor's raw output, one bit per sample, carrier
 * included, becomes a Harmony raw string (F<carrier hex>P<mark us hex>S<space us hex>...).
 * Shared by the Hub's receiver (ir_i2s.c, 1.5 us samples) and a screen remote's (the ALSA
 * capture of the Linux 6.18 remotes, remote_ir_rx.c), whose sample period may differ.
 * Header-only (static functions): every program that builds ir_i2s.c gets it without another
 * source file.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    uint32_t sample_ns; /* one bit of the recording */
    uint8_t swap16;     /* the two bytes of every 16-bit sample swapped (the Hub's stock order) */
    uint8_t invert;     /* a 0 bit is light (the sensor's output is active low) */
} ir_rx_format_t;

#define IR_RX_BURST_GAP_NS   90000u   /* no light for 90 us ends a carrier burst */
#define IR_RX_MAX_PERIOD_NS  42000u   /* carrier periods up to 42 us (24 kHz); longer = a missed pulse */
#define IR_RX_FRAME_GAP_US   20000u   /* a space this long ends a frame */
#define IR_RX_DEFAULT_GAP_US 40000u   /* trailing space when the next frame was not seen */
#define IR_RX_MAX_GAP_US     100000u
#define IR_RX_MAX_TIMINGS    600u
#define IR_RX_LEARN_MAX_TIMINGS 2046u /* stock: 1023 mark/space pairs */

static inline int ir_rx_light(const ir_rx_format_t *fmt, const uint8_t *raw_buf, size_t bit) {
    /* MSB first; the Hub's stock order: byte pairs swapped, inverted */
    uint8_t byte = raw_buf[fmt->swap16 ? (bit / 8) ^ 1u : bit / 8];
    if (fmt->invert) byte = (uint8_t)~byte;
    return (byte >> (7 - (bit % 8))) & 1;
}

static inline uint32_t ir_rx_us(uint32_t sample_ns, size_t samples) {
    return (uint32_t)(((unsigned long long)samples * sample_ns + 500u) / 1000u);
}

/* Decodes raw_len bytes recorded in fmt. Returns 0 (out holds the raw string, *measured_hz the
 * measured carrier or 0), -5 no light, -6 too few marks, -1 bad arguments or out too short, -4
 * memory; out then holds a message.
 * whole 0: one frame (the capture mode's events). whole 1: every frame of the press (the
 * learn), up to IR_RX_LEARN_MAX_TIMINGS. */
static int ir_rx_decode_bits(const ir_rx_format_t *fmt, const uint8_t *raw_buf, size_t raw_len, char *out,
                             size_t outlen, uint32_t *measured_hz, int whole) {
    const uint32_t sample_ns = fmt && fmt->sample_ns ? fmt->sample_ns : 1500u;
    const size_t burst_gap = IR_RX_BURST_GAP_NS / sample_ns;
    const size_t max_period = IR_RX_MAX_PERIOD_NS / sample_ns;
    if (measured_hz) *measured_hz = 0;
    if (!fmt || !raw_buf || raw_len < 2 || !out || outlen < 32) return -1;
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
        int v = ir_rx_light(fmt, raw_buf, i);
        if (v) {
            if (!in_signal) {
                in_signal = 1;
                burst_start = i;
            } else if (i - last_light - 1 > burst_gap) {
                t[n++] = (uint32_t)(last_light + 1 - burst_start);
                t[n++] = (uint32_t)(i - last_light - 1);
                burst_start = i;
            }
            if (!prev) {
                if (last_rise && i - last_rise <= max_period) {
                    period_sum += i - last_rise;
                    period_n++;
                }
                last_rise = i;
                on_start = i;
            }
            last_light = i;
        } else if (prev && i - on_start <= max_period) {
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
    size_t frame_samples = (size_t)((unsigned long long)IR_RX_FRAME_GAP_US * 1000u / sample_ns);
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
            gap_us = ir_rx_us(sample_ns, t[f_end]);
        } else {
            for (size_t k = f_start + 1; k < f_end; k += 2) {
                if (t[k] >= frame_samples) gap_us = ir_rx_us(sample_ns, t[k]);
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
        if (f_end < n) gap_us = ir_rx_us(sample_ns, t[f_end]);
        else if (first_gap < n) gap_us = ir_rx_us(sample_ns, t[first_gap]);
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
        unsigned long long hz = 1000000000ULL * period_n / (period_sum * sample_ns);
        if (hz >= 20000 && hz <= 60000) {
            carrier = (uint32_t)((hz + 50) / 100 * 100);
            if (measured_hz) *measured_hz = carrier;
        }
        /* A burst is measured from its first to its last light sample, so the
         * last carrier pulse's dark part counts as space: move it to the mark. */
        if (on_n >= 8) {
            unsigned long long per_ns = period_sum * sample_ns / period_n;
            unsigned long long on_ns = on_sum * sample_ns / on_n;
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
        uint32_t us = (k == f_end) ? gap_us : ir_rx_us(sample_ns, t[k]);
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

#endif /* HARMONY_IR_RX_DECODE_H */
