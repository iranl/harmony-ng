//! The checksums that check a transfer: computed here while the bytes go by,
//! and on the device by a command that prints them as `md5sum` does.
//!
//! MD5 by default: every BusyBox on the devices has `md5sum` (the stock Hub's
//! 1.13.4 has no `sha256sum`), and the Python tools check every transfer with
//! it (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 9). Such a checksum only shows
//! that a copy arrived whole; whether a file can be trusted comes from the
//! release signature and its SHA-256 list, so MD5's weakness against forged
//! collisions does not matter here. SHA-256 is there for the systems that
//! have it (the 6.18 system, the project BusyBox) and for files kept on this
//! computer.

use std::fmt;

use md5::Md5;
use sha2::{Digest, Sha256};

/// A checksum algorithm a device can compute.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ChecksumAlgorithm {
    /// MD5, printed by `md5sum`.
    Md5,
    /// SHA-256, printed by `sha256sum`.
    Sha256,
}

impl ChecksumAlgorithm {
    /// The BusyBox applet that prints this checksum.
    pub fn applet(self) -> &'static str {
        match self {
            Self::Md5 => "md5sum",
            Self::Sha256 => "sha256sum",
        }
    }

    /// The length of the checksum in hexadecimal digits.
    fn hex_len(self) -> usize {
        match self {
            Self::Md5 => 32,
            Self::Sha256 => 64,
        }
    }
}

impl fmt::Display for ChecksumAlgorithm {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::Md5 => "MD5",
            Self::Sha256 => "SHA-256",
        })
    }
}

/// The checksum of a file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Checksum {
    /// How it was computed.
    pub algorithm: ChecksumAlgorithm,
    /// The checksum in lowercase hexadecimal.
    pub hex: String,
}

impl fmt::Display for Checksum {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} {}", self.algorithm, self.hex)
    }
}

/// The device command that prints the checksum of the files it is given, and
/// which algorithm it computes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct DeviceChecksum {
    pub(super) algorithm: ChecksumAlgorithm,
    pub(super) command: String,
}

impl Default for DeviceChecksum {
    fn default() -> Self {
        Self {
            algorithm: ChecksumAlgorithm::Md5,
            command: ChecksumAlgorithm::Md5.applet().to_owned(),
        }
    }
}

impl DeviceChecksum {
    /// The checksum at the start of the command's output, when it is one of
    /// this algorithm.
    pub(super) fn parse(&self, output: &[u8]) -> Option<Checksum> {
        let text = String::from_utf8_lossy(output);
        let word = text.split_whitespace().next()?;
        // GNU's tools start the line with a backslash when the file name
        // holds a backslash or a line break; BusyBox does not.
        let word = word.strip_prefix('\\').unwrap_or(word);
        (word.len() == self.algorithm.hex_len() && word.chars().all(|c| c.is_ascii_hexdigit()))
            .then(|| Checksum {
                algorithm: self.algorithm,
                hex: word.to_ascii_lowercase(),
            })
    }
}

/// Computes a checksum piece by piece (also the SHA-256 of a release's
/// files, `crate::release`).
pub(crate) enum Hasher {
    Md5(Md5),
    Sha256(Sha256),
}

impl Hasher {
    pub(crate) fn new(algorithm: ChecksumAlgorithm) -> Self {
        match algorithm {
            ChecksumAlgorithm::Md5 => Self::Md5(Md5::new()),
            ChecksumAlgorithm::Sha256 => Self::Sha256(Sha256::new()),
        }
    }

    pub(crate) fn update(&mut self, bytes: &[u8]) {
        match self {
            Self::Md5(hasher) => hasher.update(bytes),
            Self::Sha256(hasher) => hasher.update(bytes),
        }
    }

    pub(crate) fn finish(self) -> Checksum {
        let (algorithm, digest) = match self {
            Self::Md5(hasher) => (ChecksumAlgorithm::Md5, hasher.finalize().to_vec()),
            Self::Sha256(hasher) => (ChecksumAlgorithm::Sha256, hasher.finalize().to_vec()),
        };
        Checksum {
            algorithm,
            hex: digest.iter().map(|byte| format!("{byte:02x}")).collect(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const ABC_MD5: &str = "900150983cd24fb0d6963f7d28e17f72";
    const ABC_SHA256: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    fn checksum_of(algorithm: ChecksumAlgorithm, pieces: &[&[u8]]) -> Checksum {
        let mut hasher = Hasher::new(algorithm);
        for piece in pieces {
            hasher.update(piece);
        }
        hasher.finish()
    }

    fn device(algorithm: ChecksumAlgorithm) -> DeviceChecksum {
        DeviceChecksum {
            algorithm,
            command: algorithm.applet().to_owned(),
        }
    }

    #[test]
    fn checksums_are_lowercase_hexadecimal_whatever_the_pieces() {
        let md5 = checksum_of(ChecksumAlgorithm::Md5, &[b"a", b"bc"]);
        let sha256 = checksum_of(ChecksumAlgorithm::Sha256, &[b"ab", b"", b"c"]);

        assert_eq!(md5.hex, ABC_MD5);
        assert_eq!(md5.algorithm, ChecksumAlgorithm::Md5);
        assert_eq!(sha256.hex, ABC_SHA256);
        assert_eq!(sha256.algorithm, ChecksumAlgorithm::Sha256);
        assert_eq!(md5.to_string(), format!("MD5 {ABC_MD5}"));
    }

    #[test]
    fn the_default_is_md5sum() {
        assert_eq!(DeviceChecksum::default(), device(ChecksumAlgorithm::Md5));
    }

    #[test]
    fn a_checksum_line_gives_its_checksum() {
        let md5_line = format!("{}  /tmp/f\n", ABC_MD5.to_uppercase());
        let sha256_line = format!("{ABC_SHA256}  /tmp/f\n");

        assert_eq!(
            device(ChecksumAlgorithm::Md5).parse(md5_line.as_bytes()),
            Some(checksum_of(ChecksumAlgorithm::Md5, &[b"abc"]))
        );
        assert_eq!(
            device(ChecksumAlgorithm::Sha256).parse(sha256_line.as_bytes()),
            Some(checksum_of(ChecksumAlgorithm::Sha256, &[b"abc"]))
        );
    }

    #[test]
    fn a_gnu_escaped_line_gives_its_checksum() {
        let line = format!("\\{ABC_MD5}  /tmp/a\\nb\n");

        assert_eq!(
            device(ChecksumAlgorithm::Md5)
                .parse(line.as_bytes())
                .map(|checksum| checksum.hex),
            Some(ABC_MD5.to_owned())
        );
    }

    #[test]
    fn a_line_of_another_algorithm_or_an_error_gives_none() {
        let md5 = device(ChecksumAlgorithm::Md5);
        let sha256_line = format!("{ABC_SHA256}  /tmp/f\n");

        assert_eq!(md5.parse(sha256_line.as_bytes()), None);
        assert_eq!(md5.parse(b""), None);
        assert_eq!(md5.parse(b"sh: md5sum: not found\n"), None);
        assert_eq!(
            md5.parse(b"zz0150983cd24fb0d6963f7d28e17f72  /tmp/f\n"),
            None
        );
    }
}
