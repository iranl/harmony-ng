#ifndef HUB_KEY_CHANNEL_H
#define HUB_KEY_CHANNEL_H

/*
 * Key events from hub_rf to hub_daemon: one UNIX datagram per event (press, hold, release) on
 * HUB_KEY_SOCK, read in order by one thread of hub_daemon. A datagram is a JSON object:
 *
 *   {"seq": 12, "ts": 5839211, "dts": 5839213, "slot": 1, "button": "VolumeUp", "action": "press",
 *    "deviceId": "3", "command": "VolumeUp", "commandId": "c_1a2b3c4d", "transport": "ir"}
 *
 * seq counts the events hub_rf sent since it started; ts is CLOCK_MONOTONIC in ms when hub_rf
 * received the key from the remote (the same clock in both processes): the read of its RF
 * packet, or for a long or double press the moment it was decided. dts is when hub_rf handed the
 * event to this channel; kd 1 marks a key that binds a longPress or a doublePress, and its press
 * or tap carries kts, the key-down it decided (GET /api/latency, key_latency.h). deviceId and command
 * are present when hub_rf mapped the key to a device command; commandId, transport and plugin
 * when the mapping has them (a stale commandId falls back to the command name within transport
 * and plugin; a name two commands share sends the first match, never refused). A press or tap
 * that matches no command of the device is logged once. action "tap" is a screen button or
 * a device page command of a touchscreen remote: the device command once, no button event.
 *
 * screenButton is the position of an on-screen button, in the list the remote shows (the activity's
 * buttons or favorites, or a device page): button is then the command's name, not a key's. A
 * physical key has none.
 *
 * hub_daemon sends the device command and gives the button event, as POST /api/ir-send and
 * POST /api/button-press do, without the gaps between commands that sequences get
 * (interDeviceDelay, interKeyDelay, holdInterKeyDelay). A press or hold older than HUB_KEY_STALE_MS is skipped:
 * by then the remote has sent the next repeat or the release, and running it late is what
 * makes a key run on after the user let go. A release always runs.
 *
 * HUB_KEY_STALE_MS was 300: a press that waited that long behind the send of the key before it
 * (an infrared command with repeats takes longer than that) was dropped, and a key pressed
 * right after another did nothing.
 */
#define HUB_KEY_SOCK      "/tmp/hub_daemon_keys.sock"
#define HUB_KEY_STALE_MS  1000
#ifndef HUB_KEY_MAX_DGRAM /* a test sets a smaller one to reach the limit with real fields */
#define HUB_KEY_MAX_DGRAM 512
#endif

#endif /* HUB_KEY_CHANNEL_H */
