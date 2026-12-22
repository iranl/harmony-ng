//! Offline bundles: a release's signed staging archive
//! (`ota-staging-v<version>.tar.gz`, written by `scripts/publish_ota.py
//! --staging-tarball`).

use std::fs::File;
use std::io::{self, BufReader, Read};
use std::path::Path;

use flate2::read::GzDecoder;
use tar::{Archive, EntryType};

use super::manifest::{
    rejected, Wanted, MANIFEST_FILE, MANIFEST_MAX, SIGNATURE_FILE, SIGNATURE_MAX,
};
use super::{Release, Staging, Verifier};
use crate::error::Error;
use crate::steps::Message;

/// Reads the archive twice: first the manifest and its signature, which may
/// be anywhere in it, then the files the verified manifest lists. Nothing is
/// written before the signature passed, and only the listed files are.
pub(super) fn open(
    verifier: &Verifier,
    bundle: &Path,
    work: &Path,
    wanted: Wanted,
) -> Result<Release, Error> {
    let failed = |error| {
        Error::io(
            format!("cannot read the bundle {}", bundle.display()),
            error,
        )
    };

    let mut manifest = None;
    let mut signature = None;
    for (name, bytes) in manifest_entries(bundle).map_err(failed)? {
        let (slot, limit) = if name == MANIFEST_FILE {
            (&mut manifest, MANIFEST_MAX)
        } else {
            (&mut signature, SIGNATURE_MAX)
        };
        if slot.is_some() {
            return Err(rejected(
                Message::new("release.file_twice").with("file", name),
            ));
        }
        if bytes.len() as u64 > limit {
            return Err(rejected(
                Message::new("release.file_too_large")
                    .with("file", name)
                    .with("limit", limit),
            ));
        }
        *slot = Some(bytes);
    }
    let missing = |file| rejected(Message::new("release.file_missing").with("file", file));
    let manifest = manifest.ok_or_else(|| missing(MANIFEST_FILE))?;
    let signature = signature.ok_or_else(|| missing(SIGNATURE_FILE))?;
    let mut staging = Staging::new(verifier.manifest(&manifest, &signature, wanted)?, work)?;

    let mut archive = archive(bundle).map_err(failed)?;
    for entry in archive.entries().map_err(failed)? {
        let entry = entry.map_err(failed)?;
        let Some(name) = name(&entry) else { continue };
        if !staging.wants(&name) {
            continue;
        }
        if entry.header().entry_type() != EntryType::Regular {
            return Err(rejected(
                Message::new("release.file_not_plain").with("file", name),
            ));
        }
        staging.store(&name, entry)?;
    }
    staging.finish()
}

/// Each `manifest.json` and `manifest.json.sig` entry with its first bytes,
/// one more than the Hub reads, so that a larger one shows.
fn manifest_entries(bundle: &Path) -> io::Result<Vec<(String, Vec<u8>)>> {
    let mut found = Vec::new();
    for entry in archive(bundle)?.entries()? {
        let entry = entry?;
        let Some(name) = name(&entry) else { continue };
        let limit = match name.as_str() {
            MANIFEST_FILE => MANIFEST_MAX,
            SIGNATURE_FILE => SIGNATURE_MAX,
            _ => continue,
        };
        let mut bytes = Vec::new();
        entry.take(limit + 1).read_to_end(&mut bytes)?;
        found.push((name, bytes));
    }
    Ok(found)
}

fn archive(bundle: &Path) -> io::Result<Archive<GzDecoder<BufReader<File>>>> {
    Ok(Archive::new(GzDecoder::new(BufReader::new(File::open(
        bundle,
    )?))))
}

/// An entry's path as the manifest writes it: `/` between parts, without a
/// leading `./`. `None` for a name that is not UTF-8, which no manifest lists.
fn name<R: Read>(entry: &tar::Entry<'_, R>) -> Option<String> {
    let path = std::str::from_utf8(&entry.path_bytes()).ok()?.to_owned();
    Some(path.strip_prefix("./").map(str::to_owned).unwrap_or(path))
}
