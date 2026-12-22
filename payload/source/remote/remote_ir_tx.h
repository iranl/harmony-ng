#ifndef REMOTE_IR_TX_H
#define REMOTE_IR_TX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The emitter of a Harmony Elite or Ultimate: /dev/ir (build/kernel6_remote/drivers/harmony_ir.c
 * on Linux 6.18, the stock ir driver before it). McBSP0 shifts a bit pattern out to the IR LED.
 *
 * The bitstream encoder is the one patykolak wrote for issue #682 (fork branch feat/remote-ir,
 * remote_ir.c), read back from the stock /usr/bin/hal (mcbsp_ir_pulse_bits and its writer):
 *   - each carrier period is n bits (an even n from 2 to 72, remote_ir_pulse_bits()): the first
 *     ceil(n * duty / 100) are 1 in a mark, the rest 0; a space is all 0
 *   - the bit clock: ioctl(IR_SET_FREQ, 31250000 / bit period in ns), a value, not a pointer
 *   - write() the bits, most significant bit of each byte first, then IR_START and IR_WAIT
 *   - the stream: the lead-in silence of the code's header, the start sequence, the repeat
 *     sequence as often as asked, the finish sequence, each padded to a whole byte, then 32
 *     zero bits.
 * The code is the Hub's encoded blob (ir_encoder.h): a 16-byte header (period in ns at [1..4],
 * duty in percent at [5], lead-in silence in us at [6..7], the start, repeat and finish sequence
 * offsets at [10..15]) and the sequences, each a big-endian word count and words (bit 15 a mark,
 * the low 15 bits microseconds).
 *
 * Unlike the fork, a held key here goes on until its release: the press is written as its start
 * part, then repeat parts are written ahead while the key is down (the 6.18 driver sends a buffer
 * written while busy as a transfer of its own; the gap between them repeats the last word, a
 * zero), then the finish part.
 */

#define REMOTE_IR_DEVICE    "/dev/ir"
#define REMOTE_IR_SET_FREQ  0x40044e20 /* _IOW('N', 0x20, int) */
#define REMOTE_IR_START     0x40044e21 /* _IOW('N', 0x21, int) */
#define REMOTE_IR_WAIT      0x40044e22 /* _IOW('N', 0x22, int) */

#define REMOTE_IR_MCBSP_HZ   150000000u
#define REMOTE_IR_BITCLK_MAX 1200000u
#define REMOTE_IR_MAX_BYTES  (1024u * 1024u) /* the most one write() takes */

/* The bits per carrier period for a carrier of period_ns (an even 2..72; 0: none fits);
 * *bit_ns gets the bit period */
unsigned remote_ir_pulse_bits(uint32_t period_ns, uint32_t *bit_ns);

/* A code's bitstream in three parts: head (lead-in silence and start), one repeat part, tail
 * (finish part, then 32 zero bits). Each part malloc'd (rep NULL when the code has no repeat
 * sequence of its own: the start again then), clock the IR_SET_FREQ value, rep_us the repeat
 * part's length on air. */
typedef struct {
    uint8_t *head, *rep, *tail;
    size_t head_len, rep_len, tail_len;
    uint32_t clock;
    uint32_t rep_us;
} remote_ir_bits_t;

int remote_ir_bits_make(const uint8_t *blob, size_t blob_len, remote_ir_bits_t *out);
void remote_ir_bits_free(remote_ir_bits_t *b);

/* Whether the emitter can be opened */
int remote_ir_tx_available(void);

/*
 * One press, from the caller's thread (the IR worker): the head, at least min_parts repeat
 * parts, more while *held stays set (checked every few ms; 60 s at most), then the tail. held
 * NULL: a tap. 0 when it went out, -1 when the emitter failed.
 */
int remote_ir_tx_press(const remote_ir_bits_t *b, int min_parts, volatile int *held);

#ifdef __cplusplus
}
#endif

#endif /* REMOTE_IR_TX_H */
