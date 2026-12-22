/* The IR protocol table as a file (ir_tables.h, plan-remote-ir.md Phase 1): the compiled table
 * packs and loads back unchanged, a keycode encodes to the same blob with the loaded table as with
 * the compiled one, and a file that is cut, changed or points out of its pools is refused.
 *
 * Build: cc -Ipayload/source tests/test_ir_tables.c payload/source/ir_encoder.c payload/source/ir_tables.c
 */
#include "ir_encoder.h"
#include "ir_tables.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_crc(uint8_t *buf, size_t len) {
    uint32_t c = ir_tables_crc32(buf, len - 4);
    for (int i = 0; i < 4; i++) buf[len - 4 + i] = (uint8_t)(c >> (8 * i));
}

static int same_tables(const ir_tables_t *a, const ir_tables_t *b) {
    if (a->atom_count != b->atom_count || a->bit_enc_count != b->bit_enc_count ||
        a->ir_seg_count != b->ir_seg_count || a->code_seg_count != b->code_seg_count ||
        a->seg_ref_count != b->seg_ref_count || a->seg_ids_len != b->seg_ids_len ||
        a->proto_names_len != b->proto_names_len || a->proto_count != b->proto_count)
        return 0;
    if (memcmp(a->atom_pool, b->atom_pool, a->atom_count * sizeof(int32_t)) != 0) return 0;
    for (size_t i = 0; i < a->bit_enc_count; i++)
        if (a->bit_encs[i].off != b->bit_encs[i].off || a->bit_encs[i].len != b->bit_encs[i].len) return 0;
    for (size_t i = 0; i < a->code_seg_count; i++)
        if (a->code_segs[i].off != b->code_segs[i].off || a->code_segs[i].len != b->code_segs[i].len) return 0;
    for (size_t i = 0; i < a->ir_seg_count; i++) {
        const ir_ir_seg_t *x = &a->ir_segs[i], *y = &b->ir_segs[i];
        if (x->hdr_off != y->hdr_off || x->hdr_len != y->hdr_len || x->trl_off != y->trl_off ||
            x->trl_len != y->trl_len || x->enc_off != y->enc_off || x->num_syms != y->num_syms ||
            x->bits_per_sym != y->bits_per_sym || x->toggle_pos != y->toggle_pos || x->total_us != y->total_us)
            return 0;
    }
    for (size_t i = 0; i < a->seg_ref_count; i++)
        if (a->seg_refs[i].id_off != b->seg_refs[i].id_off || a->seg_refs[i].is_ir != b->seg_refs[i].is_ir ||
            a->seg_refs[i].idx != b->seg_refs[i].idx)
            return 0;
    if (memcmp(a->seg_ids, b->seg_ids, a->seg_ids_len) != 0) return 0;
    if (memcmp(a->proto_names, b->proto_names, a->proto_names_len) != 0) return 0;
    for (size_t i = 0; i < a->proto_count; i++)
        if (a->protos[i].carrier_hz != b->protos[i].carrier_hz || a->protos[i].name_off != b->protos[i].name_off ||
            a->protos[i].seg_off != b->protos[i].seg_off || a->protos[i].seg_len != b->protos[i].seg_len)
            return 0;
    return 1;
}

static const char *const KEYCODES[] = {
    "G:NEC 48 Bit:(0x1897827D00FF)(Repeat)():3",
    "G:Microsoft 30 Bit:()(0x20004123)():3",
    "G:Microsoft 36 Bit:()(0x414003D04)(1x400000000):3",
    "G:Logitech 24 Bit:()(0x123456)():3",
    "G:Denon 12 Bit:()(0xE72_0xF8D):3",
    "G:Bell 16 Bit:(Start)(0xBBFB)():3",
    "G:Medion 18 Bit:()(0x2)():3",
};

int main(void) {
    const ir_tables_t *builtin = ir_encoder_tables();
    assert(builtin->proto_count > 600);

    uint8_t *file = NULL;
    size_t len = 0;
    assert(ir_tables_pack(builtin, &file, &len) == 0);
    assert(len > 40 && len < IR_TABLES_MAX_BYTES);
    printf("[*] packed table: %zu bytes, %zu protocols\n", len, builtin->proto_count);

    ir_tables_t loaded;
    assert(ir_tables_load(file, len, &loaded) == 0);
    assert(same_tables(builtin, &loaded));

    /* the same blob from the loaded table, with and without a toggle */
    for (size_t k = 0; k < sizeof(KEYCODES) / sizeof(KEYCODES[0]); k++) {
        for (int toggle = 0; toggle <= 1; toggle++) {
            uint8_t *a = NULL, *b = NULL;
            size_t al = 0, bl = 0;
            int ra = ir_encode_harmony_keycode_toggle(KEYCODES[k], 3, toggle, &a, &al);
            assert(ir_encoder_set_tables(&loaded) == NULL);
            int rb = ir_encode_harmony_keycode_toggle(KEYCODES[k], 3, toggle, &b, &bl);
            assert(ir_encoder_set_tables(NULL) == &loaded);
            assert(ra == rb);
            if (ra == 0) assert(al == bl && memcmp(a, b, al) == 0);
            ir_free_encoded(a);
            ir_free_encoded(b);
        }
    }
    ir_tables_free(&loaded);

    /* refused: cut, a changed byte (CRC), another format, an offset out of its pool */
    assert(ir_tables_load(file, len - 1, &loaded) != 0);
    file[100] ^= 0x55;
    assert(ir_tables_load(file, len, &loaded) != 0);
    file[100] ^= 0x55;
    file[4] = 9;
    put_crc(file, len);
    assert(ir_tables_load(file, len, &loaded) != 0);
    file[4] = IR_TABLES_FORMAT;
    /* the first bit encoding's offset (right after the atoms) past the atom pool */
    size_t enc_at = 40 + builtin->atom_count * 4;
    file[enc_at] = 0xFF;
    file[enc_at + 1] = 0xFF;
    put_crc(file, len);
    assert(ir_tables_load(file, len, &loaded) != 0);
    free(file);

    /* without a table a table protocol is not sent (a remote before the Hub sent it) */
    static const ir_tables_t empty = { 0 };
    ir_encoder_set_tables(&empty);
    uint8_t *x = NULL;
    size_t xl = 0;
    assert(ir_encode_harmony_keycode("G:Logitech 24 Bit:()(0x123456)():3", 3, &x, &xl) != 0);
    ir_encoder_set_tables(NULL);

    printf("[+] test_ir_tables passed\n");
    return 0;
}
