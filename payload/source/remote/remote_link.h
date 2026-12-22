#ifndef REMOTE_LINK_H
#define REMOTE_LINK_H

#include <stdbool.h>
#include <stdint.h>

/* RF link quality, measured from what the remote observes over the last 30 s */
typedef enum {
    LINK_OK,         /* bars 1-4 */
    LINK_NO_HUB,     /* the CC2544 reports the link lost */
    LINK_HUB_SILENT  /* the radio link is up, but the Hub doesn't answer */
} link_state_t;

typedef struct {
    link_state_t state;
    int bars;        /* 1-4 */
    int status_pct;  /* CC2544 link reports saying established; -1 without reports */
    int reply_pct;   /* sync queries the Hub answered within 1 s; -1 without queries */
} link_quality_t;

void link_note_status(bool established, uint64_t now_ms);
void link_note_query(uint8_t seq, uint64_t now_ms);
/* Returns when the answered query was sent, 0 when no query in the last second matches */
uint64_t link_note_reply(uint8_t seq, uint64_t now_ms);
void link_quality(uint64_t now_ms, link_quality_t *q);
void link_reset(void);

/* The send indicator, like the LED of Logitech's own remotes: the signal bars light from the
 * moment a command frame goes out until the Hub acknowledges it, and a held key keeps them lit
 * until its release is acknowledged. Only key frames sent with keyAckEnabled are acknowledged by
 * the Hub (RF_MSG_ACK); other commands (screen buttons, holds, keys without the setting) light
 * the bars for LINK_TX_MIN_MS, or while their key is held. An acknowledgement that never comes
 * turns the bars red for LINK_TX_FAILED_MS. Sending never waits for any of this: the RF code
 * only records the events here, the UI loop draws the state. */
typedef enum { LINK_TX_IDLE, LINK_TX_SENDING, LINK_TX_FAILED } link_tx_t;

#define LINK_TX_MIN_MS    40   /* shortest time lit: two or three frames of the LCD */
#define LINK_TX_FAILED_MS 300
#define LINK_TX_ACK_MS    45   /* one wait for RF_MSG_ACK, as rf_send_button_event() waits */
#define LINK_TX_HELD_MS   1000 /* a key held with no frame for this long counts as released */

/* A command frame goes out. value: 1 press, 2 hold, 0 release, -1 a command with no release.
 * With ack the frame asked for RF_MSG_ACK: the bars stay lit until link_tx_acked() or the
 * deadline of link_tx_ack_retry(). */
void link_tx_sent(int value, bool ack, uint64_t now_ms);
/* The first wait ran out and the frame was sent again: wait LINK_TX_ACK_MS more, in the background */
void link_tx_ack_retry(uint64_t now_ms);
void link_tx_acked(uint64_t now_ms);
link_tx_t link_tx_state(uint64_t now_ms);
/* Milliseconds until link_tx_state() changes with time alone, -1 when it won't */
int link_tx_next_ms(uint64_t now_ms);
void link_tx_reset(void);
/* A pipe that turns readable when another thread changed the send state, for the UI loop's
 * select(); -1 if it could not be made. link_tx_wake_drain() empties it. */
int link_tx_wake_fd(void);
void link_tx_wake_drain(void);

#endif
