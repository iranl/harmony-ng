Test fixtures for `hng release verify` (`core/src/release.rs`). Not a release.

Made by `tools/ota_sign.c` (TweetNaCl, as the release workflow signs) with the public test seed
`42` repeated 32 times as `OTA_SIGNING_KEY`, running the lines of the release workflow's step
"Sign the checksum list" on two small files listed by `sha256sum`. `test_pubkey.txt` is
`ota_sign pubkey` for that seed. The seed is public: nothing signed with it is trusted anywhere.

These files are byte-exact (`.gitattributes`): changing line endings breaks the signature.
