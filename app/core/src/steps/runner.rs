//! Runs a flow: a fresh start, or the continuation or the rollback of a run
//! that did not finish (`docs/APP_TOOLS_CONTRACTS.md`, sections 2.2 to 2.4).

use std::fs::File;
use std::path::Path;

use serde::Serialize;

use super::context::{Cancel, Context, Mode, UnitId};
use super::event::{
    DeviceRef, Event, EventSink, RollbackResult, RollbackStepResult, RunResult, StepResult,
};
use super::flow::Flow;
use super::journal::{self, Entry, Journal, Recorded, RunId};
use super::message::Message;
use super::prompt::Prompter;
use super::redact::Redactor;
use super::step::{Backup, Observed, Recovery, Step, WayBack};
use crate::error::{Error, EXIT_SUCCESS};
use crate::secret::Secret;
use crate::version::VersionInfo;

/// The user's answer to the offer of section 2.4, for a run that did not
/// finish: the CLI's `--resume` and `--rollback`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Resume {
    /// Go on from the first step that is not done.
    Continue,
    /// Undo the steps that changed the device, newest first, through their
    /// way back.
    RollBack,
}

/// A run of this device that did not finish, as [`Runner::open_run`] found
/// it: its journal is readable, belongs to this device and to the flow, and
/// `observe` could tell the state of every step it looked at.
#[derive(Debug)]
pub struct OpenRun {
    recorded: Recorded,
    continue_at: Option<&'static str>,
}

impl OpenRun {
    /// The run's id.
    pub fn run(&self) -> &RunId {
        &self.recorded.run
    }

    /// The step a continuation starts from, the first that `observe` found
    /// not done; `None` when every step is done.
    pub fn continue_at(&self) -> Option<&'static str> {
        self.continue_at
    }
}

/// Runs flows on one device.
///
/// A caller first asks [`Runner::open_run`] whether the device has a run that
/// did not finish. If it has, the user chooses to continue it or to roll it
/// back ([`Runner::resume`]); if not, [`Runner::start`] starts a new run.
///
/// A runner holds the device's lock from its first call until it is dropped:
/// one runner per device at a time, across processes.
pub struct Runner<'r, D> {
    data_dir: &'r Path,
    unit_id: UnitId,
    mode: Mode,
    device: &'r mut D,
    sink: &'r mut dyn EventSink,
    prompter: &'r mut dyn Prompter,
    cancel: Cancel,
    redactor: Redactor,
    seq: u64,
    /// The device's lock, taken by the first call and held until the runner
    /// is dropped, so the user's choice between `open_run` and `resume`
    /// happens under it too.
    lock: Option<File>,
}

impl<'r, D> Runner<'r, D> {
    /// A runner for the device `unit_id`, reached through `device`. Journals
    /// go under `data_dir`, the app's data folder.
    pub fn new(
        data_dir: &'r Path,
        unit_id: UnitId,
        mode: Mode,
        device: &'r mut D,
        sink: &'r mut dyn EventSink,
        prompter: &'r mut dyn Prompter,
        cancel: Cancel,
    ) -> Self {
        Self {
            data_dir,
            unit_id,
            mode,
            device,
            sink,
            prompter,
            cancel,
            redactor: Redactor::default(),
            seq: 1,
            lock: None,
        }
    }

    /// Makes a secret known before the run, such as a Wi-Fi password from a
    /// flag, a secret of the run: the redaction replaces it wherever it shows
    /// up.
    pub fn keep_secret<T: AsRef<str>>(&mut self, secret: &Secret<T>) {
        self.redactor.keep(secret);
    }

    /// Returns the device's last run when it did not finish, after `observe`
    /// has read the state of its steps, from the first that the journal does
    /// not mark finished up to the first that is not done.
    ///
    /// A step whose state `observe` cannot tell stops here: an
    /// [`Error::Interrupted`] that says what it could not tell, with the
    /// step's manual way back. A dry run never resumes, and a flow that writes
    /// nothing, only the host key records or only the udev rule runs beside
    /// an open run (see [`Runner::start`]), so both get `None`.
    pub fn open_run(&mut self, flow: &Flow<D>) -> Result<Option<OpenRun>, Error> {
        self.lock_device()?;
        if self.mode == Mode::DryRun || flow.runs_beside_open_run() {
            return Ok(None);
        }
        let Some(recorded) = journal::find_open(self.data_dir, &self.unit_id)? else {
            return Ok(None);
        };
        let from = resume_point(flow, &recorded)?;
        let mut cx = self.context(recorded.run.clone());
        let continue_at = observe_from(flow, from, &mut cx)?;
        Ok(Some(OpenRun {
            recorded,
            continue_at,
        }))
    }

    /// Starts a new run of `flow`. Refused, as interrupted, while the device
    /// has a run that did not finish: that one is continued or rolled back
    /// first. A flow that writes nothing, such as a status, still runs: it
    /// cannot change what the open run left, and that is when the user most
    /// needs it. So does one that writes only the host key records, the
    /// fingerprint confirmation, which a resume that stops on a changed host
    /// key needs first, or only the udev rule, which a resume that stops
    /// because this computer may not open the Hub needs first.
    pub fn start(&mut self, flow: &Flow<D>) -> Result<RunId, Error> {
        self.lock_device()?;
        if self.mode == Mode::Normal && !flow.runs_beside_open_run() {
            if let Some(recorded) = journal::find_open(self.data_dir, &self.unit_id)? {
                return Err(unfinished(&recorded));
            }
        }
        let run = RunId::new();
        let mut journal = Journal::create(self.data_dir, &self.unit_id, &run)?;
        let mut cx = self.context(run.clone());
        journal.append(
            &Entry::RunStarted {
                flow: flow.name(),
                flow_version: flow.version(),
                tool: VersionInfo::current(),
                device: DeviceRef {
                    unit_id: cx.unit_id,
                },
                mode: cx.mode,
                steps: flow.plan(),
            },
            cx.redactor,
        )?;
        let outcome = cx
            .emit(&run_started(flow, cx.unit_id, cx.mode))
            .and_then(|()| walk(flow, 0, &mut cx, &mut journal))
            .map(|()| RunResult::Success);
        finish(outcome, flow, &mut cx, &mut journal)?;
        Ok(run)
    }

    /// Continues or rolls back a run that [`Runner::open_run`] found, in its
    /// own journal.
    ///
    /// An [`OpenRun`] can outlive the runner that found it, and the lock with
    /// it: the journal is read again under this runner's lock, and a journal
    /// that changed since, continued or rolled back by another runner in
    /// between, is refused as interrupted rather than cut back.
    pub fn resume(
        &mut self,
        flow: &Flow<D>,
        open: OpenRun,
        choice: Resume,
    ) -> Result<RunId, Error> {
        let recorded = open.recorded;
        if self.mode == Mode::DryRun {
            return Err(Error::InvalidArguments {
                message: "a dry run never resumes a run".to_owned(),
            });
        }
        if recorded.unit_id != self.unit_id.as_str() {
            return Err(Error::InvalidArguments {
                message: format!(
                    "run {} belongs to device {}, not to {}",
                    recorded.run,
                    recorded.unit_id,
                    self.unit_id.as_str()
                ),
            });
        }
        self.lock_device()?;
        if !recorded.is_current()? {
            return Err(Error::Interrupted {
                reason: format!(
                    "the journal of run {} changed since it was read: look for the open run again",
                    recorded.run
                ),
            });
        }
        let from = resume_point(flow, &recorded)?;
        let mut journal = Journal::reopen(&recorded)?;
        let mut cx = self.context(recorded.run.clone());
        journal.append(
            &Entry::RunResumed {
                choice,
                flow_version: flow.version(),
                tool: VersionInfo::current(),
            },
            cx.redactor,
        )?;
        let outcome = cx
            .emit(&run_started(flow, cx.unit_id, cx.mode))
            .and_then(|()| go_on(flow, from, choice, &mut cx, &mut journal));
        finish(outcome, flow, &mut cx, &mut journal)?;
        Ok(recorded.run)
    }

    /// Takes the device's lock unless this runner holds it already. Another
    /// runner on the same device, in this process or another, gets
    /// [`Error::DeviceBusy`].
    fn lock_device(&mut self) -> Result<(), Error> {
        if self.lock.is_none() {
            self.lock = Some(journal::lock(self.data_dir, &self.unit_id)?);
        }
        Ok(())
    }

    fn context(&mut self, run: RunId) -> Context<'_, D> {
        Context {
            device: &mut *self.device,
            unit_id: &self.unit_id,
            mode: self.mode,
            cancel: &self.cancel,
            prompter: &mut *self.prompter,
            sink: &mut *self.sink,
            redactor: &mut self.redactor,
            run,
            seq: &mut self.seq,
            step: "",
            would: Vec::new(),
        }
    }
}

fn run_started<'a, D>(flow: &'a Flow<D>, unit_id: &'a UnitId, mode: Mode) -> Event<'a> {
    Event::RunStarted {
        flow: flow.name(),
        device: DeviceRef { unit_id },
        mode,
        steps: flow.plan(),
    }
}

/// Continues a run from the step at `from`, or rolls it back.
fn go_on<D>(
    flow: &Flow<D>,
    from: usize,
    choice: Resume,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<RunResult, Error> {
    match choice {
        Resume::Continue => walk(flow, from, cx, journal).map(|()| RunResult::Success),
        Resume::RollBack => roll_back(flow, cx, journal).map(|()| RunResult::RolledBack),
    }
}

/// The error for a device whose last run did not finish.
fn unfinished(recorded: &Recorded) -> Error {
    Error::Interrupted {
        reason: format!(
            "run {} of flow {} did not finish on this device: continue it or roll it back first",
            recorded.run, recorded.flow
        ),
    }
}

/// Checks that `flow` can go on with a recorded run (section 2.5) and returns
/// the index of the first step the journal does not mark verified: a step
/// that ran but whose check failed, or was cut, is observed again.
fn resume_point<D>(flow: &Flow<D>, recorded: &Recorded) -> Result<usize, Error> {
    if recorded.flow != flow.name() {
        return Err(unfinished(recorded));
    }
    let missing: Vec<&str> = recorded
        .steps
        .iter()
        .map(String::as_str)
        .filter(|id| flow.step(id).is_none())
        .collect();
    if !missing.is_empty() {
        return Err(Error::Interrupted {
            reason: format!(
                "run {} was started by version {} of flow {}, and version {} has no step {}: \
                 finish it with the version that started it, or recover by hand",
                recorded.run,
                recorded.flow_version,
                flow.name(),
                flow.version(),
                missing.join(", ")
            ),
        });
    }
    Ok(flow
        .steps()
        .iter()
        .position(|step| !recorded.state.is_verified(step.id()))
        .unwrap_or(flow.steps().len()))
}

/// Observes the steps from `from` until the first that is not done, and
/// returns that one. The steps after it are not observed: their state may
/// depend on it, such as an SSH step after the root.
fn observe_from<D>(
    flow: &Flow<D>,
    from: usize,
    cx: &mut Context<'_, D>,
) -> Result<Option<&'static str>, Error> {
    for step in flow.steps().iter().skip(from) {
        let step = step.as_ref();
        cx.enter(step.id());
        let observed = step
            .observe(cx)
            .map_err(|error| step_error(step.id(), error, cx.redactor))?;
        match observed {
            Observed::Done => {}
            Observed::NotDone => return Ok(Some(step.id())),
            Observed::Unknown(what) => {
                let error = unknown_state(step, what, cx.redactor);
                return Err(step_error(step.id(), error, cx.redactor));
            }
        }
    }
    Ok(None)
}

/// Runs the steps of `flow` from the index `from`, with a safe point before
/// each.
fn walk<D>(
    flow: &Flow<D>,
    from: usize,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    for step in flow.steps().iter().skip(from) {
        cx.checkpoint()?;
        let step = step.as_ref();
        run_step(flow, step, cx, journal).map_err(|error| failed(step.id(), error, cx, journal))?;
    }
    Ok(())
}

/// One step: `observe` first, so a step already done is checked and skipped,
/// never run again blindly (section 2.2, rule 3); then the preconditions, the
/// backup gate, the user's consent to a manual way back, the journal entry,
/// the run, what it changed in the journal and the check.
fn run_step<D>(
    flow: &Flow<D>,
    step: &dyn Step<D>,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    let id = step.id();
    cx.enter(id);
    cx.emit(&Event::StepStarted { step: id })?;
    match step.observe(cx)? {
        Observed::Unknown(what) => return Err(unknown_state(step, what, cx.redactor)),
        Observed::Done => {
            step.verify(cx)?;
            journal.append(
                &Entry::StepFinished {
                    step: id,
                    result: StepResult::Skipped,
                    changed: &[],
                    verified: true,
                },
                cx.redactor,
            )?;
            return finished(id, StepResult::Skipped, &[], cx);
        }
        Observed::NotDone => {}
    }

    step.preconditions(cx)?;
    if let Some(Backup::Step(backup)) = step.backup() {
        backup_gate(flow, backup, cx, journal)?;
    }
    if let (WayBack::ManualWithConsent(recovery), Mode::Normal) = (step.way_back(), cx.mode) {
        consent(id, recovery, cx, journal)?;
    }
    journal.append(
        &Entry::StepStarted {
            step: id,
            intends: &step.intends(),
        },
        cx.redactor,
    )?;
    let changed = step.run(cx)?;
    let (result, changed) = match cx.mode {
        Mode::Normal => (StepResult::Done, changed),
        Mode::DryRun => (StepResult::DryRun, cx.take_would()),
    };
    // What the step changed goes to the journal as soon as it ran, before
    // the check, which may fail or be cut: the journal then still says what
    // changed on the device (section 2.2, rule 2).
    journal.append(
        &Entry::StepFinished {
            step: id,
            result,
            changed: &changed,
            verified: false,
        },
        cx.redactor,
    )?;
    if cx.mode == Mode::Normal {
        step.verify(cx)?;
        journal.append(&Entry::StepVerified { step: id }, cx.redactor)?;
    }
    finished(id, result, &changed, cx)
}

/// A step that names a backup runs only after that backup step has finished
/// and verified in the same run, as the journal records it (section 2.2,
/// rule 1), and the backup is still there: a run continued days later must
/// not trust a backup that was removed since. In a dry run, the backup's own
/// dry run is enough.
fn backup_gate<D>(
    flow: &Flow<D>,
    backup: &'static str,
    cx: &mut Context<'_, D>,
    journal: &Journal,
) -> Result<(), Error> {
    let state = journal.state();
    let backed_up = match cx.mode {
        Mode::Normal => state.is_verified(backup),
        Mode::DryRun => state.is_finished(backup),
    };
    if !backed_up {
        return Err(Error::PreconditionFailed {
            unmet: Message::new("steps.backup_not_verified").with("backup", backup),
        });
    }
    match cx.mode {
        Mode::Normal => backup_still_there(flow, backup, cx),
        Mode::DryRun => Ok(()),
    }
}

/// Runs the backup step's check again. A backup whose check fails is gone:
/// an unmet precondition of the step that needs it, named after the backup.
/// Making it again is no answer once a flash step was cut, since it would
/// copy a half-written device; putting the file back lets the run go on or
/// roll back. Any other error of the check, a cancel or a read that failed,
/// says nothing about the backup and is returned as it is.
fn backup_still_there<D>(
    flow: &Flow<D>,
    backup: &'static str,
    cx: &mut Context<'_, D>,
) -> Result<(), Error> {
    let Some(step) = flow.step(backup) else {
        return Ok(());
    };
    step.verify(cx).map_err(|error| match error {
        Error::VerificationFailed { .. } | Error::PreconditionFailed { .. } => {
            Error::PreconditionFailed {
                unmet: Message::new("steps.backup_gone")
                    .with("backup", backup)
                    .with("check", redact_messages(error, cx.redactor).to_string()),
            }
        }
        error => error,
    })
}

/// Asks the user to accept a step whose way back is manual, before it runs,
/// and records the answer in the journal. A no ends the run as cancelled.
/// A dry run does not ask: it writes nothing.
fn consent<D>(
    step: &'static str,
    recovery: Recovery,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    let accepted = cx.confirm(
        "manual_way_back",
        Message::new("steps.confirm_manual_way_back")
            .with("step", step)
            .with("recovery", recovery.key)
            .with("guide", recovery.guide),
    )?;
    journal.append(&Entry::Consent { step, accepted }, cx.redactor)?;
    if accepted {
        return Ok(());
    }
    Err(Error::Cancelled {
        reason: "the user did not accept a step whose way back is manual".to_owned(),
    })
}

/// Announces that a step finished, once the journal has it.
fn finished<D>(
    step: &'static str,
    result: StepResult,
    changed: &[Message],
    cx: &mut Context<'_, D>,
) -> Result<(), Error> {
    cx.emit(&Event::StepFinished {
        step,
        result,
        changed,
    })
}

/// Undoes the steps of the run that changed the device and are not undone
/// yet, newest first. Files on this computer, such as the backup, are kept.
fn roll_back<D>(
    flow: &Flow<D>,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    let state = journal.state();
    let steps: Vec<&dyn Step<D>> = flow
        .steps()
        .iter()
        .rev()
        .map(|step| step.as_ref())
        .filter(|step| {
            step.writes().changes_device()
                && state.was_started(step.id())
                && !state.is_undone(step.id())
        })
        .collect();
    let ids: Vec<&str> = steps.iter().map(|step| step.id()).collect();
    journal.append(&Entry::RollbackStarted { steps: &ids }, cx.redactor)?;
    cx.emit(&Event::RollbackStarted { steps: &ids })?;

    let outcome = undo_all(flow, &steps, cx, journal);
    let result = match outcome {
        Ok(()) => RollbackResult::Done,
        Err(_) => RollbackResult::Stopped,
    };
    let recorded = journal.append(&Entry::RollbackFinished { result }, cx.redactor);
    let announced = cx.emit(&Event::RollbackFinished { result });
    outcome.and(recorded).and(announced)
}

fn undo_all<D>(
    flow: &Flow<D>,
    steps: &[&dyn Step<D>],
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    for step in steps {
        cx.checkpoint()?;
        undo_step(flow, *step, cx, journal)
            .map_err(|error| failed(step.id(), error, cx, journal))?;
    }
    Ok(())
}

/// Undoes one step through its way back. A step whose state `observe` cannot
/// tell is not touched (section 2.4, point 3), and a step whose way back
/// restores a backup is not touched without it.
fn undo_step<D>(
    flow: &Flow<D>,
    step: &dyn Step<D>,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    let id = step.id();
    cx.enter(id);
    let observed = step.observe(cx)?;
    if let Observed::Unknown(what) = observed {
        return Err(unknown_state(step, what, cx.redactor));
    }
    let result = match step.way_back() {
        // Undone even when `observe` finds it not done: a write cut halfway
        // can leave the device in neither state, and restoring what the run
        // saved before is right in both.
        WayBack::Automatic => {
            if let Some(Backup::Step(backup)) = step.backup() {
                backup_still_there(flow, backup, cx)?;
            }
            step.undo(cx)?;
            match step.observe(cx)? {
                Observed::NotDone => RollbackStepResult::Undone,
                Observed::Done => {
                    return Err(Error::VerificationFailed {
                        mismatch: Message::new("steps.still_done_after_undo"),
                    });
                }
                Observed::Unknown(what) => return Err(unknown_state(step, what, cx.redactor)),
            }
        }
        WayBack::Manual(recovery) | WayBack::ManualWithConsent(recovery)
            if observed == Observed::Done =>
        {
            return Err(manual_way_back(recovery));
        }
        WayBack::Manual(_) | WayBack::ManualWithConsent(_) | WayBack::NotNeeded => {
            RollbackStepResult::NotNeeded
        }
    };
    journal.append(&Entry::RollbackStep { step: id, result }, cx.redactor)?;
    cx.emit(&Event::RollbackStep { step: id, result })
}

/// The error for a step whose state `observe` cannot tell: the engine stops
/// and says what it could not tell, redacted, with the step's manual way
/// back.
fn unknown_state<D>(step: &dyn Step<D>, what: Message, redactor: &Redactor) -> Error {
    let what = redactor.message(what);
    let reason = match step.way_back().recovery() {
        Some(recovery) => format!(
            "cannot tell whether the step is done ({what}); to recover by hand: {} (see {})",
            recovery.key, recovery.guide
        ),
        None => format!("cannot tell whether the step is done ({what})"),
    };
    Error::Interrupted { reason }
}

/// The error for a step a rollback cannot undo itself: the user undoes it by
/// hand, then rolls back again.
fn manual_way_back(recovery: Recovery) -> Error {
    Error::Interrupted {
        reason: format!(
            "the step is done and its way back is manual: {} (see {}); \
             roll back again once it is undone",
            recovery.key, recovery.guide
        ),
    }
}

/// Redacts the message an error carries as parameters, before the error is
/// rendered as text.
fn redact_messages(error: Error, redactor: &Redactor) -> Error {
    match error {
        Error::PreconditionFailed { unmet } => Error::PreconditionFailed {
            unmet: redactor.message(unmet),
        },
        Error::VerificationFailed { mismatch } => Error::VerificationFailed {
            mismatch: redactor.message(mismatch),
        },
        error => error,
    }
}

/// Wraps an error raised inside a step, redacted, with the step's id: its
/// message as parameters first, then its text.
fn step_error(step: &'static str, error: Error, redactor: &Redactor) -> Error {
    let error = redact_messages(error, redactor);
    let mut report = error.report();
    report.message = redactor.text(&report.message);
    report.step = Some(step.to_owned());
    Error::StepFailed {
        text: redactor.text(&format!("step {step}: {error}")),
        report,
    }
}

/// Records a step's error in the journal and the events, and returns it.
///
/// The step's error is the one the caller needs, so it is returned even when
/// the journal or the sink cannot take this record; a journal that cannot
/// take it cannot take `run_finished` either, and reads as unfinished at the
/// next start.
fn failed<D>(
    step: &'static str,
    error: Error,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Error {
    let error = step_error(step, error, cx.redactor);
    let report = error.report();
    let _ = journal.append(
        &Entry::StepFailed {
            step,
            error: &report,
        },
        cx.redactor,
    );
    let _ = cx.emit(&Event::StepFailed {
        step,
        error: &report,
    });
    error
}

/// Ends a run: `run_finished` in the events, always the last. In the
/// journal, `run_finished` closes the run, except when the device may need a
/// rollback (section 2.4): an interrupted run writes nothing, and a run that
/// failed or was cancelled after a step that changed the device, not undone
/// since, writes `run_stopped`. Both stay open, so the next start offers to
/// continue or to roll back. The journal of a flow that runs beside an open
/// run is never an open run, so how it ends does not matter (`journal::find_open`).
fn finish<D>(
    outcome: Result<RunResult, Error>,
    flow: &Flow<D>,
    cx: &mut Context<'_, D>,
    journal: &mut Journal,
) -> Result<(), Error> {
    let (result, exit_code) = match &outcome {
        Ok(result) => (*result, EXIT_SUCCESS),
        Err(error) if error.kind() == "interrupted" => (RunResult::Interrupted, error.exit_code()),
        Err(error) if error.kind() == "cancelled" => (RunResult::Cancelled, error.exit_code()),
        Err(error) => (RunResult::Failed, error.exit_code()),
    };
    let changed_device = cx.mode == Mode::Normal && changed_device(flow, journal);
    let closed = match result {
        RunResult::Interrupted => Ok(()),
        RunResult::Failed | RunResult::Cancelled if changed_device => {
            journal.append(&Entry::RunStopped { result, exit_code }, cx.redactor)
        }
        _ => journal.append(&Entry::RunFinished { result, exit_code }, cx.redactor),
    };
    let announced = cx.emit(&Event::RunFinished { result, exit_code });
    outcome.and(closed).and(announced)
}

/// Whether a step of the run that changes the device was started and not
/// undone since.
fn changed_device<D>(flow: &Flow<D>, journal: &Journal) -> bool {
    let state = journal.state();
    flow.steps().iter().any(|step| {
        step.writes().changes_device()
            && state.was_started(step.id())
            && !state.is_undone(step.id())
    })
}
