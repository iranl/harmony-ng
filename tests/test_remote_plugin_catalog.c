/* The remote plugin catalog (payload/source/remote_plugin_catalog.c): the official repository's
 * signature (the remote catalog key or a release key, never none or a wrong one), the
 * "catalog": "remote-plugins" mark, the entries it keeps, the last verified entries when the
 * official list cannot be read, added repositories (unverified, and never shadowing an official
 * id) and the package download.
 *
 * Built with the test release key (-DOTA_EXTRA_PUBKEY, seed 1..32), the test catalog key
 * (-DOTA_EXTRA_CATALOG_PUBKEY, RFC 8032 test 1) and the test development key
 * (-DOTA_EXTRA_DEV_PUBKEY, seed 33..64, which must not sign a catalog), and the catalog's files in
 * a test folder. The
 * downloads are a stub that serves what the test put for each address. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "http_util.h"
#include "remote_plugin_catalog.h"
#include "tweetnacl.h"

static int failed;
#define CHECK(c, what) do { if (c) printf("  PASS %s\n", what); else { printf("  FAIL %s (line %d)\n", what, __LINE__); failed++; } } while (0)

/* ---------------------------------------------------------------- downloads */

#define SERVED_MAX 8
static struct { char url[300]; char *body; size_t len; } s_served[SERVED_MAX];
static int s_fetches;
static char s_last_url[300];

static void serve(const char *url, const char *body, size_t len) {
    for (int i = 0; i < SERVED_MAX; i++) {
        if (s_served[i].url[0] && strcmp(s_served[i].url, url) != 0) continue;
        free(s_served[i].body);
        snprintf(s_served[i].url, sizeof(s_served[i].url), "%s", url);
        s_served[i].body = body ? malloc(len + 1) : NULL;
        if (body) { memcpy(s_served[i].body, body, len); s_served[i].body[len] = '\0'; }
        s_served[i].len = len;
        return;
    }
}

static void serve_none(void) {
    for (int i = 0; i < SERVED_MAX; i++) { free(s_served[i].body); s_served[i].body = NULL; s_served[i].url[0] = '\0'; }
}

int fetch_url_checked(const char *url, const char *out_path, long max_bytes, unsigned int max_ms, int timeout_s) {
    (void)max_ms; (void)timeout_s;
    s_fetches++;
    snprintf(s_last_url, sizeof(s_last_url), "%s", url);
    for (int i = 0; i < SERVED_MAX; i++) {
        if (strcmp(s_served[i].url, url) != 0 || !s_served[i].body) continue;
        if ((long)s_served[i].len > max_bytes) return RUN_TOO_BIG;
        FILE *f = fopen(out_path, "wb");
        if (!f) return -1;
        fwrite(s_served[i].body, 1, s_served[i].len, f);
        fclose(f);
        return 0;
    }
    return 1; /* 404 */
}

int run_argv_limited(char *const argv[], const char *watch_path, long max_bytes, unsigned int max_ms) {
    (void)argv; (void)watch_path; (void)max_bytes; (void)max_ms;
    return -1;
}

char *read_file_text_alloc(const char *path, size_t max_sz, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc(max_sz + 1);
    size_t n = buf ? fread(buf, 1, max_sz + 1, f) : 0;
    fclose(f);
    if (!buf || n > max_sz) { free(buf); return NULL; }
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return buf;
}

/* ---------------------------------------------------------------- signing */

static unsigned char s_release_sk[64], s_catalog_sk[64], s_other_sk[64], s_dev_sk[64];

static void unhex(const char *h, unsigned char *out, size_t n) {
    for (size_t i = 0; i < n; i++) sscanf(h + 2 * i, "%2hhx", &out[i]);
}

static void sig_hex(const unsigned char sk[64], const char *msg, char out[129]) {
    size_t len = strlen(msg);
    unsigned char *sm = malloc(len + 64);
    unsigned long long smlen;
    crypto_sign(sm, &smlen, (const unsigned char *)msg, len, sk);
    for (int i = 0; i < 64; i++) sprintf(out + 2 * i, "%02x", sm[i]);
    free(sm);
}

#define OFFICIAL REMOTE_PLUGIN_OFFICIAL_REPO
#define OFFICIAL_SIG REMOTE_PLUGIN_OFFICIAL_REPO ".sig"
#define SHA_A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define SHA_B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"

static void publish(const char *catalog, const unsigned char *sk) {
    serve(OFFICIAL, catalog, strlen(catalog));
    if (sk) {
        char sig[130];
        sig_hex(sk, catalog, sig);
        strcat(sig, "\n");
        serve(OFFICIAL_SIG, sig, strlen(sig));
    } else {
        serve(OFFICIAL_SIG, NULL, 0);
    }
}

static const cJSON *find(const cJSON *cat, const char *id) {
    const cJSON *e;
    cJSON_ArrayForEach(e, cat) {
        const char *eid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, "id"));
        if (eid && strcmp(eid, id) == 0) return e;
    }
    return NULL;
}

static const char *str(const cJSON *e, const char *k) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(e, k));
}

int main(void) {
    char err[256];
    mkdir(TEST_DIR, 0700);
    unlink(REMOTE_PLUGIN_REPOS_FILE);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    unlink(REMOTE_PLUGIN_OFFICIAL_IDS);
    for (int i = 0; i < 32; i++) s_release_sk[i] = (unsigned char)(i + 1);
    unhex("79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664", s_release_sk + 32, 32);
    unhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", s_catalog_sk, 32);
    unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", s_catalog_sk + 32, 32);
    /* the test development key (seed 33..64): it signs development builds, never a catalog */
    for (int i = 0; i < 32; i++) s_dev_sk[i] = (unsigned char)(33 + i);
    unhex("e7f162a10bec559afea195e4dce84b69568d5d2cb0963eb446c0685e2b17f2f0", s_dev_sk + 32, 32);
    /* RFC 8032 test 2: no key of this build */
    unhex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", s_other_sk, 32);
    unhex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", s_other_sk + 32, 32);

    const char *catalog =
        "{\"catalog\":\"remote-plugins\",\"plugins\":["
        "{\"id\":\"neon\",\"type\":\"theme\",\"version\":\"1.0.0\",\"name\":\"Neon\",\"url\":\"https://x.invalid/neon.tar.gz\","
        "\"sha256\":\"" SHA_A "\",\"size\":1234,\"theme_api\":1,\"target\":\"remote\"},"
        "{\"id\":\"doom\",\"type\":\"app\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/doom.tar.gz\","
        "\"sha256\":\"" SHA_B "\",\"api\":1,\"permissions\":[\"bt.pair\",\"devices.read\"]},"
        "{\"id\":\"Bad_Id\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/a\",\"sha256\":\"" SHA_A "\"},"
        "{\"id\":\"plain\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"http://x.invalid/a\",\"sha256\":\"" SHA_A "\"},"
        "{\"id\":\"short\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/a\",\"sha256\":\"abc\"},"
        "{\"id\":\"nover\",\"type\":\"theme\",\"version\":\"1.0\",\"url\":\"https://x.invalid/a\",\"sha256\":\"" SHA_A "\"},"
        "{\"id\":\"hubby\",\"type\":\"plugin\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/a\",\"sha256\":\"" SHA_A "\"}"
        "]}";

    /* signed with the remote catalog key */
    publish(catalog, s_catalog_sk);
    cJSON *cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(cat != NULL, "the official catalog signed with the catalog key is read");
    CHECK(cJSON_GetArraySize(cat) == 2, "only the valid entries are kept");
    const cJSON *neon = find(cat, "neon");
    CHECK(neon && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(neon, "verified")) &&
              strcmp(str(neon, "repository"), OFFICIAL) == 0, "its entries are verified, with their repository");
    CHECK(neon && strcmp(str(neon, "name"), "Neon") == 0 && cJSON_GetObjectItemCaseSensitive(neon, "size")->valueint == 1234 &&
              !cJSON_GetObjectItemCaseSensitive(neon, "target"), "an entry keeps the fields the UIs read, no others");
    const cJSON *doom = find(cat, "doom");
    CHECK(doom && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(doom, "permissions")) == 2, "an app's permissions");
    cJSON_Delete(cat);

    /* the cache: no download within its age */
    int before = s_fetches;
    cat = remote_plugin_catalog_get(0, err, sizeof(err));
    CHECK(cat && cJSON_GetArraySize(cat) == 2 && s_fetches == before, "a second read comes from the cache");
    cJSON_Delete(cat);

    /* signed with a release key */
    publish(catalog, s_release_sk);
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(cat && cJSON_GetArraySize(cat) == 2, "a release key also signs it");
    cJSON_Delete(cat);

    /* a wrong key, no signature, a changed catalog: refused; the last verified entries stay */
    publish(catalog, s_other_sk);
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(cat && cJSON_GetArraySize(cat) == 2 && find(cat, "neon"), "a wrong signature: the last verified entries stay");
    cJSON_Delete(cat);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    publish(catalog, s_other_sk);
    err[0] = '\0';
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(!cat && strstr(err, "signature does not match"), "with nothing verified before: refused");
    cJSON_Delete(cat);
    publish(catalog, NULL);
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(!cat && strstr(err, "signature"), "no signature: refused");
    cJSON_Delete(cat);
    publish(catalog, s_dev_sk);
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(!cat && strstr(err, "signature"), "signed with a development key: refused");
    cJSON_Delete(cat);
    {
        char sig[130];
        sig_hex(s_catalog_sk, catalog, sig);
        char *changed = strdup(catalog);
        changed[strlen(changed) - 3] = ' ';
        serve(OFFICIAL, changed, strlen(changed));
        serve(OFFICIAL_SIG, sig, 128);
        cat = remote_plugin_catalog_get(1, err, sizeof(err));
        CHECK(!cat, "a catalog changed after signing: refused");
        cJSON_Delete(cat);
        free(changed);
    }

    /* a signed list that is not a remote plugin catalog (the Hub plugin catalog) */
    const char *hub = "{\"plugins\":[{\"id\":\"neon\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/a\",\"sha256\":\"" SHA_A "\"}]}";
    publish(hub, s_release_sk);
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    CHECK(!cat && strstr(err, "remote-plugins"), "a signed Hub plugin catalog does not pass for this one");
    cJSON_Delete(cat);

    /* added repositories */
    publish(catalog, s_catalog_sk);
    CHECK(remote_plugin_catalog_add_repository("http://x.invalid/r.json", err, sizeof(err)) != 0, "http is refused");
    CHECK(remote_plugin_catalog_add_repository("https://x.invalid/r.json", err, sizeof(err)) == 0, "an https repository is added");
    CHECK(remote_plugin_catalog_add_repository("https://x.invalid/r.json", err, sizeof(err)) == 0, "adding it twice is fine");
    cJSON *repos = remote_plugin_catalog_repositories();
    CHECK(cJSON_GetArraySize(repos) == 2 && strcmp(cJSON_GetArrayItem(repos, 0)->valuestring, OFFICIAL) == 0,
          "the official one first, the added one once");
    cJSON_Delete(repos);
    const char *third = "{\"catalog\":\"remote-plugins\",\"plugins\":["
                        "{\"id\":\"neon\",\"type\":\"theme\",\"version\":\"9.0.0\",\"url\":\"https://evil.invalid/neon.tar.gz\",\"sha256\":\"" SHA_B "\"},"
                        "{\"id\":\"extra\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/extra.tar.gz\",\"sha256\":\"" SHA_B "\"}]}";
    serve("https://x.invalid/r.json", third, strlen(third));
    cat = remote_plugin_catalog_get(1, err, sizeof(err));
    const cJSON *extra = find(cat, "extra");
    CHECK(extra && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(extra, "verified")), "an added repository's entries are unverified");
    cJSON_Delete(cat);
    char sha[65] = "";
    serve("https://x.invalid/neon.tar.gz", "PKG", 3);
    CHECK(remote_plugin_catalog_download("neon", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 0 &&
              strcmp(sha, SHA_A) == 0 && strcmp(s_last_url, "https://x.invalid/neon.tar.gz") == 0,
          "an official id is taken from the official catalog, never from an added one");
    CHECK(remote_plugin_catalog_download("nothing", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 404, "an unknown id: 404");
    CHECK(remote_plugin_catalog_download("extra", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 502,
          "a package that cannot be downloaded: 502");

    /* an id the official catalog drops stays official: the verified catalog now lists only neon,
     * and an added repository still cannot install doom */
    {
        const char *fewer = "{\"catalog\":\"remote-plugins\",\"plugins\":["
                            "{\"id\":\"neon\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/neon.tar.gz\","
                            "\"sha256\":\"" SHA_A "\",\"theme_api\":1}]}";
        const char *dropped = "{\"catalog\":\"remote-plugins\",\"plugins\":["
                              "{\"id\":\"doom\",\"type\":\"app\",\"version\":\"9.0.0\",\"url\":\"https://evil.invalid/doom.tar.gz\",\"sha256\":\"" SHA_B "\",\"api\":1}]}";
        publish(fewer, s_catalog_sk);
        serve("https://x.invalid/r.json", dropped, strlen(dropped));
        serve("https://evil.invalid/doom.tar.gz", "EVIL", 4);
        cat = remote_plugin_catalog_get(1, err, sizeof(err));
        const cJSON *d = cat ? find(cat, "doom") : NULL;
        CHECK(cat && find(cat, "neon") && d && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(d, "verified")),
              "the official catalog no longer lists doom; an added repository does");
        cJSON_Delete(cat);
        s_last_url[0] = '\0';
        CHECK(remote_plugin_catalog_download("doom", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 409 &&
                  strstr(err, "no longer in the official catalog") && strcmp(s_last_url, "https://evil.invalid/doom.tar.gz") != 0,
              "an id dropped from the official catalog is still refused from an added repository");
        publish(catalog, s_catalog_sk);
        cat = remote_plugin_catalog_get(1, err, sizeof(err));
        cJSON_Delete(cat);
    }

    /* the official catalog cannot be read and nothing is cached (after a reboot, GitHub down):
     * the ids of the last verified catalog, kept on /data, stay official */
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    publish(catalog, NULL);
    const char *shadow = "{\"catalog\":\"remote-plugins\",\"plugins\":["
                         "{\"id\":\"doom\",\"type\":\"app\",\"version\":\"9.0.0\",\"url\":\"https://evil.invalid/doom.tar.gz\",\"sha256\":\"" SHA_B "\",\"api\":1},"
                         "{\"id\":\"extra\",\"type\":\"theme\",\"version\":\"1.0.0\",\"url\":\"https://x.invalid/extra.tar.gz\",\"sha256\":\"" SHA_B "\"}]}";
    serve("https://x.invalid/r.json", shadow, strlen(shadow));
    serve("https://evil.invalid/doom.tar.gz", "EVIL", 4);
    serve("https://x.invalid/extra.tar.gz", "PKG", 3);
    s_last_url[0] = '\0';
    CHECK(remote_plugin_catalog_download("doom", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 409 &&
              strstr(err, "cannot be read now") && strcmp(s_last_url, "https://evil.invalid/doom.tar.gz") != 0,
          "the official catalog unread: an added repository's official id is refused, nothing downloaded");
    CHECK(remote_plugin_catalog_download("extra", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 0 && strcmp(sha, SHA_B) == 0,
          "an id that was never official still installs from it");
    unlink(REMOTE_PLUGIN_OFFICIAL_IDS);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    CHECK(remote_plugin_catalog_download("extra", TEST_DIR "/pkg.tar.gz", sha, err, sizeof(err)) == 409 &&
              strstr(err, "never read"),
          "with no official id ever known, nothing installs from an added repository");
    publish(catalog, s_catalog_sk);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    CHECK(remote_plugin_catalog_remove_repository(OFFICIAL, err, sizeof(err)) != 0, "the official repository stays");
    CHECK(remote_plugin_catalog_remove_repository("https://x.invalid/r.json", err, sizeof(err)) == 0, "an added one is removed");
    repos = remote_plugin_catalog_repositories();
    CHECK(cJSON_GetArraySize(repos) == 1, "only the official one is left");
    cJSON_Delete(repos);
    for (int i = 0; i < 9; i++) {
        char u[64];
        snprintf(u, sizeof(u), "https://x.invalid/r%d.json", i);
        int rc = remote_plugin_catalog_add_repository(u, err, sizeof(err));
        if (i == 7) CHECK(rc != 0 && strstr(err, "at most"), "at most 8 repositories");
    }

    serve_none();
    unlink(REMOTE_PLUGIN_REPOS_FILE);
    unlink(REMOTE_PLUGIN_CATALOG_CACHE);
    unlink(REMOTE_PLUGIN_OFFICIAL_IDS);
    unlink(TEST_DIR "/pkg.tar.gz");
    rmdir(TEST_DIR);
    if (failed) {
        printf("[-] %d check(s) failed\n", failed);
        return 1;
    }
    printf("[+] remote_plugin_catalog: all passed\n");
    return 0;
}
