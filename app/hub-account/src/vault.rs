//! Generic Windows credentials, persistent only for this user on this computer.
//! Never write a password, a short-lived session or a plaintext fallback.
use super::{hex, local, valid_id, Access, App, Error, Secret, Target};
use serde::{Deserialize, Serialize};
use std::net::IpAddr;

#[cfg(any(
    windows,
    target_os = "linux",
    target_os = "macos",
    target_os = "android"
))]
fn sha256_hex(bytes: &[u8]) -> String {
    use sha2::{Digest, Sha256};
    Sha256::digest(bytes)
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Profile {
    pub(super) unit: String,
    pub address: IpAddr,
    pub name: String,
    pub username: String,
    pub role: String,
    pub(super) id: String,
    pub label: String,
}
impl Profile {
    pub fn matches(&self, hub: &Target) -> bool {
        hub.unit.as_ref() == Some(&self.unit) && hub.address == self.address
    }
    // Only this opaque key goes in searchable keyring attributes.
    #[cfg(any(target_os = "linux", target_os = "macos", target_os = "android"))]
    pub fn storage_key(&self) -> Result<String, Error> {
        if !self.valid() {
            return Err(Error::Storage);
        }
        let bytes = serde_json::to_vec(&(&self.unit, self.address, &self.username, &self.id))
            .map_err(|_| Error::Storage)?;
        Ok(sha256_hex(&bytes))
    }
    fn valid(&self) -> bool {
        valid_id(&self.unit)
            && local(self.address)
            && hex(&self.id, "tok_", 8)
            && matches!(self.role.as_str(), "admin" | "user")
            && !self.username.trim().is_empty()
            && [&self.name, &self.username, &self.label]
                .iter()
                .all(|s| s.len() <= 320 && !s.chars().any(char::is_control))
    }
}

#[derive(Clone, Serialize, Deserialize)]
pub struct Entry {
    pub(super) profile: Profile,
    pub(super) secret: Secret,
}
impl Entry {
    #[cfg(any(target_os = "linux", target_os = "macos", target_os = "android"))]
    pub fn storage_key(&self) -> Result<String, Error> {
        if !self.valid() {
            return Err(Error::Storage);
        }
        self.profile.storage_key()
    }
    pub(super) fn valid(&self) -> bool {
        self.profile.valid() && hex(&self.secret.0, "pat_", 32)
    }
    pub(super) fn access(&self, hub: &Target) -> Access {
        Access {
            target: hub.clone(),
            user: self.profile.username.clone(),
            role: self.profile.role.clone(),
            secret: self.secret.clone(),
            saved: Some(self.profile.clone()),
            ram: Default::default(),
            notice: None,
            review_existing: false,
        }
    }
}

pub trait Vault {
    fn entries(&self, app: App) -> Result<Vec<Entry>, Error>;
    fn put(&self, app: App, item: &Entry) -> Result<(), Error>;
    fn delete(&self, app: App, profile: &Profile) -> Result<(), Error>;
}

// Distinct, recognizable token names in the Hub UI. Avoid host names and
// human account names in the Hub's public-facing activity information.
pub(super) fn token_label(app: App) -> String {
    let stamp = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis();
    let platform = if cfg!(target_os = "macos") {
        "macOS"
    } else if cfg!(target_os = "linux") {
        "Linux"
    } else if cfg!(target_os = "android") {
        "Android"
    } else {
        "Windows"
    };
    format!("{} ({platform} {:06x})", app.label(), stamp & 0xff_ffff)
}

#[derive(Default)]
pub struct SystemVault {
    #[cfg(all(test, windows))]
    pub(super) test_scope: String,
}
#[cfg(not(windows))]
impl Vault for SystemVault {
    fn entries(&self, _: App) -> Result<Vec<Entry>, Error> {
        Err(Error::Storage)
    }
    fn put(&self, _: App, _: &Entry) -> Result<(), Error> {
        Err(Error::Storage)
    }
    fn delete(&self, _: App, _: &Profile) -> Result<(), Error> {
        Err(Error::Storage)
    }
}

#[cfg(windows)]
mod windows {
    use super::*;
    use std::ptr;
    use windows_sys::Win32::{
        Foundation::{GetLastError, ERROR_NOT_FOUND},
        Security::Credentials::*,
    };
    use zeroize::Zeroizing;

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain([0]).collect()
    }
    impl SystemVault {
        fn prefix(&self, app: App) -> String {
            #[cfg(test)]
            {
                format!("Harmony-NG/Test/{}/{}/", self.test_scope, app.label())
            }
            #[cfg(not(test))]
            {
                format!("Harmony-NG/Hub/v1/{}/", app.label())
            }
        }
        fn key(&self, app: App, p: &Profile) -> String {
            // Include the token ID so stale cleanup cannot remove a newer login.
            let bytes = serde_json::to_vec(&(&p.unit, p.address, &p.username, &p.id))
                .expect("strings and IP");
            format!("{}{}", self.prefix(app), sha256_hex(&bytes))
        }
    }

    struct Allocation(*mut *mut CREDENTIALW);
    impl Drop for Allocation {
        fn drop(&mut self) {
            // SAFETY: one successful CredEnumerateW owns one allocation, including its items.
            unsafe { CredFree(self.0.cast()) }
        }
    }

    impl Vault for SystemVault {
        fn entries(&self, app: App) -> Result<Vec<Entry>, Error> {
            let filter = wide(&format!("{}*", self.prefix(app)));
            let mut count = 0;
            let mut raw = ptr::null_mut();
            // SAFETY: the filter is terminated, both output pointers live for this call.
            if unsafe { CredEnumerateW(filter.as_ptr(), 0, &mut count, &mut raw) } == 0 {
                return if unsafe { GetLastError() } == ERROR_NOT_FOUND {
                    Ok(vec![])
                } else {
                    Err(Error::Storage)
                };
            }
            let allocation = Allocation(raw);
            let mut entries = vec![];
            for i in 0..count as usize {
                // SAFETY: count is the number of credential pointers allocated above.
                let credential = unsafe { &**allocation.0.add(i) };
                if credential.Type != CRED_TYPE_GENERIC
                    || credential.Persist != CRED_PERSIST_LOCAL_MACHINE
                    || credential.CredentialBlob.is_null()
                    || credential.CredentialBlobSize > CRED_MAX_CREDENTIAL_BLOB_SIZE
                    || credential.TargetName.is_null()
                {
                    continue;
                }
                // SAFETY: the blob is CredentialBlobSize bytes and valid until CredFree.
                let bytes = unsafe {
                    std::slice::from_raw_parts(
                        credential.CredentialBlob,
                        credential.CredentialBlobSize as usize,
                    )
                };
                let Ok(item) = serde_json::from_slice::<Entry>(bytes) else {
                    continue;
                };
                if !item.valid() {
                    continue;
                }
                let key = wide(&self.key(app, &item.profile));
                // SAFETY: TargetName is a terminated wide string. Equality checks stop
                // on a shorter string's first NUL before reading past either string.
                if key
                    .iter()
                    .enumerate()
                    .all(|(j, c)| unsafe { *credential.TargetName.add(j) == *c })
                {
                    entries.push(item);
                }
            }
            Ok(entries)
        }
        fn put(&self, app: App, item: &Entry) -> Result<(), Error> {
            if !item.valid() {
                return Err(Error::Storage);
            }
            let mut name = wide(&self.key(app, &item.profile));
            let mut label = wide(app.label());
            let mut data = Zeroizing::new(serde_json::to_vec(item).map_err(|_| Error::Storage)?);
            if data.len() > CRED_MAX_CREDENTIAL_BLOB_SIZE as usize {
                return Err(Error::Storage);
            }
            let record = CREDENTIALW {
                Type: CRED_TYPE_GENERIC,
                TargetName: name.as_mut_ptr(),
                UserName: label.as_mut_ptr(),
                CredentialBlobSize: data.len() as u32,
                CredentialBlob: data.as_mut_ptr(),
                Persist: CRED_PERSIST_LOCAL_MACHINE,
                ..Default::default()
            };
            // SAFETY: all pointees live until the synchronous write has returned.
            if unsafe { CredWriteW(&record, 0) } == 0 {
                Err(Error::Storage)
            } else {
                Ok(())
            }
        }
        fn delete(&self, app: App, profile: &Profile) -> Result<(), Error> {
            if !profile.valid() {
                return Err(Error::Storage);
            }
            let name = wide(&self.key(app, profile));
            // SAFETY: this is an exact, terminated, app-scoped target, never a wildcard.
            if unsafe { CredDeleteW(name.as_ptr(), CRED_TYPE_GENERIC, 0) } != 0
                || unsafe { GetLastError() } == ERROR_NOT_FOUND
            {
                Ok(())
            } else {
                Err(Error::Storage)
            }
        }
    }

    #[cfg(test)]
    #[test]
    #[ignore = "only run explicitly, uses a unique disposable test namespace"]
    fn disposable_windows_credential_survives_reopen_and_deletion() {
        let test_scope = format!(
            "{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        );
        let store = || SystemVault {
            test_scope: test_scope.clone(),
        };
        let item = Entry {
            profile: Profile {
                unit: "test-fixture".into(),
                address: "127.0.0.1".parse().unwrap(),
                name: "Disposable".into(),
                username: "test".into(),
                role: "user".into(),
                id: format!("tok_{:08x}", 1),
                label: "Test".into(),
            },
            secret: Secret(format!("pat_{:032x}", 2)),
        };
        let scope = App::Setup;
        assert!(store().entries(scope).unwrap().is_empty());
        store().put(scope, &item).unwrap();
        let first = store().entries(scope);
        let other = store().entries(App::Shell);
        store().delete(scope, &item.profile).unwrap();
        assert!(store().entries(scope).unwrap().is_empty());
        let entries = first.unwrap();
        assert!(
            entries.len() == 1
                && entries[0].profile == item.profile
                && entries[0].secret.0 == item.secret.0
        );
        assert!(other.unwrap().is_empty());
    }
}
