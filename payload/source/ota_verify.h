#ifndef OTA_VERIFY_H
#define OTA_VERIFY_H

#include <stddef.h>

#include "ota_channel.h"

/* Signed OTA manifests.
 *
 * A release publishes manifest.json (version + SHA-256 of every file) and manifest.json.sig:
 * the Ed25519 signature of the exact manifest bytes, as 128 hex characters. The Hub accepts a
 * download only when the signature matches one of the release keys built into the firmware
 * (ota_keys.h) and the file's SHA-256 matches its manifest entry. The download server and TLS
 * are not relied on: hub_fetch checks the certificate, but update.sh falls back to busybox
 * wget (no certificate check) on a Hub without hub_fetch, its library or the CA bundle. */

#define OTA_SIG_BYTES 64
#define OTA_PUBKEY_BYTES 32

/* Which key list a signature matched: the release keys or the development keys (ota_keys.h) */
enum { OTA_CLASS_NONE = 0, OTA_CLASS_RELEASE, OTA_CLASS_DEV };


/* Verify sig (64 bytes) over msg with the built-in release keys. Returns 1 when valid. */
int ota_verify_signature(const unsigned char *msg, size_t len, const unsigned char *sig);

/* Verify sig over the remote plugin catalog: a catalog key or a release key (ota_keys.h).
 * Returns 1 when valid. Never for a firmware manifest. */
int ota_verify_catalog_signature(const unsigned char *msg, size_t len, const unsigned char *sig);
int ota_catalog_key_count(void);

/* Parse 128 hex characters (blanks and a trailing newline allowed) into 64 bytes. */
int ota_parse_sig_hex(const char *text, unsigned char sig[OTA_SIG_BYTES]);

/* The key list sig over msg verifies with: OTA_CLASS_RELEASE, OTA_CLASS_DEV or OTA_CLASS_NONE.
 * The release keys are tried first. */
int ota_signature_class(const unsigned char *msg, size_t len, const unsigned char *sig);

/* Read manifest_path and sig_path, verify the signature and decide (ota_manifest_accept) for the
 * Hub's update channel (ota_channel.h). On success returns a malloc'd copy of the manifest text
 * (caller frees); NULL with err set otherwise. The only decision for update.sh (hub_util
 * ota-verify) and the remote image (hub_rf): the two cannot disagree. */
char *ota_load_signed_manifest(const char *manifest_path, const char *sig_path, char *err, size_t err_sz);

/* The same for a given channel (NULL: the Hub's), with the key class in *klass_out */
char *ota_load_signed_manifest_class(const char *manifest_path, const char *sig_path, const ota_channel_t *ch,
                                     int *klass_out, char *err, size_t err_sz);

/* Whether a verified manifest of key class klass installs on channel ch. Returns 0 when it does;
 * -1 with err set otherwise. Rules:
 *   - a "platform" other than this firmware's (HARMONY_OTA_PLATFORM) is refused on every channel,
 *     except HARMONY_OTA_CROSS_PLATFORM for a Hub package that carries the Linux 6.18 kernel and
 *     root file system (hub_ota.tar.gz, kernel6/harmony-hub-flash.uImage and
 *     kernel6/harmony-hub-rootfs.sqfs in "files"); hub_rf still refuses its remote image;
 *   - release key: accepted on every channel (a Hub can always go back to a release), unless the
 *     manifest carries a "dev" object (the release pipeline never writes one);
 *   - development key: only on a development channel, with "platform" present and a signed
 *     "dev.channel" equal to the channel's canonical value (pr:317 never installs on pr:318). */
int ota_manifest_accept(const char *manifest_text, int klass, const ota_channel_t *ch, char *err, size_t err_sz);

/* SHA-256 of a file as 64 lowercase hex characters. Returns 0 on success. */
int ota_file_sha256_hex(const char *path, char out_hex[65]);

/* Manifest "version" without a leading v. Returns 0 on success. */
int ota_manifest_version(const char *manifest_text, char *out, size_t out_sz);

/* Check that the file at path has the SHA-256 of manifest entry files[key]. Returns 0 when it
 * matches; -1 with err set when the entry is missing or the file differs. */
int ota_manifest_check_file(const char *manifest_text, const char *key, const char *path, char *err, size_t err_sz);

/* Number of release keys built in (0 = every manifest is refused). */
int ota_key_count(void);

/* Number of development keys built in (0 = every development build is refused). */
int ota_dev_key_count(void);

#endif /* OTA_VERIFY_H */
