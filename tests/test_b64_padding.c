/*
 * b64_encode() (http_util.c) pads with '=' when the input length is not a multiple of 3. It
 * used to write 'A' instead: the padding checks compared the read index with len + 1 and len,
 * which it never passes. The OIDC client secret (HTTP Basic) and the btstack keys in the
 * backup are encoded with it.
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
    if (g_failures) printf("[x] %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
