//! The journal: what a run was about to change and what it changed, on disk
//! before the engine goes on (`docs/APP_TOOLS_CONTRACTS.md`, section 2.3).
//!
//! One JSON Lines file per run, append only, at
//! `<data folder>/journal/<unit id>/<run id>.jsonl`. Every line has `run`,
//! `seq`, `time` and `type`. The entry names and their fields below are the
//! contract; a reader ignores fields and entries it does not know.

use std::collections::hash_map::RandomState;
use std::collections::BTreeSet;
use std::fmt;
use std::fs::{self, File, OpenOptions, TryLockError};
use std::hash::{BuildHasher, Hasher};
use std::io::{self, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::context::{Mode, UnitId};
use super::event::{
    DeviceRef, RollbackResult, RollbackStepResult, RunResult, Stamped, StepInfo, StepResult,
};
use super::message::Message;
use super::redact::Redactor;
use super::runner::Resume;
use super::step::Writes;
use super::utc::Utc;
use crate::error::{Error, ErrorReport};
use crate::version::VersionInfo;

/// The id of a run: its start time in UTC and a random suffix, such as
/// `20261214T120000Z-3f2a`. Run ids of one device sort in start order.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(transparent)]
pub struct RunId(String);

impl RunId {
    pub(crate) fn new() -> Self {
        // The suffix only tells apart two runs started in the same second.
        // `RandomState` is seeded from the system's random source and changes
        // at every call, which is enough here without a random crate.
        let suffix = RandomState::new().build_hasher().finish() & 0xffff;
        Self(format!("{}-{suffix:04x}", Utc::now().compact()))
    }
}

impl fmt::Display for RunId {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(&self.0)
    }
}

/// A journal entry, before the run id, the sequence number, the time and the
/// redaction.
#[derive(Debug, Serialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub(crate) enum Entry<'a> {
    RunStarted {
        flow: &'a str,
        flow_version: u32,
        tool: VersionInfo,
        device: DeviceRef<'a>,
        mode: Mode,
        steps: Vec<StepInfo>,
    },
    /// A run that did not finish goes on in the same journal after the
    /// user's choice, possibly with a later version of the flow or the tool.
    RunResumed {
        choice: Resume,
        flow_version: u32,
        tool: VersionInfo,
    },
    /// The user's answer to the `confirm` before a step whose way back is
    /// manual: the step runs only after a yes.
    Consent {
        step: &'a str,
        accepted: bool,
    },
    /// Written before the step runs: what it is about to change.
    StepStarted {
        step: &'a str,
        intends: &'a [Message],
    },
    /// What the step changed, written as soon as it ran, before its check;
    /// in a dry run, what it would have changed. `verified` is true only for
    /// a step skipped because `observe` found it done, whose check ran first.
    StepFinished {
        step: &'a str,
        result: StepResult,
        changed: &'a [Message],
        verified: bool,
    },
    /// The check of a step that ran passed.
    StepVerified {
        step: &'a str,
    },
    StepFailed {
        step: &'a str,
        error: &'a ErrorReport,
    },
    RollbackStarted {
        steps: &'a [&'a str],
    },
    RollbackStep {
        step: &'a str,
        result: RollbackStepResult,
    },
    RollbackFinished {
        result: RollbackResult,
    },
    /// Closes the run. Not written when the device may need a rollback: an
    /// interrupted run has no last entry, a failed or cancelled one after a
    /// device change has `run_stopped`; the next start offers to continue or
    /// to roll back either.
    RunFinished {
        result: RunResult,
        exit_code: u8,
    },
    /// The run failed or was cancelled after a step that changed the device,
    /// not undone since. It leaves the journal open.
    RunStopped {
        result: RunResult,
        exit_code: u8,
    },
}

/// What the entries of a run say about its steps.
#[derive(Debug, Clone, Default)]
pub(crate) struct JournalState {
    started: BTreeSet<String>,
    finished: BTreeSet<String>,
    verified: BTreeSet<String>,
    undone: BTreeSet<String>,
}

impl JournalState {
    /// Whether the step ran in this run: it may have changed the device.
    pub(crate) fn was_started(&self, step: &str) -> bool {
        self.started.contains(step)
    }

    /// Whether the step finished in this run and was not undone since.
    pub(crate) fn is_finished(&self, step: &str) -> bool {
        self.finished.contains(step)
    }

    /// Whether the step finished and its check passed in this run, and it
    /// was not undone since.
    pub(crate) fn is_verified(&self, step: &str) -> bool {
        self.verified.contains(step)
    }

    /// Whether a rollback of this run already undid the step.
    pub(crate) fn is_undone(&self, step: &str) -> bool {
        self.undone.contains(step)
    }

    /// A step runs, perhaps again after a rollback undid it: it is no
    /// longer undone.
    fn start(&mut self, step: &str) {
        self.started.insert(step.to_owned());
        self.undone.remove(step);
    }

    /// A step finished: it ran, or `observe` found its effect there again.
    fn finish(&mut self, step: &str, verified: bool) {
        self.finished.insert(step.to_owned());
        if verified {
            self.verify(step);
        }
        self.undone.remove(step);
    }

    fn verify(&mut self, step: &str) {
        self.verified.insert(step.to_owned());
    }

    fn undo(&mut self, step: &str) {
        self.undone.insert(step.to_owned());
        self.finished.remove(step);
        self.verified.remove(step);
    }
}

/// The journal of the current run, open for appending.
pub(crate) struct Journal {
    file: File,
    run: RunId,
    next_seq: u64,
    /// The length of the entries written whole, where a failed write is cut
    /// back to.
    len: u64,
    state: JournalState,
}

impl Journal {
    /// Creates the journal of a new run.
    pub(crate) fn create(data_dir: &Path, unit_id: &UnitId, run: &RunId) -> Result<Self, Error> {
        let folder = folder(data_dir, unit_id);
        fs::create_dir_all(&folder).map_err(Error::Io)?;
        let file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(folder.join(format!("{run}.jsonl")))
            .map_err(Error::Io)?;
        sync_folder(&folder)?;
        Ok(Self {
            file,
            run: run.clone(),
            next_seq: 1,
            len: 0,
            state: JournalState::default(),
        })
    }

    /// Opens the journal of a run that did not finish, to go on with it. An
    /// entry whose write was cut is cut off first, so the next one starts on
    /// a line of its own.
    pub(crate) fn reopen(recorded: &Recorded) -> Result<Self, Error> {
        let mut file = OpenOptions::new()
            .write(true)
            .open(&recorded.path)
            .map_err(Error::Io)?;
        file.set_len(recorded.valid_len).map_err(Error::Io)?;
        file.seek(SeekFrom::End(0)).map_err(Error::Io)?;
        Ok(Self {
            file,
            run: recorded.run.clone(),
            next_seq: recorded.next_seq,
            len: recorded.valid_len,
            state: recorded.state.clone(),
        })
    }

    pub(crate) fn state(&self) -> &JournalState {
        &self.state
    }

    /// Appends an entry, redacted, and waits until it is on disk: the engine
    /// goes on only then (section 2.2, rule 2).
    pub(crate) fn append(&mut self, entry: &Entry<'_>, redactor: &Redactor) -> Result<(), Error> {
        self.append_with(entry, redactor, |file, bytes| {
            file.write_all(bytes)?;
            file.sync_data()
        })
    }

    /// [`Journal::append`], through `write`, which a test replaces with one
    /// that fails halfway.
    fn append_with(
        &mut self,
        entry: &Entry<'_>,
        redactor: &Redactor,
        write: impl FnOnce(&mut File, &[u8]) -> io::Result<()>,
    ) -> Result<(), Error> {
        let line = Stamped {
            run: &self.run,
            seq: self.next_seq,
            time: Some(Utc::now().rfc3339()),
            body: entry,
        };
        let mut bytes = serde_json::to_vec(&redactor.to_value(&line)?)?;
        bytes.push(b'\n');
        if let Err(error) = write(&mut self.file, &bytes) {
            // A write cut short, by a full disk for example, leaves part of
            // the entry in the file: cut it off, so the journal stays
            // readable and the next entry starts on a line of its own. The
            // write's error is the one to report.
            let _ = self.file.set_len(self.len);
            let _ = self.file.seek(SeekFrom::End(0));
            return Err(Error::Io(error));
        }
        self.len += bytes.len() as u64;
        self.next_seq += 1;

        match entry {
            Entry::StepStarted { step, .. } => self.state.start(step),
            Entry::StepFinished { step, verified, .. } => self.state.finish(step, *verified),
            Entry::StepVerified { step } => self.state.verify(step),
            Entry::RollbackStep {
                step,
                result: RollbackStepResult::Undone,
            } => self.state.undo(step),
            _ => {}
        }
        Ok(())
    }
}

/// A run as its journal on disk tells it.
#[derive(Debug)]
pub(crate) struct Recorded {
    pub(crate) run: RunId,
    pub(crate) flow: String,
    pub(crate) flow_version: u32,
    pub(crate) unit_id: String,
    pub(crate) steps: Vec<String>,
    pub(crate) state: JournalState,
    mode: Mode,
    /// The run's flow runs beside an open run (`Flow::runs_beside_open_run`)
    /// and is never one, even when it was cut before its journal was closed.
    beside_open_run: bool,
    closed: bool,
    path: PathBuf,
    next_seq: u64,
    valid_len: u64,
}

/// Takes the device's lock: a lock file in its journal folder, held with the
/// operating system's file lock until the returned file is dropped, so the
/// app and the CLI never run on the same device at once (section 2.2,
/// rule 4). The lock goes with the process, so a run that crashed does not
/// leave the device locked.
pub(crate) fn lock(data_dir: &Path, unit_id: &UnitId) -> Result<File, Error> {
    let folder = folder(data_dir, unit_id);
    fs::create_dir_all(&folder).map_err(Error::Io)?;
    let file = OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(false)
        .open(folder.join("run.lock"))
        .map_err(Error::Io)?;
    match file.try_lock() {
        Ok(()) => Ok(file),
        Err(TryLockError::WouldBlock) => Err(Error::DeviceBusy {
            reason: format!("another run holds device {}", unit_id.as_str()),
        }),
        Err(TryLockError::Error(error)) => Err(Error::Io(error)),
    }
}

/// Returns the device's run that did not finish: a journal of the device,
/// not a dry run, without `run_finished`.
///
/// Every journal of the device is read, not only the newest by name: run ids
/// sort by the clock, which can go back, and two runs started in the same
/// second sort by their random suffix. Only one run of a device can be open,
/// since a new run is refused while one is; two open runs mean the journal
/// folder was changed by hand, and the engine stops rather than pick one.
pub(crate) fn find_open(data_dir: &Path, unit_id: &UnitId) -> Result<Option<Recorded>, Error> {
    let folder = folder(data_dir, unit_id);
    let entries = match fs::read_dir(&folder) {
        Ok(entries) => entries,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(Error::Io(error)),
    };
    let mut open = Vec::new();
    for entry in entries {
        let path = entry.map_err(Error::Io)?.path();
        if path
            .extension()
            .is_none_or(|extension| extension != "jsonl")
        {
            continue;
        }
        let Some(recorded) = Recorded::read(&path)? else {
            continue;
        };
        // A journal for another device is never used (section 2.2, rule 4),
        // even in this device's folder, and neither a dry run nor a flow that
        // runs beside an open run is ever resumed.
        if recorded.unit_id == unit_id.as_str()
            && recorded.mode == Mode::Normal
            && !recorded.beside_open_run
            && !recorded.closed
        {
            open.push(recorded);
        }
    }
    if open.len() > 1 {
        let runs: Vec<String> = open
            .iter()
            .map(|recorded| recorded.run.to_string())
            .collect();
        return Err(Error::Interrupted {
            reason: format!(
                "runs {} of this device did not finish, where only one can: recover by hand",
                runs.join(" and ")
            ),
        });
    }
    Ok(open.pop())
}

/// One line of a journal, as far as resuming needs it.
#[derive(Deserialize)]
struct Line {
    run: String,
    seq: u64,
    #[serde(flatten)]
    entry: ReadEntry,
}

#[derive(Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
enum ReadEntry {
    RunStarted {
        flow: String,
        flow_version: u32,
        device: ReadDevice,
        mode: Mode,
        steps: Vec<ReadStep>,
    },
    StepStarted {
        step: String,
    },
    StepFinished {
        step: String,
        verified: bool,
    },
    StepVerified {
        step: String,
    },
    /// The result is read as any value: one that a later version of the
    /// tool adds is no reason to refuse the journal. Only `undone` changes
    /// what the journal says.
    RollbackStep {
        step: String,
        result: Value,
    },
    RunFinished,
    #[serde(other)]
    Other,
}

#[derive(Deserialize)]
struct ReadDevice {
    unit_id: String,
}

/// `writes` is read as any value: one that a later version of the tool adds
/// counts as a write.
#[derive(Deserialize)]
struct ReadStep {
    id: String,
    writes: Value,
}

impl ReadStep {
    fn runs_beside_open_run(&self) -> bool {
        Writes::deserialize(&self.writes).is_ok_and(Writes::runs_beside_open_run)
    }
}

impl Recorded {
    /// Whether the journal on disk still holds what was read: no entry was
    /// added or cut since.
    pub(crate) fn is_current(&self) -> Result<bool, Error> {
        Ok(Self::read(&self.path)?
            .is_some_and(|now| now.valid_len == self.valid_len && now.next_seq == self.next_seq))
    }

    /// Reads a journal. `None` for a journal with no entry, whose run never
    /// started.
    fn read(path: &Path) -> Result<Option<Self>, Error> {
        let bytes = fs::read(path).map_err(Error::Io)?;
        let mut recorded: Option<Recorded> = None;
        let mut valid_len = 0;

        for (index, line) in bytes.split_inclusive(|byte| *byte == b'\n').enumerate() {
            // A line without its newline is an entry whose write was cut, by a
            // power cut for example. The engine acts on an entry only once it is
            // on disk, so that entry was never acted on: it is left out.
            if !line.ends_with(b"\n") {
                break;
            }
            let number = index + 1;
            let Line { run, seq, entry } =
                serde_json::from_slice(line).map_err(|error| corrupt(path, number, error))?;
            valid_len += line.len() as u64;

            match entry {
                ReadEntry::RunStarted {
                    flow,
                    flow_version,
                    device,
                    mode,
                    steps,
                } => {
                    if recorded.is_some() {
                        return Err(corrupt(path, number, "a second run_started"));
                    }
                    recorded = Some(Recorded {
                        run: RunId(run),
                        flow,
                        flow_version,
                        unit_id: device.unit_id,
                        beside_open_run: steps.iter().all(ReadStep::runs_beside_open_run),
                        steps: steps.into_iter().map(|step| step.id).collect(),
                        state: JournalState::default(),
                        mode,
                        closed: false,
                        path: path.to_owned(),
                        next_seq: 0,
                        valid_len: 0,
                    });
                }
                entry => match recorded.as_mut() {
                    Some(record) => record.note(entry),
                    None => {
                        return Err(corrupt(path, number, "the first entry is not run_started"))
                    }
                },
            }
            if let Some(record) = recorded.as_mut() {
                record.next_seq = seq + 1;
                record.valid_len = valid_len;
            }
        }
        Ok(recorded)
    }

    /// Applies a line after `run_started` to what the journal says.
    fn note(&mut self, entry: ReadEntry) {
        match entry {
            ReadEntry::StepStarted { step } => self.state.start(&step),
            ReadEntry::StepVerified { step } => self.state.verify(&step),
            ReadEntry::StepFinished { step, verified } => self.state.finish(&step, verified),
            ReadEntry::RollbackStep { step, result }
                if RollbackStepResult::deserialize(&result).ok()
                    == Some(RollbackStepResult::Undone) =>
            {
                self.state.undo(&step)
            }
            ReadEntry::RunFinished => self.closed = true,
            ReadEntry::RunStarted { .. } | ReadEntry::RollbackStep { .. } | ReadEntry::Other => {}
        }
    }
}

fn corrupt(path: &Path, line: usize, detail: impl fmt::Display) -> Error {
    Error::Io(io::Error::new(
        io::ErrorKind::InvalidData,
        format!("journal {}, line {line}: {detail}", path.display()),
    ))
}

/// The journal folder of a device.
fn folder(data_dir: &Path, unit_id: &UnitId) -> PathBuf {
    data_dir.join("journal").join(folder_name(unit_id.as_str()))
}

/// Keeps the letters, digits, `-` and `_` of a unit id and writes every other
/// byte as `%XX`, so whatever id a device reports maps to one folder name
/// that cannot climb out of the journal folder (`..`, `/`, `C:`). Two ids
/// that differ only in case share a folder on a case-insensitive disk; the
/// device check of [`find_open`] keeps them apart.
fn folder_name(unit_id: &str) -> String {
    unit_id
        .bytes()
        .map(|byte| {
            if byte.is_ascii_alphanumeric() || byte == b'-' || byte == b'_' {
                char::from(byte).to_string()
            } else {
                format!("%{byte:02X}")
            }
        })
        .collect()
}

/// Makes the new journal's name durable as well as its content: on Unix, a
/// file's entry in its folder reaches the disk with the folder, not with the
/// file. Windows records it with the file.
#[cfg(unix)]
fn sync_folder(folder: &Path) -> Result<(), Error> {
    File::open(folder)
        .and_then(|folder| folder.sync_all())
        .map_err(Error::Io)
}

#[cfg(not(unix))]
fn sync_folder(_folder: &Path) -> Result<(), Error> {
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn folder_names_keep_safe_ids_and_encode_the_rest() {
        assert_eq!(folder_name("HUB-0a1b_2"), "HUB-0a1b_2");
        assert_eq!(folder_name("../x"), "%2E%2E%2Fx");
        assert_eq!(folder_name("C:\\é"), "C%3A%5C%C3%A9");
    }

    #[test]
    fn run_ids_start_with_the_utc_time() {
        let run = RunId::new().to_string();
        let (time, suffix) = run.split_once('-').expect("a suffix");

        assert_eq!(time.len(), "20261214T120000Z".len());
        assert!(time.ends_with('Z') && time.as_bytes()[8] == b'T');
        assert_eq!(suffix.len(), 4);
        assert!(suffix.bytes().all(|byte| byte.is_ascii_hexdigit()));
    }

    #[test]
    fn a_write_that_fails_halfway_is_cut_back() {
        let data_dir = std::env::temp_dir().join(format!("hng-journal-{}-cut", std::process::id()));
        let unit = UnitId::new("unit-1").expect("a unit id");
        let run = RunId::new();
        let redactor = Redactor::default();
        let mut journal = Journal::create(&data_dir, &unit, &run).expect("a journal");
        let entry = Entry::StepVerified { step: "a" };

        journal.append(&entry, &redactor).expect("the first entry");
        let error = journal
            .append_with(&entry, &redactor, |file, bytes| {
                file.write_all(&bytes[..bytes.len() / 2])?;
                Err(io::Error::other("disk full"))
            })
            .expect_err("the write fails");
        journal.append(&entry, &redactor).expect("the next entry");

        let path = folder(&data_dir, &unit).join(format!("{run}.jsonl"));
        let text = fs::read_to_string(&path).expect("the journal");
        let _ = fs::remove_dir_all(&data_dir);
        assert_eq!(error.kind(), "io");
        let seqs: Vec<u64> = text
            .lines()
            .map(|line| {
                let line: Value = serde_json::from_str(line).expect("a whole entry");
                line["seq"].as_u64().expect("a seq")
            })
            .collect();
        assert_eq!(seqs, [1, 2]);
    }
}
