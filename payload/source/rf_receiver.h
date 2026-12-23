#ifndef HARMONY_RF_RECEIVER_H
#define HARMONY_RF_RECEIVER_H

/*
 * The receiver on a remote's volume keys (RF_MSG_RECEIVER_INFO, rf_proto.h): its volume, mute,
 * sound mode, input and incoming signal, for the remote's screen.
 *
 * hub_daemon writes what the devices report to RF_RECEIVER_STATE_FILE (device_state.c). The
 * device a remote shows is the one its own VolumeUp key reaches in the running activity
 * (rf_keymap_volume_device()), so two remotes may show different devices, and a device that
 * reports nothing shows nothing.
 */

#include "rf_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RF_RECEIVER_STATE_FILE "/tmp/device_audio.json"

typedef struct {
    uint8_t flags;   /* RF_RCV_SHOWN | RF_RCV_MUTED */
    uint8_t percent; /* 0 to 100, or RF_RCV_NO_VOLUME */
    char id[RF_RCV_ID_LEN + 1];
    char level[RF_RCV_LEVEL_LEN + 1];
    char mode[RF_RCV_TEXT_LEN + 1];
    char signal[RF_RCV_TEXT_LEN + 1];
    char input[RF_RCV_TEXT_LEN + 1];
} rf_receiver_info_t;

/* From the activity sync loop: reads a changed state file, works out what each remote should
 * show and starts the sends that differ from what it acknowledged. */
void rf_receiver_poll(void);

/* A frame came from the slot (the remote is awake): what it did not acknowledge goes again at the
 * next poll. restarted: its VERSION_REPORT, a remote that (re)started and shows nothing. */
void rf_receiver_remote_heard(uint8_t slot, int restarted);

/* Tests: another state file, and everything sent forgotten */
void rf_receiver_set_state_file(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* HARMONY_RF_RECEIVER_H */
