//! The key pair this tool logs in to the devices with.
//!
//! Ed25519 only: the SSH servers of the Hub and of the remotes take no other
//! user key (`docs/FIRST_INSTALL_HUB.md`). Keys are OpenSSH files, so a user
//! can point to the key they already use with `ssh`.
//!
//! A saved private key gets file mode 600 on Unix. The operating system's key
//! protection that `docs/APP_TOOLS_DESIGN.md` section 6 plans (Keychain on
//! macOS, DPAPI on Windows) is not done yet: on Windows the key is protected
//! only by the access rights of the folder it is saved in.
//!
//! Keys protected by a passphrase are not supported yet: loading one stops
//! with a clear error instead of asking for the passphrase.

use std::fmt;
use std::fs;
use std::io::{self, Write};
use std::path::Path;
use std::sync::Arc;

use russh::keys::ssh_key::private::Ed25519Keypair;
use russh::keys::ssh_key::LineEnding;
use russh::keys::{Algorithm, HashAlg, PrivateKey, PrivateKeyWithHashAlg, PublicKey};
use zeroize::Zeroizing;

use crate::error::Error;

/// An Ed25519 key pair.
///
/// The private half never leaves through `Debug`, which prints the public
/// key's fingerprint; the type has no `Display` and no `Serialize`.
// Until the step engine's `Secret<T>` lands, this type is the redacting
// wrapper of the private key: swap the field for `Secret<..>` then.
pub struct KeyPair(Arc<PrivateKey>);

impl KeyPair {
    /// Makes a new key pair from the operating system's random source.
    ///
    /// `comment` ends the public key line, to tell the key apart in an
    /// `authorized_keys` file (`harmony-ng@laptop`, for example).
    pub fn generate(comment: &str) -> Result<Self, Error> {
        let mut seed = Zeroizing::new([0u8; 32]);
        getrandom::fill(seed.as_mut())
            .map_err(|error| Error::io("cannot make an SSH key", io::Error::other(error)))?;

        let mut key = PrivateKey::from(Ed25519Keypair::from_seed(&seed));
        key.set_comment(comment);
        Ok(Self(Arc::new(key)))
    }

    /// Loads an unencrypted Ed25519 private key from an OpenSSH key file.
    pub fn load(path: &Path) -> Result<Self, Error> {
        let text = Zeroizing::new(
            fs::read_to_string(path)
                .map_err(|error| Error::io(format!("cannot read {}", path.display()), error))?,
        );
        let invalid = |reason: String| Error::InvalidKey {
            path: path.display().to_string(),
            reason,
        };

        let key = PrivateKey::from_openssh(text.as_bytes())
            .map_err(|error| invalid(format!("not an OpenSSH private key ({error})")))?;
        if key.is_encrypted() {
            return Err(invalid(
                "it is protected by a passphrase, which is not supported yet".to_owned(),
            ));
        }
        if key.algorithm() != Algorithm::Ed25519 {
            return Err(invalid(format!(
                "it is an {} key, and the devices take Ed25519 keys only",
                key.algorithm()
            )));
        }
        Ok(Self(Arc::new(key)))
    }

    /// Saves the private key to a new OpenSSH key file at `path`, with mode
    /// 600 on Unix, creating its folder when needed.
    ///
    /// An existing file is never replaced, so a key the user already has
    /// cannot be lost. The file appears whole or not at all: it is written
    /// under a temporary name in the same folder, then renamed.
    pub fn save(&self, path: &Path) -> Result<(), Error> {
        let failed = |error| {
            Error::io(
                format!("cannot save the SSH key to {}", path.display()),
                error,
            )
        };

        let text = self
            .0
            .to_openssh(LineEnding::LF)
            .map_err(|error| failed(io::Error::other(error)))?;

        let folder = match path.parent() {
            Some(folder) if !folder.as_os_str().is_empty() => folder,
            _ => Path::new("."),
        };
        fs::create_dir_all(folder).map_err(failed)?;

        // tempfile creates the file with mode 600 on Unix.
        let mut file = tempfile::NamedTempFile::new_in(folder).map_err(failed)?;
        file.write_all(text.as_bytes()).map_err(failed)?;
        file.as_file().sync_all().map_err(failed)?;
        file.persist_noclobber(path)
            .map_err(|error| failed(error.error))?;
        Ok(())
    }

    /// The public key as one `authorized_keys` line:
    /// `ssh-ed25519 <base64> <comment>`.
    pub fn public_line(&self) -> Result<String, Error> {
        self.0
            .public_key()
            .to_openssh()
            .map_err(|error| Error::io("cannot encode the SSH public key", io::Error::other(error)))
    }

    /// The SHA-256 fingerprint of the public key, as `ssh-keygen -l` shows it.
    pub fn fingerprint(&self) -> String {
        fingerprint(self.0.public_key())
    }

    /// The key as the SSH library signs the login with it.
    pub(crate) fn signer(&self) -> PrivateKeyWithHashAlg {
        PrivateKeyWithHashAlg::new(Arc::clone(&self.0), None)
    }
}

impl fmt::Debug for KeyPair {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("KeyPair")
            .field("fingerprint", &self.fingerprint())
            .finish()
    }
}

/// The SHA-256 fingerprint of a public key (`SHA256:<base64>`).
pub(crate) fn fingerprint(key: &PublicKey) -> String {
    key.fingerprint(HashAlg::Sha256).to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_generated_key_is_ed25519_with_its_comment() {
        let key = KeyPair::generate("harmony-ng@test").expect("a key is made");
        let line = key.public_line().expect("the public key encodes");

        assert!(line.starts_with("ssh-ed25519 "), "{line}");
        assert!(line.ends_with(" harmony-ng@test"), "{line}");
        assert!(key.fingerprint().starts_with("SHA256:"));
    }

    #[test]
    fn two_generated_keys_differ() {
        let first = KeyPair::generate("a").expect("a key is made");
        let second = KeyPair::generate("a").expect("a key is made");

        assert_ne!(first.fingerprint(), second.fingerprint());
    }

    #[test]
    fn a_saved_key_loads_back_the_same() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = folder.path().join("keys").join("id_ed25519");
        let key = KeyPair::generate("round trip").expect("a key is made");

        key.save(&path).expect("the key saves");
        let loaded = KeyPair::load(&path).expect("the key loads");

        assert_eq!(loaded.fingerprint(), key.fingerprint());
        assert_eq!(loaded.public_line().ok(), key.public_line().ok());
    }

    #[cfg(unix)]
    #[test]
    fn a_saved_key_is_readable_by_its_owner_only() {
        use std::os::unix::fs::PermissionsExt;

        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = folder.path().join("id_ed25519");
        KeyPair::generate("mode")
            .expect("a key is made")
            .save(&path)
            .expect("the key saves");

        let mode = fs::metadata(&path)
            .expect("the file exists")
            .permissions()
            .mode();
        assert_eq!(mode & 0o777, 0o600);
    }

    #[test]
    fn saving_never_replaces_an_existing_file() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = folder.path().join("id_ed25519");
        fs::write(&path, "the user's own key").expect("the file is written");

        let error = KeyPair::generate("new")
            .expect("a key is made")
            .save(&path)
            .expect_err("an existing file is kept");

        assert_eq!(error.kind(), "io");
        assert_eq!(
            fs::read_to_string(&path).expect("the file is still there"),
            "the user's own key"
        );
    }

    /// Makes a key file with `ssh-keygen` (on every CI system), so that no
    /// private key, even a test one, sits in the repository.
    fn keygen(folder: &Path, name: &str, args: &[&str]) -> std::path::PathBuf {
        let path = folder.join(name);
        let status = std::process::Command::new("ssh-keygen")
            .args(["-q", "-C", "test", "-f"])
            .arg(&path)
            .args(args)
            .status()
            .expect("ssh-keygen runs");
        assert!(status.success(), "ssh-keygen made {name}");
        path
    }

    #[test]
    fn a_key_protected_by_a_passphrase_is_refused() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = keygen(
            folder.path(),
            "id_ed25519",
            &["-t", "ed25519", "-N", "a passphrase"],
        );

        let error = KeyPair::load(&path).expect_err("protected");

        assert_eq!(error.kind(), "invalid_key");
        assert!(error.to_string().contains("passphrase"), "{error}");
    }

    #[test]
    fn a_key_that_is_not_ed25519_is_refused() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = keygen(
            folder.path(),
            "id_rsa",
            &["-t", "rsa", "-b", "2048", "-N", ""],
        );

        let error = KeyPair::load(&path).expect_err("an RSA key");

        assert_eq!(error.kind(), "invalid_key");
        assert!(error.to_string().contains("Ed25519 keys only"), "{error}");
    }

    #[test]
    fn loading_a_file_that_is_not_a_key_is_an_invalid_key() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = folder.path().join("notes.txt");
        fs::write(&path, "not a key").expect("the file is written");

        let error = KeyPair::load(&path).expect_err("not a key");

        assert_eq!(error.kind(), "invalid_key");
        assert_eq!(error.exit_code(), 2);
    }

    #[test]
    fn loading_a_missing_file_names_it() {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let path = folder.path().join("missing");

        let error = KeyPair::load(&path).expect_err("no such file");

        assert_eq!(error.kind(), "io");
        assert!(error.to_string().contains("missing"), "{error}");
    }

    #[test]
    fn debug_shows_the_fingerprint_only() {
        let key = KeyPair::generate("debug").expect("a key is made");

        assert_eq!(
            format!("{key:?}"),
            format!("KeyPair {{ fingerprint: {:?} }}", key.fingerprint())
        );
    }
}
