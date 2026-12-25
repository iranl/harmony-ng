#include "backup_seal.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bearssl.h"

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

void seal_pbkdf2_sha256(const void *pass, size_t pass_len, const uint8_t *salt, size_t salt_len,
                        uint32_t iterations, uint8_t *out, size_t out_len)
{
    br_hmac_key_context kc;
    br_hmac_context hc;
    /* the key's inner and outer states are computed once: each round is two compressions */
    br_hmac_key_init(&kc, &br_sha256_vtable, pass, pass_len);
    for (uint32_t block = 1; out_len > 0; block++) {
        uint8_t u[32], t[32], idx[4];
        put_be32(idx, block);
        br_hmac_init(&hc, &kc, 0);
        br_hmac_update(&hc, salt, salt_len);
        br_hmac_update(&hc, idx, 4);
        br_hmac_out(&hc, u);
        memcpy(t, u, sizeof t);
        for (uint32_t i = 1; i < iterations; i++) {
            br_hmac_init(&hc, &kc, 0);
            br_hmac_update(&hc, u, sizeof u);
            br_hmac_out(&hc, u);
            for (int k = 0; k < 32; k++) t[k] ^= u[k];
        }
        size_t n = out_len < sizeof t ? out_len : sizeof t;
        memcpy(out, t, n);
        out += n;
        out_len -= n;
        memset(u, 0, sizeof u);
        memset(t, 0, sizeof t);
    }
    memset(&kc, 0, sizeof kc);
    memset(&hc, 0, sizeof hc);
}

static int random_bytes(uint8_t *buf, size_t len)
{
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    return got == len ? 0 : -1;
}

/* AES-256-GCM over buf in place; tag out (encrypt) or checked (decrypt: 1 when it matches) */
static int gcm(const uint8_t key[32], const uint8_t *header, uint8_t *buf, size_t len, uint8_t *tag, int encrypt)
{
    br_aes_ct_ctr_keys aes;
    br_gcm_context g;
    br_aes_ct_ctr_init(&aes, key, 32);
    br_gcm_init(&g, &aes.vtable, br_ghash_ctmul);
    br_gcm_reset(&g, header + 28, SEAL_NONCE_LEN);
    br_gcm_aad_inject(&g, header, SEAL_HEADER_LEN);
    br_gcm_flip(&g);
    br_gcm_run(&g, encrypt, buf, len);
    int ok = 1;
    if (encrypt) {
        br_gcm_get_tag(&g, tag);
    } else {
        uint8_t want[SEAL_TAG_LEN];
        br_gcm_get_tag(&g, want);
        uint8_t diff = 0;
        for (int i = 0; i < SEAL_TAG_LEN; i++) diff |= (uint8_t)(want[i] ^ tag[i]);
        ok = diff == 0;
    }
    memset(&aes, 0, sizeof aes);
    memset(&g, 0, sizeof g);
    return ok;
}

int seal_buffer(const char *pass, size_t pass_len, const uint8_t *in, size_t in_len, uint32_t iterations,
                const uint8_t *salt_nonce, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    if (iterations == 0 || iterations > SEAL_ITERATIONS_MAX) return SEAL_BAD_FORMAT;
    size_t total = SEAL_HEADER_LEN + in_len + SEAL_TAG_LEN;
    uint8_t *buf = malloc(total + 1);
    if (!buf) return SEAL_NO_MEMORY;
    memcpy(buf, SEAL_MAGIC, 8);
    put_be32(buf + 8, iterations);
    if (salt_nonce) memcpy(buf + 12, salt_nonce, SEAL_SALT_LEN + SEAL_NONCE_LEN);
    else if (random_bytes(buf + 12, SEAL_SALT_LEN + SEAL_NONCE_LEN) != 0) {
        free(buf);
        return SEAL_NO_RANDOM;
    }
    uint8_t key[32];
    seal_pbkdf2_sha256(pass, pass_len, buf + 12, SEAL_SALT_LEN, iterations, key, sizeof key);
    memcpy(buf + SEAL_HEADER_LEN, in, in_len);
    gcm(key, buf, buf + SEAL_HEADER_LEN, in_len, buf + SEAL_HEADER_LEN + in_len, 1);
    memset(key, 0, sizeof key);
    *out = buf;
    *out_len = total;
    return SEAL_OK;
}

int seal_open(const char *pass, size_t pass_len, const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    if (in_len < SEAL_HEADER_LEN + SEAL_TAG_LEN || memcmp(in, SEAL_MAGIC, 8) != 0) return SEAL_BAD_FORMAT;
    uint32_t iterations = get_be32(in + 8);
    if (iterations == 0 || iterations > SEAL_ITERATIONS_MAX) return SEAL_BAD_FORMAT;
    size_t len = in_len - SEAL_HEADER_LEN - SEAL_TAG_LEN;
    uint8_t *buf = malloc(len + 1);
    if (!buf) return SEAL_NO_MEMORY;
    memcpy(buf, in + SEAL_HEADER_LEN, len);
    uint8_t key[32], tag[SEAL_TAG_LEN];
    memcpy(tag, in + SEAL_HEADER_LEN + len, SEAL_TAG_LEN);
    seal_pbkdf2_sha256(pass, pass_len, in + 12, SEAL_SALT_LEN, iterations, key, sizeof key);
    int ok = gcm(key, in, buf, len, tag, 0);
    memset(key, 0, sizeof key);
    if (!ok) {
        memset(buf, 0, len);
        free(buf);
        return SEAL_WRONG_PASS;
    }
    buf[len] = '\0';
    *out = buf;
    *out_len = len;
    return SEAL_OK;
}
