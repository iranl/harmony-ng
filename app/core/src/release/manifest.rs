//! The signed release manifest and the rules of `payload/source/ota_verify.c`.

use std::cmp::Ordering;
use std::collections::BTreeMap;

use serde_json::{Map, Value};

use super::channel::{Channel, Platform};
use super::keys::{Keys, Signer};
use crate::error::Error;
use crate::steps::Message;

/// The manifest's file name in a release.
pub(super) const MANIFEST_FILE: &str = "manifest.json";

/// The signature's file name in a release.
pub(super) const SIGNATURE_FILE: &str = "manifest.json.sig";

/// The largest manifest the Hub reads (`OTA_MANIFEST_MAX`).
pub(super) const MANIFEST_MAX: u64 = 256 * 1024;

/// The largest signature file the Hub reads.
pub(super) const SIGNATURE_MAX: u64 = 1024;

/// A file the manifest lists: its signed size and SHA-256.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct Entry {
    pub(super) size: u64,
    pub(super) sha256: String,
}

/// A manifest whose signature verified and which the channel may install.
#[derive(Debug)]
pub(super) struct Manifest {
    pub(super) version: String,
    pub(super) platform: Platform,
    pub(super) signer: Signer,
    /// By path in the release, such as `bin/mips/hub_util`.
    pub(super) files: BTreeMap<String, Entry>,
}

impl Manifest {
    /// Checks the signature of `manifest.json` (`bytes`, as published) with
    /// `keys`, then what the channel accepts, as the Hub's
    /// `ota_load_signed_manifest_class` does; the platform is not compared
    /// with a device's here: the caller does that with the handle (or with
    /// [`Wanted`], for a download that asked for one).
    pub(super) fn verify(
        bytes: &[u8],
        signature: &[u8],
        keys: &Keys,
        channel: &Channel,
    ) -> Result<Self, Error> {
        let signature = std::str::from_utf8(signature)
            .map_err(|_| rejected(Message::new("release.signature_invalid")))?;
        let signer = keys
            .signer(bytes, signature)
            .ok_or_else(|| rejected(Message::new("release.signature_invalid")))?;

        let root: Map<String, Value> = serde_json::from_slice(bytes)
            .map_err(|_| rejected(Message::new("release.manifest_not_object")))?;
        let platform = accept(&root, signer, channel)?;

        Ok(Self {
            version: version(&root)?,
            platform,
            signer,
            files: files(&root)?,
        })
    }

    /// Whether this release is newer, as [`compare_versions`] orders them.
    pub(super) fn is_newer_than(&self, other: &Self) -> bool {
        compare_versions(&self.version, &other.version).is_gt()
    }
}

/// What a download asked for, which its verified manifest must hold: a
/// release signed for another version or platform is refused.
#[derive(Debug, Clone, Copy, Default)]
pub(super) struct Wanted<'a> {
    pub(super) version: Option<&'a str>,
    pub(super) platform: Option<Platform>,
}

impl Wanted<'_> {
    pub(super) fn check(&self, manifest: &Manifest) -> Result<(), Error> {
        if let Some(version) = self.version {
            if compare_versions(version, &manifest.version).is_ne() {
                return Err(rejected(
                    Message::new("release.other_version")
                        .with("version", manifest.version.as_str())
                        .with("wanted", version),
                ));
            }
        }
        match self.platform {
            Some(platform) if platform != manifest.platform => Err(rejected(
                Message::new("release.other_platform")
                    .with("platform", manifest.platform.as_str())
                    .with("wanted", platform.as_str()),
            )),
            _ => Ok(()),
        }
    }
}

/// Orders two versions field by field with a missing field as 0 (`4.0.0` =
/// `4.0.0.0` < `4.0.0.57` < `4.0.1`), as `harmony_version_compare` does.
fn compare_versions(mine: &str, theirs: &str) -> Ordering {
    let fields = |version: &str| -> Vec<u64> {
        version
            .split('.')
            .map(|field| field.parse().unwrap_or(0))
            .collect()
    };
    let (mine, theirs) = (fields(mine), fields(theirs));
    let field = |fields: &[u64], index| fields.get(index).copied().unwrap_or(0);
    (0..mine.len().max(theirs.len()))
        .map(|index| field(&mine, index).cmp(&field(&theirs, index)))
        .find(|order| order.is_ne())
        .unwrap_or(Ordering::Equal)
}

/// Whether a manifest of `signer` installs on `channel`
/// (`ota_manifest_accept`): a release key on every channel, unless the
/// manifest has a `dev` object (the release pipeline never writes one); a
/// development key only on the development channel the manifest names in
/// `dev.channel`, with a platform. Returns the platform: absent is `v4`, an
/// unknown one is another system's.
fn accept(root: &Map<String, Value>, signer: Signer, channel: &Channel) -> Result<Platform, Error> {
    let platform = match root.get("platform") {
        None => Platform::V4,
        Some(value) => value
            .as_str()
            .and_then(|name| name.parse().ok())
            .ok_or_else(|| {
                rejected(Message::new("release.other_platform").with("platform", value.clone()))
            })?,
    };

    match signer {
        Signer::Release if root.contains_key("dev") => {
            Err(rejected(Message::new("release.release_key_on_dev_build")))
        }
        Signer::Release => Ok(platform),
        Signer::Development if !channel.is_development() => Err(rejected(
            Message::new("release.dev_build_refused").with("channel", channel.to_string()),
        )),
        Signer::Development if !root.contains_key("platform") => {
            Err(rejected(Message::new("release.dev_build_without_platform")))
        }
        Signer::Development => {
            let built_for = root
                .get("dev")
                .and_then(|dev| dev.get("channel"))
                .and_then(Value::as_str);
            if built_for == Some(channel.to_string().as_str()) {
                Ok(platform)
            } else {
                Err(rejected(
                    Message::new("release.dev_build_other_channel")
                        .with("channel", channel.to_string()),
                ))
            }
        }
    }
}

/// The manifest's `version` without a leading `v`: digits and dots
/// (`ota_manifest_version`).
fn version(root: &Map<String, Value>) -> Result<String, Error> {
    let version = root
        .get("version")
        .and_then(Value::as_str)
        .map(|version| version.trim_start_matches(['v', 'V']))
        .filter(|version| {
            !version.is_empty() && version.bytes().all(|b| b.is_ascii_digit() || b == b'.')
        });
    version
        .map(str::to_owned)
        .ok_or_else(|| rejected(Message::new("release.version_invalid")))
}

/// The `files` object: each path with its size and SHA-256 (the MD5 is the
/// Hub's; the device modules compute theirs).
fn files(root: &Map<String, Value>) -> Result<BTreeMap<String, Entry>, Error> {
    let files = root
        .get("files")
        .and_then(Value::as_object)
        .ok_or_else(|| rejected(Message::new("release.files_invalid")))?;

    files
        .iter()
        .map(|(path, entry)| {
            let size = entry.get("size").and_then(Value::as_u64);
            let sha256 = entry
                .get("sha256")
                .and_then(Value::as_str)
                .filter(|sha| sha.len() == 64 && sha.bytes().all(|b| b.is_ascii_hexdigit()));
            match (relative_path_ok(path), size, sha256) {
                (true, Some(size), Some(sha256)) => Ok((
                    path.clone(),
                    Entry {
                        size,
                        sha256: sha256.to_ascii_lowercase(),
                    },
                )),
                (false, ..) => Err(rejected(
                    Message::new("release.file_outside").with("file", path.as_str()),
                )),
                _ => Err(rejected(
                    Message::new("release.file_entry_invalid").with("file", path.as_str()),
                )),
            }
        })
        .collect()
}

/// A path inside the release folder, with `/` between its parts: not
/// absolute, no empty, `.` or `..` part, no `\` or `:` that another system
/// would read as a separator or a drive.
fn relative_path_ok(path: &str) -> bool {
    path.split('/').all(|part| {
        !part.is_empty() && part != "." && part != ".." && !part.contains(['\\', ':', '\0'])
    })
}

/// The error of a release that does not pass: the release check is a
/// verification, as a step's (`docs/APP_TOOLS_CONTRACTS.md`, 7.4).
pub(super) fn rejected(mismatch: Message) -> Error {
    Error::VerificationFailed { mismatch }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn root(json: Value) -> Map<String, Value> {
        match json {
            Value::Object(map) => map,
            _ => unreachable!("a JSON object"),
        }
    }

    fn reason(error: Error) -> String {
        match error {
            Error::VerificationFailed { mismatch } => mismatch.to_string(),
            other => panic!("not a refused release: {other}"),
        }
    }

    #[test]
    fn the_published_v4_0_0_manifest_verifies_with_the_project_keys() {
        // the manifest of branch ota-beta and of the v4.0.0 release's staging
        let bytes = include_bytes!("../../tests/fixtures/release/manifest-4.0.0.json");
        let signature = include_bytes!("../../tests/fixtures/release/manifest-4.0.0.json.sig");

        let manifest = Manifest::verify(bytes, signature, &Keys::project(), &Channel::Beta)
            .expect("the published manifest verifies");

        assert_eq!(manifest.version, "4.0.0");
        assert_eq!(manifest.platform, Platform::V4);
        assert_eq!(manifest.signer, Signer::Release);
        assert_eq!(manifest.files.len(), 13);
        assert_eq!(
            manifest.files["kernel6/harmony-hub-rootfs.sqfs"].size,
            3_760_128
        );

        let mut changed = bytes.to_vec();
        changed[20] ^= 1;
        let error = Manifest::verify(&changed, signature, &Keys::project(), &Channel::Beta)
            .expect_err("a changed byte");
        assert!(reason(error).starts_with("release.signature_invalid"));
    }

    #[test]
    fn versions_compare_field_by_field_as_on_the_hub() {
        let release = |version: &str| Manifest {
            version: version.to_owned(),
            platform: Platform::V4,
            signer: Signer::Release,
            files: BTreeMap::new(),
        };
        let ordered = ["3.1.2", "4.0.0", "4.0.0.57", "4.0.1", "4.10.0"];
        for pair in ordered.windows(2) {
            assert!(
                release(pair[1]).is_newer_than(&release(pair[0])),
                "{pair:?}"
            );
            assert!(
                !release(pair[0]).is_newer_than(&release(pair[1])),
                "{pair:?}"
            );
        }
        assert!(!release("4.0.0").is_newer_than(&release("4.0.0.0")));
        assert!(!release("4.0.0.0").is_newer_than(&release("4.0.0")));
    }

    #[test]
    fn a_release_of_another_version_or_platform_than_asked_is_refused() {
        let manifest = Manifest {
            version: "4.0.0".to_owned(),
            platform: Platform::V4,
            signer: Signer::Release,
            files: BTreeMap::new(),
        };
        let check = |version, platform| {
            Wanted { version, platform }
                .check(&manifest)
                .map_err(reason)
        };

        assert!(check(None, None).is_ok());
        assert!(check(Some("4.0.0"), Some(Platform::V4)).is_ok());
        assert!(check(Some("4.0.0.0"), None).is_ok());
        assert_eq!(
            check(Some("4.1.0"), None).expect_err("another version"),
            r#"release.other_version (version="4.0.0", wanted="4.1.0")"#
        );
        assert_eq!(
            check(None, Some(Platform::V4Time64)).expect_err("another platform"),
            r#"release.other_platform (platform="v4", wanted="v4-time64")"#
        );
    }

    #[test]
    fn a_release_key_installs_on_every_channel_and_without_platform_means_v4() {
        let manifest = root(serde_json::json!({"version": "3.1.0", "files": {}}));
        for channel in [Channel::Stable, Channel::Beta, Channel::PullRequest(7)] {
            assert_eq!(
                accept(&manifest, Signer::Release, &channel).ok(),
                Some(Platform::V4)
            );
        }
    }

    #[test]
    fn a_release_key_never_signs_a_development_build() {
        let manifest = root(serde_json::json!({"platform": "v4", "dev": null}));
        let error = accept(&manifest, Signer::Release, &Channel::Stable).expect_err("dev object");
        assert!(reason(error).starts_with("release.release_key_on_dev_build"));
    }

    #[test]
    fn a_manifest_for_another_system_is_refused() {
        for platform in [serde_json::json!("v3"), serde_json::json!(4)] {
            let manifest = root(serde_json::json!({ "platform": platform }));
            assert!(accept(&manifest, Signer::Release, &Channel::Stable).is_err());
        }
        let time64 = root(serde_json::json!({"platform": "v4-time64"}));
        assert_eq!(
            accept(&time64, Signer::Release, &Channel::Stable).ok(),
            Some(Platform::V4Time64)
        );
    }

    #[test]
    fn a_development_build_installs_only_on_the_channel_it_names() {
        let manifest = root(serde_json::json!({"platform": "v4", "dev": {"channel": "pr:317"}}));

        assert!(accept(&manifest, Signer::Development, &Channel::PullRequest(317)).is_ok());
        for channel in [
            Channel::Stable,
            Channel::Beta,
            Channel::PullRequest(318),
            Channel::Nightly,
        ] {
            assert!(
                accept(&manifest, Signer::Development, &channel).is_err(),
                "{channel}"
            );
        }

        let no_platform = root(serde_json::json!({"dev": {"channel": "nightly"}}));
        let error =
            accept(&no_platform, Signer::Development, &Channel::Nightly).expect_err("platform");
        assert!(reason(error).starts_with("release.dev_build_without_platform"));
    }

    #[test]
    fn the_version_loses_its_v_and_must_be_digits_and_dots() {
        assert_eq!(
            version(&root(serde_json::json!({"version": "v4.0.0"}))).ok(),
            Some("4.0.0".to_owned())
        );
        for bad in [
            serde_json::json!("4.0.0-beta"),
            serde_json::json!("v"),
            serde_json::json!(4),
        ] {
            assert!(version(&root(serde_json::json!({ "version": bad }))).is_err());
        }
    }

    #[test]
    fn files_need_a_size_and_a_sha256_and_stay_inside_the_release() {
        let sha = "AB".repeat(32);
        let listed =
            |path: &str, entry: Value| files(&root(serde_json::json!({"files": {path: entry}})));

        let good = listed(
            "kernel6/pkg/wifi.tar.gz",
            serde_json::json!({"size": 3, "md5": "x", "sha256": sha}),
        )
        .expect("valid entry");
        assert_eq!(
            good["kernel6/pkg/wifi.tar.gz"],
            Entry {
                size: 3,
                sha256: "ab".repeat(32)
            }
        );

        for path in [
            "/etc/passwd",
            "../x",
            "a/../b",
            "a//b",
            "./a",
            "a\\b",
            "C:x",
            "",
        ] {
            assert!(
                listed(path, serde_json::json!({"size": 3, "sha256": sha})).is_err(),
                "{path}"
            );
        }
        for entry in [
            serde_json::json!({"sha256": sha}),
            serde_json::json!({"size": -1, "sha256": sha}),
            serde_json::json!({"size": 3, "sha256": "ab"}),
            serde_json::json!({"size": 3, "sha256": "zz".repeat(32)}),
        ] {
            assert!(listed("a", entry).is_err());
        }
        assert!(files(&root(serde_json::json!({"files": []}))).is_err());
    }
}
