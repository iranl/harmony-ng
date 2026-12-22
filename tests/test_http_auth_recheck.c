/*
 * http_auth.c as the WebSocket recheck uses it (PR 414): the credentials kept with open sockets
 * checked again in one pass, and the auth generation that tells the main loop to check them.
 *
 * Runs under the mock library (HARMONY_MOCK_DIR, LD_PRELOAD libmock_hardware.so) so that
 * /data/harmony/config is a temporary folder. read_file_text_alloc() is wrapped
 * (-Wl,--wrap=read_file_text_alloc) to count the reads of the account and token files, and
 * stat() (-Wl,--wrap=stat) to let the daemon save the accounts in the middle of a file check.
 */
#include "http_auth.h"
#include "http_util.h"
#include "sha256.h"
#include "cJSON.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

static int reads_users, reads_tokens;

char *__real_read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len);
char *__wrap_read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len) {
    if (path && strstr(path, "users.json")) reads_users++;
    if (path && strstr(path, "tokens.json")) reads_tokens++;
    return __real_read_file_text_alloc(path, max_sz, out_len);
}

static struct user_account s_users[3];

static void make_accounts(int auth_on) {
    memset(s_users, 0, sizeof(s_users));
    const char *names[3] = {"admin", "guest", "boss"};
    const char *pw[3] = {"secret123", "guestpass", "bosspass1"};
    enum http_role roles[3] = {ROLE_ADMIN, ROLE_USER, ROLE_ADMIN};
    for (int i = 0; i < 3; i++) {
        snprintf(s_users[i].username, sizeof(s_users[i].username), "%s", names[i]);
        compute_ha1(names[i], HARMONY_AUTH_REALM, pw[i], s_users[i].ha1);
        s_users[i].role = roles[i];
    }
    if (!save_user_accounts(s_users, 3, auth_on)) {
        printf("  FAIL could not write users.json\n");
        failed++;
    }
}

/* tokens.json with n tokens "pat_tok<k>" (owner admin, role admin) */
static void make_tokens(int n) {
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "tokens");
    for (int k = 0; k < n; k++) {
        char tok[32], hash[65], id[16];
        snprintf(tok, sizeof(tok), "pat_tok%d", k);
        snprintf(id, sizeof(id), "t%d", k);
        sha256_hex((const uint8_t *)tok, strlen(tok), hash);
        cJSON *t = cJSON_CreateObject();
        cJSON_AddStringToObject(t, "id", id);
        cJSON_AddStringToObject(t, "name", id);
        cJSON_AddStringToObject(t, "token_hash", hash);
        cJSON_AddStringToObject(t, "role", "admin");
        cJSON_AddStringToObject(t, "owner", "admin");
        cJSON_AddItemToArray(arr, t);
    }
    if (http_tokens_save(root) != 0) {
        printf("  FAIL could not write tokens.json\n");
        failed++;
    }
    cJSON_Delete(root);
}

static void pat_cred(char *out, size_t n, int k) {
    char tok[32], hash[65];
    snprintf(tok, sizeof(tok), "pat_tok%d", k);
    sha256_hex((const uint8_t *)tok, strlen(tok), hash);
    snprintf(out, n, "P%s", hash);
}

static void basic_cred(char *out, size_t n, int idx) {
    snprintf(out, n, "B%s:%s", s_users[idx].ha1, s_users[idx].username);
}

/* 2.6: one pass over many kept credentials reads each file once */
static void test_one_read_per_pass(void) {
    printf("[-] one read of each file per recheck pass\n");
    make_accounts(1);
    make_tokens(8);
    char store[12][HTTP_AUTH_CRED_MAX];
    const char *creds[12];
    for (int k = 0; k < 6; k++) pat_cred(store[k], sizeof(store[k]), k);
    pat_cred(store[6], sizeof(store[6]), 99); /* not in the file */
    basic_cred(store[7], sizeof(store[7]), 0);
    basic_cred(store[8], sizeof(store[8]), 1);
    snprintf(store[9], sizeof(store[9]), "B%064d:%s", 0, "boss"); /* wrong digest */
    snprintf(store[10], sizeof(store[10]), "L");
    snprintf(store[11], sizeof(store[11]), "Shht_nosuchsession");
    for (int k = 0; k < 12; k++) creds[k] = store[k];
    int roles[12];
    reads_users = reads_tokens = 0;
    http_auth_credential_roles(creds, 12, roles);
    char msg[96];
    snprintf(msg, sizeof(msg), "users.json read once for 12 credentials (%d)", reads_users);
    CHECK(reads_users == 1, msg);
    snprintf(msg, sizeof(msg), "tokens.json read once for 7 token credentials (%d)", reads_tokens);
    CHECK(reads_tokens == 1, msg);
    int ok = 1;
    for (int k = 0; k < 6; k++) ok &= roles[k] == ROLE_ADMIN;
    CHECK(ok, "the access tokens in the file are admin");
    CHECK(roles[6] == ROLE_NONE, "a token not in the file has no role");
    CHECK(roles[7] == ROLE_ADMIN && roles[8] == ROLE_USER, "Basic credentials have their account's role");
    CHECK(roles[9] == ROLE_NONE, "a Basic credential with another digest has no role");
    CHECK(roles[10] == ROLE_ADMIN, "loopback stays admin");
    CHECK(roles[11] == ROLE_NONE, "an unknown session has no role");

    /* nothing but loopback: no file is read */
    const char *loop[1] = {"L"};
    reads_users = reads_tokens = 0;
    http_auth_credential_roles(loop, 1, roles);
    CHECK(reads_users == 0 && reads_tokens == 0 && roles[0] == ROLE_ADMIN, "loopback alone reads no file");
}

static int s_fail_writes; /* write_file_atomic_sized() fails while set */
int __real_write_file_atomic_sized(const char *filepath, const char *content, size_t len);
int __wrap_write_file_atomic_sized(const char *filepath, const char *content, size_t len) {
    if (s_fail_writes) return -1;
    return __real_write_file_atomic_sized(filepath, content, len);
}

/* each step alone must move the generation (in the daemon several run within a millisecond and
 * hide one another) */
static void expect_moved(const char *what, unsigned int before) {
    char msg[160];
    snprintf(msg, sizeof(msg), "%s moves the generation", what);
    CHECK(http_auth_generation() != before, msg);
}

static void test_generation_hooks(void) {
    printf("[-] every step that may end a credential moves the generation\n");
    char tok[68];
    unsigned int g;

    make_accounts(1);
    g = http_auth_generation();
    make_accounts(1);
    expect_moved("users.json written (save_user_accounts)", g);

    create_auth_session("guest", ROLE_USER, "127.0.0.2", tok, sizeof(tok));
    g = http_auth_generation();
    http_auth_drop_user_sessions("guest");
    expect_moved("sessions of an account dropped", g);

    create_auth_session("guest", ROLE_USER, "127.0.0.2", tok, sizeof(tok));
    g = http_auth_generation();
    http_auth_drop_all_sessions();
    expect_moved("every session dropped", g);

    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    g = http_auth_generation();
    destroy_auth_session(tok);
    expect_moved("a logout (destroy_auth_session)", g);

    /* all 32 slots in use: a login replaces the oldest one */
    for (int i = 0; i < MAX_AUTH_SESSIONS; i++) create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    g = http_auth_generation();
    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    expect_moved("a login that replaces a session", g);
    http_auth_drop_all_sessions();

    /* sessions of 1 s (test build) that ran out. 3 s, not 2: time() reads the coarse clock,
     * which may still show the old second a few ms after sleep() returns, and a session made at
     * the start of a second then still has expires_at == now (not ran out) after 2 s */
    setenv("HARMONY_TEST_SESSION_TTL_S", "1", 1);
    char cred[HTTP_AUTH_CRED_MAX];
    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    snprintf(cred, sizeof(cred), "S%s", tok);
    sleep(3);
    g = http_auth_generation();
    const char *creds[1] = {cred};
    int role = -1;
    http_auth_credential_roles(creds, 1, &role);
    CHECK(role == ROLE_NONE, "a session that ran out has no role");
    expect_moved("a check that finds a session ran out", g);

    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    snprintf(cred, sizeof(cred), "S%s", tok);
    sleep(3);
    g = http_auth_generation();
    http_auth_session_use(cred);
    expect_moved("a frame on the socket of a session that ran out", g);
    unsetenv("HARMONY_TEST_SESSION_TTL_S");
    http_auth_drop_all_sessions();

    make_tokens(2);
    g = http_auth_generation();
    make_tokens(1);
    expect_moved("tokens.json written (http_tokens_save)", g);

    /* the token file moved aside; the new empty file cannot be written */
    FILE *f = fopen(HARMONY_TOKENS_JSON, "w");
    if (f) {
        fputs("{ cut", f);
        fclose(f);
    }
    s_fail_writes = 1;
    g = http_auth_generation();
    int rc = http_tokens_reset_unreadable();
    s_fail_writes = 0;
    CHECK(rc == 0, "an unreadable token file is moved aside");
    expect_moved("the token file moved aside (even when the empty one is not written)", g);

    /* the account file changed outside the daemon, then by the daemon itself */
    http_auth_watch_files();
    struct user_account u = s_users[0];
    snprintf(u.username, sizeof(u.username), "%s", "outsider");
    FILE *o = fopen(HARMONY_USERS_JSON ".hand", "w");
    if (o) {
        fprintf(o, "{\"auth_enabled\": true, \"users\": [{\"username\": \"admin\", \"ha1\": \"%s\", \"role\": \"admin\"}]}",
                s_users[0].ha1);
        fclose(o);
    }
    rename(HARMONY_USERS_JSON ".hand", HARMONY_USERS_JSON);
    g = http_auth_generation();
    http_auth_watch_files();
    expect_moved("users.json changed outside the daemon, seen by the file watch", g);
    make_accounts(1);
    g = http_auth_generation();
    http_auth_watch_files();
    CHECK(http_auth_generation() == g, "the daemon's own write is not taken for an outside change");
}

/* users.json written as a hand edit would (no daemon write, no file watch): admin and guest with
 * their digests, authentication on */
static void hand_write_users_on(void) {
    FILE *o = fopen(HARMONY_USERS_JSON ".hand", "w");
    if (o) {
        fprintf(o, "{\"auth_enabled\": true, \"users\": [{\"username\": \"admin\", \"ha1\": \"%s\", \"role\": \"admin\"}, "
                   "{\"username\": \"guest\", \"ha1\": \"%s\", \"role\": \"user\"}]}",
                s_users[0].ha1, s_users[1].ha1);
        fclose(o);
    }
    rename(HARMONY_USERS_JSON ".hand", HARMONY_USERS_JSON);
}

/* A session made while authentication was off has no role once it is on, also when the change of
 * the switch was not seen (the file watch is not called here): the REST guarantee for a change the
 * watch cannot tell apart (same size and times) */
static void test_session_made_off(void) {
    printf("[-] a session made while authentication was off\n");
    char tok[68], cred[HTTP_AUTH_CRED_MAX];
    make_accounts(0);
    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    snprintf(cred, sizeof(cred), "S%s", tok);
    hand_write_users_on();
    const char *creds[1] = {cred};
    int role = -1;
    http_auth_credential_roles(creds, 1, &role);
    CHECK(role == ROLE_NONE, "has no role once authentication is on, under an existing account's name");

    /* the same with authentication on at the login: the session keeps working */
    create_auth_session("admin", ROLE_ADMIN, "127.0.0.2", tok, sizeof(tok));
    snprintf(cred, sizeof(cred), "S%s", tok);
    role = -1;
    http_auth_credential_roles(creds, 1, &role);
    CHECK(role == ROLE_ADMIN, "a session made while it is on keeps its role");
    http_auth_drop_all_sessions();
}

/* ---- A save in the middle of a file check (stat wrapped) ----
 * The file check reads the signature of users.json; the daemon then saves the accounts and
 * records what it wrote; the check must not take its older signature over the recorded one,
 * else the next check sees a change "outside the daemon" that never was (and moves the
 * generation). The stat of the check runs under the watch lock, so the save waits for it: the
 * wrap gives the saver up to 300 ms, which it only gets on code that reads the signature
 * outside the lock. */
static volatile int s_stat_armed;
static pthread_t s_stat_main;
static volatile int s_save_go, s_save_done;

int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st) {
    int rc = __real_stat(path, st);
    if (s_stat_armed && pthread_equal(pthread_self(), s_stat_main) && path && strstr(path, "users.json")) {
        s_stat_armed = 0;
        __atomic_store_n(&s_save_go, 1, __ATOMIC_SEQ_CST);
        for (int i = 0; i < 300 && !__atomic_load_n(&s_save_done, __ATOMIC_SEQ_CST); i++) usleep(1000);
    }
    return rc;
}

static void *saver_thread(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&s_save_go, __ATOMIC_SEQ_CST)) usleep(1000);
    s_users[1].role = ROLE_ADMIN; /* any change the daemon saves itself */
    if (!save_user_accounts(s_users, 3, 1)) {
        printf("  FAIL could not write users.json from the saver thread\n");
        failed++;
    }
    __atomic_store_n(&s_save_done, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

static void test_save_during_file_check(void) {
    printf("[-] the daemon saves the accounts while a file check runs\n");
    make_accounts(1);
    http_auth_watch_files(); /* the check knows the files as they are */
    s_stat_main = pthread_self();
    s_save_go = s_save_done = 0;
    pthread_t th;
    if (pthread_create(&th, NULL, saver_thread, NULL) != 0) {
        printf("  FAIL could not start the saver thread\n");
        failed++;
        return;
    }
    s_stat_armed = 1;
    http_auth_watch_files(); /* the save happens inside its stat */
    pthread_join(th, NULL);
    s_stat_armed = 0;
    unsigned int g0 = http_auth_generation();
    http_auth_watch_files();
    CHECK(http_auth_generation() == g0,
          "the next file check sees no change outside the daemon (the save was recorded as its own)");
}

int main(void) {
    printf("[-] http_auth recheck helpers\n");
    test_one_read_per_pass();
    test_generation_hooks();
    test_session_made_off();
    test_save_during_file_check();
    printf("\n%s\n", failed ? "http_auth recheck checks FAILED" : "all http_auth recheck checks passed");
    return failed ? 1 : 0;
}
