/* The sealed backup (payload/source/backup_seal.c): PBKDF2-HMAC-SHA256 against RFC 7914's vectors,
 * one sealed file against the one Python's cryptography makes (the same header, PBKDF2 and
 * AES-256-GCM: what a computer or the browser reads), wrong passphrases and changed bytes refused.
 * Built against the host BearSSL (tests/build_bearssl_host.sh). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "backup_seal.h"

static int failures;
#define CHECK(c, name) do { if (c) printf("  PASS %s\n", name); else { printf("  FAIL %s\n", name); failures++; } } while (0)

static void hex(const char *s, uint8_t *out, size_t *len)
{
    size_t n = strlen(s) / 2;
    for (size_t i = 0; i < n; i++) sscanf(s + 2 * i, "%2hhx", &out[i]);
    *len = n;
}

int main(void)
{
    uint8_t dk[64], want[512];
    size_t wl;
    seal_pbkdf2_sha256("passwd", 6, (const uint8_t *)"salt", 4, 1, dk, 64);
    hex("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
        "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783", want, &wl);
    CHECK(memcmp(dk, want, 64) == 0, "PBKDF2-HMAC-SHA256: RFC 7914, 1 round, 64 bytes");
    seal_pbkdf2_sha256("Password", 8, (const uint8_t *)"NaCl", 4, 80000, dk, 64);
    hex("4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
        "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d", want, &wl);
    CHECK(memcmp(dk, want, 64) == 0, "PBKDF2-HMAC-SHA256: RFC 7914, 80000 rounds");

    /* AESGCM(pbkdf2('correct horse', salt 00..0f, 1000)).encrypt(nonce 64..6f, b'{"version":1}', header) */
    uint8_t salt_nonce[28];
    for (int i = 0; i < 16; i++) salt_nonce[i] = (uint8_t)i;
    for (int i = 0; i < 12; i++) salt_nonce[16 + i] = (uint8_t)(100 + i);
    const char *plain = "{\"version\":1}";
    uint8_t *sealed = NULL, *opened = NULL;
    size_t sl = 0, ol = 0;
    int rc = seal_buffer("correct horse", 13, (const uint8_t *)plain, strlen(plain), 1000, salt_nonce, &sealed, &sl);
    hex("484e4742414b3100000003e8000102030405060708090a0b0c0d0e0f6465666768696a6b6c6d6e6f"
        "c4728554aba34264bf82d6c843bf3b790d7e34ca1024577942139175e1", want, &wl);
    CHECK(rc == SEAL_OK && sl == wl && memcmp(sealed, want, wl) == 0, "sealed as Python's cryptography seals it");

    rc = seal_open("correct horse", 13, want, wl, &opened, &ol);
    CHECK(rc == SEAL_OK && ol == strlen(plain) && strcmp((char *)opened, plain) == 0, "opened again");
    free(opened);
    CHECK(seal_open("correct horsE", 13, want, wl, &opened, &ol) == SEAL_WRONG_PASS && !opened, "wrong passphrase refused");
    want[45] ^= 1;
    CHECK(seal_open("correct horse", 13, want, wl, &opened, &ol) == SEAL_WRONG_PASS, "a changed byte refused");
    want[45] ^= 1;
    want[20] ^= 1;   /* the salt, in the header */
    CHECK(seal_open("correct horse", 13, want, wl, &opened, &ol) == SEAL_WRONG_PASS, "a changed header refused");
    want[20] ^= 1;
    want[9] = 0xff;  /* iterations far past the limit */
    CHECK(seal_open("correct horse", 13, want, wl, &opened, &ol) == SEAL_BAD_FORMAT, "too many rounds refused");
    CHECK(seal_open("x", 1, (const uint8_t *)"{\"devices\":[]}", 14, &opened, &ol) == SEAL_BAD_FORMAT,
          "a plain file is not a sealed one");
    free(sealed);

    /* random salt and nonce: two seals differ, both open */
    uint8_t *a = NULL, *b = NULL;
    size_t al, bl;
    seal_buffer("passphrase", 10, (const uint8_t *)plain, strlen(plain), 10, NULL, &a, &al);
    seal_buffer("passphrase", 10, (const uint8_t *)plain, strlen(plain), 10, NULL, &b, &bl);
    CHECK(a && b && al == bl && memcmp(a + 12, b + 12, 28) != 0, "a new salt and nonce each time");
    CHECK(seal_open("passphrase", 10, b, bl, &opened, &ol) == SEAL_OK && strcmp((char *)opened, plain) == 0,
          "a random seal opens");
    free(opened);
    free(a);
    free(b);
    printf(failures ? "test_backup_seal: %d FAILED\n" : "test_backup_seal: all passed\n", failures);
    return failures != 0;
}
