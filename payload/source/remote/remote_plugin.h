#ifndef HARMONY_REMOTE_PLUGIN_H
#define HARMONY_REMOTE_PLUGIN_H

/* Remote plugins on the remote (docs/REMOTE_PLUGINS.md): the blob receiver (RF_MSG_BLOB_*), the
 * package installer for themes and apps, and RF_MSG_PLUGIN_CTRL. Linux 6.18 remotes only: on the
 * stock kernel a blob is refused at its start and the version report carries 0 in bytes 10/11. */

#include <stdbool.h>
#include <stdint.h>
#include "rf_proto.h"

/* Where plugin themes and apps live. Themes go beside the built-in ones (remote_theme.c reads
 * them as any theme); a plugin theme's folder holds its manifest.json, a built-in one none. */
#define RPLUGIN_THEME_DIR     "/data/themes"
#define RPLUGIN_APP_DIR       "/data/plugins"
#define RPLUGIN_DATA_DIR      "/data/plugin-data"
/* remote_ui's own work folder: root's, mode 0700, never a link (apps run under other uids and
 * may write /tmp: a link there would make root write through it) */
#define RPLUGIN_WORK_DIR      "/tmp/.rplugin"
#define RPLUGIN_BLOB_PATH     RPLUGIN_WORK_DIR "/blob"
#define RPLUGIN_LIST_PATH     RPLUGIN_WORK_DIR "/list"
#define RPLUGIN_UNPACK_DIR    RPLUGIN_WORK_DIR "/unpack"
#define RPLUGIN_RESULT_PATH   RPLUGIN_WORK_DIR "/result"  /* of a request over USB */
/* Free space kept on /data after an install, for a remote firmware update (remote_ui.new and
 * its backup, the package scripts). Phase 0 of the plan measures the real need; until then a
 * generous value. */
#define RPLUGIN_DATA_RESERVE  (4u * 1024u * 1024u)
/* Free RAM kept in /tmp besides the blob and its unpacked files */
#define RPLUGIN_TMP_RESERVE   (2u * 1024u * 1024u)
/* A blob without data for this long is dropped (the bitmap stays for a resume of the same blob) */
#define RPLUGIN_BLOB_IDLE_MS  60000

/* RF thread: a frame of RF_MSG_BLOB_START/CHUNK/END or RF_MSG_PLUGIN_CTRL. True when handled. */
bool remote_plugin_handle_frame(const rf_frame_t *f);
/* RF thread: a windowed data frame (header RF_OTA_HDR_DATA) while a blob is open; true when taken */
bool remote_plugin_blob_data(const uint8_t *pkt);
/* A blob transfer is open (the streamed config push leaves the power mode alone then) */
bool remote_plugin_blob_active(void);
/* Main loop: drops a blob that went quiet */
void remote_plugin_tick(void);

/* VERSION_REPORT payload[10] and [11] (0 on the stock kernel) */
uint8_t remote_plugin_api_version(void);
uint8_t remote_theme_api_version(void);

/* A feature a theme may list in "needs" that this firmware draws (rows.flat, layout.grid, ...) */
int remote_theme_need_ok(const char *feature);

/* A plugin theme (a folder of RPLUGIN_THEME_DIR with a manifest.json) */
bool remote_plugin_theme_installed(const char *id);

/* Installs an unpacked, checked package (exposed for tests): returns 0 or an RF_PLUGIN_ERR_* */
int remote_plugin_install_dir(const char *dir, char *err, size_t err_sz);
/* Removes a plugin theme or app; a theme in use (now, day or night) becomes Classic first */
int remote_plugin_remove(const char *id);
/* Sets a plugin or built-in theme by name (RF_THEME_SLOT_*), saves the settings */
int remote_plugin_set_theme(const char *id, int slot);

/* Recursive helpers (exposed for tests): copy a package tree, remove one */
int rplugin_copy_tree(const char *src, const char *dst);
int rplugin_remove_tree(const char *path);

#endif
