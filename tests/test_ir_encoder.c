/* IR keycode encoder regression test.
 *
 * Expected waveforms are built from the protocol definitions in a stock Harmony
 * Hub's /data/resources/ProtocolList.json (copied below), not from the encoder.
 *
 * Build: cc -Ipayload/source tests/test_ir_encoder.c payload/source/ir_encoder.c -o /tmp/test_ir_encoder && /tmp/test_ir_encoder
 */
#include "ir_encoder.h"
#include "ir_i2s.h"
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>

/* Durations: positive = mark (carrier on), negative = space */
typedef struct {
    int header[14];
    int bits;
    int zero[2]; /* atoms for a 0 bit */
    int one[2];  /* atoms for a 1 bit */
    int trailer[2];
    int total;   /* frame length from the start of the segment, 0 = unpadded */
} segment_t;

static const segment_t RC5 = { { 889 }, 13, { 889, -889 }, { -889, 889 }, { 0 }, 113792 };
static const segment_t RC5EX = { { 900 }, 7, { 900, -900 }, { -900, 900 }, { -3515 }, 0 };
static const segment_t RC5EX_1 = { { 0 }, 12, { 900, -900 }, { -900, 900 }, { 0 }, 95700 };
static const segment_t SONY = { { 2400 }, 0, { -600, 600 }, { -600, 1200 }, { 0 }, 45000 };
static const segment_t CAMBRIDGE = { { 9025, -4750 }, 32, { 525, -1740 }, { 525, -610 }, { 525, -41360 }, 0 };
static const segment_t SAMSUNG16 = { { 4500, -4480 }, 16, { 495, -500 }, { 495, -1495 }, { 495, -4495 }, 0 };
static const segment_t SAMSUNG20 = { { 0 }, 20, { 495, -500 }, { 495, -1495 }, { 495, -57500 }, 0 };
static const segment_t TOSHIBA = { { 8990, -4490 }, 32, { 568, -552 }, { 568, -1662 }, { 568 }, 107870 };
static const segment_t TOSHIBA_REPEAT = { { 8990, -2230 }, 0, { 0 }, { 0 }, { 568, -96077 }, 0 };
static const segment_t CAMBRIDGE_REPEAT = { { 9025, -2283 }, 0, { 0 }, { 0 }, { 525, -95419 }, 0 };
static const segment_t SAITEK = { { 1874, -520 }, 11, { -525, 0 }, { 460, 0 }, { -809, 0 }, 0 };
static const segment_t SKY = { { 2650, -910, 430, -460, 430, -460, 430, -890, 430, -890, 875 }, 28,
                               { 430, -460 }, { -460, 430 }, { 0 }, 150500 };
static const segment_t MS30 = { { 2632, -900, 441, -443, 441, -439, 441, -887, 441, -879, 1323, -889, 441 }, 30,
                                { 441, -446 }, { -446, 441 }, { 0 }, 105850 };
static const segment_t MS29 = { { 2794, -268, 294, -317, 294, -317, 294, -317, 611, -294 }, 29,
                                { -317, 294 }, { 294, -317 }, { -11000 }, 0 };
/* Sharp 48 Bit 2 (the table; the same timings as its old hand-written encoder) */
static const segment_t SHARP48_2 = { { 3364, -1682 }, 48, { 408, -431 }, { 408, -1272 }, { 408, -73611 }, 0 };
static const segment_t LOGITECH24 = { { 4000, -4500 }, 24, { 400, -1000 }, { 400, -500 }, { 400, -50000 }, 0 };

typedef struct {
    int d[256];
    int n;
} wave_t;

static int wave_sum(const wave_t *w) {
    int sum = 0;
    for (int i = 0; i < w->n; i++) sum += abs(w->d[i]);
    return sum;
}

/* Appends a duration, merging same-level neighbours and dropping leading idle space */
static void wave_add(wave_t *w, int d) {
    if (d == 0 || (w->n == 0 && d < 0)) return;
    if (w->n > 0 && (w->d[w->n - 1] > 0) == (d > 0)) {
        w->d[w->n - 1] += d;
    } else {
        w->d[w->n++] = d;
    }
}

static void wave_add_segment(wave_t *w, const segment_t *s, int bits, uint64_t value) {
    int start = wave_sum(w);
    for (int i = 0; i < (int)(sizeof(s->header) / sizeof(s->header[0])); i++) wave_add(w, s->header[i]);
    for (int b = bits - 1; b >= 0; b--) {
        const int *atoms = ((value >> b) & 1) ? s->one : s->zero;
        wave_add(w, atoms[0]);
        wave_add(w, atoms[1]);
    }
    for (int i = 0; i < 2; i++) wave_add(w, s->trailer[i]);
    if (s->total) wave_add(w, -(s->total - (wave_sum(w) - start)));
}

/* Reads the HAL sequence whose offset is at byte `slot` of the encoded blob */
static wave_t decode_sequence(const uint8_t *b, int slot) {
    wave_t w = { { 0 }, 0 };
    size_t loc = ((size_t)b[slot] << 8) | b[slot + 1];
    size_t words = ((size_t)b[loc] << 8) | b[loc + 1];
    for (size_t i = 0; i < words; i++) {
        uint16_t word = ((uint16_t)b[loc + 2 + 2 * i] << 8) | b[loc + 3 + 2 * i];
        int us = word & 0x7FFF;
        wave_add(&w, (word & 0x8000) ? us : -us);
    }
    return w;
}

static void expect_wave(const char *what, const wave_t *got, const wave_t *want) {
    int same = got->n == want->n;
    for (int i = 0; same && i < want->n; i++) same = got->d[i] == want->d[i];
    if (!same) {
        printf("FAIL %s\n  got: ", what);
        for (int i = 0; i < got->n; i++) printf(" %d", got->d[i]);
        printf("\n want:");
        for (int i = 0; i < want->n; i++) printf(" %d", want->d[i]);
        printf("\n");
        exit(1);
    }
}

static void check(const char *keycode, uint32_t carrier_hz, const wave_t *start, const wave_t *repeat) {
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode(keycode, 0, &buf, &len) == 0);
    uint32_t period_ns = ((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 8) | buf[4];
    assert(period_ns == 1000000000u / carrier_hz);
    wave_t got_start = decode_sequence(buf, 10);
    wave_t got_repeat = decode_sequence(buf, 12);
    expect_wave(keycode, &got_start, start);
    expect_wave(keycode, &got_repeat, repeat ? repeat : start);
    printf("ok %s\n", keycode);
    ir_free_encoded(buf);
}

static void check_frames(const char *keycode, uint32_t carrier_hz, const segment_t *s, int bits,
                         uint64_t value, int frames) {
    wave_t w = { { 0 }, 0 };
    for (int f = 0; f < frames; f++) wave_add_segment(&w, s, bits, value);
    check(keycode, carrier_hz, &w, NULL);
}

/* One frame of `value`, encoded with the RC5 toggle bit the caller gives */
static void check_toggle(const char *keycode, uint32_t carrier_hz, const segment_t *s, int bits,
                         int rc5_toggle, unsigned long value) {
    wave_t want = { { 0 }, 0 };
    wave_add_segment(&want, s, bits, value);
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode_toggle(keycode, 0, rc5_toggle, &buf, &len) == 0);
    assert((((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 8) | buf[4]) == 1000000000u / carrier_hz);
    wave_t got_start = decode_sequence(buf, 10);
    wave_t got_repeat = decode_sequence(buf, 12);
    expect_wave(keycode, &got_start, &want);
    expect_wave(keycode, &got_repeat, &want);
    printf("ok %s toggle %d\n", keycode, rc5_toggle);
    ir_free_encoded(buf);
}

/* A press sends `frames` frames; while the key is held one frame repeats (no code here uses it
 * since Sony became one frame; kept for codes that build their start that way) */
__attribute__((unused))
static void check_frames_repeat_one(const char *keycode, uint32_t carrier_hz, const segment_t *s, int bits,
                                    unsigned long value, int frames) {
    wave_t w = { { 0 }, 0 }, one = { { 0 }, 0 };
    for (int f = 0; f < frames; f++) wave_add_segment(&w, s, bits, value);
    wave_add_segment(&one, s, bits, value);
    check(keycode, carrier_hz, &w, &one);
}

static void check_rc5ex(const char *keycode, unsigned long address, unsigned long command) {
    wave_t w = { { 0 }, 0 };
    wave_add_segment(&w, &RC5EX, 7, address);
    wave_add_segment(&w, &RC5EX_1, 12, command);
    check(keycode, 36000, &w, NULL);
}

/* Repeat parts a press of keycode sends after its start part, for the device count n */
static int press_parts(const char *keycode, int n) {
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode(keycode, 0, &buf, &len) == 0);
    int parts = ir_press_repeat_parts(keycode, buf, len, n);
    ir_free_encoded(buf);
    return parts;
}

static void expect_parts(const char *keycode, int n, int want) {
    int got = press_parts(keycode, n);
    if (got != want) {
        printf("FAIL press of %s with pressMinRepeats %d: %d repeat part(s), want %d\n", keycode, n, got, want);
        exit(1);
    }
    printf("ok press of %s with pressMinRepeats %d: start + %d\n", keycode, n, got);
}

/* Whether keycode's blob has a repeat part, and whether its held press at n waits for a hold */
static void expect_repeat_part(const char *keycode, int has_repeat, int n, int waits) {
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode(keycode, 0, &buf, &len) == 0);
    int got_repeat = ir_blob_has_repeat_part(buf, len);
    int got_waits = ir_press_waits_for_hold(keycode, buf, len, n);
    ir_free_encoded(buf);
    if (got_repeat != has_repeat || got_waits != waits) {
        printf("FAIL %s at pressMinRepeats %d: repeat part %d (want %d), waits for a hold %d (want %d)\n",
               keycode, n, got_repeat, has_repeat, got_waits, waits);
        exit(1);
    }
    printf("ok %s at pressMinRepeats %d: repeat part %d, waits for a hold %d\n", keycode, n, got_repeat, got_waits);
}

/* Frames per press, as a stock Hub sends them (irmanager.lua generateFromKeyCode, hal) */
static void press_parts_checks(void) {
    /* empty start group: the frame is the repeat part, a press sends it max(N, 1) times */
    const char *tv = "G:GoVideoO1 32 Bit:()(0x0707FD02)():3";
    expect_parts(tv, 1, 0);
    expect_parts(tv, 0, 0);
    expect_parts(tv, -1, 2);   /* not set: 3, like stock for an account without the value */
    expect_parts(tv, 3, 2);
    expect_parts(tv, 20, 19);
    expect_parts(tv, 50, 19);  /* at most 20 */
    expect_parts("G:Samsung 16 and 20 Bit:()(0x0CF0_1x00EF1)():3", 0, 0);
    /* a start and a separate repeat sequence: the frame, then N repeat codes */
    const char *xbox = "G:Toshiba 32 Bit:(0x011B946B)(Repeat)():3";
    expect_parts(xbox, 1, 1);
    expect_parts(xbox, 0, 0);
    expect_parts(xbox, -1, 3);
    expect_parts("G:Cambridge 32 Bit Dual:(0x881E057F_0x881E5F7F)(Repeat)():3", 2, 2);
    /* Sony: at least 3 frames per press, the keycode's ":5" does not count */
    expect_parts("G:Sony 12 Bit:()(0x481)():5", 1, 2);
    expect_parts("G:Sony 12 Bit:()(0x481)():5", 0, 2);
    expect_parts("G:Sony 12 Bit:()(0x481)():5", 5, 4);
    /* Sony with a start and a repeat group: the frame, then max(N, 2) repeat parts, as a
     * Pronto with both sequences (3 frames at N = 0 to 2, 4 at N = 3) */
    const char *sony_both = "G:Sony 12 Bit:(0xA90)(0xA90)():3";
    expect_parts(sony_both, 0, 2);
    expect_parts(sony_both, 1, 2);
    expect_parts(sony_both, 3, 3);
    expect_parts(sony_both, -1, 3);
    expect_parts(sony_both, 4, 4);
    /* a learned code goes out once whatever the count */
    expect_parts("F9470P2328S1194P230S230P230S668", 3, 0);
    expect_parts("F9470P2328S1194P230S230P230S668", 20, 0);
    /* Pronto: a repeat sequence only counts as an empty start group; once + repeat as a start
     * and a repeat sequence */
    const char *pronto_rep = "0000 006D 0000 0002 0157 0056 0016 0E6C";
    expect_parts(pronto_rep, 3, 2);
    expect_parts(pronto_rep, 1, 0);
    const char *pronto_both = "0000 006D 0002 0002 0157 00AB 0016 0E6C 0157 0056 0016 0E6C";
    expect_parts(pronto_both, 1, 1);
    expect_parts(pronto_both, 0, 0);
    /* no repeat sequence (a Pronto once sequence only, the code in the start group alone): the
     * repeat location stays 0, the press is the frame alone whatever N (Sony: its three), and a
     * held key waits for a hold whatever N (Sony repeats from the press) */
    const char *pronto_once = "0000 006D 0002 0000 0157 00AB 0016 0E6C";
    const char *kc_once = "G:GoVideoO1 32 Bit:(0x0707FD02)()():3";
    const char *sony_once = "G:Sony 12 Bit:(0x481)()():3";
    expect_parts(pronto_once, -1, 0);
    expect_parts(pronto_once, 3, 0);
    expect_parts(kc_once, -1, 0);
    expect_parts(kc_once, 0, 0);
    expect_parts(kc_once, 20, 0);
    expect_parts(sony_once, 0, 2);
    expect_parts(sony_once, 5, 2);
    expect_repeat_part(pronto_once, 0, 3, 1);
    expect_repeat_part(kc_once, 0, 3, 1);
    expect_repeat_part(sony_once, 0, 3, 0);
    /* with a repeat part: the wait is for N 0 only; a learned code always waits */
    expect_repeat_part(pronto_rep, 1, 3, 0);
    expect_repeat_part(pronto_both, 1, 0, 1);
    expect_repeat_part(tv, 1, -1, 0);
    expect_repeat_part(tv, 1, 0, 1);
    expect_repeat_part(xbox, 1, 1, 0);
    expect_repeat_part("G:Sony 12 Bit:()(0x481)():5", 1, 0, 0);
    expect_repeat_part("F9470P2328S1194P230S230P230S668", 1, 3, 1);
    assert(ir_blob_has_repeat_part(NULL, 0) == 0);
    assert(ir_press_waits_for_hold(kc_once, NULL, 0, 3) == 0); /* blob not known: N decides */
    /* timings given as they are (no keycode): once */
    uint8_t *buf = NULL;
    size_t len = 0;
    uint32_t raw[4] = { 9000, 4500, 560, 40000 };
    assert(ir_encode_raw(38000, raw, 4, 1, &buf, &len) == 0);
    assert(ir_press_repeat_parts(NULL, buf, len, 3) == 0);
    ir_free_encoded(buf);
}

/* A generic segment renderer for the table-driven protocols, built straight from the
 * archive protocol definitions (not the encoder). `stride`/`mask` cover every encoding:
 * one bit per symbol (stride 1, mask 1), a quad digit (stride 4, mask 3, value & 3), or a
 * hex nibble (stride 4, mask 15). Symbols are emitted most-significant first. */
typedef struct {
    const int *hdr; int hlen;
    const int *enc[16]; int enclen[16];
    const int *trl; int tlen;
    int nsym; int stride; int mask; int total;
} gseg;

/* The HAL writer appends a 40 ms idle space when a sequence ends on a mark, so the line
 * returns to idle (ir_encoder.c bb_append_sequence). Mirror that on the expected wave. */
static void seal(wave_t *w) {
    if (w->n > 0 && w->d[w->n - 1] > 0) wave_add(w, -40000);
}

static void gadd(wave_t *w, const gseg *s, uint64_t v) {
    int start = wave_sum(w);
    for (int i = 0; i < s->hlen; i++) wave_add(w, s->hdr[i]);
    for (int k = s->nsym - 1; k >= 0; k--) {
        int sv = (int)((v >> (k * s->stride)) & s->mask);
        for (int j = 0; j < s->enclen[sv]; j++) wave_add(w, s->enc[sv][j]);
    }
    for (int i = 0; i < s->tlen; i++) wave_add(w, s->trl[i]);
    if (s->total) wave_add(w, -(s->total - (wave_sum(w) - start)));
}

/* Encodes keycode and checks the start (byte 10), repeat (12) and finish (14) HAL
 * sequences. A NULL want_repeat means the repeat must equal the start; a NULL want_finish
 * means there must be no finish sequence (header bytes 14-15 are zero). toggle: the toggle
 * bit of this press. */
static void check3t(const char *keycode, int toggle, uint32_t carrier_hz, const wave_t *want_start,
                    const wave_t *want_repeat, const wave_t *want_finish) {
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode_toggle(keycode, 0, toggle, &buf, &len) == 0);
    uint32_t period_ns = ((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 8) | buf[4];
    assert(period_ns == 1000000000u / carrier_hz);
    wave_t got_start = decode_sequence(buf, 10);
    wave_t got_repeat = decode_sequence(buf, 12);
    expect_wave(keycode, &got_start, want_start);
    expect_wave(keycode, &got_repeat, want_repeat ? want_repeat : want_start);
    if (want_finish) {
        wave_t got_finish = decode_sequence(buf, 14);
        expect_wave(keycode, &got_finish, want_finish);
    } else {
        assert(buf[14] == 0 && buf[15] == 0);
    }
    printf("ok %s toggle %d\n", keycode, toggle);
    ir_free_encoded(buf);
}

static void check3(const char *keycode, uint32_t carrier_hz, const wave_t *want_start,
                   const wave_t *want_repeat, const wave_t *want_finish) {
    check3t(keycode, 0, carrier_hz, want_start, want_repeat, want_finish);
}

/* Real archive keycodes covering the table-driven encoding classes: a finish group, a
 * quad (EncodingType 2) protocol, a leading CodeSegment with per-segment ids, and a
 * dual-frame protocol that repeats one segment id twice. */
static void table_proto_checks(void) {
    /* Microsoft 36 Bit (Xbox): repeat frame then a distinct finish frame (segment "1"). */
    static const int ms36_hdr[] = { 2795, -270, 303 };
    static const int ms36_0[] = { -310, 303 }, ms36_1[] = { 303, -310 };
    static const int ms36_trl[] = { -74500 };
    gseg ms36 = { ms36_hdr, 3, { ms36_0, ms36_1 }, { 2, 2 }, ms36_trl, 1, 36, 1, 1, 0 };
    gseg ms36f = { ms36_hdr, 3, { ms36_0, ms36_1 }, { 2, 2 }, NULL, 0, 36, 1, 1, 0 };
    wave_t r = { { 0 }, 0 }, f = { { 0 }, 0 };
    gadd(&r, &ms36, 0x416002002ULL);
    gadd(&f, &ms36f, 0x400000000ULL);
    seal(&r); seal(&f);
    check3("G:Microsoft 36 Bit:()(0x416002002)(1x400000000):3", 36000, &r, &r, &f);

    /* MicrosoftV2 29 Bit: defines a finish segment, but this keycode's finish group is
     * empty, so no finish frame is sent. */
    static const int msv2_hdr[] = { 2794, -268, 294, -317, 294, -317, 294, -317, 611, -294 };
    static const int msv2_0[] = { -317, 294 }, msv2_1[] = { 294, -317 };
    static const int msv2_trl[] = { -75838 };
    gseg msv2 = { msv2_hdr, 10, { msv2_0, msv2_1 }, { 2, 2 }, msv2_trl, 1, 29, 1, 1, 0 };
    wave_t v = { { 0 }, 0 };
    gadd(&v, &msv2, 0x00A0005AULL);
    seal(&v);
    check3("G:MicrosoftV2 29 Bit:()(0x00A0005A)():3", 36000, &v, &v, NULL);

    /* Russound 9 Bit Quad: EncodingType 2, one hex digit per 2-bit symbol. The start
     * segment (long lead) and repeat segment (short lead) differ only in the header. */
    static const int rus_h0[] = { 5996 }, rus_h1[] = { 3002 }, rus_trl[] = { -30035 };
    static const int q0[] = { -1210, 595 }, q1[] = { -1210, 1180 }, q2[] = { -608, 595 }, q3[] = { -608, 1180 };
    gseg rus0 = { rus_h0, 1, { q0, q1, q2, q3 }, { 2, 2, 2, 2 }, rus_trl, 1, 9, 4, 3, 0 };
    gseg rus1 = { rus_h1, 1, { q0, q1, q2, q3 }, { 2, 2, 2, 2 }, rus_trl, 1, 9, 4, 3, 0 };
    wave_t rs = { { 0 }, 0 }, rr = { { 0 }, 0 };
    gadd(&rs, &rus0, 0x102202012ULL);
    gadd(&rr, &rus1, 0x102202012ULL);
    seal(&rs); seal(&rr);
    check3("G:Russound 9 Bit Quad:(0x102202012)(1x102202012)():3", 37772, &rs, &rr, NULL);

    /* Daewoo 16 Bit: a leading CodeSegment ("Start") then two IR segments ids 0 and 1.
     * The bare "Start" token must not be fed to an IR segment (segment-id mapping). */
    static const int dw_lead[] = { 8000, -4000 };
    static const int dw0[] = { 500, -1500 }, dw1[] = { 500, -520 };
    static const int dw_trl0[] = { 500, -4000 }, dw_trl1[] = { 500 };
    gseg dwa = { NULL, 0, { dw0, dw1 }, { 2, 2 }, dw_trl0, 2, 8, 1, 1, 0 };
    gseg dwb = { NULL, 0, { dw0, dw1 }, { 2, 2 }, dw_trl1, 1, 8, 1, 1, 33500 };
    wave_t dw = { { 0 }, 0 };
    for (int i = 0; i < 2; i++) wave_add(&dw, dw_lead[i]);
    gadd(&dw, &dwa, 0xBF);
    gadd(&dw, &dwb, 0x6F);
    seal(&dw);
    check3("G:Daewoo 16 Bit:()(Start_0xBF_1x6F):3", 38000, &dw, &dw, NULL);

    /* Denon 12 Bit: a dual-frame protocol that lists segment id 0 twice; the two tokens
     * ("0x..._0x...") must map to the two frames in order, not both to the first. */
    static const int dn_hdr[] = { 264 };
    static const int dn0[] = { -801, 257 }, dn1[] = { -1859, 257 };
    gseg dn = { dn_hdr, 1, { dn0, dn1 }, { 2, 2 }, NULL, 0, 12, 1, 1, 50786 };
    wave_t dnw = { { 0 }, 0 };
    gadd(&dnw, &dn, 0xE72);
    gadd(&dnw, &dn, 0xF8D);
    seal(&dnw);
    check3("G:Denon 12 Bit:()(0xE72_0xF8D):3", 36017, &dnw, &dnw, NULL);

    /* Thomson 12 Bit Toggle: ToggleBit 4 (counted from the first bit sent, so value bit 7)
     * is overwritten with the press's toggle, whatever the keycode stores there. */
    static const int th0[] = { 470, -2040 }, th1[] = { 470, -4570 }, th_trl[] = { 470 };
    gseg th = { NULL, 0, { th0, th1 }, { 2, 2 }, th_trl, 1, 12, 1, 1, 80000 };
    wave_t t0 = { { 0 }, 0 }, t1 = { { 0 }, 0 };
    gadd(&t0, &th, 0xA00);
    gadd(&t1, &th, 0xA8E);
    seal(&t0); seal(&t1);
    check3t("G:Thomson 12 Bit Toggle:()(0xA80)():3", 0, 34000, &t0, &t0, NULL);
    check3t("G:Thomson 12 Bit Toggle:()(0xA0E)():3", 1, 34000, &t1, &t1, NULL);
    assert(ir_keycode_has_toggle("G:Thomson 12 Bit Toggle:()(0xA0E)():3") == 1);
    assert(ir_keycode_has_toggle("G:Microsoft 30 Bit:()(0x20004123)():3") == 1);
    assert(ir_keycode_has_toggle("G:Microsoft 29 Bit:()(0x15555555)():3") == 0);
    assert(ir_keycode_has_toggle("G:Daewoo 16 Bit:()(Start_0xBF_1x6F):3") == 0);

    /* Toshiba 32 Bit 2 has its own timings (4630 us lead, a fixed repeat code),
     * distinct from the base Toshiba 32 Bit protocol. */
    static const int ts_hdr[] = { 4630, -4500 }, ts0[] = { 550, -600 }, ts1[] = { 550, -1700 };
    static const int ts_trl[] = { 550, -40000 };
    static const int ts_rep[] = { 4600, -4500, 630, -1650, 630, -97800 };
    gseg ts = { ts_hdr, 2, { ts0, ts1 }, { 2, 2 }, ts_trl, 2, 32, 1, 1, 0 };
    wave_t tss = { { 0 }, 0 }, tsr = { { 0 }, 0 };
    gadd(&tss, &ts, 0x2525E01F);
    for (int i = 0; i < 6; i++) wave_add(&tsr, ts_rep[i]);
    check3("G:Toshiba 32 Bit 2:(0x2525E01F)(Repeat)():3", 38000, &tss, &tsr, NULL);

    /* Variants the hand-written Sony and NEC encoders used to take (and refuse, for more
     * than 32 bits) now encode from the table */
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode("G:Sony HF 40 Bit:()(0x00005CE2BE)():3", 0, &buf, &len) == 0);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_harmony_keycode("G:NEC 48 Bit:(0x1897827D00FF)(Repeat)():3", 0, &buf, &len) == 0);
    ir_free_encoded(buf);
}

/* The words of the HAL sequence at header `slot`, unmerged (+ mark, - space, in us) */
static int raw_sequence(const uint8_t *b, int slot, int *out, int max) {
    size_t loc = ((size_t)b[slot] << 8) | b[slot + 1];
    if (!loc) return 0;
    int words = ((int)b[loc] << 8) | b[loc + 1];
    for (int i = 0; i < words && i < max; i++) {
        uint16_t w = ((uint16_t)b[loc + 2 + 2 * i] << 8) | b[loc + 3 + 2 * i];
        out[i] = (w & 0x8000) ? (int)(w & 0x7FFF) : -(int)(w & 0x7FFF);
    }
    return words < max ? words : max;
}

static uint8_t *encode_ok(const char *keycode, size_t *len) {
    uint8_t *buf = NULL;
    if (ir_encode_harmony_keycode(keycode, 0, &buf, len) != 0) {
        printf("FAIL %s: not encoded\n", keycode);
        exit(1);
    }
    return buf;
}

/* Stock plays a keycode group's tokens in keycode order, each as the segment its id names
 * (irmanager.lua generateSequence), not the definition's KeyCode step list; a sequence keeps
 * a leading space; a fixed segment is padded to its TotalLength. Real archive keycodes. */
static void stock_playout_checks(void) {
    int w[1024];
    size_t len = 0;

    /* RCAV1 24 Bit 2: the repeat group names segment 0 (19.8 ms lead), the definition's
     * Repeat step is segment 1 (4 ms lead) */
    uint8_t *b = encode_ok("G:RCAV1 24 Bit 2:(0xE301CF)(0xE301CF)():3", &len);
    assert(raw_sequence(b, 12, w, 1024) > 2 && w[0] == 19800 && w[1] == -4000);
    ir_free_encoded(b);

    /* Samsung 42 Bit 2: a start token although the definition has no Start */
    b = encode_ok("G:Samsung 42 Bit 2:(0x0E218EF00FF)(Repeat)():3", &len);
    ir_free_encoded(b);

    /* Microsoft 30 Bit: four tokens in the repeat group are four frames in each repeat part */
    b = encode_ok("G:Microsoft 30 Bit:()(0x3FC759FF_0x3FC759FF_0x3FC759FF_0x3FC759FF)():3", &len);
    int n = raw_sequence(b, 12, w, 1024), leads = 0;
    for (int i = 0; i < n; i++) leads += w[i] == 2632;
    assert(leads == 4);
    ir_free_encoded(b);

    /* A sequence that starts with a space keeps it as its first word, and that space tells
     * the codes apart (Medion 18 Bit: the data bits start with a space) */
    int w2[1024];
    b = encode_ok("G:Medion 18 Bit:()(0x1)():3", &len);
    n = raw_sequence(b, 12, w, 1024);
    ir_free_encoded(b);
    b = encode_ok("G:Medion 18 Bit:()(0x2)():3", &len);
    int n2 = raw_sequence(b, 12, w2, 1024);
    ir_free_encoded(b);
    assert(n > 2 && n2 > 2 && w[0] == -13200 && w2[0] == -11550 && w[1] == 1650);

    /* Bell 16 Bit: the repeat part starts with a space (its first data bit) after a start part
     * that ends on a mark. The sender cannot join parts yet (40 ms and its own lead-in between
     * them), so the first bit would be lost: refused until it can, as main did */
    assert(ir_encode_harmony_keycode("G:Bell 16 Bit:(Start)(0xBBFB)():3", 0, &b, &len) == -2);
    assert(ir_encode_harmony_keycode("G:Panasonic 31 Bit:()()(0x0):3", 0, &b, &len) == -2);
    /* the keycode with no data in any group, refused with a log line */
    assert(ir_encode_harmony_keycode("G:Bell 16 Bit:()()():3", 0, &b, &len) == -3);

    /* SamsungO1 32 Bit: the fixed repeat code (10.6 ms of atoms) lasts its 106.6 ms */
    b = encode_ok("G:SamsungO1 32 Bit:(0xB4B422DD)(Repeat)():3", &len);
    n = raw_sequence(b, 12, w, 1024);
    int total = 0;
    for (int i = 0; i < n; i++) total += abs(w[i]);
    assert(total == 106600);
    ir_free_encoded(b);

    /* An unknown segment id is refused */
    assert(ir_encode_harmony_keycode("G:Bell 16 Bit:(Nope)(0xBBFB)():3", 0, &b, &len) != 0);

    /* A finish part of its own: a tap without repeat parts still ends with it */
    b = encode_ok("G:Microsoft 36 Bit:()(0x414003D04)(1x400000000):3", &len);
    assert(ir_blob_has_finish_part(b, len) == 1);
    ir_free_encoded(b);
    b = encode_ok("G:MicrosoftV2 29 Bit:()(0x00A0005A)():3", &len);
    assert(ir_blob_has_finish_part(b, len) == 0);
    ir_free_encoded(b);

    /* Philips RC5Ex goes to the table, which gives it its toggle bit */
    assert(ir_keycode_has_toggle("G:Philips RC5Ex:()(0x50_1x754)():3") == 1);
    printf("ok stock playout\n");
}

int main(void) {
    /* Marantz receiver: address 16, command 13 (Mute) / 16 (Volume up) / 80 (S2 = 0) */
    check_frames("G:Philips RC5 13 Bit Toggle:()(0x140D)():3", 36000, &RC5, 13, 0x140D, 1);
    check_frames("G:Philips RC5 13 Bit Toggle:()(0x1410)():3", 36000, &RC5, 13, 0x1410, 1);
    check_frames("G:Philips RC5 13 Bit Toggle:()(0x0450)():3", 36000, &RC5, 13, 0x0450, 1);
    /* The toggle bit (bit 11 of the 13) of a "Toggle" code is the press's toggle (hw_action.c
     * keeps it per device and protocol), whatever the stored code has: the table protocol's
     * ToggleBit, overwritten as a stock Hub overwrites it with its press counter. A code without
     * one is sent as stored. */
    check_toggle("G:Philips RC5 13 Bit Toggle:()(0x043B)():3", 36000, &RC5, 13, 0, 0x043B);
    check_toggle("G:Philips RC5 13 Bit Toggle:()(0x043B)():3", 36000, &RC5, 13, 1, 0x0C3B);
    check_toggle("G:Philips RC5 13 Bit Toggle:()(0x0C3B)():3", 36000, &RC5, 13, 0, 0x043B);
    check_toggle("G:Philips RC5 13 Bit Toggle:()(0x0C3B)():3", 36000, &RC5, 13, 1, 0x0C3B);
    check_toggle("G:Philips RC5 13 Bit:()(0x043B)():3", 36000, &RC5, 13, 1, 0x043B);
    assert(ir_keycode_has_toggle("G:Philips RC5 13 Bit Toggle:()(0x043B)():3") == 1);
    assert(ir_keycode_has_toggle("G:Philips RC5 13 Bit:()(0x043B)():3") == 0);
    assert(ir_keycode_has_toggle("G:NEC1:()(0x20DF10EF)():3") == 0);
    assert(ir_keycode_has_toggle("0000 006d 0022 0002") == 0 && ir_keycode_has_toggle(NULL) == 0);

    /* Sky Q Mini: Home, PowerToggle and the digit 0 */
    check_frames("G:Sky 28 Bit:()(0xFF7E533)():3", 36000, &SKY, 28, 0xFF7E533, 1);
    check_frames("G:Sky 28 Bit:()(0xFF7E5F3)():3", 36000, &SKY, 28, 0xFF7E5F3, 1);
    check_frames("G:Sky 28 Bit:()(0xFF7E5FF)():3", 36000, &SKY, 28, 0xFF7E5FF, 1);

    /* Microsoft 30 Bit, 29 Bit and Logitech 24 Bit: repeat-only frames */
    check_frames("G:Microsoft 30 Bit:()(0x20004123)():3", 36200, &MS30, 30, 0x20004123ULL, 1);
    /* RC6 mode 6A toggle: ToggleBit 14 from the first bit sent (value bit 15), overwritten */
    check_toggle("G:Microsoft 30 Bit:()(0x20004123)():3", 36200, &MS30, 30, 1, 0x20004123UL | 0x8000);
    check_toggle("G:Microsoft 30 Bit:()(0x2000C123)():3", 36200, &MS30, 30, 0, 0x20004123UL);
    check_frames("G:Microsoft 29 Bit:()(0x15555555)():3", 36000, &MS29, 29, 0x15555555ULL, 1);
    check_frames("G:Logitech 24 Bit:()(0x123456)():3", 38000, &LOGITECH24, 24, 0x123456ULL, 1);
    /* Microsoft 36 Bit (finish group), MicrosoftV2 29 Bit (empty finish), quad, segment
     * ids and a dual-frame protocol, all with real archive keycodes */
    table_proto_checks();
    stock_playout_checks();

    /* Marantz receiver PowerOn (address 16, command 12, data 1) and Back (field bit 0) */
    check_rc5ex("G:Philips RC5Ex:()(0x50_1x301)():3", 0x50, 0x301);
    check_rc5ex("G:Philips RC5Ex:()(0x10_1x5C4)():3", 0x10, 0x5C4);

    /* Sony projector: the 15-bit code has a leading 0 hex bit that must not be sent. One
     * frame is the start and the repeat sequence; a press repeats it (press_parts() below) */
    check_frames("G:Sony 15 Bit:()(0x7C2A)():3", 40000, &SONY, 15, 0x7C2A, 1);
    check_frames("G:Sony 20 Bit:()(0xDCB54)():3", 40000, &SONY, 20, 0xDCB54, 1);
    check_frames("G:Sony 12 Bit:()(0x481)():5", 40000, &SONY, 12, 0x481, 1);

    /* Codes the old hand-written encoders missed: a start group with several frames and a
     * repeat group of its own, and Sharp 48 Bit 2 */
    {
        wave_t start = { { 0 }, 0 }, repeat = { { 0 }, 0 };
        for (int f = 0; f < 2; f++) wave_add_segment(&start, &RC5, 13, 0x1421);
        wave_add_segment(&repeat, &RC5, 13, 0x1421);
        check("G:Philips RC5 13 Bit Toggle:(0x1421_0x1421)(0x1421)():3", 36000, &start, &repeat);
    }
    {
        wave_t start = { { 0 }, 0 }, repeat = { { 0 }, 0 };
        for (int f = 0; f < 3; f++) wave_add_segment(&start, &SONY, 15, 0x420A);
        wave_add_segment(&repeat, &SONY, 15, 0x4B0B);
        check("G:Sony 15 Bit:(0x420A_0x420A_0x420A)(0x4B0B)():3", 40000, &start, &repeat);
    }
    check_frames("G:Sharp 48 Bit 2:()(0x555AF300ADBF):3", 38000, &SHARP48_2, 48, 0x555AF300ADBFULL, 1);

    press_parts_checks();

    /* Apple TV: two frames once per press, then the repeat code */
    wave_t start = { { 0 }, 0 }, repeat = { { 0 }, 0 };
    wave_add_segment(&start, &CAMBRIDGE, 32, 0x881E057F);
    wave_add_segment(&start, &CAMBRIDGE, 32, 0x881E5F7F);
    wave_add_segment(&repeat, &CAMBRIDGE_REPEAT, 0, 0);
    check("G:Cambridge 32 Bit Dual:(0x881E057F_0x881E5F7F)(Repeat)():3", 38000, &start, &repeat);

    /* NEC family still encodes; a protocol without an encoder is an error, not an NEC frame */
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(ir_encode_harmony_keycode("G:Toshiba 32 Bit:(0x011B54AB)(Repeat)():3", 3, &buf, &len) == 0 && len > 0);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_harmony_keycode("G:NEC1:()(0x20DF10EF)():3", 3, &buf, &len) == 0 && len > 0);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_harmony_keycode("20DF10EF", 3, &buf, &len) == 0 && len > 0);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_harmony_keycode("0x20DF10EF", 3, &buf, &len) == 0 && len > 0);
    ir_free_encoded(buf);
    buf = NULL;
    /* a string that is no code at all is not understood (it used to become an NEC frame of its
     * hex letters): command names that reach this as a fallback, short or long hex, junk */
    assert(ir_encode_harmony_keycode("FastForward", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("Favorite", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("hello", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("zzz", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("20DF10", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("20DF10EF00", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("20DF 10EF", 3, &buf, &len) == -2 && buf == NULL);
    assert(ir_encode_harmony_keycode("G:HID 16 Bit:()(07000027)():1", 1, &buf, &len) != 0);
    assert(ir_encode_harmony_keycode("G:Unknown 24 Bit:()(0x123456)():3", 3, &buf, &len) != 0);
    assert(ir_encode_harmony_keycode("G:Roku IP:()(Home)():1", 1, &buf, &len) == -5);

    /* Saitek 11 Bit: 38150 Hz carrier, 1874us mark / 520us space header, 460us mark (1) / 525us space (0), 809us space trailer */
    check_frames("G:Saitek 11 Bit:()(0x5A5)():3", 38150, &SAITEK, 11, 0x5A5, 1);
    check_frames("G:Saitek 11 Bit:()(0x000)():3", 38150, &SAITEK, 11, 0x000, 1);
    check_frames("G:Saitek 11 Bit:()(0x7FF)():3", 38150, &SAITEK, 11, 0x7FF, 1);

    /* Samsung HW-Q90R soundbar: PowerToggle and Source, a 16-bit and a 20-bit segment
     * per frame; the HAL repeat count sends the frame again */
    wave_t sb = { { 0 }, 0 };
    wave_add_segment(&sb, &SAMSUNG16, 16, 0x0CF0);
    wave_add_segment(&sb, &SAMSUNG20, 20, 0x00EF1);
    check("G:Samsung 16 and 20 Bit:()(0x0CF0_1x00EF1)():3", 38000, &sb, NULL);
    wave_t sb2 = { { 0 }, 0 };
    wave_add_segment(&sb2, &SAMSUNG16, 16, 0x0CF0);
    wave_add_segment(&sb2, &SAMSUNG20, 20, 0x0AE51);
    check("G:Samsung 16 and 20 Bit:()(0x0CF0_1x0AE51)():3", 38000, &sb2, NULL);
    /* Several tokens in one group: every pair is played, in keycode order (the hand-written
     * encoder sent the first pair alone) */
    wave_t sb3 = { { 0 }, 0 };
    wave_add_segment(&sb3, &SAMSUNG16, 16, 0x0CF0);
    wave_add_segment(&sb3, &SAMSUNG20, 20, 0x00EF1);
    wave_add_segment(&sb3, &SAMSUNG16, 16, 0x0CF0);
    wave_add_segment(&sb3, &SAMSUNG20, 20, 0x0AE51);
    check("G:Samsung 16 and 20 Bit:()(0x0CF0_1x00EF1_0x0CF0_1x0AE51)():3", 38000, &sb3, NULL);

    /* Xbox Series X PowerOff: one NEC-style frame, then the repeat code */
    wave_t xs = { { 0 }, 0 }, xr = { { 0 }, 0 };
    wave_add_segment(&xs, &TOSHIBA, 32, 0x011B946B);
    wave_add_segment(&xr, &TOSHIBA_REPEAT, 0, 0);
    check("G:Toshiba 32 Bit:(0x011B946B)(Repeat)():3", 38000, &xs, &xr);

    /* Apple TV Home: a single press embeds twelve repeat frames in the start group. */
    const char *home = "G:Toshiba 32 Bit:(0x77E1C080"
        "_Repeat_Repeat_Repeat_Repeat_Repeat_Repeat"
        "_Repeat_Repeat_Repeat_Repeat_Repeat_Repeat)()():3";
    wave_t hs = { { 0 }, 0 };
    wave_add_segment(&hs, &TOSHIBA, 32, 0x77E1C080);
    for (int i = 0; i < 12; i++) wave_add_segment(&hs, &TOSHIBA_REPEAT, 0, 0);
    buf = NULL;
    assert(ir_encode_harmony_keycode(home, 0, &buf, &len) == 0);
    assert((((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) |
            ((uint32_t)buf[3] << 8) | buf[4]) == 1000000000u / 38000);
    wave_t got_home = decode_sequence(buf, 10);
    expect_wave(home, &got_home, &hs);
    assert(!ir_blob_has_repeat_part(buf, len));
    ir_free_encoded(buf);
    expect_parts(home, 1, 0);

    /* Size limits: a sequence over 9.5 s is refused (four 0x1FFF8064 us timings also wrapped
     * the 16-bit word count to 0, which played every word), and so is a bit stream over the
     * blaster's size limit (600 MHz carrier: 1 ns period) or over 9.5 s of TX air time
     * (including lead-in and 500 trailing carrier periods). Before the limits the high-carrier
     * case built a 31 MB stream; the alarm stops a build that runs away. */
    alarm(20);
    buf = NULL;
    assert(ir_encode_harmony_keycode("F9470P1FFF8064S1FFF8064P1FFF8064S1FFF8064", 1, &buf, &len) != 0);
    assert(ir_encode_pronto("0000 ffff 0001 0000 ffff ffff", 1, 500, &buf, &len) != 0);
    uint32_t long_timings[2048];
    for (int i = 0; i < 2048; i++) long_timings[i] = 65535;
    assert(ir_encode_raw(38000, long_timings, 2048, 1, &buf, &len) != 0);
    assert(ir_encode_raw(2000000000U, long_timings, 4, 1, &buf, &len) != 0);
    uint16_t short_words[4] = { 0x8000 | 9000, 4500, 0x8000 | 560, 30000 };
    assert(ir_i2s_blast_words(2000000000U, 50, short_words, 4, 7) == -1);
    assert(ir_i2s_blast_words(31U, 50, short_words, 4, 7) == -E2BIG);
    assert(ir_i2s_blast_words(1U, 50, short_words, 4, 7) == -E2BIG);
    assert(ir_encode_harmony_keycode("F23C34600P7FFFS7FFFP7FFFS7FFF", 1, &buf, &len) == 0 && len > 0);
    assert(ir_i2s_blast_blob(buf, len, 7) == -E2BIG);
    ir_free_encoded(buf);
    buf = NULL;

    /* Exact 9.5 s sequence cap and 20 kHz lowest normal carrier vs slow-carrier air-time cap */
    uint32_t bound_timings[317];
    for (int i = 0; i < 316; i++) bound_timings[i] = 30000;
    bound_timings[316] = 20000; /* 9,500,000 us total -> longest sequence accepted */
    assert(ir_encode_raw(20000, bound_timings, 317, 1, &buf, &len) == 0 && len > 0);
    ir_free_encoded(buf);
    buf = NULL;
    bound_timings[316] = 20001; /* 9,500,001 us total -> over 9.5 s, refused */
    assert(ir_encode_raw(20000, bound_timings, 317, 1, &buf, &len) != 0);

    /* Longest 20 kHz raw send within 9.5 s total air time (9.42 s ending on space + 25 ms tail <= 9.5 s) */
    assert(ir_encode_raw(20000, bound_timings, 314, 1, &buf, &len) == 0 && len > 0);
    assert(ir_i2s_blast_blob(buf, len, 7) != -E2BIG);
    ir_free_encoded(buf);
    buf = NULL;

    /* Low carriers (~506 Hz and ~63 Hz Pronto): sequence <= 9.5 s, but 500 carrier cycles of
     * trailing silence push air time over 9.5 s -> encoder accepts, i2s refuses with -E2BIG */
    assert(ir_encode_pronto("0000 2000 0002 0000 007E 08E3 007E 08E3", 1, 500, &buf, &len) == 0 && len > 0);
    assert(ir_i2s_blast_blob(buf, len, 7) == -E2BIG);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_pronto("0000 FFFF 0001 0000 0004 0004", 1, 500, &buf, &len) == 0 && len > 0);
    assert(ir_i2s_blast_blob(buf, len, 7) != -E2BIG);
    ir_free_encoded(buf);
    buf = NULL;
    assert(ir_encode_pronto("0000 FFFF 0001 0000 0040 0040", 1, 500, &buf, &len) == 0 && len > 0);
    assert(ir_i2s_blast_blob(buf, len, 7) == -E2BIG);
    ir_free_encoded(buf);
    buf = NULL;

    /* a normal frame is not refused for its size (here it fails later: no /dev/i2s) */
    assert(ir_encode_harmony_keycode("G:NEC1:()(0x20DF10EF)():3", 3, &buf, &len) == 0);
    assert(ir_i2s_blast_blob(buf, len, 7) != -E2BIG);
    ir_free_encoded(buf);
    alarm(0);

    printf("ALL IR ENCODER TESTS PASSED!\n");
    return 0;
}
