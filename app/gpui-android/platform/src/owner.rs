//! The Android app imports only an existing owner's Ed25519 key. It never
//! provisions a new SSH key on a device. The normal private-key path refers to
//! an opaque Keystore record ID. No decrypted private file is staged.
use super::{files, vault::Scope, with_host, Reply};
use hng_core::{owner_key, ssh::KeyPair};
use sha2::{Digest, Sha256};
use std::{
    fs,
    path::{Path, PathBuf},
};

const NAME: &str = "harmony_owner_android";
const ERROR: &str =
    "Could not protect the owner key. Check Android Keystore and available storage.";
const FILE_ERROR: &str =
    "Choose a readable local file. If this device has no file picker, use Setup on your computer.";

pub fn register() {
    if let Some(dir) = files() {
        hng_core::android::register(dir, read_key);
    }
}

/// The path is derived from the registered app directory without any I/O.
pub fn marker() -> Option<PathBuf> {
    Some(owner_key::ssh_dir().ok()?.join(NAME))
}

// Serialize changes to the Android copy. A confirmation is tied to the
// exact files and vault records displayed when the owner opened the review.
static CHANGES: std::sync::Mutex<()> = std::sync::Mutex::new(());

#[derive(Clone, PartialEq, Eq)]
pub struct LocalCopy {
    files: [Option<[u8; 32]>; 2],
    records: Vec<String>,
    pub usable: bool,
}

impl LocalCopy {
    pub fn present(&self) -> bool {
        !self.records.is_empty() || self.files.iter().any(Option::is_some)
    }
}

fn file_digest(path: &Path) -> Result<Option<[u8; 32]>, &'static str> {
    match path.symlink_metadata() {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Ok(m) if m.is_file() && m.len() <= 16384 => Ok(Some(
            Sha256::digest(fs::read(path).map_err(|_| ERROR)?).into(),
        )),
        _ => Err(ERROR),
    }
}

fn inspect() -> Result<LocalCopy, &'static str> {
    let path = marker().ok_or(ERROR)?;
    let files = [
        file_digest(&path)?,
        file_digest(&path.with_extension("pub"))?,
    ];
    let records = Scope::Owner.list().map_err(|_| ERROR)?;
    let usable = files.iter().all(Option::is_some) && read_key(&path).is_some();
    Ok(LocalCopy {
        files,
        records,
        usable,
    })
}

pub fn local_copy() -> Result<LocalCopy, &'static str> {
    let _guard = CHANGES.lock().map_err(|_| ERROR)?;
    inspect()
}

/// Remove only this app's copy. Never follow links, edit the source document,
/// delete trust records or revoke any account on a Hub.
pub fn forget(reviewed: &LocalCopy) -> Result<String, &'static str> {
    let _guard = CHANGES.lock().map_err(|_| ERROR)?;
    if !reviewed.present() || &inspect()? != reviewed {
        return Err("The saved key changed. Review it again.");
    }
    let path = marker().ok_or(ERROR)?;
    for id in &reviewed.records {
        Scope::Owner.delete(id).map_err(|_| ERROR)?;
    }
    for (path, expected) in [path.clone(), path.with_extension("pub")]
        .iter()
        .zip(&reviewed.files)
    {
        if expected.is_some() && file_digest(path)? == *expected {
            fs::remove_file(path).map_err(|_| ERROR)?;
        }
    }
    if inspect()?.present() {
        return Err("The key could not be fully removed. Review the saved copy again.");
    }
    Ok("Removed the owner key from this app. Your Hub and original file are unchanged.".into())
}

fn read_key(path: &Path) -> Option<Reply> {
    let dir = owner_key::ssh_dir().ok()?;
    if path != dir.join(NAME) || path.is_symlink() {
        return None;
    }
    let id = fs::read_to_string(path).ok()?;
    let data = Scope::Owner.read(&id).ok()??;
    let key = KeyPair::parse_openssh(path, &data).ok()?;
    let public = path.with_extension("pub");
    if Scope::opaque_id(&key.fingerprint()) != id
        || public.is_symlink()
        || fs::read_to_string(public).ok()? != key.public_line().ok()?
    {
        return None;
    }
    Some(data)
}

pub fn stage_runtime() -> Result<usize, &'static str> {
    let count = with_host(|env, host| env.call_method(host, "prepareRuntime", "()I", &[])?.i())
        .map_err(|_| "Check storage and reinstall the complete Android package.")?;
    if count <= 0 {
        return Err("No Hub files in this package.");
    }
    Ok(count as usize)
}

pub fn import_key(bytes: &[u8]) -> Result<String, &'static str> {
    let _guard = CHANGES.lock().map_err(|_| ERROR)?;
    if bytes.is_empty() {
        return Err(FILE_ERROR);
    }
    if bytes.len() > 16384 {
        return Err("This file is too large to be an owner key.");
    }
    let dir = owner_key::ssh_dir().map_err(|_| ERROR)?;
    fs::create_dir_all(&dir).map_err(|_| ERROR)?;
    let marker = dir.join(NAME);
    let public = marker.with_extension("pub");
    let key = KeyPair::parse_openssh(&marker, bytes)
        .map_err(|_| "Choose the existing OpenSSH Ed25519 private key. Passphrase-protected keys are not supported.")?;
    let fingerprint = key.fingerprint();
    let id = Scope::opaque_id(&fingerprint);
    if inspect()?.present() {
        if fs::read_to_string(&marker).ok().as_deref() == Some(&id)
            && read_key(&marker).is_some()
            && public.is_file()
        {
            return Ok(format!(
                "This key is already protected on Android. {fingerprint}"
            ));
        }
        return Err("A different key is already in Setup. It was not replaced.");
    }
    let line = key.public_line().map_err(|_| ERROR)?;
    Scope::Owner.write(&id, bytes).map_err(|_| ERROR)?;
    if fs::write(&marker, &id)
        .and_then(|_| fs::write(&public, line))
        .and_then(|_| read_key(&marker).ok_or_else(|| std::io::Error::other(ERROR)))
        .is_err()
    {
        let _ = fs::remove_file(marker);
        let _ = fs::remove_file(public);
        let _ = Scope::Owner.delete(&id);
        return Err(ERROR);
    }
    Ok(format!("Protected on Android. {fingerprint}"))
}

/// For stock backup keep the chosen trust file separate from the writable
/// first-use trust store, and let the SSH host verifier check the selected peer.
pub fn trust_file(bytes: &[u8]) -> Result<PathBuf, &'static str> {
    if bytes.is_empty() {
        return Err(FILE_ERROR);
    }
    let invalid = "Choose a known_hosts file with the existing SSH host record.";
    if bytes.len() > 1024 * 1024 {
        return Err(invalid);
    }
    let text = std::str::from_utf8(bytes).map_err(|_| invalid)?;
    if text.contains("PRIVATE KEY")
        || text.contains('\0')
        || !text
            .lines()
            .any(|line| line.split_whitespace().nth(1) == Some("ssh-ed25519"))
    {
        return Err(invalid);
    }
    let dir = owner_key::ssh_dir().map_err(|_| FILE_ERROR)?;
    fs::create_dir_all(&dir).map_err(|_| FILE_ERROR)?;
    let path = dir.join(format!("trusted-{}", Scope::opaque_id(text)));
    if fs::read(&path).ok().as_deref() != Some(bytes) {
        fs::write(&path, bytes).map_err(|_| FILE_ERROR)?;
    }
    Ok(path)
}
