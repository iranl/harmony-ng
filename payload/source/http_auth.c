#define _GNU_SOURCE
#include "http_auth.h"
#include "http_util.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <ctype.h>
#include <pthread.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <strings.h>

struct auth_session {
    char token[68];
    char username[MAX_USERNAME_LEN];
    enum http_role role;
    time_t created_at;
    time_t expires_at;
    time_t last_seen;
    char client_ip[40];
    /* what the session was granted for: the account's digest at the login, and whether
     * authentication was off then (any name and password gave a session) */
    char ha1[65];
    int made_auth_off;
    /* an OpenID Connect login (http_oidc.c): no local account behind it, valid while the login
     * configuration it was made with (oidc_fp) still holds */
    int oidc;
    char oidc_fp[HTTP_AUTH_OIDC_FP_MAX];
    int active;
};

static struct auth_session s_sessions[MAX_AUTH_SESSIONS];
static pthread_mutex_t s_session_mutex = PTHREAD_MUTEX_INITIALIZER;
static http_auth_oidc_check_fn s_oidc_check;

void http_auth_set_oidc_check(http_auth_oidc_check_fn fn) {
    s_oidc_check = fn;
}
static int s_accounts_unreadable_logged;

/* Overwrites a secret in memory; the volatile stores are not dropped as dead by the compiler
 * (memset of a buffer that is not read again can be) */
void http_auth_wipe(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static const struct user_account *find_account(const struct user_account *users, int count, const char *name);

/* Moves on whenever a credential may have ended: a session ended or its slot reused, the accounts
 * or the token file written. The WebSocket clients are checked again when it moved (hub_ws.c). */
static unsigned int s_auth_gen = 1;

static void auth_changed(void) {
    __sync_add_and_fetch(&s_auth_gen, 1);
}

unsigned int http_auth_generation(void) {
    return __sync_add_and_fetch(&s_auth_gen, 0);
}

/* The account and token files as the daemon last saw them: a change made outside the daemon
 * (hub_user.sh, a hand edit, a file copied back) moves the generation, so the open WebSockets
 * are checked again at once, and a change of the authentication switch ends every session, as
 * the API routes that turn it on or off do. The daemon's own writes are recorded as seen. */
struct file_sig {
    int exists;
    dev_t dev;
    ino_t ino;
    off_t size;
    time_t mtime, ctime;
    long mtime_ns, ctime_ns;
};

enum { WATCH_USERS, WATCH_CONF, WATCH_TOKENS, WATCH_FILES };
static const char *const s_watch_paths[WATCH_FILES] = {HARMONY_USERS_JSON, HARMONY_AUTH_CONF, HARMONY_TOKENS_JSON};
static struct file_sig s_watch_sig[WATCH_FILES];
static int s_watch_auth_enabled = -1; /* -1: not known yet */
static int s_watch_ready;
static pthread_mutex_t s_watch_mutex = PTHREAD_MUTEX_INITIALIZER;

static void file_sig_read(const char *path, struct file_sig *sig) {
    struct stat st;
    memset(sig, 0, sizeof(*sig));
    if (stat(path, &st) != 0) return;
    sig->exists = 1;
    sig->dev = st.st_dev;
    sig->ino = st.st_ino;
    sig->size = st.st_size;
    sig->mtime = st.st_mtime;
    sig->ctime = st.st_ctime;
    sig->mtime_ns = (long)st.st_mtim.tv_nsec;
    sig->ctime_ns = (long)st.st_ctim.tv_nsec;
}

static int file_sig_same(const struct file_sig *a, const struct file_sig *b) {
    return a->exists == b->exists && a->dev == b->dev && a->ino == b->ino && a->size == b->size &&
           a->mtime == b->mtime && a->ctime == b->ctime && a->mtime_ns == b->mtime_ns && a->ctime_ns == b->ctime_ns;
}

void http_auth_drop_all_sessions(void);

/* The authentication switch as last seen. A change (on to off or off to on) ends every session,
 * as when the API turns it on or off. Called without the watch lock. */
static void auth_switch_seen(int auth_enabled) {
    pthread_mutex_lock(&s_watch_mutex);
    int before = s_watch_auth_enabled;
    s_watch_auth_enabled = auth_enabled;
    pthread_mutex_unlock(&s_watch_mutex);
    if (before >= 0 && before != auth_enabled) http_auth_drop_all_sessions();
}

void http_auth_watch_files(void) {
    struct file_sig now[WATCH_FILES];
    int users_changed = 0, tokens_changed = 0;
    /* the stat() calls under the lock too: one read before a save of the daemon and taken over
     * after watch_note_own_write() would put the older signature back, and the next check would
     * see a change outside the daemon that never was. Nothing else is taken under this lock. */
    pthread_mutex_lock(&s_watch_mutex);
    for (int f = 0; f < WATCH_FILES; f++) file_sig_read(s_watch_paths[f], &now[f]);
    int first = !s_watch_ready;
    for (int f = 0; f < WATCH_FILES; f++) {
        if (!first && file_sig_same(&now[f], &s_watch_sig[f])) continue;
        if (f == WATCH_TOKENS) tokens_changed = 1;
        else users_changed = 1;
        s_watch_sig[f] = now[f];
    }
    s_watch_ready = 1;
    pthread_mutex_unlock(&s_watch_mutex);
    if (!users_changed && !tokens_changed) return;
    if (users_changed) {
        /* not under the watch lock: loading may resave the file, which records it here */
        int auth_enabled = 0;
        load_user_accounts(NULL, 0, &auth_enabled);
        auth_switch_seen(auth_enabled);
    }
    if (first) return; /* the first look only records what is there */
    printf("[*] AUTH: %s changed outside the daemon: sessions and WebSockets are checked again\n",
           users_changed ? "the account file" : "the token file");
    auth_changed();
}

/* After the daemon wrote one of the files itself: what is there now is what it wrote */
static void watch_note_own_write(int file) {
    pthread_mutex_lock(&s_watch_mutex); /* the stat() too: see http_auth_watch_files() */
    file_sig_read(s_watch_paths[file], &s_watch_sig[file]);
    pthread_mutex_unlock(&s_watch_mutex);
}

/* Random hex from /dev/urandom. Returns 0, or -1 when no random bytes can be read: a token
 * from a predictable generator would be worse than no token. */
int generate_random_hex(char *out, size_t num_bytes) {
    uint8_t rnd[32];
    if (num_bytes > sizeof(rnd)) num_bytes = sizeof(rnd);
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < num_bytes) {
        ssize_t n = read(fd, rnd + got, num_bytes - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got < num_bytes) return -1;
    for (size_t i = 0; i < num_bytes; i++) {
        snprintf(out + (i * 2), 3, "%02x", rnd[i]);
    }
    return 0;
}

/* Comparison that does not stop at the first different byte */
int http_auth_secret_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    size_t la = strlen(a), lb = strlen(b);
    unsigned char diff = (unsigned char)(la != lb);
    size_t n = la < lb ? la : lb;
    for (size_t i = 0; i < n; i++) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

/* ---- Failed-login limiter, shared by every password check (token login and Basic) ---- */
struct auth_rate_limit_entry {
    char ip[48];
    int fail_count;
    time_t lock_until;
    time_t last_attempt;
};
#define MAX_RATE_LIMIT_ENTRIES 32
static struct auth_rate_limit_entry g_rate_limits[MAX_RATE_LIMIT_ENTRIES];
static pthread_mutex_t g_rate_limit_mutex = PTHREAD_MUTEX_INITIALIZER;

int http_auth_lock_remaining(const char *client_ip) {
    if (!client_ip || !client_ip[0]) return 0;
    time_t now = time(NULL);
    int remaining = 0;
    pthread_mutex_lock(&g_rate_limit_mutex);
    for (int i = 0; i < MAX_RATE_LIMIT_ENTRIES; i++) {
        if (g_rate_limits[i].ip[0] && strcmp(g_rate_limits[i].ip, client_ip) == 0) {
            if (now < g_rate_limits[i].lock_until) remaining = (int)(g_rate_limits[i].lock_until - now);
            break;
        }
    }
    pthread_mutex_unlock(&g_rate_limit_mutex);
    return remaining;
}

void http_auth_note_failure(const char *client_ip) {
    if (!client_ip || !client_ip[0]) return;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_rate_limit_mutex);
    int target_idx = -1;
    int free_idx = -1;
    time_t oldest_time = now;
    int oldest_idx = 0;
    for (int i = 0; i < MAX_RATE_LIMIT_ENTRIES; i++) {
        if (g_rate_limits[i].ip[0] && strcmp(g_rate_limits[i].ip, client_ip) == 0) {
            target_idx = i;
            break;
        }
        if (!g_rate_limits[i].ip[0] && free_idx < 0) free_idx = i;
        if (g_rate_limits[i].last_attempt < oldest_time) {
            oldest_time = g_rate_limits[i].last_attempt;
            oldest_idx = i;
        }
    }
    if (target_idx < 0) {
        /* a new address starts clean, also in a reused slot */
        target_idx = free_idx >= 0 ? free_idx : oldest_idx;
        memset(&g_rate_limits[target_idx], 0, sizeof(g_rate_limits[target_idx]));
        strncpy(g_rate_limits[target_idx].ip, client_ip, sizeof(g_rate_limits[target_idx].ip) - 1);
    }
    g_rate_limits[target_idx].fail_count++;
    g_rate_limits[target_idx].last_attempt = now;
    if (g_rate_limits[target_idx].fail_count >= 3) {
        /* 3 failures = 2 s, 4 = 4 s, 5 = 8 s ... at most 30 s */
        int shift = g_rate_limits[target_idx].fail_count - 2;
        int delay_sec = (shift <= 4) ? (1 << shift) : 30;
        g_rate_limits[target_idx].lock_until = now + delay_sec;
    }
    pthread_mutex_unlock(&g_rate_limit_mutex);
}

void http_auth_note_success(const char *client_ip) {
    if (!client_ip || !client_ip[0]) return;
    pthread_mutex_lock(&g_rate_limit_mutex);
    for (int i = 0; i < MAX_RATE_LIMIT_ENTRIES; i++) {
        if (g_rate_limits[i].ip[0] && strcmp(g_rate_limits[i].ip, client_ip) == 0) {
            g_rate_limits[i].fail_count = 0;
            g_rate_limits[i].lock_until = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_rate_limit_mutex);
}

/* Password check for one account (stored HA1, or a legacy plain password) */
int http_auth_password_matches(const struct user_account *u, const char *password) {
    if (!u || !password) return 0;
    if (u->ha1[0]) {
        char ha1_calc[65];
        compute_ha1(u->username, HARMONY_AUTH_REALM, password, ha1_calc);
        return http_auth_secret_equal(u->ha1, ha1_calc);
    }
    if (u->password[0]) return http_auth_secret_equal(u->password, password);
    return 0;
}

void compute_ha1(const char *username, const char *realm, const char *password, char ha1_out[65]) {
    /* Max input length: 63 (username) + 1 + 11 (HARMONY_AUTH_REALM) + 1 + 128 (password) + 1 = 205 <= 256 */
    char buf[256];
    snprintf(buf, sizeof(buf), "%s:%s:%s", username, realm ? realm : HARMONY_AUTH_REALM, password ? password : "");
    sha256_hex((const uint8_t *)buf, strlen(buf), ha1_out);
}

int http_auth_valid_username(const char *s) {
    if (!s || !s[0]) return 0;
    size_t len = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        int ok = (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') ||
                 c == '_' || c == '.' || c == '@' || c == '+' || c == '-';
        if (!ok) return 0;
        len++;
        if (len >= MAX_USERNAME_LEN) return 0;
    }
    return 1;
}

/* Lifetime of a session; the test build takes a short one from HARMONY_TEST_SESSION_TTL_S */
static time_t session_ttl(void) {
#ifdef TEST_HARNESS
    const char *e = getenv("HARMONY_TEST_SESSION_TTL_S");
    if (e && atoi(e) > 0) return (time_t)atoi(e);
#endif
    return AUTH_SESSION_TTL;
}

static int create_session(const char *username, enum http_role role, const char *client_ip,
                          const char *oidc_fp, char *out_token, size_t out_len) {
    /* what the session is granted for, read before the lock (the account file) */
    struct user_account users[MAX_HTTP_USERS];
    int auth_enabled = 0;
    int count = load_user_accounts(users, MAX_HTTP_USERS, &auth_enabled);
    const struct user_account *acc = find_account(users, count, username ? username : "admin");
    pthread_mutex_lock(&s_session_mutex);
    time_t now = time(NULL);

    int slot = -1;
    time_t oldest_time = now;
    int oldest_idx = 0;

    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        if (!s_sessions[i].active || s_sessions[i].expires_at < now) {
            slot = i;
            break;
        }
        if (s_sessions[i].last_seen < oldest_time) {
            oldest_time = s_sessions[i].last_seen;
            oldest_idx = i;
        }
    }
    if (slot < 0) slot = oldest_idx;

    char hex[65] = {0};
    if (generate_random_hex(hex, 32) != 0) {
        pthread_mutex_unlock(&s_session_mutex);
        return 0;
    }
    /* a session in the slot ends here: the oldest one when all slots are in use, or one that ran
     * out but is still marked active (its WebSocket must not wait for the next sweep) */
    if (s_sessions[slot].active) auth_changed();

    snprintf(s_sessions[slot].token, sizeof(s_sessions[slot].token), "hht_%s", hex);
    strncpy(s_sessions[slot].username, username ? username : "admin", sizeof(s_sessions[slot].username) - 1);
    s_sessions[slot].role = role;
    s_sessions[slot].created_at = now;
    s_sessions[slot].expires_at = now + session_ttl();
    s_sessions[slot].last_seen = now;
    if (client_ip) strncpy(s_sessions[slot].client_ip, client_ip, sizeof(s_sessions[slot].client_ip) - 1);
    snprintf(s_sessions[slot].ha1, sizeof(s_sessions[slot].ha1), "%s", (acc && !oidc_fp) ? acc->ha1 : "");
    s_sessions[slot].made_auth_off = !auth_enabled;
    s_sessions[slot].oidc = oidc_fp != NULL;
    snprintf(s_sessions[slot].oidc_fp, sizeof(s_sessions[slot].oidc_fp), "%s", oidc_fp ? oidc_fp : "");
    s_sessions[slot].active = 1;

    if (out_token && out_len > 0) {
        strncpy(out_token, s_sessions[slot].token, out_len - 1);
        out_token[out_len - 1] = '\0';
    }

    pthread_mutex_unlock(&s_session_mutex);
    return 1;
}

int create_auth_session(const char *username, enum http_role role, const char *client_ip, char *out_token, size_t out_len) {
    return create_session(username, role, client_ip, NULL, out_token, out_len);
}

int create_oidc_auth_session(const char *username, enum http_role role, const char *oidc_fp,
                             const char *client_ip, char *out_token, size_t out_len) {
    if (!oidc_fp) return 0;
    return create_session(username, role, client_ip, oidc_fp, out_token, out_len);
}

static const struct user_account *find_account(const struct user_account *users, int count, const char *name) {
    for (int i = 0; i < count; i++) {
        if (strcmp(users[i].username, name) == 0) return &users[i];
    }
    return NULL;
}

/* A session counts only while its account exists, with the account's current role: deleting
 * or demoting an account takes effect at once. touch 0: a check of an open WebSocket, which
 * does not count as use of the session. */
static enum http_role validate_auth_session(const char *token, const struct user_account *users, int count,
                                            char *out_user, size_t out_user_len, int touch) {
    if (!token || !*token) return ROLE_NONE;
    pthread_mutex_lock(&s_session_mutex);
    time_t now = time(NULL);

    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        if (s_sessions[i].active && http_auth_secret_equal(s_sessions[i].token, token)) {
            if (s_sessions[i].oidc) {
                /* no account to compare with: the session holds while it has not run out and the
                 * OpenID Connect configuration it was made with is still the one in use */
                if (s_sessions[i].expires_at < now || s_sessions[i].made_auth_off || !s_oidc_check ||
                    !s_oidc_check(s_sessions[i].oidc_fp)) {
                    s_sessions[i].active = 0;
                    http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
                    auth_changed();
                    pthread_mutex_unlock(&s_session_mutex);
                    return ROLE_NONE;
                }
                if (touch) s_sessions[i].last_seen = now;
                enum http_role role = s_sessions[i].role;
                if (out_user && out_user_len > 0) {
                    strncpy(out_user, s_sessions[i].username, out_user_len - 1);
                    out_user[out_user_len - 1] = '\0';
                }
                pthread_mutex_unlock(&s_session_mutex);
                return role;
            }
            const struct user_account *acc = find_account(users, count, s_sessions[i].username);
            /* Only reached while authentication is on. A session ends when it ran out, its account
             * is gone, it was made while authentication was off, or the account's password or role
             * is no longer what it was at the login: the API routes drop those sessions themselves,
             * this also covers users.json changed outside the daemon (hub_user.sh, a hand edit). */
            if (s_sessions[i].expires_at < now || !acc || s_sessions[i].made_auth_off ||
                strcmp(s_sessions[i].ha1, acc->ha1) != 0 || s_sessions[i].role != acc->role) {
                s_sessions[i].active = 0;
                http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
                auth_changed();
                pthread_mutex_unlock(&s_session_mutex);
                return ROLE_NONE;
            }
            if (touch) s_sessions[i].last_seen = now;
            enum http_role role = acc->role;
            if (out_user && out_user_len > 0) {
                strncpy(out_user, s_sessions[i].username, out_user_len - 1);
                out_user[out_user_len - 1] = '\0';
            }
            pthread_mutex_unlock(&s_session_mutex);
            return role;
        }
    }

    pthread_mutex_unlock(&s_session_mutex);
    return ROLE_NONE;
}

/* End every session of username (account deleted, renamed, demoted or new password). */
void http_auth_drop_user_sessions(const char *username) {
    if (!username || !*username) return;
    pthread_mutex_lock(&s_session_mutex);
    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        if (s_sessions[i].active && strcmp(s_sessions[i].username, username) == 0) {
            s_sessions[i].active = 0;
            http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
        }
    }
    auth_changed();
    pthread_mutex_unlock(&s_session_mutex);
}

/* End every session (authentication turned on or off). */
void http_auth_drop_all_sessions(void) {
    pthread_mutex_lock(&s_session_mutex);
    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        s_sessions[i].active = 0;
        http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
    }
    auth_changed();
    pthread_mutex_unlock(&s_session_mutex);
}

void http_auth_session_use(const char *cred) {
    if (!cred || cred[0] != 'S') return; /* not a session: nothing to note */
    const char *token = cred + 1;
    pthread_mutex_lock(&s_session_mutex);
    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        if (s_sessions[i].active && strcmp(s_sessions[i].token, token) == 0) {
            time_t now = time(NULL);
            if (s_sessions[i].expires_at < now) {
                /* ran out (the same test as a REST request): it ends here, not at the next sweep,
                 * and the generation moves, so the check that follows closes the socket */
                s_sessions[i].active = 0;
                http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
                auth_changed();
                break;
            }
            s_sessions[i].last_seen = now; /* RAM only: no file is written */
            break;
        }
    }
    pthread_mutex_unlock(&s_session_mutex);
}

int destroy_auth_session(const char *token) {
    if (!token || !*token) return 0;
    pthread_mutex_lock(&s_session_mutex);
    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) {
        if (s_sessions[i].active && strcmp(s_sessions[i].token, token) == 0) {
            s_sessions[i].active = 0;
            http_auth_wipe(s_sessions[i].token, sizeof(s_sessions[i].token));
            auth_changed();
            pthread_mutex_unlock(&s_session_mutex);
            return 1;
        }
    }
    pthread_mutex_unlock(&s_session_mutex);
    return 0;
}

/* The token file, parsed (NULL when it cannot be read) */
static cJSON *load_tokens_root(void) {
    size_t flen = 0;
    char *json_txt = read_file_text_alloc(HARMONY_TOKENS_JSON, HTTP_TOKENS_FILE_MAX, &flen);
    if (!json_txt) return NULL;
    cJSON *root = cJSON_Parse(json_txt);
    free(json_txt);
    return root;
}

/* Role of the access token whose SHA-256 is hash in the parsed token file root (ROLE_NONE when
 * it is not there) */
static enum http_role pat_hash_role(const cJSON *root, const char *hash, const struct user_account *users, int count,
                                    char *out_user, size_t out_user_len) {
    cJSON *arr = root ? cJSON_GetObjectItemCaseSensitive(root, "tokens") : NULL;
    if (!arr || !cJSON_IsArray(arr)) return ROLE_NONE;

    enum http_role matched_role = ROLE_NONE;
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, arr) {
        cJSON *jh = cJSON_GetObjectItemCaseSensitive(it, "token_hash");
        if (jh && cJSON_IsString(jh) && http_auth_secret_equal(jh->valuestring, hash)) {
            cJSON *jr = cJSON_GetObjectItemCaseSensitive(it, "role");
            cJSON *jn = cJSON_GetObjectItemCaseSensitive(it, "name");
            cJSON *jo = cJSON_GetObjectItemCaseSensitive(it, "owner");
            const char *rstr = (jr && cJSON_IsString(jr)) ? jr->valuestring : "admin";
            matched_role = (strcasecmp(rstr, "user") == 0) ? ROLE_USER : ROLE_ADMIN;
            /* A token created by an account lives and dies with it, and never has more rights
             * than the account has now. Tokens from before owners were recorded keep their role. */
            if (jo && cJSON_IsString(jo) && jo->valuestring[0]) {
                const struct user_account *acc = find_account(users, count, jo->valuestring);
                if (!acc) {
                    matched_role = ROLE_NONE;
                    break;
                }
                if (acc->role < matched_role) matched_role = acc->role;
            }
            if (out_user && out_user_len > 0) {
                if (jn && cJSON_IsString(jn)) {
                    snprintf(out_user, out_user_len, "pat:%s", jn->valuestring);
                } else {
                    strncpy(out_user, "pat", out_user_len - 1);
                }
            }
            break;
        }
    }
    return matched_role;
}

/* Role of the access token whose SHA-256 is hash (ROLE_NONE when it is not in the file) */
static enum http_role validate_pat_hash(const char *hash, const struct user_account *users, int count,
                                       char *out_user, size_t out_user_len) {
    cJSON *root = load_tokens_root();
    enum http_role role = pat_hash_role(root, hash, users, count, out_user, out_user_len);
    cJSON_Delete(root);
    return role;
}

static enum http_role validate_pat_token(const char *token, const struct user_account *users, int count,
                                        char *out_user, size_t out_user_len, char *out_cred, size_t out_cred_len) {
    if (!token || !*token) return ROLE_NONE;
    char hash[65];
    sha256_hex((const uint8_t *)token, strlen(token), hash);
    enum http_role role = validate_pat_hash(hash, users, count, out_user, out_user_len);
    if (role != ROLE_NONE && out_cred && out_cred_len > 0) snprintf(out_cred, out_cred_len, "P%s", hash);
    return role;
}

/* The switch in users.json: on when the file does not say */
static int accounts_json_enabled(const cJSON *root) {
    const cJSON *j_en = cJSON_GetObjectItemCaseSensitive(root, "auth_enabled");
    return j_en ? (cJSON_IsTrue(j_en) || (cJSON_IsNumber(j_en) && j_en->valueint != 0)) : 1;
}

/* One entry of users.json; 0 when it is no account. *has_password: it holds a plain password */
static int account_from_json(const cJSON *it, struct user_account *acc, int *has_password) {
    const cJSON *ju = cJSON_GetObjectItemCaseSensitive(it, "username");
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(it, "password");
    const cJSON *jha = cJSON_GetObjectItemCaseSensitive(it, "ha1");
    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(it, "role");
    if (!cJSON_IsString(ju)) return 0;
    if (strlen(ju->valuestring) >= MAX_USERNAME_LEN) {
        printf("[-] AUTH: skipping account with a name of %u bytes or more\n", (unsigned)MAX_USERNAME_LEN);
        return 0;
    }
    memset(acc, 0, sizeof(*acc));
    strncpy(acc->username, ju->valuestring, sizeof(acc->username) - 1);
    if (cJSON_IsString(jha) && (strlen(jha->valuestring) == 64 || strlen(jha->valuestring) == 32)) {
        strncpy(acc->ha1, jha->valuestring, sizeof(acc->ha1) - 1);
    } else if (cJSON_IsString(jp) && jp->valuestring[0]) {
        compute_ha1(acc->username, HARMONY_AUTH_REALM, jp->valuestring, acc->ha1);
    }
    acc->role = (cJSON_IsString(jr) && strcasecmp(jr->valuestring, "user") == 0) ? ROLE_USER : ROLE_ADMIN;
    *has_password = cJSON_IsString(jp);
    return 1;
}

int http_auth_accounts_lock_out(const cJSON *root) {
    if (!accounts_json_enabled(root)) return 0;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "users");
    if (!cJSON_IsArray(arr)) return 1;
    int count = 0;
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, arr) {
        struct user_account acc;
        int has_password;
        if (count >= MAX_HTTP_USERS) break;
        if (!account_from_json(it, &acc, &has_password)) continue;
        if (acc.role == ROLE_ADMIN && acc.username[0] && acc.ha1[0]) return 0;
        count++;
    }
    return 1;
}

int load_user_accounts(struct user_account *users, int max_users, int *auth_enabled) {
    if (auth_enabled) *auth_enabled = 0;
    int count = 0;

    const char *path = HARMONY_USERS_JSON;
    size_t flen = 0;
    /* users.json present but unreadable or broken (cut by a power loss, full partition) must not
     * read as "authentication off": fail closed unless the legacy file still has accounts. */
    int users_file_broken = (access(path, F_OK) == 0);
    char *json_txt = read_file_text_alloc(path, 65536, &flen);
    if (json_txt) {
        cJSON *root = cJSON_Parse(json_txt);
        free(json_txt);
        if (root) {
            users_file_broken = 0;
            int is_en = accounts_json_enabled(root);
            int needs_resave = 0;
            cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "users");
            if (arr && cJSON_IsArray(arr)) {
                const cJSON *it = NULL;
                cJSON_ArrayForEach(it, arr) {
                    if (users && count >= max_users) break;
                    struct user_account acc;
                    int has_password = 0;
                    if (!account_from_json(it, &acc, &has_password)) continue;
                    if (has_password) needs_resave = 1;
                    if (users) users[count] = acc;
                    count++;
                }
            }
            /* Enabled with no account left also fails closed (only loopback and SSH get in) */
            if (auth_enabled) *auth_enabled = is_en;
            cJSON_Delete(root);
            if (needs_resave && users && count > 0) {
                save_user_accounts(users, count, (auth_enabled ? *auth_enabled : 1));
            }
            return count;
        }
    }

    const char *conf_path = HARMONY_AUTH_CONF;
    FILE *f = fopen(conf_path, "r");
    if (!f) {
        if (users_file_broken) {
            if (auth_enabled) *auth_enabled = 1;
            if (!s_accounts_unreadable_logged) {
                printf("[-] AUTH: %s cannot be read: refusing every non-loopback request\n", path);
                s_accounts_unreadable_logged = 1;
            }
        }
        return 0;
    }

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (users && count >= max_users) break;
        char *nl = strchr(line, '\n'); if (nl) *nl = '\0';
        nl = strchr(line, '\r'); if (nl) *nl = '\0';
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;

        char *c1 = strchr(p, ':');
        if (!c1) continue;
        *c1 = '\0';
        char *user = p;
        char *pass = c1 + 1;
        char *role_str = NULL;
        char *c2 = strchr(pass, ':');
        if (c2) {
            *c2 = '\0';
            role_str = c2 + 1;
        }

        if (strlen(user) >= MAX_USERNAME_LEN) {
            printf("[-] AUTH: skipping account with a name of %u bytes or more in %s\n", (unsigned)MAX_USERNAME_LEN, conf_path);
            continue;
        }
        if (users && count < max_users) {
            memset(&users[count], 0, sizeof(users[count]));
            strncpy(users[count].username, user, sizeof(users[count].username) - 1);
            size_t pass_len = strlen(pass);
            int is_hex_hash = (pass_len == 64 || pass_len == 32);
            if (is_hex_hash) {
                for (size_t k = 0; k < pass_len; k++) {
                    if (!isxdigit((unsigned char)pass[k])) { is_hex_hash = 0; break; }
                }
            }
            if (is_hex_hash) {
                strncpy(users[count].ha1, pass, sizeof(users[count].ha1) - 1);
            } else {
                compute_ha1(user, HARMONY_AUTH_REALM, pass, users[count].ha1);
            }
            if (role_str && strcasecmp(role_str, "user") == 0) {
                users[count].role = ROLE_USER;
            } else {
                users[count].role = ROLE_ADMIN;
            }
        }
        count++;
    }
    fclose(f);

    if (auth_enabled) *auth_enabled = (count > 0) || users_file_broken;
    if (users_file_broken && count == 0 && !s_accounts_unreadable_logged) {
        printf("[-] AUTH: %s cannot be read: refusing every non-loopback request\n", path);
        s_accounts_unreadable_logged = 1;
    }
    return count;
}

int save_user_accounts(const struct user_account *users, int count, int auth_enabled) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return 0;
    cJSON_AddBoolToObject(root, "auth_enabled", auth_enabled ? 1 : 0);
    cJSON_AddStringToObject(root, "realm", HARMONY_AUTH_REALM);
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *u = cJSON_CreateObject();
        cJSON_AddStringToObject(u, "username", users[i].username);
        /* Plaintext password is NEVER saved to JSON; only HA1 */
        if (users[i].ha1[0]) {
            cJSON_AddStringToObject(u, "ha1", users[i].ha1);
        } else if (users[i].password[0]) {
            char ha1_calc[65];
            compute_ha1(users[i].username, HARMONY_AUTH_REALM, users[i].password, ha1_calc);
            cJSON_AddStringToObject(u, "ha1", ha1_calc);
        }
        cJSON_AddStringToObject(u, "role", users[i].role == ROLE_USER ? "user" : "admin");
        cJSON_AddItemToArray(arr, u);
    }
    cJSON_AddItemToObject(root, "users", arr);

    char *json_out = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_out) return 0;
    mkdir("/data/harmony", 0755);
    mkdir("/data/harmony/config", 0755);
    int rc = write_file_atomic_sized(HARMONY_USERS_JSON, json_out, strlen(json_out));
    free(json_out);
    /* accounts, roles, passwords or the on/off switch may have changed. Not on a failed write:
     * load_user_accounts() resaves an old file, and a resave failing on every check would move
     * the generation, and so the next check, for ever. */
    if (rc == 0) {
        watch_note_own_write(WATCH_USERS);
        auth_switch_seen(auth_enabled ? 1 : 0);
        auth_changed();
    }
    if (rc != 0) {
        fprintf(stderr, "[-] AUTH: could not save %s (flash full?)\n", HARMONY_USERS_JSON);
        return 0;
    }

    if (!auth_enabled || count == 0) {
        rc = write_file_atomic_sized(HARMONY_AUTH_CONF, "# auth disabled\n", 16);
    } else {
        char conf_buf[4096] = {0};
        int offset = 0;
        for (int i = 0; i < count; i++) {
            const char *cred = users[i].ha1[0] ? users[i].ha1 : "";
            char ha1_buf[65];
            if (!cred[0] && users[i].password[0]) {
                compute_ha1(users[i].username, HARMONY_AUTH_REALM, users[i].password, ha1_buf);
                cred = ha1_buf;
            }
            int written = snprintf(conf_buf + offset, sizeof(conf_buf) - offset,
                "%s:%s:%s\n", users[i].username, cred,
                users[i].role == ROLE_USER ? "user" : "admin");
            if (written > 0 && offset + written < (int)sizeof(conf_buf)) {
                offset += written;
            }
        }
        rc = write_file_atomic_sized(HARMONY_AUTH_CONF, conf_buf, (size_t)offset);
    }
    watch_note_own_write(WATCH_CONF); /* the daemon's own write, whatever came of it */
    if (rc != 0) {
        fprintf(stderr, "[-] AUTH: could not save %s (flash full?)\n", HARMONY_AUTH_CONF);
        return 0;
    }
    return 1;
}

/* While authentication is off: the credential of a request that carries an access token or a
 * Basic password valid for an account (no limiter: nothing is refused here). Returns 1 with
 * out_cred set ("P..." or "B..."), 0 otherwise. */
static int credential_while_off(const char *req, const struct user_account *users, int count,
                                char *out_cred, size_t out_cred_len) {
    const char *hdr = req ? strcasestr(req, "Authorization:") : NULL;
    if (!hdr || count <= 0) return 0;
    hdr += 14;
    while (*hdr == ' ' || *hdr == '\t') hdr++;
    if (strncasecmp(hdr, "Bearer ", 7) == 0) {
        hdr += 7;
        while (*hdr == ' ' || *hdr == '\t') hdr++;
        char token[128] = {0};
        int ti = 0;
        while (*hdr && *hdr != '\r' && *hdr != '\n' && *hdr != ' ' && ti < (int)sizeof(token) - 1) token[ti++] = *hdr++;
        token[ti] = '\0';
        int ok = strncmp(token, "pat_", 4) == 0 &&
                 validate_pat_token(token, users, count, NULL, 0, out_cred, out_cred_len) != ROLE_NONE;
        http_auth_wipe(token, sizeof(token));
        return ok;
    }
    if (strncasecmp(hdr, "Basic ", 6) == 0) {
        hdr += 6;
        while (*hdr == ' ' || *hdr == '\t') hdr++;
        char b64[4 * ((MAX_USERNAME_LEN - 1 + 1 + MAX_PASSWORD_BYTES + 2) / 3) + 1] = {0};
        int bi = 0;
        while (*hdr && *hdr != '\r' && *hdr != '\n' && *hdr != ' ' && bi < (int)sizeof(b64) - 1) b64[bi++] = *hdr++;
        b64[bi] = '\0';
        size_t dlen = 0;
        unsigned char *decoded = b64_decode(b64, &dlen);
        http_auth_wipe(b64, sizeof(b64));
        if (!decoded) return 0;
        decoded[dlen] = '\0';
        int ok = 0;
        char *c = strchr((char *)decoded, ':');
        if (c) {
            *c = '\0';
            const struct user_account *acc = find_account(users, count, (const char *)decoded);
            if (acc && http_auth_password_matches(acc, c + 1)) {
                snprintf(out_cred, out_cred_len, "B%s:%s", acc->ha1, acc->username);
                ok = 1;
            }
        }
        http_auth_wipe(decoded, dlen);
        free(decoded);
        return ok;
    }
    return 0;
}

/* The request check; out_cred (when not NULL) gets what the role was given for, in the form
 * http_auth_credential_role() checks again: "L" loopback, "A" authentication off, "S<session
 * token>", "P<SHA-256 of the access token>", "B<ha1>:<account>" for a Basic password. */
static enum http_role check_request(const char *req, const char *client_ip, char *out_user, size_t out_user_len,
                                    char *out_cred, size_t out_cred_len) {
    if (out_user && out_user_len > 0) out_user[0] = '\0';
    if (out_cred && out_cred_len > 0) out_cred[0] = '\0';

    /* Local loopback IPC (hub_rf, hub_btstack) is always trusted as admin */
    if (client_ip && (strcmp(client_ip, "127.0.0.1") == 0 || strcmp(client_ip, "::1") == 0)) {
        if (out_user && out_user_len > 0) strncpy(out_user, "admin", out_user_len - 1);
        if (out_cred && out_cred_len > 0) snprintf(out_cred, out_cred_len, "L");
        return ROLE_ADMIN;
    }

    http_auth_watch_files(); /* account or token files changed outside the daemon */
    struct user_account users[MAX_HTTP_USERS];
    int auth_enabled = 0;
    int count = load_user_accounts(users, MAX_HTTP_USERS, &auth_enabled);

    if (!auth_enabled) {
        if (out_user && out_user_len > 0) strncpy(out_user, "admin", out_user_len - 1);
        if (out_cred && out_cred_len > 0) {
            /* A WebSocket upgrade that carries an access token or a Basic password that is valid
             * keeps that credential, so the socket follows it once authentication is on again
             * (the token's own role then). A session (made while authentication is off needs no
             * password) and no credential stay "A", which ends at the switch. */
            if (!credential_while_off(req, users, count, out_cred, out_cred_len))
                snprintf(out_cred, out_cred_len, "A");
        }
        return ROLE_ADMIN;
    }
    if (count == 0) return ROLE_NONE; /* enabled but no readable account: fail closed */

    const char *hdr = strcasestr(req, "Authorization:");
    if (!hdr) return ROLE_NONE;
    hdr += 14;
    while (*hdr == ' ' || *hdr == '\t') hdr++;

    /* 1. Bearer: session token or personal access token (random 128-bit values, not limited) */
    if (strncasecmp(hdr, "Bearer ", 7) == 0) {
        hdr += 7;
        while (*hdr == ' ' || *hdr == '\t') hdr++;
        char token[128] = {0};
        int ti = 0;
        while (*hdr && *hdr != '\r' && *hdr != '\n' && *hdr != ' ' && ti < (int)sizeof(token) - 1) {
            token[ti++] = *hdr++;
        }
        token[ti] = '\0';

        enum http_role brole;
        if (strncmp(token, "pat_", 4) == 0) {
            brole = validate_pat_token(token, users, count, out_user, out_user_len, out_cred, out_cred_len);
        } else {
            brole = validate_auth_session(token, users, count, out_user, out_user_len, 1);
            if (brole != ROLE_NONE && out_cred && out_cred_len > 0) snprintf(out_cred, out_cred_len, "S%s", token);
        }
        http_auth_wipe(token, sizeof(token));
        return brole;
    }

    /* 2. Basic: a password check like the login route, under the same failed-login limiter */
    if (strncasecmp(hdr, "Basic ", 6) == 0) {
        if (http_auth_lock_remaining(client_ip) > 0) return ROLE_NONE;
        hdr += 6;
        while (*hdr == ' ' || *hdr == '\t') hdr++;

        char b64[4 * ((MAX_USERNAME_LEN - 1 + 1 + MAX_PASSWORD_BYTES + 2) / 3) + 1] = {0};
        int bi = 0;
        while (*hdr && *hdr != '\r' && *hdr != '\n' && *hdr != ' ' && bi < (int)sizeof(b64) - 1) {
            b64[bi++] = *hdr++;
        }
        b64[bi] = '\0';

        size_t dlen = 0;
        unsigned char *decoded = b64_decode(b64, &dlen);
        http_auth_wipe(b64, sizeof(b64));
        if (!decoded) {
            http_auth_note_failure(client_ip);
            return ROLE_NONE;
        }
        decoded[dlen] = '\0';

        enum http_role matched_role = ROLE_NONE;
        char *c = strchr((char *)decoded, ':');
        if (c) {
            *c = '\0';
            const struct user_account *acc = find_account(users, count, (const char *)decoded);
            if (acc && http_auth_password_matches(acc, c + 1)) {
                matched_role = acc->role;
                if (out_user && out_user_len > 0) strncpy(out_user, acc->username, out_user_len - 1);
                /* the stored digest, not the password: a new password ends the credential */
                if (out_cred && out_cred_len > 0) snprintf(out_cred, out_cred_len, "B%s:%s", acc->ha1, acc->username);
            }
        }
        http_auth_wipe(decoded, dlen);
        free(decoded);
        if (matched_role == ROLE_NONE) http_auth_note_failure(client_ip);
        else http_auth_note_success(client_ip);
        return matched_role;
    }

    return ROLE_NONE;
}

enum http_role http_auth_check_request(const char *req, const char *client_ip,
                                       const char *method, char *out_user, size_t out_user_len) {
    (void)method;
    return check_request(req, client_ip, out_user, out_user_len, NULL, 0);
}

int http_auth_request_is_account(const char *req, const char *client_ip) {
    char user[MAX_USERNAME_LEN] = {0};
    char cred[HTTP_AUTH_CRED_MAX] = {0};
    if (!req) return 0;
    /* no role or a user's (sign-in turned on since the request's role was given: while it is off
     * every request is an admin's), "A" (sign-in off) and "P" (an access token) are no admin account */
    if (check_request(req, client_ip, user, sizeof(user), cred, sizeof(cred)) != ROLE_ADMIN) return 0;
    return cred[0] == 'S' || cred[0] == 'B' || cred[0] == 'L';
}

/* Role of one kept credential against accounts and tokens loaded once for the whole pass
 * (tokens: NULL when the file cannot be read, or not loaded because no credential needs it) */
static enum http_role credential_role_in(const char *cred, const struct user_account *users, int count,
                                         int auth_enabled, const cJSON *tokens) {
    if (!cred || !cred[0]) return ROLE_NONE;
    if (cred[0] == 'L') return ROLE_ADMIN; /* loopback stays trusted */
    if (!auth_enabled) return ROLE_ADMIN;  /* as every request while authentication is off */
    if (count == 0) return ROLE_NONE;      /* enabled but no readable account: fail closed */

    switch (cred[0]) {
    case 'S':
        return validate_auth_session(cred + 1, users, count, NULL, 0, 0);
    case 'P':
        return pat_hash_role(tokens, cred + 1, users, count, NULL, 0);
    case 'B': {
        const char *colon = strchr(cred + 1, ':');
        if (!colon) return ROLE_NONE;
        char ha1[65] = {0};
        size_t hl = (size_t)(colon - (cred + 1));
        if (hl >= sizeof(ha1)) return ROLE_NONE;
        memcpy(ha1, cred + 1, hl);
        const struct user_account *acc = find_account(users, count, colon + 1);
        if (!acc || !http_auth_secret_equal(acc->ha1, ha1)) return ROLE_NONE;
        return acc->role;
    }
    default: /* 'A': opened while authentication was off, without a credential */
        return ROLE_NONE;
    }
}

void http_auth_credential_roles(const char *const *creds, int n, int *roles) {
    if (!creds || !roles || n <= 0) return;
    int need_accounts = 0, need_tokens = 0;
    for (int k = 0; k < n; k++) {
        if (creds[k] && creds[k][0] && creds[k][0] != 'L') need_accounts = 1;
        if (creds[k] && creds[k][0] == 'P') need_tokens = 1;
    }
    struct user_account users[MAX_HTTP_USERS];
    int auth_enabled = 0, count = 0;
    /* one read of each file for the whole pass: every client is checked against the same view */
    if (need_accounts) count = load_user_accounts(users, MAX_HTTP_USERS, &auth_enabled);
    cJSON *tokens = (need_accounts && auth_enabled && count > 0 && need_tokens) ? load_tokens_root() : NULL;
    for (int k = 0; k < n; k++) roles[k] = (int)credential_role_in(creds[k], users, count, auth_enabled, tokens);
    cJSON_Delete(tokens);
}

enum http_role http_auth_credential_role(const char *cred) {
    int role = ROLE_NONE;
    http_auth_credential_roles(&cred, 1, &role);
    return (enum http_role)role;
}

int http_auth_is_enabled(void) {
    struct user_account users[MAX_HTTP_USERS];
    int auth_enabled = 0;
    load_user_accounts(users, MAX_HTTP_USERS, &auth_enabled);
    return auth_enabled;
}

enum http_role http_auth_check_ws_upgrade(const char *req, const char *client_ip,
                                          char *out_user, size_t out_user_len,
                                          char *out_cred, size_t out_cred_len) {
    if (out_cred && out_cred_len > 0) out_cred[0] = '\0';
    if (!req) return ROLE_NONE;
    if (strcasestr(req, "Authorization:")) {
        return check_request(req, client_ip, out_user, out_user_len, out_cred, out_cred_len);
    }
    /* token in the query string of the request line only (never read it from a body) */
    const char *line_end = strpbrk(req, "\r\n");
    size_t line_len = line_end ? (size_t)(line_end - req) : strlen(req);
    const char *q = NULL;
    for (const char *p = req; p + 6 <= req + line_len; p++) {
        if ((p == req || *(p - 1) == '?' || *(p - 1) == '&') && strncmp(p, "token=", 6) == 0) {
            q = p + 6;
            break;
        }
    }
    char token[128] = {0};
    if (q) {
        size_t ti = 0;
        while (q < req + line_len && *q != '&' && *q != ' ' && ti < sizeof(token) - 1) token[ti++] = *q++;
        token[ti] = '\0';
    }
    /* Reuse the header path: a synthetic request with the token as a Bearer header keeps the
     * loopback, auth-disabled, PAT and session rules in one place */
    char synth[256];
    snprintf(synth, sizeof(synth), "GET /ws HTTP/1.1\r\nAuthorization: Bearer %s\r\n\r\n", token);
    enum http_role role = check_request(token[0] ? synth : "GET /ws HTTP/1.1\r\n\r\n", client_ip, out_user,
                                        out_user_len, out_cred, out_cred_len);
    http_auth_wipe(token, sizeof(token));
    http_auth_wipe(synth, sizeof(synth));
    return role;
}

int http_auth_is_user_role_permitted(const char *method, const char *clean_path) {
    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) {
        if (strcmp(clean_path, "/api/status") == 0 ||
            strcmp(clean_path, "/api/auth/me") == 0 ||
            strcmp(clean_path, "/api/auth/tokens") == 0 || /* own tokens only (the handler filters) */
            strcmp(clean_path, "/api/activities") == 0 ||
            strcmp(clean_path, "/api/activity") == 0 ||
            strcmp(clean_path, "/api/current_activity") == 0 ||
            strcmp(clean_path, "/api/devices") == 0 ||
            strcmp(clean_path, "/api/inventory") == 0 ||
            strcmp(clean_path, "/api/icons") == 0 ||
            strcmp(clean_path, "/api/icons/archive") == 0 ||
            strcmp(clean_path, "/api/custom-icons") == 0 ||
            strcmp(clean_path, "/api/plugins/app-themes") == 0 || /* the app's colours (PLUGINS.md) */
            strcmp(clean_path, "/api/ui-remote-layout") == 0 ||
            strcmp(clean_path, "/api/sleep-timer") == 0 ||
            strcmp(clean_path, "/api/ha-bridge") == 0 || /* the Home Assistant bridge's status (API.md 12.6) */
            strcmp(clean_path, "/api/ha-bridge/icons") == 0 || /* its icons on the remotes (API.md 12.6) */
            strcmp(clean_path, "/api/device-state") == 0 || /* device state (docs/API.md 13.5) */
            strcmp(clean_path, "/api/activity/help") == 0 || /* Help's list of single fixes (4.11) */
            /* a remote's key layers: hub_rf routes GET only, so no HEAD */
            (strcmp(clean_path, "/api/rf/layer") == 0 && strcmp(method, "GET") == 0) ||
            /* the keys and favorites of the running activity (API.md 4.12, 4.13): routed for GET only */
            (strcmp(clean_path, "/api/activity-keys") == 0 && strcmp(method, "GET") == 0) ||
            (strcmp(clean_path, "/api/favorites") == 0 && strcmp(method, "GET") == 0) ||
            strcmp(clean_path, "/assets/icons.tar.gz") == 0 ||
            strncmp(clean_path, "/api/icons/", 11) == 0 ||
            strncmp(clean_path, "/assets/", 8) == 0) {
            return 1;
        }
        return 0;
    }

    /* Own access tokens: the handler limits an operator to tokens of its own account */
    if ((strcmp(method, "DELETE") == 0 || strcmp(method, "POST") == 0) &&
        strcmp(clean_path, "/api/auth/tokens") == 0) {
        return 1;
    }

    /* Control: cancelling the sleep timer, like stopping an activity */
    if (strcmp(method, "DELETE") == 0 && strcmp(clean_path, "/api/sleep-timer") == 0) {
        return 1;
    }

    /* Control only: start and stop activities, send stored or raw commands and keys. Saving
     * commands (commands-batch), broadcasting progress frames (activity-progress) and every
     * other route need the admin role. */
    if (strcmp(method, "POST") == 0) {
        if (strcmp(clean_path, "/api/auth/logout") == 0 ||
            strcmp(clean_path, "/api/activity") == 0 ||
            strcmp(clean_path, "/api/activity-start") == 0 ||
            strcmp(clean_path, "/api/activity-stop") == 0 ||
            strcmp(clean_path, "/api/activity-restart") == 0 || /* restart the running activity (4.3b) */
            strcmp(clean_path, "/api/poweroff") == 0 ||
            strcmp(clean_path, "/api/sleep-timer") == 0 || /* start or cancel the sleep timer */
            strcmp(clean_path, "/api/activity-cancel") == 0 ||
            strcmp(clean_path, "/api/device-power") == 0 || /* power one device (4.4b) */
            strcmp(clean_path, "/api/activity/help/fix") == 0 || /* one device's Help fix (4.11) */
            strcmp(clean_path, "/api/activity/step-answer") == 0 || /* what to do about a failed step (4.3a) */
            strcmp(clean_path, "/api/ir-send") == 0 ||
            strcmp(clean_path, "/api/ir-raw") == 0 ||
            strcmp(clean_path, "/ir/send") == 0 ||
            strcmp(clean_path, "/api/button-press") == 0 ||
            strcmp(clean_path, "/api/activity-key") == 0 || /* a key of a remote slot (API.md 4.12) */
            strcmp(clean_path, "/api/favorite") == 0 ||     /* a favorite of the running activity (4.13) */
            strcmp(clean_path, "/api/mqtt-publish") == 0 || /* older name of button-press */
            strcmp(clean_path, "/api/bt-key") == 0 ||
            strcmp(clean_path, "/api/bt-text") == 0 ||
            strcmp(clean_path, "/api/bt-mouse") == 0 ||
            strcmp(clean_path, "/api/v1/bt/mouse") == 0 ||
            strcmp(clean_path, "/api/rf/layer") == 0) { /* a remote's key layer, as a key press */
            return 1;
        }
        return 0;
    }

    return 0;
}

void http_auth_send_challenge(int client_fd, const char *client_ip) {
    (void)client_ip;
    char unauth[512];
    snprintf(unauth, sizeof(unauth),
        "HTTP/1.1 401 Unauthorized\r\n"
        "WWW-Authenticate: Bearer realm=\"%s\"\r\n"
        "Content-Type: application/json\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Headers: Authorization, Content-Type, X-Requested-With, Accept, Origin\r\n"
        "Content-Length: 35\r\n"
        "Connection: close\r\n\r\n"
        "{\"ok\":false,\"error\":\"Unauthorized\"}",
        HARMONY_AUTH_REALM);
    send(client_fd, unauth, strlen(unauth), 0);
    close(client_fd);
}

void http_auth_add_switch_check(cJSON *reply, const struct user_account *users, int count, const char *owner) {
    if (!reply) return;
    cJSON *o = cJSON_CreateObject();
    cJSON *ua = cJSON_CreateArray();
    for (int i = 0; users && i < count; i++) {
        if (owner && strcmp(users[i].username, owner) == 0) continue;
        cJSON *u = cJSON_CreateObject();
        cJSON_AddStringToObject(u, "username", users[i].username);
        cJSON_AddStringToObject(u, "role", users[i].role == ROLE_USER ? "user" : "admin");
        cJSON_AddItemToArray(ua, u);
    }
    cJSON_AddItemToObject(o, "users", ua);
    cJSON *ta = cJSON_CreateArray();
    cJSON *root = NULL;
    /* a read without the lock is safe (every write is a rename); nothing is written here */
    if (http_tokens_load(&root) != 0) {
        /* the tokens cannot be listed: say so instead of an empty list */
        printf("[-] AUTH: %s cannot be read, its tokens are not listed\n", HARMONY_TOKENS_JSON);
        cJSON_AddBoolToObject(o, "tokens_unreadable", 1);
    }
    const cJSON *toks = root ? cJSON_GetObjectItemCaseSensitive(root, "tokens") : (const cJSON *)0;
    const cJSON *it;
    cJSON_ArrayForEach(it, toks) {
        cJSON *tk = cJSON_CreateObject();
        static const char *const keys[] = { "id", "name", "owner", "role" };
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
            const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, keys[k]);
            if (cJSON_IsString(v) && v->valuestring) cJSON_AddStringToObject(tk, keys[k], v->valuestring);
        }
        const cJSON *ca = cJSON_GetObjectItemCaseSensitive(it, "created_at");
        if (cJSON_IsNumber(ca)) cJSON_AddNumberToObject(tk, "created_at", ca->valuedouble);
        /* a token whose account is gone no longer works (the owner check refuses it): say so */
        const cJSON *ow = cJSON_GetObjectItemCaseSensitive(it, "owner");
        if (cJSON_IsString(ow) && ow->valuestring[0]) {
            int found = 0;
            for (int i = 0; users && i < count && !found; i++) found = strcmp(users[i].username, ow->valuestring) == 0;
            if (!found) cJSON_AddBoolToObject(tk, "owner_missing", 1);
        }
        cJSON_AddItemToArray(ta, tk);
    }
    cJSON_Delete(root);
    cJSON_AddItemToObject(o, "tokens", ta);
    cJSON_AddItemToObject(reply, "to_check", o);
}

static pthread_mutex_t s_tokens_lock = PTHREAD_MUTEX_INITIALIZER;

int http_tokens_lock(void) {
    /* a holder only reads and writes one small file; the deadline is on the wall clock, the
     * only one pthread_mutex_timedlock() takes */
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += HTTP_TOKENS_LOCK_WAIT_MS / 1000;
    deadline.tv_nsec += (HTTP_TOKENS_LOCK_WAIT_MS % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    return pthread_mutex_timedlock(&s_tokens_lock, &deadline) == 0 ? 0 : -1;
}

/* Token changes per operator account: at most HTTP_TOKENS_WRITES_PER_MIN in a minute (each one
 * rewrites tokens.json on flash). Called with the token lock held. */
static struct {
    char account[MAX_USERNAME_LEN];
    time_t window;
    int count;
} s_token_writes[16];

int http_tokens_rate_check(const char *account, int *retry_after) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    time_t minute = now.tv_sec / 60;
    int slot = -1, oldest = 0;
    for (int i = 0; i < (int)(sizeof(s_token_writes) / sizeof(s_token_writes[0])); i++) {
        if (strcmp(s_token_writes[i].account, account) == 0) {
            slot = i;
            break;
        }
        if (s_token_writes[i].window < s_token_writes[oldest].window) oldest = i;
    }
    if (slot < 0) {
        slot = oldest;
        snprintf(s_token_writes[slot].account, sizeof(s_token_writes[slot].account), "%s", account);
        s_token_writes[slot].window = minute;
        s_token_writes[slot].count = 0;
    }
    if (s_token_writes[slot].window != minute) {
        s_token_writes[slot].window = minute;
        s_token_writes[slot].count = 0;
    }
    if (s_token_writes[slot].count >= HTTP_TOKENS_WRITES_PER_MIN) {
        if (retry_after) *retry_after = (int)(60 - now.tv_sec % 60);
        return -1;
    }
    s_token_writes[slot].count++;
    return 0;
}

/* Moves an unreadable tokens.json aside (tokens.json.bad) and starts an empty list. Returns 0,
 * 1 when the file is readable (nothing done), -1 on failure; with the lock held. */
int http_tokens_reset_unreadable(void) {
    cJSON *root = NULL;
    if (http_tokens_load(&root) == 0) {
        cJSON_Delete(root);
        return 1;
    }
    /* an earlier .bad copy is replaced */
    if (rename(HARMONY_TOKENS_JSON, HTTP_TOKENS_JSON_BAD) != 0) return -1;
    auth_changed(); /* every access token is gone */
    watch_note_own_write(WATCH_TOKENS);
    root = cJSON_CreateObject();
    if (root) cJSON_AddItemToObject(root, "tokens", cJSON_CreateArray());
    /* no file reads as an empty list too: a failed write here still leaves a working state */
    if (!root || http_tokens_save(root) != 0) printf("[-] AUTH: could not write the empty %s\n", HARMONY_TOKENS_JSON);
    cJSON_Delete(root);
    printf("[!] AUTH: unreadable %s moved to %s, empty token list started\n", HARMONY_TOKENS_JSON, HTTP_TOKENS_JSON_BAD);
    return 0;
}

int http_tokens_remove_new_names(const struct user_account *before, int before_count,
                                 const struct user_account *after, int after_count) {
    int rc = 0;
    for (int i = 0; after && i < after_count; i++) {
        int existed = 0;
        for (int j = 0; before && j < before_count; j++) {
            if (strcmp(before[j].username, after[i].username) == 0) existed = 1;
        }
        if (!existed && http_tokens_remove_owner(after[i].username) < 0) rc = -1;
    }
    return rc;
}

int http_tokens_remove_owner(const char *owner) {
    if (http_tokens_lock() != 0) return HTTP_TOKENS_BUSY;
    cJSON *root = NULL;
    int removed = -1;
    if (http_tokens_load(&root) == 0) {
        removed = 0;
        cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "tokens");
        for (int i = cJSON_GetArraySize(arr) - 1; i >= 0; i--) {
            cJSON *jo = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(arr, i), "owner");
            if (cJSON_IsString(jo) && strcmp(jo->valuestring, owner) == 0) {
                cJSON_DeleteItemFromArray(arr, i);
                removed++;
            }
        }
        if (removed && http_tokens_save(root) != 0) removed = -1;
    }
    http_tokens_unlock();
    cJSON_Delete(root);
    return removed;
}

void http_tokens_unlock(void) {
    pthread_mutex_unlock(&s_tokens_lock);
}

int http_tokens_load(cJSON **out) {
    *out = NULL;
    FILE *f = fopen(HARMONY_TOKENS_JSON, "rb");
    if (!f) {
        if (errno != ENOENT) return -1;
        cJSON *root = cJSON_CreateObject();
        if (!root) return -1;
        cJSON_AddItemToObject(root, "tokens", cJSON_CreateArray());
        *out = root;
        return 0;
    }
    fclose(f);
    size_t len = 0;
    char *txt = read_file_text_alloc(HARMONY_TOKENS_JSON, HTTP_TOKENS_FILE_MAX, &len);
    if (!txt) return -1; /* larger than any reader accepts, or unreadable */
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "tokens");
    if (!arr) {
        cJSON_AddItemToObject(root, "tokens", cJSON_CreateArray());
    } else if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return -1;
    }
    *out = root;
    return 0;
}

int http_tokens_save(const cJSON *root) {
    char *txt = cJSON_Print(root);
    if (!txt) return -1;
    size_t n = strlen(txt);
    int rc = -1;
    if (n <= HTTP_TOKENS_FILE_MAX) {
        mkdir("/data/harmony", 0755);
        mkdir("/data/harmony/config", 0755);
        rc = write_file_atomic_sized(HARMONY_TOKENS_JSON, txt, n) == 0 ? 0 : -1;
        if (rc == 0) {
            watch_note_own_write(WATCH_TOKENS);
            auth_changed(); /* a token may be gone */
        }
    }
    free(txt);
    return rc;
}
