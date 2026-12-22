#ifndef REMOTE_IR_RX_H
#define REMOTE_IR_RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REMOTE_IR_RX_DEVICE      "/dev/snd/pcmC0D0c"
/* The capture's format (remote_ir_rx.c). Until the receiver is verified on hardware, learning is
 * offered only on a remote that has this file (issue #682: no samples arrive on 6.18 yet). */
#define REMOTE_IR_RX_FORMAT_FILE "/data/ir/rx_format"

#define REMOTE_IR_RX_TIMEOUT    -2 /* no light before the timeout */
#define REMOTE_IR_RX_CANCELLED  -3
#define REMOTE_IR_RX_WEAK       -5 /* light, but too little or too short to be a code */
#define REMOTE_IR_RX_ERR        -1 /* the receiver failed */
#define REMOTE_IR_RX_NO_DATA    -6 /* the capture gives no samples at all (no bit clock) */

/*
 * One press: waits up to timeout_ms for light, records the press (until 250 ms without light,
 * 1.5 s at most) and decodes it into out as a Harmony raw string (F<carrier>P..S..), every
 * frame of it. 0, or REMOTE_IR_RX_*. *cancel set ends it (checked every 100 ms).
 */
int remote_ir_rx_capture(char *out, size_t outlen, int timeout_ms, volatile int *cancel, uint32_t *carrier_hz);

/* 1 when two learned presses are the same code: their first frames have the same marks and
 * spaces, each within 200 us or 25 %, and carriers within 10 % (repeat frames differ with how
 * long the key was held, so they do not count) */
int remote_ir_rx_same(const char *a, const char *b);

#ifdef __cplusplus
}
#endif

#endif /* REMOTE_IR_RX_H */
