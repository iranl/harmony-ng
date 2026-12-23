/* The IR protocol table as a file: ir_tables.h. */
#include "ir_tables.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define HDR_BYTES 40
#define SLICE_BYTES 3
#define IR_SEG_BYTES 16
#define REF_BYTES 5
#define PROTO_BYTES 9

uint32_t ir_tables_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void put16(uint8_t **p, uint16_t v) {
    (*p)[0] = (uint8_t)v;
    (*p)[1] = (uint8_t)(v >> 8);
    *p += 2;
}

static void put32(uint8_t **p, uint32_t v) {
    for (int i = 0; i < 4; i++) (*p)[i] = (uint8_t)(v >> (8 * i));
    *p += 4;
}

static uint16_t get16(const uint8_t **p) {
    uint16_t v = (uint16_t)((*p)[0] | ((*p)[1] << 8));
    *p += 2;
    return v;
}

static uint32_t get32(const uint8_t **p) {
    uint32_t v = (uint32_t)(*p)[0] | ((uint32_t)(*p)[1] << 8) | ((uint32_t)(*p)[2] << 16) | ((uint32_t)(*p)[3] << 24);
    *p += 4;
    return v;
}

static size_t packed_size(const size_t c[8]) {
    return HDR_BYTES + c[0] * 4 + c[1] * SLICE_BYTES + c[2] * IR_SEG_BYTES + c[3] * SLICE_BYTES + c[4] * REF_BYTES +
           c[5] + c[6] + c[7] * PROTO_BYTES + 4;
}

int ir_tables_pack(const ir_tables_t *t, uint8_t **out, size_t *out_len) {
    if (!t || !out || !out_len) return -1;
    size_t c[8] = { t->atom_count, t->bit_enc_count, t->ir_seg_count, t->code_seg_count,
                    t->seg_ref_count, t->seg_ids_len, t->proto_names_len, t->proto_count };
    for (int i = 0; i < 8; i++) {
        if (c[i] > 0xFFFFu * 4u) return -1; /* every offset in the format is 16-bit */
    }
    size_t len = packed_size(c);
    if (len > IR_TABLES_MAX_BYTES) return -1;
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) return -1;
    uint8_t *p = buf;
    memcpy(p, IR_TABLES_MAGIC, 4);
    p += 4;
    put16(&p, IR_TABLES_FORMAT);
    put16(&p, 0);
    for (int i = 0; i < 8; i++) put32(&p, (uint32_t)c[i]);
    for (size_t i = 0; i < t->atom_count; i++) put32(&p, (uint32_t)t->atom_pool[i]);
    for (size_t i = 0; i < t->bit_enc_count; i++) {
        put16(&p, t->bit_encs[i].off);
        *p++ = t->bit_encs[i].len;
    }
    for (size_t i = 0; i < t->ir_seg_count; i++) {
        const ir_ir_seg_t *s = &t->ir_segs[i];
        put16(&p, s->hdr_off);
        *p++ = s->hdr_len;
        put16(&p, s->trl_off);
        *p++ = s->trl_len;
        put16(&p, s->enc_off);
        put16(&p, s->num_syms);
        *p++ = s->bits_per_sym;
        *p++ = s->toggle_pos;
        put32(&p, s->total_us);
    }
    for (size_t i = 0; i < t->code_seg_count; i++) {
        put16(&p, t->code_segs[i].off);
        *p++ = t->code_segs[i].len;
    }
    for (size_t i = 0; i < t->seg_ref_count; i++) {
        put16(&p, t->seg_refs[i].id_off);
        *p++ = t->seg_refs[i].is_ir;
        put16(&p, t->seg_refs[i].idx);
    }
    memcpy(p, t->seg_ids, t->seg_ids_len);
    p += t->seg_ids_len;
    memcpy(p, t->proto_names, t->proto_names_len);
    p += t->proto_names_len;
    for (size_t i = 0; i < t->proto_count; i++) {
        put32(&p, t->protos[i].carrier_hz);
        put16(&p, t->protos[i].name_off);
        put16(&p, t->protos[i].seg_off);
        *p++ = t->protos[i].seg_len;
    }
    put32(&p, ir_tables_crc32(buf, len - 4));
    *out = buf;
    *out_len = len;
    return 0;
}

static int slice_ok(ir_atom_slice_t s, size_t atoms) {
    return (size_t)s.off + s.len <= atoms;
}

/* A string pool: not empty and ends with a NUL, so every offset into it reads a terminated string */
static int pool_ok(const char *pool, size_t len) {
    return len > 0 && pool[len - 1] == '\0';
}

/* Round n up to a multiple of 8, the alignment every array of the allocation starts on */
static size_t align8(size_t n) {
    return (n + 7u) & ~(size_t)7u;
}

int ir_tables_load(const uint8_t *buf, size_t len, ir_tables_t *t) {
    if (!buf || !t || len < HDR_BYTES + 4 || len > IR_TABLES_MAX_BYTES) return -1;
    if (memcmp(buf, IR_TABLES_MAGIC, 4) != 0) return -1;
    const uint8_t *p = buf + 4;
    if (get16(&p) != IR_TABLES_FORMAT) return -1;
    (void)get16(&p);
    size_t c[8];
    for (int i = 0; i < 8; i++) {
        c[i] = get32(&p);
        if (c[i] > IR_TABLES_MAX_BYTES) return -1;
    }
    if (packed_size(c) != len) return -1;
    const uint8_t *crc_at = buf + len - 4;
    if (get32(&crc_at) != ir_tables_crc32(buf, len - 4)) return -1;

    size_t sz_atoms = align8(c[0] * sizeof(int32_t));
    size_t sz_enc = align8(c[1] * sizeof(ir_atom_slice_t));
    size_t sz_irs = align8(c[2] * sizeof(ir_ir_seg_t));
    size_t sz_code = align8(c[3] * sizeof(ir_atom_slice_t));
    size_t sz_refs = align8(c[4] * sizeof(ir_seg_ref_t));
    size_t sz_ids = align8(c[5]);
    size_t sz_names = align8(c[6]);
    size_t sz_protos = align8(c[7] * sizeof(ir_proto_def_t));
    size_t total = sz_atoms + sz_enc + sz_irs + sz_code + sz_refs + sz_ids + sz_names + sz_protos;
    uint8_t *mem = (uint8_t *)calloc(1, total ? total : 1);
    if (!mem) return -1;

    int32_t *atoms = (int32_t *)mem;
    ir_atom_slice_t *encs = (ir_atom_slice_t *)(mem + sz_atoms);
    ir_ir_seg_t *irs = (ir_ir_seg_t *)(mem + sz_atoms + sz_enc);
    ir_atom_slice_t *codes = (ir_atom_slice_t *)(mem + sz_atoms + sz_enc + sz_irs);
    ir_seg_ref_t *refs = (ir_seg_ref_t *)(mem + sz_atoms + sz_enc + sz_irs + sz_code);
    char *ids = (char *)(mem + sz_atoms + sz_enc + sz_irs + sz_code + sz_refs);
    char *names = ids + sz_ids;
    ir_proto_def_t *protos = (ir_proto_def_t *)(names + sz_names);

    for (size_t i = 0; i < c[0]; i++) atoms[i] = (int32_t)get32(&p);
    for (size_t i = 0; i < c[1]; i++) {
        encs[i].off = get16(&p);
        encs[i].len = *p++;
    }
    for (size_t i = 0; i < c[2]; i++) {
        irs[i].hdr_off = get16(&p);
        irs[i].hdr_len = *p++;
        irs[i].trl_off = get16(&p);
        irs[i].trl_len = *p++;
        irs[i].enc_off = get16(&p);
        irs[i].num_syms = get16(&p);
        irs[i].bits_per_sym = *p++;
        irs[i].toggle_pos = *p++;
        irs[i].total_us = get32(&p);
    }
    for (size_t i = 0; i < c[3]; i++) {
        codes[i].off = get16(&p);
        codes[i].len = *p++;
    }
    for (size_t i = 0; i < c[4]; i++) {
        refs[i].id_off = get16(&p);
        refs[i].is_ir = *p++;
        refs[i].idx = get16(&p);
    }
    memcpy(ids, p, c[5]);
    p += c[5];
    memcpy(names, p, c[6]);
    p += c[6];
    for (size_t i = 0; i < c[7]; i++) {
        protos[i].carrier_hz = get32(&p);
        protos[i].name_off = get16(&p);
        protos[i].seg_off = get16(&p);
        protos[i].seg_len = *p++;
    }

    /* Every offset the encoder follows, checked once here */
    int ok = pool_ok(ids, c[5]) && pool_ok(names, c[6]);
    for (size_t i = 0; ok && i < c[1]; i++) ok = slice_ok(encs[i], c[0]);
    for (size_t i = 0; ok && i < c[3]; i++) ok = slice_ok(codes[i], c[0]);
    for (size_t i = 0; ok && i < c[2]; i++) {
        const ir_ir_seg_t *s = &irs[i];
        unsigned bps = s->bits_per_sym;
        ok = (bps == 1 || bps == 2 || bps == 4) && (size_t)s->enc_off + (1u << bps) <= c[1] &&
             slice_ok((ir_atom_slice_t){ s->hdr_off, s->hdr_len }, c[0]) &&
             slice_ok((ir_atom_slice_t){ s->trl_off, s->trl_len }, c[0]) &&
             (s->toggle_pos == 0xFF || (bps == 1 && s->toggle_pos < s->num_syms));
    }
    for (size_t i = 0; ok && i < c[4]; i++) {
        ok = refs[i].id_off < c[5] && refs[i].is_ir <= 1 && refs[i].idx < (refs[i].is_ir ? c[2] : c[3]);
    }
    for (size_t i = 0; ok && i < c[7]; i++) {
        ok = protos[i].name_off < c[6] && (size_t)protos[i].seg_off + protos[i].seg_len <= c[4];
        if (ok && i > 0) ok = strcasecmp(names + protos[i - 1].name_off, names + protos[i].name_off) < 0;
    }
    if (!ok) {
        free(mem);
        return -1;
    }
    memset(t, 0, sizeof(*t));
    t->atom_pool = atoms;
    t->atom_count = c[0];
    t->bit_encs = encs;
    t->bit_enc_count = c[1];
    t->ir_segs = irs;
    t->ir_seg_count = c[2];
    t->code_segs = codes;
    t->code_seg_count = c[3];
    t->seg_refs = refs;
    t->seg_ref_count = c[4];
    t->seg_ids = ids;
    t->seg_ids_len = c[5];
    t->proto_names = names;
    t->proto_names_len = c[6];
    t->protos = protos;
    t->proto_count = c[7];
    return 0;
}

void ir_tables_free(ir_tables_t *t) {
    if (!t) return;
    free((void *)t->atom_pool); /* the start of the one allocation */
    memset(t, 0, sizeof(*t));
}
