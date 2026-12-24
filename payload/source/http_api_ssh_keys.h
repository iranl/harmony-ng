#ifndef HTTP_API_SSH_KEYS_H
#define HTTP_API_SSH_KEYS_H

#include "http_auth.h"

#ifdef __cplusplus
extern "C" {
#endif

/* GET, POST and DELETE /api/ssh-keys: root's SSH authorized_keys on the Hub (docs/API.md 11.8).
 * Admin only (http_auth_is_user_role_permitted lists none of them); a change also needs
 * authentication on and an admin logged in with an account, not a personal access token (as
 * POST /api/auth/tokens-reset). */
int http_api_ssh_keys_handle(int client_fd, const char *method, const char *clean_path,
                             const char *query, const char *body, const char *req,
                             const char *client_ip,
                             enum http_role current_role, const char *auth_user);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_API_SSH_KEYS_H */
