//! The release module against releases signed with a test key: offline
//! bundles (the staging archive `scripts/publish_ota.py` writes) and
//! downloads from a release folder served over HTTP in this process.

use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::thread;

use flate2::write::GzEncoder;
use flate2::Compression;
use hng_core::error::Error;
use hng_core::release::{Channel, Keys, Platform, Release, Signer, Source, Verifier};
use ring::signature::{Ed25519KeyPair, KeyPair};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use tempfile::TempDir;

const RELEASE_SEED: [u8; 32] = [1; 32];
const DEVELOPMENT_SEED: [u8; 32] = [2; 32];
const OTHER_SEED: [u8; 32] = [3; 32];

const HUB_UTIL: &[u8] = b"hub_util program";
const KERNEL: &[u8] = b"kernel image";

fn key(seed: [u8; 32]) -> Ed25519KeyPair {
    Ed25519KeyPair::from_seed_unchecked(&seed).expect("a test key")
}

fn test_keys() -> Keys {
    let public = |seed| {
        key(seed)
            .public_key()
            .as_ref()
            .try_into()
            .expect("32 bytes")
    };
    Keys::new(vec![public(RELEASE_SEED)], vec![public(DEVELOPMENT_SEED)])
}

fn verifier(channel: Channel) -> Verifier {
    Verifier::new(test_keys(), channel)
}

fn sha256(bytes: &[u8]) -> String {
    Sha256::digest(bytes)
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

/// A release folder as `publish_ota.py` stages it: the files, the manifest
/// (with `extra` fields) and its signature by `seed`.
struct Folder {
    dir: TempDir,
    /// Where its bundle goes.
    out: TempDir,
}

impl Folder {
    fn signed(seed: [u8; 32], extra: Value) -> Self {
        let dir = tempfile::tempdir().expect("a temporary folder");
        let files = [
            ("bin/mips/hub_util", HUB_UTIL),
            ("kernel6/harmony-hub-flash.uImage", KERNEL),
        ];
        let mut listed = serde_json::Map::new();
        for (name, content) in files {
            let path = dir.path().join(name);
            fs::create_dir_all(path.parent().expect("a parent")).expect("folders");
            fs::write(&path, content).expect("a file");
            listed.insert(
                name.to_owned(),
                json!({"size": content.len(), "md5": "unused", "sha256": sha256(content)}),
            );
        }
        let mut manifest = json!({"version": "4.0.1", "ota_installable": true, "files": listed});
        manifest
            .as_object_mut()
            .expect("an object")
            .extend(extra.as_object().cloned().unwrap_or_default());
        let folder = Self {
            dir,
            out: tempfile::tempdir().expect("a temporary folder"),
        };
        folder.write(
            "manifest.json",
            &serde_json::to_vec_pretty(&manifest).expect("JSON"),
        );
        folder.sign(seed);
        folder.write("release.json", b"{}");
        folder
    }

    fn release(extra: Value) -> Self {
        Self::signed(RELEASE_SEED, extra)
    }

    fn path(&self, name: &str) -> PathBuf {
        self.dir.path().join(name)
    }

    fn write(&self, name: &str, content: &[u8]) {
        fs::write(self.path(name), content).expect("a file");
    }

    fn sign(&self, seed: [u8; 32]) {
        let manifest = fs::read(self.path("manifest.json")).expect("the manifest");
        let signature: String = key(seed)
            .sign(&manifest)
            .as_ref()
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect();
        self.write("manifest.json.sig", format!("{signature}\n").as_bytes());
    }

    /// The folder as a staging archive, its entries under `./` (as
    /// `tar -C folder .` writes them), with `more` entries after it.
    fn bundle(&self, more: impl FnOnce(&mut tar::Builder<GzEncoder<fs::File>>)) -> PathBuf {
        let path = self.out.path().join("ota-staging-v4.0.1.tar.gz");
        let file = fs::File::create(&path).expect("the bundle");
        let mut archive = tar::Builder::new(GzEncoder::new(file, Compression::fast()));
        archive
            .append_dir_all(".", self.dir.path())
            .expect("the folder");
        more(&mut archive);
        archive.into_inner().expect("tar").finish().expect("gzip");
        path
    }
}

fn reason(result: Result<Release, Error>) -> String {
    match result {
        Err(Error::VerificationFailed { mismatch }) => mismatch.to_string(),
        Err(other) => panic!("not a refused release: {other}"),
        Ok(release) => panic!("release {} accepted", release.version()),
    }
}

fn work() -> TempDir {
    tempfile::tempdir().expect("a work folder")
}

fn is_empty(dir: &Path) -> bool {
    fs::read_dir(dir).expect("the folder").next().is_none()
}

#[test]
fn a_signed_bundle_gives_its_files_with_their_signed_sha256() {
    let folder = Folder::release(json!({"platform": "v4-time64"}));
    let bundle = folder.bundle(|_| {});
    let work = work();

    let release = verifier(Channel::Stable)
        .open(&bundle, work.path())
        .expect("verified");

    assert_eq!(release.version(), "4.0.1");
    assert_eq!(release.platform(), Platform::V4Time64);
    assert_eq!(release.signer(), Signer::Release);
    let names: Vec<&str> = release.files().iter().map(|file| file.name()).collect();
    assert_eq!(
        names,
        ["bin/mips/hub_util", "kernel6/harmony-hub-flash.uImage"]
    );
    let hub_util = release.file("bin/mips/hub_util").expect("listed");
    assert_eq!(hub_util.sha256(), sha256(HUB_UTIL));
    assert_eq!(hub_util.size(), HUB_UTIL.len() as u64);
    assert_eq!(fs::read(hub_util.path()).expect("copied"), HUB_UTIL);
    assert!(hub_util.path().starts_with(release.folder()));
    // what the manifest does not list is not copied
    assert!(!release.folder().join("release.json").exists());

    drop(release);
    assert!(is_empty(work.path()), "the release's folder goes with it");
}

#[test]
fn a_file_changed_after_signing_is_refused_and_nothing_is_left() {
    let folder = Folder::release(json!({}));
    folder.write("kernel6/harmony-hub-flash.uImage", b"kernel imagf");
    let work = work();

    let reason = reason(verifier(Channel::Stable).open(&folder.bundle(|_| {}), work.path()));

    assert!(
        reason.contains("kernel6/harmony-hub-flash.uImage"),
        "{reason}"
    );
    assert!(
        reason.starts_with("release.file_sha256_differs"),
        "{reason}"
    );
    assert!(is_empty(work.path()));
}

#[test]
fn a_file_of_another_size_is_refused() {
    let folder = Folder::release(json!({}));
    folder.write("bin/mips/hub_util", b"hub_util program and more");

    let reason = reason(verifier(Channel::Stable).open(&folder.bundle(|_| {}), work().path()));

    assert!(reason.contains("bin/mips/hub_util"), "{reason}");
    assert!(reason.starts_with("release.file_size_differs"), "{reason}");
}

#[test]
fn a_manifest_changed_after_signing_or_signed_with_another_key_is_refused() {
    let changed = Folder::release(json!({}));
    let manifest = fs::read_to_string(changed.path("manifest.json")).expect("manifest");
    changed.write(
        "manifest.json",
        manifest.replace("4.0.1", "4.0.2").as_bytes(),
    );
    let other = Folder::signed(OTHER_SEED, json!({}));

    for folder in [changed, other] {
        let reason = reason(verifier(Channel::Stable).open(&folder.bundle(|_| {}), work().path()));
        assert!(reason.starts_with("release.signature_invalid"), "{reason}");
    }
}

#[test]
fn a_bundle_without_signature_or_with_a_missing_file_is_refused() {
    let unsigned = Folder::release(json!({}));
    fs::remove_file(unsigned.path("manifest.json.sig")).expect("removed");
    let reason_unsigned =
        reason(verifier(Channel::Stable).open(&unsigned.bundle(|_| {}), work().path()));
    assert!(
        reason_unsigned.contains("manifest.json.sig"),
        "{reason_unsigned}"
    );

    let incomplete = Folder::release(json!({}));
    fs::remove_file(incomplete.path("bin/mips/hub_util")).expect("removed");
    let reason_incomplete =
        reason(verifier(Channel::Stable).open(&incomplete.bundle(|_| {}), work().path()));
    assert!(
        reason_incomplete.contains(r#"release.file_missing (file="bin/mips/hub_util")"#),
        "{reason_incomplete}"
    );
}

#[test]
fn a_listed_file_twice_or_as_a_link_in_the_bundle_is_refused() {
    let twice = Folder::release(json!({}));
    let bundle = twice.bundle(|archive| {
        let mut header = tar::Header::new_gnu();
        header.set_size(HUB_UTIL.len() as u64);
        header.set_cksum();
        archive
            .append_data(&mut header, "bin/mips/hub_util", HUB_UTIL)
            .expect("an entry");
    });
    let reason_twice = reason(verifier(Channel::Stable).open(&bundle, work().path()));
    assert!(
        reason_twice.starts_with("release.file_twice"),
        "{reason_twice}"
    );

    let link = Folder::release(json!({}));
    fs::remove_file(link.path("bin/mips/hub_util")).expect("removed");
    let bundle = link.bundle(|archive| {
        let mut header = tar::Header::new_gnu();
        header.set_entry_type(tar::EntryType::Symlink);
        header.set_size(0);
        archive
            .append_link(&mut header, "bin/mips/hub_util", "/etc/passwd")
            .expect("a link");
    });
    let reason_link = reason(verifier(Channel::Stable).open(&bundle, work().path()));
    assert!(
        reason_link.starts_with("release.file_not_plain"),
        "{reason_link}"
    );
}

#[test]
fn a_development_build_opens_only_on_the_channel_it_names() {
    let folder = Folder::signed(
        DEVELOPMENT_SEED,
        json!({"platform": "v4", "dev": {"channel": "pr:5"}}),
    );
    let bundle = folder.bundle(|_| {});

    let release = verifier(Channel::PullRequest(5))
        .open(&bundle, work().path())
        .expect("its own channel");
    assert_eq!(release.signer(), Signer::Development);

    let reason = reason(verifier(Channel::Stable).open(&bundle, work().path()));
    assert!(
        reason.contains(r#"release.dev_build_refused (channel="stable")"#),
        "{reason}"
    );
}

#[test]
fn an_unreadable_bundle_is_an_io_error() {
    let missing = work().path().join("ota-staging-v4.0.1.tar.gz");
    let error = verifier(Channel::Stable)
        .open(&missing, work().path())
        .expect_err("no bundle");
    assert_eq!(error.exit_code(), 4);
}

fn folder(url: String) -> Source {
    Source::Folder {
        url,
        platform: Platform::V4,
    }
}

fn newest(urls: Vec<String>) -> Source {
    Source::Newest {
        urls,
        platform: Platform::V4,
    }
}

/// Serves `root` over HTTP/1.1 on 127.0.0.1, one request per connection, as
/// a release mirror. Returns its base URL.
fn serve(root: PathBuf) -> String {
    let listener = TcpListener::bind("127.0.0.1:0").expect("a port");
    let url = format!("http://{}", listener.local_addr().expect("an address"));
    thread::spawn(move || {
        for stream in listener.incoming() {
            let Ok(mut stream) = stream else { return };
            let mut request = String::new();
            let mut reader = BufReader::new(&stream);
            reader.read_line(&mut request).expect("a request line");
            while reader.read_line(&mut String::new()).is_ok_and(|n| n > 2) {}
            let path = request
                .split(' ')
                .nth(1)
                .unwrap_or("/")
                .trim_start_matches('/');
            let answer = match fs::read(root.join(path)) {
                Ok(body) => [
                    format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        body.len()
                    )
                    .into_bytes(),
                    body,
                ]
                .concat(),
                Err(_) => {
                    b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                        .to_vec()
                }
            };
            let _ = stream.write_all(&answer);
        }
    });
    url
}

#[test]
fn a_release_folder_downloads_and_verifies() {
    let folder = Folder::release(json!({"platform": "v4"}));
    let source = Source::for_channel(
        &Channel::Stable,
        Platform::V4,
        Some(&serve(folder.path(""))),
    )
    .expect("a mirror");

    let work = work();

    let release = verifier(Channel::Stable)
        .download(&source, work.path())
        .expect("verified");

    assert_eq!(release.version(), "4.0.1");
    let kernel = release
        .file("kernel6/harmony-hub-flash.uImage")
        .expect("listed");
    assert_eq!(fs::read(kernel.path()).expect("downloaded"), KERNEL);
}

#[test]
fn a_changed_or_missing_file_on_a_mirror_is_refused_and_nothing_is_left() {
    let changed = Folder::release(json!({}));
    changed.write("bin/mips/hub_util", b"hub_util progran");
    let work = work();
    let source = folder(serve(changed.path("")));

    let reason = reason(verifier(Channel::Stable).download(&source, work.path()));
    assert!(reason.contains("bin/mips/hub_util"), "{reason}");
    assert!(is_empty(work.path()));

    let incomplete = Folder::release(json!({}));
    fs::remove_file(incomplete.path("kernel6/harmony-hub-flash.uImage")).expect("removed");
    let source = folder(serve(incomplete.path("")));
    let error = verifier(Channel::Stable)
        .download(&source, work.path())
        .expect_err("a 404");
    assert_eq!(error.exit_code(), 4, "{error}");
    assert!(is_empty(work.path()));
}

#[test]
fn the_newest_release_of_several_folders_is_taken_as_the_beta_channel_does() {
    let beta = Folder::release(json!({"version": "4.1.0"}));
    let stable = Folder::release(json!({"version": "4.0.2"}));
    let newer_stable = Folder::release(json!({"version": "4.1.0.1"}));
    let (beta, stable, newer_stable) = (
        serve(beta.path("")),
        serve(stable.path("")),
        serve(newer_stable.path("")),
    );
    let newest = |folders: [&String; 2]| {
        let source = newest(folders.map(String::clone).to_vec());
        let work = work();
        let release = verifier(Channel::Beta)
            .download(&source, work.path())
            .expect("verified");
        release.version().to_owned()
    };

    assert_eq!(newest([&beta, &stable]), "4.1.0");
    assert_eq!(newest([&beta, &newer_stable]), "4.1.0.1");
}

#[test]
fn a_folder_without_a_release_is_passed_over_but_a_refused_one_stops() {
    let empty = tempfile::tempdir().expect("a temporary folder");
    let stable = Folder::release(json!({"version": "4.0.2"}));
    let other_key = Folder::signed(OTHER_SEED, json!({"version": "4.9.0"}));
    let unsigned = Folder::release(json!({"version": "4.0.3"}));
    fs::remove_file(unsigned.path("manifest.json.sig")).expect("removed");
    let (empty, stable, other_key, unsigned) = (
        serve(empty.path().to_owned()),
        serve(stable.path("")),
        serve(other_key.path("")),
        serve(unsigned.path("")),
    );

    let release = verifier(Channel::Beta)
        .download(&newest(vec![empty, stable.clone()]), work().path())
        .expect("the stable folder");
    assert_eq!(release.version(), "4.0.2");

    let refused = reason(
        verifier(Channel::Beta).download(&newest(vec![other_key, stable.clone()]), work().path()),
    );
    assert!(
        refused.starts_with("release.signature_invalid"),
        "{refused}"
    );

    // a half-published release is not a folder without a release
    let half = reason(
        verifier(Channel::Beta).download(&newest(vec![unsigned, stable.clone()]), work().path()),
    );
    assert_eq!(half, r#"release.file_missing (file="manifest.json.sig")"#);

    // a folder that cannot be reached is not a folder without a release
    // a port that was free a moment ago: its listener is closed again
    let closed = TcpListener::bind("127.0.0.1:0")
        .and_then(|listener| listener.local_addr())
        .map(|address| format!("http://{address}"))
        .expect("a port");
    let error = verifier(Channel::Beta)
        .download(&newest(vec![closed, stable]), work().path())
        .expect_err("an unreachable folder");
    assert_eq!(error.exit_code(), 4, "{error}");
}

#[test]
fn a_release_of_another_platform_than_asked_is_refused() {
    let folder = Folder::release(json!({"platform": "v4"}));
    let source = Source::for_channel(
        &Channel::Stable,
        Platform::V4Time64,
        Some(&serve(folder.path(""))),
    )
    .expect("a mirror");
    let work = work();

    let reason = reason(verifier(Channel::Stable).download(&source, work.path()));
    assert_eq!(
        reason,
        r#"release.other_platform (platform="v4", wanted="v4-time64")"#
    );
    assert!(is_empty(work.path()));
}

#[test]
fn a_mirror_password_is_not_shown_in_errors() {
    let empty = tempfile::tempdir().expect("a temporary folder");
    let mirror = serve(empty.path().to_owned()).replace("http://", "http://bob:hunter2@");
    let source =
        Source::for_channel(&Channel::Stable, Platform::V4, Some(&mirror)).expect("a mirror");

    let error = verifier(Channel::Stable)
        .download(&source, work().path())
        .expect_err("a 404");
    assert_eq!(error.exit_code(), 4);
    assert!(!error.to_string().contains("hunter2"), "{error}");
    assert!(!source.to_string().contains("hunter2"), "{source}");
}
