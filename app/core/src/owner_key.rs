//! This computer's SSH key for its Hubs: the key a rooted Hub lets in.
//!
//! Picked as `tools/root_hub_usb.py` picks it: the newest Ed25519 `harmony_owner_*.pub` in
//! `~/.ssh`, so the Python tools and these tools log in with the same key. When there is none,
//! a new pair `harmony_owner_ed25519` and `harmony_owner_ed25519.pub` is made here, in the
//! OpenSSH format `ssh-keygen` writes (the Python tool runs `ssh-keygen` for it; here no
//! program outside is needed). The private key never leaves its file.

use std::fs;
use std::io::Write as _;
use std::path::{Path, PathBuf};

use base64::Engine as _;
use sha2::{Digest as _, Sha256};

use crate::hub::ssh_key::PublicKey;

/// The name of a new key, and the start of the names looked for.
const NEW_KEY: &str = "harmony_owner_ed25519";
const PREFIX: &str = "harmony_owner_";
/// The comment of a new key, as the Python tool gives it.
const COMMENT: &str = "harmony-hub-owner";

/// The key, and where its files are.
#[derive(Debug, Clone)]
pub struct OwnerKey {
    pub public: PublicKey,
    pub public_path: PathBuf,
    pub private_path: PathBuf,
    /// Made by this call; otherwise found.
    pub created: bool,
}

#[derive(Debug, thiserror::Error)]
pub enum KeyFileError {
    #[error("the home folder is not known (HOME or USERPROFILE is not set)")]
    NoHome,
    #[error("{path}: {source}")]
    Io {
        path: PathBuf,
        source: std::io::Error,
    },
    #[error("{path} is not an Ed25519 key: the Hub's SSH server takes Ed25519 keys only")]
    NotEd25519 { path: PathBuf },
    #[error(
        "{path} has no private key next to it ({private}): pass a key whose private half is here"
    )]
    NoPrivateKey { path: PathBuf, private: PathBuf },
}

/// `~/.ssh` of the current user.
pub fn ssh_dir() -> Result<PathBuf, KeyFileError> {
    let home = std::env::var_os(if cfg!(windows) { "USERPROFILE" } else { "HOME" })
        .filter(|h| !h.is_empty())
        .ok_or(KeyFileError::NoHome)?;
    Ok(PathBuf::from(home).join(".ssh"))
}

/// The key in `dir`, made when there is none.
pub fn find_or_create(dir: &Path) -> Result<OwnerKey, KeyFileError> {
    match find(dir)? {
        Some(key) => Ok(key),
        None => create(dir),
    }
}

/// The newest Ed25519 `harmony_owner_*.pub` in `dir`, if any.
///
/// A `harmony_owner_*.pub` of another type is passed over when an Ed25519 one is there, and an
/// error when it is the only kind, as in the Python tool.
pub fn find(dir: &Path) -> Result<Option<OwnerKey>, KeyFileError> {
    let entries = match fs::read_dir(dir) {
        Ok(entries) => entries,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(source) => {
            return Err(KeyFileError::Io {
                path: dir.to_owned(),
                source,
            })
        }
    };
    let mut candidates: Vec<(std::time::SystemTime, PathBuf)> = entries
        .filter_map(Result::ok)
        .filter(|e| {
            let name = e.file_name().to_string_lossy().into_owned();
            name.starts_with(PREFIX) && name.ends_with(".pub")
        })
        .filter_map(|e| {
            let meta = e.metadata().ok().filter(|m| m.is_file())?;
            Some((meta.modified().ok()?, e.path()))
        })
        .collect();
    // the newest first
    candidates.sort_by_key(|c| std::cmp::Reverse(c.0));

    let mut other_type = None;
    for (_, path) in candidates {
        let text = fs::read_to_string(&path).map_err(|source| KeyFileError::Io {
            path: path.clone(),
            source,
        })?;
        match PublicKey::parse(&text) {
            Ok(public) => {
                let private_path = private_path(&path);
                if !private_path.is_file() {
                    return Err(KeyFileError::NoPrivateKey {
                        path,
                        private: private_path,
                    });
                }
                return Ok(Some(OwnerKey {
                    public,
                    public_path: path,
                    private_path,
                    created: false,
                }));
            }
            Err(_) => other_type = other_type.or(Some(path)),
        }
    }
    match other_type {
        Some(path) => Err(KeyFileError::NotEd25519 { path }),
        None => Ok(None),
    }
}

/// The private key of a `.pub` file: its name without `.pub`, as `ssh-keygen` names them.
fn private_path(public: &Path) -> PathBuf {
    let name = public.file_name().unwrap_or_default().to_string_lossy();
    public.with_file_name(name.strip_suffix(".pub").unwrap_or(&name))
}

/// Makes `harmony_owner_ed25519` and its `.pub` in `dir`; never replaces a file.
pub fn create(dir: &Path) -> Result<OwnerKey, KeyFileError> {
    let io = |path: &Path| {
        let path = path.to_owned();
        move |source| KeyFileError::Io { path, source }
    };
    fs::create_dir_all(dir).map_err(io(dir))?;
    let pair = ed25519_compact::KeyPair::generate();
    let (private_pem, public_line) = encode(&pair, COMMENT);

    let private_path = dir.join(NEW_KEY);
    let public_path = dir.join(format!("{NEW_KEY}.pub"));
    write_new(&private_path, private_pem.as_bytes(), true).map_err(io(&private_path))?;
    write_new(&public_path, format!("{public_line}\n").as_bytes(), false)
        .map_err(io(&public_path))?;
    let public = PublicKey::parse(&public_line).expect("a key made here parses");
    Ok(OwnerKey {
        public,
        public_path,
        private_path,
        created: true,
    })
}

/// Writes a file that must not exist yet; a private one readable by its owner only.
fn write_new(path: &Path, data: &[u8], private: bool) -> std::io::Result<()> {
    let mut options = fs::OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    if private {
        use std::os::unix::fs::OpenOptionsExt as _;
        options.mode(0o600);
    }
    let mut file = options.open(path)?;
    // made empty first, closed to others, then filled: the key is never readable by others
    #[cfg(windows)]
    if private {
        owner_only(path)?;
    }
    let _ = private;
    file.write_all(data)?;
    file.sync_all()
}

/// Windows: the file readable by its owner only, as `ssh-keygen` leaves a private key. OpenSSH
/// refuses a key that others may read, and a new file takes the permissions of its folder.
#[cfg(windows)]
fn owner_only(path: &Path) -> std::io::Result<()> {
    let user = match (std::env::var("USERDOMAIN"), std::env::var("USERNAME")) {
        (Ok(domain), Ok(name)) if !domain.is_empty() => format!("{domain}\\{name}"),
        (_, Ok(name)) => name,
        _ => return Err(std::io::Error::other("USERNAME is not set")),
    };
    let icacls = std::env::var_os("SystemRoot")
        .map(|root| PathBuf::from(root).join("System32").join("icacls.exe"))
        .unwrap_or_else(|| PathBuf::from("icacls"));
    let out = std::process::Command::new(icacls)
        .arg(path)
        .args(["/inheritance:r", "/grant:r"])
        .arg(format!("{user}:F"))
        .output()?;
    if out.status.success() {
        Ok(())
    } else {
        Err(std::io::Error::other(format!(
            "could not limit the key to its owner (icacls: {})",
            String::from_utf8_lossy(&out.stdout).trim()
        )))
    }
}

/// The private key in the `openssh-key-v1` format, unencrypted, and the public key line.
fn encode(pair: &ed25519_compact::KeyPair, comment: &str) -> (String, String) {
    fn string(out: &mut Vec<u8>, bytes: &[u8]) {
        out.extend_from_slice(&(bytes.len() as u32).to_be_bytes());
        out.extend_from_slice(bytes);
    }
    let public = pair.pk.as_ref();
    let mut blob = Vec::new();
    string(&mut blob, b"ssh-ed25519");
    string(&mut blob, public);

    // the two equal check numbers: any value; derived from the key so the output is stable
    let check = &Sha256::digest(public)[..4];
    let mut secret = Vec::new();
    secret.extend_from_slice(check);
    secret.extend_from_slice(check);
    string(&mut secret, b"ssh-ed25519");
    string(&mut secret, public);
    // OpenSSH keeps the seed and the public key together, 64 bytes
    let mut seed_and_public = pair.sk.seed().as_ref().to_vec();
    seed_and_public.extend_from_slice(public);
    string(&mut secret, &seed_and_public);
    string(&mut secret, comment.as_bytes());
    let mut pad = 1u8;
    while secret.len() % 8 != 0 {
        secret.push(pad);
        pad += 1;
    }

    let mut whole = b"openssh-key-v1\0".to_vec();
    string(&mut whole, b"none");
    string(&mut whole, b"none");
    string(&mut whole, b"");
    whole.extend_from_slice(&1u32.to_be_bytes());
    string(&mut whole, &blob);
    string(&mut whole, &secret);

    let b64 = base64::engine::general_purpose::STANDARD;
    let body = b64.encode(&whole);
    let mut pem = String::from("-----BEGIN OPENSSH PRIVATE KEY-----\n");
    for line in body.as_bytes().chunks(70) {
        pem.push_str(std::str::from_utf8(line).expect("base64 is ASCII"));
        pem.push('\n');
    }
    pem.push_str("-----END OPENSSH PRIVATE KEY-----\n");
    let public_line = format!("ssh-ed25519 {} {comment}", b64.encode(&blob));
    (pem, public_line)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "hng-owner-key-{name}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let _ = fs::remove_dir_all(&dir);
        dir
    }

    /// The fields of an `openssh-key-v1` private key.
    fn fields(pem: &str) -> Vec<Vec<u8>> {
        let body: String = pem.lines().filter(|l| !l.starts_with("-----")).collect();
        let raw = base64::engine::general_purpose::STANDARD
            .decode(body)
            .unwrap();
        assert!(raw.starts_with(b"openssh-key-v1\0"));
        fn take(raw: &[u8], at: &mut usize) -> Vec<u8> {
            let len = u32::from_be_bytes(raw[*at..*at + 4].try_into().unwrap()) as usize;
            let field = raw[*at + 4..*at + 4 + len].to_vec();
            *at += 4 + len;
            field
        }
        let mut at = 15;
        let cipher = take(&raw, &mut at);
        let kdf = take(&raw, &mut at);
        let kdf_options = take(&raw, &mut at);
        at += 4; // the key count
        let blob = take(&raw, &mut at);
        let secret = take(&raw, &mut at);
        vec![cipher, kdf, kdf_options, blob, secret]
    }

    #[test]
    fn a_new_key_is_an_unencrypted_openssh_ed25519_pair() {
        let dir = scratch("new");
        let key = find_or_create(&dir).unwrap();
        assert!(key.created);
        assert_eq!(key.private_path, dir.join("harmony_owner_ed25519"));
        assert_eq!(key.public.comment(), Some("harmony-hub-owner"));

        let pem = fs::read_to_string(&key.private_path).unwrap();
        let f = fields(&pem);
        assert_eq!(
            (&f[0][..], &f[1][..], &f[2][..]),
            (&b"none"[..], &b"none"[..], &b""[..])
        );
        let secret = &f[4];
        assert_eq!(secret.len() % 8, 0);
        assert_eq!(secret[0..4], secret[4..8], "the check numbers match");
        // the seed in the file gives back the public key of the .pub file
        let seed_at = 8 + 4 + 11 + 4 + 32 + 4;
        let seed = ed25519_compact::Seed::from_slice(&secret[seed_at..seed_at + 32]).unwrap();
        let again = ed25519_compact::KeyPair::from_seed(seed);
        let public_blob = &f[3];
        assert_eq!(&public_blob[public_blob.len() - 32..], again.pk.as_ref());
        assert!(key.public.line().starts_with("ssh-ed25519 "));

        // OpenSSH itself reads the private key back to the same public key, where it is here
        if let Ok(out) = std::process::Command::new("ssh-keygen")
            .arg("-y")
            .arg("-f")
            .arg(&key.private_path)
            .output()
        {
            assert!(out.status.success(), "ssh-keygen -y: {out:?}");
            let derived = String::from_utf8(out.stdout).unwrap();
            let derived_key = derived.split_whitespace().take(2).collect::<Vec<_>>();
            let ours = key
                .public
                .line()
                .split_whitespace()
                .take(2)
                .collect::<Vec<_>>();
            assert_eq!(derived_key, ours);
        }

        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt as _;
            let mode = fs::metadata(&key.private_path)
                .unwrap()
                .permissions()
                .mode();
            assert_eq!(mode & 0o777, 0o600);
        }
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn an_existing_key_is_found_and_never_replaced() {
        let dir = scratch("existing");
        let made = create(&dir).unwrap();
        let found = find_or_create(&dir).unwrap();
        assert!(!found.created);
        assert_eq!(found.public, made.public);
        assert!(matches!(create(&dir), Err(KeyFileError::Io { .. })));
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn only_another_key_type_is_an_error_and_a_lone_pub_file_too() {
        let dir = scratch("rsa");
        fs::create_dir_all(&dir).unwrap();
        fs::write(
            dir.join("harmony_owner_rsa.pub"),
            "ssh-rsa AAAAB3NzaC1yc2E x\n",
        )
        .unwrap();
        assert!(matches!(find(&dir), Err(KeyFileError::NotEd25519 { .. })));

        let made = create(&dir).unwrap();
        assert_eq!(find(&dir).unwrap().unwrap().public, made.public);

        fs::remove_file(&made.private_path).unwrap();
        assert!(matches!(find(&dir), Err(KeyFileError::NoPrivateKey { .. })));
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn no_folder_is_no_key() {
        assert!(find(&scratch("missing")).unwrap().is_none());
    }
}
