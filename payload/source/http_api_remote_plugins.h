#ifndef HTTP_API_REMOTE_PLUGINS_H
#define HTTP_API_REMOTE_PLUGINS_H

/* Remote plugins (apps and themes for the Linux 6.18 screen remotes, docs/REMOTE_PLUGINS.md):
 * /api/remote-plugins/... for the UIs, and hub_rf's internal /api/rf/plugin-message. Admin only;
 * installing an app also needs authentication on, as a Hub plugin does. */

#ifdef __cplusplus
extern "C" {
#endif

int http_api_remote_plugins_handle(int client_fd, const char *method, const char *path,
                                   const char *query, const char *body, const char *req);

/* The installed list the Hub keeps for each remote, by its unit id */
#define REMOTE_PLUGINS_FILE "/data/harmony/remote_plugins.json"

#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

/* Checks the package at tar_path and starts its transfer to the remote in slot. want_id: the
 * catalog id the package was downloaded for, which its manifest must name (NULL: an upload).
 * Returns the HTTP status (202 started); *resp gets the answer when there is one, else err the
 * reason. */
int remote_plugins_install_file(int slot, const char *tar_path, const char *want_sha, const char *want_id, bool dev, bool accept,
                                cJSON **resp, char *err, size_t err_sz);
/* The Hub's record of plugin id on the remote with record key key (its unit id, or "slot<N>"),
 * NULL when not installed. The caller frees it. */
cJSON *remote_plugins_record_entry(const char *key, const char *id);
/* The record key of the remote in slot (asks hub_rf); false when the slot is not paired */
bool remote_plugins_slot_key(int slot, char *out, size_t sz);
/* A gateway answer or event to app id on the remote in slot (hub_rf, radio). 0 when the remote
 * took it. Blocks up to a few seconds: not from hub_rf's own request. */
int remote_plugins_send_to_app(int slot, const char *id, const char *msg);

#ifdef __cplusplus
}
#endif

#endif
