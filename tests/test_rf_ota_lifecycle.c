/*
 * Unit test for RF OTA lifecycle, manifest verification, and no-flash storage policy:
 * 1. Verifies that rf_migrate_legacy_names() purges stale flash copies from /data/harmony
 *    and /cache.
 * 2. Checks that rf_sync can advertise update flags from remote_ui.version
 *    even when no .ota.gz binary is stored on flash.
 * 3. Verifies that fatal errors unlink /tmp/remote_ui.ota.gz, while transient
 *    failures (asleep remote, low battery) preserve it for resume/retry.
 * 4. Verifies manifest verification edge cases (missing, corrupt, HTML, version mismatch,
 *    SHA-256 mismatch, valid).
 * 5. Verifies pre-staged builds purge stale manifest and skip manifest check.
 * 6. Verifies the 2-hour purge also removes the image's channel record.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>
#include <pthread.h>
#include <sys/time.h>

#include "rf_state.h"
#include "rf_proto.h"
#include "rf_api.h"
#include "rf_sync.h"
#include "rf_ota.h"
#define RF_PLUGIN_STUBS_BUSY_ONLY
#include "rf_plugin_stubs.h"
#include "rf_spi.h"
#include "rf_keymap.h"
#include "timezone_db.h"
#include "hub_led.h"
#include "cJSON.h"
#include "tweetnacl.h"
#include "sha256.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s (line %d)\n", msg, __LINE__); } else { printf("  PASS %s\n", msg); } } while (0)

/* Stubs & globals required by rf_ota.c and rf_sync.c */
uint8_t g_tx_seq = 0;
__thread int g_ack_status = 0;
__thread uint8_t g_ack_payload[25] = {0};
static int s_mock_ack_res = 0;
static int s_end_status = -1;

void hub_led_show(int mode) { (void)mode; }
void hub_led_show_failure(void) {}
void hub_led_restore(void) {}
int rf_set_power_mode(uint8_t mode) { (void)mode; return 0; }
int rf_send_frame(rf_frame_t *f) { (void)f; return 0; }
int rf_send_frame_acked(rf_frame_t *f, int timeout_ms) {
    (void)timeout_ms;
    /* s_end_status: the remote takes the whole transfer and answers OTA_END with it */
    if (s_end_status >= 0) {
        memset(g_ack_payload, 0, sizeof(g_ack_payload));
        g_ack_status = f->msg_type == RF_MSG_OTA_END ? s_end_status : 0;
        return 0;
    }
    return s_mock_ack_res;
}
int rf_write_cmd(const uint8_t *cmd, size_t len) { (void)cmd; (void)len; return 0; }
int rf_wake_remote(uint8_t slot, int attempts) { (void)slot; (void)attempts; return 0; }
int rf_send_ota_data(uint8_t slot, uint32_t idx, bool ack, const uint8_t *d, size_t sz) {
    (void)slot; (void)idx; (void)ack; (void)d; (void)sz; return 0;
}
void timezone_get_rf_prefix(const char *posix, char *out_prefix, size_t out_sz) {
    (void)posix;
    if (out_prefix && out_sz > 0) snprintf(out_prefix, out_sz, "UTC");
}
void get_activity_name_by_id(const char *act_id, char *out_name, size_t out_len) {
    (void)act_id;
    if (out_name && out_len > 0) snprintf(out_name, out_len, "Watch TV");
}
void get_current_activity(char *out, size_t outlen) {
    if (out && outlen > 0) snprintf(out, outlen, "1");
}
int is_activity_transitioning(void) { return 0; }
int get_activity_target(char *out, size_t outlen) { if (outlen) out[0] = '\0'; return 0; }
bool rf_blob_busy(void) { return false; }
bool rf_config_push_active(void) { return g_config_push_running; }
bool rf_keymap_volume_device(uint8_t slot, const char *act_id, char *out, size_t out_len) {
    (void)slot; (void)act_id;
    if (out_len) out[0] = '\0';
    return false;
}

static void write_file(const char *path, const char *content) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(content, f);
    fclose(f);
}

/* Manifest written together with a signature by the test release key (seed 1..32, built in
 * with -DOTA_EXTRA_PUBKEY from tests/ota_test_pubkey.txt): the cases below test what
 * rf_ota_verify_manifest checks after the signature. */
static void sign_manifest_with(const unsigned char *seed, const unsigned char *pk, const char *content) {
    unsigned char sk[64];
    memcpy(sk, seed, 32);
    memcpy(sk + 32, pk, 32);
    size_t len = strlen(content);
    unsigned char *sm = malloc(len + 64);
    unsigned long long smlen;
    crypto_sign(sm, &smlen, (const unsigned char *)content, len, sk);
    FILE *f = fopen("/tmp/remote_manifest.json.sig", "w");
    for (int i = 0; i < 64; i++) fprintf(f, "%02x", sm[i]);
    fprintf(f, "\n");
    fclose(f);
    free(sm);
}

static const unsigned char k_test_seed[32] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                               17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32 };
static const unsigned char k_test_pk[32] = { OTA_EXTRA_PUBKEY };

static void write_signed_manifest(const char *content) {
    write_file("/tmp/remote_manifest.json", content);
    sign_manifest_with(k_test_seed, k_test_pk, content);
}

static void sha_hex_of(const char *data, char out[65]) {
    uint8_t d[32];
    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, (const uint8_t *)data, strlen(data));
    sha256_final(d, &c);
    for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

/* The download of 7b: the image's bytes and the signed manifest s_fetch_manifest, as update.sh
 * leaves them. s_fetch_no_shared: what the shared image's fetch returns instead (3: not listed,
 * 1: failed after the manifest came). */
static char s_fetched[256];
static const char *s_fetch_manifest;
static int s_fetch_no_shared;
static bool s_fetch_static_without_manifest;
static int fake_fetch(const char *name, const char *path) {
    strncat(s_fetched, name, sizeof(s_fetched) - strlen(s_fetched) - 2);
    strcat(s_fetched, " ");
    bool is_shared = strcmp(name, RF_OTA_SHARED_IMAGE) == 0;
    if (is_shared && s_fetch_no_shared) {
        if (s_fetch_no_shared != 3 && s_fetch_manifest) write_signed_manifest(s_fetch_manifest);
        return s_fetch_no_shared;
    }
    if (s_fetch_manifest && !(!is_shared && s_fetch_static_without_manifest)) write_signed_manifest(s_fetch_manifest);
    write_file(path, is_shared ? "shared-image-bytes" : "static-image-bytes");
    return 0;
}

static bool s_hub_fetch_cut; /* the image's download ends early: part of the file, and an error */

/* hub_fetch: the manifest with s_fetch_manifest, the image's bytes; the names asked for */
static int fake_hub_fetch(const char *url, const char *path, int timeout_s) {
    (void)timeout_s;
    const char *name = strrchr(url, '/') + 1;
    strncat(s_fetched, name, sizeof(s_fetched) - strlen(s_fetched) - 2);
    strcat(s_fetched, " ");
    if (strcmp(name, "manifest.json") == 0) {
        if (!s_fetch_manifest) return -1;
        write_file(path, s_fetch_manifest);
    } else if (strcmp(name, "manifest.json.sig") != 0) {
        if (!strstr(url, "/bin/arm/")) return -1;
        write_file(path, "image-bytes");
        if (s_hub_fetch_cut) return -1;
    }
    return 0;
}

static void lc_reset(void) {
    s_fetched[0] = '\0';
    s_fetch_manifest = NULL;
    s_fetch_no_shared = 0;
    s_fetch_static_without_manifest = false;
    unlink("/tmp/" RF_OTA_STATIC_IMAGE);
    unlink("/tmp/" RF_OTA_SHARED_IMAGE);
    unlink(RF_OTA_IMAGE_RECORD);
    unlink(RF_OTA_SHARED_IMAGE_RECORD);
    unlink("/tmp/remote_manifest.json");
    unlink("/tmp/remote_manifest.json.sig");
    g_rf_ota.image[0] = '\0';
    g_rf_ota.status_code = 0;
}

int main(void) {
    printf("[*] Starting test_rf_ota_lifecycle...\n");

    /* 1. Verify legacy flash copies purging under mock hardware (/data and /cache) */
    write_file("/data/harmony/remote_ui.ota.gz", "stale_data");
    write_file("/cache/remote_ui.ota.gz", "stale_cache");

    CHECK(access("/data/harmony/remote_ui.ota.gz", F_OK) == 0, "/data/harmony/remote_ui.ota.gz created in mock");
    CHECK(access("/cache/remote_ui.ota.gz", F_OK) == 0, "/cache/remote_ui.ota.gz created in mock");

    rf_migrate_legacy_names();

    CHECK(access("/data/harmony/remote_ui.ota.gz", F_OK) != 0, "legacy remote_ui.ota.gz purged from /data/harmony");
    CHECK(access("/cache/remote_ui.ota.gz", F_OK) != 0, "legacy remote_ui.ota.gz purged from /cache");

    /* 2. Set up paired remote in slot 1 with software version 4.0.0 */
    g_paired_remotes[0].active = true;
    g_paired_remotes[0].model = REMOTE_MODEL_JUNIPER;
    strncpy(g_remote_versions[0].sw_version, "4.0.0", sizeof(g_remote_versions[0].sw_version)); /* 2.4.0 or newer: older remotes are refused (USB once) */

    /* Write remote_ui.version with 4.1.0 */
    write_file("/data/harmony/remote_ui.version", "4.1.0\n");

    /* Verify rf_check_update_flags advertises flag 0x02 even without flash .ota.gz */
    uint8_t flags = rf_check_update_flags(1);
    CHECK((flags & 0x02) != 0, "rf_check_update_flags reports update available (0x02) from remote_ui.version");

    /* 3. Test fatal error cleanup: zero-length file in /tmp */
    unlink("/tmp/remote_ui.ota.gz");
    write_file("/tmp/remote_ui.ota.gz", "");
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) == 0, "empty /tmp/remote_ui.ota.gz created");

    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) != 0, "invalid/empty /tmp/remote_ui.ota.gz unlinked on size error");

    /* 4. Test manifest verification edge cases via rf_ota_verify_manifest */
    uint8_t test_digest[32];
    memset(test_digest, 0x11, sizeof(test_digest));
    char test_sha_hex[65];
    for (int i = 0; i < 32; i++) snprintf(test_sha_hex + (i * 2), 3, "%02x", test_digest[i]);

    char err_buf[128];

    /* Case 4A: Missing manifest */
    unlink("/tmp/remote_manifest.json");
    bool m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails when manifest missing");
    CHECK(strstr(err_buf, "missing or invalid") != NULL, "error message indicates missing or invalid manifest");

    /* Case 4B: Truncated / invalid JSON */
    write_signed_manifest( "{\"version\": \"4.1.0\", \"files\": ");
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails on truncated JSON");
    CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "truncated manifest unlinked");

    /* Case 4C: HTML error page */
    write_signed_manifest( "<html><body>502 Bad Gateway</body></html>");
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails on HTML error page");
    CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "HTML manifest unlinked");

    /* Case 4D: Missing version and file entry */
    write_signed_manifest( "{\"status\": \"ok\"}");
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails when version/files missing");

    /* Case 4E: Version mismatch against Hub (manifest 4.5.0 vs Hub 4.1.0) */
    char bad_ver_json[512];
    snprintf(bad_ver_json, sizeof(bad_ver_json),
             "{\"version\":\"4.5.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}",
             test_sha_hex);
    write_signed_manifest( bad_ver_json);
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails on version mismatch");
    CHECK(strstr(err_buf, "version mismatch") != NULL, "error message indicates version mismatch");

    /* Case 4F: File entry without sha256 */
    write_signed_manifest( "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{}}}");
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails when sha256 missing in file entry");

    /* Case 4G: SHA-256 mismatch */
    char bad_sha_json[512];
    snprintf(bad_sha_json, sizeof(bad_sha_json),
             "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}",
             "0000000000000000000000000000000000000000000000000000000000000000");
    write_signed_manifest( bad_sha_json);
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(!m_res, "rf_ota_verify_manifest fails on SHA-256 mismatch");
    CHECK(strstr(err_buf, "SHA-256 checksum mismatch") != NULL, "error message indicates SHA mismatch");

    /* Case 4I: correct manifest without a signature, or signed with a key that is not a release key */
    {
        char good_unsigned[256];
        snprintf(good_unsigned, sizeof(good_unsigned),
                 "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}", test_sha_hex);
        write_file("/tmp/remote_manifest.json", good_unsigned);
        unlink("/tmp/remote_manifest.json.sig");
        m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
        CHECK(!m_res && strstr(err_buf, "not signed"), "correct manifest without a signature refused");
        CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "unsigned manifest unlinked");
        static const unsigned char other_seed[32] = { 0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
            0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19, 0x70, 0x3b, 0xac, 0x03,
            0x1c, 0xae, 0x7f, 0x60 };
        static const unsigned char other_pk[32] = { 0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
            0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6, 0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68,
            0xf7, 0x07, 0x51, 0x1a };
        write_file("/tmp/remote_manifest.json", good_unsigned);
        sign_manifest_with(other_seed, other_pk, good_unsigned);
        m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
        CHECK(!m_res && strstr(err_buf, "not signed"), "correct manifest signed with another key refused");
        CHECK(access("/tmp/remote_manifest.json.sig", F_OK) != 0, "signature file unlinked");
    }

    /* Case 4H: Valid manifest with matching version and matching SHA-256 */
    char good_json[512];
    snprintf(good_json, sizeof(good_json),
             "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}",
             test_sha_hex);
    write_signed_manifest( good_json);
    m_res = rf_ota_verify_manifest(test_digest, err_buf, sizeof(err_buf));
    CHECK(m_res, "rf_ota_verify_manifest succeeds on matching version and SHA-256");
    CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "manifest unlinked after verification");

    /* 5. Test manifest marker behavior when image is present in /tmp */
    /* Case 5A: Image in /tmp + manifest with version mismatch (9.9.9) */
    write_signed_manifest( "{\"version\":\"9.9.9\"}");
    FILE *f_mismatch = fopen("/tmp/remote_ui.ota.gz", "wb");
    assert(f_mismatch != NULL);
    uint8_t dummy_mismatch[512];
    memset(dummy_mismatch, 0xCD, sizeof(dummy_mismatch));
    fwrite(dummy_mismatch, 1, sizeof(dummy_mismatch), f_mismatch);
    fclose(f_mismatch);

    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) != 0, "image in /tmp unlinked when manifest in /tmp has version mismatch");
    CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "mismatched manifest unlinked");

    /* Case 5B: Image in /tmp + manifest with SHA mismatch */
    write_signed_manifest(
               "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}}");
    FILE *f_shamismatch = fopen("/tmp/remote_ui.ota.gz", "wb");
    assert(f_shamismatch != NULL);
    fwrite(dummy_mismatch, 1, sizeof(dummy_mismatch), f_shamismatch);
    fclose(f_shamismatch);

    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) != 0, "image in /tmp unlinked when manifest in /tmp has SHA mismatch");
    CHECK(access("/tmp/remote_manifest.json", F_OK) != 0, "SHA-mismatched manifest unlinked");

    /* Case 5C: Image in /tmp WITHOUT manifest (staged build via --stage-remote-ota) */
    FILE *f_stage = fopen("/tmp/remote_ui.ota.gz", "wb");
    assert(f_stage != NULL);
    fwrite(dummy_mismatch, 1, sizeof(dummy_mismatch), f_stage);
    fclose(f_stage);
    unlink("/tmp/remote_manifest.json");

    /* Remote asleep: simulate OTA_START ACK timeout (s_mock_ack_res = -1) */
    s_mock_ack_res = -1;
    rf_ota_sender_worker((void *)(uintptr_t)1);

    /* Verify staged image reached OTA_START and was retained on wake timeout */
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) == 0, "/tmp/remote_ui.ota.gz retained when remote asleep");

    /* 6. Test low battery rejection retention */
    s_mock_ack_res = 0;
    g_ack_status = 0x02; /* Remote rejected OTA: Low battery (<40%) */
    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) == 0, "/tmp/remote_ui.ota.gz retained on low battery rejection");

    /* 7. An image older than 2 hours is purged together with its channel record */
    write_file("/tmp/remote_ui.ota.gz", "stale image");
    write_file(RF_OTA_IMAGE_RECORD, "stale record");
    {
        struct timeval old_tv[2];
        gettimeofday(&old_tv[0], NULL);
        old_tv[0].tv_sec -= 3 * 3600;
        old_tv[1] = old_tv[0];
        utimes("/tmp/remote_ui.ota.gz", old_tv);
    }
    s_mock_ack_res = 0;
    g_ack_status = 0;
    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(access("/tmp/remote_ui.ota.gz", F_OK) != 0, "image older than 2 hours purged");
    CHECK(access(RF_OTA_IMAGE_RECORD, F_OK) != 0, "its channel record purged with it");

    /* 7b. Which image goes to the remote: the shared-library one to a remote whose root file system
     * reports the C library the Hub's shared image links, the static one otherwise; an image staged
     * in /tmp before a download; the shared image checked against its own manifest entry and
     * recorded under its own channel record. The download is the fake below (s_fetched lists what
     * was asked for). A remote that does not answer OTA_START keeps an image that passed (asleep). */
    {
        const char *shared = "/tmp/" RF_OTA_SHARED_IMAGE, *stat_img = "/tmp/" RF_OTA_STATIC_IMAGE;
        char sh_static[65], sh_shared[65];
        sha_hex_of("static-image-bytes", sh_static);
        sha_hex_of("shared-image-bytes", sh_shared);
        char both[600], no_shared[400], swapped[600];
        snprintf(both, sizeof(both), "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"},"
                 "\"bin/arm/remote_ui-shared.ota.gz\":{\"sha256\":\"%s\"}}}", sh_static, sh_shared);
        snprintf(no_shared, sizeof(no_shared), "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}",
                 sh_static);
        /* the static entry holds the shared image's digest: only a check against the wrong entry passes */
        snprintf(swapped, sizeof(swapped), "{\"version\":\"4.1.0\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"},"
                 "\"bin/arm/remote_ui-shared.ota.gz\":{\"sha256\":\"%s\"}}}", sh_shared, sh_static);

        uint32_t caps0 = g_remote_versions[0].caps;
        uint8_t libc0 = g_remote_versions[0].libc;
        const char *platform0 = g_rf_image_platform;
        uint8_t image_libc0 = g_rf_image_libc;
        int (*fetch0)(const char *, const char *) = g_rf_ota_fetch;
        g_rf_ota_fetch = fake_fetch;
        s_mock_ack_res = -1; /* the remote does not answer OTA_START: an image that passed is kept */
        g_ack_status = 0;

        /* the rule: a v4-time64 Hub, a remote on the 6.18 kernel whose library is the image's */
        CHECK(rf_shared_image_runs_on("v4-time64", 59, RF_CAP_TIME64_KERNEL, 59), "same library: the shared image");
        CHECK(!rf_shared_image_runs_on("v4-time64", 59, RF_CAP_TIME64_KERNEL, 60), "another uClibc-ng version: static");
        CHECK(!rf_shared_image_runs_on("v4-time64", 59, RF_CAP_TIME64_KERNEL, RF_LIBC_NONE), "no library: static");
        CHECK(!rf_shared_image_runs_on("v4-time64", RF_LIBC_NONE, RF_CAP_TIME64_KERNEL, RF_LIBC_NONE),
              "a Hub without a library id has no shared image");
        CHECK(!rf_shared_image_runs_on("v4", 59, RF_CAP_TIME64_KERNEL, 59), "a v4 Hub has no image for that library");
        CHECK(!rf_shared_image_runs_on("v4-time64", 59, 0, 59), "no 6.18 kernel: static");
        CHECK(RF_LIBC_ID(1, 0, 59) == 59 && RF_LIBC_ID(1, 1, 0) == RF_LIBC_NONE && RF_LIBC_ID(0, 9, 30) == RF_LIBC_NONE,
              "RF_LIBC_ID: uClibc-ng 1.0.N only");

        g_rf_image_platform = "v4-time64";
        g_rf_image_libc = 59;
        g_remote_versions[0].caps = caps0 | RF_CAP_TIME64_KERNEL;
        g_remote_versions[0].libc = 59;
        CHECK(rf_remote_takes_shared_image(1), "slot 1 reports the library: the shared image");
        CHECK(!rf_remote_takes_shared_image(0) && !rf_remote_takes_shared_image(MAX_PAIRED_REMOTES + 1), "no slot: none");
        g_remote_versions[0].libc = 60;
        CHECK(!rf_remote_takes_shared_image(1), "slot 1 reports another library version: the static image");
        g_remote_versions[0].libc = 59;

        /* a. nothing staged, the release has both: the shared image only is fetched, checked
         *    against its own entry, recorded under its own record */
        lc_reset();
        s_fetch_manifest = both;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(strcmp(s_fetched, "remote_ui-shared.ota.gz ") == 0, "a: only the shared image is downloaded");
        CHECK(access(shared, F_OK) == 0, "a: the shared image passed its manifest entry (kept: remote asleep)");
        CHECK(access(RF_OTA_SHARED_IMAGE_RECORD, F_OK) == 0 && access(RF_OTA_IMAGE_RECORD, F_OK) != 0,
              "a: the shared image's channel record, not the static one's");
        CHECK(strcmp(g_rf_ota.image, "shared") == 0, "a: the status names the shared image");

        /* b. the shared image is checked against bin/arm/remote_ui-shared.ota.gz, not the static entry */
        lc_reset();
        s_fetch_manifest = swapped;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(access(shared, F_OK) != 0 && g_rf_ota.status_code == -1, "b: a shared image that matches only the static entry is refused");

        /* c. the release lists no shared image: the static one is fetched and sent */
        lc_reset();
        s_fetch_manifest = no_shared;
        s_fetch_no_shared = 3;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(strcmp(s_fetched, "remote_ui-shared.ota.gz remote_ui.ota.gz ") == 0, "c: no shared image listed: the static one fetched");
        CHECK(access(stat_img, F_OK) == 0 && access(RF_OTA_IMAGE_RECORD, F_OK) == 0, "c: the static image sent and recorded");
        CHECK(strcmp(g_rf_ota.image, "static") == 0, "c: the status names the static image");

        /* d. the shared download fails after its manifest came: that manifest is no check of the
         *    static image (whose fetch here brings none) */
        lc_reset();
        s_fetch_manifest = both;
        s_fetch_no_shared = 1;
        s_fetch_static_without_manifest = true;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(access(stat_img, F_OK) != 0 && g_rf_ota.status_code == -1,
              "d: a manifest left by the failed shared download does not pass the static image");

        /* e. staged images win over a download: the staged static one before the shared download */
        lc_reset();
        s_fetch_manifest = both;
        write_file(stat_img, "static-image-bytes");
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(s_fetched[0] == '\0', "e: a staged static image is sent, nothing downloaded");
        CHECK(access(stat_img, F_OK) == 0 && strcmp(g_rf_ota.image, "static") == 0, "e: the staged static image sent");
        /* both staged: the shared one */
        lc_reset();
        write_file(stat_img, "static-image-bytes");
        write_file(shared, "");
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(s_fetched[0] == '\0' && access(shared, F_OK) != 0 && access(stat_img, F_OK) == 0,
              "e: both staged: the shared one taken (empty: refused), the static one left");

        /* f. a remote without the library: the staged shared image is left alone, the static one fetched */
        lc_reset();
        g_remote_versions[0].libc = RF_LIBC_NONE;
        s_fetch_manifest = both;
        write_file(shared, "shared-image-bytes");
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(strcmp(s_fetched, "remote_ui.ota.gz ") == 0, "f: no library: only the static image is fetched");
        CHECK(access(shared, F_OK) == 0, "f: the staged shared image is not taken");

        /* g. a stale shared image (older than 2 hours) goes even when the static one is sent */
        lc_reset();
        write_file(shared, "shared-image-bytes");
        write_file(stat_img, "static-image-bytes");
        {
            struct timeval old_tv[2];
            gettimeofday(&old_tv[0], NULL);
            old_tv[0].tv_sec -= 3 * 3600;
            old_tv[1] = old_tv[0];
            utimes(shared, old_tv);
        }
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(access(shared, F_OK) != 0, "g: a stale shared image is purged while the static one is sent");

        /* h. the remote cannot install the shared image: the next update sends the static one, and
         *    the one after an update that ended well the shared one again */
        g_remote_versions[0].libc = 59;
        lc_reset();
        s_fetch_manifest = both;
        s_end_status = RF_OTA_INSTALL_FAILED;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(strcmp(s_fetched, "remote_ui-shared.ota.gz ") == 0 && g_rf_ota.status_code == -1, "h: the shared image refused by the remote");
        CHECK(strstr(g_rf_ota.error_msg, "static") != NULL, "h: the error says what the next update sends");
        CHECK(access(shared, F_OK) != 0 && access(RF_OTA_SHARED_IMAGE_RECORD, F_OK) != 0, "h: the refused image goes");
        CHECK(!rf_remote_takes_shared_image(1), "h: no shared image for this slot now");
        /* the slot unpaired: the refusal and the library were the old remote's */
        {
            paired_remote_t pr0 = g_paired_remotes[0];
            remote_version_t v0 = g_remote_versions[0];
            rf_slot_forget(1);
            CHECK(g_remote_versions[0].libc == RF_LIBC_NONE, "h: an unpaired slot has no library");
            g_remote_versions[0].caps = v0.caps;
            g_remote_versions[0].libc = v0.libc;
            CHECK(rf_remote_takes_shared_image(1), "h: the next remote of the slot is not refused the shared image");
            g_paired_remotes[0] = pr0;
            g_remote_versions[0] = v0;
            CHECK(!rf_remote_takes_shared_image(1), "h: (the refusal back for the next case)");
        }
        lc_reset();
        s_fetch_manifest = both;
        s_end_status = 0;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(strcmp(s_fetched, "remote_ui.ota.gz ") == 0 && g_rf_ota.status_code == 2, "h: the next update sends the static image");
        CHECK(rf_remote_takes_shared_image(1), "h: after it the shared image may be sent again");
        /* the static image refused (no room): nothing to remember */
        lc_reset();
        s_fetch_manifest = no_shared;
        s_fetch_no_shared = 3;
        s_end_status = RF_OTA_INSTALL_FAILED;
        rf_ota_sender_worker((void *)(uintptr_t)1);
        CHECK(g_rf_ota.status_code == -1 && rf_remote_takes_shared_image(1), "h: a refused static image does not rule out the shared one");
        s_end_status = -1;
        rf_state_note_shared_refused(0, true);
        rf_state_note_shared_refused(MAX_PAIRED_REMOTES + 1, true);

        /* i. the list of a manifest (the download without update.sh asks for no image it does not name) */
        {
            const char *m = "/tmp/rf_ota_lists_test.json";
            write_file(m, both);
            CHECK(rf_ota_manifest_lists(m, RF_OTA_SHARED_IMAGE) && rf_ota_manifest_lists(m, RF_OTA_STATIC_IMAGE), "i: both listed");
            write_file(m, no_shared);
            CHECK(!rf_ota_manifest_lists(m, RF_OTA_SHARED_IMAGE) && rf_ota_manifest_lists(m, RF_OTA_STATIC_IMAGE), "i: the static one only");
            unlink(m);
            CHECK(!rf_ota_manifest_lists(m, RF_OTA_STATIC_IMAGE), "i: no manifest");

            /* the download itself (no /data/harmony/update.sh here), with a stand-in for hub_fetch */
            int (*hub_fetch0)(const char *, const char *, int) = g_rf_ota_hub_fetch;
            g_rf_ota_hub_fetch = fake_hub_fetch;
            lc_reset();
            s_fetch_manifest = no_shared;
            CHECK(fetch0(RF_OTA_SHARED_IMAGE, shared) == 3, "i: hub_fetch: an image the manifest does not list");
            CHECK(strcmp(s_fetched, "manifest.json manifest.json.sig ") == 0 && access(shared, F_OK) != 0,
                  "i: hub_fetch: that image is not asked for");
            lc_reset();
            s_fetch_manifest = no_shared;
            CHECK(fetch0(RF_OTA_STATIC_IMAGE, stat_img) == 0 && access(stat_img, F_OK) == 0, "i: hub_fetch: a listed image");
            CHECK(strcmp(s_fetched, "manifest.json manifest.json.sig remote_ui.ota.gz ") == 0, "i: hub_fetch: the manifest first");
            lc_reset();
            s_fetch_manifest = both;
            s_hub_fetch_cut = true;
            CHECK(fetch0(RF_OTA_SHARED_IMAGE, shared) == 1 && access(shared, F_OK) != 0, "i: hub_fetch: a cut image goes");
            s_hub_fetch_cut = false;
            lc_reset(); /* no manifest came: that is not "the release has no such image" */
            CHECK(fetch0(RF_OTA_SHARED_IMAGE, shared) == 0, "i: hub_fetch: no manifest is not an unlisted image");
            lc_reset(); /* the same with the manifest of an earlier download left in /tmp */
            write_file("/tmp/remote_manifest.json", no_shared);
            write_file("/tmp/remote_manifest.json.sig", "old");
            CHECK(fetch0(RF_OTA_SHARED_IMAGE, shared) == 0, "i: hub_fetch: an old manifest is not the release's list");
            CHECK(access("/tmp/remote_manifest.json", F_OK) != 0 && access("/tmp/remote_manifest.json.sig", F_OK) != 0,
                  "i: hub_fetch: the old manifest and signature are gone");
            g_rf_ota_hub_fetch = hub_fetch0;
        }

        lc_reset();
        g_rf_ota_fetch = fetch0;
        g_remote_versions[0].caps = caps0;
        g_remote_versions[0].libc = libc0;
        g_rf_image_platform = platform0;
        g_rf_image_libc = image_libc0;
        s_mock_ack_res = 0;
    }

    /* 8. Clean up */
    unlink(RF_OTA_IMAGE_RECORD);
    unlink("/tmp/remote_ui.ota.gz");
    unlink("/tmp/remote_manifest.json");
    unlink("/data/harmony/remote_ui.version");

    if (g_failures) {
        printf("[-] %d tests failed!\n", g_failures);
        return 1;
    }

    printf("[+] All RF OTA lifecycle tests passed successfully!\n");
    return 0;
}
