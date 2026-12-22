#ifndef HARMONY_RF_BLOB_H
#define HARMONY_RF_BLOB_H

/* Blob transfer over RF (RF_MSG_BLOB_*, rf_proto.h): one sender for the Hub -> remote blobs (the
 * IR protocol table and IR config, plan-remote-ir.md; remote plugin packages, plan-remote-
 * plugins.md) and the receiver of the remote -> Hub blobs (a learned IR code).
 *
 * Hub -> remote: START, then the remote's choice of the windowed OTA data frames
 * (rf_send_windowed(), rf_ota.h) or stop-and-wait RF_MSG_BLOB_CHUNK frames, then END with the
 * SHA-256; the remote installs before it ACKs the END. One transfer at a time on the Hub. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "rf_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The outcome of rf_blob_send() */
typedef enum {
    RF_BLOB_SENT = 0,     /* the remote has it and installed it */
    RF_BLOB_HELD = 1,     /* the remote held the same blob already (RF_BLOB_HAVE): nothing sent */
    RF_BLOB_REFUSED = -1, /* the remote answered with a status: *status (and *detail) say which */
    RF_BLOB_NO_ANSWER = -2, /* no ACK to START, a chunk or END (asleep, out of range): can resume */
    RF_BLOB_LOCAL = -3,   /* the file, the size, or a transfer that runs: err says which */
} rf_blob_result_t;

/* Sends the open file f (size bytes, read from its start) to slot as a blob of kind and fmt.
 * progress (may be NULL) gets the bytes the remote has, label names the transfer in the log.
 * status and detail (may be NULL) get the remote's last status and its payload[2]. Blocks; on
 * the caller's thread. The caller holds no RF lock; the power mode is RF_PM_TRANSFER meanwhile. */
rf_blob_result_t rf_blob_send(FILE *f, uint32_t size, uint8_t slot, uint8_t kind, uint8_t fmt,
                              void (*progress)(uint32_t sent, uint32_t total), const char *label,
                              uint8_t *status, uint8_t *detail, char *err, size_t err_sz);

/* The same for a buffer (written to a file in /tmp first: the windowed sender reads a file) */
rf_blob_result_t rf_blob_send_buf(const uint8_t *data, size_t len, uint8_t slot, uint8_t kind, uint8_t fmt,
                                  const char *label, uint8_t *status, char *err, size_t err_sz);

/* A blob transfer to a remote runs (the OTA waits for it to end) */
bool rf_blob_busy(void);

/* The text of a RF_BLOB_* status, for logs and API answers */
const char *rf_blob_status_text(uint8_t status);

/* hub_rf's RF thread: a RF_MSG_BLOB_* frame from a remote. Answers it (ACK), and hands a complete
 * RF_BLOB_KIND_IR_LEARNED blob to rf_ir_learned_received() (rf_ir_push.h). Never blocks. */
void rf_blob_handle_frame(uint8_t slot, uint8_t type, uint8_t seq, uint8_t flags, const uint8_t *payload);

#ifdef __cplusplus
}
#endif

#endif
