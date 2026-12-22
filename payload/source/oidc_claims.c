#include "oidc_claims.h"
#include "sha256.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char b64url_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

char *oidc_b64url_encode(const unsigned char *src, size_t len) {
    if (!src && len > 0) return NULL;
    char *out = malloc(4 * ((len + 2) / 3) + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = (uint32_t)src[i] << 16;
        if (i + 1 < len) n |= (uint32_t)src[i + 1] << 8;
        if (i + 2 < len) n |= src[i + 2];
        out[j++] = b64url_table[(n >> 18) & 63];
        out[j++] = b64url_table[(n >> 12) & 63];
        if (i + 1 < len) out[j++] = b64url_table[(n >> 6) & 63];
        if (i + 2 < len) out[j++] = b64url_table[n & 63];
    }
    out[j] = '\0';
    return out;
}

static int b64url_value(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

unsigned char *oidc_b64url_decode(const char *src, size_t src_len, size_t *out_len) {
    if (!src) return NULL;
    /* JWT parts carry no padding; one left on by a lax encoder is tolerated at the end only */
    while (src_len > 0 && src[src_len - 1] == '=') src_len--;
    if (src_len % 4 == 1) return NULL;
    unsigned char *out = malloc(src_len / 4 * 3 + 3);
    if (!out) return NULL;
    size_t j = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < src_len; i++) {
        int v = b64url_value((unsigned char)src[i]);
        if (v < 0) {
            free(out);
            return NULL;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[j++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    out[j] = '\0';
    if (out_len) *out_len = j;
    return out;
}

int oidc_pkce_challenge(const char *verifier, char *out, size_t out_sz) {
    uint8_t digest[32];
    sha256_hash((const uint8_t *)verifier, strlen(verifier), digest);
    char *enc = oidc_b64url_encode(digest, sizeof(digest));
    if (!enc) return -1;
    size_t n = strlen(enc);
    if (n + 1 > out_sz) {
        free(enc);
        return -1;
    }
    memcpy(out, enc, n + 1);
    free(enc);
    return 0;
}

char *oidc_url_encode(const char *src) {
    static const char hex[] = "0123456789ABCDEF";
    if (!src) src = "";
    size_t len = strlen(src);
    char *out = malloc(len * 3 + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~') {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hex[c >> 4];
            out[j++] = hex[c & 15];
        }
    }
    out[j] = '\0';
    return out;
}

/* One dot-separated part of a JWT as a JSON object; NULL when it is not one */
static cJSON *jwt_part_json(const char *part, size_t len) {
    size_t n = 0;
    unsigned char *raw = oidc_b64url_decode(part, len, &n);
    if (!raw) return NULL;
    cJSON *obj = (strlen((const char *)raw) == n) ? cJSON_Parse((const char *)raw) : NULL;
    free(raw);
    if (obj && !cJSON_IsObject(obj)) {
        cJSON_Delete(obj);
        return NULL;
    }
    return obj;
}

static int aud_holds(const cJSON *aud, const char *client_id, int *count) {
    *count = 0;
    if (cJSON_IsString(aud)) {
        *count = 1;
        return strcmp(aud->valuestring, client_id) == 0;
    }
    int found = 0;
    if (cJSON_IsArray(aud)) {
        const cJSON *it;
        cJSON_ArrayForEach(it, aud) {
            (*count)++;
            if (cJSON_IsString(it) && strcmp(it->valuestring, client_id) == 0) found = 1;
        }
    }
    return found;
}

int oidc_check_id_token(const char *id_token, const char *issuer, const char *client_id,
                        const char *nonce, time_t now, cJSON **claims, char *err, size_t err_sz) {
    *claims = NULL;
#define FAIL(msg) do { snprintf(err, err_sz, "%s", msg); goto fail; } while (0)
    cJSON *header = NULL, *payload = NULL;
    if (!id_token || !issuer || !issuer[0] || !client_id || !client_id[0] || !nonce || !nonce[0])
        FAIL("missing input");
    if ((long)now < OIDC_MIN_SANE_TIME) FAIL("the Hub's clock is not set");

    const char *dot1 = strchr(id_token, '.');
    const char *dot2 = dot1 ? strchr(dot1 + 1, '.') : NULL;
    if (!dot1 || !dot2 || strchr(dot2 + 1, '.')) FAIL("not a signed JWT");

    header = jwt_part_json(id_token, (size_t)(dot1 - id_token));
    if (!header) FAIL("bad JWT header");
    const cJSON *alg = cJSON_GetObjectItemCaseSensitive(header, "alg");
    if (!cJSON_IsString(alg) || !alg->valuestring[0] || strcasecmp(alg->valuestring, "none") == 0)
        FAIL("unsigned ID token");

    payload = jwt_part_json(dot1 + 1, (size_t)(dot2 - dot1 - 1));
    if (!payload) FAIL("bad JWT payload");

    const cJSON *iss = cJSON_GetObjectItemCaseSensitive(payload, "iss");
    if (!cJSON_IsString(iss) || strcmp(iss->valuestring, issuer) != 0) FAIL("wrong issuer");

    int aud_count = 0;
    if (!aud_holds(cJSON_GetObjectItemCaseSensitive(payload, "aud"), client_id, &aud_count))
        FAIL("wrong audience");
    if (aud_count > 1) {
        const cJSON *azp = cJSON_GetObjectItemCaseSensitive(payload, "azp");
        if (!cJSON_IsString(azp) || strcmp(azp->valuestring, client_id) != 0) FAIL("wrong azp");
    }

    const cJSON *exp = cJSON_GetObjectItemCaseSensitive(payload, "exp");
    if (!cJSON_IsNumber(exp) || exp->valuedouble + OIDC_CLOCK_SKEW_S < (double)now) FAIL("ID token expired");
    const cJSON *iat = cJSON_GetObjectItemCaseSensitive(payload, "iat");
    if (!cJSON_IsNumber(iat) || iat->valuedouble > (double)now + OIDC_CLOCK_SKEW_S) FAIL("ID token issued in the future");

    const cJSON *jn = cJSON_GetObjectItemCaseSensitive(payload, "nonce");
    if (!cJSON_IsString(jn) || strcmp(jn->valuestring, nonce) != 0) FAIL("wrong nonce");

    cJSON_Delete(header);
    *claims = payload;
    if (err_sz) err[0] = '\0';
    return 0;
fail:
    cJSON_Delete(header);
    cJSON_Delete(payload);
    return -1;
#undef FAIL
}

const cJSON *oidc_claim_at(const cJSON *claims, const char *path) {
    if (!claims || !path || !path[0]) return NULL;
    const cJSON *cur = claims;
    char step[128];
    const char *p = path;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t n = dot ? (size_t)(dot - p) : strlen(p);
        if (n == 0 || n >= sizeof(step) || !cJSON_IsObject(cur)) return NULL;
        memcpy(step, p, n);
        step[n] = '\0';
        cur = cJSON_GetObjectItemCaseSensitive(cur, step);
        if (!cur) return NULL;
        p += n;
        if (*p == '.') p++;
    }
    return cur;
}

static int value_listed(const char *v, const cJSON *list) {
    const cJSON *it;
    if (!cJSON_IsArray(list)) return 0;
    cJSON_ArrayForEach(it, list) {
        if (cJSON_IsString(it) && strcmp(it->valuestring, v) == 0) return 1;
    }
    return 0;
}

enum http_role oidc_role_from_claims(const cJSON *claims, const char *role_claim,
                                     const cJSON *admin_values, const cJSON *user_values) {
    const cJSON *v = oidc_claim_at(claims, role_claim);
    if (!v) return ROLE_NONE;
    int admin = 0, user = 0;
    if (cJSON_IsString(v)) {
        admin = value_listed(v->valuestring, admin_values);
        user = value_listed(v->valuestring, user_values);
    } else if (cJSON_IsArray(v)) {
        const cJSON *it;
        cJSON_ArrayForEach(it, v) {
            if (!cJSON_IsString(it)) continue;
            if (value_listed(it->valuestring, admin_values)) admin = 1;
            if (value_listed(it->valuestring, user_values)) user = 1;
        }
    }
    if (admin) return ROLE_ADMIN;
    if (user) return ROLE_USER;
    return ROLE_NONE;
}

int oidc_account_name(const cJSON *claims, const char *username_claim, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return -1;
    out[0] = '\0';
    const cJSON *v = oidc_claim_at(claims, (username_claim && username_claim[0]) ? username_claim : "sub");
    if (!cJSON_IsString(v) || !v->valuestring[0]) v = cJSON_GetObjectItemCaseSensitive(claims, "sub");
    if (!cJSON_IsString(v) || !v->valuestring[0]) return -1;
    size_t plen = strlen(OIDC_USER_PREFIX);
    /* the whole name must fit an account name (MAX_USERNAME_LEN with its NUL) */
    size_t cap = out_sz < MAX_USERNAME_LEN ? out_sz : MAX_USERNAME_LEN;
    if (cap <= plen + 1) return -1;
    memcpy(out, OIDC_USER_PREFIX, plen);
    size_t j = plen;
    for (const unsigned char *p = (const unsigned char *)v->valuestring; *p && j + 1 < cap; p++) {
        unsigned char c = *p;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                 c == '_' || c == '.' || c == '@' || c == '+' || c == '-';
        out[j++] = ok ? (char)c : '_';
    }
    out[j] = '\0';
    return 0;
}

int oidc_is_account_name(const char *name) {
    return name && strncmp(name, OIDC_USER_PREFIX, strlen(OIDC_USER_PREFIX)) == 0;
}
