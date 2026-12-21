/* The update channel and the development keys (ota_channel.h, ota_verify.c).
 *
 * Built twice by tests/suite.d/37-dev-ota.sh with -DTEST_HARNESS and the test release key
 * (-DOTA_EXTRA_PUBKEY, tests/ota_test_pubkey.txt, seed 1..32):
 *   with the test development key (-DOTA_EXTRA_DEV_PUBKEY, tests/ota_test_dev_pubkey.txt, seed
 *   33..64): run with no argument;
 *   without it: run with "nodev" (a firmware without a development channel refuses every
 *   dev-signed manifest).
 * Checks the channel values, the offer rule, and which manifest each channel accepts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ota_verify.h"
#include "ota_channel.h"
#include "tweetnacl.h"

static int failed;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failed++; } } while (0)

static void unhex(const char *h, unsigned char *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (unsigned char)v;
    }
}

static char g_dir[] = "/tmp/ota_channel_testXXXXXX";
static char g_mpath[256], g_spath[256];

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    fputs(text, f);
    fclose(f);
}

/* the key pair of a seed: TweetNaCl derives it from randombytes, which ota_verify.c supplies, so
 * sk is built by hand: seed || public key */
static void key_from_seed(int first, const char *pub_hex, unsigned char sk[64]) {
    for (int i = 0; i < 32; i++) sk[i] = (unsigned char)(first + i);
    unhex(pub_hex, sk + 32, 32);
}

static void sign_manifest(const unsigned char sk[64], const char *text) {
    size_t len = strlen(text);
    write_text(g_mpath, text);
    unsigned char *sm = malloc(len + 64);
    unsigned long long smlen;
    crypto_sign(sm, &smlen, (const unsigned char *)text, len, sk);
    FILE *f = fopen(g_spath, "w");
    for (int i = 0; i < 64; i++) fprintf(f, "%02x", sm[i]);
    fprintf(f, "\n");
    fclose(f);
    free(sm);
}

/* 1 when the manifest just signed installs on channel value chv; *klass gets the class */
static int accepted(const char *chv, int *klass, char *err, size_t errsz) {
    ota_channel_t ch;
    ota_channel_parse(chv, &ch);
    int k = 0;
    char *m = ota_load_signed_manifest_class(g_mpath, g_spath, &ch, &k, err, errsz);
    if (klass) *klass = k;
    free(m);
    return m != NULL;
}

static void parse_cases(void) {
    printf("[-] Channel values\n");
    ota_channel_t ch;
    CHECK(ota_channel_parse(NULL, &ch) == 0 && ch.kind == OTA_CH_STABLE && strcmp(ch.value, "stable") == 0, "absent = stable");
    CHECK(ota_channel_parse("  \n", &ch) == 0 && ch.kind == OTA_CH_STABLE, "blank = stable");
    CHECK(ota_channel_parse("beta\n", &ch) == 0 && ch.kind == OTA_CH_BETA && strcmp(ch.value, "beta") == 0, "beta");
    CHECK(ota_channel_parse(" nightly\r\n", &ch) == 0 && ch.kind == OTA_CH_NIGHTLY, "nightly, blanks around it ignored");
    CHECK(ota_channel_parse("pr:317", &ch) == 0 && ch.kind == OTA_CH_PR && ch.pr == 317 && strcmp(ch.value, "pr:317") == 0, "pr:317");
    CHECK(ota_channel_parse("pr:999999", &ch) == 0 && ch.pr == 999999, "pr:999999 (the largest)");
    CHECK(ota_channel_parse("pr: 317", &ch) != 0 && ch.kind == OTA_CH_STABLE, "pr: 317 (blank inside) is not a channel: stable");
    CHECK(ota_channel_parse("pr:0317", &ch) != 0 && ch.kind == OTA_CH_STABLE, "pr:0317 (leading zero) refused");
    CHECK(ota_channel_parse("pr:0", &ch) != 0, "pr:0 refused");
    CHECK(ota_channel_parse("pr:1000000", &ch) != 0, "pr:1000000 refused");
    CHECK(ota_channel_parse("pr:3e2", &ch) != 0, "pr:3e2 refused");
    CHECK(ota_channel_parse("pr:", &ch) != 0, "pr: without a number refused");
    CHECK(ota_channel_parse("branch:feat-dev-ota", &ch) == 0 && ch.kind == OTA_CH_BRANCH &&
          strcmp(ch.branch, "feat-dev-ota") == 0 && strcmp(ch.value, "branch:feat-dev-ota") == 0, "branch:feat-dev-ota");
    CHECK(ota_channel_parse("branch:v3.1.x", &ch) == 0, "branch:v3.1.x");
    CHECK(ota_channel_parse("branch:feat/x", &ch) != 0, "branch with / refused (the folder name has -)");
    CHECK(ota_channel_parse("branch:../ota4", &ch) != 0, "branch:../ota4 refused");
    CHECK(ota_channel_parse("branch:a..b", &ch) != 0, "branch with .. refused");
    CHECK(ota_channel_parse("branch:-x", &ch) != 0, "branch starting with - refused");
    CHECK(ota_channel_parse("branch:", &ch) != 0, "empty branch refused");
    char longb[80] = "branch:";
    memset(longb + 7, 'a', 65);
    longb[72] = '\0';
    CHECK(ota_channel_parse(longb, &ch) != 0, "branch name of 65 characters refused");
    CHECK(ota_channel_parse("Nightly", &ch) != 0 && ch.kind == OTA_CH_STABLE, "Nightly (case) is not a channel");
    CHECK(ota_channel_parse("dev", &ch) != 0 && ch.kind == OTA_CH_STABLE, "an unknown value is stable");

    char url[256];
    ota_channel_parse("pr:42", &ch);
    ota_channel_dev_url(&ch, url, sizeof(url));
    CHECK(strcmp(url, HARMONY_OTA_DEV_URL "/pr/42") == 0, "pr:42 folder");
    ota_channel_parse("nightly", &ch);
    ota_channel_dev_url(&ch, url, sizeof(url));
    CHECK(strcmp(url, HARMONY_OTA_DEV_URL "/nightly") == 0, "nightly folder");
    ota_channel_parse("branch:fix-x", &ch);
    ota_channel_dev_url(&ch, url, sizeof(url));
    CHECK(strcmp(url, HARMONY_OTA_DEV_URL "/branch/fix-x") == 0, "branch folder");
    ota_channel_parse("beta", &ch);
    ota_channel_dev_url(&ch, url, sizeof(url));
    CHECK(url[0] == '\0', "beta has no development folder");
}

static void version_cases(void) {
    printf("[-] Versions and the offer rule\n");
    char b[48];
    CHECK(ota_version_fields("4.0.0") == 3 && ota_version_fields("v4.0.0.57") == 4, "fields counted");
    CHECK(ota_version_fields("4.0.") == 0 && ota_version_fields("4..0") == 0 && ota_version_fields("4.0-rc1") == 0, "not plain versions");
    ota_version_base("4.0.0.57", b, sizeof(b));
    CHECK(strcmp(b, "4.0.0") == 0, "base of 4.0.0.57 is 4.0.0");
    ota_version_base("4.1", b, sizeof(b));
    CHECK(strcmp(b, "4.1") == 0, "base of 4.1 is 4.1");
    CHECK(ota_offer_rule("4.0.0", "4.0.0.57", OTA_CH_NIGHTLY, 0) == OTA_OFFER_NEWER, "release to a dev build: newer");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.0.58", OTA_CH_PR, 0) == OTA_OFFER_NEWER, "dev to a newer dev build: newer");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.1", OTA_CH_STABLE, 0) == OTA_OFFER_NEWER, "dev to the next release: newer");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.0", OTA_CH_STABLE, 0) == OTA_OFFER_RETURN, "back to stable: the release of the base");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.0", OTA_CH_BETA, 0) == OTA_OFFER_RETURN, "back to beta: the release of the base");
    CHECK(ota_offer_rule("4.0.1.57", "4.0.0", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "an older release than the base: never");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.0", OTA_CH_NIGHTLY, 0) == OTA_OFFER_NO, "the release on a dev channel: not newer");
    CHECK(ota_offer_rule("4.0.1", "4.0.0", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "a release Hub never goes back");
    CHECK(ota_offer_rule("4.0.0", "4.0.0", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "the same release: no");
    /* no way back yet: a development build on stable or beta, nothing offered (the pre-release case) */
    CHECK(ota_offer_rule("4.1.0.57", "4.0.5", OTA_CH_STABLE, 0) == OTA_OFFER_NO &&
          ota_no_way_back("4.1.0.57", OTA_CH_STABLE, 0), "4.1.0.57 on stable, stable holds 4.0.5: no way back, said so");
    CHECK(ota_no_way_back("4.1.0.57", OTA_CH_BETA, 0), "on beta, nothing offered: said so");
    CHECK(!ota_no_way_back("4.1.0.57", OTA_CH_STABLE, 1), "something offered: not said");
    CHECK(!ota_no_way_back("4.0.5", OTA_CH_STABLE, 0), "a release installed: up to date");
    CHECK(!ota_no_way_back("4.1.0.57", OTA_CH_NIGHTLY, 0), "on a development channel: not said");
    {
        char m[384];
        ota_no_way_back_message("v4.1.0.57", OTA_CH_STABLE, m, sizeof(m));
        CHECK(strstr(m, "v4.1.0.57 is a development build") && strstr(m, "v4.1.0 or newer") && strstr(m, "Beta channel") &&
              strstr(m, "release bundle") && !strstr(m, "up to date"), "stable: names the base, the Beta channel and the release bundle");
        ota_no_way_back_message("4.1.0.57", OTA_CH_BETA, m, sizeof(m));
        CHECK(strstr(m, "Beta channel has no release of v4.1.0") && strstr(m, "release bundle"), "beta: names the release bundle");
    }
    CHECK(ota_offer_rule("4.0.0.58", "4.0.0.57", OTA_CH_NIGHTLY, 0) == OTA_OFFER_NO, "an older dev build: no");
    CHECK(ota_offer_rule("4.0.0.58", "4.0.0.57", OTA_CH_PR, 1) == OTA_OFFER_SWITCH, "an older dev build right after the change: yes");
    CHECK(ota_offer_rule("4.0.2", "4.0.0.57", OTA_CH_PR, 1) == OTA_OFFER_SWITCH, "a dev build older than the release, after the change: yes");
    CHECK(ota_offer_rule("4.0.0.57", "4.0.0.57", OTA_CH_PR, 1) == OTA_OFFER_NO, "the same build after the change: no");
    CHECK(ota_offer_rule("4.0.0.58", "4.0.0.57", OTA_CH_STABLE, 1) == OTA_OFFER_NO, "the marker counts on dev channels only");
    CHECK(ota_offer_rule("4.0.0.58", "4.0.0.57.1", OTA_CH_NIGHTLY, 0) == OTA_OFFER_NO, "five fields older: no");
    /* a host build's own releases of a version (PLATFORM_OTA_REVISION): x.y.z-N */
    CHECK(ota_version_fields("4.0.1-2") == 3 && ota_version_fields("v4.0.1-12") == 3 && ota_version_revision("4.0.1-12") == 12 &&
          ota_version_revision("4.0.1") == 0, "a revision: not a field, read");
    CHECK(ota_version_fields("4.0.1-") == 0 && ota_version_fields("4.0.1-0") == 0 && ota_version_fields("4.0.1-02") == 0 &&
          ota_version_fields("4.0.1-2a") == 0 && ota_version_fields("4.0-2") == 0 && ota_version_fields("4.0.0.57-2") == 0 &&
          ota_version_fields("4.0.1-2-3") == 0 && ota_version_fields("-2") == 0, "a revision only on x.y.z, digits, not 0");
    ota_version_base("4.0.1-2", b, sizeof(b));
    CHECK(strcmp(b, "4.0.1") == 0, "base of 4.0.1-2 is 4.0.1");
    CHECK(ota_version_compare("4.0.1-1", "4.0.1") > 0 && ota_version_compare("4.0.1-2", "4.0.1-10") < 0 &&
          ota_version_compare("4.0.2", "4.0.1-9") > 0 && ota_version_compare("v4.0.1-3", "4.0.1-3") == 0, "the revision after the version");
    CHECK(ota_offer_rule("4.0.1-1", "4.0.1-2", OTA_CH_STABLE, 0) == OTA_OFFER_NEWER, "the next revision: newer");
    CHECK(ota_offer_rule("4.0.1-2", "4.0.1-1", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "an older revision: no");
    CHECK(ota_offer_rule("4.0.1-2", "4.0.1-2", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "the same revision: no");
    CHECK(ota_offer_rule("4.0.1-9", "4.0.2-1", OTA_CH_BETA, 0) == OTA_OFFER_NEWER, "the next version: newer");
    CHECK(ota_offer_rule("4.0.2-1", "4.0.1-9", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "an older version, a higher revision: no");
    CHECK(ota_offer_rule("4.0.1", "4.0.1-1", OTA_CH_STABLE, 0) == OTA_OFFER_NEWER &&
          ota_offer_rule("4.0.1-1", "4.0.1", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "no revision is before the first");
    CHECK(ota_offer_rule("4.0.1-1", "4.0.1-rc2", OTA_CH_STABLE, 0) == OTA_OFFER_NO, "not a revision: never offered");
    CHECK(strcmp(HARMONY_OTA_VERSION, HARMONY_VERSION) == 0, "a Hub compares its version alone");
}

static void marker_cases(void) {
    printf("[-] One-shot marker of a channel change\n");
    char cpath[256], spath[256];
    snprintf(cpath, sizeof(cpath), "%s/update_channel", g_dir);
    snprintf(spath, sizeof(spath), "%s/update_channel_switch", g_dir);
    setenv("HARMONY_TEST_UPDATE_CHANNEL", cpath, 1);
    setenv("HARMONY_TEST_UPDATE_CHANNEL_SWITCH", spath, 1);
    ota_channel_t ch;
    write_text(cpath, "pr:317\n");
    ota_channel_read(&ch);
    CHECK(ch.kind == OTA_CH_PR && ch.pr == 317, "the channel file is read");
    unlink(spath);
    CHECK(!ota_channel_switch_matches(&ch), "no marker: no match");
    write_text(spath, "pr:317\n");
    CHECK(ota_channel_switch_matches(&ch), "the marker names the channel: match");
    write_text(spath, "pr:318\n");
    CHECK(!ota_channel_switch_matches(&ch), "a marker of another channel: no match");
    write_text(cpath, "stable\n");
    write_text(spath, "stable\n");
    ota_channel_read(&ch);
    CHECK(!ota_channel_switch_matches(&ch), "the marker never counts on stable");
    write_text(cpath, "pr: 317\n");
    ota_channel_read(&ch);
    CHECK(ch.kind == OTA_CH_STABLE, "a file with a blank inside the value is the stable channel");
    unlink(cpath);
    unlink(spath);
}

#define REL_PUB "79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664"
#define DEV_PUB "e7f162a10bec559afea195e4dce84b69568d5d2cb0963eb446c0685e2b17f2f0"

static void accept_cases(int has_dev_key) {
    unsigned char rel[64], dev[64], other[64];
    key_from_seed(1, REL_PUB, rel);
    key_from_seed(33, DEV_PUB, dev);
    unhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", other, 32);
    unhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", other + 32, 32);
    char err[160];
    int k = 0;

    printf("[-] Release key\n");
    sign_manifest(rel, "{\"version\":\"4.0.0\",\"files\":{}}");
    CHECK(accepted("stable", &k, err, sizeof(err)) && k == OTA_CLASS_RELEASE, "release on stable");
    CHECK(accepted("beta", NULL, err, sizeof(err)), "release on beta");
    CHECK(accepted("nightly", NULL, err, sizeof(err)), "release on nightly (a dev Hub can always go back)");
    CHECK(accepted("pr:317", NULL, err, sizeof(err)), "release on pr:317");
    sign_manifest(rel, "{\"version\":\"4.0.0\",\"platform\":\"v4\",\"files\":{}}");
    CHECK(accepted("stable", NULL, err, sizeof(err)), "release with platform v4");
    sign_manifest(rel, "{\"version\":\"3.1.2\",\"platform\":\"v3\",\"files\":{}}");
    CHECK(!accepted("stable", NULL, err, sizeof(err)) && strstr(err, "another system"), "release of the v3 system refused");
    sign_manifest(rel, "{\"version\":\"4.0.0\",\"platform\":4,\"files\":{}}");
    CHECK(!accepted("stable", NULL, err, sizeof(err)), "platform that is not a string refused");
    /* the crossing to v4-time64 (HARMONY_OTA_CROSS_PLATFORM): only a Hub package with both system images */
    const char *k6 = "\"kernel6/harmony-hub-flash.uImage\":{},\"kernel6/harmony-hub-rootfs.sqfs\":{}";
    char cross[512];
    snprintf(cross, sizeof(cross), "{\"version\":\"4.1.0\",\"platform\":\"v4-time64\",\"files\":{\"hub_ota.tar.gz\":{},%s}}", k6);
    sign_manifest(rel, cross);
    CHECK(accepted("stable", NULL, err, sizeof(err)), "v4-time64 package with its kernel and root file system (the crossing)");
    sign_manifest(rel, "{\"version\":\"4.1.0\",\"platform\":\"v4-time64\",\"files\":{\"hub_ota.tar.gz\":{},\"kernel6/harmony-hub-flash.uImage\":{}}}");
    CHECK(!accepted("stable", NULL, err, sizeof(err)) && strstr(err, "another system"), "v4-time64 package without its root file system refused");
    sign_manifest(rel, "{\"version\":\"4.1.0\",\"platform\":\"v4-time64\",\"files\":{\"hub_ota.tar.gz\":{},\"kernel6/harmony-hub-rootfs.sqfs\":{}}}");
    CHECK(!accepted("stable", NULL, err, sizeof(err)) && strstr(err, "another system"), "v4-time64 package without its kernel refused");
    sign_manifest(rel, "{\"version\":\"4.1.0\",\"platform\":\"v4-time64\",\"files\":{\"hub_ota.tar.gz\":{}}}");
    CHECK(!accepted("stable", NULL, err, sizeof(err)), "v4-time64 package without system images refused");
    snprintf(cross, sizeof(cross), "{\"version\":\"4.1.0\",\"platform\":\"v4-time64\",\"files\":{%s}}", k6);
    sign_manifest(rel, cross);
    CHECK(!accepted("stable", NULL, err, sizeof(err)), "v4-time64 system images without the Hub package refused");
    snprintf(cross, sizeof(cross), "{\"version\":\"4.1.0\",\"platform\":\"v5\",\"files\":{\"hub_ota.tar.gz\":{},%s}}", k6);
    sign_manifest(rel, cross);
    CHECK(!accepted("stable", NULL, err, sizeof(err)), "another platform with system images still refused");
    sign_manifest(rel, "{\"version\":\"4.0.0.57\",\"platform\":\"v4\",\"dev\":{\"channel\":\"nightly\"},\"files\":{}}");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)) && strstr(err, "development build object"), "release-signed dev object refused");

    printf("[-] Development key\n");
    const char *dev_nightly = "{\"version\":\"4.0.0.57\",\"platform\":\"v4\",\"dev\":{\"channel\":\"nightly\",\"kind\":\"nightly\"},\"files\":{}}";
    sign_manifest(dev, dev_nightly);
    if (!has_dev_key) {
        CHECK(!accepted("nightly", NULL, err, sizeof(err)) && strstr(err, "release key"), "no development key built in: refused on nightly");
        CHECK(ota_dev_key_count() == 0 && ota_dev_keys_built_in() == 0, "no development key counted");
        return;
    }
    CHECK(ota_dev_key_count() == ota_dev_keys_built_in() && ota_dev_key_count() >= 1,
          "development key count matches between C and header");
    CHECK(accepted("nightly", &k, err, sizeof(err)) && k == OTA_CLASS_DEV, "nightly build on nightly");
    CHECK(!accepted("stable", NULL, err, sizeof(err)) && strstr(err, "refused on the stable channel"), "dev build refused on stable");
    CHECK(!accepted("beta", NULL, err, sizeof(err)), "dev build refused on beta");
    CHECK(!accepted("pr:317", NULL, err, sizeof(err)) && strstr(err, "another channel"), "nightly build refused on pr:317");
    CHECK(!accepted("pr: 317", NULL, err, sizeof(err)), "nightly build refused on a channel file that is not valid");
    sign_manifest(dev, "{\"version\":\"4.0.0.58\",\"platform\":\"v4\",\"dev\":{\"channel\":\"pr:317\"},\"files\":{}}");
    CHECK(accepted("pr:317", NULL, err, sizeof(err)), "pr:317 build on pr:317");
    CHECK(!accepted("pr:318", NULL, err, sizeof(err)), "pr:317 build refused on pr:318");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)), "pr:317 build refused on nightly");
    sign_manifest(dev, "{\"version\":\"4.0.0.58\",\"platform\":\"v4\",\"dev\":{\"channel\":317,\"kind\":\"pr\",\"pr\":317},\"files\":{}}");
    CHECK(!accepted("pr:317", NULL, err, sizeof(err)), "dev.channel as a number refused (only the string binds)");
    sign_manifest(dev, "{\"version\":\"4.0.0.58\",\"platform\":\"v4\",\"dev\":{\"channel\":\"pr:317 \"},\"files\":{}}");
    CHECK(!accepted("pr:317", NULL, err, sizeof(err)), "dev.channel with a blank refused (byte for byte)");
    sign_manifest(dev, "{\"version\":\"4.0.0.59\",\"platform\":\"v4\",\"dev\":{\"channel\":\"branch:fix-x\"},\"files\":{}}");
    CHECK(accepted("branch:fix-x", NULL, err, sizeof(err)), "branch build on its branch");
    CHECK(!accepted("branch:fix-y", NULL, err, sizeof(err)), "branch build refused on another branch");
    sign_manifest(dev, "{\"version\":\"4.0.0.57\",\"dev\":{\"channel\":\"nightly\"},\"files\":{}}");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)) && strstr(err, "without a platform"), "dev build without a platform refused");
    sign_manifest(dev, "{\"version\":\"3.1.1.57\",\"platform\":\"v3\",\"dev\":{\"channel\":\"nightly\"},\"files\":{}}");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)) && strstr(err, "another system"), "dev build of the v3 system refused, whatever its version");
    sign_manifest(dev, "{\"version\":\"4.0.0.57\",\"platform\":\"v4\",\"files\":{}}");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)), "dev-signed manifest without a dev object refused");
    sign_manifest(dev, "[\"4.0.0.57\"]");
    CHECK(!accepted("nightly", NULL, err, sizeof(err)), "dev-signed array refused");

    printf("[-] Other keys\n");
    sign_manifest(other, dev_nightly);
    CHECK(!accepted("nightly", NULL, err, sizeof(err)) && strstr(err, "release key"), "another key refused on nightly");
    sign_manifest(dev, dev_nightly);
    unsigned char sig[64];
    {
        FILE *f = fopen(g_spath, "r");
        char hex[200] = "";
        if (fgets(hex, sizeof(hex), f)) ota_parse_sig_hex(hex, sig);
        fclose(f);
    }
    CHECK(ota_signature_class((const unsigned char *)dev_nightly, strlen(dev_nightly), sig) == OTA_CLASS_DEV, "class of a dev signature");
    CHECK(!ota_verify_signature((const unsigned char *)dev_nightly, strlen(dev_nightly), sig), "a dev signature is no release signature");
}

int main(int argc, char **argv) {
    int has_dev_key = !(argc > 1 && strcmp(argv[1], "nodev") == 0);
    if (!mkdtemp(g_dir)) return 1;
    snprintf(g_mpath, sizeof(g_mpath), "%s/manifest.json", g_dir);
    snprintf(g_spath, sizeof(g_spath), "%s/manifest.json.sig", g_dir);
    parse_cases();
    version_cases();
    marker_cases();
    accept_cases(has_dev_key);
    unlink(g_mpath);
    unlink(g_spath);
    rmdir(g_dir);
    if (failed) {
        printf("%d check(s) failed\n", failed);
        return 1;
    }
    printf("All ota_channel checks passed\n");
    return 0;
}
