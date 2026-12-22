#include "remote_plugin_catalog.h"

#include <stdio.h>

/* The marketplace comes with phase 2 of the plan: until then no repository is read */
cJSON *remote_plugin_catalog_get(int refresh, char *err, size_t err_sz) {
    (void)refresh;
    snprintf(err, err_sz, "the remote plugin marketplace is not available yet");
    return NULL;
}

cJSON *remote_plugin_catalog_repositories(void) { return cJSON_CreateArray(); }

int remote_plugin_catalog_add_repository(const char *url, char *err, size_t err_sz) {
    (void)url;
    snprintf(err, err_sz, "not available yet");
    return -1;
}

int remote_plugin_catalog_remove_repository(const char *url, char *err, size_t err_sz) {
    (void)url;
    snprintf(err, err_sz, "not available yet");
    return -1;
}

int remote_plugin_catalog_download(const char *id, const char *out_path, char sha_out[65], char *err, size_t err_sz) {
    (void)id; (void)out_path; (void)sha_out;
    snprintf(err, err_sz, "the remote plugin marketplace is not available yet");
    return 404;
}
