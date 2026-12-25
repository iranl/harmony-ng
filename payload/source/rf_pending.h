#ifndef RF_PENDING_H
#define RF_PENDING_H

/* What changed since the last push, for the RF status (docs/API.md 7.1, "sync_pending_changes").
 *
 * hub_daemon only says that a push is due (rf_sync_pending.flag). What changed is not written down
 * at each save: hub_rf keeps what the remotes received (rf_pushed.json: a name and a hash per device
 * and activity, a hash of the buttons and the settings per slot) and compares the files with it. So
 * a device saved five times is one change, one added and removed again is none, an import counts
 * what differs, and hub_rf alone writes the file, once per push that changed something. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RF_PENDING_LIST_MAX 20   /* changes in the status, the others are counted */
#define RF_PENDING_JSON_MAX 2560 /* bytes of the list in the status */

/* hub_rf starts: with no push due and nothing kept yet, the remotes have the files as they are */
void rf_pending_start(void);

/* Around a config push. Begin: before it reads any file. End: reached has bit <slot> set for each
 * remote that has the whole push; complete: no remote the push waits for is left. */
void rf_pending_push_begin(void);
void rf_pending_push_end(uint32_t reached, bool complete);

/* The slot's remote has the settings in its file (it ACKed them, or sent them itself) */
void rf_pending_settings_sent(uint8_t slot);

/* The notice goes, or stays for the changes that are left */
void rf_pending_settle(void);

/* The changes the paired remotes do not have, as a JSON array of at most RF_PENDING_JSON_MAX bytes;
 * *omitted counts those left out. Returns how many there are in all, -1 while that is not known
 * (nothing was pushed since the update to this version). */
int rf_pending_changes_json(char *out, size_t len, int *omitted);

#ifdef __cplusplus
}
#endif

#endif /* RF_PENDING_H */
