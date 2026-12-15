//! Downloads over HTTPS (or plain HTTP from a local mirror): the signature,
//! not the transport, is what the check relies on.

use std::io::{self, Read};
use std::path::Path;
use std::slice;
use std::sync::Arc;
use std::time::Duration;

use super::manifest::{
    rejected, Manifest, MANIFEST_FILE, MANIFEST_MAX, SIGNATURE_FILE, SIGNATURE_MAX,
};
use super::{bundle, Release, Source, Staging, Verifier};
use crate::error::Error;
use crate::steps::Message;

/// The largest staging archive taken from a GitHub release; v4.0.0's is 9 MB.
const ARCHIVE_MAX: u64 = 512 * 1024 * 1024;

pub(super) fn download(
    verifier: &Verifier,
    source: &Source,
    work: &Path,
) -> Result<Release, Error> {
    let agent = agent();
    match source {
        Source::Folder(folder) => from_folders(&agent, verifier, slice::from_ref(folder), work),
        Source::Newest(folders) => from_folders(&agent, verifier, folders, work),
        Source::GithubRelease(_) => {
            let url = source.to_string();
            let mut archive = tempfile::NamedTempFile::new_in(work).map_err(|error| {
                Error::io(format!("cannot create a file in {}", work.display()), error)
            })?;
            io::copy(&mut open(&agent, &url)?.take(ARCHIVE_MAX), &mut archive)
                .map_err(|error| Error::io(format!("cannot download {url}"), error))?;
            bundle::open(verifier, archive.path(), work)
        }
    }
}

/// The newest release of `folders`, by the version of its verified
/// manifest; the first folder wins a tie. A folder whose manifest cannot be
/// downloaded is passed over (the beta branch may not exist yet), but one
/// whose manifest does not pass its check stops the download.
fn from_folders(
    agent: &ureq::Agent,
    verifier: &Verifier,
    folders: &[String],
    work: &Path,
) -> Result<Release, Error> {
    let mut newest: Option<(Manifest, &str)> = None;
    let mut unreachable = None;
    for folder in folders {
        let manifest = match signed_manifest(agent, verifier, folder) {
            Ok(manifest) => manifest,
            Err(error @ Error::Io(_)) => {
                unreachable = Some(error);
                continue;
            }
            Err(error) => return Err(error),
        };
        if newest
            .as_ref()
            .is_none_or(|(best, _)| manifest.is_newer_than(best))
        {
            newest = Some((manifest, folder));
        }
    }
    let Some((manifest, folder)) = newest else {
        return Err(unreachable.unwrap_or_else(|| Error::InvalidArguments {
            message: "no release folder to download from".to_owned(),
        }));
    };

    let mut staging = Staging::new(manifest, work)?;
    let names: Vec<String> = staging.manifest.files.keys().cloned().collect();
    for name in names {
        staging.store(&name, open(agent, &format!("{folder}/{name}"))?)?;
    }
    staging.finish()
}

/// The manifest of a release folder, once its signature and the channel
/// rules pass.
fn signed_manifest(
    agent: &ureq::Agent,
    verifier: &Verifier,
    folder: &str,
) -> Result<Manifest, Error> {
    let manifest = fetch_small(agent, &format!("{folder}/{MANIFEST_FILE}"), MANIFEST_MAX)?;
    let signature = fetch_small(agent, &format!("{folder}/{SIGNATURE_FILE}"), SIGNATURE_MAX)?;
    verifier.manifest(&manifest, &signature)
}

/// An HTTP client on rustls with ring, as the SSH client, and Mozilla's root
/// certificates. A stalled transfer fails after a minute without data.
fn agent() -> ureq::Agent {
    // rustls 0.23.48 deprecates `rustls::crypto::ring::default_provider` for
    // its lack of post-quantum key exchange. That protects the privacy of a
    // transfer, which a public release does not need, and the other provider
    // is aws-lc, which this workspace avoids.
    #[allow(deprecated)]
    let ring = rustls::crypto::ring::default_provider();
    let tls = ureq::tls::TlsConfig::builder()
        .unversioned_rustls_crypto_provider(Arc::new(ring))
        .build();
    ureq::Agent::config_builder()
        .tls_config(tls)
        .user_agent(format!("hng/{}", crate::version::VERSION))
        .timeout_connect(Some(Duration::from_secs(30)))
        .timeout_per_read(Some(Duration::from_secs(60)))
        .build()
        .new_agent()
}

/// The body of `url`; an answer other than 2xx is an error.
fn open(agent: &ureq::Agent, url: &str) -> Result<impl Read, Error> {
    let response = agent
        .get(url)
        .call()
        .map_err(|error| Error::io(format!("cannot download {url}"), io::Error::other(error)))?;
    Ok(response.into_body().into_reader())
}

/// A file of up to `limit` bytes, the manifest or its signature.
fn fetch_small(agent: &ureq::Agent, url: &str, limit: u64) -> Result<Vec<u8>, Error> {
    let mut bytes = Vec::new();
    open(agent, url)?
        .take(limit + 1)
        .read_to_end(&mut bytes)
        .map_err(|error| Error::io(format!("cannot download {url}"), error))?;
    if bytes.len() as u64 > limit {
        return Err(rejected(
            Message::new("release.file_too_large")
                .with("file", url)
                .with("limit", limit),
        ));
    }
    Ok(bytes)
}
