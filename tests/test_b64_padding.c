/*
 * b64_encode() (http_util.c) pads with '=' when the input length is not a multiple of 3. It
 * used to write 'A' instead: the padding checks compared the read index with len + 1 and len,
 * which it never passes. The OIDC client secret (HTTP Basic) and the btstack keys in the
 * backup are encoded with it. A bundle exported before the fix decodes to 1 or 2 zero bytes too
 * many, which btstack_tlv_unpad() takes off the BTstack key file again, so the restored file is
 * the exported one.
 *
 * Build: gcc -Wall -O2 -fsanitize=address -Ipayload/source tests/test_b64_padding.c \
 *            payload/source/http_util.c payload/source/cJSON.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "http_util.h"

static int g_failures;
#define CHECK(cond, msg) do { if (!(cond)) { g_failures++; printf("  FAIL %s\n", msg); } else printf("  PASS %s\n", msg); } while (0)

/* RFC 4648 section 10 test vectors, and the decode of each gives the input back */
static void vector(const char *in, const char *want) {
    char *out = b64_encode((const unsigned char *)in, strlen(in));
    char msg[96];
    snprintf(msg, sizeof(msg), "\"%s\" -> \"%s\"", in, want);
    CHECK(out && strcmp(out, want) == 0, msg);
    size_t n = 0;
    unsigned char *back = out ? b64_decode(out, &n) : NULL;
    snprintf(msg, sizeof(msg), "\"%s\" decodes back", want);
    CHECK(back && n == strlen(in) && memcmp(back, in, n) == 0, msg);
    free(back);
    free(out);
}

/* A BTstack TLV file: the header, then one entry with a value of vlen bytes */
static size_t tlv_file(unsigned char *out, size_t vlen) {
    memcpy(out, "BTstack", 8);
    const unsigned char entry[8] = {0x11, 0x22, 0x33, 0x44, 0, 0, 0, (unsigned char)vlen};
    memcpy(out + 8, entry, 8);
    for (size_t i = 0; i < vlen; i++) out[16 + i] = (unsigned char)(0xa0 + i);
    return 16 + vlen;
}

/* What a bundle exported before the fix holds: the base64 with 'A' where '=' belongs */
static unsigned char *decode_old_export(const unsigned char *in, size_t len, size_t *n) {
    char *b64 = b64_encode(in, len);
    for (char *c = b64; c && *c; c++)
        if (*c == '=') *c = 'A';
    unsigned char *raw = b64 ? b64_decode(b64, n) : NULL;
    free(b64);
    return raw;
}

static void unpad(void) {
    printf("[-] btstack_tlv_unpad\n");
    unsigned char file[64], *raw;
    size_t n;
    for (size_t vlen = 3; vlen <= 5; vlen++) {
        size_t len = tlv_file(file, vlen);
        char msg[96];
        raw = decode_old_export(file, len, &n);
        size_t extra = (3 - len % 3) % 3;
        snprintf(msg, sizeof(msg), "a %zu-byte key file from an old bundle: %zu zero byte(s) too many, taken off",
                 len, extra);
        CHECK(raw && n == len + extra && btstack_tlv_unpad(raw, n) == len && memcmp(raw, file, len) == 0, msg);
        free(raw);
        char *b64 = b64_encode(file, len);
        raw = b64 ? b64_decode(b64, &n) : NULL;
        snprintf(msg, sizeof(msg), "a %zu-byte key file from a new bundle keeps its length", len);
        CHECK(raw && btstack_tlv_unpad(raw, n) == len, msg);
        free(raw);
        free(b64);
    }
    size_t len = tlv_file(file, 4);
    file[len] = 0x01;
    CHECK(btstack_tlv_unpad(file, len + 1) == len + 1, "a byte after the last entry that is not zero is kept");
    file[len] = 0;
    file[len + 1] = 0;
    file[len + 2] = 0;
    CHECK(btstack_tlv_unpad(file, len + 3) == len + 3, "three zero bytes are no padding: kept");
    file[15] = 40;
    CHECK(btstack_tlv_unpad(file, len + 1) == len + 1, "an entry longer than the file: kept");
    const unsigned char other[5] = {1, 2, 3, 0, 0};
    CHECK(btstack_tlv_unpad(other, sizeof(other)) == sizeof(other), "not a BTstack file: kept");
}

int main(void) {
    printf("[-] b64_encode padding\n");
    vector("", "");
    vector("f", "Zg==");
    vector("fo", "Zm8=");
    vector("foo", "Zm9v");
    vector("foob", "Zm9vYg==");
    vector("fooba", "Zm9vYmE=");
    vector("foobar", "Zm9vYmFy");
    /* binary bytes with a zero at the end: a key file of 4 bytes */
    const unsigned char key[4] = {0xff, 0x00, 0x10, 0x00};
    char *out = b64_encode(key, sizeof(key));
    size_t n = 0;
    unsigned char *back = out ? b64_decode(out, &n) : NULL;
    CHECK(back && n == sizeof(key) && memcmp(back, key, n) == 0, "4 binary bytes round-trip");
    free(back);
    free(out);
    unpad();
    if (g_failures) printf("[x] %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
