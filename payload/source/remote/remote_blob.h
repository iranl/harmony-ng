#ifndef REMOTE_BLOB_H
#define REMOTE_BLOB_H

/* Blob transfer over RF, the remote's side (RF_MSG_BLOB_*, rf_proto.h; the Hub's is rf_blob.h).
 *
 * The receiver of the Hub's blobs: one at a time, into a file of the kind's, by windowed OTA data
 * frames or stop-and-wait chunks, kept for a resume when the Hub stops; checked (size, CRC32,
 * SHA-256) and handed to its kind's install function before the END is ACKed. A kind registers
 * itself (remote_blob_register()): the IR kinds (remote_ir.c); the remote plugin packages
 * (remote_plugin.c of plan-remote-plugins.md) take the same frames.
 *
 * And the sender of a remote -> Hub blob (a learned IR code): stop-and-wait, small blobs only. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../rf_proto.h"

typedef struct {
    uint8_t kind;          /* RF_BLOB_KIND_* */
    const char *path;      /* where the blob is received (in /tmp); the install function gets it */
    /* START: RF_BLOB_OK to take a blob of fmt, size bytes and that CRC32, RF_BLOB_HAVE when this
     * one is held already, else the status to refuse it with (RF_BLOB_BAD_KIND, RF_BLOB_NO_SPACE,
     * RF_BLOB_TOO_LARGE, RF_BLOB_BUSY). On the RF thread: no long work. */
    uint8_t (*accept)(uint8_t fmt, uint32_t size, uint32_t crc);
    /* END, after the checks: installs the file at path (and removes it); RF_BLOB_OK, or a status
     * (RF_BLOB_INSTALL_FAILED with *detail). On the RF thread, before the ACK: the Hub waits
     * 8 s for it, three times. */
    uint8_t (*install)(const char *path, uint8_t *detail);
} remote_blob_kind_t;

/* Adds a kind (at most 8; k must stay valid). From remote_ui's start. */
void remote_blob_register(const remote_blob_kind_t *k);

/* RF thread: RF_MSG_BLOB_START/CHUNK/END from the Hub; true when f was one (and is answered) */
bool remote_blob_handle_frame(const rf_frame_t *f);

/* RF thread: a windowed data frame (header RF_OTA_HDR_DATA) while a blob is open; true when taken */
bool remote_blob_data(const uint8_t *pkt);

/* A blob from the Hub is open (the streamed config push leaves the power mode alone then) */
bool remote_blob_active(void);

/* Main loop: closes a blob that went quiet (kept for a resume) */
void remote_blob_tick(uint64_t now_ms);

/* Every RF_MSG_ACK from the Hub (remote_rf_sync.c): the answers remote_blob_send() waits for */
void remote_blob_note_ack(const rf_frame_t *f);

/* Sends data (at most 64 KB) to the Hub as a blob of kind and fmt; waits for the answers (a few
 * seconds at most). 0, or -1 with *status (may be NULL) the Hub's status, 0xFF no answer. Not on
 * the RF thread. */
int remote_blob_send(uint8_t kind, uint8_t fmt, const uint8_t *data, size_t len, uint8_t *status);

#endif
