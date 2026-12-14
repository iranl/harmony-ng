//! Host keys pinned per device, ported from `tools/ssh_hostkeys.py`.
//!
//! A device's key is recorded, once a login with it succeeded, by the only
//! steps that ask for it (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5): its
//! first access and its factory reset
//! ([`NewHostKey::Record`](super::NewHostKey::Record)), and the fingerprint
//! confirmation step for a device set up before the app or on another
//! computer ([`NewHostKey::Confirmed`](super::NewHostKey::Confirmed)). Any other connection refuses a
//! device without a recorded key ([`Error::HostKeyUnknown`]), and every
//! connection refuses a key other than the recorded one, with both
//! fingerprints ([`Error::HostKeyChanged`]), before the login: a key is never
//! accepted silently. After a device was rooted again, reset or replaced, the
//! fingerprint confirmation step shows both fingerprints and, once the user
//! confirms, replaces the key with exactly the one confirmed
//! ([`NewHostKey::Confirmed`](super::NewHostKey::Confirmed)); a factory reset
//! forgets the old key ([`HostKeyStore::forget`], the Python tools'
//! `--reset-host-key`) and records the new one.
//!
//! Such a step records the key of whatever device takes the user's key at
//! the address it was given, under the unit id the caller gave: another of
//! the owner's devices at a stale address gets recorded as this one. Telling
//! them apart waits for where the unit id comes from
//! (`docs/APP_TOOLS_CONTRACTS.md`, 7.7.3).
//!
//! The Python tools record a key under the address they were given; this
//! module records it under the device's unit id, the identity a run is bound
//! to (`docs/APP_TOOLS_CONTRACTS.md`, 2.2 rule 4): every remote answers at
//! 192.168.2.1, and a Hub's address moves with DHCP.
//!
//! The records live in one file, `known_hosts` in a folder the caller gives
//! (the app's data folder), one line per device in OpenSSH's public key format
//! behind the unit id (`<unit id> ssh-ed25519 <base64>`), so a person can read
//! and edit it. Lines of other devices are kept as they are, even ones this
//! module could not read.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};

use russh::keys::PublicKey;

use super::key::fingerprint;
use crate::error::Error;

/// The name of the records file in the folder the caller gives.
const FILE_NAME: &str = "known_hosts";

/// The host keys recorded for the devices, one file in a folder.
#[derive(Debug, Clone)]
pub struct HostKeyStore {
    path: PathBuf,
}

impl HostKeyStore {
    /// The records in `folder`. Nothing is read or created until a key is
    /// checked or forgotten.
    pub fn new(folder: &Path) -> Self {
        Self {
            path: folder.join(FILE_NAME),
        }
    }

    /// What the records say of `offered` as the host key of device
    /// `unit_id`.
    pub(crate) fn lookup(&self, unit_id: &str, offered: &PublicKey) -> Result<Recorded, Error> {
        check_unit_id(unit_id)?;
        let text = self.read()?;

        let mut recorded = None;
        for (index, line) in text.lines().enumerate() {
            let Some(key) = record_of(line, unit_id) else {
                continue;
            };
            let key = PublicKey::from_openssh(key).map_err(|error| {
                Error::io(
                    format!(
                        "line {} of {} is not a host key",
                        index + 1,
                        self.path.display()
                    ),
                    io::Error::new(io::ErrorKind::InvalidData, error),
                )
            })?;
            if key.key_data() == offered.key_data() {
                return Ok(Recorded::Same);
            }
            recorded.get_or_insert(key);
        }
        Ok(recorded.map_or(Recorded::Nothing, |key| Recorded::Other(fingerprint(&key))))
    }

    /// Records `key` as the host key of device `unit_id`, unless it is
    /// recorded already; refuses it when another key is recorded. The session
    /// calls it only after a login succeeded with the key, so a machine that
    /// answers at a wrong address and refuses the login leaves no record.
    pub(crate) fn record(&self, unit_id: &str, key: &PublicKey) -> Result<(), Error> {
        match self.lookup(unit_id, key)? {
            Recorded::Same => Ok(()),
            Recorded::Nothing => self.append(unit_id, key, &self.read()?),
            Recorded::Other(recorded) => Err(changed(unit_id, recorded, key)),
        }
    }

    /// Replaces the recorded host key of device `unit_id` with `key`, only
    /// while the record still holds the key whose fingerprint is `replaced`,
    /// the one the user saw when confirming `key`. Like [`Self::record`],
    /// the session calls it after a login succeeded with `key`.
    pub(crate) fn replace(
        &self,
        unit_id: &str,
        replaced: &str,
        key: &PublicKey,
    ) -> Result<(), Error> {
        match self.lookup(unit_id, key)? {
            Recorded::Same => Ok(()),
            Recorded::Other(recorded) if recorded == replaced => {
                let line = record_line(unit_id, key).map_err(|error| self.unwritable(error))?;
                self.rewrite(unit_id, Some(&line)).map(drop)
            }
            Recorded::Other(recorded) => Err(changed(unit_id, recorded, key)),
            Recorded::Nothing => Err(Error::HostKeyUnknown {
                unit_id: unit_id.to_owned(),
                offered: fingerprint(key),
            }),
        }
    }

    /// Removes the recorded host key of device `unit_id`, the Python tools'
    /// `--reset-host-key`: the device's next first access, factory reset or
    /// fingerprint confirmation records the key it shows, and any other step
    /// refuses it until then. Returns whether a key was recorded.
    ///
    /// The file is rewritten under a temporary name in its folder and then
    /// renamed, so a failure leaves the records as they were. A record that
    /// another process (the command-line tool next to the app) appends in
    /// between is lost; the device lock of `docs/APP_TOOLS_CONTRACTS.md` 6.2
    /// item 4 will keep two processes off the same device.
    pub fn forget(&self, unit_id: &str) -> Result<bool, Error> {
        check_unit_id(unit_id)?;
        self.rewrite(unit_id, None)
    }

    /// Rewrites the file without the records of `unit_id`, with `record`
    /// appended when given, under a temporary name in its folder and then
    /// renamed. Returns whether `unit_id` had a record; without one and
    /// without `record`, leaves the file as it is.
    fn rewrite(&self, unit_id: &str, record: Option<&str>) -> Result<bool, Error> {
        let text = self.read()?;
        let mut kept: String = text
            .split_inclusive('\n')
            .filter(|line| record_of(line, unit_id).is_none())
            .collect();
        let had_record = kept.len() != text.len();
        if !had_record && record.is_none() {
            return Ok(false);
        }
        if let Some(record) = record {
            if !kept.is_empty() && !kept.ends_with('\n') {
                kept.push('\n');
            }
            kept.push_str(record);
        }

        let failed = |error| Error::io(format!("cannot rewrite {}", self.path.display()), error);
        let mut file = tempfile::NamedTempFile::new_in(self.folder()).map_err(failed)?;
        file.write_all(kept.as_bytes()).map_err(failed)?;
        file.as_file().sync_all().map_err(failed)?;
        file.persist(&self.path)
            .map_err(|error| failed(error.error))?;
        Ok(had_record)
    }

    fn folder(&self) -> &Path {
        self.path.parent().unwrap_or(Path::new("."))
    }

    /// The whole file, or nothing when no key was recorded yet.
    fn read(&self) -> Result<String, Error> {
        match fs::read_to_string(&self.path) {
            Ok(text) => Ok(text),
            Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(String::new()),
            Err(error) => Err(Error::io(
                format!("cannot read {}", self.path.display()),
                error,
            )),
        }
    }

    /// Appends the record of `unit_id` to the file whose current content is
    /// `text`, creating the folder and the file when needed.
    fn append(&self, unit_id: &str, key: &PublicKey, text: &str) -> Result<(), Error> {
        let failed = |error| self.unwritable(error);
        let line = record_line(unit_id, key).map_err(failed)?;
        let separator = if text.is_empty() || text.ends_with('\n') {
            ""
        } else {
            "\n"
        };

        fs::create_dir_all(self.folder()).map_err(failed)?;
        let mut file = OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.path)
            .map_err(failed)?;
        file.write_all(format!("{separator}{line}").as_bytes())
            .map_err(failed)?;
        file.sync_all().map_err(failed)
    }

    fn unwritable(&self, error: io::Error) -> Error {
        Error::io(
            format!("cannot record a host key in {}", self.path.display()),
            error,
        )
    }
}

/// The record line of `key` for device `unit_id`, without the device's
/// comment, which says nothing about the key.
fn record_line(unit_id: &str, key: &PublicKey) -> io::Result<String> {
    let key = PublicKey::from(key.key_data().clone())
        .to_openssh()
        .map_err(io::Error::other)?;
    Ok(format!("{unit_id} {key}\n"))
}

/// What the records hold for a device, against the key it shows.
#[derive(Debug, PartialEq, Eq)]
pub(crate) enum Recorded {
    /// The key it shows.
    Same,
    /// No key.
    Nothing,
    /// Another key, with its SHA-256 fingerprint.
    Other(String),
}

fn changed(unit_id: &str, recorded: String, offered: &PublicKey) -> Error {
    Error::HostKeyChanged {
        unit_id: unit_id.to_owned(),
        recorded,
        offered: fingerprint(offered),
    }
}

/// The key part of `line` when it records device `unit_id`.
fn record_of<'a>(line: &'a str, unit_id: &str) -> Option<&'a str> {
    let (name, key) = line.trim().split_once(char::is_whitespace)?;
    (name == unit_id).then(|| key.trim())
}

/// A unit id is the first word of a record line: it must be one word that
/// does not start a comment.
fn check_unit_id(unit_id: &str) -> Result<(), Error> {
    let usable = !unit_id.is_empty()
        && !unit_id.starts_with('#')
        && !unit_id.chars().any(|c| c.is_whitespace() || c.is_control());
    if usable {
        Ok(())
    } else {
        Err(Error::InvalidArguments {
            message: format!("not a usable device unit id: {unit_id:?}"),
        })
    }
}

#[cfg(test)]
mod tests {
    use russh::keys::ssh_key::private::Ed25519Keypair;
    use russh::keys::PrivateKey;

    use super::*;

    fn host_key(seed: u8) -> PublicKey {
        PrivateKey::from(Ed25519Keypair::from_seed(&[seed; 32]))
            .public_key()
            .clone()
    }

    fn store() -> (tempfile::TempDir, HostKeyStore) {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let store = HostKeyStore::new(&folder.path().join("ssh"));
        (folder, store)
    }

    fn records(store: &HostKeyStore) -> String {
        fs::read_to_string(&store.path).expect("the records exist")
    }

    #[test]
    fn the_first_contact_records_the_key_under_the_unit_id() {
        let (_folder, store) = store();
        let key = host_key(1);

        store.record("hub-1234", &key).expect("first contact");

        let line = PublicKey::from(key.key_data().clone())
            .to_openssh()
            .expect("the key encodes");
        assert_eq!(records(&store), format!("hub-1234 {line}\n"));
    }

    #[test]
    fn checking_an_unknown_key_records_nothing() {
        let (_folder, store) = store();

        assert_eq!(
            store
                .lookup("hub-1234", &host_key(1))
                .expect("no record yet"),
            Recorded::Nothing
        );
        assert!(!store.path.exists());
    }

    #[test]
    fn a_recorded_key_is_known_and_another_is_refused() {
        let (_folder, store) = store();
        store
            .record("hub-1234", &host_key(1))
            .expect("first contact");

        assert_eq!(
            store.lookup("hub-1234", &host_key(1)).expect("known"),
            Recorded::Same
        );
        assert_eq!(
            store.lookup("hub-1234", &host_key(2)).expect("another key"),
            Recorded::Other(fingerprint(&host_key(1)))
        );
    }

    #[test]
    fn a_replace_ends_a_file_without_a_final_newline_first() {
        let (_folder, store) = store();
        fs::create_dir_all(store.folder()).expect("the folder");
        let other = format!("hub-2 {}", host_key(2).to_openssh().expect("encodes"));
        let first = format!("hub-1 {}", host_key(1).to_openssh().expect("encodes"));
        // A hand-edited file whose last line has no newline.
        fs::write(&store.path, format!("{first}\n{other}")).expect("the file");

        store
            .replace("hub-1", &fingerprint(&host_key(1)), &host_key(3))
            .expect("replaced");

        let text = records(&store);
        assert!(text.starts_with(&format!("{other}\nhub-1 ")), "{text}");
        assert!(text.ends_with('\n'));
        assert_eq!(text.lines().count(), 2);
    }

    #[test]
    fn a_replace_needs_the_key_the_user_saw_and_keeps_other_devices() {
        let (_folder, store) = store();
        store.record("hub-1", &host_key(1)).expect("first hub");
        store.record("hub-2", &host_key(2)).expect("second hub");

        let error = store
            .replace("hub-1", &fingerprint(&host_key(9)), &host_key(3))
            .expect_err("the record holds another key");
        assert_eq!(error.kind(), "host_key_changed");
        store
            .replace("hub-1", &fingerprint(&host_key(1)), &host_key(3))
            .expect("replaced");

        assert_eq!(
            store.lookup("hub-1", &host_key(3)).expect("the new key"),
            Recorded::Same
        );
        assert_eq!(
            store.lookup("hub-2", &host_key(2)).expect("the other hub"),
            Recorded::Same
        );
        assert_eq!(records(&store).lines().count(), 2);
        let error = store
            .replace("hub-3", &fingerprint(&host_key(1)), &host_key(3))
            .expect_err("nothing to replace");
        assert_eq!(error.kind(), "host_key_unknown");
    }

    #[test]
    fn the_same_key_is_accepted_and_not_recorded_twice() {
        let (_folder, store) = store();
        store
            .record("hub-1234", &host_key(1))
            .expect("first contact");
        let before = records(&store);

        store
            .record("hub-1234", &host_key(1))
            .expect("the same key");

        assert_eq!(records(&store), before);
    }

    #[test]
    fn a_changed_key_is_refused_with_both_fingerprints() {
        let (_folder, store) = store();
        store
            .record("hub-1234", &host_key(1))
            .expect("first contact");
        let before = records(&store);

        let error = store
            .record("hub-1234", &host_key(2))
            .expect_err("another key");

        match &error {
            Error::HostKeyChanged {
                unit_id,
                recorded,
                offered,
            } => {
                assert_eq!(unit_id, "hub-1234");
                assert_eq!(recorded, &fingerprint(&host_key(1)));
                assert_eq!(offered, &fingerprint(&host_key(2)));
            }
            other => panic!("unexpected error: {other:?}"),
        }
        assert_eq!(error.kind(), "host_key_changed");
        assert_eq!(records(&store), before, "the recorded key is kept");
    }

    #[test]
    fn each_device_has_its_own_key() {
        let (_folder, store) = store();
        store.record("hub-1", &host_key(1)).expect("first hub");

        store.record("hub-2", &host_key(2)).expect("second hub");

        store
            .record("hub-1", &host_key(1))
            .expect("first hub again");
        store
            .record("hub-2", &host_key(2))
            .expect("second hub again");
    }

    #[test]
    fn forgetting_a_key_lets_the_next_contact_record_a_new_one() {
        let (_folder, store) = store();
        store.record("hub-1", &host_key(1)).expect("first hub");
        store.record("hub-2", &host_key(2)).expect("second hub");

        assert!(store.forget("hub-1").expect("forgotten"));
        store.record("hub-1", &host_key(3)).expect("the new key");

        store
            .record("hub-2", &host_key(2))
            .expect("the other hub is kept");
        assert!(store.record("hub-1", &host_key(1)).is_err());
    }

    #[test]
    fn forgetting_an_unknown_device_changes_nothing() {
        let (_folder, store) = store();

        assert!(!store.forget("hub-1").expect("nothing to forget"));
        assert!(!store.path.exists());
    }

    #[test]
    fn lines_of_other_devices_are_kept_as_they_are() {
        let (_folder, store) = store();
        fs::create_dir_all(store.folder()).expect("the folder is made");
        fs::write(&store.path, "# notes\r\nother not a key\r\n").expect("the file is written");

        store.record("hub-1", &host_key(1)).expect("first contact");
        assert!(store.forget("hub-1").expect("forgotten"));

        assert_eq!(records(&store), "# notes\r\nother not a key\r\n");
    }

    #[test]
    fn a_record_that_is_not_a_key_is_an_error() {
        let (_folder, store) = store();
        fs::create_dir_all(store.folder()).expect("the folder is made");
        fs::write(&store.path, "hub-1 not-a-key\n").expect("the file is written");

        let error = store.record("hub-1", &host_key(1)).expect_err("unreadable");

        assert_eq!(error.kind(), "io");
        assert!(error.to_string().contains("line 1"), "{error}");
    }

    #[test]
    fn a_unit_id_must_be_one_word() {
        let (_folder, store) = store();

        for unit_id in ["", "hub 1", "#hub", "hub\n1"] {
            let error = store.record(unit_id, &host_key(1)).expect_err(unit_id);
            assert_eq!(error.kind(), "invalid_arguments", "{unit_id:?}");
        }
    }
}
