//! The events a run sends to the app and the CLI
//! (`docs/APP_TOOLS_CONTRACTS.md`, section 3).
//!
//! The `type` names, the field names and the value names below are the
//! contract: fields may be added to an event, existing ones keep their name
//! and meaning.

use serde::{Deserialize, Serialize};
use serde_json::Value;

use super::context::{Mode, UnitId};
use super::journal::RunId;
use super::message::Message;
use super::prompt::{PromptKind, PromptOption};
use super::step::Writes;
use crate::error::{Error, ErrorReport};

/// Where the events of a run go: Tauri events in the app, text lines or JSON
/// Lines on stdout in the CLI.
pub trait EventSink {
    /// Receives one event: a JSON object with `run`, `seq` and `type`, the
    /// last one of a run being `run_finished`.
    ///
    /// The event comes as JSON because the engine redacts that form
    /// (section 5.2): every string but the engine's own fields is checked,
    /// at any depth, fields added later included. The CLI prints it as it is
    /// with `--json`, or renders its `key` and `params` as text.
    fn emit(&mut self, event: &Value) -> Result<(), Error>;
}

/// An event, before the run id, the sequence number and the redaction.
#[derive(Debug, Serialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub(crate) enum Event<'a> {
    /// The run begins, or begins again after a resume. The wizard lays out
    /// its screens from it.
    RunStarted {
        flow: &'a str,
        device: DeviceRef<'a>,
        mode: Mode,
        steps: Vec<StepInfo>,
    },
    StepStarted {
        step: &'a str,
    },
    Progress {
        step: &'a str,
        done: u64,
        #[serde(skip_serializing_if = "Option::is_none")]
        total: Option<u64>,
        unit: Unit,
    },
    /// What the step is doing now.
    Status {
        step: &'a str,
        #[serde(flatten)]
        message: &'a Message,
    },
    /// Waits for an answer. The answer itself is never in an event.
    Prompt {
        id: &'a str,
        step: &'a str,
        kind: PromptKind,
        #[serde(flatten)]
        message: &'a Message,
        options: &'a [PromptOption],
    },
    PromptAnswered {
        id: &'a str,
    },
    /// Dry run: a write that was skipped.
    Would {
        step: &'a str,
        #[serde(flatten)]
        message: &'a Message,
    },
    StepFinished {
        step: &'a str,
        result: StepResult,
        changed: &'a [Message],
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
    /// Always the last event of a run.
    RunFinished {
        result: RunResult,
        exit_code: u8,
    },
}

/// The envelope of an event or a journal entry: the run, the sequence number
/// and, in the journal, the time.
#[derive(Serialize)]
pub(crate) struct Stamped<'a, T> {
    pub(crate) run: &'a RunId,
    pub(crate) seq: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) time: Option<String>,
    #[serde(flatten)]
    pub(crate) body: &'a T,
}

/// The device of a run, as `run_started` names it. An object rather than the
/// bare unit id, so the device's model or versions can be added later.
#[derive(Debug, Serialize)]
pub(crate) struct DeviceRef<'a> {
    pub(crate) unit_id: &'a UnitId,
}

/// A step of `run_started`.
#[derive(Debug, Serialize)]
pub(crate) struct StepInfo {
    pub(crate) id: &'static str,
    pub(crate) writes: Writes,
}

/// The unit of a `progress` event.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Unit {
    Bytes,
    Files,
    Percent,
    Seconds,
}

/// How a step finished.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum StepResult {
    /// It ran and its check passed.
    Done,
    /// `observe` found it already done, and its check passed.
    Skipped,
    /// Dry run: its writes were reported, not made.
    DryRun,
}

/// How the rollback of one step ended.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum RollbackStepResult {
    /// Its automatic way back ran and `observe` then found it not done.
    Undone,
    /// `observe` found nothing to undo.
    NotNeeded,
}

/// How a rollback ended.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum RollbackResult {
    /// Every step that changed the device is undone.
    Done,
    /// A step could not be undone; the run's error says which and why.
    Stopped,
}

/// How a run ended.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum RunResult {
    Success,
    Failed,
    /// Stopped before its end; the journal allows a resume.
    Interrupted,
    /// The user declined a prompt.
    Cancelled,
    /// A rollback undid the steps of a run that did not finish.
    RolledBack,
}
