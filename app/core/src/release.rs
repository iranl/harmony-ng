//! Release download, offline bundles and the check of the signed manifest.
//!
//! The boundary of `docs/APP_TOOLS_CONTRACTS.md` sections 1 and 6.5: this
//! module downloads a release or opens an offline bundle, checks it, and hands
//! the device steps a [`Release`] whose every file passed; nothing unverified
//! leaves it.
//!
//! The format is the one the Hub's own updater checks
//! (`payload/source/ota_verify.c`), written by `scripts/publish_ota.py`:
//!
//! - `manifest.json`: the `version`, the `platform` (`v4` when absent) and,
//!   under `files`, the `size` and `sha256` of every file by its path in the
//!   release (`bin/mips/hub_util`, `kernel6/harmony-hub-flash.uImage`, ...);
//! - `manifest.json.sig`: the Ed25519 signature of the exact manifest bytes,
//!   as 128 hexadecimal characters, by one of the project's [`Keys`] (the keys
//!   of `payload/source/ota_keys.h`);
//! - the channel rules of `ota_manifest_accept`: a release key installs on
//!   every [`Channel`], a development key only on the development channel the
//!   manifest names.
//!
//! A release comes from a [`Source`]: a folder laid out as the release
//! branches (`ota4`, `ota-beta`, the development builds, or the mirror of the
//! update source setting; the beta channel takes the newer release of
//! `ota-beta` and `ota4`, as a Hub does), or a GitHub release's signed
//! staging archive (`ota-staging-v<version>.tar.gz`), which is also the
//! offline bundle [`Verifier::open`] takes. A download must hold what it
//! asked for: the platform of the folder, the version of the GitHub release.
//! The release zips
//! (`harmony-hub-v<version>.zip`) are not signed, so they are not accepted.

mod bundle;
mod channel;
mod download;
mod keys;
mod manifest;

use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};

use serde::Serialize;
use tempfile::TempDir;

pub use channel::{Channel, Platform, Source};
pub use keys::{Keys, Signer};

use crate::error::Error;
use crate::output::Output;
use crate::ssh::{ChecksumAlgorithm, Hasher};
use crate::steps::Message;
use manifest::{rejected, Manifest, Wanted};

/// Checks releases with a set of keys for one update channel.
#[derive(Debug, Clone)]
pub struct Verifier {
    keys: Keys,
    channel: Channel,
}

impl Verifier {
    /// A verifier for `channel`; [`Keys::project`] in every use but tests.
    pub fn new(keys: Keys, channel: Channel) -> Self {
        Self { keys, channel }
    }

    /// Opens an offline bundle, a release's signed staging archive
    /// (`ota-staging-v<version>.tar.gz`), and copies its files into a new
    /// folder under `work`, which the [`Release`] owns.
    pub fn open(&self, bundle: &Path, work: &Path) -> Result<Release, Error> {
        bundle::open(self, bundle, work, Wanted::default())
    }

    /// Downloads a release from `source` into a new folder under `work`,
    /// which the [`Release`] owns.
    pub fn download(&self, source: &Source, work: &Path) -> Result<Release, Error> {
        download::download(self, source, work)
    }

    /// The manifest, once its signature, the channel rules and what the
    /// caller asked for pass.
    fn manifest(&self, bytes: &[u8], signature: &[u8], wanted: Wanted) -> Result<Manifest, Error> {
        let manifest = Manifest::verify(bytes, signature, &self.keys, &self.channel)?;
        wanted.check(&manifest)?;
        Ok(manifest)
    }
}

/// A verified release: its signed version and platform, and its files, each
/// on this computer with the SHA-256 and size its signed manifest gives.
///
/// The files live in a folder the handle owns and removes when dropped.
#[derive(Debug, Serialize)]
pub struct Release {
    version: String,
    platform: Platform,
    signer: Signer,
    files: Vec<Artifact>,
    #[serde(skip)]
    folder: TempDir,
}

impl Release {
    /// The release's version, such as `4.0.0`.
    pub fn version(&self) -> &str {
        &self.version
    }

    /// The system its programs run on: a deploy refuses a release whose
    /// platform is not the device's (`docs/APP_TOOLS_CONTRACTS.md`, 6.5).
    pub fn platform(&self) -> Platform {
        self.platform
    }

    /// Which keys signed it.
    pub fn signer(&self) -> Signer {
        self.signer
    }

    /// Every file of the release, by path.
    pub fn files(&self) -> &[Artifact] {
        &self.files
    }

    /// The file at this path in the release, such as `hub_ota.tar.gz`.
    pub fn file(&self, name: &str) -> Option<&Artifact> {
        self.files.iter().find(|file| file.name == name)
    }

    /// The folder that holds the files.
    pub fn folder(&self) -> &Path {
        self.folder.path()
    }
}

impl Output for Release {
    fn render_text(&self) -> String {
        let mut lines = vec![
            format!("version: {}", self.version),
            format!("platform: {}", self.platform),
            format!("signer: {}", self.signer.as_str()),
            format!("files: {}, all verified", self.files.len()),
        ];
        lines.extend(
            self.files
                .iter()
                .map(|file| format!("  {}  {:>10}  {}", file.sha256, file.size, file.name)),
        );
        lines.join("\n")
    }
}

/// A file of a verified release.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Artifact {
    name: String,
    sha256: String,
    size: u64,
    #[serde(skip)]
    path: PathBuf,
}

impl Artifact {
    /// Its path in the release, such as `bin/mips/hub_util`.
    pub fn name(&self) -> &str {
        &self.name
    }

    /// Its SHA-256 from the signed manifest, in lowercase hexadecimal.
    pub fn sha256(&self) -> &str {
        &self.sha256
    }

    /// Its size in bytes.
    pub fn size(&self) -> u64 {
        self.size
    }

    /// Where it is on this computer.
    pub fn path(&self) -> &Path {
        &self.path
    }
}

/// A verified manifest and the files copied so far into the release's
/// folder: each file is checked as it is written.
struct Staging {
    manifest: Manifest,
    folder: TempDir,
    files: BTreeMap<String, Artifact>,
}

impl Staging {
    fn new(manifest: Manifest, work: &Path) -> Result<Self, Error> {
        let folder = tempfile::Builder::new()
            .prefix("hng-release-")
            .tempdir_in(work)
            .map_err(|error| {
                Error::io(
                    format!("cannot create a folder in {}", work.display()),
                    error,
                )
            })?;
        Ok(Self {
            manifest,
            folder,
            files: BTreeMap::new(),
        })
    }

    /// Whether the manifest lists this path.
    fn wants(&self, name: &str) -> bool {
        self.manifest.files.contains_key(name)
    }

    /// Copies the file `name` the manifest lists from `content` and checks
    /// its size and SHA-256.
    fn store(&mut self, name: &str, content: impl Read) -> Result<(), Error> {
        let entry =
            self.manifest.files.get(name).ok_or_else(|| {
                rejected(Message::new("release.file_unlisted").with("file", name))
            })?;
        if self.files.contains_key(name) {
            return Err(rejected(
                Message::new("release.file_twice").with("file", name),
            ));
        }

        let path = self.folder.path().join(name);
        let written = write_hashed(&path, content.take(entry.size.saturating_add(1)))
            .map_err(|error| Error::io(format!("cannot copy {name}"), error))?;
        match written {
            (size, _) if size != entry.size => Err(rejected(
                Message::new("release.file_size_differs")
                    .with("file", name)
                    .with("size", size)
                    .with("signed", entry.size),
            )),
            (_, sha256) if sha256 != entry.sha256 => Err(rejected(
                Message::new("release.file_sha256_differs").with("file", name),
            )),
            (size, sha256) => {
                let file = Artifact {
                    name: name.to_owned(),
                    sha256,
                    size,
                    path,
                };
                self.files.insert(name.to_owned(), file);
                Ok(())
            }
        }
    }

    /// The release, once every file of the manifest is copied.
    fn finish(self) -> Result<Release, Error> {
        if let Some(missing) = self
            .manifest
            .files
            .keys()
            .find(|name| !self.files.contains_key(*name))
        {
            return Err(rejected(
                Message::new("release.file_missing").with("file", missing.as_str()),
            ));
        }
        Ok(Release {
            version: self.manifest.version,
            platform: self.manifest.platform,
            signer: self.manifest.signer,
            files: self.files.into_values().collect(),
            folder: self.folder,
        })
    }
}

/// Writes `content` to a new file at `path`, creating its folders, and
/// returns its size and SHA-256 in lowercase hexadecimal.
fn write_hashed(path: &Path, mut content: impl Read) -> io::Result<(u64, String)> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)?;
    }
    let mut file = Hashed {
        file: File::create_new(path)?,
        hasher: Hasher::new(ChecksumAlgorithm::Sha256),
    };
    let size = io::copy(&mut content, &mut file)?;
    file.flush()?;
    Ok((size, file.hasher.finish().hex))
}

/// A file that hashes what is written to it.
struct Hashed {
    file: File,
    hasher: Hasher,
}

impl Write for Hashed {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        let written = self.file.write(bytes)?;
        self.hasher.update(&bytes[..written]);
        Ok(written)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.file.flush()
    }
}
