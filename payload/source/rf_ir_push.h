#ifndef HARMONY_RF_IR_PUSH_H
#define HARMONY_RF_IR_PUSH_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Infrared from a screen remote's own emitter (plan-remote-ir.md, issue #682), hub_rf's side.
 *
 * A remote that reports RF_CAP_IR_TX gets, after its config push, two blobs (rf_blob.h): the
 * IR protocol table (ir_tables.h, once: it answers RF_BLOB_HAVE while its CRC is the same) and its
 * IR config (ir_remote_config.h): every IR command whose port has IR_PORT_REMOTE, and the keys,
 * screen buttons, favorites and device page entries it may send by itself. Commands the Hub
 * starts (activity steps, the web UI, MQTT, Home Assistant, and keys the remote did not send)
 * reach the remote as RF_MSG_IR_PLAY with the code's index (rf_ir_play()).
 */

/* After a config push to slot (rf_config_push.c): the protocol table and the IR config, when
 * the remote can send IR. 0 sent or nothing to send, -1 the remote stopped answering. */
int rf_ir_push_after_config(uint8_t slot, uint8_t cfg_ver);

/* A VERSION_REPORT from slot with its config version: when hub_rf does not know that the remote
 * holds this version's IR config (it restarted), it checks from a thread of its own (the remote
 * answers "have" to blobs it holds: a few frames). Called on the RF thread, never blocks. */
void rf_ir_note_version_report(uint8_t slot, uint8_t cfg_ver);

/* Results of rf_ir_play() */
#define RF_IR_PLAY_OK          0
#define RF_IR_PLAY_NO_CODE     (-1) /* the command is not an IR command bound to "RF remote" */
#define RF_IR_PLAY_NO_REMOTE   (-2) /* no paired remote that can send IR holds the IR config */
#define RF_IR_PLAY_UNREACHABLE (-3) /* the remote did not answer (asleep, out of range) */
#define RF_IR_PLAY_FAILED      (-4) /* the remote answered that it could not send it */
#define RF_IR_PLAY_BUSY        (-5) /* an RF OTA or a learn is on */

/* Asks a remote to send a command's code: slot 1..6, or 0 for the remote that started the
 * running activity, else the one heard last. action RF_IR_ACT_*, toggle 0/1 or -1 (the
 * remote's own). *used_slot (may be NULL) gets the slot asked. Waits for the remote's ACK. */
int rf_ir_play(int slot, const char *dev_id, const char *cmd, const char *cmd_id, int action, int toggle,
               int *used_slot);

/* POST /api/rf/ir-play with its JSON body {"slot", "deviceId", "command", "commandId", "action":
 * "tap"|"press"|"release", "toggle"}: the HTTP status, *out the answer's JSON body (malloc'd) */
int rf_ir_play_api(const char *body, char **out);

/* A remote asked for the running activity (RF_MSG_ACTIVITY_REQUEST): it is the one that plays
 * the activity's IR steps */
void rf_ir_note_activity_slot(uint8_t slot);

/* A complete RF_BLOB_KIND_IR_LEARNED blob from slot (rf_blob.c): to hub_daemon's inbox when it
 * is a raw code. On the RF thread; one local HTTP call (2 s at most). */
void rf_ir_learned_received(uint8_t slot, const uint8_t *code, size_t len);

/* "irTx"/"irRx" and the IR config state of a slot, for GET /api/rf/status */
void rf_ir_status_json(uint8_t slot, cJSON *obj);

/* The packed protocol table (built once), for the tests: NULL when it cannot be packed */
const uint8_t *rf_ir_protocols_blob(size_t *len);
/* The IR config of slot (malloc'd) for the tests and the push: 0, or -1 out of memory */
int rf_ir_build_config(uint8_t slot, uint8_t cfg_ver, uint8_t **out, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_RF_IR_PUSH_H */
