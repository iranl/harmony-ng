/*
 * Root's SSH authorized_keys from the web UI (payload/source/ssh_keys.c, docs/API.md 11.8,
 * issue #931): the check of a pasted key, its OpenSSH SHA256 fingerprint, the list, add and remove
 * of a file's content (duplicates, the 32-key limit, the last-key and last-Ed25519 guards, lines
 * that are no key kept as they are) and the file write (mode 0600, .ssh created 0700).
 *
 * The keys are public test keys made with ssh-keygen for this test; the fingerprints are the
 * ones ssh-keygen -lf -E sha256 printed for them.
 *
 * Build: gcc -Wall -Wextra -O2 -fsanitize=address -Ipayload/source tests/test_ssh_keys.c \
 *            payload/source/ssh_keys.c payload/source/sha256.c -lpthread
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ssh_keys.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s\n", msg); } else printf("  PASS %s\n", msg); } while (0)

#define ED_B64 "AAAAC3NzaC1lZDI1NTE5AAAAIOlxnKJUyEfORZgIsnWAFutSSY7yDZtKgfWhuslh2NHO"
#define ED_FP "SHA256:/LJM77MPUAkXNWDuX7KyN6HF1UBUxLYxoHqGQ+7ac3I"
#define ED2_LINE "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAID8ANsRz0sa7zp2505InbtKU6qVC2i43tb+QQjGVxM5r second"
#define ED2_FP "SHA256:hQ3AY11Ww5Smq4oIvxEBjpOGI62UgrEqOSFCzaiwDss"
#define RSA_B64 "AAAAB3NzaC1yc2EAAAADAQABAAABAQDrCAwYoqBlTcDhOipl8nyaT685+m4v8PDYt5efhayrvSsd9gNpBNN4F6Qhd/QU5AbSMvtyG1m2ldiHgdY7LXqTYqHxJHesQTM5IAfXxE2uP2IUMopbyA1B2+7AzuXMnXGU3Lct3tYJzj79S7ryQ1lo7x459o2FR9x/JYZYZbfkhcWxU0MoTL28G3LYm0h+QgzajOJ0ZNMXGei42Wm2LOmHtIxKc3ZUG0LBSFRY1pajgMGJWlBYB/l1bqVmj+W1/8yo5gBT0/nGOM0sOcRNYvoN2E4ZatolgdwouI/P/N6Bb5c2tbcbVr3RCqSzkCZaynrn5zyrabqScg/sfIYdSaRn"
#define RSA_LINE "ssh-rsa " RSA_B64 " test-rsab2048"
#define RSA_FP "SHA256:dnaJYb2Yqi+oLvYPuXOLK++FXDYbONMOrQQ3wc5JNCI"
#define RSA1024_LINE "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAgQCmPf27lKmBP4Djlm11YV7TxKzTejsH2gFTu9uhqiyPKpcIt6qxLC9dRN3ow3LZL3hEtBBxSbTDDUBdPu9r3/PpcrWLkELCZnS6qW/9w1ExJdfrfvvzwZPjkbuPqQZNSR20ndyUXJFKFMgcETmBwt+SGByYv2xx7dT+nhAuEtcjFQ== test-rsab1024"
#define P256_LINE "ecdsa-sha2-nistp256 AAAAE2VjZHNhLXNoYTItbmlzdHAyNTYAAAAIbmlzdHAyNTYAAABBBCFPjp/cRX88uOc9epOZoPph3Fdyanpqd/tdQTPdtMCPkwVzAHTYYnY91+xOpCSslaOCsB7GU9a0LttH6B/fD2I= test-ecdsab256"
#define P256_FP "SHA256:xvRJLYZcku0eYgoROzP4xrEB/fNRgfhC2vcr1VREji8"
#define P384_LINE "ecdsa-sha2-nistp384 AAAAE2VjZHNhLXNoYTItbmlzdHAzODQAAAAIbmlzdHAzODQAAABhBKXKCVnIxgAQm1wILvcWaqNy1R1DpJeO/eoMHh7XrvH60rgofmwtTpYQ//PODexCu/fMZVxtUBIIJD1Vj+9WiwaJL/uO/Uvg4PrPZStY5zTMWvkYDmwLrgCMJ4/ksMp4Lw== test-ecdsab384"
#define P384_FP "SHA256:5YlRaxZPiXg3g2eKb+u84JzQRjdPc565gDYkeYymLrA"
#define P521_LINE "ecdsa-sha2-nistp521 AAAAE2VjZHNhLXNoYTItbmlzdHA1MjEAAAAIbmlzdHA1MjEAAACFBAHUCt5I78fV+5JcFO/gV64kRwuLzy8fSvwHm8HF4mDtofB88SdfQauLI7OuoxYQNzq6BY7uCAXZHE+uHdNCgN5BRgGFhZ4+SGulRSvhkSkHCxRPQYbUXkIRfWLbuPvrf/zN9bwuykKdSnk8UcbjoYWt+mKZQz5qSWsQvxQzQuVzs4wkvQ== test-ecdsab521"
#define P521_FP "SHA256:fKXxwjYPxgYTl1RU3Mnqf9ZXz0v9peBD0Y1Pcl78B+Y"

static char g_canon[SSH_KEY_LINE_MAX + 2];

static int validate(const char *text, struct ssh_key_entry *e) {
    struct ssh_key_entry tmp;
    return ssh_key_validate_new(text, e ? e : &tmp, g_canon, sizeof(g_canon));
}

static void accepts(const char *line, const char *type, const char *fp, const char *comment) {
    struct ssh_key_entry e;
    char msg[160];
    int rc = validate(line, &e);
    snprintf(msg, sizeof(msg), "%s is taken with fingerprint %s", type, fp);
    CHECK(rc == SSH_KEY_OK && strcmp(e.type, type) == 0 && strcmp(e.fingerprint, fp) == 0 &&
          strcmp(e.comment, comment) == 0, msg);
}

static void refuses(const char *text, int want, const char *what) {
    char msg[160];
    snprintf(msg, sizeof(msg), "refused (%d): %s", want, what);
    CHECK(validate(text, NULL) == want, msg);
}

/* An Ed25519 key line with a made-up public key (only the structure counts here) */
static void synthetic_ed25519(int n, char *out, size_t size) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned char blob[51] = {0, 0, 0, 11, 's', 's', 'h', '-', 'e', 'd', '2', '5', '5', '1', '9', 0, 0, 0, 32};
    for (int i = 0; i < 32; i++) blob[19 + i] = (unsigned char)(n * 7 + i);
    char b64[80];
    size_t o = 0;
    for (size_t i = 0; i < sizeof(blob); i += 3) {
        unsigned v = ((unsigned)blob[i] << 16) | ((unsigned)blob[i + 1] << 8) | blob[i + 2];
        b64[o++] = tbl[(v >> 18) & 63];
        b64[o++] = tbl[(v >> 12) & 63];
        b64[o++] = tbl[(v >> 6) & 63];
        b64[o++] = tbl[v & 63];
    }
    b64[o] = '\0';
    snprintf(out, size, "ssh-ed25519 %s key-%d", b64, n);
}

static void test_validate(void) {
    printf("[validate and fingerprint]\n");
    accepts("ssh-ed25519 " ED_B64 " test-ed25519", "ssh-ed25519", ED_FP, "test-ed25519");
    accepts(RSA_LINE, "ssh-rsa", RSA_FP, "test-rsab2048");
    accepts(P256_LINE, "ecdsa-sha2-nistp256", P256_FP, "test-ecdsab256");
    accepts(P384_LINE, "ecdsa-sha2-nistp384", P384_FP, "test-ecdsab384");
    accepts(P521_LINE, "ecdsa-sha2-nistp521", P521_FP, "test-ecdsab521");
    accepts("ssh-ed25519 " ED_B64, "ssh-ed25519", ED_FP, "");

    struct ssh_key_entry e;
    CHECK(validate("ssh-ed25519 " ED_B64, &e) == SSH_KEY_OK && e.usable, "a new Ed25519 key is usable");
    CHECK(validate(RSA_LINE, &e) == SSH_KEY_OK && !e.usable, "a new RSA key is not");
    int rc = validate("  ssh-ed25519   " ED_B64 "   me@laptop work  \r\n", &e);
    CHECK(rc == SSH_KEY_OK && strcmp(g_canon, "ssh-ed25519 " ED_B64 " me@laptop work") == 0,
          "blanks at the ends and one CRLF are taken off; the comment keeps its inner blanks");

    refuses("", SSH_KEY_ERR_EMPTY, "empty");
    refuses("   \n", SSH_KEY_ERR_EMPTY, "blank");
    refuses("ssh-ed25519 " ED_B64 " a\nssh-ed25519 " ED_B64 " b", SSH_KEY_ERR_MULTILINE, "two lines");
    refuses("ssh-ed25519 " ED_B64 "\n\n", SSH_KEY_ERR_MULTILINE, "two line breaks");
    refuses("ssh-ed25519\t" ED_B64, SSH_KEY_ERR_CONTROL, "a tab");
    refuses("ssh-ed25519 " ED_B64 " a\x01" "b", SSH_KEY_ERR_CONTROL, "a control character in the comment");
    refuses("ssh-ed25519 " ED_B64 " caf\xc3\xa9", SSH_KEY_ERR_CONTROL, "non-ASCII in the comment");
    refuses("from=\"10.0.0.1\" ssh-ed25519 " ED_B64, SSH_KEY_ERR_OPTIONS, "from= option");
    refuses("command=\"/bin/sh\" ssh-ed25519 " ED_B64, SSH_KEY_ERR_OPTIONS, "command= option");
    refuses("no-pty ssh-ed25519 " ED_B64, SSH_KEY_ERR_OPTIONS, "option word without =");
    refuses("ssh-dss AAAAB3NzaC1kc3M=", SSH_KEY_ERR_TYPE, "DSA");
    refuses("sk-ssh-ed25519@openssh.com " ED_B64, SSH_KEY_ERR_TYPE, "security key type (listed, never added)");
    refuses("ssh-rsa " ED_B64, SSH_KEY_ERR_BLOB, "type word and blob type differ");
    refuses("ssh-ed25519", SSH_KEY_ERR_BLOB, "no key data");
    refuses("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOlxnKJUyEfORZgIsnWAFutSSY7yDZtKgfWhuslh2NH*", SSH_KEY_ERR_BASE64, "not base64");
    refuses("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOlxnKJUyEfORZgIsnWAFutSSY7yDZtKgfWhuslh2NH", SSH_KEY_ERR_BASE64, "base64 length");
    refuses("ssh-ed25519 AAAA=AAA", SSH_KEY_ERR_BASE64, "padding inside");
    refuses("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOlxnKJUyEfORZgIsnWAFutSSY7yDZtKgfWhuslh", SSH_KEY_ERR_BLOB, "cut key");
    refuses("ssh-ed25519 " ED_B64 "AAAA", SSH_KEY_ERR_BLOB, "bytes after the key");
    refuses(RSA1024_LINE, SSH_KEY_ERR_WEAK, "RSA 1024 bits");

    char longc[SSH_KEY_COMMENT_MAX + 128];
    snprintf(longc, sizeof(longc), "ssh-ed25519 %s ", ED_B64);
    size_t l = strlen(longc);
    memset(longc + l, 'c', SSH_KEY_COMMENT_MAX);
    longc[l + SSH_KEY_COMMENT_MAX] = '\0';
    refuses(longc, SSH_KEY_ERR_COMMENT, "comment of 256 bytes");

    char *huge = malloc(SSH_KEY_LINE_MAX + 100);
    snprintf(huge, SSH_KEY_LINE_MAX + 100, "ssh-ed25519 %s ", ED_B64);
    l = strlen(huge);
    memset(huge + l, 'x', SSH_KEY_LINE_MAX + 98 - l);
    huge[SSH_KEY_LINE_MAX + 98] = '\0';
    refuses(huge, SSH_KEY_ERR_TOO_LONG, "line over 4096 bytes");
    free(huge);

    char fp[SSH_KEY_FP_MAX];
    ssh_key_fingerprint((const unsigned char *)"", 0, fp);
    CHECK(strcmp(fp, "SHA256:47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU") == 0,
          "fingerprint of no bytes: unpadded base64 of SHA-256");
}

static void test_parse_line(void) {
    printf("[file lines]\n");
    struct ssh_key_entry e;
    const char *opt = "no-pty,from=\"10.0.0.1 10.0.0.2\",command=\"echo \\\"hi\\\"\" ssh-ed25519 " ED_B64 " with options\r";
    CHECK(ssh_key_parse_line(opt, strlen(opt), &e) == 0 && e.has_options && strcmp(e.fingerprint, ED_FP) == 0 &&
          strcmp(e.comment, "with options") == 0, "a line with quoted options is listed, flagged");
    const char *odd = "ssh-ed25519 " ED_B64 " caf\xc3\xa9\x01";
    CHECK(ssh_key_parse_line(odd, strlen(odd), &e) == 0 && strcmp(e.comment, "caf???") == 0,
          "bytes outside printable ASCII in a comment are shown as ?");
    CHECK(ssh_key_parse_line("# ssh-ed25519 " ED_B64, 14 + strlen(ED_B64), &e) != 0, "a comment line is no key");
    CHECK(ssh_key_parse_line("garbage here", 12, &e) != 0, "garbage is no key");
    CHECK(ssh_key_parse_line("ssh-rsa " ED_B64, 8 + strlen(ED_B64), &e) != 0, "a type mismatch is no key");
}

/* The lines of tests/test_ssh_ed25519_checks.py (CASES), for usable: the Hub's SSH server (Dropbear)
 * logs in with the Ed25519 key of a "yes" file only */
#define TB "AAAAC3NzaC1lZDI1NTE5AAAAIAiiACbtw7zFBaJ9uICKf3GGoYrHCkZPnK1d7B0o4saR"
#define TED "ssh-ed25519 " TB " owner@pc"
#define TRSA "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQDGuardProbeKeyForTheTestOnly owner@pc"
static void test_dropbear_lines(void) {
    printf("[lines the server takes]\n");
    static const struct { const char *label, *text; int yes; } cases[] = {
        {"plain", TED "\n", 1},
        {"no comment", "ssh-ed25519 " TB "\n", 1},
        {"no newline at the end", TED, 1},
        {"CRLF line ends", TED "\r\n", 1},
        {"options in front", "no-pty,command=\"a b\" " TED "\n", 1},
        {"blanks, then options", "  no-pty " TED "\n", 1},
        {"tab after the options", "no-pty\t" TED "\n", 1},
        {"RSA line, then Ed25519 line", TRSA "\n" TED "\n", 1},
        {"ssh-rsa in the Ed25519 key's comment", TED " replaces ssh-rsa key\n", 1},
        {"empty file", "", 0},
        {"RSA only", TRSA "\n", 0},
        {"commented out", TRSA "\n# " TED "\n", 0},
        {"commented out after a blank and a tab", TRSA "\n \t# " TED "\n", 0},
        {"the word in an RSA key's comment", "ssh-rsa AAAAB3Nfake replaces ssh-ed25519 key of old pc\n", 0},
        {"RSA key with a whole Ed25519 key as its comment",
         "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQDGuardProbeKeyForTheTestOnly " TED "\n", 0},
        {"RSA line and Ed25519 line joined", TRSA " " TED "\n", 0},
        {"RSA line and Ed25519 line joined, no blank", TRSA TED "\n", 0},
        {"key cut after the prefix", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI owner@pc\n", 0},
        {"cut key, then a whole one", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI " TED "\n", 0},
        {"blob one character too long", "ssh-ed25519 " TB "A owner@pc\n", 0},
        {"blanks in front, no options", "  " TED "\n", 0},
        {"tab between type and blob", "ssh-ed25519\t" TB " owner@pc\n", 0},
        {"two blanks after the options", "no-pty  " TED "\n", 0},
        {"another key type as first word", "ssh-rsa " TED "\n", 0},
        {"ECDSA type as first word", "ecdsa-sha2-nistp256 " TED "\n", 0},
        {"type twice", "ssh-ed25519 " TED "\n", 0},
        {"FIDO key with an Ed25519 key as comment",
         "sk-ssh-ed25519@openssh.com AAAAGnNrLXNzaC1lZDI1NTE5QG9wZW5zc2guY29t " TED "\n", 0},
        /* found with Dropbear built as build_minimal_dropbear.sh does (PR #1087 review) */
        {"key cut at a multiple of 4", "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAiiACbtw7zFBaJ9 owner@pc\n", 0},
        {"two blanks between type and blob", "ssh-ed25519  " TB " owner@pc\n", 0},
        {"characters after the key data", "ssh-ed25519 " TB "xy owner@pc\n", 0},
        {"from= (an option Dropbear does not know)", "from=\"10.0.0.1\" " TED "\n", 0},
        {"blanks before the type, then options", "  no-pty  " TED "\n", 0},
        /* compared with Dropbear 2026.94 (PR #1087 review) */
        {"a blank between escaped quotes", "command=\"echo \\\"x y\\\"\" " TED "\n", 0},
        {"command= twice", "command=\"a\",command=\"b\" " TED "\n", 0},
        {"permitopen= (its value is not checked here)", "permitopen=\"nowhere\" " TED "\n", 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct ssh_key_entry keys[8];
        int n = ssh_keys_list_content(cases[i].text, keys, 8);
        int yes = 0;
        for (int k = 0; k < n && k < 8; k++) yes |= keys[k].usable;
        char msg[160];
        snprintf(msg, sizeof(msg), "%s: %s", cases[i].label, cases[i].yes ? "usable" : "not usable");
        CHECK(yes == cases[i].yes, msg);
    }

    char *longl = malloc(3200);
    snprintf(longl, 3200, "%s ", TED);
    size_t ll = strlen(longl);
    memset(longl + ll, 'x', 3000 - ll);
    longl[3000] = '\0';
    struct ssh_key_entry le;
    CHECK(ssh_key_parse_line(longl, 3000, &le) == 0 && le.usable, "a line of 3000 bytes: usable");
    longl[3000] = 'x';
    longl[3001] = '\0';
    CHECK(ssh_key_parse_line(longl, 3001, &le) == 0 && !le.usable, "a line of 3001 bytes: not usable");
    free(longl);

    /* the same key on a line the server skips: added on a line it takes, then one key */
    static const char *const skipped[] = {
        "from=\"10.0.0.0/8\" ssh-ed25519 " ED_B64 "\n", "ssh-ed25519  " ED_B64 "\n", "ssh-ed25519\t" ED_B64 "\n",
    };
    for (size_t i = 0; i < 3; i++) {
        char *fixed = NULL, *none = NULL;
        struct ssh_key_entry k[2];
        int r = ssh_keys_add_content(skipped[i], "ssh-ed25519 " ED_B64 " me", &fixed);
        CHECK(r == SSH_KEY_OK && fixed && ssh_keys_list_content(fixed, k, 2) == 1 && k[0].usable,
              "a key on a skipped line can be added again and is usable");
        CHECK(fixed && ssh_keys_add_content(fixed, "ssh-ed25519 " ED_B64, &none) == SSH_KEY_ERR_DUPLICATE && !none,
              "then it is a duplicate");
        free(fixed);
    }

    char *out = NULL;
    const char *bad = "ssh-ed25519\t" ED_B64 " bad\n" ED2_LINE "\n";
    CHECK(ssh_keys_remove_content(bad, ED2_FP, &out, NULL) == SSH_KEY_ERR_LAST_ED25519 && !out,
          "the last usable key stays when only a line the server refuses would be left");
    CHECK(ssh_keys_add_content("ssh-ed25519\t" ED_B64 " bad\n", RSA_LINE, &out) == SSH_KEY_ERR_ED25519_FIRST && !out,
          "an RSA key next to a line the server refuses: Ed25519 first");
    /* Dropbear logs in with a good permitopen= line, which counts as not usable here */
    CHECK(ssh_keys_remove_content("permitopen=\"1.2.3.4:22\" ssh-ed25519 " ED_B64 "\n" RSA_LINE "\n", ED_FP, &out, NULL)
              == SSH_KEY_ERR_LAST_ED25519 && !out, "an Ed25519 key with permitopen= stays next to an RSA key only");
    const char *twice = "ssh-ed25519 " ED_B64 " a\n" ED2_LINE "\nssh-ed25519 " ED_B64 " a again\n";
    struct ssh_key_entry keys[4];
    CHECK(ssh_keys_list_content(twice, keys, 4) == 2 && strcmp(keys[0].fingerprint, ED_FP) == 0 &&
              strcmp(keys[1].fingerprint, ED2_FP) == 0, "a key on two lines is listed once");
    int rc = ssh_keys_remove_content(twice, ED_FP, &out, NULL);
    CHECK(rc == SSH_KEY_OK && out && strcmp(out, ED2_LINE "\n") == 0, "and removed with both lines");
    free(out);
}

static void test_content(void) {
    printf("[list, add, remove]\n");
    const char *file = "# keys\nssh-ed25519 " ED_B64 " first\nnot a key line\n" RSA_LINE;
    struct ssh_key_entry keys[4];
    CHECK(ssh_keys_list_content(file, keys, 4) == 2 && strcmp(keys[0].fingerprint, ED_FP) == 0 &&
          strcmp(keys[1].fingerprint, RSA_FP) == 0, "two keys listed, the other lines skipped");

    char *out = NULL;
    int rc = ssh_keys_add_content(file, ED2_LINE, &out);
    CHECK(rc == SSH_KEY_OK && out && strcmp(out + strlen(file), "\n" ED2_LINE "\n") == 0 &&
          strncmp(out, file, strlen(file)) == 0, "add keeps every line and appends the key after a line break");
    free(out);
    out = NULL;
    CHECK(ssh_keys_add_content(file, "ssh-ed25519 " ED_B64 " other comment", &out) == SSH_KEY_ERR_DUPLICATE && !out,
          "the same key with another comment is a duplicate");
    rc = ssh_keys_add_content("", ED2_LINE, &out);
    CHECK(rc == SSH_KEY_OK && strcmp(out, ED2_LINE "\n") == 0, "add to an empty file");
    free(out);
    /* The first key ends the password login and Dropbear takes Ed25519 only: no RSA/ECDSA first */
    out = NULL;
    CHECK(ssh_keys_add_content("", RSA_LINE, &out) == SSH_KEY_ERR_ED25519_FIRST && !out,
          "an RSA key into an empty file is refused (it would lock the Hub)");
    CHECK(ssh_keys_add_content("# only a comment\n" RSA_LINE "\n", P256_LINE, &out) == SSH_KEY_ERR_ED25519_FIRST && !out,
          "an ECDSA key next to an RSA key only is refused");
    CHECK(ssh_key_result_http_status(SSH_KEY_ERR_ED25519_FIRST) == 409, "the refusal is a 409");
    rc = ssh_keys_add_content("ssh-ed25519 " ED_B64 " first\n", P256_LINE, &out);
    CHECK(rc == SSH_KEY_OK && out, "an ECDSA key next to an Ed25519 key is added");
    free(out);

    char *full = calloc(1, SSH_KEYS_MAX * 160);
    char line[160];
    for (int i = 0; i < SSH_KEYS_MAX; i++) {
        synthetic_ed25519(i, line, sizeof(line));
        strcat(full, line);
        strcat(full, "\n");
    }
    CHECK(ssh_keys_list_content(full, NULL, 0) == SSH_KEYS_MAX, "32 made-up keys listed");
    out = NULL;
    CHECK(ssh_keys_add_content(full, ED2_LINE, &out) == SSH_KEY_ERR_FULL && !out, "a 33rd key is refused");
    free(full);

    struct ssh_key_entry gone;
    out = NULL;
    rc = ssh_keys_remove_content(file, RSA_FP, &out, &gone);
    CHECK(rc == SSH_KEY_OK && strcmp(out, "# keys\nssh-ed25519 " ED_B64 " first\nnot a key line\n") == 0 &&
          strcmp(gone.type, "ssh-rsa") == 0, "remove takes out only that key's line");
    free(out);
    out = NULL;
    CHECK(ssh_keys_remove_content(file, ED_FP, &out, NULL) == SSH_KEY_ERR_LAST_ED25519 && !out,
          "the last Ed25519 key stays while an RSA key is left");
    CHECK(ssh_keys_remove_content("ssh-ed25519 " ED_B64 "\n", ED_FP, &out, NULL) == SSH_KEY_ERR_LAST,
          "the last key stays");
    CHECK(ssh_keys_remove_content(file, ED2_FP, &out, NULL) == SSH_KEY_ERR_NOT_FOUND, "unknown fingerprint");
    CHECK(ssh_keys_remove_content(file, "", &out, NULL) == SSH_KEY_ERR_NOT_FOUND, "empty fingerprint");
    const char *dup = "ssh-ed25519 " ED_B64 " a\n" ED2_LINE "\nssh-ed25519 " ED_B64 " b\n";
    rc = ssh_keys_remove_content(dup, ED_FP, &out, NULL);
    CHECK(rc == SSH_KEY_OK && strcmp(out, ED2_LINE "\n") == 0, "every line of the key goes");
    free(out);
}

static void test_file(void) {
    printf("[file]\n");
    char dir[] = "/tmp/test_ssh_keys_XXXXXX";
    if (!mkdtemp(dir)) {
        CHECK(0, "temporary directory");
        return;
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/home/.ssh/authorized_keys", dir);
    setenv("HARMONY_AUTHORIZED_KEYS", path, 1);
    char got[256];
    CHECK(strcmp(ssh_keys_path(got, sizeof(got)), path) == 0, "HARMONY_AUTHORIZED_KEYS names the file");

    int count = -1;
    CHECK(ssh_keys_list_file(path, NULL, 0, &count) == SSH_KEY_OK && count == 0, "no file: no keys");
    struct ssh_key_entry e;
    CHECK(ssh_keys_add_file(path, "ssh-ed25519 " ED_B64 " first\n", &e) == SSH_KEY_OK && strcmp(e.fingerprint, ED_FP) == 0,
          "first key added, home and .ssh created");
    struct stat st;
    char sshdir[256];
    snprintf(sshdir, sizeof(sshdir), "%s/home/.ssh", dir);
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600, "authorized_keys has mode 0600");
    CHECK(stat(sshdir, &st) == 0 && (st.st_mode & 0777) == 0700, ".ssh has mode 0700");
    CHECK(ssh_keys_add_file(path, ED2_LINE, NULL) == SSH_KEY_OK, "second key added");
    CHECK(ssh_keys_add_file(path, ED2_LINE, NULL) == SSH_KEY_ERR_DUPLICATE, "the second key again is a duplicate");
    chmod(path, 0644);
    char home[256];
    snprintf(home, sizeof(home), "%s/home", dir);
    chmod(sshdir, 0775);
    chmod(home, 0777);
    CHECK(ssh_keys_remove_file(path, ED_FP, &e) == SSH_KEY_OK && strcmp(e.comment, "first") == 0, "first key removed");
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600, "a rewrite makes the mode 0600 again");
    CHECK(stat(sshdir, &st) == 0 && (st.st_mode & 0777) == 0700, "and .ssh 0700 again (Dropbear refuses a group-writable one)");
    CHECK(stat(home, &st) == 0 && (st.st_mode & 0777) == 0755, "the home loses group and other write");
    CHECK(ssh_keys_remove_file(path, ED2_FP, NULL) == SSH_KEY_ERR_LAST, "the only key left is not removed");
    char *content = NULL;
    CHECK(ssh_keys_read_file(path, &content) == SSH_KEY_OK && strcmp(content, ED2_LINE "\n") == 0, "the file holds the second key");
    free(content);

    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    CHECK(system(cmd) == 0, "clean up");
}

int main(void) {
    test_validate();
    test_parse_line();
    test_dropbear_lines();
    test_content();
    test_file();
    if (g_failures) {
        printf("test_ssh_keys: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_ssh_keys: all passed\n");
    return 0;
}
