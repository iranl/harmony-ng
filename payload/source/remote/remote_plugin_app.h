#ifndef HARMONY_REMOTE_PLUGIN_APP_H
#define HARMONY_REMOTE_PLUGIN_APP_H

/* The app runtime of remote plugins (docs/REMOTE_PLUGINS.md): an app runs as its own process
 * beside remote_ui (remote_app_proto.h). Also the Apps picker of the status bar menu. */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include "rf_proto.h"
#include "remote_plugin_pkg.h"

/* An app package that passed the common checks: can this remote run it? 0 or RF_PLUGIN_ERR_* */
int remote_plugin_app_install_check(const char *dir, const rpkg_manifest_t *m, char *err, size_t err_sz);
/* The app's own uid, given at its first install or start (APP_UID_TABLE); (uid_t)-1 none */
uid_t remote_plugin_app_uid(const char *id);
/* Kills every process of an installed app's uid and keeps the uid; true when none is left */
bool remote_plugin_app_kill(const char *id);
/* The app is removed: its processes end, what its uid left in /tmp goes, its uid is free again */
void remote_plugin_app_forget(const char *id);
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
/* Main loop: the app's messages, pause on a blank screen, the heartbeat, its end */
void remote_plugin_app_tick(void);
/* The app's socket for the main loop's select(), -1 without an app */
int remote_plugin_app_fd(void);

/* An app is in front: it owns the screen (render_frame draws its canvas) */
bool remote_plugin_app_foreground(void);
/* Draws the app's last frame into g_backbuffer (render_frame, under the render lock) */
void remote_plugin_app_draw(void);
/* A hard key (Linux code, value 0 release, 1 press, 2 repeat): true when the app or leaving it
 * used it. Keys the manifest does not list go on to the Hub; Back leaves an app that does not
 * take it. */
bool remote_plugin_app_key(int code, int value);
/* A touch (HNG_TOUCH_*): true while an app is in front, which then owns the screen */
bool remote_plugin_app_touch(int action, int x, int y);
/* The Activities or Devices key: the app in front stops */
void remote_plugin_app_leave(void);

/* Installed apps that show in the Apps picker (0 on the stock kernel) */
int remote_plugin_app_count(void);
void ui_apps_open(void);
void ui_apps_close(void);
bool ui_apps_active(void);
void render_apps(void);
bool ui_apps_handle_key(int code);
void ui_apps_handle_tap(int x, int y);

#endif
