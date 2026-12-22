#ifndef OTA_KEYS_H
#define OTA_KEYS_H

/* Ed25519 public keys that sign OTA release manifests (scripts/publish_ota.py, release.yml).
 * The private half lives only in the repository secret OTA_SIGNING_KEY.
 *
 * To create the key pair:  cc -O2 -Ipayload/source -o /tmp/ota_sign tools/ota_sign.c \
 *                              payload/source/tweetnacl.c && /tmp/ota_sign keygen
 * Put the printed public key line below and the printed secret into OTA_SIGNING_KEY.
 * Keep the previous key in the list while Hubs may still meet manifests signed with it.
 *
 * With no key in the list every manifest is refused, so a Hub built that way cannot update
 * over the air (deploy_hub.py still works). A build can add one more key with
 * -DOTA_EXTRA_PUBKEY=0x..,0x.. (32 bytes): tests and local release testing. */

#define OTA_RELEASE_PUBKEYS \
    { 0x8d, 0xc0, 0x2c, 0x33, 0x24, 0x77, 0xf7, 0x79, 0x94, 0xe2, 0x1e, 0x3b, 0xb4, 0xf6, 0xc4, 0x10, \
      0x3c, 0x7a, 0x8c, 0x01, 0xd8, 0xe2, 0xce, 0x49, 0xd2, 0x73, 0x73, 0x10, 0x9a, 0xf7, 0x1e, 0x06 }, \
    { 0xde, 0x5a, 0x64, 0xf4, 0x9b, 0x11, 0x99, 0x4e, 0x1b, 0x9b, 0x0e, 0x5a, 0xf3, 0x5f, 0x8c, 0xe9, \
      0xfc, 0xe8, 0x1b, 0x60, 0xdb, 0xa9, 0xaf, 0x55, 0x81, 0x7c, 0x48, 0x0c, 0xf8, 0x15, 0x9f, 0xf0 },

/* Ed25519 public keys that sign the development builds (nightly, pull request and branch builds:
 * .github/workflows/dev-ota.yml, docs/DEV_BUILDS.md). The private half lives only in the secret
 * OTA_DEV_SIGNING_KEY of the GitHub Environment ota-dev. Never a release key, and never the other
 * way round: a dev-signed manifest installs only on a Hub whose update channel names that build
 * (ota_verify.c), a release-signed one on every channel.
 *
 * Empty: this firmware has no development channel (the API refuses nightly, pr and branch, and
 * every dev-signed manifest is refused). Same key generator as above. A test build can add one
 * more key with -DOTA_EXTRA_DEV_PUBKEY=0x..,0x.. (32 bytes). */

#define OTA_DEV_PUBKEYS \
    { 0x1a, 0xbb, 0xb0, 0x6b, 0xdb, 0x3e, 0xe0, 0xeb, 0xfc, 0x90, 0x7f, 0x21, 0xd1, 0x43, 0x5b, 0x38, \
      0xb4, 0x37, 0x09, 0x71, 0x8e, 0x78, 0xea, 0x97, 0xbc, 0x95, 0x25, 0xff, 0xd5, 0x78, 0x6f, 0xe9 },

/* Ed25519 public keys that sign only the remote plugin catalog: repository.json of
 * Harmony-NG/harmony-ng-remote-plugins, its secret OTA_SIGNING_KEY (docs/REMOTE_PLUGINS.md). A
 * catalog key never verifies a firmware manifest or the Hub plugin catalog, so that repository's
 * secret cannot sign a Hub update. The release keys above also sign a remote catalog.
 *
 * Same key generator as above (the printed public key line goes here). A test build can add one more key with
 * -DOTA_EXTRA_CATALOG_PUBKEY=0x..,0x.. (32 bytes). */

#define OTA_CATALOG_PUBKEYS \
    { 0x30, 0xed, 0x9d, 0x85, 0xeb, 0x98, 0x2b, 0x1e, 0x4d, 0xa8, 0x05, 0x1a, 0xca, 0xcc, 0xf8, 0x3a, \
      0xdd, 0xb7, 0xd1, 0x91, 0x7d, 0x75, 0x0a, 0x18, 0xd9, 0x7f, 0xbb, 0x9b, 0x59, 0x80, 0x21, 0x07 },

#endif /* OTA_KEYS_H */
