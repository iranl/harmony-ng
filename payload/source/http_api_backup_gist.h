#ifndef HTTP_API_BACKUP_GIST_H
#define HTTP_API_BACKUP_GIST_H

/* /api/backup/gist... and /api/backup/decrypt (docs/API.md 9.3): 1 when it answered */
int http_api_backup_gist_handle(int client_fd, const char *method, const char *clean_path, const char *body);

#endif
