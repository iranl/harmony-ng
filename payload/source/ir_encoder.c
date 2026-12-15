#include "ir_encoder.h"
#include "ir_protocols_gen.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IR_HEADER_SIZE 16

/* Longest sequence the encoder accepts: real frames last well under a second. Longer input
 * (durations up to 0x7FFFFFFF us, or 65535 Pronto cycles per word) made the blaster build a
 * bit stream of tens of MB, and wrapped the 16-bit word count of the sequence. Total TX air
 * time (including pre-silence, trailer, and 500 carrier cycles) is bounded to 9.5 s in ir_i2s.c. */
#define IR_MAX_SEQUENCE_US 9500000ULL

static inline void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFF);
    p[1] = (uint8_t)(v & 0xFF);
}

static inline void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFF);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} byte_builder_t;

static int bb_init(byte_builder_t *bb, size_t initial_cap) {
    bb->cap = initial_cap ? initial_cap : 256;
    bb->len = 0;
    bb->data = (uint8_t *)malloc(bb->cap);
    return bb->data ? 0 : -1;
}

static int bb_append_bytes(byte_builder_t *bb, const uint8_t *src, size_t n) {
    if (bb->len + n > bb->cap) {
        size_t new_cap = bb->cap * 2;
        while (bb->len + n > new_cap) new_cap *= 2;
        uint8_t *next = (uint8_t *)realloc(bb->data, new_cap);
        if (!next) return -1;
        bb->data = next;
        bb->cap = new_cap;
    }
    memcpy(bb->data + bb->len, src, n);
    bb->len += n;
    return 0;
}

static int bb_append_duration(byte_builder_t *bb, uint32_t duration_us, int is_pulse) {
    uint32_t val = duration_us;
    uint8_t chunk[2];
    int words_added = 0;

    while (val > 32767) {
        if (is_pulse) {
            chunk[0] = 0xFF;
            chunk[1] = 0xFF;
        } else {
            chunk[0] = 0x7F;
            chunk[1] = 0xFF;
        }
        if (bb_append_bytes(bb, chunk, 2) != 0) return -1;
        val -= 32767;
        words_added++;
    }

    if (val < 30) val = 30;

    uint16_t word = (uint16_t)(val & 0x7FFF);
    if (is_pulse) word |= 0x8000;

    write_be16(chunk, word);
    if (bb_append_bytes(bb, chunk, 2) != 0) return -1;
    words_added++;
    return words_added;
}

static int parse_hex_words(const char *str, uint16_t **out_words, size_t *out_count) {
    const char *p = str;
    size_t cap = 64, count = 0;
    uint16_t *words = (uint16_t *)malloc(cap * sizeof(uint16_t));
    if (!words) return -1;

    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;

        char hex[5] = {0};
        int i = 0;
        while (*p && !isspace((unsigned char)*p) && i < 4) {
            hex[i++] = *p++;
        }
        if (i == 0) continue;

        unsigned int val = 0;
        if (sscanf(hex, "%x", &val) != 1) {
            free(words);
            return -1;
        }

        if (count >= cap) {
            cap *= 2;
            uint16_t *nw = (uint16_t *)realloc(words, cap * sizeof(uint16_t));
            if (!nw) {
                free(words);
                return -1;
            }
            words = nw;
        }
        words[count++] = (uint16_t)val;
    }

    *out_words = words;
    *out_count = count;
    return 0;
}

int ir_encode_pronto(const char *pronto_hex, uint8_t min_repeats, uint16_t pre_silence_us,
                     uint8_t **out_buf, size_t *out_len) {
    if (!pronto_hex || !out_buf || !out_len) return -1;

    uint16_t *words = NULL;
    size_t word_count = 0;
    if (parse_hex_words(pronto_hex, &words, &word_count) != 0 || word_count < 4) {
        if (words) free(words);
        return -2;
    }

    /* Word 0 must be 0000 (Learned IR) */
    if (words[0] != 0x0000) {
        free(words);
        return -3;
    }

    uint16_t freq_word = words[1];
    if (freq_word == 0) freq_word = 109; /* default 38kHz (0x006d) */

    /* Carrier period in nanoseconds = freq_word * 241.246 ns */
    uint32_t period_ns = (uint32_t)((double)freq_word * 241.246 + 0.5);
    if (period_ns == 0) period_ns = 26316; /* 38 kHz fallback */

    size_t once_pairs = words[2];
    size_t repeat_pairs = words[3];
    size_t available_pairs = (word_count > 4) ? ((word_count - 4) / 2) : 0;
    if (available_pairs == 0) {
        free(words);
        return -4;
    }
    if (once_pairs > available_pairs) {
        once_pairs = available_pairs;
        repeat_pairs = 0;
    } else if (once_pairs + repeat_pairs > available_pairs) {
        repeat_pairs = available_pairs - once_pairs;
    }

    /* Each sequence (once, repeat) must stay within IR_MAX_SEQUENCE_US */
    uint64_t seq_ns[2] = {0, 0};
    for (size_t i = 0; i < (once_pairs + repeat_pairs) * 2; i++) {
        seq_ns[i < once_pairs * 2 ? 0 : 1] += (uint64_t)words[4 + i] * period_ns;
    }
    if (seq_ns[0] > IR_MAX_SEQUENCE_US * 1000ULL || seq_ns[1] > IR_MAX_SEQUENCE_US * 1000ULL) {
        free(words);
        return -6;
    }

    byte_builder_t bb;
    if (bb_init(&bb, 512) != 0) {
        free(words);
        return -5;
    }

    /* Reserve 16-byte HAL header */
    uint8_t header[IR_HEADER_SIZE] = {0};
    header[0] = 0x01; /* Packet Type 1 */
    write_be32(&header[1], period_ns);
    header[5] = 50;   /* Duty cycle 50% */
    write_be16(&header[6], pre_silence_us ? pre_silence_us : 500);
    header[8] = min_repeats ? min_repeats : 3;
    header[9] = 0x00;

    bb_append_bytes(&bb, header, IR_HEADER_SIZE);

    size_t cur_word = 4;
    uint16_t start_loc = 0;
    uint16_t repeat_loc = 0;
    uint8_t zero_count[2] = {0, 0};

    /* Encode Once-sequence */
    if (once_pairs > 0) {
        start_loc = (uint16_t)bb.len;
        bb_append_bytes(&bb, zero_count, 2);
        uint16_t once_words = 0;
        for (size_t i = 0; i < once_pairs; i++) {
            uint32_t mark_cycles = words[cur_word++];
            uint32_t space_cycles = words[cur_word++];
            uint32_t mark_us = (uint32_t)(((uint64_t)mark_cycles * period_ns + 500) / 1000);
            uint32_t space_us = (uint32_t)(((uint64_t)space_cycles * period_ns + 500) / 1000);
            int w1 = bb_append_duration(&bb, mark_us, 1);
            int w2 = bb_append_duration(&bb, space_us, 0);
            if (w1 > 0) once_words += (uint16_t)w1;
            if (w2 > 0) once_words += (uint16_t)w2;
        }
        write_be16(&bb.data[start_loc], once_words);
    }

    /* Encode Repeat-sequence */
    if (repeat_pairs > 0) {
        repeat_loc = (uint16_t)bb.len;
        bb_append_bytes(&bb, zero_count, 2);
        uint16_t rep_words = 0;
        for (size_t i = 0; i < repeat_pairs; i++) {
            uint32_t mark_cycles = words[cur_word++];
            uint32_t space_cycles = words[cur_word++];
            uint32_t mark_us = (uint32_t)(((uint64_t)mark_cycles * period_ns + 500) / 1000);
            uint32_t space_us = (uint32_t)(((uint64_t)space_cycles * period_ns + 500) / 1000);
            int w1 = bb_append_duration(&bb, mark_us, 1);
            int w2 = bb_append_duration(&bb, space_us, 0);
            if (w1 > 0) rep_words += (uint16_t)w1;
            if (w2 > 0) rep_words += (uint16_t)w2;
        }
        write_be16(&bb.data[repeat_loc], rep_words);
    }
    /* A once sequence alone leaves the repeat location 0: the code has no repeat part, and a
     * press sends the frame once, as a stock Hub's hal does for a packet without a repeat
     * sequence (ir_press_repeat_parts()). A held key repeats the frame (ir_i2s_part_encode()). */

    free(words);

    /* Update header location offsets */
    write_be16(&bb.data[10], start_loc);
    write_be16(&bb.data[12], repeat_loc);
    write_be16(&bb.data[14], 0); /* finishLocation */

    *out_buf = bb.data;
    *out_len = bb.len;
    return 0;
}

/* Capacity of a timing list. A list that would grow past it is marked overflowed by a count
 * of IR_TIMINGS_MAX + 1, which stays (callers refuse the code: it used to be cut silently
 * and sent as if complete). */
#define IR_TIMINGS_MAX 2048 /* as IR_RAW_MAX_TIMINGS: 30 Logitech 24 Bit frames in one group are ~1600 */

/* Appends a mark or space to an alternating mark/space timing list (marks at even
 * indexes), merging it into the previous entry when that has the same level.
 * A space before the first mark is idle line and is dropped. */
static void timings_add(uint32_t *t, size_t *n, int is_mark, uint32_t us) {
    if (*n > IR_TIMINGS_MAX) return;
    if (*n == 0 && !is_mark) return;
    if (*n > 0 && (((*n - 1) % 2 == 0) == (is_mark != 0))) {
        t[*n - 1] += us;
    } else if (*n < IR_TIMINGS_MAX) {
        t[(*n)++] = us;
    } else {
        *n = IR_TIMINGS_MAX + 1;
    }
}

static uint32_t timings_sum(const uint32_t *t, size_t n) {
    uint32_t sum = 0;
    if (n > IR_TIMINGS_MAX) n = IR_TIMINGS_MAX;
    for (size_t i = 0; i < n; i++) sum += t[i];
    return sum;
}

/* Philips bi-phase bits, MSB first: 0 = mark then space, 1 = space then mark */
static void timings_add_biphase(uint32_t *t, size_t *n, unsigned long val, int bits, uint32_t half_us) {
    for (int b = bits - 1; b >= 0; b--) {
        int one = (val >> b) & 1;
        timings_add(t, n, !one, half_us);
        timings_add(t, n, one, half_us);
    }
}

/* Pads with space so the frame that started at segment_start_us lasts total_us */
static void timings_pad_to(uint32_t *t, size_t *n, uint32_t segment_start_us, uint32_t total_us) {
    uint32_t elapsed = timings_sum(t, *n) - segment_start_us;
    if (elapsed < total_us) timings_add(t, n, 0, total_us - elapsed);
}

/* Writes one HAL timing sequence (word count, then mark/space words) and returns its offset */
static uint16_t bb_append_sequence(byte_builder_t *bb, const uint32_t *timings_us, size_t count) {
    uint16_t loc = (uint16_t)bb->len;
    uint8_t zero_count[2] = {0, 0};
    bb_append_bytes(bb, zero_count, 2);

    uint16_t word_count = 0;
    for (size_t i = 0; i < count; i++) {
        if (i == 0 && timings_us[0] == 0) continue; /* the sequence starts with a space */
        int is_pulse = (i % 2 == 0);
        int w = bb_append_duration(bb, timings_us[i], is_pulse);
        if (w > 0) word_count += (uint16_t)w;
    }
    if (count % 2 != 0) {
        /* Ends on pulse - append trailing silence to return IR line to idle level */
        int w = bb_append_duration(bb, 40000, 0);
        if (w > 0) word_count += (uint16_t)w;
    }

    write_be16(&bb->data[loc], word_count);
    return loc;
}

/* Encodes a sequence sent once per press and a sequence repeated after it.
 * Passing the same array for both makes the whole frame the repeat. */
static int ir_encode_sequences(uint32_t freq_hz, const uint32_t *start_us, size_t start_count,
                               const uint32_t *repeat_us, size_t repeat_count,
                               uint8_t min_repeats, uint8_t **out_buf, size_t *out_len) {
    if (!start_us || start_count == 0 || !repeat_us || repeat_count == 0 || !out_buf || !out_len) return -1;

    uint32_t period_ns = 26316; /* 38 kHz */
    if (freq_hz > 0) {
        period_ns = (uint32_t)(1000000000ULL / freq_hz);
        if (period_ns == 0) return -1; /* above 1 GHz */
    }

    uint64_t start_total = 0, repeat_total = 0;
    for (size_t i = 0; i < start_count; i++) start_total += start_us[i];
    for (size_t i = 0; i < repeat_count; i++) repeat_total += repeat_us[i];
    if (start_total > IR_MAX_SEQUENCE_US || repeat_total > IR_MAX_SEQUENCE_US) return -1;

    byte_builder_t bb;
    if (bb_init(&bb, (start_count + repeat_count) * 2 + IR_HEADER_SIZE + 32) != 0) return -1;

    uint8_t header[IR_HEADER_SIZE] = {0};
    header[0] = 0x01;
    write_be32(&header[1], period_ns);
    header[5] = 50;
    write_be16(&header[6], 500);
    header[8] = min_repeats ? min_repeats : 3;
    header[9] = 0x00;

    bb_append_bytes(&bb, header, IR_HEADER_SIZE);

    uint16_t start_loc = bb_append_sequence(&bb, start_us, start_count);
    uint16_t repeat_loc = start_loc;
    if (repeat_us != start_us) repeat_loc = bb_append_sequence(&bb, repeat_us, repeat_count);

    write_be16(&bb.data[10], start_loc);
    write_be16(&bb.data[12], repeat_loc);
    write_be16(&bb.data[14], 0);

    *out_buf = bb.data;
    *out_len = bb.len;
    return 0;
}

int ir_encode_raw(uint32_t freq_hz, const uint32_t *timings_us, size_t count,
                  uint8_t min_repeats, uint8_t **out_buf, size_t *out_len) {
    return ir_encode_sequences(freq_hz, timings_us, count, timings_us, count, min_repeats, out_buf, out_len);
}

static int proto_def_cmp(const void *key, const void *elem) {
    return strcasecmp((const char *)key, ir_proto_names + ((const ir_proto_def_t *)elem)->name_off);
}

static const ir_proto_def_t *find_ir_proto_def(const char *proto) {
    return (const ir_proto_def_t *)bsearch(proto, ir_proto_table, IR_PROTO_TABLE_LEN,
                                           sizeof(ir_proto_table[0]), proto_def_cmp);
}

/* 1 when one of the protocol's IR segments has a toggle bit */
static int proto_def_has_toggle(const ir_proto_def_t *p) {
    for (uint8_t i = 0; i < p->seg_len; i++) {
        ir_seg_ref_t r = ir_seg_refs[p->seg_off + i];
        if (r.is_ir && ir_ir_segs[r.idx].toggle_pos != 0xFF) return 1;
    }
    return 0;
}

/* Protocols the hand-written encoders below were written and checked for. A protocol of the
 * table that is not one of them goes to the table even if its name contains one of theirs
 * ("Toshiba 32 Bit 2", "NEC 48 Bit", "Sony HF 40 Bit"); a name the table does not hold
 * ("NEC1", "Philips RC5 13 Bit") still reaches them by the patterns they match. */
static int is_hand_protocol(const char *proto) {
    /* Sharp 15 Bit 2, Roku 32 Bit 1, Philips RC5Ex and SIRC other than 12/15/20 bits go to the
     * table: it matches the archive's rendering for them, the hand encoders did not (and RC5Ex
     * gets its toggle bit there) */
    static const char *const names[] = {
        "Sharp 48 Bit 2", "GoVideoO1 32 Bit", "Saitek 11 Bit", "Samsung 16 and 20 Bit",
        "Toshiba 32 Bit", "Cambridge 32 Bit Dual", "Philips RC5 13 Bit Toggle",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcasecmp(proto, names[i]) == 0) return 1;
    }
    /* SIRC "Sony 12/15/20 Bit": the Sony encoder (45 ms frames, 3 per press) */
    int bits = 0;
    char tail = 0;
    return sscanf(proto, "Sony %d Bit%c", &bits, &tail) == 1 && (bits == 12 || bits == 15 || bits == 20);
}

/* The table protocol a keycode's protocol name goes to, or NULL for the hand-written ones */
static const ir_proto_def_t *table_proto(const char *proto) {
    return is_hand_protocol(proto) ? NULL : find_ir_proto_def(proto);
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* timings_add() for the table path: a sequence that starts with a space keeps it, as a stock
 * Hub's record does (Bell 16 Bit's first data bit, Panasonic 31 Bit's lead-in gap). It is held
 * as a mark of 0 us at index 0, which bb_append_sequence() does not write. */
static void seq_add(uint32_t *t, size_t *n, int is_mark, uint32_t us) {
    if (*n == 0 && !is_mark) {
        t[0] = 0;
        *n = 1;
    }
    timings_add(t, n, is_mark, us);
}

static void emit_atom_slice(uint32_t *t, size_t *n, ir_atom_slice_t sl) {
    for (uint8_t i = 0; i < sl.len; i++) {
        int32_t d = ir_atom_pool[sl.off + i];
        seq_add(t, n, d > 0, (uint32_t)(d > 0 ? d : -d));
    }
}

/* The segment of protocol p filed under the id tok[0..len), or NULL */
static const ir_seg_ref_t *find_seg(const ir_proto_def_t *p, const char *tok, size_t len) {
    for (uint8_t i = 0; i < p->seg_len; i++) {
        const ir_seg_ref_t *r = &ir_seg_refs[p->seg_off + i];
        const char *id = ir_seg_ids + r->id_off;
        if (strlen(id) == len && strncmp(id, tok, len) == 0) return r;
    }
    return NULL;
}

/* Plays one IR (encoded) segment with the value digits[0..hex_len): header, the symbols
 * (most significant first; zero-padded, or leading digits dropped when too wide), trailer,
 * then a space up to its TotalLength. Its toggle bit is overwritten with `toggle` (the press
 * counter), as a stock Hub does. */
static void play_ir_seg(const ir_ir_seg_t *seg, const char *digits, size_t hex_len, int toggle,
                        uint32_t *timings, size_t *timing_count) {
    uint32_t seg_start_us = timings_sum(timings, *timing_count);
    emit_atom_slice(timings, timing_count, (ir_atom_slice_t){ seg->hdr_off, seg->hdr_len });
    /* EncodingType 2 (quad) is one hex digit per symbol holding a 2-bit value: step a
     * whole nibble per symbol and keep its low 2 bits. Types 0/1 pack one bit per symbol
     * and type 3 one nibble per symbol, so there the stride equals bits_per_sym. */
    int stride = seg->bits_per_sym == 2 ? 4 : (int)seg->bits_per_sym;
    for (int sym = (int)seg->num_syms - 1; sym >= 0; sym--) {
        uint32_t sym_val = 0;
        for (int b = (int)seg->bits_per_sym - 1; b >= 0; b--) {
            size_t bit_idx = (size_t)sym * (size_t)stride + (size_t)b;
            size_t nib_from_right = bit_idx / 4;
            int bit_in_nib = (int)(bit_idx % 4);
            int bit = 0;
            if (nib_from_right < hex_len) {
                int nib = hex_nibble(digits[hex_len - 1 - nib_from_right]);
                bit = (nib >> bit_in_nib) & 1;
            }
            sym_val = (sym_val << 1) | (uint32_t)bit;
        }
        if (seg->toggle_pos != 0xFF && (int)seg->num_syms - 1 - sym == seg->toggle_pos) {
            sym_val = toggle ? 1 : 0; /* toggle bits exist on one-bit encodings only */
        }
        emit_atom_slice(timings, timing_count, ir_bit_encs[seg->enc_off + sym_val]);
    }
    emit_atom_slice(timings, timing_count, (ir_atom_slice_t){ seg->trl_off, seg->trl_len });
    if (seg->total_us) {
        uint32_t elapsed = timings_sum(timings, *timing_count) - seg_start_us;
        if (elapsed < seg->total_us) seq_add(timings, timing_count, 0, seg->total_us - elapsed);
    }
}

/* Encodes one group of a keycode (its start, repeat or finish) as a stock Hub does
 * (irmanager.lua generateSequence): the group's '_'-separated tokens in keycode order, each
 * played as the segment its id names. A token is "<id>x<hex>" (an IR segment and its value,
 * the 'x' at index 1) or a bare id naming a fixed segment ("Start"). The definition's
 * KeyCode step lists play no part, as on stock. An unknown id is an error. */
static int encode_group(const ir_proto_def_t *p, const char *group, int toggle,
                        uint32_t *timings, size_t *timing_count) {
    for (const char *t = group; t && *t;) {
        const char *end = strchr(t, '_');
        size_t tlen = end ? (size_t)(end - t) : strlen(t);
        const ir_seg_ref_t *r = NULL;
        size_t nd = 0;
        if (tlen >= 3 && (t[1] == 'x' || t[1] == 'X')) {
            while (2 + nd < tlen && hex_nibble(t[2 + nd]) >= 0) nd++;
            if (2 + nd == tlen) r = find_seg(p, t, 1);
            if (r && !r->is_ir) r = NULL;
        }
        if (r) {
            play_ir_seg(&ir_ir_segs[r->idx], t + 2, nd, toggle, timings, timing_count);
        } else if ((r = find_seg(p, t, tlen)) != NULL && !r->is_ir) {
            emit_atom_slice(timings, timing_count, ir_code_segs[r->idx]);
        } else if (tlen > 0) {
            fprintf(stderr, "[!] IR: '%s' has no segment for token \"%.*s\", keycode not sent\n",
                    ir_proto_names + p->name_off, (int)tlen, t);
            return -3;
        }
        t = end ? end + 1 : t + tlen;
    }
    return 0;
}

/* Assembles up to three HAL timing sequences (start, repeat, finish) into one blob and
 * records their locations in the header (10-11 start, 12-13 repeat, 14-15 finish). An
 * empty group writes location 0; the sender then resolves a missing start to the repeat
 * (or finish) and a missing repeat to the start, as it does for Pronto codes. */
static int ir_encode_groups(uint32_t freq_hz,
                            const uint32_t *start_us, size_t start_count,
                            const uint32_t *repeat_us, size_t repeat_count,
                            const uint32_t *finish_us, size_t finish_count,
                            uint8_t min_repeats, uint8_t **out_buf, size_t *out_len) {
    if ((start_count == 0 && repeat_count == 0 && finish_count == 0) || !out_buf || !out_len) return -1;

    uint32_t period_ns = 26316; /* 38 kHz */
    if (freq_hz > 0) {
        period_ns = (uint32_t)(1000000000ULL / freq_hz);
        if (period_ns == 0) return -1; /* above 1 GHz */
    }

    uint64_t total;
    total = 0; for (size_t i = 0; i < start_count; i++) total += start_us[i];
    if (total > IR_MAX_SEQUENCE_US) return -1;
    total = 0; for (size_t i = 0; i < repeat_count; i++) total += repeat_us[i];
    if (total > IR_MAX_SEQUENCE_US) return -1;
    total = 0; for (size_t i = 0; i < finish_count; i++) total += finish_us[i];
    if (total > IR_MAX_SEQUENCE_US) return -1;

    byte_builder_t bb;
    if (bb_init(&bb, (start_count + repeat_count + finish_count) * 2 + IR_HEADER_SIZE + 32) != 0) return -1;

    uint8_t header[IR_HEADER_SIZE] = {0};
    header[0] = 0x01;
    write_be32(&header[1], period_ns);
    header[5] = 50;
    write_be16(&header[6], 500);
    header[8] = min_repeats ? min_repeats : 3;
    header[9] = 0x00;
    bb_append_bytes(&bb, header, IR_HEADER_SIZE);

    uint16_t start_loc = start_count ? bb_append_sequence(&bb, start_us, start_count) : 0;
    uint16_t repeat_loc = repeat_count ? bb_append_sequence(&bb, repeat_us, repeat_count) : 0;
    uint16_t finish_loc = finish_count ? bb_append_sequence(&bb, finish_us, finish_count) : 0;

    if (!start_loc) start_loc = repeat_loc ? repeat_loc : finish_loc;
    if (!repeat_loc) repeat_loc = start_loc;

    write_be16(&bb.data[10], start_loc);
    write_be16(&bb.data[12], repeat_loc);
    write_be16(&bb.data[14], finish_loc);

    *out_buf = bb.data;
    *out_len = bb.len;
    return 0;
}

/* A part that ends on a mark (odd count) followed by one that starts with a space (a 0 us mark
 * at index 0): stock plays that space right after the mark, but the sender puts 40 ms of idle
 * (bb_append_sequence) and its own lead-in and tail between parts, so the receiver misses the
 * first symbol. Such a code is refused until the parts of a press are played as one stream. The
 * pairs follow the sender: start (or repeat, or finish), repeat (or start) again and again,
 * finish. Only for the five protocols whose definitions put a space-first part after one that
 * ends on a mark (measured against the archive's Pronto): another protocol whose data bit
 * happens to start with a space keeps the playout it had. */
static int parts_gap_hides_space(const char *name, const uint32_t *s, size_t sn, const uint32_t *r,
                                 size_t rn, const uint32_t *f, size_t fn) {
    static const char *const gap_protocols[] = {"AMC 5 Bit", "Bell 16 Bit", "Bell 16 Bit 2",
                                                "DreamMultimedia 16 Bit Hex", "Panasonic 31 Bit"};
    int listed = 0;
    for (size_t i = 0; i < sizeof(gap_protocols) / sizeof(gap_protocols[0]); i++) {
        if (strcmp(name, gap_protocols[i]) == 0) listed = 1;
    }
    if (!listed) return 0;
    const uint32_t *s2 = sn ? s : rn ? r : f;
    size_t s2n = sn ? sn : rn ? rn : fn;
    const uint32_t *r2 = rn ? r : s2;
    size_t r2n = rn ? rn : s2n;
#define ENDS_MARK(n) ((n) > 0 && (n) % 2 != 0)
#define STARTS_SPACE(t, n) ((n) > 0 && (t)[0] == 0)
    int bad = (ENDS_MARK(s2n) && STARTS_SPACE(r2, r2n)) || (ENDS_MARK(r2n) && STARTS_SPACE(r2, r2n)) ||
              (ENDS_MARK(r2n) && STARTS_SPACE(f, fn)) || (ENDS_MARK(s2n) && STARTS_SPACE(f, fn));
#undef ENDS_MARK
#undef STARTS_SPACE
    return bad;
}

static int encode_proto_def(const ir_proto_def_t *p, const char *start_hex, const char *repeat_hex,
                            const char *finish_hex, int toggle, uint8_t repeats,
                            uint8_t **out_buf, size_t *out_len) {
    const char *name = ir_proto_names + p->name_off;
    uint32_t start_t[IR_TIMINGS_MAX], rep_t[IR_TIMINGS_MAX], fin_t[IR_TIMINGS_MAX];
    size_t start_n = 0, rep_n = 0, fin_n = 0;

    /* An empty group gets location 0: the sender resolves it as for Pronto codes */
    if (encode_group(p, start_hex, toggle, start_t, &start_n) != 0 ||
        encode_group(p, repeat_hex, toggle, rep_t, &rep_n) != 0 ||
        encode_group(p, finish_hex, toggle, fin_t, &fin_n) != 0) {
        return -3;
    }
    if (start_n > IR_TIMINGS_MAX || rep_n > IR_TIMINGS_MAX || fin_n > IR_TIMINGS_MAX) {
        fprintf(stderr, "[!] IR: '%s' code has more than %d timings, not sent\n", name, IR_TIMINGS_MAX);
        return -2;
    }
    if (parts_gap_hides_space(name, start_t, start_n, rep_t, rep_n, fin_t, fin_n)) {
        fprintf(stderr, "[!] IR: '%s' code has a part that starts with a space after one that ends on a "
                "mark; the sender cannot join them yet, not sent\n", name);
        return -2;
    }

    int rc = ir_encode_groups(p->carrier_hz, start_t, start_n, rep_t, rep_n, fin_t, fin_n,
                              repeats, out_buf, out_len);
    if (rc != 0) fprintf(stderr, "[!] IR: '%s' code could not be encoded (%d), not sent\n", name, rc);
    return rc;
}

/* Protocols the NEC encoder below is meant for. "Toshiba 32 Bit" is what the IR
 * database import (irdb.js) writes for NEC, Samsung32 and Pioneer codes. */
#define IR_HEX_MAX_CHARS 120
/* A keycode group of the table path: one token per frame, and stock plays long lists (30
 * Logitech 24 Bit tokens are about 300 characters) */
#define IR_GROUP_MAX_CHARS 1024

static int is_nec_family(const char *proto) {
    for (const char *p = proto; p[0] && p[1] && p[2]; p++) {
        if (toupper((unsigned char)p[0]) == 'N' && toupper((unsigned char)p[1]) == 'E' &&
            toupper((unsigned char)p[2]) == 'C') {
            return 1;
        }
    }
    return strcasecmp(proto, "Toshiba 32 Bit") == 0;
}

/* The Harmony raw string F<carrier hex>P<mark us hex>S<space us hex>... in both directions:
 * the encoder plays it, the IR capture produces it (ir_i2s_decode_capture). Marks come out
 * positive and spaces negative; whitespace is skipped and anything else ends the list. */
int ir_parse_harmony_raw(const char *code, uint32_t *carrier_hz, int32_t *timings, size_t max) {
    if (!code || (code[0] != 'F' && code[0] != 'f')) return -1;
    char *endp = NULL;
    unsigned long freq = strtoul(code + 1, &endp, 16);
    if (endp == code + 1) return -1;
    if (carrier_hz) *carrier_hz = (uint32_t)freq;
    const char *p = endp;
    size_t count = 0;
    while (*p && count < max) {
        char type = *p++;
        if (type == 'P' || type == 'p' || type == 'S' || type == 's') {
            unsigned long dur = strtoul(p, &endp, 16);
            if (endp == p) break;
            p = endp;
            if (dur > 0x7FFFFFFFUL) dur = 0x7FFFFFFFUL;
            timings[count++] = (type == 'S' || type == 's') ? -(int32_t)dur : (int32_t)dur;
        } else if (isspace((unsigned char)type)) {
            continue;
        } else {
            break;
        }
    }
    return (int)count;
}

int ir_keycode_has_toggle(const char *keycode) {
    if (!keycode || strncmp(keycode, "G:", 2) != 0) return 0;
    const char *proto = keycode + 2;
    size_t n = strcspn(proto, ":");
    char name[128];
    if (n == 0 || n >= sizeof(name)) return 0;
    memcpy(name, proto, n);
    name[n] = '\0';
    const ir_proto_def_t *def = table_proto(name);
    if (def) return proto_def_has_toggle(def);
    return strstr(name, "RC5") != NULL && strstr(name, "Toggle") != NULL;
}

int ir_encode_harmony_keycode(const char *keycode, uint8_t min_repeats,
                             uint8_t **out_buf, size_t *out_len) {
    return ir_encode_harmony_keycode_toggle(keycode, min_repeats, 0, out_buf, out_len);
}

/* 1 when a G: keycode has its code in the start group and nothing in the others, the stock form
 * of a code without a repeat part: "G:<protocol>:(code)()():3". A stock Hub's engine builds such
 * a packet with a start sequence only, and its hal sends that once whatever min_repeat is. A
 * keycode with one group only is not taken as this (it keeps the frame as its repeat). */
static int ir_keycode_start_only(const char *keycode) {
    if (strncmp(keycode, "G:", 2) != 0) return 0;
    const char *p = strchr(keycode + 2, ':');
    if (!p) return 0;
    int groups = 0, start_filled = 0, other_filled = 0;
    for (const char *o = strchr(p, '('); o; o = strchr(o, '(')) {
        const char *c = strchr(o, ')');
        if (!c) return 0;
        if (c > o + 1) {
            if (groups == 0) start_filled = 1;
            else other_filled = 1;
        }
        groups++;
        o = c + 1;
    }
    return groups >= 2 && start_filled && !other_filled;
}

static int ir_encode_keycode_frames(const char *keycode, uint8_t min_repeats, int toggle,
                                    uint8_t **out_buf, size_t *out_len);

int ir_encode_harmony_keycode_toggle(const char *keycode, uint8_t min_repeats, int toggle,
                                    uint8_t **out_buf, size_t *out_len) {
    int rc = ir_encode_keycode_frames(keycode, min_repeats, toggle, out_buf, out_len);
    if (rc == 0 && *out_buf && *out_len >= IR_HEADER_SIZE && ir_keycode_start_only(keycode)) {
        /* no repeat part (ir_press_repeat_parts()); a held key repeats the frame */
        write_be16(&(*out_buf)[12], 0);
    }
    return rc;
}

static int ir_encode_keycode_frames(const char *keycode, uint8_t min_repeats, int toggle,
                                    uint8_t **out_buf, size_t *out_len) {
    if (!keycode || !keycode[0] || !out_buf || !out_len) return -1;

    /* Handle standard Pronto Hex starting with "0000 " */
    if (strncmp(keycode, "0000 ", 5) == 0) {
        return ir_encode_pronto(keycode, min_repeats, 500, out_buf, out_len);
    }

    /* Handle Harmony raw timing format: F<freq_hex>P<mark_hex>S<space_hex>... */
    if ((keycode[0] == 'F' || keycode[0] == 'f') &&
        (strchr(keycode, 'P') || strchr(keycode, 'p') || strchr(keycode, 'S') || strchr(keycode, 's'))) {
        /* one array (8 KB of stack, as before): parsed signed, then made absolute in place. One
         * entry more than is sent: a code with more timings than that is refused, it used to be
         * cut and sent as if complete. */
        uint32_t timings[IR_RAW_MAX_TIMINGS + 1];
        int32_t *signed_t = (int32_t *)timings;
        uint32_t carrier = 0;
        int n = ir_parse_harmony_raw(keycode, &carrier, signed_t, IR_RAW_MAX_TIMINGS + 1);
        if (n > IR_RAW_MAX_TIMINGS) {
            fprintf(stderr, "[!] IR: raw code has more than %d timings, not sent\n", IR_RAW_MAX_TIMINGS);
            return -2;
        }
        if (n >= 4) {
            for (int i = 0; i < n; i++) timings[i] = (uint32_t)(signed_t[i] < 0 ? -(int64_t)signed_t[i] : signed_t[i]);
            return ir_encode_raw(carrier ? carrier : 38000, timings, (size_t)n, min_repeats ? min_repeats : 1, out_buf, out_len);
        }
    }

    char proto[128] = {0};
    char hex[IR_GROUP_MAX_CHARS] = {0};
    char start_hex[IR_GROUP_MAX_CHARS] = {0};
    char repeat_hex[IR_GROUP_MAX_CHARS] = {0};
    char finish_hex[IR_GROUP_MAX_CHARS] = {0};
    uint8_t parsed_repeats = min_repeats;

    /* Check for Harmony protocol format: G:<Proto>:(start)(repeat)(finish):[Repeats] */
    if (strncmp(keycode, "G:", 2) == 0) {
        const char *p1 = keycode + 2;
        const char *p2 = strchr(p1, ':');
        if (!p2) return -2;
        size_t proto_len = p2 - p1;
        if (proto_len >= sizeof(proto)) return -2;
        strncpy(proto, p1, proto_len);

        const char *open_p = strchr(p2, '(');
        int grp = 0;
        while (open_p) {
            const char *close_p = strchr(open_p, ')');
            if (!close_p) break;
            if (close_p > open_p + 1) {
                size_t hex_len = (size_t)(close_p - (open_p + 1));
                if (hex_len >= sizeof(hex)) { /* was cut and sent as another code */
                    fprintf(stderr, "[!] IR: '%s' keycode group longer than %d characters, not sent\n",
                            proto, IR_GROUP_MAX_CHARS - 1);
                    return -2;
                }
                if (!hex[0]) memcpy(hex, open_p + 1, hex_len);
                if (grp == 0) memcpy(start_hex, open_p + 1, hex_len);
                else if (grp == 1) memcpy(repeat_hex, open_p + 1, hex_len);
                else if (grp == 2) memcpy(finish_hex, open_p + 1, hex_len);
            }
            grp++;
            open_p = strchr(close_p + 1, '(');
        }

        /* Check for trailing repeat count e.g. :3 */
        const char *last_colon = strrchr(keycode, ':');
        if (last_colon && last_colon > p2) {
            int r = atoi(last_colon + 1);
            if (r > 0 && min_repeats == 0) parsed_repeats = (uint8_t)r;
        }
    } else {
        /* A bare NEC code: an optional 0x and exactly 8 hex digits. Anything else (a command
         * name such as "FastForward", a cut code) used to become an NEC frame of whatever hex
         * letters it held, sent to every emitter; it is not understood instead. */
        const char *h = keycode;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        size_t nd = strspn(h, "0123456789abcdefABCDEF");
        if (nd != 8 || h[nd] != '\0') return -2;
        strncpy(hex, keycode, sizeof(hex) - 1);
        strncpy(proto, "NEC", sizeof(proto) - 1);
    }

    if (!hex[0]) {
        fprintf(stderr, "[!] IR: '%s' code has no data in any group, not sent\n", proto);
        return -3;
    }
    if (!parsed_repeats) parsed_repeats = 3;

    /* A protocol of the archive table goes there unless a hand-written encoder below is the
     * one checked for it (is_hand_protocol) */
    const ir_proto_def_t *def = table_proto(proto);
    if (def) return encode_proto_def(def, start_hex, repeat_hex, finish_hex, toggle,
                                     parsed_repeats, out_buf, out_len);

    /* The bit loops below stop at 1000 timings: a longer code was cut there and sent as if
     * complete. A field of 120 characters (at most 480 bits) always fits. */
    if (strlen(hex) > IR_HEX_MAX_CHARS) {
        fprintf(stderr, "[!] IR: '%s' code longer than %d characters, not sent\n", proto, IR_HEX_MAX_CHARS);
        return -2;
    }

    uint32_t carrier_hz = 38000;
    uint32_t timings[IR_TIMINGS_MAX];
    size_t timing_count = 0;

    if (strstr(proto, "Sharp 48 Bit 2") || strcasecmp(proto, "Sharp 48 Bit 2") == 0) {
        carrier_hz = 38000;
        timings[timing_count++] = 3364;
        timings[timing_count++] = 1682;
        const char *h = hex;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        for (int i = 0; h[i] && timing_count < 1000; i++) {
            int val = 0;
            char c = h[i];
            if (c >= '0' && c <= '9') val = c - '0';
            else if (c >= 'a' && c <= 'f') val = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') val = c - 'A' + 10;
            else continue;
            for (int b = 3; b >= 0; b--) {
                int bit = (val >> b) & 1;
                timings[timing_count++] = 408;
                timings[timing_count++] = (bit == 0) ? 431 : 1272;
            }
        }
        timings[timing_count++] = 408;
        timings[timing_count++] = 73611;
    } else if (strstr(proto, "Sharp 15 Bit 2") || strcasecmp(proto, "Sharp 15 Bit 2") == 0) {
        carrier_hz = 37000;
        char chunk1[64] = {0}, chunk2[64] = {0};
        const char *sep = strchr(hex, '_');
        if (sep) {
            size_t c1_len = sep - hex;
            size_t c2_len = strlen(sep + 1);
            if (c1_len >= sizeof(chunk1) || c2_len >= sizeof(chunk2)) return -2;
            memcpy(chunk1, hex, c1_len);
            memcpy(chunk2, sep + 1, c2_len);
        } else {
            size_t c1_len = strlen(hex);
            if (c1_len >= sizeof(chunk1)) return -2;
            memcpy(chunk1, hex, c1_len);
        }

        timings[timing_count++] = 270;
        const char *h = chunk1;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        unsigned long val1 = strtoul(h, NULL, 16);
        for (int b = 14; b >= 0; b--) {
            int bit = (val1 >> b) & 1;
            timings[timing_count++] = (bit == 0) ? 790 : 1850;
            timings[timing_count++] = 260;
        }

        if (chunk2[0]) {
            timings[timing_count++] = 100000;
            timings[timing_count++] = 270;
            h = chunk2;
            if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
            unsigned long val2 = strtoul(h, NULL, 16);
            for (int b = 14; b >= 0; b--) {
                int bit = (val2 >> b) & 1;
                timings[timing_count++] = (bit == 0) ? 790 : 1850;
                timings[timing_count++] = 260;
            }
        }
    } else if (strstr(proto, "GoVideoO1 32 Bit") || strcasecmp(proto, "GoVideoO1 32 Bit") == 0) {
        carrier_hz = 37900;
        timings[timing_count++] = 4500;
        timings[timing_count++] = 4500;
        const char *h = hex;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        for (int i = 0; h[i] && timing_count < 1000; i++) {
            int val = 0;
            char c = h[i];
            if (c >= '0' && c <= '9') val = c - '0';
            else if (c >= 'a' && c <= 'f') val = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') val = c - 'A' + 10;
            else continue;
            for (int b = 3; b >= 0; b--) {
                int bit = (val >> b) & 1;
                timings[timing_count++] = 560;
                timings[timing_count++] = (bit == 0) ? 560 : 1690;
            }
        }
        timings[timing_count++] = 560;
        timings[timing_count++] = 45000; /* Trailing space: 45ms gap */
    } else if (strstr(proto, "Roku 32 Bit 1") || strcasecmp(proto, "Roku 32 Bit 1") == 0) {
        carrier_hz = 38000;
        timings[timing_count++] = 9000;
        timings[timing_count++] = 4500;
        const char *h = hex;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        for (int i = 0; h[i] && timing_count < 1000; i++) {
            int val = 0;
            char c = h[i];
            if (c >= '0' && c <= '9') val = c - '0';
            else if (c >= 'a' && c <= 'f') val = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') val = c - 'A' + 10;
            else continue;
            for (int b = 3; b >= 0; b--) {
                int bit = (val >> b) & 1;
                timings[timing_count++] = 562;
                timings[timing_count++] = (bit == 0) ? 562 : 1688;
            }
        }
        timings[timing_count++] = 562;
        timings[timing_count++] = 40000; /* Trailing space: 40ms gap */
    } else if (strstr(proto, "Saitek") || strcasecmp(proto, "Saitek 11 Bit") == 0) {
        carrier_hz = 38150;
        unsigned long val = strtoul(hex, NULL, 16);
        timings_add(timings, &timing_count, 1, 1874);
        timings_add(timings, &timing_count, 0, 520);
        for (int b = 10; b >= 0; b--) {
            int bit = (val >> b) & 1;
            if (bit) {
                timings_add(timings, &timing_count, 1, 460);
            } else {
                timings_add(timings, &timing_count, 0, 525);
            }
        }
        timings_add(timings, &timing_count, 0, 809);
    } else if (strstr(proto, "Sony") || strcasecmp(proto, "Sony") == 0) {
        /* Sony SIRC: the protocol name gives the bit count ("Sony 15 Bit"); the
         * code's low bits are sent MSB first and each frame lasts 45 ms. One frame is
         * both the start and the repeat sequence: receivers act only on a repeated
         * frame, so a press sends at least 3 of them (ir_press_repeat_parts()). */
        carrier_hz = 40000;
        unsigned long val = strtoul(hex, NULL, 16);
        int bits = 0;
        if (sscanf(proto, "Sony %d Bit", &bits) != 1 || bits < 1 || bits > 32) {
            const char *h = hex;
            if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
            bits = 4 * (int)strspn(h, "0123456789abcdefABCDEF");
            if (bits > 32) return -3;
        }
        timings_add(timings, &timing_count, 1, 2400);
        for (int b = bits - 1; b >= 0; b--) {
            timings_add(timings, &timing_count, 0, 600);
            timings_add(timings, &timing_count, 1, ((val >> b) & 1) ? 1200 : 600);
        }
        timings_pad_to(timings, &timing_count, 0, 45000);
    } else if (strstr(proto, "Samsung 16 and 20 Bit")) {
        /* Samsung soundbars ("0x<16 bits>_1x<20 bits>"): a 16-bit segment with a header,
         * then a 20-bit segment, both MSB first with a long space for 1 */
        carrier_hz = 38000;
        char *sep = NULL;
        unsigned long first = strtoul(hex, &sep, 16);
        if (*sep != '_' || !(sep = strchr(sep, 'x'))) return -3;
        unsigned long second = strtoul(sep + 1, NULL, 16);
        timings_add(timings, &timing_count, 1, 4500);
        timings_add(timings, &timing_count, 0, 4480);
        for (int b = 15; b >= 0; b--) {
            timings_add(timings, &timing_count, 1, 495);
            timings_add(timings, &timing_count, 0, ((first >> b) & 1) ? 1495 : 500);
        }
        timings_add(timings, &timing_count, 1, 495);
        timings_add(timings, &timing_count, 0, 4495);
        for (int b = 19; b >= 0; b--) {
            timings_add(timings, &timing_count, 1, 495);
            timings_add(timings, &timing_count, 0, ((second >> b) & 1) ? 1495 : 500);
        }
        timings_add(timings, &timing_count, 1, 495);
        timings_add(timings, &timing_count, 0, 57500);
    } else if (strstr(proto, "Toshiba 32 Bit")) {
        /* NEC framing, with the keycode's bits in send order (MSB first): one frame
         * padded to 107.87 ms, then the short repeat code while the key is held */
        carrier_hz = 38000;
        unsigned long val = strtoul(hex, NULL, 16);
        timings_add(timings, &timing_count, 1, 8990);
        timings_add(timings, &timing_count, 0, 4490);
        for (int b = 31; b >= 0; b--) {
            timings_add(timings, &timing_count, 1, 568);
            timings_add(timings, &timing_count, 0, ((val >> b) & 1) ? 1662 : 552);
        }
        timings_add(timings, &timing_count, 1, 568);
        timings_pad_to(timings, &timing_count, 0, 107870);
        const uint32_t repeat[] = { 8990, 2230, 568, 96077 };
        return ir_encode_sequences(carrier_hz, timings, timing_count, repeat, 4, parsed_repeats, out_buf, out_len);
    } else if (strstr(proto, "Cambridge 32 Bit Dual")) {
        /* Two 32-bit frames ("0x<first>_0x<second>") sent once per press, MSB first
         * with a long space for 0, then a short repeat code while the key is held */
        carrier_hz = 38000;
        char *sep = NULL;
        unsigned long frames[2];
        frames[0] = strtoul(hex, &sep, 16);
        if (*sep != '_') return -3;
        frames[1] = strtoul(sep + 1, NULL, 16);
        for (int f = 0; f < 2; f++) {
            timings_add(timings, &timing_count, 1, 9025);
            timings_add(timings, &timing_count, 0, 4750);
            for (int b = 31; b >= 0; b--) {
                timings_add(timings, &timing_count, 1, 525);
                timings_add(timings, &timing_count, 0, ((frames[f] >> b) & 1) ? 610 : 1740);
            }
            timings_add(timings, &timing_count, 1, 525);
            timings_add(timings, &timing_count, 0, 41360);
        }
        const uint32_t repeat[] = { 9025, 2283, 525, 95419 };
        return ir_encode_sequences(carrier_hz, timings, timing_count, repeat, 4, parsed_repeats, out_buf, out_len);
    } else if (strstr(proto, "RC5Ex")) {
        /* Philips RC5 extended ("0x<field,toggle,address>_1x<command,data>"): a start
         * mark, 7 bits, a 3.5 ms gap, then 12 bits padded to 95.7 ms */
        carrier_hz = 36000;
        char *sep = NULL;
        unsigned long address = strtoul(hex, &sep, 16);
        if (*sep != '_' || !(sep = strchr(sep, 'x'))) return -3;
        unsigned long command = strtoul(sep + 1, NULL, 16);
        timings_add(timings, &timing_count, 1, 900);
        timings_add_biphase(timings, &timing_count, address, 7, 900);
        timings_add(timings, &timing_count, 0, 3515);
        uint32_t command_start = timings_sum(timings, timing_count);
        timings_add_biphase(timings, &timing_count, command, 12, 900);
        timings_pad_to(timings, &timing_count, command_start, 95700);
    } else if (strstr(proto, "RC5") || strcasecmp(proto, "RC5") == 0) {
        carrier_hz = 36000;
        unsigned long val = strtoul(hex, NULL, 16);
        /* A "Toggle" code's toggle bit (bit 11 of the 13 sent) as this press has it: a
         * receiver tells a new press of a key from the key held by it. The caller keeps the
         * bit (hw_action.c, per device and protocol); 0 sends the code as stored. */
        if (toggle && strstr(proto, "Toggle")) val ^= 0x0800;
        /* Harmony "RC5 13 Bit" codes omit the first start bit, which is always 1;
         * its first half is idle line, so the frame begins with a mark */
        timings_add_biphase(timings, &timing_count, val | 0x2000, 14, 889);
        /* Pad the frame to the 113.8 ms RC-5 repeat period */
        timings_pad_to(timings, &timing_count, 0, 113792);
    } else if (is_nec_family(proto)) {
        /* Standard NEC 32-bit (also raw hex keycodes without a G: protocol) */
        carrier_hz = 38000;
        timings[timing_count++] = 9000;
        timings[timing_count++] = 4500;
        const char *h = hex;
        if (h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h += 2;
        for (int i = 0; h[i] && timing_count < 1000; i++) {
            int val = 0;
            char c = h[i];
            if (c >= '0' && c <= '9') val = c - '0';
            else if (c >= 'a' && c <= 'f') val = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') val = c - 'A' + 10;
            else continue;
            for (int b = 3; b >= 0; b--) {
                int bit = (val >> b) & 1;
                timings[timing_count++] = 560;
                timings[timing_count++] = (bit == 0) ? 560 : 1690;
            }
        }
        timings[timing_count++] = 560;
        timings[timing_count++] = 40000;
    } else if (strstr(proto, "Roku IP")) {
        fprintf(stderr, "[!] IR: 'Roku IP' is a network protocol, not IR (route via MQTT bridge to Home Assistant)\n");
        return -5;
    } else {
        /* No encoder for this protocol: an NEC frame built from its digits would be
         * a different code, so report the error instead of sending it */
        fprintf(stderr, "[!] IR: no encoder for protocol '%s', keycode not sent\n", proto);
        return -4;
    }

    if (timing_count > IR_TIMINGS_MAX) return -2;
    return ir_encode_raw(carrier_hz, timings, timing_count, parsed_repeats, out_buf, out_len);
}

/* within a quarter of want, as Sony receivers take the SIRC timings */
static int ir_us_near(uint32_t us, uint32_t want) {
    uint32_t d = us > want ? us - want : want - us;
    return d <= want / 4;
}

/* 1 when a Pronto code is a Sony SIRC frame: a carrier of 36 to 42 kHz, a 2.4 ms leader mark and
 * a 0.6 ms space, then 12 to 20 bits of a 0.6 or 1.2 ms mark and a 0.6 ms space (the last bit's
 * space is the gap to the next frame). The first sequence counts: the once sequence, else the
 * repeat sequence. */
static int ir_pronto_is_sony(const char *pronto) {
    uint16_t *w = NULL;
    size_t n = 0;
    if (parse_hex_words(pronto, &w, &n) != 0) return 0;
    int ok = n >= 4 && w[0] == 0x0000;
    uint32_t period_ns = ok ? (uint32_t)((double)(w[1] ? w[1] : 109) * 241.246 + 0.5) : 0;
    size_t pairs = ok ? (w[2] ? w[2] : w[3]) : 0;
    ok = ok && period_ns >= 23810 && period_ns <= 27778 && pairs >= 13 && pairs <= 21 && 4 + pairs * 2 <= n;
    for (size_t i = 0; ok && i < pairs; i++) {
        uint32_t mark = (uint32_t)(((uint64_t)w[4 + 2 * i] * period_ns + 500) / 1000);
        uint32_t space = (uint32_t)(((uint64_t)w[5 + 2 * i] * period_ns + 500) / 1000);
        if (i == 0) ok = ir_us_near(mark, 2400) && ir_us_near(space, 600);
        else ok = (ir_us_near(mark, 600) || ir_us_near(mark, 1200)) && (i + 1 == pairs || ir_us_near(space, 600));
    }
    free(w);
    return ok;
}

/* Frames a protocol needs per press at least: Sony receivers act only on a repeated frame. A
 * keycode names its protocol; a Pronto code is told by its timings. */
static int ir_press_floor(const char *keycode) {
    const char *p = keycode;
    while (isspace((unsigned char)*p)) p++;
    if (strncmp(p, "0000", 4) == 0) return ir_pronto_is_sony(p) ? 3 : 1;
    if (strncmp(keycode, "G:", 2) != 0) return 1;
    const char *end = strchr(keycode + 2, ':');
    if (!end) return 1;
    char proto[128];
    size_t n = (size_t)(end - (keycode + 2));
    if (n >= sizeof(proto)) return 1;
    memcpy(proto, keycode + 2, n);
    proto[n] = '\0';
    return strstr(proto, "Sony") ? 3 : 1;
}

/* A sequence location of the blob that can be sent: in the blob and with words in it */
static int ir_blob_loc_ok(const uint8_t *blob, size_t blob_len, uint16_t loc) {
    return loc >= IR_HEADER_SIZE && (size_t)loc + 4 <= blob_len && (blob[loc] || blob[loc + 1]);
}

int ir_blob_has_finish_part(const uint8_t *blob, size_t blob_len) {
    if (!blob || blob_len < IR_HEADER_SIZE) return 0;
    uint16_t start_loc = (uint16_t)((blob[10] << 8) | blob[11]);
    uint16_t finish_loc = (uint16_t)((blob[14] << 8) | blob[15]);
    return finish_loc != start_loc && ir_blob_loc_ok(blob, blob_len, finish_loc);
}

int ir_blob_has_repeat_part(const uint8_t *blob, size_t blob_len) {
    return blob && blob_len >= IR_HEADER_SIZE && ir_blob_loc_ok(blob, blob_len, (uint16_t)((blob[12] << 8) | blob[13]));
}

int ir_press_repeat_parts(const char *keycode, const uint8_t *blob, size_t blob_len, int press_min_repeats) {
    if (!keycode || !blob || blob_len < IR_HEADER_SIZE) return 0;
    /* A learned code (F<carrier>P<mark>S<space>...) goes out once whatever the count, as on a
     * stock Hub, where its record carries min_repeat 0 */
    int32_t t[4];
    if ((keycode[0] == 'F' || keycode[0] == 'f') && ir_parse_harmony_raw(keycode, NULL, t, 4) >= 4) return 0;

    int n = press_min_repeats < 0 ? IR_PRESS_MIN_REPEATS_DEFAULT : press_min_repeats;
    if (n > IR_PRESS_MIN_REPEATS_MAX) n = IR_PRESS_MIN_REPEATS_MAX;

    /* The locations as the sender resolves them (ir_i2s.c): no start sequence means the first
     * one (a Pronto code with a repeat sequence only), no repeat sequence means the start */
    uint16_t start_loc = (uint16_t)((blob[10] << 8) | blob[11]);
    if (start_loc < IR_HEADER_SIZE || (size_t)start_loc + 2 > blob_len) start_loc = IR_HEADER_SIZE;
    uint16_t repeat_loc = (uint16_t)((blob[12] << 8) | blob[13]);
    int floor = ir_press_floor(keycode);

    if (!ir_blob_loc_ok(blob, blob_len, repeat_loc)) {
        /* No repeat part (a Pronto code with a once sequence only, a "G:...:(code)()()" keycode):
         * the frame goes out once whatever N, as a stock Hub's hal sends a packet without a
         * repeat sequence; a Sony code still gets its floor */
        return floor - 1;
    }
    if (start_loc == repeat_loc) {
        /* The frame is the repeat part (stock: no start part): a press sends it max(N, 1) times */
        if (n < floor) n = floor;
        return n - 1;
    }
    /* The frame, then N repeat parts (for NEC types the short repeat code); a Sony code given as
     * a once and a repeat sequence still sends three frames */
    return n < floor - 1 ? floor - 1 : n;
}

int ir_press_waits_for_hold(const char *keycode, const uint8_t *blob, size_t blob_len, int press_min_repeats) {
    if (!keycode) return 0;
    int32_t t[4];
    if ((keycode[0] == 'F' || keycode[0] == 'f') && ir_parse_harmony_raw(keycode, NULL, t, 4) >= 4) return 1;
    if (ir_press_floor(keycode) > 1) return 0;
    /* a code without a repeat part: its press is the frame alone at any N, and only holds repeat it */
    if (blob && blob_len >= IR_HEADER_SIZE && !ir_blob_has_repeat_part(blob, blob_len)) return 1;
    return press_min_repeats == 0;
}

void ir_free_encoded(uint8_t *buf) {
    if (buf) free(buf);
}
