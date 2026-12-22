#ifndef HARMONY_IR_REMOTE_CONFIG_H
#define HARMONY_IR_REMOTE_CONFIG_H

/*
 * The IR config a screen remote sends from (RF blob RF_BLOB_KIND_IR_CONFIG, plan-remote-ir.md): every
 * IR command bound to "RF remote" (IR_PORT_REMOTE) as a code, and the keys, screen buttons,
 * favorites and device page entries the remote may send on its own (one plain IR command each,
 * no long or double press, no layer that overrides the key). Built by hub_rf (rf_ir_push.c),
 * read by remote_ui (remote_ir.c). Little endian, no padding:
 *
 *   [0]     IR_RCFG_FORMAT
 *   [1]     the config version it belongs to (the remote sends by itself only while it equals
 *           the version of its pushed config)
 *   [2..3]  devices D, [4..5] codes C, [6..7] contexts X, [8..9] bindings B
 *   D x     device: len u8, id (no NUL)
 *   C x     code: device u16 (index into the devices), pressMinRepeats u8 (0xFF: not set),
 *           repeats u8 (the code header's N), flags u8 (IR_RCODE_*), len u16, keycode (no NUL)
 *   X x     context: type u8 (IR_RCTX_*), len u8, id (no NUL)
 *   B x     binding: kind u8 (IR_RBIND_*), context u8 (index), key u16 (the hard key's code,
 *           the button's index, or the device page entry's index), code u16 (index)
 *
 * A learned code (RF blob RF_BLOB_KIND_IR_LEARNED, remote to Hub) is the Harmony raw string of the
 * learned press, F<carrier hex>P<mark hex>S<space hex>... (ir_rx_decode.h), as text, no NUL.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define IR_RCFG_FORMAT      1
#define IR_RCFG_HDR_BYTES   10
#define IR_RCFG_MAX_CODES   1024
#define IR_RCFG_MAX_CTX     255
#define IR_RCFG_MAX_BINDS   4096
#define IR_RCFG_ID_MAX      63
#define IR_RCFG_CODE_MAX    8192 /* the longest keycode string (a long learned code) */
#define IR_RCFG_MAX_BYTES   (512u * 1024u) /* the largest IR config either side takes */

#define IR_RCODE_FIRE_ONCE  0x01 /* the command class is fire_once: a held key sends one press */
#define IR_RCODE_PER_HOLD   0x02 /* the device's repeatPerHold: a held key steps once per hold */

#define IR_RCTX_ACTIVITY    0x00 /* an activity id ("-1": no activity) */
#define IR_RCTX_DEVICE      0x01 /* a device id (the device browser) */

#define IR_RBIND_KEY        0x00 /* a hard key in an activity */
#define IR_RBIND_SCREEN     0x01 /* a screen button of an activity */
#define IR_RBIND_FAVORITE   0x02 /* a favorite of an activity */
#define IR_RBIND_DEVCMD     0x03 /* a device page entry */

#define IR_RPMR_UNSET       0xFF

/* A parsed blob: pointers into it, checked once by ir_rcfg_parse() */
typedef struct {
    const uint8_t *blob;
    size_t len;
    uint8_t version;
    uint16_t dev_count, code_count, ctx_count, bind_count;
    size_t dev_off, code_off, ctx_off, bind_off;
} ir_rcfg_t;

static inline uint16_t ir_rcfg_u16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* 0 when blob is a whole, valid IR config of IR_RCFG_FORMAT; every index in it is in range */
static inline int ir_rcfg_parse(const uint8_t *blob, size_t len, ir_rcfg_t *c) {
    if (!blob || !c || len < IR_RCFG_HDR_BYTES || blob[0] != IR_RCFG_FORMAT) return -1;
    memset(c, 0, sizeof(*c));
    c->blob = blob;
    c->len = len;
    c->version = blob[1];
    c->dev_count = ir_rcfg_u16(blob + 2);
    c->code_count = ir_rcfg_u16(blob + 4);
    c->ctx_count = ir_rcfg_u16(blob + 6);
    c->bind_count = ir_rcfg_u16(blob + 8);
    if (c->code_count > IR_RCFG_MAX_CODES || c->ctx_count > IR_RCFG_MAX_CTX || c->bind_count > IR_RCFG_MAX_BINDS)
        return -1;
    size_t p = IR_RCFG_HDR_BYTES;
    c->dev_off = p;
    for (unsigned i = 0; i < c->dev_count; i++) {
        if (p + 1 > len || blob[p] > IR_RCFG_ID_MAX || p + 1 + blob[p] > len) return -1;
        p += 1 + blob[p];
    }
    c->code_off = p;
    for (unsigned i = 0; i < c->code_count; i++) {
        if (p + 7 > len || ir_rcfg_u16(blob + p) >= c->dev_count) return -1;
        size_t kl = ir_rcfg_u16(blob + p + 5);
        if (kl == 0 || kl > IR_RCFG_CODE_MAX || p + 7 + kl > len) return -1;
        p += 7 + kl;
    }
    c->ctx_off = p;
    for (unsigned i = 0; i < c->ctx_count; i++) {
        if (p + 2 > len || blob[p + 1] > IR_RCFG_ID_MAX || p + 2 + blob[p + 1] > len) return -1;
        p += 2 + blob[p + 1];
    }
    c->bind_off = p;
    if (p + (size_t)c->bind_count * 6 != len) return -1;
    for (unsigned i = 0; i < c->bind_count; i++, p += 6) {
        if (blob[p] > IR_RBIND_DEVCMD || blob[p + 1] >= c->ctx_count || ir_rcfg_u16(blob + p + 4) >= c->code_count)
            return -1;
    }
    return 0;
}

/* The i-th entry of a list of length-prefixed records (devices: prefix at 0, contexts: at 1);
 * walks from the list's start, so callers keep their own index when they need many */
static inline const uint8_t *ir_rcfg_nth(const ir_rcfg_t *c, size_t off, unsigned i, int code_list) {
    size_t p = off;
    for (unsigned k = 0; k < i; k++) {
        if (code_list) p += 7 + ir_rcfg_u16(c->blob + p + 5);
        else if (off == c->ctx_off) p += 2 + c->blob[p + 1];
        else p += 1 + c->blob[p];
    }
    return c->blob + p;
}

#endif /* HARMONY_IR_REMOTE_CONFIG_H */
