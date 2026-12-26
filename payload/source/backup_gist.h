#ifndef BACKUP_GIST_H
#define BACKUP_GIST_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

/* Encrypted configuration backups in one secret GitHub gist (docs/API.md 9.3): the rules, without
 * any I/O (the thread, the files and hub_fetch are in backup_gist_daemon.c).
 *
 * Each backup is one file of the gist, sealed with the passphrase (backup_seal.h) and wrapped
 * in a small JSON envelope. Automatic backups: the newest GIST_AUTO_KEEP stay, a new one removes
 * the oldest beyond them; one whose configuration did not change since the last backup is not
 * uploaded. Manual backups ("Back up now"): at most GIST_MANUAL_MAX, never overwritten nor
 * removed by the Hub; with that many a new one is refused until one is deleted. The Hub keeps the
 * list of the files itself (GIST_CONF): the gist's own listing carries every file's content. */

#define GIST_CONF "/data/harmony/backup_gist.json"
#define GIST_AUTO_KEEP 10
#define GIST_MANUAL_MAX 10
#define GIST_FILES_MAX (GIST_AUTO_KEEP + GIST_MANUAL_MAX)
#define GIST_NAME_MAX 96
#define GIST_LABEL_MAX 64
#define GIST_TOKEN_MAX 255
#define GIST_PASS_MAX 256
#define GIST_DAY 86400LL
/* a clock before this has not been set (no network time yet): no automatic backup */
#define GIST_CLOCK_VALID 1700000000LL
#define GIST_ENVELOPE_FORMAT "harmony-ng-backup"

typedef struct {
    char name[GIST_NAME_MAX];
    int manual;
    long long time;
    long size;
    char label[GIST_LABEL_MAX];
} gist_file;

typedef struct {
    int enabled;
    int weekly;                       /* 0: daily */
    char token[GIST_TOKEN_MAX + 1];
    char passphrase[GIST_PASS_MAX + 1];
    char owner[64];                   /* the token's GitHub login (GET /user) */
    char gist_id[64];
    char html_url[192];
    gist_file files[GIST_FILES_MAX];
    int nfiles;
    char last_hash[17];               /* of the configuration last uploaded */
    long long last_auto, last_try, last_ok;
    int token_refused;                /* the last try ended with GitHub's 401 */
    char last_error[192];
} gist_conf;

typedef struct {
    char name[GIST_NAME_MAX];
    int ndel;
    char deletes[GIST_FILES_MAX][GIST_NAME_MAX];
} gist_plan;

enum { GIST_PLAN_OK = 0, GIST_PLAN_MANUAL_FULL = -1, GIST_PLAN_UNCHANGED = -2 };

/* The stored file: missing fields keep their zero; 0, or -1 when json is not an object */
int gist_conf_parse(const char *json, gist_conf *c);
/* The stored file, secrets included (the caller frees it) */
char *gist_conf_print(const gist_conf *c);
/* What GET /api/backup/gist answers: no token, no passphrase */
cJSON *gist_conf_public(const gist_conf *c, int running, long long now);

/* 1 when the next automatic backup is due */
int gist_auto_due(const gist_conf *c, long long now);
/* When it is (0: none planned). After a failed try an hour later, or a day when GitHub refused the
 * token: that one needs the owner. */
long long gist_next_auto(const gist_conf *c, long long now);

int gist_manual_count(const gist_conf *c);
/* The file name of a backup made at now (UTC): harmony-ng-<auto|manual>-YYYYMMDD-HHMMSS.json */
void gist_file_name(char *out, size_t sz, int manual, long long now);
/* What an upload does: its file name and, for an automatic one, the old automatic files it
 * removes. hash: of the configuration (an automatic one equal to last_hash is UNCHANGED). */
int gist_plan_upload(const gist_conf *c, int manual, long long now, const char *hash, gist_plan *p);
/* The list after the upload went through */
void gist_conf_commit(gist_conf *c, const gist_plan *p, int manual, long long now, long size,
                      const char *label, const char *hash);
/* The file is gone from the list; 0, or -1 when it was not in it */
int gist_conf_forget_file(gist_conf *c, const char *name);
const gist_file *gist_conf_find(const gist_conf *c, const char *name);

/* The body of POST /gists (create) or PATCH /gists/{id}: the new file and, on PATCH, the files to
 * remove (as null). desc: the gist's description. */
char *gist_request_body(const char *desc, const char *name, const char *content, const gist_plan *p, int create);
/* A body that removes one file (PATCH) */
char *gist_delete_body(const char *name);

/* A string field of the top level of a GitHub answer, read from its start (the answer may be cut
 * after max bytes: a gist's carries every file): the first "key" before "files". 0 or -1. */
int gist_scan_field(const char *json, const char *key, char *out, size_t sz);

/* The envelope around a sealed backup: {"format", "version", "created", "kind", "data" (base64)} */
char *gist_envelope(const uint8_t *sealed, size_t len, int manual, long long now);
/* The sealed bytes of an envelope (as text, or a JSON object already parsed: obj); NULL when it
 * is none (*why says what is wrong) */
uint8_t *gist_envelope_data(const char *text, const cJSON *obj, size_t *len, const char **why);

/* 64-bit FNV-1a of text, as 16 hex digits */
void gist_hash(const char *text, size_t len, char out[17]);

/* 1 when token looks like a GitHub token (printable, no spaces, 20 to 255 characters) */
int gist_token_ok(const char *token);

#endif
