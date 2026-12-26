#ifndef HARMONY_REMOTE_PLUGIN_CATALOG_H
#define HARMONY_REMOTE_PLUGIN_CATALOG_H

/* The signed catalog of remote plugins (docs/REMOTE_PLUGINS.md "Marketplace"): the official
 * repository of the Harmony-NG organization and any an admin adds. */

#include <stddef.h>
#include "cJSON.h"

#define REMOTE_PLUGIN_OFFICIAL_REPO \
    "https://raw.githubusercontent.com/Harmony-NG/harmony-ng-remote-plugins/main/repository.json"
#ifndef REMOTE_PLUGIN_REPOS_FILE    /* a test build puts these in a folder of its own */
#define REMOTE_PLUGIN_REPOS_FILE "/data/harmony/remote_plugin_repos.json"
#endif
#ifndef REMOTE_PLUGIN_CATALOG_CACHE
#define REMOTE_PLUGIN_CATALOG_CACHE "/tmp/remote_plugin_catalog.json"
#endif
/* Every id a verified official catalog has listed, kept over a reboot (one dropped from the catalog
 * stays): an added repository can never install under one of them, also while the official catalog
 * cannot be read */
#ifndef REMOTE_PLUGIN_OFFICIAL_IDS
#define REMOTE_PLUGIN_OFFICIAL_IDS "/data/harmony/remote_plugin_official_ids.json"
#endif

/* The entries of every repository, the official one first; NULL and err when none is readable.
 * refresh: download again instead of the cache. The caller frees the array. */
cJSON *remote_plugin_catalog_get(int refresh, char *err, size_t err_sz);
/* The repository URLs as a JSON array, the official one first */
cJSON *remote_plugin_catalog_repositories(void);
int remote_plugin_catalog_add_repository(const char *url, char *err, size_t err_sz);
int remote_plugin_catalog_remove_repository(const char *url, char *err, size_t err_sz);
/* Downloads the package of catalog entry id to out_path and gives its SHA-256 from the signed
 * catalog. An entry of an added repository is refused (409) when its id is an official one, and
 * while no official id was ever known. Returns 0, or an HTTP status for the refusal (404 unknown
 * id, 409, 502 download failed). */
int remote_plugin_catalog_download(const char *id, const char *out_path, char sha_out[65], char *err, size_t err_sz);

#endif
