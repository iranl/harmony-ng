/* hub_rf and the development builds: the full version an RF update sent (a remote reports three
 * fields), the image offered to a remote, the source of the remote image on each channel, and
 * the remote image manifest on a development channel. Built by tests/suite.d/37-dev-ota.sh with
 * the test release and development keys; runs under the mock hardware library (/data moved). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>
#include <pthread.h>

#include "rf_state.h"
#include "rf_proto.h"
#include "rf_api.h"
#include "rf_sync.h"
#include "rf_ota.h"
#include "rf_spi.h"
#define RF_PLUGIN_STUBS_BUSY_ONLY
#include "rf_plugin_stubs.h"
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

void hub_led_show(int mode) { (void)mode; }
void hub_led_show_failure(void) {}
void hub_led_restore(void) {}
int rf_set_power_mode(uint8_t mode) { (void)mode; return 0; }
int rf_send_frame(rf_frame_t *f) { (void)f; return 0; }
int rf_send_frame_acked(rf_frame_t *f, int timeout_ms) {
    (void)f; (void)timeout_ms;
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
static const unsigned char k_dev_seed[32] = { 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
                                              49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64 };
static const unsigned char k_dev_pk[32] = { OTA_EXTRA_DEV_PUBKEY };


#include "ota_source.h"

static void set_versions(const char *hub, const char *report, const char *sent) {
    write_file("/data/harmony/remote_ui.version", hub);
    strncpy(g_remote_versions[0].sw_version, report, sizeof(g_remote_versions[0].sw_version) - 1);
    snprintf(g_remote_versions[0].ota_sent, sizeof(g_remote_versions[0].ota_sent), "%s", sent);
    rf_sync_cache_invalidate();
    (void)rf_check_update_flags(1);
}

static void manifest_for(const unsigned char *seed, const unsigned char *pk, const char *text) {
    write_file("/tmp/remote_manifest.json", text);
    sign_manifest_with(seed, pk, text);
}

int main(void) {
    printf("[*] Starting test_rf_ota_dev...\n");
    g_paired_remotes[0].active = true;
    g_paired_remotes[0].model = REMOTE_MODEL_JUNIPER;

    printf("[-] The version the RF update sent\n");
    set_versions("4.0.0.57\n", "4.0.0", "");
    rf_state_note_ota_sent(1, "4.0.0.57");
    CHECK(strcmp(rf_state_remote_version_full(1), "4.0.0.57") == 0, "report 4.0.0 after sending 4.0.0.57: the remote runs 4.0.0.57");
    g_remote_versions[0].ota_sent[0] = '\0';
    rf_state_load_version_file(1);
    CHECK(strcmp(g_remote_versions[0].ota_sent, "4.0.0.57") == 0, "kept in remote_slot1_version.json and read back");
    strncpy(g_remote_versions[0].sw_version, "4.0.1", sizeof(g_remote_versions[0].sw_version) - 1);
    CHECK(strcmp(rf_state_remote_version_full(1), "4.0.1") == 0, "another report: the report counts");
    strncpy(g_remote_versions[0].sw_version, "4.0.0", sizeof(g_remote_versions[0].sw_version) - 1);
    rf_state_note_ota_sent(1, "4.0;rm");
    CHECK(g_remote_versions[0].ota_sent[0] == '\0', "a version with other characters is not kept");

    printf("[-] Offered to the remote (newer; differs when a side is a development build)\n");
    set_versions("4.0.0.58\n", "4.0.0", "4.0.0.57");
    CHECK(rf_remote_ota_available(1) && (rf_check_update_flags(1) & 0x02), "Hub 4.0.0.58, remote 4.0.0.57: offered");
    set_versions("4.0.0.57\n", "4.0.0", "4.0.0.57");
    CHECK(!rf_remote_ota_available(1) && !(rf_check_update_flags(1) & 0x02), "the same development build: not offered again");
    set_versions("4.0.0\n", "4.0.0", "4.0.0.57");
    CHECK(rf_remote_ota_available(1), "Hub back on 4.0.0, remote 4.0.0.57: the release image is offered");
    set_versions("4.0.0.57\n", "4.0.0", "");
    CHECK(rf_remote_ota_available(1), "Hub 4.0.0.57, remote on the release 4.0.0: offered");
    set_versions("4.0.1\n", "4.0.0", "");
    CHECK(rf_remote_ota_available(1), "releases: a newer image is offered");
    set_versions("4.0.0\n", "4.0.0", "");
    CHECK(!rf_remote_ota_available(1), "releases: the same image is not offered");
    set_versions("4.0.0\n", "4.0.1", "");
    CHECK(!rf_remote_ota_available(1), "releases: an older image is not offered");
    /* a remote_ui older than 2.4.0 installs only "elite_ui" from the package: not offered, and
       an update started anyway stops before any transfer with the USB way */
    set_versions("4.0.1\n", "2.3.0", "");
    CHECK(!rf_remote_ota_available(1) && rf_remote_needs_usb_update(1), "a 2.3.0 remote: not offered, USB once");
    rf_ota_sender_worker((void *)(uintptr_t)1);
    CHECK(g_rf_ota.status_code == -1 && strstr(g_rf_ota.error_msg, "over USB") != NULL,
          "a 2.3.0 remote: an RF update ends at once naming USB");
    set_versions("4.0.1\n", "2.4.0", "");
    CHECK(rf_remote_ota_available(1) && !rf_remote_needs_usb_update(1), "a 2.4.0 remote: offered over RF");
    set_versions("4.0.1\n", "unknown", "");
    CHECK(!rf_remote_needs_usb_update(1), "an unknown version is not refused for it");

    printf("[-] The source of the remote image\n");
    char repo[256];
    unlink("/data/harmony/update_channel");
    write_file("/data/harmony/update_state.conf", "source=" HARMONY_OTA_DEV_URL "/pr/317\nchannel=pr:317\n");
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(strcmp(repo, HARMONY_OTA_DEFAULT_URL) == 0, "stable: a source left in the development branch is not used");
    write_file("/data/harmony/update_channel", "pr:317\n");
    write_file("/data/harmony/update_state.conf", "source=https://example.org/mirror\n");
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(strcmp(repo, HARMONY_OTA_DEV_URL "/pr/317") == 0, "pr:317: always the build's folder");
    write_file("/data/harmony/update_channel", "nightly\n");
    get_ota_repo_source(repo, sizeof(repo));
    CHECK(strcmp(repo, HARMONY_OTA_DEV_URL "/nightly") == 0, "nightly: the nightly folder");

    printf("[-] Remote image manifests on a development channel\n");
    uint8_t digest[32];
    memset(digest, 0x22, sizeof(digest));
    char sha[65];
    for (int i = 0; i < 32; i++) snprintf(sha + 2 * i, 3, "%02x", digest[i]);
    char text[512];
    char err[128];
    write_file("/data/harmony/remote_ui.version", "4.0.0.58\n");
    snprintf(text, sizeof(text), "{\"version\":\"4.0.0.58\",\"platform\":\"v4\",\"dev\":{\"channel\":\"pr:317\"},"
             "\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}", sha);
    write_file("/data/harmony/update_channel", "pr:317\n");
    manifest_for(k_dev_seed, k_dev_pk, text);
    CHECK(rf_ota_verify_manifest(digest, err, sizeof(err)), "pr:317 image on pr:317");
    write_file("/data/harmony/update_channel", "pr:318\n");
    manifest_for(k_dev_seed, k_dev_pk, text);
    CHECK(!rf_ota_verify_manifest(digest, err, sizeof(err)), "pr:317 image refused on pr:318");
    unlink("/data/harmony/update_channel");
    manifest_for(k_dev_seed, k_dev_pk, text);
    CHECK(!rf_ota_verify_manifest(digest, err, sizeof(err)), "development image refused on stable");
    write_file("/data/harmony/remote_ui.version", "4.0.0\n");
    snprintf(text, sizeof(text), "{\"version\":\"4.0.0\",\"platform\":\"v4\",\"files\":{\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}", sha);
    write_file("/data/harmony/update_channel", "nightly\n");
    manifest_for(k_test_seed, k_test_pk, text);
    CHECK(rf_ota_verify_manifest(digest, err, sizeof(err)), "release image on a development channel");
    /* the crossing release (v4-time64 with its system images): hub_util takes it for the Hub
     * package, but its remote image is for the other platform */
    unlink("/data/harmony/update_channel");
    snprintf(text, sizeof(text), "{\"version\":\"4.0.0\",\"platform\":\"v4-time64\",\"files\":{\"hub_ota.tar.gz\":{},"
             "\"kernel6/harmony-hub-flash.uImage\":{},\"kernel6/harmony-hub-rootfs.sqfs\":{},"
             "\"bin/arm/remote_ui.ota.gz\":{\"sha256\":\"%s\"}}}", sha);
    manifest_for(k_test_seed, k_test_pk, text);
    CHECK(!rf_ota_verify_manifest(digest, err, sizeof(err)) && strstr(err, "another platform"),
          "the remote image of a crossing (v4-time64) release refused");

    printf("[-] A remote image kept in /tmp after a transfer that can be resumed\n");
    {
        const char *img = "/tmp/devota_test_image.gz", *rec = "/tmp/devota_test_image.channel";
        uint8_t d[32];
        char why[200];
        unlink(rec);
        write_file(img, "image of pr:317");
        FILE *fi = fopen(img, "rb");
        sha256_ctx_t c;
        sha256_init(&c);
        uint8_t b[64];
        size_t n = fread(b, 1, sizeof(b), fi);
        fclose(fi);
        sha256_update(&c, b, n);
        sha256_final(d, &c);
        write_file("/data/harmony/update_channel", "pr:317\n");
        CHECK(!rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "pr:317, no record: fetched and checked again");
        rf_ota_record_image_channel(rec, d);
        CHECK(rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "checked for pr:317, still on pr:317: sent");
        unlink("/data/harmony/update_channel");
        CHECK(!rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "checked for pr:317, the Hub back on stable: not sent");
        write_file("/data/harmony/update_channel", "pr:318\n");
        CHECK(!rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "checked for pr:317, the Hub on pr:318: not sent");
        write_file("/data/harmony/update_channel", "beta\n");
        CHECK(!rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "checked for pr:317, the Hub on beta: not sent");
        write_file(img, "another image, staged by hand");
        CHECK(rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "beta: an image the record is not about (staged by hand) is sent");
        unlink("/data/harmony/update_channel");
        CHECK(rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "stable: an image staged by hand is sent");
        unlink(rec);
        CHECK(rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "stable, no record at all: sent");
        write_file("/data/harmony/update_channel", "nightly\n");
        CHECK(!rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "nightly: an image with no record is not sent");
        unlink(img);
        CHECK(rf_ota_retained_image_usable(img, rec, why, sizeof(why)), "no image: nothing to refuse");
        unlink(rec);
    }

    unlink("/data/harmony/update_channel");
    unlink("/data/harmony/update_state.conf");
    unlink("/data/harmony/remote_slot1_version.json");
    if (g_failures) {
        printf("[-] %d RF OTA development check(s) failed\n", g_failures);
        return 1;
    }
    printf("[+] All RF OTA development checks passed\n");
    return 0;
}
