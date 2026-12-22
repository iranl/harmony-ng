//! The engine's rules, with fake steps on a fake device: the rules of
//! section 2.2, resume and rollback (2.4), flow versions (2.5), the prompts
//! (2.6), the shapes of the events and the journal (3 and 2.3), and the
//! redaction with sentinel secrets (5.4).

use std::collections::BTreeSet;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use serde_json::{json, Value};

use super::event::{
    DeviceRef, Event, RollbackResult, RollbackStepResult, RunResult, Stamped, StepInfo, StepResult,
};
use super::redact::Redactor;
use super::*;
use crate::error::Error;
use crate::secret::Secret;
use crate::version::VersionInfo;

const UNIT: &str = "unit-1";

/// A device that remembers which steps' effects it holds.
#[derive(Default)]
struct Device {
    applied: BTreeSet<&'static str>,
    unknown: BTreeSet<&'static str>,
    unmet: BTreeSet<&'static str>,
    failing_check: BTreeSet<&'static str>,
    /// Steps whose undo reports success but leaves the effect in place.
    stuck: BTreeSet<&'static str>,
    log: Vec<String>,
    /// Asks the run to stop right after the first write of this step.
    cancel_after: Option<(&'static str, Cancel)>,
    /// Asks the run to stop inside the check of this step, as a long hash
    /// of a backup file would, at a safe point.
    cancel_in_check: Option<(&'static str, Cancel)>,
    /// Steps whose check cannot read what it checks.
    unreadable: BTreeSet<&'static str>,
    /// Steps whose check finds what it checks missing, as an unmet
    /// precondition rather than a mismatch.
    missing: BTreeSet<&'static str>,
    /// When set, the first write of each step logs the last journal entry on
    /// disk in this folder at that moment.
    journal_probe: Option<PathBuf>,
}

/// A step that applies its own id to the device in two writes, with a safe
/// point between them.
struct Fake {
    id: &'static str,
    writes: Writes,
    way_back: WayBack,
    backup: Option<Backup>,
}

impl Step<Device> for Fake {
    fn id(&self) -> &'static str {
        self.id
    }

    fn writes(&self) -> Writes {
        self.writes
    }

    fn intends(&self) -> Vec<Message> {
        vec![Message::new("fake.apply").with("step", self.id)]
    }

    fn preconditions(&self, cx: &mut Context<'_, Device>) -> Result<(), Error> {
        if cx.device().unmet.contains(self.id) {
            return Err(Error::PreconditionFailed {
                unmet: Message::new("fake.unmet"),
            });
        }
        Ok(())
    }

    fn observe(&self, cx: &mut Context<'_, Device>) -> Result<Observed, Error> {
        let device = cx.device();
        Ok(if device.unknown.contains(self.id) {
            Observed::Unknown(Message::new("fake.unreadable"))
        } else if device.applied.contains(self.id) {
            Observed::Done
        } else {
            Observed::NotDone
        })
    }

    fn run(&self, cx: &mut Context<'_, Device>) -> Result<Vec<Message>, Error> {
        let id = self.id;
        cx.write(Message::new("fake.apply").with("step", id), |device| {
            if let Some(folder) = &device.journal_probe {
                let entry = last_journal_entry(folder);
                device.log.push(format!("journal before {id}: {entry}"));
            }
            device.applied.insert(id);
            device.log.push(format!("apply {id}"));
            if let Some((step, cancel)) = &device.cancel_after {
                if *step == id {
                    cancel.cancel();
                }
            }
            Ok(())
        })?;
        cx.checkpoint()?;
        cx.write(Message::new("fake.finish").with("step", id), |device| {
            device.log.push(format!("finish {id}"));
            Ok(())
        })?;
        Ok(vec![Message::new("fake.applied").with("step", id)])
    }

    fn verify(&self, cx: &mut Context<'_, Device>) -> Result<(), Error> {
        if let Some((step, cancel)) = &cx.device().cancel_in_check {
            if *step == self.id {
                cancel.cancel();
            }
        }
        cx.checkpoint()?;
        let device = cx.device();
        if device.unreadable.contains(self.id) {
            return Err(Error::Io(io::Error::other("permission denied")));
        }
        if device.missing.contains(self.id) {
            return Err(Error::PreconditionFailed {
                unmet: Message::new("fake.missing"),
            });
        }
        if device.applied.contains(self.id) && !device.failing_check.contains(self.id) {
            return Ok(());
        }
        Err(Error::VerificationFailed {
            mismatch: Message::new("fake.not_applied"),
        })
    }

    fn way_back(&self) -> WayBack {
        self.way_back.clone()
    }

    fn backup(&self) -> Option<Backup> {
        self.backup
    }

    fn undo(&self, cx: &mut Context<'_, Device>) -> Result<(), Error> {
        let id = self.id;
        cx.write(Message::new("fake.undo").with("step", id), |device| {
            if !device.stuck.contains(id) {
                device.applied.remove(id);
            }
            device.log.push(format!("undo {id}"));
            Ok(())
        })
    }
}

fn step(
    id: &'static str,
    writes: Writes,
    way_back: WayBack,
    backup: Option<Backup>,
) -> Box<dyn Step<Device>> {
    Box::new(Fake {
        id,
        writes,
        way_back,
        backup,
    })
}

fn backup() -> Box<dyn Step<Device>> {
    step("backup", Writes::Computer, WayBack::NotNeeded, None)
}

fn on_device(id: &'static str) -> Box<dyn Step<Device>> {
    step(id, Writes::Device, WayBack::Automatic, None)
}

/// A flash step that needs the step `backup` before it.
fn on_flash(id: &'static str) -> Box<dyn Step<Device>> {
    step(
        id,
        Writes::Flash,
        WayBack::Automatic,
        Some(Backup::Step("backup")),
    )
}

/// A flash step that cannot have a backup before it.
fn flash_with_consent(id: &'static str) -> Box<dyn Step<Device>> {
    step(
        id,
        Writes::Flash,
        WayBack::ManualWithConsent(recovery()),
        None,
    )
}

fn by_hand(id: &'static str) -> Box<dyn Step<Device>> {
    step(id, Writes::Device, WayBack::Manual(recovery()), None)
}

fn recovery() -> Recovery {
    Recovery {
        key: "fake.recover_by_hand",
        guide: "docs/FAKE.md#recovery",
    }
}

fn flow(version: u32, steps: Vec<Box<dyn Step<Device>>>) -> Flow<Device> {
    Flow::new("fake_flow", version, steps).expect("a valid flow")
}

/// Collects the events as the sink gets them.
#[derive(Default)]
struct Events(Vec<Value>);

impl EventSink for Events {
    fn emit(&mut self, event: &Value) -> Result<(), Error> {
        self.0.push(event.clone());
        Ok(())
    }
}

/// Answers every prompt with a fixed answer.
struct Answers {
    confirm: bool,
    choice: &'static str,
    action: ActionAnswer,
}

impl Default for Answers {
    fn default() -> Self {
        Self {
            confirm: true,
            choice: "home",
            action: ActionAnswer::Done,
        }
    }
}

impl Prompter for Answers {
    fn confirm(&mut self, _prompt: &Prompt) -> Result<bool, Error> {
        Ok(self.confirm)
    }

    fn choose(&mut self, _prompt: &Prompt) -> Result<String, Error> {
        Ok(self.choice.to_owned())
    }

    fn text(&mut self, _prompt: &Prompt) -> Result<String, Error> {
        Ok("Living room".to_owned())
    }

    fn secret(&mut self, _prompt: &Prompt) -> Result<Secret<String>, Error> {
        Ok(Secret::new(WIFI_SENTINEL.to_owned()))
    }

    fn action(&mut self, _prompt: &Prompt) -> Result<ActionAnswer, Error> {
        Ok(self.action)
    }
}

/// A data folder removed at the end of the test.
struct TempFolder(PathBuf);

impl TempFolder {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("hng-steps-{}-{name}", std::process::id()));
        let _ = fs::remove_dir_all(&path);
        fs::create_dir_all(&path).expect("a temporary folder");
        Self(path)
    }
}

impl Drop for TempFolder {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// A data folder, a device and what a runner needs around them.
struct Bench {
    folder: TempFolder,
    unit: UnitId,
    mode: Mode,
    device: Device,
    events: Events,
    answers: Answers,
    cancel: Cancel,
}

impl Bench {
    fn new(name: &str) -> Self {
        Self {
            folder: TempFolder::new(name),
            unit: UnitId::new(UNIT).expect("a unit id"),
            mode: Mode::Normal,
            device: Device::default(),
            events: Events::default(),
            answers: Answers::default(),
            cancel: Cancel::default(),
        }
    }

    fn runner(&mut self) -> Runner<'_, Device> {
        Runner::new(
            &self.folder.0,
            self.unit.clone(),
            self.mode,
            &mut self.device,
            &mut self.events,
            &mut self.answers,
            self.cancel.clone(),
        )
    }

    fn start(&mut self, flow: &Flow<Device>) -> Result<RunId, Error> {
        self.runner().start(flow)
    }

    fn open_run(&mut self, flow: &Flow<Device>) -> Result<Option<OpenRun>, Error> {
        self.runner().open_run(flow)
    }

    fn resume(&mut self, flow: &Flow<Device>, choice: Resume) -> Result<RunId, Error> {
        let mut runner = self.runner();
        let open = runner.open_run(flow)?.expect("an unfinished run");
        runner.resume(flow, open, choice)
    }

    /// Starts a run that the cancellation stops right after the first write
    /// of `step`, then starts afresh as the next session would: no events,
    /// no cancellation, an empty device log.
    fn interrupt_in(&mut self, flow: &Flow<Device>, step: &'static str) -> Error {
        self.device.cancel_after = Some((step, self.cancel.clone()));
        let error = self.start(flow).expect_err("the run stops");
        self.restart();
        error
    }

    fn restart(&mut self) {
        self.events = Events::default();
        self.cancel = Cancel::default();
        self.device.cancel_after = None;
        self.device.log.clear();
    }

    fn event_types(&self) -> Vec<String> {
        self.events.0.iter().map(entry_type).collect()
    }

    fn events_of(&self, kind: &str) -> Vec<&Value> {
        self.events
            .0
            .iter()
            .filter(|event| event["type"] == kind)
            .collect()
    }

    fn last_event(&self) -> &Value {
        self.events.0.last().expect("an event")
    }

    fn journal_folder(&self) -> PathBuf {
        self.folder.0.join("journal").join(UNIT)
    }

    fn journal_files(&self) -> Vec<PathBuf> {
        journal_files(&self.journal_folder())
    }

    /// The lines of the newest journal.
    fn journal(&self) -> Vec<Value> {
        let newest = self.journal_files().pop().expect("a journal");
        journal_lines(&newest)
    }

    fn journal_entry(&self, kind: &str) -> Value {
        self.journal()
            .into_iter()
            .find(|entry| entry["type"] == kind)
            .expect("an entry of that type")
    }

    fn journal_types(&self) -> Vec<String> {
        self.journal().iter().map(entry_type).collect()
    }

    /// Writes a journal by hand, as an earlier run would have left it.
    fn write_journal(&self, lines: &[Value]) {
        self.write_journal_named(HAND_RUN, lines);
    }

    fn write_journal_named(&self, run: &str, lines: &[Value]) {
        let text: String = lines.iter().map(|line| format!("{line}\n")).collect();
        fs::create_dir_all(self.journal_folder()).expect("the journal folder");
        fs::write(self.journal_folder().join(format!("{run}.jsonl")), text)
            .expect("a journal written by hand");
    }
}

const HAND_RUN: &str = "20260101T000000Z-0001";

fn journal_files(folder: &Path) -> Vec<PathBuf> {
    let mut files: Vec<PathBuf> = fs::read_dir(folder)
        .expect("the journal folder")
        .map(|entry| entry.expect("a folder entry").path())
        .filter(|path| {
            path.extension()
                .is_some_and(|extension| extension == "jsonl")
        })
        .collect();
    files.sort();
    files
}

fn journal_lines(path: &Path) -> Vec<Value> {
    fs::read_to_string(path)
        .expect("a journal")
        .lines()
        .map(|line| serde_json::from_str(line).expect("a JSON line"))
        .collect()
}

fn entry_type(entry: &Value) -> String {
    entry["type"].as_str().expect("a type").to_owned()
}

/// The type and step of the last entry on disk of the newest journal.
fn last_journal_entry(folder: &Path) -> String {
    let newest = journal_files(folder).pop().expect("a journal");
    let last = journal_lines(&newest).pop().expect("an entry");
    format!(
        "{} {}",
        entry_type(&last),
        last["step"].as_str().unwrap_or("-")
    )
}

/// The `run_started` line of a journal written by hand.
fn hand_run_started(unit: &str, version: u32, steps: &[&str]) -> Value {
    let steps: Vec<Value> = steps
        .iter()
        .map(|id| json!({"id": id, "writes": "device"}))
        .collect();
    hand_line(
        1,
        json!({
            "type": "run_started",
            "flow": "fake_flow",
            "flow_version": version,
            "tool": {"version": "0.1.0", "git_describe": "unknown"},
            "device": {"unit_id": unit},
            "mode": "normal",
            "steps": steps,
        }),
    )
}

/// A journal line written by hand: `entry` with the run, `seq` and the time.
fn hand_line(seq: u64, entry: Value) -> Value {
    let mut line = json!({"run": HAND_RUN, "seq": seq, "time": "2026-01-01T00:00:00.000Z"});
    let fields = line.as_object_mut().expect("an object");
    for (name, value) in entry.as_object().expect("an object") {
        fields.insert(name.clone(), value.clone());
    }
    line
}

// The run.

#[test]
fn a_flow_runs_every_step_and_closes_its_journal() {
    let mut bench = Bench::new("runs");
    let flow = flow(1, vec![backup(), on_device("a"), on_flash("kernel")]);

    let run = bench.start(&flow).expect("the run succeeds");

    assert_eq!(
        bench.device.log,
        [
            "apply backup",
            "finish backup",
            "apply a",
            "finish a",
            "apply kernel",
            "finish kernel"
        ]
    );
    let per_step = ["step_started", "step_finished"];
    let mut expected = vec!["run_started"];
    expected.extend(per_step.repeat(3));
    expected.push("run_finished");
    assert_eq!(bench.event_types(), expected);
    let per_step = ["step_started", "step_finished", "step_verified"];
    let mut expected = vec!["run_started"];
    expected.extend(per_step.repeat(3));
    expected.push("run_finished");
    assert_eq!(bench.journal_types(), expected);
    assert_eq!(bench.last_event()["result"], "success");
    assert_eq!(bench.last_event()["exit_code"], 0);

    let run = run.to_string();
    for (index, event) in bench.events.0.iter().enumerate() {
        assert_eq!(event["run"], run);
        assert_eq!(event["seq"], index + 1);
    }
    for (index, entry) in bench.journal().iter().enumerate() {
        assert_eq!(entry["run"], run);
        assert_eq!(entry["seq"], index + 1);
    }
    assert!(bench.open_run(&flow).expect("journals readable").is_none());
}

#[test]
fn a_step_already_done_is_checked_and_skipped_not_run_again() {
    let mut bench = Bench::new("skips");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.device.applied.insert("a");

    bench.start(&flow).expect("the run succeeds");

    assert_eq!(bench.device.log, ["apply backup", "finish backup"]);
    let finished = bench.events_of("step_finished");
    assert_eq!(finished[1]["step"], "a");
    assert_eq!(finished[1]["result"], "skipped");
    assert_eq!(finished[1]["changed"], json!([]));
    let started: Vec<Value> = bench
        .journal()
        .into_iter()
        .filter(|entry| entry["type"] == "step_started")
        .map(|entry| entry["step"].clone())
        .collect();
    assert_eq!(started, [json!("backup")]);
}

#[test]
fn a_step_found_done_is_still_checked() {
    let mut bench = Bench::new("skip-check");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.device.applied.insert("a");
    bench.device.failing_check.insert("a");

    let error = bench.start(&flow).expect_err("the check fails");

    assert_eq!(error.kind(), "verification_failed");
    assert_eq!(error.report().step.as_deref(), Some("a"));
    assert_eq!(bench.device.log, ["apply backup", "finish backup"]);
}

#[test]
fn a_step_whose_state_is_unknown_is_not_run_on_a_guess() {
    let mut bench = Bench::new("unknown");
    let flow = flow(1, vec![backup(), by_hand("manual")]);
    bench.device.unknown.insert("manual");

    let error = bench.start(&flow).expect_err("the run stops");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.report().step.as_deref(), Some("manual"));
    assert!(error.report().message.contains("fake.recover_by_hand"));
    assert_eq!(bench.device.log, ["apply backup", "finish backup"]);
}

#[test]
fn the_journal_has_the_step_on_disk_before_its_first_write() {
    let mut bench = Bench::new("write-ahead");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.device.journal_probe = Some(bench.journal_folder());

    bench.start(&flow).expect("the run succeeds");

    assert_eq!(
        bench.device.log,
        [
            "journal before backup: step_started backup",
            "apply backup",
            "finish backup",
            "journal before a: step_started a",
            "apply a",
            "finish a",
        ]
    );
}

#[test]
fn an_unmet_precondition_stops_before_the_step_with_code_9() {
    let mut bench = Bench::new("precondition");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.device.unmet.insert("a");

    let error = bench.start(&flow).expect_err("the run fails");

    assert_eq!(error.kind(), "precondition_failed");
    assert_eq!(error.exit_code(), 9);
    assert_eq!(error.report().step.as_deref(), Some("a"));
    assert_eq!(bench.device.log, ["apply backup", "finish backup"]);
    // Nothing changed the device: the run closes.
    let journal = bench.journal();
    assert_eq!(journal[journal.len() - 2]["type"], "step_failed");
    assert_eq!(journal[journal.len() - 1]["type"], "run_finished");
    assert_eq!(journal[journal.len() - 1]["result"], "failed");
    assert_eq!(journal[journal.len() - 1]["exit_code"], 9);
    assert_eq!(bench.last_event()["result"], "failed");
    assert_eq!(bench.last_event()["exit_code"], 9);
    assert!(bench.open_run(&flow).expect("journal readable").is_none());
}

#[test]
fn a_failed_check_stops_the_flow_with_code_10() {
    let mut bench = Bench::new("check");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.device.failing_check.insert("a");

    let error = bench.start(&flow).expect_err("the run fails");

    assert_eq!(error.kind(), "verification_failed");
    assert_eq!(error.exit_code(), 10);
    assert_eq!(error.report().step.as_deref(), Some("a"));
    assert!(!bench.device.log.iter().any(|line| line.ends_with(" b")));
    let failed = bench.events_of("step_failed");
    assert_eq!(failed[0]["error"]["kind"], "verification_failed");
    assert_eq!(failed[0]["error"]["step"], "a");
    // What `a` changed is in the journal although its check failed.
    let journal = bench.journal();
    let a: Vec<&Value> = journal
        .iter()
        .filter(|entry| entry["step"] == "a")
        .collect();
    let types: Vec<String> = a.iter().map(|entry| entry_type(entry)).collect();
    assert_eq!(types, ["step_started", "step_finished", "step_failed"]);
    assert_eq!(
        a[1]["changed"],
        json!([{"key": "fake.applied", "params": {"step": "a"}}])
    );
    assert_eq!(a[1]["verified"], false);
}

#[test]
fn a_host_key_record_or_the_udev_rule_whose_check_fails_closes_its_run() {
    for (writes, name) in &BESIDE[1..] {
        let mut bench = Bench::new(&format!("beside-failed-{name}"));
        bench.device.failing_check.insert("beside");

        bench.start(&beside(*writes)).expect_err("the check fails");

        // It changed nothing on the device: nothing to roll back.
        let finished = bench.journal().pop().expect("an entry");
        assert_eq!(finished["type"], "run_finished");
        assert_eq!(finished["result"], "failed");
    }
}

#[test]
fn a_run_that_fails_after_changing_the_device_stays_open_for_a_rollback() {
    let mut bench = Bench::new("stopped");
    let flow = flow(1, vec![backup(), on_flash("kernel"), on_device("b")]);
    bench.device.failing_check.insert("kernel");

    bench.start(&flow).expect_err("the check fails");

    let stopped = bench.journal().pop().expect("an entry");
    assert_eq!(stopped["type"], "run_stopped");
    assert_eq!(stopped["result"], "failed");
    assert_eq!(stopped["exit_code"], 10);
    assert_eq!(bench.last_event()["type"], "run_finished");
    assert_eq!(bench.last_event()["result"], "failed");

    bench.restart();
    assert!(bench.start(&flow).is_err());
    bench.restart();
    bench
        .resume(&flow, Resume::RollBack)
        .expect("the rollback succeeds");
    assert_eq!(bench.device.log, ["undo kernel"]);
    assert!(bench.open_run(&flow).expect("journal readable").is_none());
}

// The backup gate and the manual way back.

#[test]
fn flows_that_break_the_step_rules_are_refused() {
    fn build(steps: Vec<Box<dyn Step<Device>>>) -> Option<FlowError> {
        Flow::new("fake_flow", 1, steps).err()
    }

    assert_eq!(
        build(vec![backup(), on_device("a"), on_device("a")]),
        Some(FlowError::DuplicateStep("a"))
    );
    assert_eq!(
        build(vec![step("a", Writes::Device, WayBack::NotNeeded, None)]),
        Some(FlowError::NoWayBack("a"))
    );
    assert_eq!(
        build(vec![
            backup(),
            step(
                "kernel",
                Writes::Flash,
                WayBack::Manual(recovery()),
                Some(Backup::Step("backup"))
            ),
        ]),
        Some(FlowError::FlashWithoutAutomaticWayBack("kernel"))
    );
    assert_eq!(
        build(vec![step(
            "kernel",
            Writes::Flash,
            WayBack::Automatic,
            None
        )]),
        Some(FlowError::FlashWithoutBackup("kernel"))
    );
    assert_eq!(
        build(vec![on_flash("kernel"), backup()]),
        Some(FlowError::BackupAfterStep {
            step: "kernel",
            backup: "backup"
        })
    );
    assert_eq!(
        build(vec![on_flash("kernel")]),
        Some(FlowError::UnknownBackup {
            step: "kernel",
            backup: "backup"
        })
    );
    assert!(build(vec![
        flash_with_consent("firmware"),
        backup(),
        on_flash("kernel")
    ])
    .is_none());
}

#[test]
fn each_flash_step_waits_for_its_own_backup() {
    let mut bench = Bench::new("gate-per-step");
    let flow = flow(
        1,
        vec![
            flash_with_consent("firmware"),
            backup(),
            on_device("a"),
            on_flash("kernel"),
        ],
    );

    bench.start(&flow).expect("the run succeeds");

    assert_eq!(
        bench.device.log,
        [
            "apply firmware",
            "finish firmware",
            "apply backup",
            "finish backup",
            "apply a",
            "finish a",
            "apply kernel",
            "finish kernel",
        ]
    );
}

#[test]
fn a_manual_way_back_on_flash_runs_only_after_the_user_accepts_it() {
    let mut bench = Bench::new("consent");
    let flow = flow(1, vec![on_device("a"), flash_with_consent("firmware")]);

    bench.start(&flow).expect("the run succeeds");

    let prompt = bench.events_of("prompt")[0].clone();
    assert_eq!(prompt["id"], "manual_way_back");
    assert_eq!(prompt["kind"], "confirm");
    assert_eq!(prompt["key"], "steps.confirm_manual_way_back");
    assert_eq!(
        prompt["params"],
        json!({"guide": "docs/FAKE.md#recovery", "recovery": "fake.recover_by_hand", "step": "firmware"})
    );
    let consent = bench.journal_entry("consent");
    assert_eq!(consent["step"], "firmware");
    assert_eq!(consent["accepted"], true);
    assert!(bench.device.applied.contains("firmware"));
}

#[test]
fn a_declined_manual_way_back_cancels_the_run_and_keeps_it_open() {
    let mut bench = Bench::new("consent-declined");
    let flow = flow(1, vec![on_device("a"), flash_with_consent("firmware")]);
    bench.answers.confirm = false;

    let error = bench.start(&flow).expect_err("the run is cancelled");

    assert_eq!(error.kind(), "cancelled");
    assert_eq!(error.exit_code(), 17);
    assert_eq!(error.report().step.as_deref(), Some("firmware"));
    assert!(!bench.device.applied.contains("firmware"));
    assert_eq!(bench.journal_entry("consent")["accepted"], false);
    // Step `a` changed the device: the journal stays open for a rollback.
    let journal = bench.journal_types();
    assert_eq!(journal.last().map(String::as_str), Some("run_stopped"));
    assert_eq!(bench.journal_entry("run_stopped")["exit_code"], 17);
    assert_eq!(bench.last_event()["type"], "run_finished");
    assert_eq!(bench.last_event()["result"], "cancelled");

    bench.restart();
    bench
        .resume(&flow, Resume::RollBack)
        .expect("the rollback succeeds");
    assert_eq!(bench.device.log, ["undo a"]);
}

#[test]
fn a_dry_run_does_not_ask_for_consent() {
    let mut bench = Bench::new("consent-dry-run");
    bench.mode = Mode::DryRun;
    bench.answers.confirm = false;
    let flow = flow(1, vec![flash_with_consent("firmware")]);

    bench.start(&flow).expect("the dry run succeeds");

    assert!(bench.events_of("prompt").is_empty());
    assert_eq!(bench.events_of("would").len(), 2);
}

#[test]
fn a_backup_whose_check_did_not_pass_is_made_again_before_the_flash() {
    let mut bench = Bench::new("gate");
    let flow = flow(1, vec![backup(), on_flash("kernel")]);
    // The journal says that the backup ran, not that its check passed.
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["backup", "kernel"]),
        hand_line(2, json!({"type": "step_started", "step": "backup", "intends": []})),
        hand_line(
            3,
            json!({"type": "step_finished", "step": "backup", "result": "done", "changed": [], "verified": false}),
        ),
    ]);

    bench
        .resume(&flow, Resume::Continue)
        .expect("the run goes on");

    assert_eq!(
        bench.device.log,
        [
            "apply backup",
            "finish backup",
            "apply kernel",
            "finish kernel"
        ]
    );
}

#[test]
fn a_flash_step_checks_its_backup_again_when_a_run_goes_on() {
    let mut bench = Bench::new("gate-again");
    let flow = flow(1, vec![backup(), on_flash("kernel")]);
    // The journal says that the backup passed its check, but the backup is
    // gone from the device's fake state since.
    let journal = [
        hand_run_started(UNIT, 1, &["backup", "kernel"]),
        hand_line(
            2,
            json!({"type": "step_started", "step": "backup", "intends": []}),
        ),
        hand_line(
            3,
            json!({"type": "step_finished", "step": "backup", "result": "done", "changed": [], "verified": false}),
        ),
        hand_line(4, json!({"type": "step_verified", "step": "backup"})),
    ];
    bench.write_journal(&journal);

    let error = bench
        .resume(&flow, Resume::Continue)
        .expect_err("the gate refuses");

    assert_eq!(error.kind(), "precondition_failed");
    assert_eq!(error.exit_code(), 9);
    assert_eq!(error.report().step.as_deref(), Some("kernel"));
    assert!(error
        .report()
        .message
        .contains(r#"steps.backup_gone (backup="backup""#));
    assert!(bench.device.log.is_empty());

    // A check that reports the backup missing as an unmet precondition says
    // the same.
    bench.restart();
    bench.write_journal(&journal);
    bench.device.applied.insert("backup");
    bench.device.missing.insert("backup");
    let error = bench
        .resume(&flow, Resume::Continue)
        .expect_err("the gate refuses");
    assert!(error.report().message.contains("steps.backup_gone"));
    assert!(error.report().message.contains("fake.missing"));
}

#[test]
fn only_a_failed_check_of_the_backup_says_that_it_is_gone() {
    let mut bench = Bench::new("gate-other-errors");
    let flow = flow(1, vec![backup(), on_flash("kernel")]);
    bench.interrupt_in(&flow, "kernel");
    // The cut write did not reach the device: the kernel step runs again.
    bench.device.applied.remove("kernel");

    bench.device.unreadable.insert("backup");
    let error = bench
        .resume(&flow, Resume::Continue)
        .expect_err("the check cannot read");
    assert_eq!(error.kind(), "io");
    assert!(!error.to_string().contains("steps.backup_gone"));

    bench.restart();
    bench.device.unreadable.clear();
    bench.device.cancel_in_check = Some(("backup", bench.cancel.clone()));
    let error = bench
        .resume(&flow, Resume::Continue)
        .expect_err("the check is cancelled");
    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.exit_code(), 11);
    assert_eq!(bench.last_event()["result"], "interrupted");
    assert_eq!(
        bench.journal().pop().expect("an entry")["type"],
        "step_failed"
    );
}

#[test]
fn a_backup_found_done_by_a_later_session_lets_the_flash_step_run() {
    let mut bench = Bench::new("gate-skipped");
    let flow = flow(1, vec![backup(), on_flash("kernel")]);
    bench.interrupt_in(&flow, "backup");

    bench
        .resume(&flow, Resume::Continue)
        .expect("the run goes on");

    assert_eq!(bench.device.log, ["apply kernel", "finish kernel"]);
    assert_eq!(bench.events_of("step_finished")[0]["result"], "skipped");
}

// Cancellation.

#[test]
fn a_cancel_stops_at_the_next_safe_point_and_leaves_the_journal_open() {
    let mut bench = Bench::new("cancel");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.device.cancel_after = Some(("a", bench.cancel.clone()));

    let error = bench.start(&flow).expect_err("the run stops");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.exit_code(), 11);
    assert_eq!(error.report().step.as_deref(), Some("a"));
    assert_eq!(
        bench.device.log,
        ["apply backup", "finish backup", "apply a"]
    );
    let types = bench.event_types();
    assert_eq!(types[types.len() - 2..], ["step_failed", "run_finished"]);
    assert_eq!(bench.last_event()["result"], "interrupted");
    assert_eq!(bench.last_event()["exit_code"], 11);
    assert_eq!(
        bench.journal_types(),
        [
            "run_started",
            "step_started",
            "step_finished",
            "step_verified",
            "step_started",
            "step_failed"
        ]
    );

    bench.restart();
    assert!(bench.open_run(&flow).expect("journal readable").is_some());
}

#[test]
fn a_cancel_before_a_step_stops_before_it() {
    let mut bench = Bench::new("cancel-early");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.cancel.cancel();

    let error = bench.start(&flow).expect_err("the run stops");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.report().step, None);
    assert!(bench.device.log.is_empty());
    assert_eq!(bench.event_types(), ["run_started", "run_finished"]);
    assert_eq!(bench.journal_types(), ["run_started"]);
}

// Resume.

#[test]
fn a_new_run_is_refused_while_the_last_one_is_unfinished() {
    let mut bench = Bench::new("refused");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.interrupt_in(&flow, "a");

    let error = bench.start(&flow).expect_err("the start is refused");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.exit_code(), 11);
    assert!(error.to_string().contains("did not finish"));
    assert_eq!(bench.journal_files().len(), 1);
    assert!(bench.events.0.is_empty());
}

#[test]
fn resume_continues_after_a_step_found_done() {
    let mut bench = Bench::new("resume-done");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.interrupt_in(&flow, "a");

    let open = bench
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    assert_eq!(open.continue_at(), Some("b"));
    let first_run = open.run().clone();
    let run = bench
        .resume(&flow, Resume::Continue)
        .expect("the run goes on");

    assert_eq!(run, first_run);
    assert_eq!(bench.device.log, ["apply b", "finish b"]);
    assert_eq!(
        bench.event_types(),
        [
            "run_started",
            "step_started",
            "step_finished",
            "step_started",
            "step_finished",
            "run_finished"
        ]
    );
    assert_eq!(bench.events_of("step_finished")[0]["result"], "skipped");
    let journal = bench.journal_types();
    assert_eq!(
        journal[6..],
        [
            "run_resumed",
            "step_finished",
            "step_started",
            "step_finished",
            "step_verified",
            "run_finished"
        ]
    );
    assert_eq!(bench.journal_entry("run_resumed")["choice"], "continue");
    assert!(bench.open_run(&flow).expect("journal readable").is_none());
}

#[test]
fn resume_runs_again_a_step_found_not_done() {
    let mut bench = Bench::new("resume-not-done");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.interrupt_in(&flow, "a");
    // The write did not reach the device after all.
    bench.device.applied.remove("a");

    let open = bench
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    assert_eq!(open.continue_at(), Some("a"));
    bench
        .resume(&flow, Resume::Continue)
        .expect("the run goes on");

    assert_eq!(
        bench.device.log,
        ["apply a", "finish a", "apply b", "finish b"]
    );
}

#[test]
fn resume_stops_on_a_step_whose_state_is_unknown() {
    let mut bench = Bench::new("resume-unknown");
    let flow = flow(1, vec![backup(), by_hand("manual"), on_device("b")]);
    bench.interrupt_in(&flow, "manual");
    bench.device.unknown.insert("manual");
    let journal = bench.journal();

    let error = bench.open_run(&flow).expect_err("no offer on a guess");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.exit_code(), 11);
    assert_eq!(error.report().step.as_deref(), Some("manual"));
    let message = error.report().message;
    assert!(message.contains("fake.unreadable"));
    assert!(message.contains("fake.recover_by_hand"));
    assert!(message.contains("docs/FAKE.md#recovery"));
    assert_eq!(bench.journal(), journal);
    assert!(bench.device.log.is_empty());
}

#[test]
fn an_entry_cut_by_a_power_cut_is_dropped_before_the_journal_goes_on() {
    let mut bench = Bench::new("power-cut");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.interrupt_in(&flow, "a");
    let path = bench.journal_files().pop().expect("a journal");
    let mut text = fs::read_to_string(&path).expect("a journal");
    text.push_str(r#"{"run":"x","seq":9,"ty"#);
    fs::write(&path, text).expect("a cut entry");

    bench
        .resume(&flow, Resume::Continue)
        .expect("the run goes on");

    let journal = bench.journal();
    for (index, entry) in journal.iter().enumerate() {
        assert_eq!(entry["seq"], index + 1);
    }
    assert_eq!(journal.last().expect("an entry")["type"], "run_finished");
}

#[test]
fn a_damaged_journal_is_reported_not_guessed() {
    let mut bench = Bench::new("damaged");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["backup", "a"]),
        json!("not an entry"),
        hand_line(
            3,
            json!({"type": "step_started", "step": "a", "intends": []}),
        ),
    ]);

    let error = bench.open_run(&flow).expect_err("the journal is damaged");

    assert_eq!(error.kind(), "io");
    assert!(error.to_string().contains("line 2"));
}

// Rollback.

#[test]
fn rollback_undoes_the_device_steps_newest_first_and_keeps_the_backup() {
    let mut bench = Bench::new("rollback");
    let flow = flow(
        1,
        vec![backup(), on_device("a"), on_device("b"), on_device("c")],
    );
    bench.interrupt_in(&flow, "c");

    bench
        .resume(&flow, Resume::RollBack)
        .expect("the rollback succeeds");

    assert_eq!(bench.device.log, ["undo c", "undo b", "undo a"]);
    assert_eq!(bench.device.applied, BTreeSet::from(["backup"]));
    assert_eq!(
        bench.event_types(),
        [
            "run_started",
            "rollback_started",
            "rollback_step",
            "rollback_step",
            "rollback_step",
            "rollback_finished",
            "run_finished",
        ]
    );
    assert_eq!(
        bench.events_of("rollback_started")[0]["steps"],
        json!(["c", "b", "a"])
    );
    assert!(bench
        .events_of("rollback_step")
        .iter()
        .all(|event| event["result"] == "undone"));
    assert_eq!(bench.events_of("rollback_finished")[0]["result"], "done");
    assert_eq!(bench.last_event()["result"], "rolled_back");
    assert_eq!(bench.last_event()["exit_code"], 0);
    assert_eq!(bench.journal_entry("run_resumed")["choice"], "roll_back");
    assert!(bench.open_run(&flow).expect("journal readable").is_none());
}

#[test]
fn rollback_stops_at_a_manual_way_back_until_the_user_undid_it() {
    let mut bench = Bench::new("rollback-manual");
    let flow = flow(1, vec![backup(), by_hand("manual"), on_device("a")]);
    bench.interrupt_in(&flow, "a");

    let error = bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.report().step.as_deref(), Some("manual"));
    assert!(error.report().message.contains("fake.recover_by_hand"));
    assert_eq!(bench.device.log, ["undo a"]);
    assert_eq!(bench.events_of("rollback_finished")[0]["result"], "stopped");
    assert_eq!(bench.last_event()["result"], "interrupted");

    // The user undoes it by hand, then rolls back again.
    bench.restart();
    bench.device.applied.remove("manual");
    bench
        .resume(&flow, Resume::RollBack)
        .expect("the rollback succeeds");

    assert!(bench.device.log.is_empty());
    assert_eq!(
        bench.events_of("rollback_started")[0]["steps"],
        json!(["manual"])
    );
    assert_eq!(bench.events_of("rollback_step")[0]["result"], "not_needed");
    assert_eq!(bench.last_event()["result"], "rolled_back");
}

#[test]
fn rollback_leaves_a_step_whose_state_is_unknown_alone() {
    let mut bench = Bench::new("rollback-unknown");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.interrupt_in(&flow, "b");
    bench.device.unknown.insert("a");

    let error = bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.report().step.as_deref(), Some("a"));
    assert_eq!(bench.device.log, ["undo b"]);
    assert!(bench.device.applied.contains("a"));
}

#[test]
fn a_flash_step_is_not_undone_without_its_backup() {
    let mut bench = Bench::new("rollback-backup-gone");
    let flow = flow(1, vec![backup(), on_flash("kernel")]);
    bench.interrupt_in(&flow, "kernel");
    bench.device.applied.remove("backup");

    let error = bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");

    assert_eq!(error.kind(), "precondition_failed");
    assert_eq!(error.report().step.as_deref(), Some("kernel"));
    assert!(error.report().message.contains("steps.backup_gone"));
    assert!(bench.device.log.is_empty());
    bench.restart();
    assert!(bench.open_run(&flow).expect("journal readable").is_some());
}

#[test]
fn an_undo_that_leaves_the_step_done_stops_the_rollback() {
    let mut bench = Bench::new("rollback-stuck");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.interrupt_in(&flow, "b");
    bench.device.stuck.insert("b");

    let error = bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");

    assert_eq!(error.kind(), "verification_failed");
    assert_eq!(error.report().step.as_deref(), Some("b"));
    assert!(error
        .report()
        .message
        .contains("steps.still_done_after_undo"));
    assert!(bench.events_of("rollback_step").is_empty());
    assert_eq!(bench.events_of("rollback_finished")[0]["result"], "stopped");
    assert!(bench.device.applied.contains("a"));
}

#[test]
fn a_step_run_again_after_a_rollback_is_undone_by_the_next_one() {
    let mut bench = Bench::new("rollback-twice");
    let flow = flow(
        1,
        vec![backup(), by_hand("manual"), on_device("a"), on_device("c")],
    );
    bench.interrupt_in(&flow, "c");
    // The rollback undoes c and a, then stops at the manual way back.
    bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");
    // Continue runs a again, and c until a cancel cuts it.
    bench.restart();
    bench.device.cancel_after = Some(("c", bench.cancel.clone()));
    bench
        .resume(&flow, Resume::Continue)
        .expect_err("the run stops in c");
    assert_eq!(bench.device.log, ["apply a", "finish a", "apply c"]);

    bench.restart();
    bench
        .resume(&flow, Resume::RollBack)
        .expect_err("the rollback stops");

    assert_eq!(
        bench.events_of("rollback_started")[0]["steps"],
        json!(["c", "a", "manual"])
    );
    assert_eq!(bench.device.log, ["undo c", "undo a"]);
}

// Dry run.

#[test]
fn a_dry_run_reports_every_write_and_makes_none() {
    let mut bench = Bench::new("dry-run");
    bench.mode = Mode::DryRun;
    let flow = flow(1, vec![backup(), on_device("a"), on_flash("kernel")]);

    bench.start(&flow).expect("the dry run succeeds");

    assert!(bench.device.log.is_empty());
    assert!(bench.device.applied.is_empty());
    assert_eq!(bench.events_of("run_started")[0]["mode"], "dry_run");
    let would: Vec<&Value> = bench.events_of("would");
    assert_eq!(would.len(), 6);
    assert_eq!(would[2]["key"], "fake.apply");
    assert_eq!(would[2]["params"], json!({"step": "a"}));
    for finished in bench.events_of("step_finished") {
        assert_eq!(finished["result"], "dry_run");
    }
    assert_eq!(
        bench.events_of("step_finished")[1]["changed"],
        json!([
            {"key": "fake.apply", "params": {"step": "a"}},
            {"key": "fake.finish", "params": {"step": "a"}},
        ])
    );
    let journal = bench.journal();
    assert_eq!(journal[0]["mode"], "dry_run");
    assert_eq!(journal[2]["verified"], false);
}

#[test]
fn a_dry_run_is_never_resumed() {
    let mut bench = Bench::new("dry-run-resume");
    bench.mode = Mode::DryRun;
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.cancel.cancel();
    bench.start(&flow).expect_err("the dry run stops");

    bench.restart();
    bench.mode = Mode::Normal;

    assert!(bench.open_run(&flow).expect("journals readable").is_none());
    bench.start(&flow).expect("a new run starts");
}

#[test]
fn a_dry_run_looks_for_no_open_run_and_leaves_it_open() {
    let mut bench = Bench::new("dry-run-open");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.interrupt_in(&flow, "a");

    bench.mode = Mode::DryRun;
    assert!(bench.open_run(&flow).expect("journals readable").is_none());
    bench.start(&flow).expect("the dry run succeeds");

    bench.mode = Mode::Normal;
    assert!(bench.open_run(&flow).expect("journals readable").is_some());
}

// One device per run.

#[test]
fn a_result_from_a_later_tool_version_does_not_lock_the_device_out() {
    let mut bench = Bench::new("later-value");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["backup", "a"]),
        hand_line(
            2,
            json!({"type": "rollback_step", "step": "a", "result": "skipped_by_newer_tool"}),
        ),
        hand_line(
            3,
            json!({"type": "run_finished", "result": "rolled_back", "exit_code": 0}),
        ),
    ]);

    assert!(bench.open_run(&flow).expect("journals readable").is_none());
    bench.start(&flow).expect("a new run starts");
}

#[test]
fn a_journal_of_another_device_is_never_used() {
    let mut bench = Bench::new("other-device");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.write_journal(&[
        hand_run_started("unit-2", 1, &["backup", "a"]),
        hand_line(
            2,
            json!({"type": "step_started", "step": "backup", "intends": []}),
        ),
    ]);

    assert!(bench.open_run(&flow).expect("journals readable").is_none());
    bench.start(&flow).expect("a new run starts");
}

#[test]
fn an_unfinished_run_cannot_be_resumed_on_another_device() {
    let mut bench = Bench::new("resume-other-device");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.interrupt_in(&flow, "a");
    let open = bench
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");

    bench.unit = UnitId::new("unit-2").expect("a unit id");
    let error = bench
        .runner()
        .resume(&flow, open, Resume::Continue)
        .expect_err("refused");

    assert_eq!(error.kind(), "invalid_arguments");
    assert!(bench.device.log.is_empty());
}

#[test]
fn a_second_runner_on_the_same_device_is_refused_while_the_first_holds_it() {
    let mut bench = Bench::new("lock");
    let flow = flow(1, vec![backup(), on_device("a")]);
    let folder = bench.folder.0.clone();
    let unit = bench.unit.clone();
    let (mut device, mut events, mut answers) =
        (Device::default(), Events::default(), Answers::default());
    let mut other = || {
        Runner::new(
            &folder,
            unit.clone(),
            Mode::Normal,
            &mut device,
            &mut events,
            &mut answers,
            Cancel::default(),
        )
        .start(&flow)
    };

    let mut first = bench.runner();
    assert!(first.open_run(&flow).expect("journals readable").is_none());
    let error = other().expect_err("the device is busy");
    assert_eq!(error.kind(), "device_busy");
    assert_eq!(error.exit_code(), 8);

    drop(first);
    other().expect("the lock is free again");
}

#[test]
fn an_open_run_found_before_another_runner_closed_it_is_refused() {
    let mut bench = Bench::new("stale-open-run");
    let flow = flow(1, vec![backup(), on_device("a"), on_device("b")]);
    bench.interrupt_in(&flow, "b");
    let stale = bench
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    bench
        .resume(&flow, Resume::RollBack)
        .expect("another runner rolls the run back");
    bench.restart();

    let error = bench
        .runner()
        .resume(&flow, stale, Resume::Continue)
        .expect_err("refused");

    assert_eq!(error.kind(), "interrupted");
    assert!(bench.device.log.is_empty());
    assert_eq!(
        bench.journal().pop().expect("an entry")["type"],
        "run_finished"
    );
}

#[test]
fn every_journal_of_the_device_is_checked_for_an_open_run() {
    let mut bench = Bench::new("open-among-closed");
    let flow = flow(1, vec![backup(), on_device("a")]);
    let started = hand_line(
        2,
        json!({"type": "step_started", "step": "backup", "intends": []}),
    );
    // The open run sorts first: the clock went back, or the same second and a
    // lower random suffix.
    bench.write_journal_named(
        "20260101T000000Z-0001",
        &[hand_run_started(UNIT, 1, &["backup", "a"]), started.clone()],
    );
    bench.write_journal_named(
        "20260101T000000Z-ffff",
        &[
            hand_run_started(UNIT, 1, &["backup", "a"]),
            hand_line(
                2,
                json!({"type": "run_finished", "result": "success", "exit_code": 0}),
            ),
        ],
    );

    assert!(bench.open_run(&flow).expect("journals readable").is_some());
    assert_eq!(
        bench.start(&flow).expect_err("refused").kind(),
        "interrupted"
    );

    // Two open runs: the folder was changed by hand, nothing is guessed.
    bench.write_journal_named(
        "20260101T000000Z-ffff",
        &[hand_run_started(UNIT, 1, &["backup", "a"]), started],
    );
    let error = bench.open_run(&flow).expect_err("two open runs");
    assert_eq!(error.kind(), "interrupted");
    assert!(error.to_string().contains("recover by hand"));
}

#[test]
fn a_secret_inside_the_engine_s_own_fields_does_not_hide_an_open_run() {
    // A Wi-Fi password that is a date, two that are words of the journal, one
    // that is a step id and one that is a rollback result.
    const SECRETS: [&str; 5] = ["20990101", "finished", "normal", "wifi", "undone"];
    let mut bench = Bench::new("redaction-fields");
    bench.unit = UnitId::new("20990101000000-000123").expect("a unit id");
    let flow = flow(
        1,
        vec![
            backup(),
            by_hand("manual"),
            on_device("wifi"),
            on_device("b"),
        ],
    );
    bench.device.cancel_after = Some(("b", bench.cancel.clone()));
    let mut runner = bench.runner();
    for secret in SECRETS {
        runner.keep_secret(&Secret::new(secret));
    }
    runner.start(&flow).expect_err("the run stops");
    drop(runner);
    // The rollback undoes b and wifi, then stops at the manual way back.
    bench.restart();
    let mut runner = bench.runner();
    for secret in SECRETS {
        runner.keep_secret(&Secret::new(secret));
    }
    let open = runner
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    runner
        .resume(&flow, open, Resume::RollBack)
        .expect_err("the rollback stops");
    drop(runner);
    bench.restart();

    let open = bench
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    assert_eq!(open.continue_at(), Some("wifi"));
}

#[test]
fn a_reading_a_host_key_record_or_the_udev_rule_runs_beside_an_open_run() {
    for (writes, name) in BESIDE {
        let mut bench = Bench::new(&format!("beside-{name}"));
        let install = flow(1, vec![backup(), on_device("a")]);
        bench.interrupt_in(&install, "a");
        let beside = beside(writes);

        // As a caller does: look for an open run first, then start.
        assert!(bench
            .open_run(&beside)
            .expect("journals readable")
            .is_none());
        bench.start(&beside).expect("the flow runs");
        // A run that is cut, or killed, leaves its journal open.
        bench.cancel.cancel();
        bench.start(&beside).expect_err("the flow stops");
        bench.restart();
        bench.write_journal_named("20270101T000000Z-0002", &[beside_run_started(name)]);

        let open = bench
            .open_run(&install)
            .expect("journals readable")
            .expect("the install is still open");
        assert_eq!(open.continue_at(), None);
        assert_eq!(bench.journal_files().len(), 4);
    }
}

#[test]
fn a_run_with_a_reading_and_a_write_stays_the_open_run() {
    let flow = flow(1, vec![backup(), on_device("a")]);
    // A reading before a write, as `stock_fw_check` in `hub_install`; and a
    // `writes` value from a later tool, which counts as a write.
    for (name, writes) in [
        ("mixed", ["nothing", "device"]),
        ("unknown", ["nothing", "nvram"]),
    ] {
        let mut bench = Bench::new(&format!("open-{name}"));
        let mut started = hand_run_started(UNIT, 1, &["backup", "a"]);
        started["steps"] = json!([
            {"id": "backup", "writes": writes[0]},
            {"id": "a", "writes": writes[1]},
        ]);
        bench.write_journal(&[started]);

        assert!(bench.open_run(&flow).expect("journal readable").is_some());
        assert_eq!(
            bench.start(&flow).expect_err("refused").kind(),
            "interrupted"
        );
    }
}

#[test]
fn a_reading_a_host_key_record_or_the_udev_rule_cut_hard_does_not_hold_the_device() {
    for (_, name) in BESIDE {
        let mut bench = Bench::new(&format!("beside-alone-{name}"));
        bench.write_journal(&[beside_run_started(name)]);

        bench
            .start(&flow(1, vec![backup(), on_device("a")]))
            .expect("a writing flow starts");
    }
}

#[test]
fn a_flow_that_writes_files_is_refused_beside_an_open_run() {
    let mut bench = Bench::new("beside-computer");
    bench.interrupt_in(&flow(1, vec![backup(), on_device("a")]), "a");
    let files = flow(
        1,
        vec![step("files", Writes::Computer, WayBack::NotNeeded, None)],
    );

    assert_eq!(
        bench.start(&files).expect_err("refused").kind(),
        "interrupted"
    );
}

#[test]
fn a_flow_with_one_step_that_writes_is_refused_beside_an_open_run() {
    let mut bench = Bench::new("read-only-mixed");
    bench.interrupt_in(&flow(1, vec![backup(), on_device("a")]), "a");
    let mixed = flow(
        1,
        vec![
            step("check", Writes::Nothing, WayBack::NotNeeded, None),
            on_device("b"),
        ],
    );

    let error = bench.start(&mixed).expect_err("refused");

    assert_eq!(error.kind(), "interrupted");
    assert!(bench.device.log.is_empty());
}

/// A one-step flow that runs beside an open run: a status that writes
/// nothing, a fingerprint confirmation that writes only the host keys, or the
/// udev rule.
fn beside(writes: Writes) -> Flow<Device> {
    flow(1, vec![step("beside", writes, WayBack::NotNeeded, None)])
}

/// The `writes` values of the flows that run beside an open run, with their
/// stable names in a journal.
const BESIDE: [(Writes, &str); 3] = [
    (Writes::Nothing, "nothing"),
    (Writes::HostKeys, "host_keys"),
    (Writes::UsbRule, "usb_rule"),
];

/// The `run_started` line of a [`beside`] run, written by hand with the
/// `writes` name a journal holds.
fn beside_run_started(writes: &str) -> Value {
    let mut line = hand_run_started(UNIT, 1, &["beside"]);
    line["steps"] = json!([{"id": "beside", "writes": writes}]);
    line
}

// Flow versions.

#[test]
fn a_later_flow_version_resumes_while_the_recorded_steps_still_exist() {
    let mut bench = Bench::new("version-kept");
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["backup", "a"]),
        hand_line(2, json!({"type": "step_started", "step": "backup", "intends": []})),
        hand_line(
            3,
            json!({"type": "step_finished", "step": "backup", "result": "done", "changed": [], "verified": true}),
        ),
    ]);
    let version_2 = flow(2, vec![backup(), on_device("a"), on_device("b")]);

    bench
        .resume(&version_2, Resume::Continue)
        .expect("the run goes on");

    assert_eq!(
        bench.device.log,
        ["apply a", "finish a", "apply b", "finish b"]
    );
    assert_eq!(bench.journal_entry("run_resumed")["flow_version"], 2);
}

#[test]
fn a_flow_version_without_a_recorded_step_does_not_resume() {
    let mut bench = Bench::new("version-dropped");
    // Version 1 had a step `old` that version 2 dropped.
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["backup", "old"]),
        hand_line(
            2,
            json!({"type": "step_started", "step": "backup", "intends": []}),
        ),
    ]);
    let version_2 = flow(2, vec![backup(), on_device("a")]);

    let error = bench.open_run(&version_2).expect_err("not resumable");

    assert_eq!(error.kind(), "interrupted");
    let message = error.to_string();
    assert!(message.contains("version 1"));
    assert!(message.contains("no step old"));
    assert_eq!(bench.journal().len(), 2);
}

#[test]
fn another_flow_does_not_resume_an_unfinished_run() {
    let mut bench = Bench::new("other-flow");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.interrupt_in(&flow, "a");
    let other = Flow::new("other_flow", 1, vec![on_device("a")]).expect("a valid flow");

    let error = bench.open_run(&other).expect_err("not resumable");

    assert_eq!(error.kind(), "interrupted");
    assert!(error.to_string().contains("flow fake_flow did not finish"));
}

// Prompts.

/// A step that asks every kind of question but the secret, which the
/// redaction test asks.
struct Asking;

impl Step<Device> for Asking {
    fn id(&self) -> &'static str {
        "ask"
    }

    fn writes(&self) -> Writes {
        Writes::Nothing
    }

    fn intends(&self) -> Vec<Message> {
        Vec::new()
    }

    fn preconditions(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        Ok(())
    }

    fn observe(&self, _cx: &mut Context<'_, Device>) -> Result<Observed, Error> {
        Ok(Observed::NotDone)
    }

    fn run(&self, cx: &mut Context<'_, Device>) -> Result<Vec<Message>, Error> {
        let update = cx.confirm("update_firmware", Message::new("ask.update"))?;
        let network = cx.choose(
            "network",
            Message::new("ask.network"),
            vec![PromptOption {
                id: "home".to_owned(),
                label: Message::new("wifi.network").with("ssid", "Home"),
            }],
        )?;
        let name = cx.text("name", Message::new("ask.name"))?;
        cx.action("plug", Message::new("ask.plug"))?;
        cx.device().log.push(format!("{update} {network} {name}"));
        Ok(Vec::new())
    }

    fn verify(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        Ok(())
    }

    fn way_back(&self) -> WayBack {
        WayBack::NotNeeded
    }
}

fn asking_flow() -> Flow<Device> {
    Flow::new("ask_flow", 1, vec![Box::new(Asking)]).expect("a valid flow")
}

#[test]
fn prompts_go_out_as_events_and_their_answers_do_not() {
    let mut bench = Bench::new("prompts");

    bench.start(&asking_flow()).expect("the run succeeds");

    assert_eq!(bench.device.log, ["true home Living room"]);
    let prompts = bench.events_of("prompt");
    assert_eq!(
        prompts
            .iter()
            .map(|prompt| prompt["kind"].clone())
            .collect::<Vec<_>>(),
        [
            json!("confirm"),
            json!("choice"),
            json!("text"),
            json!("action")
        ]
    );
    let mut choice = prompts[1].clone();
    choice["run"] = json!("R");
    assert_eq!(
        choice.to_string(),
        r#"{"run":"R","seq":5,"type":"prompt","id":"network","step":"ask","kind":"choice","key":"ask.network","params":{},"options":[{"id":"home","key":"wifi.network","params":{"ssid":"Home"}}]}"#
    );
    for answered in bench.events_of("prompt_answered") {
        let fields: Vec<&String> = answered.as_object().expect("an object").keys().collect();
        assert_eq!(fields, ["run", "seq", "type", "id"]);
    }
}

#[test]
fn an_answer_outside_the_options_is_an_invalid_argument() {
    let mut bench = Bench::new("prompt-choice");
    bench.answers.choice = "office";

    let error = bench
        .start(&asking_flow())
        .expect_err("the answer is refused");

    assert_eq!(error.kind(), "invalid_arguments");
    assert_eq!(error.exit_code(), 2);
    assert_eq!(error.report().step.as_deref(), Some("ask"));
}

#[test]
fn a_cancelled_action_ends_the_run_as_cancelled() {
    let mut bench = Bench::new("prompt-cancel");
    bench.answers.action = ActionAnswer::Cancel;

    let error = bench.start(&asking_flow()).expect_err("the run stops");

    assert_eq!(error.kind(), "cancelled");
    assert_eq!(error.exit_code(), 17);
    assert_eq!(error.report().step.as_deref(), Some("ask"));
    assert_eq!(bench.last_event()["result"], "cancelled");
    assert_eq!(bench.last_event()["exit_code"], 17);
    let journal = bench.journal();
    assert_eq!(journal.last().expect("an entry")["result"], "cancelled");
    assert!(bench
        .open_run(&asking_flow())
        .expect("journal readable")
        .is_none());
}

// Redaction.

const WIFI_SENTINEL: &str = "sentinel-wifi-6c1f";
const KEY_SENTINEL: &str = "sentinel-key-93ab";
const TOKEN_SENTINEL: &str = "sentinel-token-5d27";

/// A step that does everything wrong with its secrets: it repeats them in a
/// status, a write, what it intends and its error.
struct Leaky;

impl Step<Device> for Leaky {
    fn id(&self) -> &'static str {
        "leaky"
    }

    fn writes(&self) -> Writes {
        Writes::Device
    }

    fn intends(&self) -> Vec<Message> {
        vec![Message::new("leak.intends").with("key", KEY_SENTINEL)]
    }

    fn preconditions(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        Ok(())
    }

    fn observe(&self, _cx: &mut Context<'_, Device>) -> Result<Observed, Error> {
        Ok(Observed::NotDone)
    }

    fn run(&self, cx: &mut Context<'_, Device>) -> Result<Vec<Message>, Error> {
        let password = cx.secret("wifi_password", Message::new("wifi.password"))?;
        let token = Secret::new(TOKEN_SENTINEL.to_owned());
        cx.keep_secret(&token);
        let echo = format!(
            "the device said {} {KEY_SENTINEL} {}",
            password.expose(),
            token.expose()
        );
        cx.status(Message::new("leak.echo").with("said", echo))?;
        cx.write(
            Message::new("leak.write").with("password", password.expose().as_str()),
            |device| {
                device.log.push("wrote".to_owned());
                Ok(())
            },
        )?;
        Err(Error::Io(io::Error::other(format!(
            "the device refused {} with {}",
            password.expose(),
            token.expose()
        ))))
    }

    fn verify(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        Ok(())
    }

    fn way_back(&self) -> WayBack {
        WayBack::Automatic
    }
}

#[test]
fn no_sentinel_secret_reaches_the_journal_the_events_or_the_error() {
    for mode in [Mode::Normal, Mode::DryRun] {
        let mut bench = Bench::new(&format!("redaction-{mode:?}"));
        bench.mode = mode;
        let flow = Flow::new("leaky_flow", 1, vec![Box::new(Leaky)]).expect("a valid flow");

        let mut runner = bench.runner();
        runner.keep_secret(&Secret::new(KEY_SENTINEL));
        let error = runner.start(&flow).expect_err("the step fails");

        let journal = bench
            .journal_files()
            .iter()
            .map(|path| fs::read_to_string(path).expect("a journal"))
            .collect::<String>();
        let events = serde_json::to_string(&bench.events.0).expect("events serialize");
        let report = error.report().to_json().expect("report serializes");
        let outputs = [&journal, &events, &error.to_string(), &report];
        for sentinel in [WIFI_SENTINEL, KEY_SENTINEL, TOKEN_SENTINEL] {
            for output in outputs {
                assert!(!output.contains(sentinel), "{sentinel} in {output}");
            }
        }
        assert!(journal.contains("[redacted]"));
        assert!(events.contains("the device said [redacted] [redacted] [redacted]"));
        assert!(report.contains("the device refused [redacted] with [redacted]"));
    }
}

/// A Wi-Fi password with the characters that JSON escapes inside a text.
const QUOTED_SENTINEL: &str = "sentinel-\"quote\\slash\ttab-71e0";

/// Where [`Mismatch`] repeats the password.
#[derive(Clone, Copy, Debug)]
enum Leak {
    Precondition,
    Observe,
    Check,
    /// The step is the backup of a flash step, whose gate runs its check.
    Backup,
}

/// A step that fails with a message repeating the password, at its
/// precondition, its `observe` or its check.
struct Mismatch(Leak);

/// The device's answer as a parameter: JSON text, so the password is escaped
/// once in it, and once more when the message is rendered as text.
fn leaky_message(key: &'static str) -> Message {
    let reply = json!({"ssid": "home", "psk": QUOTED_SENTINEL}).to_string();
    Message::new(key)
        .with("stored", QUOTED_SENTINEL)
        .with("reply", reply)
}

impl Step<Device> for Mismatch {
    fn id(&self) -> &'static str {
        "mismatch"
    }

    fn writes(&self) -> Writes {
        Writes::Device
    }

    fn intends(&self) -> Vec<Message> {
        Vec::new()
    }

    fn preconditions(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        match self.0 {
            Leak::Precondition => Err(Error::PreconditionFailed {
                unmet: leaky_message("wifi.other_network"),
            }),
            Leak::Observe | Leak::Check | Leak::Backup => Ok(()),
        }
    }

    fn observe(&self, _cx: &mut Context<'_, Device>) -> Result<Observed, Error> {
        Ok(match self.0 {
            Leak::Observe => Observed::Unknown(leaky_message("wifi.unreadable")),
            Leak::Precondition | Leak::Check | Leak::Backup => Observed::NotDone,
        })
    }

    fn run(&self, _cx: &mut Context<'_, Device>) -> Result<Vec<Message>, Error> {
        Ok(Vec::new())
    }

    fn verify(&self, _cx: &mut Context<'_, Device>) -> Result<(), Error> {
        Err(Error::VerificationFailed {
            mismatch: leaky_message("wifi.stored_differs"),
        })
    }

    fn way_back(&self) -> WayBack {
        WayBack::Automatic
    }
}

#[test]
fn a_secret_that_json_escapes_is_redacted_from_a_step_s_error() {
    for leak in [Leak::Precondition, Leak::Observe, Leak::Check] {
        let mut bench = Bench::new(&format!("redaction-quoted-{leak:?}"));
        let flow =
            Flow::new("mismatch_flow", 1, vec![Box::new(Mismatch(leak))]).expect("a valid flow");

        let mut runner = bench.runner();
        runner.keep_secret(&Secret::new(QUOTED_SENTINEL));
        let error = runner.start(&flow).expect_err("the step fails");
        drop(runner);

        let journal = fs::read_to_string(&bench.journal_files()[0]).expect("a journal");
        let events = serde_json::to_string(&bench.events.0).expect("events serialize");
        let report = error.report().to_json().expect("report serializes");
        for output in [&journal, &events, &error.to_string(), &report] {
            assert!(
                !output.contains("quote"),
                "{leak:?}: the secret in {output}"
            );
        }
        assert!(error.to_string().contains(r#"stored="[redacted]""#));
        assert!(error.to_string().contains(r#"\"psk\":\"[redacted]\""#));
    }
}

#[test]
fn a_secret_in_the_check_of_a_backup_that_is_gone_is_redacted() {
    let mut bench = Bench::new("redaction-backup");
    let flow = flow(
        1,
        vec![
            Box::new(Mismatch(Leak::Backup)),
            step(
                "kernel",
                Writes::Flash,
                WayBack::Automatic,
                Some(Backup::Step("mismatch")),
            ),
        ],
    );
    bench.write_journal(&[
        hand_run_started(UNIT, 1, &["mismatch", "kernel"]),
        hand_line(
            2,
            json!({"type": "step_finished", "step": "mismatch", "result": "done", "changed": [], "verified": false}),
        ),
        hand_line(3, json!({"type": "step_verified", "step": "mismatch"})),
    ]);

    let mut runner = bench.runner();
    runner.keep_secret(&Secret::new(QUOTED_SENTINEL));
    let open = runner
        .open_run(&flow)
        .expect("journal readable")
        .expect("an open run");
    let error = runner
        .resume(&flow, open, Resume::Continue)
        .expect_err("the gate refuses");
    drop(runner);

    assert!(error.report().message.contains("steps.backup_gone"));
    let journal = fs::read_to_string(&bench.journal_files()[0]).expect("a journal");
    let events = serde_json::to_string(&bench.events.0).expect("events serialize");
    let report = error.report().to_json().expect("report serializes");
    for output in [&journal, &events, &error.to_string(), &report] {
        assert!(!output.contains("quote"), "the secret in {output}");
    }
}

// Shapes.

/// An event as the sink gets it, with the run id of the contract's example.
fn event_json(seq: u64, event: &Event<'_>) -> String {
    let run = RunId::new();
    let mut value = Redactor::default()
        .to_value(&Stamped {
            run: &run,
            seq,
            time: None,
            body: event,
        })
        .expect("event serializes");
    value["run"] = json!("20261214T120000Z-3f2a");
    value.to_string()
}

#[test]
fn events_have_the_shapes_of_the_contract() {
    let unit = UnitId::new(UNIT).expect("a unit id");
    let message = Message::new("backup.copying_partition").with("name", "mtd4");
    let report = Error::Interrupted {
        reason: "cancelled".to_owned(),
    }
    .report();
    let shapes = [
        (
            Event::RunStarted {
                flow: "hub_install",
                device: DeviceRef { unit_id: &unit },
                mode: Mode::Normal,
                steps: vec![StepInfo {
                    id: "stock_backup",
                    writes: Writes::Computer,
                }],
            },
            r#""type":"run_started","flow":"hub_install","device":{"unit_id":"unit-1"},"mode":"normal","steps":[{"id":"stock_backup","writes":"computer"}]"#,
        ),
        (
            Event::StepStarted {
                step: "stock_backup",
            },
            r#""type":"step_started","step":"stock_backup""#,
        ),
        (
            Event::Progress {
                step: "stock_backup",
                done: 3_145_728,
                total: Some(8_388_608),
                unit: Unit::Bytes,
            },
            r#""type":"progress","step":"stock_backup","done":3145728,"total":8388608,"unit":"bytes""#,
        ),
        (
            Event::Progress {
                step: "stock_backup",
                done: 3,
                total: None,
                unit: Unit::Files,
            },
            r#""type":"progress","step":"stock_backup","done":3,"unit":"files""#,
        ),
        (
            Event::Status {
                step: "stock_backup",
                message: &message,
            },
            r#""type":"status","step":"stock_backup","key":"backup.copying_partition","params":{"name":"mtd4"}"#,
        ),
        (
            Event::Would {
                step: "stock_backup",
                message: &message,
            },
            r#""type":"would","step":"stock_backup","key":"backup.copying_partition","params":{"name":"mtd4"}"#,
        ),
        (
            Event::StepFinished {
                step: "stock_backup",
                result: StepResult::Skipped,
                changed: &[],
            },
            r#""type":"step_finished","step":"stock_backup","result":"skipped","changed":[]"#,
        ),
        (
            Event::StepFailed {
                step: "stock_backup",
                error: &report,
            },
            r#""type":"step_failed","step":"stock_backup","error":{"kind":"interrupted","message":"cancelled","exit_code":11}"#,
        ),
        (
            Event::RollbackStarted {
                steps: &["kernel", "wifi"],
            },
            r#""type":"rollback_started","steps":["kernel","wifi"]"#,
        ),
        (
            Event::RollbackStep {
                step: "kernel",
                result: RollbackStepResult::NotNeeded,
            },
            r#""type":"rollback_step","step":"kernel","result":"not_needed""#,
        ),
        (
            Event::RollbackFinished {
                result: RollbackResult::Stopped,
            },
            r#""type":"rollback_finished","result":"stopped""#,
        ),
        (
            Event::RunFinished {
                result: RunResult::RolledBack,
                exit_code: 0,
            },
            r#""type":"run_finished","result":"rolled_back","exit_code":0"#,
        ),
    ];

    for (event, fields) in shapes {
        assert_eq!(
            event_json(7, &event),
            format!(r#"{{"run":"20261214T120000Z-3f2a","seq":7,{fields}}}"#)
        );
    }
}

#[test]
fn journal_lines_have_the_shapes_of_the_contract() {
    let mut bench = Bench::new("journal-shapes");
    let flow = flow(1, vec![backup(), on_device("a")]);
    bench.start(&flow).expect("the run succeeds");

    let mut lines = bench.journal();
    for line in &mut lines {
        let fields = line.as_object_mut().expect("an object");
        let names: Vec<&String> = fields.keys().take(4).collect();
        assert_eq!(names, ["run", "seq", "time", "type"]);
        let time = fields["time"].as_str().expect("a time");
        assert_eq!(time.len(), "2026-12-14T12:00:00.000Z".len());
        assert!(time.ends_with('Z') && &time[10..11] == "T");
        fields.shift_remove("run");
        fields.shift_remove("time");
    }
    assert_eq!(
        lines[0]["tool"],
        serde_json::to_value(VersionInfo::current()).expect("version serializes")
    );
    lines[0]
        .as_object_mut()
        .expect("an object")
        .shift_remove("tool");

    let expected = [
        r#"{"seq":1,"type":"run_started","flow":"fake_flow","flow_version":1,"device":{"unit_id":"unit-1"},"mode":"normal","steps":[{"id":"backup","writes":"computer"},{"id":"a","writes":"device"}]}"#,
        r#"{"seq":2,"type":"step_started","step":"backup","intends":[{"key":"fake.apply","params":{"step":"backup"}}]}"#,
        r#"{"seq":3,"type":"step_finished","step":"backup","result":"done","changed":[{"key":"fake.applied","params":{"step":"backup"}}],"verified":false}"#,
        r#"{"seq":4,"type":"step_verified","step":"backup"}"#,
        r#"{"seq":5,"type":"step_started","step":"a","intends":[{"key":"fake.apply","params":{"step":"a"}}]}"#,
        r#"{"seq":6,"type":"step_finished","step":"a","result":"done","changed":[{"key":"fake.applied","params":{"step":"a"}}],"verified":false}"#,
        r#"{"seq":7,"type":"step_verified","step":"a"}"#,
        r#"{"seq":8,"type":"run_finished","result":"success","exit_code":0}"#,
    ];
    let lines: Vec<String> = lines.iter().map(Value::to_string).collect();
    assert_eq!(lines, expected);
}
