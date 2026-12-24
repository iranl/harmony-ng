#ifndef BACKUP_SEAL_H
#define BACKUP_SEAL_H

#include <stddef.h>
#include <stdint.h>

/* A backup sealed with a passphrase (hub_fetch --seal / --open; BearSSL, so in hub_fetch only).
 *
 * The sealed form, all of it binary:
 *   "HNGBAK1\0" (8) | iterations (4, big endian) | salt (16) | nonce (12) | ciphertext | tag (16)
 * The key is PBKDF2-HMAC-SHA256(passphrase, salt, iterations, 32 bytes), the cipher AES-256-GCM
 * with the 40 header bytes as additional data, so a changed header fails like a wrong passphrase.
 * WebCrypto (PBKDF2 + AES-GCM, the tag after the ciphertext) and Python's cryptography read it
 * the same way: docs/API.md 9.3. */

#define SEAL_MAGIC "HNGBAK1"          /* plus its NUL: 8 bytes */
#define SEAL_HEADER_LEN 40
#define SEAL_TAG_LEN 16
#define SEAL_SALT_LEN 16
#define SEAL_NONCE_LEN 12
#define SEAL_ITERATIONS 200000        /* about 6 s on a Hub (measured), 7 s with 800 KB */
#define SEAL_ITERATIONS_MAX 5000000   /* what --open takes: a file cannot make the Hub work for hours */
#define SEAL_PASS_MIN 8
#define SEAL_PASS_MAX 256

enum { SEAL_OK = 0, SEAL_BAD_FORMAT = -1, SEAL_WRONG_PASS = -2, SEAL_NO_MEMORY = -3, SEAL_NO_RANDOM = -4 };

/* PBKDF2-HMAC-SHA256 (RFC 8018) */
void seal_pbkdf2_sha256(const void *pass, size_t pass_len, const uint8_t *salt, size_t salt_len,
                        uint32_t iterations, uint8_t *out, size_t out_len);

/* in sealed into a new buffer (*out, *out_len; free it). salt_nonce: 28 random bytes (salt, then
 * nonce), or NULL to read them from /dev/urandom. */
int seal_buffer(const char *pass, size_t pass_len, const uint8_t *in, size_t in_len, uint32_t iterations,
                const uint8_t *salt_nonce, uint8_t **out, size_t *out_len);

/* A sealed buffer opened into a new one (NUL-terminated after *out_len bytes). */
int seal_open(const char *pass, size_t pass_len, const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len);

#endif
