#ifndef HARMONY_BT_SCRIPT_H
#define HARMONY_BT_SCRIPT_H

/* Saved Bluetooth scripts (a command whose code is "BT:SCRIPT:<script>", docs/API.md 3.5). One step
 * a line, as the web UIs run them: "TEXT words" types the words, "KEY name" taps a key, "WAIT ms"
 * waits 0 to 10000 ms; blank lines and lines starting with '#' are skipped. */

#define BT_SCRIPT_PREFIX     "BT:SCRIPT:"
#define BT_SCRIPT_PREFIX_LEN 10
#define BT_SCRIPT_MAX_ACTIVE 4
#define BT_SCRIPT_WAIT_MAX_MS 10000

/* Starts the script on the host bdaddr, on its own thread: never waits for it. 0 when it started,
 * -2 when a line of it is no step (nothing is sent), HW_ERR_QUEUE_FULL when a script still runs on
 * that host (two would mix their keys) or BT_SCRIPT_MAX_ACTIVE run, -1 without memory or thread. */
int bt_script_start(const char *device_id, const char *bdaddr, const char *script);

/* Stops the scripts of one device, or all (device_id NULL). A text hub_btstack already types is
 * typed to its end. */
void bt_script_cancel(const char *device_id);

/* Scripts running now */
int bt_script_active_count(void);

#endif /* HARMONY_BT_SCRIPT_H */
