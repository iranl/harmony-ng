#ifndef HARMONY_RF_PLUGIN_H
#define HARMONY_RF_PLUGIN_H

/* Remote plugins in hub_rf (docs/REMOTE_PLUGINS.md): sends a package to a remote as a blob
 * (RF_MSG_BLOB_*), runs RF_MSG_PLUGIN_CTRL requests, collects the remote's plugin list, and passes
 * RF_MSG_PLUGIN_DATA between the remote and hub_daemon's gateway. hub_daemon checks a package and
 * stages it in RF_PLUGIN_STAGE_DIR; hub_rf takes no other path. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rf_proto.h"

#define RF_PLUGIN_STAGE_DIR "/tmp/rplugin_hub"
#define RF_PLUGIN_LIST_MAX  64

typedef struct {
    char id[RF_PLUGIN_ID_MAX + 1];
    uint8_t type;      /* RF_PLUGIN_TYPE_* */
    uint8_t flags;     /* RF_PLUGIN_FLAG_* */
    uint8_t ver[3];
} rf_plugin_entry_t;

/* The remote's room for plugins from its RF_PLUGIN_OP_LIST_END, in KB; 0 = not reported */
typedef struct {
    uint32_t data_free_kb;  /* free on /data */
    uint32_t data_keep_kb;  /* what an install leaves free on /data */
    uint32_t tmp_free_kb;   /* free in /tmp, where a package is received and unpacked */
    uint32_t tmp_need_kb;   /* what a package needs in /tmp besides its own size */
} rf_plugin_space_t;

/* A staged package path hub_rf accepts: RF_PLUGIN_STAGE_DIR/<name>.tar.gz, no "..", no link */
bool rf_plugin_stage_path_ok(const char *path);

/* Starts sending the package at path to slot in the background. 0 = started; -1 = busy (another
 * blob, an update or a config push), -2 = the remote takes no packages, -3 = bad path */
int rf_plugin_install_start(int slot, const char *path, const char *id);
/* A blob transfer runs (the config push and the OTA wait for it) */
bool rf_plugin_busy(void);
/* The last or current transfer as a JSON object; returns the length or -1 */
int rf_plugin_status_json(char *buf, size_t len);

/* One RF_MSG_PLUGIN_CTRL request, waiting for the remote's ACK. Returns 0 and *status (0 or an
 * RF_PLUGIN_ERR_*) when it answered, -1 when it did not. */
int rf_plugin_ctrl(int slot, uint8_t op, uint8_t arg, const char *id, uint8_t *status);
/* Asks the remote for its plugins and waits up to timeout_ms for the whole list. Returns the
 * count (0..max) or -1 when no complete list came. */
int rf_plugin_list(int slot, rf_plugin_entry_t *out, int max, int timeout_ms);
/* The room the remote reported with its last complete list on slot (zeros before one) */
void rf_plugin_space(int slot, rf_plugin_space_t *out);
/* The app a remote reported as running ("" for none) and its RF_APP_STATE_* */
int rf_plugin_app_state(int slot, char *id, size_t id_sz);

/* rf_main.c: RF_MSG_PLUGIN_CTRL and RF_MSG_PLUGIN_DATA frames from a remote */
void rf_plugin_note_ctrl(uint8_t slot, const rf_frame_t *f);
void rf_plugin_note_data(uint8_t slot, const rf_frame_t *f);

/* Sends one gateway message (at most RF_PLUGIN_MSG_MAX bytes) to the app on a remote as
 * RF_MSG_PLUGIN_DATA fragments. 0 when every fragment was ACKed. */
int rf_plugin_send_data(int slot, const uint8_t *msg, size_t len);

#endif
