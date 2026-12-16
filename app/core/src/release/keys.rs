//! The keys that sign release manifests, and the signature check.

use ring::signature::{UnparsedPublicKey, ED25519};
use serde::Serialize;

/// The Ed25519 release keys, as in `payload/source/ota_keys.h`
/// (`OTA_RELEASE_PUBKEYS`): the current key and the one it replaced, kept
/// while releases signed with it are around. A test compares both lists
/// with the header, so a rotation that misses this side fails.
const RELEASE_KEYS: [[u8; 32]; 2] = [
    [
        0x8d, 0xc0, 0x2c, 0x33, 0x24, 0x77, 0xf7, 0x79, 0x94, 0xe2, 0x1e, 0x3b, 0xb4, 0xf6, 0xc4,
        0x10, 0x3c, 0x7a, 0x8c, 0x01, 0xd8, 0xe2, 0xce, 0x49, 0xd2, 0x73, 0x73, 0x10, 0x9a, 0xf7,
        0x1e, 0x06,
    ],
    [
        0xde, 0x5a, 0x64, 0xf4, 0x9b, 0x11, 0x99, 0x4e, 0x1b, 0x9b, 0x0e, 0x5a, 0xf3, 0x5f, 0x8c,
        0xe9, 0xfc, 0xe8, 0x1b, 0x60, 0xdb, 0xa9, 0xaf, 0x55, 0x81, 0x7c, 0x48, 0x0c, 0xf8, 0x15,
        0x9f, 0xf0,
    ],
];

/// The Ed25519 key of the development builds (`OTA_DEV_PUBKEYS` in
/// `payload/source/ota_keys.h`, `docs/DEV_BUILDS.md`).
const DEVELOPMENT_KEYS: [[u8; 32]; 1] = [[
    0x1a, 0xbb, 0xb0, 0x6b, 0xdb, 0x3e, 0xe0, 0xeb, 0xfc, 0x90, 0x7f, 0x21, 0xd1, 0x43, 0x5b, 0x38,
    0xb4, 0x37, 0x09, 0x71, 0x8e, 0x78, 0xea, 0x97, 0xbc, 0x95, 0x25, 0xff, 0xd5, 0x78, 0x6f, 0xe9,
]];

/// Which key list a manifest's signature matched.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Signer {
    /// A release key: installs on every channel.
    Release,
    /// A development key: installs only on the development channel the
    /// manifest names.
    Development,
}

impl Signer {
    /// The name the output gives it.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Release => "release",
            Self::Development => "development",
        }
    }
}

/// The public keys a manifest's signature is checked with.
#[derive(Debug, Clone)]
pub struct Keys {
    release: Vec<[u8; 32]>,
    development: Vec<[u8; 32]>,
}

impl Keys {
    /// The project's keys, the ones the Hub's own updater trusts.
    pub fn project() -> Self {
        Self::new(RELEASE_KEYS.to_vec(), DEVELOPMENT_KEYS.to_vec())
    }

    /// Other keys: tests and local release testing, as the firmware's
    /// `OTA_EXTRA_PUBKEY` build option.
    pub fn new(release: Vec<[u8; 32]>, development: Vec<[u8; 32]>) -> Self {
        Self {
            release,
            development,
        }
    }

    /// The key list `signature` (the text of `manifest.json.sig`) over
    /// `manifest` verifies with; the release keys are tried first, as on the
    /// Hub (`ota_signature_class`). `None` for a malformed signature too.
    pub(super) fn signer(&self, manifest: &[u8], signature: &str) -> Option<Signer> {
        let signature = parse_signature(signature)?;
        let signed_by = |keys: &[[u8; 32]]| {
            keys.iter().any(|key| {
                UnparsedPublicKey::new(&ED25519, key)
                    .verify(manifest, &signature)
                    .is_ok()
            })
        };

        if signed_by(&self.release) {
            Some(Signer::Release)
        } else if signed_by(&self.development) {
            Some(Signer::Development)
        } else {
            None
        }
    }
}

/// The 64 bytes of a signature written as 128 hexadecimal characters, with
/// blanks around them allowed (`ota_parse_sig_hex`).
fn parse_signature(text: &str) -> Option<[u8; 64]> {
    let text = text.trim_matches([' ', '\t', '\r', '\n']).as_bytes();
    if text.len() != 128 || !text.iter().all(u8::is_ascii_hexdigit) {
        return None;
    }

    let mut signature = [0; 64];
    for (byte, pair) in signature.iter_mut().zip(text.as_chunks::<2>().0) {
        // ASCII hexadecimal digits: valid UTF-8 and a valid number
        *byte = u8::from_str_radix(std::str::from_utf8(pair).ok()?, 16).ok()?;
    }
    Some(signature)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The keys of a macro of the firmware's key list, in its order.
    fn firmware_keys(macro_name: &str) -> Vec<[u8; 32]> {
        let header = include_str!("../../../../payload/source/ota_keys.h");
        let start = header
            .find(&format!("#define {macro_name} "))
            .unwrap_or_else(|| panic!("{macro_name} in ota_keys.h"));
        // the macro's lines: up to the first that does not end with `\`
        let mut continued = true;
        let list = header[start..]
            .lines()
            .take_while(|line| std::mem::replace(&mut continued, line.ends_with('\\')))
            .collect::<Vec<_>>()
            .join("\n");
        let bytes: Vec<u8> = list
            .split(|c: char| !c.is_ascii_alphanumeric())
            .filter_map(|word| word.strip_prefix("0x"))
            .map(|hex| u8::from_str_radix(hex, 16).expect("a byte"))
            .collect();
        let (keys, rest) = bytes.as_chunks::<32>();
        assert!(rest.is_empty(), "{macro_name}: whole keys");
        keys.to_vec()
    }

    #[test]
    fn the_keys_are_the_firmware_keys() {
        assert_eq!(RELEASE_KEYS.to_vec(), firmware_keys("OTA_RELEASE_PUBKEYS"));
        assert_eq!(DEVELOPMENT_KEYS.to_vec(), firmware_keys("OTA_DEV_PUBKEYS"));
    }

    #[test]
    fn a_signature_is_128_hex_characters_with_blanks_around() {
        let hex = "0f".repeat(64);

        assert_eq!(parse_signature(&hex), Some([0x0f; 64]));
        assert_eq!(parse_signature(&format!(" {hex}\r\n")), Some([0x0f; 64]));
        assert_eq!(parse_signature(&hex.to_uppercase()), Some([0x0f; 64]));
        assert_eq!(parse_signature(&hex[2..]), None);
        assert_eq!(parse_signature(&format!("{hex}00")), None);
        assert_eq!(parse_signature(&format!("+f{}", &hex[2..])), None);
        assert_eq!(
            parse_signature(&format!("{} {}", &hex[..64], &hex[64..])),
            None
        );
    }
}
