//! Downloads over HTTPS (or plain HTTP from a local mirror): the signature,
//! not the transport, is what the check relies on.

use std::io::{self, Read};
use std::path::Path;
use std::slice;
use std::sync::Arc;
use std::time::Duration;

use super::channel::shown;
use super::manifest::{
    rejected, Manifest, Wanted, MANIFEST_FILE, MANIFEST_MAX, SIGNATURE_FILE, SIGNATURE_MAX,
};
use super::{bundle, Platform, Release, Source, Staging, Verifier};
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
        Source::Folder { url, platform } => {
            from_folders(&agent, verifier, slice::from_ref(url), *platform, work)
        }
        Source::Newest { urls, platform } => from_folders(&agent, verifier, urls, *platform, work),
        Source::GithubRelease(version) => {
            let url = source.to_string();
            let mut archive = tempfile::NamedTempFile::new_in(work).map_err(|error| {
                Error::io(format!("cannot create a file in {}", work.display()), error)
            })?;
            let size = io::copy(&mut open(&agent, &url)?.take(ARCHIVE_MAX + 1), &mut archive)
                .map_err(|error| Error::io(format!("cannot download {url}"), error))?;
            if size > ARCHIVE_MAX {
                return Err(too_large(&url, ARCHIVE_MAX));
            }
            let wanted = Wanted {
                version: Some(version),
                platform: None,
            };
            bundle::open(verifier, archive.path(), work, wanted)
        }
    }
}

/// The newest release for `platform` of `folders`, by the version of its
/// verified manifest; the first folder wins a tie. A folder without a
/// release (an answer 404: the beta branch may not exist yet) is passed
/// over; any other failure, a manifest that does not pass its check or a
/// folder that cannot be reached, stops the download, so that an outage
/// does not silently give an older release.
fn from_folders(
    agent: &ureq::Agent,
    verifier: &Verifier,
    folders: &[String],
    platform: Platform,
    work: &Path,
) -> Result<Release, Error> {
    let wanted = Wanted {
        version: None,
        platform: Some(platform),
    };
    let mut newest: Option<(Manifest, &str)> = None;
    let mut absent = None;
    for folder in folders {
        let manifest = match signed_manifest(agent, verifier, folder, wanted) {
            Ok(manifest) => manifest,
            Err(Error::Io(error)) if error.kind() == io::ErrorKind::NotFound => {
                absent = Some(Error::Io(error));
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
        return Err(absent.unwrap_or_else(|| Error::InvalidArguments {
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
/// rules pass. Only a 404 on the manifest means that the folder has no
/// release; a manifest without its signature is `release.file_missing`.
fn signed_manifest(
    agent: &ureq::Agent,
    verifier: &Verifier,
    folder: &str,
    wanted: Wanted,
) -> Result<Manifest, Error> {
    let manifest = fetch_small(agent, &format!("{folder}/{MANIFEST_FILE}"), MANIFEST_MAX)?;
    let signature = fetch_small(agent, &format!("{folder}/{SIGNATURE_FILE}"), SIGNATURE_MAX)
        .map_err(|error| match error {
            Error::Io(error) if error.kind() == io::ErrorKind::NotFound => {
                rejected(Message::new("release.file_missing").with("file", SIGNATURE_FILE))
            }
            error => error,
        })?;
    verifier.manifest(&manifest, &signature, wanted)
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

/// The body of `url`; an answer other than 2xx is an error, of the kind
/// [`io::ErrorKind::NotFound`] for a 404. Messages show the address without
/// its user and password.
fn open(agent: &ureq::Agent, url: &str) -> Result<impl Read, Error> {
    let response = agent.get(url).call().map_err(|error| {
        let kind = match error {
            ureq::Error::StatusCode(404) => io::ErrorKind::NotFound,
            _ => io::ErrorKind::Other,
        };
        Error::io(
            format!("cannot download {}", shown(url)),
            io::Error::new(kind, error),
        )
    })?;
    Ok(response.into_body().into_reader())
}

/// A file of up to `limit` bytes, the manifest or its signature.
fn fetch_small(agent: &ureq::Agent, url: &str, limit: u64) -> Result<Vec<u8>, Error> {
    let mut bytes = Vec::new();
    open(agent, url)?
        .take(limit + 1)
        .read_to_end(&mut bytes)
        .map_err(|error| Error::io(format!("cannot download {}", shown(url)), error))?;
    if bytes.len() as u64 > limit {
        return Err(too_large(url, limit));
    }
    Ok(bytes)
}

fn too_large(url: &str, limit: u64) -> Error {
    rejected(
        Message::new("release.file_too_large")
            .with("file", shown(url))
            .with("limit", limit),
    )
}
