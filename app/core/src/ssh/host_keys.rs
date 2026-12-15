//! Host keys pinned per device, ported from `tools/ssh_hostkeys.py`.
//!
//! A device's key is recorded, once a login with it succeeded, by the only
//! steps that ask for it (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5): its
//! first access and its factory reset
//! ([`NewHostKey::Record`](super::NewHostKey::Record) when the step knows the
//! unit id beforehand, [`NewHostKey::RecordLater`](super::NewHostKey::RecordLater)
//! when it reads it on the device after the login), and the fingerprint
//! confirmation step for a device set up before the app or on another
//! computer ([`NewHostKey::Confirmed`](super::NewHostKey::Confirmed)). Any
//! other connection refuses a device without a recorded key
//! ([`Error::HostKeyUnknown`]), and every connection but a `RecordLater` one
//! refuses a key other than the recorded one, with both fingerprints
//! ([`Error::HostKeyChanged`]), before the login: a key is never accepted
//! silently. After a device was rooted again, reset or replaced, the
//! fingerprint confirmation step shows both fingerprints and, once the user
//! confirms, replaces the key with exactly the one confirmed
//! ([`NewHostKey::Confirmed`](super::NewHostKey::Confirmed)); a factory reset
//! records the new key in place of the old one
//! ([`Session::record_host_key`](super::Session::record_host_key)), or
//! forgets the old one first ([`HostKeyStore::forget`], the Python tools'
//! `--reset-host-key`) and records the new one.
//!
//! A `Record` step records the key of whatever device takes the user's key
//! at the address it was given, under the unit id the caller gave: another
//! of the owner's devices at a stale address gets recorded as this one. A
//! `RecordLater` step records it under the unit id the device reports.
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
//! module could not read. Every change rewrites the whole file under a lock
//! file beside it, `known_hosts.lock`, so that two processes changing the
//! records at once lose nothing.

use std::fs::{self, OpenOptions, TryLockError};
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::thread;
use std::time::{Duration, Instant};

use russh::keys::PublicKey;

use super::key::fingerprint;
use crate::error::Error;

/// The name of the records file in the folder the caller gives.
const FILE_NAME: &str = "known_hosts";

/// The lock file beside it, held while the records are rewritten.
const LOCK_FILE_NAME: &str = "known_hosts.lock";

/// How long a change waits for another process to release the lock, and how
/// often it tries again: a rewrite takes milliseconds.
const LOCK_WAIT: Duration = Duration::from_secs(5);
const LOCK_POLL: Duration = Duration::from_millis(20);

/// The host keys recorded for the devices, one file in a folder.
#[derive(Debug, Clone)]
pub struct HostKeyStore {
    path: PathBuf,
}

impl HostKeyStore {
    /// The records in `folder`. Nothing is read or created until a key is
    /// checked, recorded or forgotten.
    pub fn new(folder: &Path) -> Self {
        Self {
            path: folder.join(FILE_NAME),
        }
    }

    /// The SHA-256 fingerprint of the host key recorded for device
    /// `unit_id`, if any: what a step compares with
    /// [`Session::host_key`](super::Session::host_key) to tell whether the
    /// device's key is recorded.
    pub fn recorded(&self, unit_id: &str) -> Result<Option<String>, Error> {
        Ok(self.keys_of(unit_id)?.first().map(fingerprint))
    }

    /// What the records say of `offered` as the host key of device
    /// `unit_id`.
    pub(crate) fn lookup(&self, unit_id: &str, offered: &PublicKey) -> Result<Recorded, Error> {
        let keys = self.keys_of(unit_id)?;
        if keys.iter().any(|key| key.key_data() == offered.key_data()) {
            return Ok(Recorded::Same);
        }
        Ok(keys
            .first()
            .map_or(Recorded::Nothing, |key| Recorded::Other(fingerprint(key))))
    }

    /// Records `key` as the host key of device `unit_id`, unless it is
    /// recorded already; refuses it when another key is recorded. The session
    /// calls it only after a login succeeded with the key, so a machine that
    /// answers at a wrong address and refuses the login leaves no record.
    pub(crate) fn record(&self, unit_id: &str, key: &PublicKey) -> Result<(), Error> {
        self.locked(|| match self.lookup(unit_id, key)? {
            Recorded::Same => Ok(()),
            Recorded::Nothing => self.write(unit_id, key),
            Recorded::Other(recorded) => Err(changed(unit_id, recorded, key)),
        })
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
        self.locked(|| match self.lookup(unit_id, key)? {
            Recorded::Same => Ok(()),
            Recorded::Other(recorded) if recorded == replaced => self.write(unit_id, key),
            Recorded::Other(recorded) => Err(changed(unit_id, recorded, key)),
            Recorded::Nothing => Err(Error::HostKeyUnknown {
                unit_id: unit_id.to_owned(),
                offered: fingerprint(key),
            }),
        })
    }

    /// Records `key` as the host key of device `unit_id`, replacing whatever
    /// key is recorded for it, for a session connected with
    /// [`NewHostKey::RecordLater`](super::NewHostKey::RecordLater) once it
    /// read the unit id on the device. Writes nothing when `key` is already
    /// the device's one record; otherwise drops every line of `unit_id`, a
    /// damaged one or an old key beside `key` too, and records `key` alone.
    /// Returns the fingerprint of the first readable key it replaced, `None`
    /// when no other readable key was recorded.
    pub(crate) fn overwrite(
        &self,
        unit_id: &str,
        key: &PublicKey,
    ) -> Result<Option<String>, Error> {
        check_unit_id(unit_id)?;
        self.locked(|| {
            let text = self.read()?;
            // Unreadable lines are `None`: they are replaced, not an error.
            let recorded: Vec<_> = text
                .lines()
                .filter_map(|line| record_of(line, unit_id))
                .map(|line| PublicKey::from_openssh(line).ok())
                .collect();
            let same = |other: &PublicKey| other.key_data() == key.key_data();
            if let [Some(only)] = recorded.as_slice() {
                if same(only) {
                    return Ok(None);
                }
            }
            self.write(unit_id, key)?;
            Ok(recorded
                .iter()
                .flatten()
                .find(|other| !same(other))
                .map(fingerprint))
        })
    }

    /// Removes the recorded host key of device `unit_id`, the Python tools'
    /// `--reset-host-key`: the device's next first access, factory reset or
    /// fingerprint confirmation records the key it shows, and any other step
    /// refuses it until then. Returns whether a key was recorded.
    pub fn forget(&self, unit_id: &str) -> Result<bool, Error> {
        check_unit_id(unit_id)?;
        self.locked(|| self.rewrite(unit_id, None))
    }

    /// Runs `change`, which reads the records and rewrites them, under the
    /// operating system's lock on a lock file beside the records
    /// (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5): the device lock keeps
    /// only one device's runs apart, and the file holds every device's key,
    /// so the app and the command-line tool recording two devices at once
    /// would otherwise lose one of the records. The lock goes with the
    /// process, so a process that crashed leaves nothing locked.
    ///
    /// The wait for the lock is bounded: the session takes it inside its
    /// connection, where nothing else can stop it, and a process that holds
    /// it for longer than a rewrite (a suspended `hng`) ends the wait with
    /// [`Error::Timeout`].
    fn locked<T>(&self, change: impl FnOnce() -> Result<T, Error>) -> Result<T, Error> {
        let failed = |error| Error::io(format!("cannot lock {}", self.path.display()), error);
        fs::create_dir_all(self.folder()).map_err(failed)?;
        let lock = OpenOptions::new()
            .create(true)
            .write(true)
            .truncate(false)
            .open(self.path.with_file_name(LOCK_FILE_NAME))
            .map_err(failed)?;
        let start = Instant::now();
        loop {
            match lock.try_lock() {
                Ok(()) => break,
                Err(TryLockError::WouldBlock) if start.elapsed() < LOCK_WAIT => {
                    thread::sleep(LOCK_POLL);
                }
                Err(TryLockError::WouldBlock) => {
                    return Err(Error::Timeout {
                        operation: format!("waiting for the lock on {}", self.path.display()),
                        limit: LOCK_WAIT,
                    })
                }
                Err(TryLockError::Error(error)) => return Err(failed(error)),
            }
        }
        // Dropping the file releases the lock.
        change()
    }

    /// The keys recorded for device `unit_id`, in the order of the file.
    fn keys_of(&self, unit_id: &str) -> Result<Vec<PublicKey>, Error> {
        check_unit_id(unit_id)?;
        let text = self.read()?;
        text.lines()
            .enumerate()
            .filter_map(|(index, line)| record_of(line, unit_id).map(|key| (index, key)))
            .map(|(index, key)| {
                PublicKey::from_openssh(key).map_err(|error| {
                    Error::io(
                        format!(
                            "line {} of {} is not a host key",
                            index + 1,
                            self.path.display()
                        ),
                        io::Error::new(io::ErrorKind::InvalidData, error),
                    )
                })
            })
            .collect()
    }

    /// Makes `key` the one record of device `unit_id`.
    fn write(&self, unit_id: &str, key: &PublicKey) -> Result<(), Error> {
        let line = record_line(unit_id, key).map_err(|error| self.unwritable(error))?;
        self.rewrite(unit_id, Some(&line)).map(drop)
    }

    /// Rewrites the file without the records of `unit_id`, with `record`
    /// appended when given, under a temporary name in its folder and then
    /// renamed, so a failure leaves the records as they were and a reader
    /// never sees half a file. Returns whether `unit_id` had a record;
    /// without one and without `record`, leaves the file as it is. Called
    /// under [`Self::locked`] only.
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
    use std::fs::File;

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
    fn an_overwrite_replaces_any_recorded_key_and_says_which() {
        let (_folder, store) = store();
        store.record("hub-2", &host_key(2)).expect("another hub");

        assert_eq!(store.overwrite("hub-1", &host_key(1)).expect("new"), None);
        assert_eq!(store.overwrite("hub-1", &host_key(1)).expect("same"), None);
        assert_eq!(
            store.overwrite("hub-1", &host_key(3)).expect("replaced"),
            Some(fingerprint(&host_key(1)))
        );

        assert_eq!(
            store.recorded("hub-1").expect("readable"),
            Some(fingerprint(&host_key(3)))
        );
        assert_eq!(
            store.recorded("hub-2").expect("readable"),
            Some(fingerprint(&host_key(2)))
        );
        assert_eq!(store.recorded("hub-3").expect("readable"), None);
        assert_eq!(records(&store).lines().count(), 2);
    }

    #[test]
    fn an_overwrite_replaces_a_damaged_record() {
        let (_folder, store) = store();
        fs::create_dir_all(store.folder()).expect("the folder");
        fs::write(&store.path, "hub-1 ssh-ed25519 broken\n").expect("the file");

        assert_eq!(
            store.overwrite("hub-1", &host_key(1)).expect("replaced"),
            None
        );

        assert_eq!(
            store.recorded("hub-1").expect("readable"),
            Some(fingerprint(&host_key(1)))
        );
        assert_eq!(records(&store).lines().count(), 1);
    }

    #[test]
    fn an_overwrite_leaves_the_key_alone_on_its_line() {
        let (_folder, store) = store();
        let old = format!("hub-1 {}", host_key(1).to_openssh().expect("encodes"));
        let current = format!("hub-1 {}", host_key(2).to_openssh().expect("encodes"));
        fs::create_dir_all(store.folder()).expect("the folder");
        // A hand-edited file with an old key before the device's own.
        fs::write(&store.path, format!("{old}\n{current}\n")).expect("the file");

        assert_eq!(
            store.overwrite("hub-1", &host_key(2)).expect("replaced"),
            Some(fingerprint(&host_key(1)))
        );

        assert_eq!(
            store.lookup("hub-1", &host_key(1)).expect("readable"),
            Recorded::Other(fingerprint(&host_key(2)))
        );
        assert_eq!(records(&store).lines().count(), 1);
    }

    #[test]
    fn a_change_waits_for_the_lock_a_bounded_time() {
        let (_folder, store) = store();
        fs::create_dir_all(store.folder()).expect("the folder");
        // Another process holding the lock, as a suspended one would.
        let held = File::create(store.path.with_file_name(LOCK_FILE_NAME)).expect("the lock");
        held.lock().expect("locked");
        let start = Instant::now();

        let error = store
            .record("hub-1", &host_key(1))
            .expect_err("the lock is held");

        assert_eq!(error.kind(), "timeout");
        assert!(start.elapsed() >= LOCK_WAIT);
        assert!(!store.path.exists(), "nothing is recorded");
        drop(held);
        store
            .record("hub-1", &host_key(1))
            .expect("the lock is free");
    }

    #[test]
    fn records_written_at_once_are_all_kept() {
        let (_folder, store) = store();
        let folder = store.folder().to_owned();

        // Each thread opens the records on its own, as two processes do: the
        // lock is on the file, not on the store.
        let writers: Vec<_> = (1..=16u8)
            .map(|seed| {
                let store = HostKeyStore::new(&folder);
                std::thread::spawn(move || {
                    store
                        .record(&format!("hub-{seed}"), &host_key(seed))
                        .expect("recorded");
                })
            })
            .collect();
        for writer in writers {
            writer.join().expect("the writer ended");
        }

        for seed in 1..=16u8 {
            assert_eq!(
                store.recorded(&format!("hub-{seed}")).expect("readable"),
                Some(fingerprint(&host_key(seed))),
                "hub-{seed}"
            );
        }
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
