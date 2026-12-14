//! Release verification: SHA-256 and the Ed25519 signature of the checksum list.
//!
//! Every GitHub release lists its assets in `sha256sums.txt` (`sha256sum`
//! format), and from this version of the release workflow signs that list with
//! the release key: `sha256sums.txt.sig`, 128 hex characters, made by
//! `tools/ota_sign.c` with the key that signs the OTA `manifest.json`. One
//! signature over the list covers every asset, so a release zip downloaded for
//! an offline install is checked for who made it as well as for damage.
//!
//! The keys are those of `payload/source/ota_keys.h` (`OTA_RELEASE_PUBKEYS`);
//! a test keeps the two lists equal. The development keys sign only
//! development builds and are never accepted here.
//!
//! Releases published before the list was signed have no `.sig`: their assets
//! can be checked against the list (damage), not for who made them; the result
//! says which. Download and the install from a bundle come later in M3.

use std::fs::File;
use std::io::{BufReader, Read};
use std::path::{Path, PathBuf};

use serde::Serialize;
use sha2::{Digest, Sha256};

use crate::output::Output;

/// The checksum list's name in a release.
pub const SUMS_FILE: &str = "sha256sums.txt";

/// The signature's name: the list's name and `.sig`.
pub const SIG_FILE: &str = "sha256sums.txt.sig";

/// The release keys of `payload/source/ota_keys.h`, in the same order.
pub const RELEASE_KEYS: [[u8; 32]; 1] = [*include_bytes!("fork-ota.pub")];

/// The checksum list is small; a larger file is not one.
const MAX_SUMS: u64 = 1024 * 1024;

/// What to check.
#[derive(Debug, Clone)]
pub struct Request {
    /// The downloaded asset, such as `harmony-hub-v4.2.0.zip`.
    pub asset: PathBuf,
    /// The checksum list; `None`: `sha256sums.txt` next to the asset.
    pub sums: Option<PathBuf>,
    /// The signature; `None`: the list's path with `.sig`.
    pub signature: Option<PathBuf>,
    /// Refuse an unsigned list instead of reporting it.
    pub require_signature: bool,
}

/// Who vouches for the asset.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Trust {
    /// The list is signed with a Harmony-NG release key.
    ReleaseKey,
    /// The list has no signature (a release from before signed lists): the
    /// asset matches it, which shows it is not damaged, not who made it.
    UnsignedList,
}

/// A verified asset.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Verified {
    /// The asset's file name, as the list names it.
    pub file: String,
    /// Its SHA-256, lower-case hex.
    pub sha256: String,
    /// Who vouches for it.
    pub trust: Trust,
}

/// Why an asset did not verify.
#[derive(Debug, thiserror::Error)]
pub enum VerifyError {
    /// A file could not be read.
    #[error("cannot read {path}: {detail}")]
    Read {
        /// Which.
        path: PathBuf,
        /// The system's words.
        detail: String,
    },
    /// No checksum list next to the asset.
    #[error(
        "no {SUMS_FILE} at {0}: download it (and {SIG_FILE}) from the same release as the file"
    )]
    NoSums(PathBuf),
    /// The list is not in `sha256sum` format.
    #[error("{path} is not a SHA-256 list (line {line})")]
    BadSums {
        /// Which.
        path: PathBuf,
        /// The first bad line, from 1.
        line: usize,
    },
    /// The signature file is not 128 hex characters.
    #[error("{0} is not a signature (128 hexadecimal characters expected)")]
    BadSignature(PathBuf),
    /// The signature does not match a release key.
    #[error(
        "the signature of {0} does not match a Harmony-NG release key: the list was changed, or \
         is not from a Harmony-NG release"
    )]
    WrongSignature(PathBuf),
    /// No signature, and one was required.
    #[error("{0} has no signature ({SIG_FILE}): it may be from a release before signed lists")]
    Unsigned(PathBuf),
    /// The list does not name the asset.
    #[error("{file} is not in {sums}: it is not from that release, or was renamed")]
    NotListed {
        /// The asset's name.
        file: String,
        /// The list.
        sums: PathBuf,
    },
    /// The asset's SHA-256 differs from the list's.
    #[error(
        "{file} does not match {SUMS_FILE}: the download is damaged or was changed (SHA-256 \
         {actual}, the list says {expected})"
    )]
    Mismatch {
        /// The asset's name.
        file: String,
        /// What the file hashes to.
        actual: String,
        /// What the list says.
        expected: String,
    },
}

impl VerifyError {
    /// True when the check ran and failed (the file or list is not what it
    /// should be), as opposed to a file that is missing or unreadable.
    pub fn is_verification_failure(&self) -> bool {
        matches!(
            self,
            Self::WrongSignature(_)
                | Self::Unsigned(_)
                | Self::NotListed { .. }
                | Self::Mismatch { .. }
                | Self::BadSums { .. }
                | Self::BadSignature(_)
        )
    }
}

/// Checks an asset with the release keys.
pub fn verify(request: &Request) -> Result<Verified, VerifyError> {
    verify_with_keys(request, &RELEASE_KEYS)
}

/// Checks an asset with the given keys (tests use a test key).
pub fn verify_with_keys(request: &Request, keys: &[[u8; 32]]) -> Result<Verified, VerifyError> {
    let asset = &request.asset;
    let file = asset
        .file_name()
        .and_then(|n| n.to_str())
        .ok_or_else(|| VerifyError::Read {
            path: asset.clone(),
            detail: "no file name".to_owned(),
        })?
        .to_owned();

    let sums_path = match &request.sums {
        Some(path) => path.clone(),
        None => asset.with_file_name(SUMS_FILE),
    };
    let sums = match read_small(&sums_path, MAX_SUMS) {
        Ok(bytes) => bytes,
        Err(VerifyError::Read { .. }) if request.sums.is_none() && !sums_path.exists() => {
            return Err(VerifyError::NoSums(
                sums_path.parent().unwrap_or(Path::new(".")).to_path_buf(),
            ))
        }
        Err(other) => return Err(other),
    };

    // the signature first: an unsigned or changed list says nothing
    let sig_path = match &request.signature {
        Some(path) => path.clone(),
        None => {
            let mut name = sums_path.clone().into_os_string();
            name.push(".sig");
            PathBuf::from(name)
        }
    };
    let trust = if request.signature.is_none() && !sig_path.exists() {
        if request.require_signature {
            return Err(VerifyError::Unsigned(sums_path));
        }
        Trust::UnsignedList
    } else {
        let text = read_small(&sig_path, 1024)?;
        let signature = std::str::from_utf8(&text)
            .ok()
            .and_then(parse_signature)
            .ok_or_else(|| VerifyError::BadSignature(sig_path.clone()))?;
        if !signed_by_any(&sums, &signature, keys) {
            return Err(VerifyError::WrongSignature(sums_path));
        }
        Trust::ReleaseKey
    };

    let listed = parse_sums(&sums).map_err(|line| VerifyError::BadSums {
        path: sums_path.clone(),
        line,
    })?;
    let expected = listed
        .iter()
        .find(|(_, name)| *name == file)
        .map(|(hash, _)| hash.clone())
        .ok_or_else(|| VerifyError::NotListed {
            file: file.clone(),
            sums: sums_path.clone(),
        })?;

    let actual = sha256_file(asset)?;
    if actual != expected {
        return Err(VerifyError::Mismatch {
            file,
            actual,
            expected,
        });
    }
    Ok(Verified {
        file,
        sha256: actual,
        trust,
    })
}

fn read_small(path: &Path, max: u64) -> Result<Vec<u8>, VerifyError> {
    let read_error = |error: std::io::Error| VerifyError::Read {
        path: path.to_path_buf(),
        detail: error.to_string(),
    };
    let mut bytes = Vec::new();
    File::open(path)
        .map_err(read_error)?
        .take(max + 1)
        .read_to_end(&mut bytes)
        .map_err(read_error)?;
    if bytes.len() as u64 > max {
        return Err(VerifyError::Read {
            path: path.to_path_buf(),
            detail: "too large".to_owned(),
        });
    }
    Ok(bytes)
}

/// The signature as `ota_parse_sig_hex` reads it: 128 hex characters, with
/// only whitespace around them.
fn parse_signature(text: &str) -> Option<[u8; 64]> {
    let hex = text.trim_matches([' ', '\t', '\r', '\n']);
    if hex.len() != 128 || !hex.is_ascii() {
        return None;
    }
    let mut signature = [0u8; 64];
    for (i, byte) in signature.iter_mut().enumerate() {
        *byte = u8::from_str_radix(&hex[2 * i..2 * i + 2], 16).ok()?;
    }
    Some(signature)
}

fn signed_by_any(message: &[u8], signature: &[u8; 64], keys: &[[u8; 32]]) -> bool {
    let signature = ed25519_compact::Signature::new(*signature);
    keys.iter().any(|key| {
        ed25519_compact::PublicKey::new(*key)
            .verify(message, &signature)
            .is_ok()
    })
}

/// `sha256sum` lines: 64 hex characters, a space, then a space (text mode)
/// or `*` (binary mode), then the name. Blank lines are skipped. The hashes
/// come back lower-case. A bad line gives its number.
fn parse_sums(bytes: &[u8]) -> Result<Vec<(String, String)>, usize> {
    let text = std::str::from_utf8(bytes).map_err(|_| 1usize)?;
    let mut entries = Vec::new();
    for (index, line) in text.lines().enumerate() {
        let line = line.trim_end_matches('\r');
        if line.trim().is_empty() {
            continue;
        }
        let bad = || index + 1;
        let (hash, rest) = line.split_at_checked(64).ok_or_else(bad)?;
        if !hash.chars().all(|c| c.is_ascii_hexdigit()) {
            return Err(bad());
        }
        let name = rest
            .strip_prefix("  ")
            .or_else(|| rest.strip_prefix(" *"))
            .filter(|name| !name.is_empty())
            .ok_or_else(bad)?;
        entries.push((hash.to_ascii_lowercase(), name.to_owned()));
    }
    if entries.is_empty() {
        return Err(1);
    }
    Ok(entries)
}

fn sha256_file(path: &Path) -> Result<String, VerifyError> {
    let read_error = |error: std::io::Error| VerifyError::Read {
        path: path.to_path_buf(),
        detail: error.to_string(),
    };
    let mut reader = BufReader::new(File::open(path).map_err(read_error)?);
    let mut hasher = Sha256::new();
    let mut buffer = [0u8; 64 * 1024];
    loop {
        let n = reader.read(&mut buffer).map_err(read_error)?;
        if n == 0 {
            break;
        }
        hasher.update(&buffer[..n]);
    }
    Ok(hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect())
}

impl Output for Verified {
    fn render_text(&self) -> String {
        let trust = match self.trust {
            Trust::ReleaseKey => {
                "Signed:  yes, with a Harmony-NG release key (sha256sums.txt.sig)".to_owned()
            }
            Trust::UnsignedList => "Signed:  no. The checksum list has no signature (a release \
                                    from before signed lists): the file is not damaged, but \
                                    this does not show who made it."
                .to_owned(),
        };
        format!("{}: OK\nSHA-256: {}\n{trust}", self.file, self.sha256)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Made by `tools/ota_sign.c` with the public test seed 42..42 (32
    /// bytes), by the release workflow's own signing lines: see
    /// `tests/fixtures/README.md`.
    fn fixtures() -> PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures")
    }

    fn test_key() -> [u8; 32] {
        let hex = std::fs::read_to_string(fixtures().join("test_pubkey.txt")).unwrap();
        let hex = hex.trim();
        let mut key = [0u8; 32];
        for (i, byte) in key.iter_mut().enumerate() {
            *byte = u8::from_str_radix(&hex[2 * i..2 * i + 2], 16).unwrap();
        }
        key
    }

    fn request(asset: &Path) -> Request {
        Request {
            asset: asset.to_path_buf(),
            sums: None,
            signature: None,
            require_signature: false,
        }
    }

    /// A scratch copy of the fixtures, to change.
    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("hng-release-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        for entry in std::fs::read_dir(fixtures()).unwrap() {
            let entry = entry.unwrap();
            std::fs::copy(entry.path(), dir.join(entry.file_name())).unwrap();
        }
        dir
    }

    #[test]
    fn the_keys_are_those_of_ota_keys_h() {
        let header = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../payload/source/ota_keys.h");
        let Ok(text) = std::fs::read_to_string(&header) else {
            // the app built outside the repository: nothing to compare
            return;
        };
        let start = text.find("#define OTA_RELEASE_PUBKEYS").unwrap();
        // up to the development key list
        let end = start + text[start..].find("#define OTA_DEV_PUBKEYS").unwrap();
        let bytes: Vec<u8> = text[start..end]
            .split("0x")
            .skip(1)
            .map(|h| u8::from_str_radix(&h[..2], 16).unwrap())
            .collect();
        let ours: Vec<u8> = RELEASE_KEYS.iter().flatten().copied().collect();
        assert_eq!(bytes, ours, "RELEASE_KEYS must equal OTA_RELEASE_PUBKEYS");
    }

    #[test]
    fn a_signed_release_asset_verifies() {
        let zip = fixtures().join("harmony-hub-v9.9.9.zip");
        let verified = verify_with_keys(&request(&zip), &[test_key()]).unwrap();
        assert_eq!(verified.trust, Trust::ReleaseKey);
        assert_eq!(
            verified.sha256,
            "560b8cae3db19766829ac1f1d6691d490cd384fe8fb7d2b0c9bdb3d24132ee71"
        );
        assert!(verified.render_text().contains("release key"));
    }

    #[test]
    fn the_test_signature_is_not_a_release_signature() {
        let zip = fixtures().join("harmony-hub-v9.9.9.zip");
        assert!(matches!(
            verify(&request(&zip)),
            Err(VerifyError::WrongSignature(_))
        ));
    }

    #[test]
    fn a_changed_file_or_list_fails() {
        let dir = scratch("changed");
        std::fs::write(dir.join("harmony-hub-v9.9.9.zip"), b"changed").unwrap();
        let result = verify_with_keys(&request(&dir.join("harmony-hub-v9.9.9.zip")), &[test_key()]);
        assert!(
            matches!(result, Err(VerifyError::Mismatch { .. })),
            "{result:?}"
        );

        // a list changed to match the changed file: the signature catches it
        let sums = std::fs::read_to_string(dir.join(SUMS_FILE)).unwrap();
        let changed = sums.replace(
            "560b8cae3db19766829ac1f1d6691d490cd384fe8fb7d2b0c9bdb3d24132ee71",
            &sha256_file(&dir.join("harmony-hub-v9.9.9.zip")).unwrap(),
        );
        std::fs::write(dir.join(SUMS_FILE), changed).unwrap();
        let result = verify_with_keys(&request(&dir.join("harmony-hub-v9.9.9.zip")), &[test_key()]);
        assert!(
            matches!(result, Err(VerifyError::WrongSignature(_))),
            "{result:?}"
        );
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn an_unsigned_list_is_reported_or_refused() {
        let dir = scratch("unsigned");
        std::fs::remove_file(dir.join(SIG_FILE)).unwrap();
        let zip = dir.join("harmony-hub-v9.9.9.zip");
        let verified = verify_with_keys(&request(&zip), &[test_key()]).unwrap();
        assert_eq!(verified.trust, Trust::UnsignedList);
        assert!(verified.render_text().contains("does not show who made it"));

        let strict = Request {
            require_signature: true,
            ..request(&zip)
        };
        assert!(matches!(
            verify_with_keys(&strict, &[test_key()]),
            Err(VerifyError::Unsigned(_))
        ));
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn a_broken_signature_is_never_read_as_unsigned() {
        let dir = scratch("broken");
        std::fs::write(dir.join(SIG_FILE), b"not a signature\n").unwrap();
        let result = verify_with_keys(&request(&dir.join("harmony-hub-v9.9.9.zip")), &[test_key()]);
        assert!(
            matches!(result, Err(VerifyError::BadSignature(_))),
            "{result:?}"
        );
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn an_asset_the_list_does_not_name_fails() {
        let dir = scratch("unlisted");
        std::fs::copy(
            dir.join("harmony-hub-v9.9.9.zip"),
            dir.join("harmony-hub-v9.9.8.zip"),
        )
        .unwrap();
        let result = verify_with_keys(&request(&dir.join("harmony-hub-v9.9.8.zip")), &[test_key()]);
        assert!(
            matches!(result, Err(VerifyError::NotListed { .. })),
            "{result:?}"
        );
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn no_list_next_to_the_asset_says_what_to_download() {
        let dir = std::env::temp_dir().join(format!("hng-release-nolist-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("a.zip"), b"x").unwrap();
        let result = verify_with_keys(&request(&dir.join("a.zip")), &[test_key()]);
        assert!(matches!(result, Err(VerifyError::NoSums(_))), "{result:?}");
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn signatures_and_lists_are_read_as_the_tools_write_them() {
        assert!(parse_signature(&format!("  {}\r\n", "ab".repeat(64))).is_some());
        assert!(parse_signature(&"ab".repeat(63)).is_none());
        assert!(parse_signature(&format!("{} x", "ab".repeat(64))).is_none());
        assert!(parse_signature(&"zz".repeat(64)).is_none());

        let hash = "A".repeat(64);
        let list = format!("{hash}  text.zip\r\n\n{hash} *binary.gz\n");
        let parsed = parse_sums(list.as_bytes()).unwrap();
        assert_eq!(parsed[0], ("a".repeat(64), "text.zip".to_owned()));
        assert_eq!(parsed[1].1, "binary.gz");
        assert_eq!(
            parse_sums(format!("{hash} one-space.zip").as_bytes()),
            Err(1)
        );
        assert_eq!(parse_sums(b"short  x.zip"), Err(1));
        assert_eq!(parse_sums(b""), Err(1));
    }
}
