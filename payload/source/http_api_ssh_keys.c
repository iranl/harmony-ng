#define _GNU_SOURCE
/* Root's SSH authorized_keys from the web UI (docs/API.md 11.8, issue #931): an admin who lost
 * SSH access (for example after an update to the Linux 6.18 system) gets back in by adding a
 * key here. Only the Hub's own file: nothing goes to the remotes. Logs name keys by fingerprint
 * only. */
#include "http_api_ssh_keys.h"
#include "http_util.h"
#include "ssh_keys.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* 1 when the request calls with a personal access token (Authorization: Bearer pat_...), as
 * POST /api/auth/tokens-reset tells them apart */
static int called_with_pat(const char *req) {
    if (!req) return 0;
    /* Headers only: a line that starts with Authorization:, before the first blank line */
    const char *end = strstr(req, "\r\n\r\n");
    const char *end_lf = strstr(req, "\n\n");
    if (!end || (end_lf && end_lf < end)) end = end_lf;
    const char *hdr = NULL;
    for (const char *p = strchr(req, '\n'); p && (!end || p < end); p = strchr(p + 1, '\n')) {
        if (strncasecmp(p + 1, "Authorization:", 14) == 0) {
            hdr = p + 1;
            break;
        }
    }
    if (!hdr) return 0;
    hdr += 14;
    while (*hdr == ' ' || *hdr == '\t') hdr++;
    if (strncasecmp(hdr, "Bearer ", 7) != 0) return 0;
    hdr += 7;
    while (*hdr == ' ' || *hdr == '\t') hdr++;
    return strncmp(hdr, "pat_", 4) == 0;
}

static cJSON *entry_json(const struct ssh_key_entry *e) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "type", e->type);
    cJSON_AddStringToObject(o, "fingerprint", e->fingerprint);
    cJSON_AddStringToObject(o, "comment", e->comment);
    if (e->has_options) cJSON_AddBoolToObject(o, "options", 1);
    return o;
}

static void send_result_error(int client_fd, int rc) {
    send_json_error(client_fd, ssh_key_result_http_status(rc), ssh_key_result_text(rc));
    close(client_fd);
}

int http_api_ssh_keys_handle(int client_fd, const char *method, const char *clean_path,
                             const char *query, const char *body, const char *req,
                             const char *client_ip, enum http_role current_role,
                             const char *auth_user) {
    if (strcmp(clean_path, "/api/ssh-keys") != 0) return 0;
    int is_get = strcmp(method, "GET") == 0;
    int is_post = strcmp(method, "POST") == 0;
    int is_delete = strcmp(method, "DELETE") == 0;
    if (!is_get && !is_post && !is_delete) return 0;

    /* The route table lets no user role through; this guards a change to that table too */
    if (current_role != ROLE_ADMIN) {
        send_json_error(client_fd, 403, "Forbidden: Admin access required");
        close(client_fd);
        return 1;
    }

    char path[512];
    ssh_keys_path(path, sizeof(path));
    int auth_on = http_auth_is_enabled();

    if (is_get) {
        struct ssh_key_entry keys[SSH_KEYS_MAX];
        int count = 0;
        int rc = ssh_keys_list_file(path, keys, SSH_KEYS_MAX, &count);
        if (rc != SSH_KEY_OK) {
            send_result_error(client_fd, rc);
            return 1;
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON_AddBoolToObject(resp, "auth_enabled", auth_on);
        cJSON_AddNumberToObject(resp, "max_keys", SSH_KEYS_MAX);
        cJSON *arr = cJSON_AddArrayToObject(resp, "keys");
        for (int i = 0; i < count && i < SSH_KEYS_MAX; i++) {
            cJSON *o = entry_json(&keys[i]);
            if (o) cJSON_AddItemToArray(arr, o);
        }
        send_cjson_resp(client_fd, 200, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* A key in authorized_keys is a root shell: while authentication is off every LAN client is
     * an admin, so changes wait until it is on (as plugin installs do) */
    if (!auth_on) {
        send_json_error(client_fd, 403, "Enable authentication before changing SSH keys: an SSH key gives a root shell on the Hub");
        close(client_fd);
        return 1;
    }

    /* A root shell is given only to an admin logged in with an account: a token (an app, a
     * script, Home Assistant) cannot add or remove keys */
    if (called_with_pat(req)) {
        send_json_error(client_fd, 403, "An admin logged in with an account (not a token) can change SSH keys");
        close(client_fd);
        return 1;
    }

    const char *who = (auth_user && auth_user[0]) ? auth_user : (client_ip ? client_ip : "?");
    cJSON *params = parse_request_params(body);

    if (is_post) {
        cJSON *jk = params ? cJSON_GetObjectItemCaseSensitive(params, "key") : NULL;
        if (!cJSON_IsString(jk) || !jk->valuestring) {
            if (params) cJSON_Delete(params);
            send_result_error(client_fd, SSH_KEY_ERR_EMPTY);
            return 1;
        }
        struct ssh_key_entry added;
        int rc = ssh_keys_add_file(path, jk->valuestring, &added);
        cJSON_Delete(params);
        if (rc != SSH_KEY_OK) {
            if (rc == SSH_KEY_ERR_WRITE || rc == SSH_KEY_ERR_READ)
                fprintf(stderr, "[-] SSH: could not add a key to %s (%s)\n", path, ssh_key_result_text(rc));
            send_result_error(client_fd, rc);
            return 1;
        }
        fprintf(stderr, "[+] SSH: %s key %s added by %s\n", added.type, added.fingerprint, who);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 1);
        cJSON *o = entry_json(&added);
        if (o) cJSON_AddItemToObject(resp, "key", o);
        send_cjson_resp(client_fd, 201, resp);
        cJSON_Delete(resp);
        close(client_fd);
        return 1;
    }

    /* DELETE: ?fingerprint=SHA256:... or {"fingerprint"} */
    char fp[SSH_KEY_FP_MAX + 8] = "";
    cJSON *jf = params ? cJSON_GetObjectItemCaseSensitive(params, "fingerprint") : NULL;
    if (cJSON_IsString(jf) && jf->valuestring) snprintf(fp, sizeof(fp), "%s", jf->valuestring);
    if (params) cJSON_Delete(params);
    if (!fp[0]) {
        http_query_param(query, "fingerprint", fp, sizeof(fp));
        /* a '+' of the base64 left unencoded in the query string arrives as a space */
        for (char *c = fp; *c; c++)
            if (*c == ' ') *c = '+';
    }
    if (!fp[0]) {
        send_json_error(client_fd, 400, "The key's fingerprint is required");
        close(client_fd);
        return 1;
    }
    struct ssh_key_entry removed;
    int rc = ssh_keys_remove_file(path, fp, &removed);
    if (rc != SSH_KEY_OK) {
        if (rc == SSH_KEY_ERR_WRITE || rc == SSH_KEY_ERR_READ)
            fprintf(stderr, "[-] SSH: could not remove a key from %s (%s)\n", path, ssh_key_result_text(rc));
        send_result_error(client_fd, rc);
        return 1;
    }
    fprintf(stderr, "[+] SSH: %s key %s removed by %s\n", removed.type, removed.fingerprint, who);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", 1);
    cJSON_AddStringToObject(resp, "fingerprint", removed.fingerprint);
    send_cjson_resp(client_fd, 200, resp);
    cJSON_Delete(resp);
    close(client_fd);
    return 1;
}
