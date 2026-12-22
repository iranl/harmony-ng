#ifndef HARMONY_IR_TABLES_H
#define HARMONY_IR_TABLES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The IR protocol table of the keycode encoder (ir_encoder.c): the record types of
 * ir_protocols_gen.h, and the whole table as one set of pointers. The Hub compiles the generated
 * table in (ir_protocols_gen.h); a screen remote gets the same table from the Hub as a file
 * (RF blob kind RF_BLOB_KIND_IR_PROTOCOLS, plan-remote-ir.md) and loads it with ir_tables_load(), so
 * both encode a keycode the same way.
 */

typedef struct {
    uint16_t off;
    uint8_t len;
} ir_atom_slice_t;

typedef struct {
    uint16_t hdr_off;
    uint8_t hdr_len;
    uint16_t trl_off;
    uint8_t trl_len;
    uint16_t enc_off;
    uint16_t num_syms;
    uint8_t bits_per_sym;
    uint8_t toggle_pos; /* toggle bit, counted from the first bit sent; 0xFF: none */
    uint32_t total_us;
} ir_ir_seg_t;

typedef struct {
    uint16_t id_off; /* into ir_seg_ids */
    uint8_t is_ir;
    uint16_t idx; /* into ir_ir_segs (is_ir) or ir_code_segs */
} ir_seg_ref_t;

typedef struct {
    uint32_t carrier_hz;
    uint16_t name_off; /* into ir_proto_names */
    uint16_t seg_off; /* into ir_seg_refs */
    uint8_t seg_len;
} ir_proto_def_t;

typedef struct {
    const int32_t *atom_pool;
    size_t atom_count;
    const ir_atom_slice_t *bit_encs;
    size_t bit_enc_count;
    const ir_ir_seg_t *ir_segs;
    size_t ir_seg_count;
    const ir_atom_slice_t *code_segs;
    size_t code_seg_count;
    const ir_seg_ref_t *seg_refs;
    size_t seg_ref_count;
    const char *seg_ids; /* NUL-separated, ends with a NUL */
    size_t seg_ids_len;
    const char *proto_names; /* NUL-separated, ends with a NUL */
    size_t proto_names_len;
    const ir_proto_def_t *protos; /* sorted by name, case ignored (bsearch) */
    size_t proto_count;
} ir_tables_t;

#define IR_TABLES_COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))
/* The ir_tables_t of the arrays ir_protocols_gen.h defines */
#define IR_TABLES_FROM_GEN                                                                          \
    {                                                                                               \
        ir_atom_pool, IR_TABLES_COUNT_OF(ir_atom_pool), ir_bit_encs, IR_TABLES_COUNT_OF(ir_bit_encs), \
        ir_ir_segs, IR_TABLES_COUNT_OF(ir_ir_segs), ir_code_segs, IR_TABLES_COUNT_OF(ir_code_segs), \
        ir_seg_refs, IR_TABLES_COUNT_OF(ir_seg_refs), ir_seg_ids, sizeof(ir_seg_ids),               \
        ir_proto_names, sizeof(ir_proto_names), ir_proto_table, IR_TABLES_COUNT_OF(ir_proto_table)  \
    }

/*
 * The table as a file ("HIRT", little endian, no padding):
 *   [0..3]   "HIRT"
 *   [4..5]   IR_TABLES_FORMAT
 *   [6..7]   0
 *   [8..39]  eight uint32 counts: atoms, bit encodings, IR segments, code segments, segment
 *            references, bytes of segment ids, bytes of protocol names, protocols
 *   then the arrays in that order: atoms int32; bit encodings and code segments off u16 + len
 *   u8; IR segments hdr_off u16, hdr_len u8, trl_off u16, trl_len u8, enc_off u16, num_syms
 *   u16, bits_per_sym u8, toggle_pos u8, total_us u32; references id_off u16, is_ir u8, idx
 *   u16; the two string pools as they are; protocols carrier_hz u32, name_off u16, seg_off u16,
 *   seg_len u8
 *   last     CRC-32 (IEEE, as rf_crc32()) of everything before it, uint32
 */
#define IR_TABLES_MAGIC "HIRT"
#define IR_TABLES_FORMAT 1
/* The largest file either side takes: the table of archive commit f2d8adca packs to ~65 KB */
#define IR_TABLES_MAX_BYTES (256u * 1024u)

/* Packs t into a new buffer (*out, malloc'd, the caller frees it). 0, or -1 out of memory or for
 * a count that does not fit the format. */
int ir_tables_pack(const ir_tables_t *t, uint8_t **out, size_t *out_len);

/* Loads a packed table: checks the CRC, the counts and that every offset stays in its pool (the
 * encoder then reads it without checks of its own), and that the protocols are sorted. *t points
 * into one allocation, which ir_tables_free() releases. 0, or -1 for a file that is not a valid
 * table (nothing is allocated then). */
int ir_tables_load(const uint8_t *buf, size_t len, ir_tables_t *t);
void ir_tables_free(ir_tables_t *t);

/* CRC-32 (IEEE 802.3, reflected, init and final xor 0xFFFFFFFF), the same as rf_crc32() */
uint32_t ir_tables_crc32(const uint8_t *data, size_t len);

/* The encoder's table (ir_encoder.c): the compiled one on the Hub; on a remote (built with
 * IR_TABLES_NO_BUILTIN) an empty one until ir_encoder_set_tables(). Never NULL. */
const ir_tables_t *ir_encoder_tables(void);
/* Puts t in place for the encoder (NULL: the compiled one, or the empty one) and returns the one
 * it replaces (NULL when that was the compiled or empty one), which the caller may free once no
 * encode runs with it any more. */
const ir_tables_t *ir_encoder_set_tables(const ir_tables_t *t);

/* The compiled table for a program that does not link the encoder (hub_rf packs it for the
 * remotes): ir_tables_builtin.c */
const ir_tables_t *ir_tables_builtin(void);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_IR_TABLES_H */
