/*
 * OpenID Connect login for the web UI (see http_oidc.h and docs/OIDC.md).
 *
 *   GET  /api/auth/oidc/login      302 to the provider (open)
 *   GET  /api/auth/oidc/callback   the provider sends the browser back here (open, cross-site)
 *   POST /api/auth/oidc/handoff    {"code"} -> a session token, as POST /api/auth/token (open)
 *   GET  /api/auth/oidc/config     the settings, without the client secret (admin)
 *   PUT  /api/auth/oidc/config     change them (admin; POST works too)
 *
 * Whether it is offered, and the button text, is in GET /api/auth/providers (http_api_auth.c).
 *
 * The callback never puts the session token in a URL: it redirects to
 * "<page>#oidc_handoff=<code>", a one-time code that the web UI trades for the token within
 * HANDOFF_TTL_S, from the same address. Errors come back as "<page>#oidc_error=<reason>". The
 * page is the app's, /app/.
 *
 * /login also sets the cookie LOGIN_COOKIE, the SHA-256 of the state, and the callback requires it:
 * the state proves that this Hub started the login, the cookie that this browser did (a callback
 * URL someone else started and sent as a link fails). SameSite=Lax lets it through on the
 * provider's top-level redirect back.
 */
#include "http_oidc.h"
#include "oidc_claims.h"
#include "http_util.h"
#include "sha256.h"
#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define OIDC_CA_BUNDLE "/data/harmony/cacert.pem"
#define OIDC_CONFIG_MAX 16384
#define OIDC_FETCH_MAX 65536
#define OIDC_FETCH_TIMEOUT_S 10
#define DISCOVERY_TTL_S 3600
#define DISCOVERY_RETRY_S 30
#define PENDING_MAX 8
#define PENDING_TTL_S 600
#define HANDOFF_MAX 8
#define HANDOFF_TTL_S 60
#define VALUES_MAX 16
#define VALUE_LEN_MAX 64

struct oidc_config {
    int enabled;
    char issuer[256];
    char client_id[128];
    char client_secret[256];
    char redirect_uri[256];
    char scopes[128];          /* asked for besides "openid" */
    char username_claim[64];
    char role_claim[128];
    char label[64];
    cJSON *admin_values;       /* arrays of strings, owned */
    cJSON *user_values;
};

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---- settings ---- */

static void config_defaults(struct oidc_config *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->scopes, sizeof(c->scopes), "profile");
    snprintf(c->username_claim, sizeof(c->username_claim), "preferred_username");
    snprintf(c->role_claim, sizeof(c->role_claim), "groups");
    snprintf(c->label, sizeof(c->label), "Single sign-on");
}

static void config_free(struct oidc_config *c) {
    cJSON_Delete(c->admin_values);
    cJSON_Delete(c->user_values);
    c->admin_values = c->user_values = NULL;
}

static void copy_str(cJSON *obj, const char *key, char *out, size_t out_sz) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(v) && strlen(v->valuestring) < out_sz) snprintf(out, out_sz, "%s", v->valuestring);
}

static cJSON *copy_values(cJSON *obj, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    cJSON *out = cJSON_CreateArray();
    const cJSON *it;
    if (cJSON_IsArray(v)) {
        cJSON_ArrayForEach(it, v) {
            if (cJSON_IsString(it) && it->valuestring[0] && strlen(it->valuestring) <= VALUE_LEN_MAX &&
                cJSON_GetArraySize(out) < VALUES_MAX) {
                cJSON_AddItemToArray(out, cJSON_CreateString(it->valuestring));
            }
        }
    }
    return out;
}

/* The settings from oidc.json into c (defaults for what is missing). 0, or -1 when the file
 * exists but cannot be read; c is usable either way and must be freed with config_free. */
static int config_load(struct oidc_config *c) {
    config_defaults(c);
    size_t len = 0;
    char *text = read_file_text_alloc(HARMONY_OIDC_JSON, OIDC_CONFIG_MAX, &len);
    cJSON *root = text ? cJSON_Parse(text) : NULL;
    if (text) {
        http_auth_wipe(text, len);
        free(text);
    }
    if (!root) {
        c->admin_values = cJSON_CreateArray();
        c->user_values = cJSON_CreateArray();
        return access(HARMONY_OIDC_JSON, F_OK) == 0 ? -1 : 0;
    }
    const cJSON *en = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    c->enabled = cJSON_IsTrue(en);
    copy_str(root, "issuer", c->issuer, sizeof(c->issuer));
    copy_str(root, "client_id", c->client_id, sizeof(c->client_id));
    copy_str(root, "client_secret", c->client_secret, sizeof(c->client_secret));
    copy_str(root, "redirect_uri", c->redirect_uri, sizeof(c->redirect_uri));
    copy_str(root, "scopes", c->scopes, sizeof(c->scopes));
    copy_str(root, "username_claim", c->username_claim, sizeof(c->username_claim));
    copy_str(root, "role_claim", c->role_claim, sizeof(c->role_claim));
    copy_str(root, "label", c->label, sizeof(c->label));
    c->admin_values = copy_values(root, "admin_values");
    c->user_values = copy_values(root, "user_values");
    cJSON *sec = cJSON_GetObjectItemCaseSensitive(root, "client_secret");
    if (cJSON_IsString(sec)) http_auth_wipe(sec->valuestring, strlen(sec->valuestring));
    cJSON_Delete(root);
    return 0;
}

/* 1 when the settings are complete enough to log in with */
static int config_usable(const struct oidc_config *c) {
    return c->enabled && c->issuer[0] && c->client_id[0] && c->redirect_uri[0] && c->role_claim[0] &&
           (cJSON_GetArraySize(c->admin_values) > 0 || cJSON_GetArraySize(c->user_values) > 0);
}

/* What a session depends on: provider, client, where the claims are read and what they map to.
 * The button text is left out (changing it ends no session). Empty when OIDC is not usable. */
static void config_fingerprint(const struct oidc_config *c, char out[HTTP_AUTH_OIDC_FP_MAX]) {
    out[0] = '\0';
    if (!config_usable(c)) return;
    char *admins = cJSON_PrintUnformatted(c->admin_values);
    char *users = cJSON_PrintUnformatted(c->user_values);
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    const char *parts[] = { c->issuer, c->client_id, c->client_secret, c->redirect_uri, c->username_claim,
                            c->role_claim, admins ? admins : "", users ? users : "" };
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        sha256_update(&ctx, (const uint8_t *)parts[i], strlen(parts[i]) + 1);
    }
    uint8_t d[32];
    sha256_final(d, &ctx);
    for (int i = 0; i < (HTTP_AUTH_OIDC_FP_MAX - 1) / 2; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
    free(admins);
    free(users);
}

/* Settings cached by the file's signature: the session check runs on every request */
static struct {
    int valid;
    struct stat st;
    int exists;
    char fp[HTTP_AUTH_OIDC_FP_MAX];
} s_fp_cache;

/* Called by validate_auth_session() (http_auth.c) with its s_session_mutex held, so the lock
 * order is s_session_mutex, then s_lock: nothing here calls into http_auth.c while holding s_lock.
 * config_load() reads the file under both locks, only when oidc.json changed. */
static int session_check(const char *fp) {
    struct stat st;
    int exists = stat(HARMONY_OIDC_JSON, &st) == 0;
    pthread_mutex_lock(&s_lock);
    if (!s_fp_cache.valid || exists != s_fp_cache.exists ||
        (exists && (st.st_mtime != s_fp_cache.st.st_mtime || st.st_size != s_fp_cache.st.st_size ||
                    st.st_ino != s_fp_cache.st.st_ino))) {
        struct oidc_config c;
        config_load(&c);
        config_fingerprint(&c, s_fp_cache.fp);
        config_free(&c);
        s_fp_cache.valid = 1;
        s_fp_cache.exists = exists;
        if (exists) s_fp_cache.st = st;
    }
    int ok = fp && fp[0] && s_fp_cache.fp[0] && strcmp(fp, s_fp_cache.fp) == 0;
    pthread_mutex_unlock(&s_lock);
    return ok;
}

/* ---- outbound requests through hub_fetch ---- */

static int url_scheme_ok(const char *url) {
#ifdef TEST_HARNESS
    /* the tests' provider runs on plain HTTP on the loopback */
    if (strncmp(url, "http://127.0.0.1:", 17) == 0) return 1;
#endif
    /* The ID token is trusted because it comes over a verified TLS connection (oidc_claims.h):
     * no plain HTTP to the provider */
    return strncmp(url, "https://", 8) == 0 && url[8] && !strpbrk(url, " \t\r\n\"'<>\\");
}

static int temp_file(char *path, size_t path_sz, const char *content, size_t len) {
    snprintf(path, path_sz, "/tmp/oidc_XXXXXX");
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    fchmod(fd, 0600);
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, content + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(path);
            return -1;
        }
        off += (size_t)w;
    }
    close(fd);
    return 0;
}

/* GET (data == NULL) or form POST to url with hub_fetch. The answer body in *out (caller frees),
 * HTTP status in *status. 0 on a 2xx answer, -1 otherwise with a reason in err. */
static int oidc_fetch(const char *url, const char *data, const char *auth_header, char **out, int *status,
                      char *err, size_t err_sz) {
    *out = NULL;
    *status = 0;
    if (!url_scheme_ok(url)) {
        snprintf(err, err_sz, "not an https URL");
        return -1;
    }
    if (!hub_fetch_available()) {
        snprintf(err, err_sz, "hub_fetch is not installed");
        return -1;
    }
    char hpath[32] = "", dpath[32] = "", spath[32] = "", opath[32] = "";
    char headers[512];
    int hl = snprintf(headers, sizeof(headers), "Accept: application/json\n%s%s%s",
                      data ? "Content-Type: application/x-www-form-urlencoded\n" : "",
                      auth_header ? auth_header : "", auth_header ? "\n" : "");
    int rc = -1;
    if (hl < 0 || (size_t)hl >= sizeof(headers) ||
        temp_file(hpath, sizeof(hpath), headers, (size_t)hl) != 0 ||
        (data && temp_file(dpath, sizeof(dpath), data, strlen(data)) != 0) ||
        temp_file(spath, sizeof(spath), "", 0) != 0 ||
        temp_file(opath, sizeof(opath), "", 0) != 0) {
        snprintf(err, err_sz, "no room in /tmp");
        goto out;
    }
    http_auth_wipe(headers, sizeof(headers));
    char tsec[8], maxb[16];
    snprintf(tsec, sizeof(tsec), "%d", OIDC_FETCH_TIMEOUT_S);
    snprintf(maxb, sizeof(maxb), "%d", OIDC_FETCH_MAX);
    char *argv[24];
    int a = 0;
    argv[a++] = (char *)hub_fetch_path();
    argv[a++] = "-T";
    argv[a++] = tsec;
    argv[a++] = "--ca";
    argv[a++] = OIDC_CA_BUNDLE;
    argv[a++] = "--max";
    argv[a++] = maxb;
    argv[a++] = "--no-redirect";
    argv[a++] = "--header-file";
    argv[a++] = hpath;
    if (data) {
        argv[a++] = "-X";
        argv[a++] = "POST";
        argv[a++] = "--data-file";
        argv[a++] = dpath;
    }
    argv[a++] = "--status-file";
    argv[a++] = spath;
    argv[a++] = "-o";
    argv[a++] = opath;
    argv[a++] = (char *)url;
    argv[a] = NULL;
    int run = run_argv_limited(argv, opath, OIDC_FETCH_MAX, (OIDC_FETCH_TIMEOUT_S * 2 + 2) * 1000);
    size_t slen = 0;
    char *st = read_file_text_alloc(spath, 1024, &slen);
    char ferr[160] = "";
    if (st) {
        char *save = NULL;
        for (char *line = strtok_r(st, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            if (strncmp(line, "status=", 7) == 0) *status = atoi(line + 7);
            else if (strncmp(line, "error=", 6) == 0) snprintf(ferr, sizeof(ferr), "%s", line + 6);
        }
        free(st);
    }
    size_t olen = 0;
    *out = read_file_text_alloc(opath, OIDC_FETCH_MAX, &olen);
    if (run == RUN_TOO_SLOW) snprintf(err, err_sz, "timed out");
    else if (run != 0 && ferr[0]) snprintf(err, err_sz, "%s", ferr);
    else if (run != 0) snprintf(err, err_sz, "HTTP %d", *status);
    else rc = 0;
out:
    if (hpath[0]) unlink(hpath);
    if (dpath[0]) unlink(dpath);
    if (spath[0]) unlink(spath);
    if (opath[0]) unlink(opath);
    return rc;
}

/* ---- discovery ---- */

static struct {
    char issuer[256];
    char auth_ep[512];
    char token_ep[512];
    time_t fetched;
    char failed_issuer[256];
    time_t failed;
    int in_flight;
} s_disc;

/* Endpoints of issuer from its discovery document, cached for DISCOVERY_TTL_S.
 * /login needs no credentials and the fetch can hold an HTTP worker for up to
 * (OIDC_FETCH_TIMEOUT_S x 2 + 2) s, so a slow or unreachable provider must not take all of them:
 * one fetch runs at a time (other callers fail at once instead of waiting for it), and a failed
 * one is not tried again for DISCOVERY_RETRY_S. */
static int discover(const char *issuer, char *auth_ep, size_t auth_sz, char *token_ep, size_t token_sz,
                    char *err, size_t err_sz) {
    time_t now = time(NULL);
    pthread_mutex_lock(&s_lock);
    if (s_disc.fetched && strcmp(s_disc.issuer, issuer) == 0 && now - s_disc.fetched < DISCOVERY_TTL_S &&
        now >= s_disc.fetched) {
        snprintf(auth_ep, auth_sz, "%s", s_disc.auth_ep);
        snprintf(token_ep, token_sz, "%s", s_disc.token_ep);
        pthread_mutex_unlock(&s_lock);
        return 0;
    }
    if (s_disc.failed && strcmp(s_disc.failed_issuer, issuer) == 0 && now - s_disc.failed < DISCOVERY_RETRY_S &&
        now >= s_disc.failed) {
        pthread_mutex_unlock(&s_lock);
        snprintf(err, err_sz, "failed less than %d s ago, not tried again yet", DISCOVERY_RETRY_S);
        return -1;
    }
    if (s_disc.in_flight) {
        pthread_mutex_unlock(&s_lock);
        snprintf(err, err_sz, "another discovery is running");
        return -1;
    }
    s_disc.in_flight = 1;
    pthread_mutex_unlock(&s_lock);

    char url[320];
    size_t il = strlen(issuer);
    snprintf(url, sizeof(url), "%s%s.well-known/openid-configuration", issuer,
             (il && issuer[il - 1] == '/') ? "" : "/");
    char *body = NULL;
    int status = 0;
    int rc = -1;
    cJSON *doc = NULL;
    if (oidc_fetch(url, NULL, NULL, &body, &status, err, err_sz) == 0) {
        doc = body ? cJSON_Parse(body) : NULL;
        const cJSON *iss = cJSON_GetObjectItemCaseSensitive(doc, "issuer");
        const cJSON *ae = cJSON_GetObjectItemCaseSensitive(doc, "authorization_endpoint");
        const cJSON *te = cJSON_GetObjectItemCaseSensitive(doc, "token_endpoint");
        /* OpenID Connect Discovery 1.0, section 4.3: the issuer in the document must be the one asked */
        if (!cJSON_IsString(iss) || strcmp(iss->valuestring, issuer) != 0) {
            snprintf(err, err_sz, "discovery document names another issuer");
        } else if (!cJSON_IsString(ae) || !url_scheme_ok(ae->valuestring) || strlen(ae->valuestring) >= auth_sz ||
                   !cJSON_IsString(te) || !url_scheme_ok(te->valuestring) || strlen(te->valuestring) >= token_sz) {
            snprintf(err, err_sz, "discovery document without usable endpoints");
        } else {
            snprintf(auth_ep, auth_sz, "%s", ae->valuestring);
            snprintf(token_ep, token_sz, "%s", te->valuestring);
            rc = 0;
        }
    }
    free(body);
    pthread_mutex_lock(&s_lock);
    s_disc.in_flight = 0;
    if (rc == 0) {
        snprintf(s_disc.issuer, sizeof(s_disc.issuer), "%s", issuer);
        snprintf(s_disc.auth_ep, sizeof(s_disc.auth_ep), "%s", auth_ep);
        snprintf(s_disc.token_ep, sizeof(s_disc.token_ep), "%s", token_ep);
        s_disc.fetched = now;
        s_disc.failed = 0;
    } else {
        snprintf(s_disc.failed_issuer, sizeof(s_disc.failed_issuer), "%s", issuer);
        s_disc.failed = time(NULL);
    }
    pthread_mutex_unlock(&s_lock);
    cJSON_Delete(doc);
    return rc;
}

/* ---- logins in progress and finished ones waiting for the web UI ---- */

struct pending_login {
    int used;
    char state[33];
    char nonce[33];
    char verifier[65];
    char fp[HTTP_AUTH_OIDC_FP_MAX];
    time_t created;
};

struct handoff {
    int used;
    char code[33];
    char token[68];
    char username[MAX_USERNAME_LEN];
    enum http_role role;
    char client_ip[48];
    time_t created;
};

static struct pending_login s_pending[PENDING_MAX];
static struct handoff s_handoff[HANDOFF_MAX];

static int pending_add(const struct pending_login *p) {
    time_t now = time(NULL);
    pthread_mutex_lock(&s_lock);
    int slot = -1, oldest = 0;
    for (int i = 0; i < PENDING_MAX; i++) {
        if (!s_pending[i].used || now - s_pending[i].created > PENDING_TTL_S || now < s_pending[i].created) {
            slot = i;
            break;
        }
        if (s_pending[i].created < s_pending[oldest].created) oldest = i;
    }
    if (slot < 0) slot = oldest;
    s_pending[slot] = *p;
    s_pending[slot].used = 1;
    s_pending[slot].created = now;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

/* Takes the login with this state out of the table (each state is good for one callback) */
static int pending_take(const char *state, struct pending_login *out) {
    time_t now = time(NULL);
    int found = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < PENDING_MAX; i++) {
        if (s_pending[i].used && state[0] && http_auth_secret_equal(s_pending[i].state, state)) {
            if (now - s_pending[i].created <= PENDING_TTL_S && now >= s_pending[i].created) {
                *out = s_pending[i];
                found = 1;
            }
            http_auth_wipe(&s_pending[i], sizeof(s_pending[i]));
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return found ? 0 : -1;
}

static int handoff_add(const struct handoff *h) {
    time_t now = time(NULL);
    pthread_mutex_lock(&s_lock);
    int slot = -1, oldest = 0;
    for (int i = 0; i < HANDOFF_MAX; i++) {
        if (!s_handoff[i].used || now - s_handoff[i].created > HANDOFF_TTL_S || now < s_handoff[i].created) {
            slot = i;
            break;
        }
        if (s_handoff[i].created < s_handoff[oldest].created) oldest = i;
    }
    if (slot < 0) slot = oldest;
    s_handoff[slot] = *h;
    s_handoff[slot].used = 1;
    s_handoff[slot].created = now;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

static int handoff_take(const char *code, const char *client_ip, struct handoff *out) {
    time_t now = time(NULL);
    int found = 0;
    pthread_mutex_lock(&s_lock);
    for (int i = 0; i < HANDOFF_MAX; i++) {
        if (s_handoff[i].used && code[0] && http_auth_secret_equal(s_handoff[i].code, code)) {
            if (now - s_handoff[i].created <= HANDOFF_TTL_S && now >= s_handoff[i].created &&
                strcmp(s_handoff[i].client_ip, client_ip) == 0) {
                *out = s_handoff[i];
                found = 1;
            }
            http_auth_wipe(&s_handoff[i], sizeof(s_handoff[i]));
            break;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return found ? 0 : -1;
}

/* ---- answers ---- */

/* set_cookie: the value of a Set-Cookie header, or NULL */
static void send_redirect(int fd, const char *location, const char *set_cookie) {
    size_t n = strlen(location) + (set_cookie ? strlen(set_cookie) : 0) + 256;
    char *resp = malloc(n);
    if (!resp) {
        close(fd);
        return;
    }
    int len = snprintf(resp, n,
                       "HTTP/1.1 302 Found\r\n"
                       "Location: %s\r\n"
                       "%s%s%s"
                       "Cache-Control: no-store\r\n"
                       "Referrer-Policy: no-referrer\r\n"
                       "Content-Length: 0\r\n"
                       "Connection: close\r\n\r\n",
                       location, set_cookie ? "Set-Cookie: " : "", set_cookie ? set_cookie : "",
                       set_cookie ? "\r\n" : "");
    if (len > 0) http_send_all(fd, resp, (size_t)len);
    free(resp);
    close(fd);
}

/* The page the login returns to: the app's */
#define RETURN_PAGE "/app/"
#define LOGIN_COOKIE "hng_oidc"
#define LOGIN_COOKIE_ATTRS "; Path=/api/auth/oidc; HttpOnly; SameSite=Lax"
#define CLEAR_LOGIN_COOKIE LOGIN_COOKIE "=" LOGIN_COOKIE_ATTRS "; Max-Age=0"

static void redirect_error_cookie(int fd, const char *reason, const char *set_cookie) {
    char loc[96];
    snprintf(loc, sizeof(loc), RETURN_PAGE "#oidc_error=%s", reason);
    send_redirect(fd, loc, set_cookie);
}

static void redirect_error(int fd, const char *reason) {
    redirect_error_cookie(fd, reason, NULL);
}

/* The callback's answers end the login either way: they clear the cookie */
static void callback_error(int fd, const char *reason) {
    redirect_error_cookie(fd, reason, CLEAR_LOGIN_COOKIE);
}

/* LOGIN_COOKIE's value from the request's Cookie header into out ("" when there is none) */
static void login_cookie(const char *req, char *out, size_t out_sz) {
    out[0] = '\0';
    char header[1024];
    if (!http_header_value(req, "Cookie", header, sizeof(header))) return;
    const size_t name_len = strlen(LOGIN_COOKIE);
    char *save = NULL;
    for (char *part = strtok_r(header, ";", &save); part; part = strtok_r(NULL, ";", &save)) {
        while (*part == ' ') part++;
        if (strncmp(part, LOGIN_COOKIE, name_len) == 0 && part[name_len] == '=') {
            snprintf(out, out_sz, "%s", part + name_len + 1);
            return;
        }
    }
}

/* ---- routes ---- */

int http_oidc_is_open_route(const char *method, const char *clean_path) {
    if (strcmp(method, "GET") == 0) {
        return strcmp(clean_path, "/api/auth/oidc/login") == 0 || strcmp(clean_path, HTTP_OIDC_CALLBACK_PATH) == 0;
    }
    return strcmp(method, "POST") == 0 && strcmp(clean_path, "/api/auth/oidc/handoff") == 0;
}

int http_oidc_is_cross_site_route(const char *method, const char *clean_path) {
    return strcmp(method, "GET") == 0 && strcmp(clean_path, HTTP_OIDC_CALLBACK_PATH) == 0;
}

void http_oidc_add_provider(cJSON *providers) {
    struct oidc_config c;
    config_load(&c);
    if (config_usable(&c) && http_auth_is_enabled()) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "id", "oidc");
        cJSON_AddStringToObject(e, "label", c.label);
        cJSON_AddStringToObject(e, "login_url", "/api/auth/oidc/login");
        cJSON_AddItemToArray(providers, e);
    }
    config_free(&c);
}

static void handle_login(int fd) {
    struct oidc_config c;
    config_load(&c);
    char auth_ep[512], token_ep[512], err[160];
    if (!config_usable(&c)) {
        config_free(&c);
        redirect_error(fd, "disabled");
        return;
    }
    if (!http_auth_is_enabled()) {
        config_free(&c);
        redirect_error(fd, "auth_off");
        return;
    }
    if (discover(c.issuer, auth_ep, sizeof(auth_ep), token_ep, sizeof(token_ep), err, sizeof(err)) != 0) {
        printf("[-] OIDC: discovery for %s failed: %s\n", c.issuer, err);
        config_free(&c);
        redirect_error(fd, "provider");
        return;
    }
    struct pending_login p;
    memset(&p, 0, sizeof(p));
    char challenge[64];
    if (generate_random_hex(p.state, 16) != 0 || generate_random_hex(p.nonce, 16) != 0 ||
        generate_random_hex(p.verifier, 32) != 0 || oidc_pkce_challenge(p.verifier, challenge, sizeof(challenge)) != 0) {
        config_free(&c);
        redirect_error(fd, "internal");
        return;
    }
    config_fingerprint(&c, p.fp);
    pending_add(&p);

    char scope[160];
    snprintf(scope, sizeof(scope), "openid%s%s", c.scopes[0] ? " " : "", c.scopes);
    char *e_client = oidc_url_encode(c.client_id);
    char *e_redirect = oidc_url_encode(c.redirect_uri);
    char *e_scope = oidc_url_encode(scope);
    size_t n = strlen(auth_ep) + 1024;
    char *loc = malloc(n);
    if (e_client && e_redirect && e_scope && loc) {
        snprintf(loc, n,
                 "%s%sresponse_type=code&client_id=%s&redirect_uri=%s&scope=%s&state=%s&nonce=%s"
                 "&code_challenge=%s&code_challenge_method=S256",
                 auth_ep, strchr(auth_ep, '?') ? "&" : "?", e_client, e_redirect, e_scope, p.state, p.nonce,
                 challenge);
        char cookie[160], state_hash[65];
        sha256_hex((const uint8_t *)p.state, strlen(p.state), state_hash);
        snprintf(cookie, sizeof(cookie), LOGIN_COOKIE "=%s" LOGIN_COOKIE_ATTRS "; Max-Age=%d", state_hash,
                 PENDING_TTL_S);
        send_redirect(fd, loc, cookie);
    } else {
        redirect_error(fd, "internal");
    }
    free(e_client);
    free(e_redirect);
    free(e_scope);
    free(loc);
    http_auth_wipe(&p, sizeof(p));
    config_free(&c);
}

/* The token request: code for tokens, with the PKCE verifier; the client secret, when there is
 * one, as HTTP Basic (RFC 6749 section 2.3.1). The ID token from the answer in *id_token. */
static int exchange_code(const struct oidc_config *c, const char *token_ep, const char *code,
                         const char *verifier, char **id_token, char *err, size_t err_sz) {
    *id_token = NULL;
    char *e_code = oidc_url_encode(code);
    char *e_redirect = oidc_url_encode(c->redirect_uri);
    char *e_client = oidc_url_encode(c->client_id);
    char *e_verifier = oidc_url_encode(verifier);
    char *form = NULL, *auth = NULL;
    int rc = -1;
    if (!e_code || !e_redirect || !e_client || !e_verifier) goto out;
    size_t n = strlen(e_code) + strlen(e_redirect) + strlen(e_client) + strlen(e_verifier) + 128;
    form = malloc(n);
    if (!form) goto out;
    snprintf(form, n, "grant_type=authorization_code&code=%s&redirect_uri=%s&client_id=%s&code_verifier=%s",
             e_code, e_redirect, e_client, e_verifier);
    if (c->client_secret[0]) {
        char *e_secret = oidc_url_encode(c->client_secret);
        if (!e_secret) goto out;
        size_t pl = strlen(e_client) + strlen(e_secret) + 2;
        char *pair = malloc(pl);
        if (!pair) {
            free(e_secret);
            goto out;
        }
        snprintf(pair, pl, "%s:%s", e_client, e_secret);
        char *b64 = b64_encode((const unsigned char *)pair, strlen(pair));
        http_auth_wipe(pair, pl);
        http_auth_wipe(e_secret, strlen(e_secret));
        free(pair);
        free(e_secret);
        if (!b64) goto out;
        size_t al = strlen(b64) + 32;
        auth = malloc(al);
        if (auth) snprintf(auth, al, "Authorization: Basic %s", b64);
        http_auth_wipe(b64, strlen(b64));
        free(b64);
        if (!auth) goto out;
    }
    char *body = NULL;
    int status = 0;
    if (oidc_fetch(token_ep, form, auth, &body, &status, err, err_sz) != 0) {
        /* RFC 6749 section 5.2: the provider names the error */
        cJSON *e = body ? cJSON_Parse(body) : NULL;
        const cJSON *ec = cJSON_GetObjectItemCaseSensitive(e, "error");
        if (cJSON_IsString(ec)) snprintf(err, err_sz, "token request: %.60s (HTTP %d)", ec->valuestring, status);
        cJSON_Delete(e);
    } else {
        cJSON *t = body ? cJSON_Parse(body) : NULL;
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(t, "id_token");
        if (cJSON_IsString(it) && it->valuestring[0]) {
            *id_token = strdup(it->valuestring);
            rc = *id_token ? 0 : -1;
        } else {
            snprintf(err, err_sz, "token answer without an ID token");
        }
        cJSON_Delete(t);
    }
    if (body) {
        http_auth_wipe(body, strlen(body));
        free(body);
    }
out:
    if (form) http_auth_wipe(form, strlen(form));
    if (auth) http_auth_wipe(auth, strlen(auth));
    free(e_code);
    free(e_redirect);
    free(e_client);
    free(e_verifier);
    free(form);
    free(auth);
    return rc;
}

/* The query of the request line, uncut. http_server.c reads the request target into 256 bytes,
 * and a provider's callback is longer (Keycloak's code alone is about 100 characters, others send
 * several hundred): the end of the code went missing. 0, or -1 when there is none or it does
 * not fit. */
static int request_query(const char *req, char *out, size_t out_sz) {
    out[0] = '\0';
    const char *sp = req ? strchr(req, ' ') : NULL;
    if (!sp) return -1;
    const char *end = sp + 1 + strcspn(sp + 1, " \r\n");
    const char *q = memchr(sp + 1, '?', (size_t)(end - sp - 1));
    if (!q) return -1;
    size_t n = (size_t)(end - q - 1);
    if (n >= out_sz) return -1;
    memcpy(out, q + 1, n);
    out[n] = '\0';
    return 0;
}

static void handle_callback(int fd, const char *query, const char *req, const char *client_ip) {
    if (http_auth_lock_remaining(client_ip) > 0) {
        callback_error(fd, "locked");
        return;
    }
    char state[80], code[1024], perr[64];
    http_query_param(query, "state", state, sizeof(state));
    http_query_param(query, "code", code, sizeof(code));
    http_query_param(query, "error", perr, sizeof(perr));

    /* the browser that started the login (the header comment): checked before the state is taken,
     * so a link someone else sent does not use up their login either */
    char cookie[80], state_hash[65];
    login_cookie(req, cookie, sizeof(cookie));
    sha256_hex((const uint8_t *)state, strlen(state), state_hash);
    if (!cookie[0] || !http_auth_secret_equal(cookie, state_hash)) {
        printf("[-] OIDC: callback without this login's cookie (another browser, or cookies blocked)\n");
        http_auth_note_failure(client_ip);
        callback_error(fd, "state");
        return;
    }
    struct pending_login p;
    if (pending_take(state, &p) != 0) {
        http_auth_note_failure(client_ip);
        callback_error(fd, "state");
        return;
    }
    if (perr[0] || !code[0]) {
        /* the user cancelled, or the provider refused (RFC 6749 section 4.1.2.1) */
        printf("[-] OIDC: the provider answered %s\n", perr[0] ? perr : "without a code");
        http_auth_wipe(&p, sizeof(p));
        callback_error(fd, strcmp(perr, "access_denied") == 0 ? "denied" : "provider");
        return;
    }

    struct oidc_config c;
    config_load(&c);
    char fp[HTTP_AUTH_OIDC_FP_MAX];
    config_fingerprint(&c, fp);
    const char *reason = NULL;
    char err[160] = "";
    char auth_ep[512], token_ep[512];
    char *id_token = NULL;
    cJSON *claims = NULL;
    char username[MAX_USERNAME_LEN] = "";
    enum http_role role = ROLE_NONE;

    if (!fp[0] || strcmp(fp, p.fp) != 0 || !http_auth_is_enabled()) {
        reason = "disabled"; /* switched off or changed while the user was at the provider */
    } else if (discover(c.issuer, auth_ep, sizeof(auth_ep), token_ep, sizeof(token_ep), err, sizeof(err)) != 0 ||
               exchange_code(&c, token_ep, code, p.verifier, &id_token, err, sizeof(err)) != 0) {
        reason = "provider";
    } else if (oidc_check_id_token(id_token, c.issuer, c.client_id, p.nonce, time(NULL), &claims, err,
                                   sizeof(err)) != 0) {
        reason = strstr(err, "clock") ? "clock" : "id_token";
    } else if (oidc_account_name(claims, c.username_claim, username, sizeof(username)) != 0) {
        snprintf(err, sizeof(err), "no %s or sub claim", c.username_claim);
        reason = "id_token";
    } else if ((role = oidc_role_from_claims(claims, c.role_claim, c.admin_values, c.user_values)) == ROLE_NONE) {
        snprintf(err, sizeof(err), "%s has no role on this Hub", username);
        reason = "no_role";
    }
    http_auth_wipe(code, sizeof(code));
    if (id_token) {
        http_auth_wipe(id_token, strlen(id_token));
        free(id_token);
    }
    cJSON_Delete(claims);
    config_free(&c);
    if (reason) {
        printf("[-] OIDC: login refused (%s): %s\n", reason, err);
        http_auth_wipe(&p, sizeof(p));
        if (strcmp(reason, "no_role") == 0) http_auth_note_failure(client_ip);
        callback_error(fd, reason);
        return;
    }

    struct handoff h;
    memset(&h, 0, sizeof(h));
    http_auth_set_oidc_check(session_check);
    if (!create_oidc_auth_session(username, role, p.fp, client_ip, h.token, sizeof(h.token)) ||
        generate_random_hex(h.code, 16) != 0) {
        http_auth_wipe(&p, sizeof(p));
        http_auth_wipe(&h, sizeof(h));
        callback_error(fd, "internal");
        return;
    }
    http_auth_wipe(&p, sizeof(p));
    snprintf(h.username, sizeof(h.username), "%s", username);
    h.role = role;
    snprintf(h.client_ip, sizeof(h.client_ip), "%s", client_ip);
    handoff_add(&h);
    http_auth_note_success(client_ip);
    printf("[*] OIDC: %s logged in as %s\n", username, role == ROLE_ADMIN ? "admin" : "user");
    char loc[80];
    snprintf(loc, sizeof(loc), RETURN_PAGE "#oidc_handoff=%s", h.code);
    http_auth_wipe(&h, sizeof(h));
    send_redirect(fd, loc, CLEAR_LOGIN_COOKIE);
}

static void handle_handoff(int fd, const char *body, const char *client_ip) {
    char code[48] = "";
    cJSON *params = parse_request_params(body);
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(params, "code");
    if (cJSON_IsString(jc)) snprintf(code, sizeof(code), "%s", jc->valuestring);
    cJSON_Delete(params);
    struct handoff h;
    if (handoff_take(code, client_ip, &h) != 0) {
        http_auth_note_failure(client_ip);
        send_json_error(fd, 401, "Login code unknown or expired: sign in again");
        close(fd);
        return;
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", 1);
    cJSON_AddStringToObject(r, "access_token", h.token);
    cJSON_AddStringToObject(r, "token_type", "Bearer");
    cJSON_AddNumberToObject(r, "expires_in", AUTH_SESSION_TTL);
    cJSON_AddStringToObject(r, "username", h.username);
    cJSON_AddStringToObject(r, "role", h.role == ROLE_USER ? "user" : "admin");
    http_auth_wipe(&h, sizeof(h));
    send_cjson_resp(fd, 200, r);
    cJSON_Delete(r);
    close(fd);
}

static void handle_get_config(int fd, const char *req) {
    struct oidc_config c;
    int unreadable = config_load(&c) != 0;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", 1);
    cJSON_AddBoolToObject(r, "enabled", c.enabled);
    cJSON_AddBoolToObject(r, "usable", config_usable(&c));
    cJSON_AddBoolToObject(r, "auth_enabled", http_auth_is_enabled());
    cJSON_AddStringToObject(r, "issuer", c.issuer);
    cJSON_AddStringToObject(r, "client_id", c.client_id);
    cJSON_AddBoolToObject(r, "has_client_secret", c.client_secret[0] != '\0');
    cJSON_AddStringToObject(r, "redirect_uri", c.redirect_uri);
    cJSON_AddStringToObject(r, "scopes", c.scopes);
    cJSON_AddStringToObject(r, "username_claim", c.username_claim);
    cJSON_AddStringToObject(r, "role_claim", c.role_claim);
    cJSON_AddItemToObject(r, "admin_values", cJSON_Duplicate(c.admin_values, 1));
    cJSON_AddItemToObject(r, "user_values", cJSON_Duplicate(c.user_values, 1));
    cJSON_AddStringToObject(r, "label", c.label);
    if (unreadable) cJSON_AddStringToObject(r, "warning", "config/oidc.json cannot be read: defaults shown");
    /* what the redirect URI is when the browser reaches the Hub the way it does now */
    char host[160];
    if (http_header_value(req, "Host", host, sizeof(host)) && host[0] && !strpbrk(host, " \t\"'<>/\\")) {
        char hint[256];
        snprintf(hint, sizeof(hint), "http://%s" HTTP_OIDC_CALLBACK_PATH, host);
        cJSON_AddStringToObject(r, "redirect_uri_hint", hint);
    }
    http_auth_wipe(c.client_secret, sizeof(c.client_secret));
    config_free(&c);
    send_cjson_resp(fd, 200, r);
    cJSON_Delete(r);
    close(fd);
}

static int safe_chars(const char *s, const char *extra) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              strchr(extra, *p))) {
            return 0;
        }
    }
    return 1;
}

/* Takes a string field from the request into out when present; -1 when present but wrong */
static int take_str(const cJSON *in, const char *key, char *out, size_t out_sz, const char *extra) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(in, key);
    if (!v) return 0;
    if (!cJSON_IsString(v) || strlen(v->valuestring) >= out_sz || (extra && !safe_chars(v->valuestring, extra)))
        return -1;
    snprintf(out, out_sz, "%s", v->valuestring);
    return 0;
}

static int take_values(const cJSON *in, const char *key, cJSON **out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(in, key);
    if (!v) return 0;
    if (!cJSON_IsArray(v) || cJSON_GetArraySize(v) > VALUES_MAX) return -1;
    const cJSON *it;
    cJSON_ArrayForEach(it, v) {
        if (!cJSON_IsString(it) || !it->valuestring[0] || strlen(it->valuestring) > VALUE_LEN_MAX) return -1;
    }
    cJSON_Delete(*out);
    *out = cJSON_Duplicate(v, 1);
    return 0;
}

static void handle_put_config(int fd, const char *body, const char *req) {
    cJSON *in = parse_request_params(body);
    if (!cJSON_IsObject(in)) {
        cJSON_Delete(in);
        send_json_error(fd, 400, "Expected a JSON object");
        close(fd);
        return;
    }
    struct oidc_config c;
    config_load(&c);
    const char *bad = NULL;
    const cJSON *en = cJSON_GetObjectItemCaseSensitive(in, "enabled");
    if (en && !cJSON_IsBool(en)) bad = "enabled";
    else if (en) c.enabled = cJSON_IsTrue(en);
    if (!bad && take_str(in, "issuer", c.issuer, sizeof(c.issuer), ":/.-_~%?=&+") != 0) bad = "issuer";
    if (!bad && take_str(in, "client_id", c.client_id, sizeof(c.client_id), ":/.-_~@+") != 0) bad = "client_id";
    if (!bad && take_str(in, "client_secret", c.client_secret, sizeof(c.client_secret), NULL) != 0) bad = "client_secret";
    if (!bad && take_str(in, "redirect_uri", c.redirect_uri, sizeof(c.redirect_uri), ":/.-_~[]") != 0) bad = "redirect_uri";
    if (!bad && take_str(in, "scopes", c.scopes, sizeof(c.scopes), " :._-") != 0) bad = "scopes";
    if (!bad && take_str(in, "username_claim", c.username_claim, sizeof(c.username_claim), ":._-") != 0) bad = "username_claim";
    if (!bad && take_str(in, "role_claim", c.role_claim, sizeof(c.role_claim), ":._-") != 0) bad = "role_claim";
    if (!bad && take_str(in, "label", c.label, sizeof(c.label), NULL) != 0) bad = "label";
    if (!bad && take_values(in, "admin_values", &c.admin_values) != 0) bad = "admin_values";
    if (!bad && take_values(in, "user_values", &c.user_values) != 0) bad = "user_values";
    cJSON *sec = cJSON_GetObjectItemCaseSensitive(in, "client_secret");
    if (cJSON_IsString(sec)) http_auth_wipe(sec->valuestring, strlen(sec->valuestring));
    cJSON_Delete(in);

    size_t rl = strlen(c.redirect_uri), cl = strlen(HTTP_OIDC_CALLBACK_PATH);
    if (!bad && c.issuer[0] && !url_scheme_ok(c.issuer)) bad = "issuer (https:// URL)";
    if (!bad && c.redirect_uri[0] &&
        ((strncmp(c.redirect_uri, "http://", 7) != 0 && strncmp(c.redirect_uri, "https://", 8) != 0) ||
         rl < cl || strcmp(c.redirect_uri + rl - cl, HTTP_OIDC_CALLBACK_PATH) != 0)) {
        bad = "redirect_uri (http(s)://<hub>" HTTP_OIDC_CALLBACK_PATH ")";
    }
    if (!bad && c.enabled && !config_usable(&c)) {
        bad = "settings: issuer, client_id, redirect_uri, role_claim and at least one admin or user value are needed";
    }
    if (bad) {
        char msg[200];
        snprintf(msg, sizeof(msg), "Invalid %s", bad);
        http_auth_wipe(c.client_secret, sizeof(c.client_secret));
        config_free(&c);
        send_json_error(fd, 400, msg);
        close(fd);
        return;
    }

    cJSON *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(out, "enabled", c.enabled);
    cJSON_AddStringToObject(out, "issuer", c.issuer);
    cJSON_AddStringToObject(out, "client_id", c.client_id);
    cJSON_AddStringToObject(out, "client_secret", c.client_secret);
    cJSON_AddStringToObject(out, "redirect_uri", c.redirect_uri);
    cJSON_AddStringToObject(out, "scopes", c.scopes);
    cJSON_AddStringToObject(out, "username_claim", c.username_claim);
    cJSON_AddStringToObject(out, "role_claim", c.role_claim);
    cJSON_AddItemToObject(out, "admin_values", cJSON_Duplicate(c.admin_values, 1));
    cJSON_AddItemToObject(out, "user_values", cJSON_Duplicate(c.user_values, 1));
    cJSON_AddStringToObject(out, "label", c.label);
    char *text = cJSON_Print(out);
    cJSON_Delete(out);
    http_auth_wipe(c.client_secret, sizeof(c.client_secret));
    config_free(&c);
    int rc = -1;
    if (text) {
        mkdir("/data/harmony/config", 0755);
        rc = write_file_atomic_sized(HARMONY_OIDC_JSON, text, strlen(text));
        if (rc == 0) chmod(HARMONY_OIDC_JSON, 0600);
        http_auth_wipe(text, strlen(text));
        free(text);
    }
    if (rc != 0) {
        send_json_error(fd, 500, "Could not save config/oidc.json (flash full?)");
        close(fd);
        return;
    }
    /* a new provider or client: discover again; sessions of the old settings end at their next
     * request (session_check) */
    pthread_mutex_lock(&s_lock);
    int in_flight = s_disc.in_flight; /* a running fetch clears it when it ends */
    memset(&s_disc, 0, sizeof(s_disc));
    s_disc.in_flight = in_flight;
    s_fp_cache.valid = 0;
    pthread_mutex_unlock(&s_lock);
    http_auth_set_oidc_check(session_check);
    printf("[*] OIDC: settings saved\n");
    handle_get_config(fd, req);
}

int http_oidc_handle(int client_fd, const char *method, const char *clean_path,
                     const char *body, const char *req,
                     const char *client_ip, enum http_role current_role) {
    if (strncmp(clean_path, "/api/auth/oidc", 14) != 0 || (clean_path[14] != '\0' && clean_path[14] != '/'))
        return 0;
    int get = strcmp(method, "GET") == 0;
    if (get && strcmp(clean_path, "/api/auth/oidc/login") == 0) {
        handle_login(client_fd);
    } else if (get && strcmp(clean_path, HTTP_OIDC_CALLBACK_PATH) == 0) {
        char full_query[2048];
        if (request_query(req, full_query, sizeof(full_query)) != 0) {
            callback_error(client_fd, "provider");
        } else {
            handle_callback(client_fd, full_query, req, client_ip);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(clean_path, "/api/auth/oidc/handoff") == 0) {
        handle_handoff(client_fd, body, client_ip);
    } else if (strcmp(clean_path, "/api/auth/oidc/config") == 0) {
        if (current_role != ROLE_ADMIN) {
            send_json_error(client_fd, 403, "Forbidden: Admin access required");
            close(client_fd);
        } else if (get) {
            handle_get_config(client_fd, req);
        } else if (strcmp(method, "PUT") == 0 || strcmp(method, "POST") == 0) {
            handle_put_config(client_fd, body, req);
        } else {
            send_json_error(client_fd, 405, "Method not allowed");
            close(client_fd);
        }
    } else {
        send_json_error(client_fd, 404, "Not found");
        close(client_fd);
    }
    return 1;
}
