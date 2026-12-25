#ifndef HTTP_API_BACKUP_H
#define HTTP_API_BACKUP_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

int http_api_backup_handle(int client_fd, const char *method, const char *clean_path,
                           const char *query, const char *body, const char *req);

/* The bundle GET /export/bundle sends (with_secrets 0: secrets_left_out). The caller frees it. */
cJSON *backup_bundle_build(int with_secrets);
/* The same, while no import or export runs (NULL when one ran on for the wait, or no memory) */
cJSON *backup_bundle_build_locked(int with_secrets);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_BACKUP_H */
