/* Routes of the encrypted gist backups (docs/API.md 9.3), admin only (not in the user role's
 * table, 11.5): GET/POST /api/backup/gist, POST /api/backup/gist/run, /delete, /restore and
 * POST /api/backup/decrypt (an encrypted file opened with its passphrase, for a restore). */
#include "http_api_backup_gist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "backup_gist_daemon.h"
#include "cJSON.h"
#include "http_util.h"

static void answer(int fd, int code, const char *err)
{
    if (code >= 200 && code < 300) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "ok", 1);
        send_cjson_resp(fd, code, o);
        cJSON_Delete(o);
    } else {
        send_json_error(fd, code, err[0] ? err : "failed");
    }
}

/* {"ok": true, "bundle": <the opened backup>}: the text goes as it is (no second copy as cJSON) */
static void send_bundle(int fd, char *plain)
{
    const char *start = plain;
    while (*start == ' ' || *start == '\n' || *start == '\r' || *start == '\t') start++;
    if (*start != '{') {
        send_json_error(fd, 422, "the opened backup is not a configuration bundle");
        return;
    }
    static const char head[] = "{\"ok\":true,\"bundle\":";
    size_t len = strlen(head) + strlen(start) + 1;
    char hdr[256];
    int hl = snprintf(hdr, sizeof hdr,
                      "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n"
                      "Content-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", len);
    if (http_send_all(fd, hdr, (size_t)hl) == 0 && http_send_all(fd, head, strlen(head)) == 0 &&
            http_send_all(fd, start, strlen(start)) == 0)
        http_send_all(fd, "}", 1);
}

static void wipe_free(char *s)
{
    if (!s) return;
    memset(s, 0, strlen(s));
    free(s);
}

int http_api_backup_gist_handle(int client_fd, const char *method, const char *clean_path, const char *body)
{
    int get = strcmp(method, "GET") == 0, post = strcmp(method, "POST") == 0;
    char err[256] = "";
    if (strcmp(clean_path, "/api/backup/gist") == 0 && (get || post)) {
        if (get) {
            cJSON *o = backup_gist_status();
            send_cjson_resp(client_fd, 200, o);
            cJSON_Delete(o);
        } else {
            cJSON *req = parse_request_params(body);
            int code = cJSON_IsObject(req) ? backup_gist_configure(req, err, sizeof err) : 400;
            if (!cJSON_IsObject(req)) snprintf(err, sizeof err, "Invalid JSON body");
            cJSON_Delete(req);
            if (code == 200) {
                cJSON *o = backup_gist_status();
                cJSON_AddBoolToObject(o, "ok", 1);
                send_cjson_resp(client_fd, 200, o);
                cJSON_Delete(o);
            } else {
                answer(client_fd, code, err);
            }
        }
        close(client_fd);
        return 1;
    }
    if (!post) return 0;
    if (strcmp(clean_path, "/api/backup/gist/run") == 0) {
        cJSON *req = parse_request_params(body);
        const char *label = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "label"));
        answer(client_fd, backup_gist_run(label, err, sizeof err), err);
        cJSON_Delete(req);
        close(client_fd);
        return 1;
    }
    if (strcmp(clean_path, "/api/backup/gist/delete") == 0) {
        cJSON *req = parse_request_params(body);
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "name"));
        answer(client_fd, backup_gist_delete(name, err, sizeof err), err);
        cJSON_Delete(req);
        close(client_fd);
        return 1;
    }
    if (strcmp(clean_path, "/api/backup/gist/restore") == 0 || strcmp(clean_path, "/api/backup/decrypt") == 0) {
        int restore = strcmp(clean_path, "/api/backup/gist/restore") == 0;
        cJSON *req = parse_request_params(body);
        const char *pass = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "passphrase"));
        int code = 400;
        char *plain = NULL;
        if (!cJSON_IsObject(req)) {
            snprintf(err, sizeof err, "Invalid JSON body");
        } else if (restore) {
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "name"));
            plain = backup_gist_restore(name, pass, &code, err, sizeof err);
        } else {
            /* the file as an object ("file") or as its text ("text") */
            const cJSON *file = cJSON_GetObjectItemCaseSensitive(req, "file");
            const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(req, "text"));
            if (cJSON_IsObject(file) || text) plain = backup_gist_open(text, cJSON_IsObject(file) ? file : NULL, pass,
                                                                       &code, err, sizeof err);
            else snprintf(err, sizeof err, "give the encrypted backup as file (object) or text");
        }
        cJSON_Delete(req);
        if (plain) send_bundle(client_fd, plain);
        else answer(client_fd, code, err);
        wipe_free(plain);
        close(client_fd);
        return 1;
    }
    return 0;
}
