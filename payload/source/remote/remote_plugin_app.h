#ifndef HARMONY_REMOTE_PLUGIN_APP_H
#define HARMONY_REMOTE_PLUGIN_APP_H

/* The app runtime of remote plugins (docs/REMOTE_PLUGINS.md): an app runs as its own process
 * beside remote_ui. Until the runtime is there, apps are refused at install. */

#include <stdbool.h>
#include <stddef.h>
#include "rf_proto.h"
#include "remote_plugin_pkg.h"

/* An app package that passed the common checks: can this remote run it? 0 or RF_PLUGIN_ERR_* */
int remote_plugin_app_install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz);
/* Makes the app's data folder its own (its uid) */
void remote_plugin_app_prepare_data(const char *data_dir);
/* The app with this id runs (any app when id is NULL) */
bool remote_plugin_app_running(const char *id);
/* Starts an installed app; from_hub: the Hub asked (RF_PLUGIN_OP_LAUNCH). 0 or RF_PLUGIN_ERR_* */
int remote_plugin_app_launch(const char *id, int entry, const char *args, bool from_hub);
/* Stops the app with this id, or the running one when id is NULL. 0 or RF_PLUGIN_ERR_* */
int remote_plugin_app_stop_id(const char *id);
/* The Hub asks the user to open an app (the remote shows a prompt, never opens by itself) */
int remote_plugin_app_prompt(const char *id, int reason);
/* RF thread: an RF_MSG_PLUGIN_DATA fragment from the Hub */
void remote_plugin_app_rf_data(const rf_frame_t *f);
/* Main loop */
void remote_plugin_app_tick(void);

#endif
