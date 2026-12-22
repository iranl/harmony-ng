/*
 * oidc_claims.c: the ID token checks of an OpenID Connect login (iss, aud, azp, exp, iat, nonce,
 * alg none), role and account name from the claims, base64url, PKCE S256 and URL encoding.
 * No network, no files: the tokens are built here.
 */
#include "oidc_claims.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;

#define CHECK(cond, name)                                                       \
    do {                                                                        \
        if (cond) {                                                             \
            printf("  PASS %s\n", name);                                        \
        } else {                                                                \
            printf("  FAIL %s (%s:%d)\n", name, __FILE__, __LINE__);            \
            failed++;                                                           \
        }                                                                       \
    } while (0)

#define NOW 1765000000L
#define ISS "https://idp.example/realms/home"
#define CLIENT "harmony-hub"
#define NONCE "n0nce"

/* header.payload.signature with the signature left as it comes (it is not checked) */
static char *make_jwt(const char *header_json, const char *payload_json) {
    char *h = oidc_b64url_encode((const unsigned char *)header_json, strlen(header_json));
    char *p = oidc_b64url_encode((const unsigned char *)payload_json, strlen(payload_json));
    size_t n = strlen(h) + strlen(p) + 16;
    char *jwt = malloc(n);
    snprintf(jwt, n, "%s.%s.c2ln", h, p);
    free(h);
    free(p);
    return jwt;
}

/* Each call uses the next buffer: the table below holds nine payloads at once */
static char *payload_with(const char *iss, const char *aud_json, const char *azp, long exp, long iat,
                          const char *nonce, const char *extra) {
    static char bufs[16][1024];
    static unsigned next;
    char *buf = bufs[next++ % 16];
    char azp_part[128] = "";
    if (azp) snprintf(azp_part, sizeof(azp_part), ",\"azp\":\"%s\"", azp);
    snprintf(buf, sizeof(bufs[0]),
             "{\"iss\":\"%s\",\"aud\":%s%s,\"exp\":%ld,\"iat\":%ld,\"nonce\":\"%s\",\"sub\":\"f00-1\"%s}",
             iss, aud_json, azp_part, exp, iat, nonce, extra ? extra : "");
    return buf;
}

static int check(const char *jwt, char *err, size_t err_sz, cJSON **claims) {
    return oidc_check_id_token(jwt, ISS, CLIENT, NONCE, NOW, claims, err, err_sz);
}

static void test_id_token(void) {
    const char *hdr = "{\"alg\":\"RS256\",\"kid\":\"k1\"}";
    char err[96];
    cJSON *claims = NULL;

    char *ok = make_jwt(hdr, payload_with(ISS, "\"" CLIENT "\"", NULL, NOW + 300, NOW - 5, NONCE,
                                          ",\"preferred_username\":\"alice\""));
    CHECK(check(ok, err, sizeof(err), &claims) == 0 && claims, "valid ID token accepted");
    const cJSON *pu = cJSON_GetObjectItemCaseSensitive(claims, "preferred_username");
    CHECK(cJSON_IsString(pu) && strcmp(pu->valuestring, "alice") == 0, "claims returned");
    cJSON_Delete(claims);
    free(ok);

    struct { const char *name; const char *hdr; const char *payload; const char *reason; } bad[] = {
        { "alg none refused", "{\"alg\":\"none\"}",
          payload_with(ISS, "\"" CLIENT "\"", NULL, NOW + 300, NOW, NONCE, NULL), "unsigned" },
        { "wrong issuer refused", hdr,
          payload_with("https://evil.example", "\"" CLIENT "\"", NULL, NOW + 300, NOW, NONCE, NULL), "issuer" },
        { "issuer with trailing slash refused", hdr,
          payload_with(ISS "/", "\"" CLIENT "\"", NULL, NOW + 300, NOW, NONCE, NULL), "issuer" },
        { "other audience refused", hdr,
          payload_with(ISS, "\"other\"", NULL, NOW + 300, NOW, NONCE, NULL), "audience" },
        { "several audiences without azp refused", hdr,
          payload_with(ISS, "[\"" CLIENT "\",\"other\"]", NULL, NOW + 300, NOW, NONCE, NULL), "azp" },
        { "several audiences with other azp refused", hdr,
          payload_with(ISS, "[\"" CLIENT "\",\"other\"]", "other", NOW + 300, NOW, NONCE, NULL), "azp" },
        { "expired token refused", hdr,
          payload_with(ISS, "\"" CLIENT "\"", NULL, NOW - OIDC_CLOCK_SKEW_S - 1, NOW - 600, NONCE, NULL), "expired" },
        { "token from the future refused", hdr,
          payload_with(ISS, "\"" CLIENT "\"", NULL, NOW + 900, NOW + OIDC_CLOCK_SKEW_S + 60, NONCE, NULL), "future" },
        { "wrong nonce refused", hdr,
          payload_with(ISS, "\"" CLIENT "\"", NULL, NOW + 300, NOW, "replayed", NULL), "nonce" },
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char *jwt = make_jwt(bad[i].hdr, bad[i].payload);
        claims = NULL;
        int rc = check(jwt, err, sizeof(err), &claims);
        CHECK(rc == -1 && claims == NULL && strstr(err, bad[i].reason), bad[i].name);
        free(jwt);
    }

    char *multi = make_jwt(hdr, payload_with(ISS, "[\"" CLIENT "\",\"other\"]", CLIENT, NOW + 300, NOW, NONCE, NULL));
    CHECK(check(multi, err, sizeof(err), &claims) == 0, "several audiences with own azp accepted");
    cJSON_Delete(claims);
    free(multi);

    char *skew = make_jwt(hdr, payload_with(ISS, "\"" CLIENT "\"", NULL, NOW - 30, NOW - 600, NONCE, NULL));
    CHECK(check(skew, err, sizeof(err), &claims) == 0, "exp within the clock skew accepted");
    cJSON_Delete(claims);
    free(skew);

    claims = NULL;
    CHECK(check("abc.def", err, sizeof(err), &claims) == -1, "two parts refused");
    CHECK(check("a.b.c.d", err, sizeof(err), &claims) == -1, "four parts refused");
    CHECK(check("!!.??.x", err, sizeof(err), &claims) == -1, "not base64url refused");

    char *arr = make_jwt(hdr, "[1,2]");
    CHECK(check(arr, err, sizeof(err), &claims) == -1, "payload that is no object refused");
    free(arr);

    char *noclaims = make_jwt(hdr, "{\"a\":1}");
    CHECK(check(noclaims, err, sizeof(err), &claims) == -1, "payload without the claims refused");
    free(noclaims);

    char *ok2 = make_jwt(hdr, payload_with(ISS, "\"" CLIENT "\"", NULL, NOW + 300, NOW, NONCE, NULL));
    CHECK(oidc_check_id_token(ok2, ISS, CLIENT, NONCE, 1000, &claims, err, sizeof(err)) == -1 &&
          strstr(err, "clock"), "unset Hub clock refused");
    CHECK(oidc_check_id_token(ok2, ISS, CLIENT, "", NOW, &claims, err, sizeof(err)) == -1,
          "empty expected nonce refused");
    free(ok2);
}

static void test_roles(void) {
    cJSON *claims = cJSON_Parse(
        "{\"groups\":[\"family\",\"hub-admins\"],\"role\":\"viewer\","
        "\"realm_access\":{\"roles\":[\"hub-operator\",\"offline_access\"]},\"n\":5}");
    cJSON *admins = cJSON_Parse("[\"hub-admins\"]");
    cJSON *users = cJSON_Parse("[\"family\",\"hub-operator\",\"viewer\"]");

    CHECK(oidc_role_from_claims(claims, "groups", admins, users) == ROLE_ADMIN, "admin wins over user");
    CHECK(oidc_role_from_claims(claims, "realm_access.roles", admins, users) == ROLE_USER, "dotted path, operator");
    CHECK(oidc_role_from_claims(claims, "role", admins, users) == ROLE_USER, "string claim");
    CHECK(oidc_role_from_claims(claims, "missing", admins, users) == ROLE_NONE, "missing claim: no role");
    CHECK(oidc_role_from_claims(claims, "n", admins, users) == ROLE_NONE, "number claim: no role");
    CHECK(oidc_role_from_claims(claims, "realm_access.roles.x", admins, users) == ROLE_NONE, "path past an array");
    CHECK(oidc_role_from_claims(claims, "groups", NULL, NULL) == ROLE_NONE, "no value lists: no role");
    CHECK(oidc_role_from_claims(claims, "", admins, users) == ROLE_NONE, "empty claim name");
    CHECK(oidc_role_from_claims(claims, "realm_access..roles", admins, users) == ROLE_NONE, "empty path step");

    cJSON_Delete(claims);
    cJSON_Delete(admins);
    cJSON_Delete(users);
}

static void test_names(void) {
    char name[MAX_USERNAME_LEN];
    cJSON *c = cJSON_Parse("{\"sub\":\"6f1c-22\",\"preferred_username\":\"alice\",\"email\":\"a b@x.y\",\"empty\":\"\"}");
    CHECK(oidc_account_name(c, "preferred_username", name, sizeof(name)) == 0 &&
          strcmp(name, "oidc:alice") == 0, "preferred_username");
    CHECK(oidc_account_name(c, "email", name, sizeof(name)) == 0 &&
          strcmp(name, "oidc:a_b@x.y") == 0, "characters a local name may not have replaced");
    CHECK(oidc_account_name(c, "empty", name, sizeof(name)) == 0 &&
          strcmp(name, "oidc:6f1c-22") == 0, "empty claim falls back to sub");
    CHECK(oidc_account_name(c, NULL, name, sizeof(name)) == 0 &&
          strcmp(name, "oidc:6f1c-22") == 0, "no claim configured: sub");
    CHECK(oidc_is_account_name(name) && !oidc_is_account_name("alice"), "prefix recognised");
    cJSON_Delete(c);

    char longv[300];
    memset(longv, 'x', sizeof(longv) - 1);
    longv[sizeof(longv) - 1] = '\0';
    cJSON *l = cJSON_CreateObject();
    cJSON_AddStringToObject(l, "sub", longv);
    CHECK(oidc_account_name(l, "sub", name, sizeof(name)) == 0 && strlen(name) == MAX_USERNAME_LEN - 1,
          "long value cut to an account name");
    cJSON_Delete(l);

    cJSON *none = cJSON_Parse("{\"sub\":7}");
    CHECK(oidc_account_name(none, "sub", name, sizeof(name)) == -1 && name[0] == '\0', "no usable value");
    cJSON_Delete(none);
}

static void test_codecs(void) {
    /* RFC 7636 appendix B */
    char ch[64];
    CHECK(oidc_pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk", ch, sizeof(ch)) == 0 &&
          strcmp(ch, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM") == 0, "PKCE S256 test vector");
    CHECK(oidc_pkce_challenge("x", ch, 10) == -1, "PKCE out too small");

    const char *samples[] = { "", "f", "fo", "foo", "foob", "fooba", "foobar" };
    const char *expect[] = { "", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy" };
    int all = 1;
    for (int i = 0; i < 7; i++) {
        char *e = oidc_b64url_encode((const unsigned char *)samples[i], strlen(samples[i]));
        size_t n = 0;
        unsigned char *d = oidc_b64url_decode(e, strlen(e), &n);
        if (strcmp(e, expect[i]) != 0 || !d || n != strlen(samples[i]) || memcmp(d, samples[i], n) != 0) all = 0;
        free(e);
        free(d);
    }
    CHECK(all, "base64url round trip (RFC 4648 vectors)");
    unsigned char bytes[] = { 0xfb, 0xff, 0xfe };
    char *e = oidc_b64url_encode(bytes, 3);
    CHECK(strcmp(e, "-__-") == 0, "url-safe alphabet");
    free(e);
    size_t n;
    CHECK(oidc_b64url_decode("Zm9v+g", 6, &n) == NULL, "standard alphabet refused");
    CHECK(oidc_b64url_decode("Z", 1, &n) == NULL, "impossible length refused");

    char *u = oidc_url_encode("a b&c=d/é~");
    CHECK(strcmp(u, "a%20b%26c%3Dd%2F%C3%A9~") == 0, "URL encoding");
    free(u);
}

int main(void) {
    printf("[-] oidc_claims\n");
    test_id_token();
    test_roles();
    test_names();
    test_codecs();
    if (failed) {
        printf("FAIL: %d failure(s)\n", failed);
        return 1;
    }
    printf("PASS: 0 failure(s)\n");
    return 0;
}
