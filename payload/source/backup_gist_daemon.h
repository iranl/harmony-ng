#ifndef BACKUP_GIST_DAEMON_H
#define BACKUP_GIST_DAEMON_H

#include <stddef.h>

#include "cJSON.h"

/* Encrypted backups to a secret GitHub gist (backup_gist.h, docs/API.md 9.3) in hub_daemon.
 * The answers are HTTP status codes; err gets the message of any other than 2xx. */

/* From the main loop: starts the automatic backup when it is due (checked once a minute) */
void backup_gist_tick(void);
/* GET /api/backup/gist (the caller frees it) */
cJSON *backup_gist_status(void);
/* POST /api/backup/gist: token (checked with GitHub), passphrase, enabled, schedule, forget */
int backup_gist_configure(const cJSON *req, char *err, size_t err_sz);
/* POST /api/backup/gist/run: a manual backup, in the background (202) */
int backup_gist_run(const char *label, char *err, size_t err_sz);
/* POST /api/backup/gist/delete: one file removed from the gist */
int backup_gist_delete(const char *name, char *err, size_t err_sz);
/* POST /api/backup/gist/restore: one backup of the gist, opened (the bundle's text; NULL with
 * *code). pass: NULL or "" for the stored passphrase. */
char *backup_gist_restore(const char *name, const char *pass, int *code, char *err, size_t err_sz);
/* POST /api/backup/decrypt: an envelope (text, or obj parsed already) opened with pass */
char *backup_gist_open(const char *text, const cJSON *obj, const char *pass, int *code, char *err, size_t err_sz);

#endif
