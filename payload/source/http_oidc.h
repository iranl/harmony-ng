#ifndef HTTP_OIDC_H
#define HTTP_OIDC_H

#include "http_auth.h"
#include "cJSON.h"

/* Login to the web UI through an OpenID Connect provider (Keycloak, Authentik, ...): the
 * authorization code flow with PKCE (S256). The Hub runs hub_fetch for the discovery document
 * and the token request; the ID token is checked as oidc_claims.h describes, and a login whose
 * claims map to a role gets a session like a password login (http_auth.c,
 * create_oidc_auth_session). Local accounts stay: OpenID Connect is offered only while
 * authentication is on, so there is always a password login to fall back on. See docs/OIDC.md. */

#define HARMONY_OIDC_JSON "/data/harmony/config/oidc.json"

/* The path the provider sends the browser back to; the redirect URI ends with it */
#define HTTP_OIDC_CALLBACK_PATH "/api/auth/oidc/callback"

#ifdef __cplusplus
extern "C" {
#endif

/* 1 for the routes that need no credential: GET /api/auth/oidc/login, GET
 * /api/auth/oidc/callback and POST /api/auth/oidc/handoff */
int http_oidc_is_open_route(const char *method, const char *clean_path);

/* 1 for the callback: the provider's page sends the browser there, so the request is cross-site
 * by nature. It is bound to the login by its one-time state value instead. */
int http_oidc_is_cross_site_route(const char *method, const char *clean_path);

/* Adds this Hub's OIDC entry ({id, label, login_url}) to the list GET /api/auth/providers
 * answers, when the settings are complete and authentication is on */
void http_oidc_add_provider(cJSON *providers);

/* Handles /api/auth/oidc and below; 0 when the path is not one of them */
int http_oidc_handle(int client_fd, const char *method, const char *clean_path,
                     const char *query, const char *body, const char *req,
                     const char *client_ip, enum http_role current_role);

#ifdef __cplusplus
}
#endif

#endif /* HTTP_OIDC_H */
