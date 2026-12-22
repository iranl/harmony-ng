#ifndef OIDC_CLAIMS_H
#define OIDC_CLAIMS_H

#include <stddef.h>
#include <time.h>
#include "cJSON.h"
#include "http_auth.h"

/* The parts of an OpenID Connect login that need no network and no state: checking the claims of
 * an ID token, and turning them into a Hub account name and role. http_oidc.c does the rest. */

/* Prefix of every account name a login through OpenID Connect gets. A local account name cannot
 * contain ':' (http_auth_valid_username), so the two never meet. */
#define OIDC_USER_PREFIX "oidc:"

/* Clock skew allowed for exp and iat */
#define OIDC_CLOCK_SKEW_S 120

/* Times before this are a Hub whose clock was never set (no SNTP answer yet): exp and iat cannot
 * be checked then (2023-11-14) */
#define OIDC_MIN_SANE_TIME 1700000000L

/* Checks an ID token received straight from the token endpoint over a TLS connection whose
 * certificate was verified. OpenID Connect Core 1.0, 3.1.3.7, item 6 lets that TLS check take the
 * place of the signature check; every other item is checked here: iss equals issuer, aud holds
 * client_id (and azp is client_id when there are more audiences), exp is not past, iat is not in
 * the future, nonce equals the one sent with the request. alg "none" is refused.
 * Returns 0 and the payload in *claims (the caller deletes it), or -1 with a short reason in err. */
int oidc_check_id_token(const char *id_token, const char *issuer, const char *client_id,
                        const char *nonce, time_t now, cJSON **claims, char *err, size_t err_sz);

/* The value at a dotted path ("groups", "realm_access.roles", "resource_access.hub.roles"):
 * NULL when a step is missing */
const cJSON *oidc_claim_at(const cJSON *claims, const char *path);

/* Role for the claim at role_claim (a string or an array of strings): ROLE_ADMIN when a value is in
 * admin_values, else ROLE_USER when one is in user_values, else ROLE_NONE. The value lists are JSON
 * arrays of strings (NULL = empty). */
enum http_role oidc_role_from_claims(const cJSON *claims, const char *role_claim,
                                     const cJSON *admin_values, const cJSON *user_values);

/* Hub account name for the claim at username_claim (falls back to "sub" when that is missing):
 * OIDC_USER_PREFIX + the value, with every character a local name may not have replaced by '_'.
 * Returns 0, or -1 when there is no usable value (out is then empty). */
int oidc_account_name(const cJSON *claims, const char *username_claim, char *out, size_t out_sz);

/* 1 when name is an account name made by oidc_account_name */
int oidc_is_account_name(const char *name);

/* base64url without padding (RFC 4648 section 5), as JWT and PKCE use it. encode: the caller frees
 * the result. decode: NUL-terminated as well, *out_len without the NUL; NULL on bad input. */
char *oidc_b64url_encode(const unsigned char *src, size_t len);
unsigned char *oidc_b64url_decode(const char *src, size_t src_len, size_t *out_len);

/* PKCE S256 challenge for verifier (RFC 7636 section 4.2): base64url(SHA-256(verifier)) into out
 * (at least 44 bytes). 0, or -1 when out is too small. */
int oidc_pkce_challenge(const char *verifier, char *out, size_t out_sz);

/* Percent-encodes src for a query string or a form body (RFC 3986 unreserved characters stay).
 * The caller frees the result. */
char *oidc_url_encode(const char *src);

#endif /* OIDC_CLAIMS_H */
