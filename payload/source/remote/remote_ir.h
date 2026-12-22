#ifndef REMOTE_IR_H
#define REMOTE_IR_H

#include <stdbool.h>
#include <stdint.h>
#include "../rf_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Infrared from the remote's own emitter and receiver (plan-remote-ir.md, issue #682).
 *
 * The Hub sends the IR protocol table and an IR config (rf_ir_push.c, RF blobs 0x40..0x42); both
 * are kept in REMOTE_IR_DIR, outside the update. A key, screen button, favourite or device page
 * entry that the config binds is sent from here at once, and its frame to the Hub carries
 * RF_FLAG_IR_SENT (and RF_FLAG_IR_TOGGLE), so the Hub does not ask for it again. The Hub asks for
 * other sends with RF_MSG_IR_PLAY. The config counts only while its version is the remote's
 * config version (g_config_version).
 */

#define REMOTE_IR_DIR        "/data/ir"
#define REMOTE_IR_PROTO_FILE REMOTE_IR_DIR "/protocols.bin"
#define REMOTE_IR_CFG_FILE   REMOTE_IR_DIR "/config.bin"

/* Loads what the Hub sent before; starts the IR worker */
void remote_ir_init(void);

/* RF_CAP_IR_TX / RF_CAP_IR_RX for the version report: the emitter and the receiver are there
 * (Linux 6.18 only: the stock kernel's capture device is not known to work) */
uint32_t remote_ir_caps(void);

/* A Hub frame of types RF_MSG_BLOB_START..RF_MSG_IR_PLAY: true when it was one (it is answered) */
bool remote_ir_handle_frame(const rf_frame_t *f);

/* An RF_MSG_ACK from the Hub, for a learned code's transfer */
void remote_ir_note_ack(const rf_frame_t *f);

/* value: 1 press, 2 hold, 0 release, -1 tap. Returns the frame flags to add (RF_FLAG_IR_SENT,
 * RF_FLAG_IR_TOGGLE) when the remote sends (or sent) the key's code, else 0. */
uint8_t remote_ir_key(uint16_t key_code, int value);
uint8_t remote_ir_screen_button(const char *act_id, uint8_t idx, bool favorite, int value);
uint8_t remote_ir_device_cmd(const char *dev_id, uint8_t idx, int value);

/* Settings > System > Learn infrared is listening (remote_ui_ir_learn.c) */
extern volatile bool g_ir_learning;

/* Stops a send in progress (an update starts, the remote suspends) */
void remote_ir_stop(void);
/* A send or a learn is running: no suspend */
bool remote_ir_busy(void);

/* Main loop, every pass: the radio's power mode while an activity switches (the Hub's IR_PLAY
 * frames then come at once), a blob transfer that went quiet */
void remote_ir_tick(uint64_t now_ms);

/* Sends a learned code (raw text) to the Hub's inbox (RF_BLOB_IR_LEARNED). From a thread of the
 * caller's (it waits for ACKs). 0 delivered. */
int remote_ir_send_learned(const char *code);

/* Plays a code given as it is (a learned code before it is saved) from the emitter, once */
int remote_ir_play_code(const char *keycode);

/* remote_ir_rx.c */
bool remote_ir_rx_available(void);

#ifdef __cplusplus
}
#endif

#endif /* REMOTE_IR_H */
