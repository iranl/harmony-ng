#ifndef HARMONY_BT_SCRIPT_H
#define HARMONY_BT_SCRIPT_H

/* Saved Bluetooth scripts (a command whose code is "BT:SCRIPT:<script>", docs/API.md 3.5). One step
 * a line, as the web UIs run them: "TEXT words" types the words, "KEY name" taps a key, "WAIT ms"
 * waits 0 to 10000 ms; blank lines and lines starting with '#' are skipped. */

#include <stddef.h>

#define BT_SCRIPT_PREFIX     "BT:SCRIPT:"
#define BT_SCRIPT_PREFIX_LEN 10
#define BT_SCRIPT_MAX_ACTIVE 4
#define BT_SCRIPT_WAIT_MAX_MS 10000
#define BT_SCRIPT_MAX_LEN 1013 /* bytes of a script a save takes */

/* 0 when every line is a step and there is at least one, else the number of the first line that is
 * none (the last line when the script has no step at all) */
int bt_script_check(const char *script);

/* For a save: 0 when the script can run, or -1 with the reason in err */
int bt_script_check_save(const char *script, char *err, size_t err_len);

/* Starts the script on the host bdaddr, on its own thread: never waits for it. 0 when it started,
 * HW_ERR_BT_SCRIPT_BAD when a line of it is no step (nothing is sent), HW_ERR_BT_SCRIPT_BUSY when a
 * script still runs on that host (two would mix their keys) or BT_SCRIPT_MAX_ACTIVE run, -1 without
 * memory or thread. Each step waits until hub_btstack says it went out (bt_ack.h) and the script
 * stops at the first that did not: a KEY as first step wakes a disconnected host and waits for it. */
int bt_script_start(const char *device_id, const char *bdaddr, const char *script);
/* The same through hub_btstack instance inst (bt_route.h; NULL or "": the default one) */
int bt_script_start_to(const char *device_id, const char *inst, const char *bdaddr, const char *script);

/* Stops the scripts of one device, or all (device_id NULL). A text hub_btstack already types is
 * typed to its end. */
void bt_script_cancel(const char *device_id);

/* Scripts running now */
int bt_script_active_count(void);

#endif /* HARMONY_BT_SCRIPT_H */
