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
#ifndef RPLUGIN_THEME_DIR     /* a test build points these into a folder of its own */
#define RPLUGIN_THEME_DIR     "/data/themes"
#endif
#ifndef RPLUGIN_APP_DIR
#define RPLUGIN_APP_DIR       "/data/plugins"
#endif
#ifndef RPLUGIN_DATA_DIR
#define RPLUGIN_DATA_DIR      "/data/plugin-data"
#endif
/* remote_ui's own work folder: root's, mode 0700, never a link (apps run under other uids and
 * may write /tmp: a link there would make root write through it). Made at the first tick, before
 * an app can run. A test build puts it, and the trigger files, in a folder of its own. */
#ifndef RPLUGIN_WORK_DIR
#define RPLUGIN_WORK_DIR      "/tmp/.rplugin"
#endif
/* The requests of tools/remote_plugin.py over USB: <dir>/trigger_plugin_{install,remove,run,stop} */
#ifndef RPLUGIN_TRIGGER_DIR
#define RPLUGIN_TRIGGER_DIR   "/tmp"
#endif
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
/* The theme step of a remote firmware update over RF (remote_rf_ota.c), as a shell command: each
 * theme of the update replaces /data/themes/<name>, except one the user removed
 * (/data/themes/.<name>.removed) or replaced with a package (a manifest.json without "bundled").
 * Loose files in /data/themes go. deploy_remote.py does the same over USB. */
#ifndef RPLUGIN_OTA_PKG_THEMES
#define RPLUGIN_OTA_PKG_THEMES "/tmp/remote_ota_pkg/themes"
#endif
#define RPLUGIN_OTA_THEME_SYNC_SH \
    "mkdir -p " RPLUGIN_THEME_DIR " && rm -f " RPLUGIN_THEME_DIR "/* 2>/dev/null; " \
    "for t in " RPLUGIN_OTA_PKG_THEMES "/*; do " \
    "n=\"${t##*/}\"; d=\"" RPLUGIN_THEME_DIR "/$n\"; [ -d \"$t\" ] || continue; " \
    "[ -e \"" RPLUGIN_THEME_DIR "/.$n.removed\" ] && continue; " \
    "[ -f \"$d/manifest.json\" ] && ! grep -q '\"bundled\": *true' \"$d/manifest.json\" && continue; " \
    "rm -rf \"$d\" && cp -r \"$t\" " RPLUGIN_THEME_DIR "/; done 2>/dev/null || true"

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
/* The requests over USB (RPLUGIN_TRIGGER_DIR); remote_plugin_tick() runs them each second */
void remote_plugin_local_triggers(void);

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
