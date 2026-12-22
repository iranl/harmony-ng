//! The events of `install_hub.py --json` and `install_remote.py --json`, contract version 1
//! (docs/INSTALL_HUB_EVENTS.md, with its additions: debug lines with a source, Linux 6.18 before
//! the deploy, the Hubs on the network of `--discover`, and the remote's events).
//!
//! With `--json` the installer writes one JSON object per line on stdout; every object has
//! `"v": 1` and a `"type"`. The app answers a prompt with one JSON line on stdin. These types are
//! the whole contract on the app's side: what comes in is parsed and checked here, what goes out
//! is built here, so another implementation (hng-core) only has to produce the same events.

use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};

/// The only contract version this app reads.
pub const CONTRACT_VERSION: u64 = 1;

/// The install steps, in the order the installers run them: the Hub's without `network`, the
/// remote's without `wifi`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum StepId {
    Detect,
    /// The remote's USB network: its Windows driver, or a restart for a remote set up before #745.
    Network,
    Wifi,
    Root,
    Backup,
    /// The Linux 6.18 system Harmony-NG runs on: required on a stock Hub, skipped when present.
    Kernel6,
    Deploy,
    Verify,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum StepStatus {
    Start,
    Progress,
    Done,
    Skipped,
    Failed,
}

/// The params of a message key: text, numbers, or messages themselves (`{"key", "params"}`).
/// Passed to the window as they come: a param it cannot use makes it show the English, never
/// stops the install.
pub type Params = Map<String, Value>;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct StepEvent {
    pub id: StepId,
    pub status: StepStatus,
    /// In English; the window shows the text of `key` when it has one.
    pub message: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub params: Option<Params>,
    /// 0 to 100, only with `progress`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub percent: Option<u8>,
    /// Only with `progress`: the bytes a transfer (a backup, an upload, a flash write) has moved.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub done_bytes: Option<u64>,
    /// With `done_bytes`, when the tool knows how many bytes the transfer moves in all.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub total_bytes: Option<u64>,
    /// Only with `progress`: the seconds a wait (the first boot) has run, never with `done_bytes`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub elapsed_s: Option<u64>,
    /// With `elapsed_s`: the seconds the tool waits at most.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub limit_s: Option<u64>,
    /// Only with `progress`: the step's tool runs a part a stop must not cut (a kernel write), until
    /// the step's next event. Nothing ends the run meanwhile.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub uncut: bool,
    /// Only with `progress`: the step's tool takes a backup the user can skip (see
    /// [`crate::runner::Run::skip_backup`]), until the step's next event.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub skippable: bool,
    /// Only with `progress`: the USB link's speed, once a tool has measured it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub speed: Option<LinkSpeed>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PromptKind {
    Text,
    Secret,
    Choice,
    Confirm,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Choice {
    pub value: String,
    pub label: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    /// The params of `key`: a Hub found on the network names its name and address.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub params: Option<Params>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct PromptEvent {
    pub id: String,
    pub kind: PromptKind,
    pub label: String,
    /// None for a tool's question the installer does not know: the window shows its own words.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub params: Option<Params>,
    /// The options of a `choice` prompt, empty for the other kinds.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub choices: Vec<Choice>,
    /// The answer to offer first, of the same type as an answer: a boolean for `confirm`, one of
    /// the values for `choice`, text for `text`; never for `secret`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub default: Option<AnswerValue>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LogLevel {
    /// What the installer sends (commands, requests) and what the Hub answers.
    Debug,
    Info,
    Warn,
    Error,
}

/// Where a log line comes from: a tool's own output, a USB, SSH or HTTP request, the mDNS and SSDP
/// questions to the network (`lan`), a Hub or remote reply.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LogSource {
    Tool,
    Usb,
    Ssh,
    Hub,
    Http,
    Lan,
    Remote,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct LogEvent {
    pub level: LogLevel,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub source: Option<LogSource>,
    pub message: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ResultStatus {
    Ok,
    Failed,
    Cancelled,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct HubAddress {
    pub address: String,
    /// Only with `ok`: failed and cancelled results name the Hub by its address alone.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub web_ui: Option<String>,
}

/// The way back to the original system once the run is over.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Rollback {
    /// No backup of this device is on the computer: no way back to the original system.
    None,
}

/// A USB link's measured speed, in KB/s each way; `slow` below 250 KB/s either way.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct LinkSpeed {
    pub up_kbps: u64,
    pub down_kbps: u64,
    pub slow: bool,
}

/// The remote `install_remote.py` installed: every remote answers at the same address.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct RemoteAddress {
    pub address: String,
    /// The release's version, which its remote_ui is.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<String>,
    /// Whether the remote keeps a pairing with a Hub.
    pub paired: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct ResultError {
    pub step: StepId,
    pub code: String,
    pub message: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hint: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub params: Option<Params>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hint_key: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hint_params: Option<Params>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct ResultEvent {
    pub status: ResultStatus,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hub: Option<HubAddress>,
    /// Only with `ok`, from install_remote.py.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub remote: Option<RemoteAddress>,
    /// Where the verified stock backup was written.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub backup: Option<String>,
    /// `none`: a backup that is the way back was skipped, and none is on the computer.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub rollback: Option<Rollback>,
    /// The remote's USB link, as the first tool that backed up measured it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub speed: Option<LinkSpeed>,
    /// The end of `diagnose.py`, whose findings are its [`CheckEvent`]s.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub diagnosed: bool,
    /// Boxed: with its texts and keys, it would make every event as large as a result.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub error: Option<Box<ResultError>>,
}

/// What a Hub found on the network runs.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum HubKind {
    /// Harmony-NG, found over mDNS: it is updated over the network.
    Ng,
    /// The stock firmware, found over SSDP: it is installed at its address.
    Stock,
}

/// A Hub that answered on the network (`install_hub.py --discover`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct HubEvent {
    pub kind: HubKind,
    /// Its IPv4 address, which the run that installs it is given.
    pub address: String,
    /// The name it gives, as it gives it (shown as text, never as markup).
    pub name: String,
    /// Its firmware version, when it gives one.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<String>,
}

/// Whether a Harmony Hub is on USB (`install_remote.py --usb-state`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct UsbEvent {
    pub hub: bool,
}

/// What a finding of `diagnose.py` is about.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CheckGroup {
    Computer,
    Hub,
    Remote,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CheckStatus {
    Ok,
    /// Neither good nor bad: a version, or a device that is not there.
    Info,
    Warn,
    Fail,
}

/// A finding of `diagnose.py`, which installs nothing.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CheckEvent {
    pub group: CheckGroup,
    /// Unique within its group.
    pub id: String,
    pub status: CheckStatus,
    /// In English; the window shows the text of `key` when it has one.
    pub message: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub key: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub params: Option<Params>,
}

/// One line of the installer's stdout.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum Event {
    Step(StepEvent),
    Prompt(PromptEvent),
    Log(LogEvent),
    Result(ResultEvent),
    Hub(HubEvent),
    Usb(UsbEvent),
    Check(CheckEvent),
}

/// Why a line of stdout was refused.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum LineError {
    #[error("contract version {0} is not supported (this app reads version {CONTRACT_VERSION})")]
    UnsupportedVersion(String),
    #[error("invalid line: {0}")]
    Invalid(String),
}

/// Parses one line of stdout into an event, checking the version and the rules serde cannot.
pub fn parse_line(line: &str) -> Result<Event, LineError> {
    let value: Value =
        serde_json::from_str(line).map_err(|error| LineError::Invalid(error.to_string()))?;
    let object = value
        .as_object()
        .ok_or_else(|| LineError::Invalid("not a JSON object".into()))?;
    match object.get("v") {
        None => return Err(LineError::Invalid("no \"v\" field".into())),
        Some(version) if version.as_u64() != Some(CONTRACT_VERSION) => {
            return Err(LineError::UnsupportedVersion(version.to_string()));
        }
        Some(_) => {}
    }
    let event: Event =
        serde_json::from_value(value).map_err(|error| LineError::Invalid(error.to_string()))?;
    check(&event).map_err(|reason| LineError::Invalid(reason.into()))?;
    Ok(event)
}

/// The rules of a step's progress fields: each only with `progress`, a total only with what it
/// totals, never more done than the total, and a transfer or a wait, not both.
fn check_step(step: &StepEvent) -> Result<(), &'static str> {
    let progress = step.status == StepStatus::Progress;
    let measured = step.percent.is_some()
        || step.uncut
        || step.skippable
        || step.speed.is_some()
        || step.done_bytes.is_some()
        || step.elapsed_s.is_some()
        || step.total_bytes.is_some()
        || step.limit_s.is_some();
    if measured && !progress {
        return Err("\"percent\", \"uncut\", \"skippable\", \"speed\" and the counts are only sent with \"progress\"");
    }
    if step.percent.is_some_and(|percent| percent > 100) {
        return Err("\"percent\" is over 100");
    }
    match (step.done_bytes, step.total_bytes) {
        (None, Some(_)) => return Err("\"total_bytes\" comes without \"done_bytes\""),
        (Some(done), Some(total)) if done > total => {
            return Err("\"done_bytes\" is over \"total_bytes\"");
        }
        _ => {}
    }
    match (step.elapsed_s, step.limit_s) {
        (None, Some(_)) => return Err("\"limit_s\" comes without \"elapsed_s\""),
        (Some(_), Some(0)) => return Err("\"limit_s\" is 0"),
        _ => {}
    }
    if step.done_bytes.is_some() && step.elapsed_s.is_some() {
        return Err("a step sends \"done_bytes\" or \"elapsed_s\", not both");
    }
    Ok(())
}

fn check(event: &Event) -> Result<(), &'static str> {
    match event {
        Event::Step(step) => check_step(step),
        Event::Prompt(prompt) if prompt.kind == PromptKind::Choice && prompt.choices.is_empty() => {
            Err("a \"choice\" prompt has no choices")
        }
        Event::Prompt(prompt)
            if prompt
                .default
                .as_ref()
                .is_some_and(|value| !prompt.fits(value)) =>
        {
            Err("the \"default\" does not fit the prompt's kind")
        }
        // A secret is never offered back.
        Event::Prompt(prompt) if prompt.kind == PromptKind::Secret && prompt.default.is_some() => {
            Err("a \"secret\" prompt has a \"default\"")
        }
        Event::Result(result)
            if result.status == ResultStatus::Failed && result.error.is_none() =>
        {
            Err("a failed result has no \"error\"")
        }
        // The done screen opens the Hub's web UI, or names the remote; diagnostics have none.
        Event::Result(result)
            if result.status == ResultStatus::Ok
                && !result.diagnosed
                && result
                    .hub
                    .as_ref()
                    .and_then(|hub| hub.web_ui.as_ref())
                    .is_none()
                && result.remote.is_none() =>
        {
            Err("an \"ok\" result has no \"hub.web_ui\" and no \"remote\"")
        }
        _ => Ok(()),
    }
}

/// The value of an answer: text for `text`, `secret` and `choice`, a boolean for `confirm`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(untagged)]
pub enum AnswerValue {
    Bool(bool),
    Text(String),
}

/// What the app writes on stdin for a prompt: an answer or a cancel.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(untagged)]
pub enum Reply {
    Answer { id: String, value: AnswerValue },
    Cancel { id: String, cancel: bool },
}

impl Reply {
    pub fn id(&self) -> &str {
        match self {
            Reply::Answer { id, .. } | Reply::Cancel { id, .. } => id,
        }
    }
}

/// Why a reply was not sent.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum ReplyError {
    #[error("no prompt \"{0}\" is waiting for an answer")]
    NoSuchPrompt(String),
    #[error("the answer does not fit the prompt \"{0}\"")]
    Mismatch(String),
    #[error("the installer is not running")]
    NotRunning,
}

impl PromptEvent {
    /// Checks that `reply` answers this prompt: a boolean for `confirm`, text for the others, one
    /// of the choices for `choice`; a cancel always fits.
    pub fn accepts(&self, reply: &Reply) -> bool {
        match reply {
            Reply::Cancel { id, cancel } => *id == self.id && *cancel,
            Reply::Answer { id, value } => *id == self.id && self.fits(value),
        }
    }

    /// Whether `value` can answer this prompt (an answer, or the default it offers).
    fn fits(&self, value: &AnswerValue) -> bool {
        match (self.kind, value) {
            (PromptKind::Confirm, AnswerValue::Bool(_)) => true,
            (PromptKind::Choice, AnswerValue::Text(text)) => {
                self.choices.iter().any(|choice| choice.value == *text)
            }
            (PromptKind::Text | PromptKind::Secret, AnswerValue::Text(_)) => true,
            _ => false,
        }
    }

    /// The reply as it may be kept in the log: the value of a secret is never written.
    pub fn loggable(&self, reply: &Reply) -> Reply {
        match reply {
            Reply::Answer { id, .. } if self.kind == PromptKind::Secret => Reply::Answer {
                id: id.clone(),
                value: AnswerValue::Text("(hidden)".into()),
            },
            other => other.clone(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn prompt(kind: PromptKind) -> PromptEvent {
        PromptEvent {
            id: "p".into(),
            kind,
            label: "Label".into(),
            key: None,
            params: None,
            choices: vec![Choice {
                value: "usb".into(),
                label: "USB".into(),
                key: None,
                params: None,
            }],
            default: None,
        }
    }

    fn answer(value: AnswerValue) -> Reply {
        Reply::Answer {
            id: "p".into(),
            value,
        }
    }

    #[test]
    fn parses_every_type() {
        let step = parse_line(
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","percent":40}"#,
        )
        .unwrap();
        assert_eq!(
            step,
            Event::Step(StepEvent {
                id: StepId::Backup,
                status: StepStatus::Progress,
                message: "m".into(),
                key: None,
                params: None,
                percent: Some(40),
                done_bytes: None,
                total_bytes: None,
                elapsed_s: None,
                limit_s: None,
                uncut: false,
                skippable: false,
                speed: None,
            })
        );
        let transfer = parse_line(
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","percent":42,"done_bytes":18200000,"total_bytes":43000000}"#,
        )
        .unwrap();
        assert!(matches!(
            transfer,
            Event::Step(StepEvent {
                percent: Some(42),
                done_bytes: Some(18_200_000),
                total_bytes: Some(43_000_000),
                ..
            })
        ));
        let wait = parse_line(
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","elapsed_s":120,"limit_s":600}"#,
        )
        .unwrap();
        assert!(matches!(
            wait,
            Event::Step(StepEvent {
                elapsed_s: Some(120),
                limit_s: Some(600),
                ..
            })
        ));
        let uncut = parse_line(
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","uncut":true}"#,
        )
        .unwrap();
        assert!(matches!(uncut, Event::Step(StepEvent { uncut: true, .. })));
        let backup = parse_line(
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","skippable":true,"speed":{"up_kbps":20,"down_kbps":21,"slow":true}}"#,
        )
        .unwrap();
        let Event::Step(backup) = backup else {
            panic!("not a step")
        };
        assert!(backup.skippable && backup.speed.is_some_and(|speed| speed.slow));
        for field in [
            r#""skippable":true"#,
            r#""speed":{"up_kbps":1,"down_kbps":1,"slow":true}"#,
        ] {
            let line = format!(
                r#"{{"v":1,"type":"step","id":"backup","status":"done","message":"m",{field}}}"#
            );
            assert!(parse_line(&line).is_err(), "only with progress: {field}");
        }
        let check = parse_line(
            r#"{"v":1,"type":"check","group":"hub","id":"ssh","status":"warn","message":"m","key":"check.ssh_silent","params":{"ip":"192.0.2.10"}}"#,
        )
        .unwrap();
        assert!(matches!(
            check,
            Event::Check(CheckEvent {
                group: CheckGroup::Hub,
                status: CheckStatus::Warn,
                ..
            })
        ));
        let diagnosed = r#"{"v":1,"type":"result","status":"ok","diagnosed":true}"#;
        assert!(
            parse_line(diagnosed).is_ok(),
            "no hub and no remote to name"
        );
        let prompt = parse_line(
            r#"{"v":1,"type":"prompt","id":"link","kind":"choice","label":"How?","choices":[{"value":"usb","label":"USB"}],"default":"usb"}"#,
        )
        .unwrap();
        let Event::Prompt(prompt) = prompt else {
            panic!("not a prompt")
        };
        assert_eq!(prompt.choices.len(), 1);
        assert_eq!(prompt.default, Some(AnswerValue::Text("usb".into())));
        assert_eq!(
            parse_line(r#"{"v":1,"type":"log","level":"warn","message":"w"}"#).unwrap(),
            Event::Log(LogEvent {
                level: LogLevel::Warn,
                source: None,
                message: "w".into()
            })
        );
        assert_eq!(
            parse_line(r#"{"v":1,"type":"log","level":"debug","source":"ssh","message":"$ ls"}"#)
                .unwrap(),
            Event::Log(LogEvent {
                level: LogLevel::Debug,
                source: Some(LogSource::Ssh),
                message: "$ ls".into()
            })
        );
        let result = parse_line(
            r#"{"v":1,"type":"result","status":"ok","hub":{"address":"h","web_ui":"http://h/app/"},"backup":"/b"}"#,
        )
        .unwrap();
        let Event::Result(result) = result else {
            panic!("not a result")
        };
        assert_eq!(result.hub.unwrap().web_ui.as_deref(), Some("http://h/app/"));
        assert_eq!(result.backup.as_deref(), Some("/b"));
        assert_eq!(
            parse_line(r#"{"v":1,"type":"hub","kind":"ng","address":"192.0.2.10","name":"Den","version":"4.1.0"}"#)
                .unwrap(),
            Event::Hub(HubEvent {
                kind: HubKind::Ng,
                address: "192.0.2.10".into(),
                name: "Den".into(),
                version: Some("4.1.0".into()),
            })
        );
        assert_eq!(
            parse_line(r#"{"v":1,"type":"log","level":"debug","source":"lan","message":"mDNS"}"#)
                .unwrap(),
            Event::Log(LogEvent {
                level: LogLevel::Debug,
                source: Some(LogSource::Lan),
                message: "mDNS".into()
            })
        );
    }

    /// The keys and params the window translates by reach it as they came, nested params included;
    /// lines without them (an older installer) still parse.
    #[test]
    fn passes_message_keys_and_params_on() {
        for line in [
            r#"{"v":1,"type":"step","id":"root","status":"done","message":"Root SSH works at h","key":"root.done","params":{"ip":"h"}}"#,
            r#"{"v":1,"type":"prompt","id":"method","kind":"choice","label":"How?","key":"prompt.method","choices":[{"value":"usb","label":"USB","key":"prompt.method_usb"}]}"#,
            r#"{"v":1,"type":"prompt","id":"method","kind":"choice","label":"How?","key":"prompt.method","choices":[{"value":"hub:h","label":"Update D at h","key":"prompt.method_update","params":{"name":"D","address":"h"}}],"default":"hub:h"}"#,
            r#"{"v":1,"type":"hub","kind":"stock","address":"h","name":"Harmony Hub"}"#,
            r#"{"v":1,"type":"result","status":"cancelled","error":{"step":"deploy","code":"cancelled","message":"m","hint":"h","key":"error.cancelled_stop","params":{"stop":{"key":"stop.timeout","params":{"tool":"deploy_hub.py","seconds":60}}},"hint_key":"hint.resume"}}"#,
        ] {
            let event = parse_line(line).unwrap();
            let sent: Value = serde_json::to_value(&event).unwrap();
            let mut read: Value = serde_json::from_str(line).unwrap();
            read.as_object_mut().unwrap().remove("v");
            assert_eq!(sent, read, "{line}");
        }
    }

    #[test]
    fn refuses_other_versions() {
        let line = r#"{"v":2,"type":"log","level":"info","message":"m"}"#;
        assert_eq!(
            parse_line(line),
            Err(LineError::UnsupportedVersion("2".into()))
        );
        let text = r#"{"v":"1","type":"log","level":"info","message":"m"}"#;
        assert!(matches!(
            parse_line(text),
            Err(LineError::UnsupportedVersion(_))
        ));
        let missing = r#"{"type":"log","level":"info","message":"m"}"#;
        assert!(matches!(parse_line(missing), Err(LineError::Invalid(_))));
    }

    #[test]
    fn refuses_invalid_lines() {
        for line in [
            "Rooting the Hub...",
            "[1]",
            r#"{"v":1,"type":"party"}"#,
            r#"{"v":1,"type":"step","id":"flash","status":"start","message":"m"}"#,
            r#"{"v":1,"type":"step","id":"root","status":"maybe","message":"m"}"#,
            r#"{"v":1,"type":"step","id":"root","status":"start"}"#,
            r#"{"v":1,"type":"step","id":"root","status":"start","message":"m","percent":5}"#,
            r#"{"v":1,"type":"step","id":"root","status":"progress","message":"m","percent":101}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"start","message":"m","uncut":true}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"done","message":"m","uncut":true}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","uncut":1}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"start","message":"m","done_bytes":1}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"done","message":"m","done_bytes":9,"total_bytes":9}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","total_bytes":9}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","done_bytes":10,"total_bytes":9}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","done_bytes":-1}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","limit_s":600}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","elapsed_s":5,"limit_s":0}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"start","message":"m","elapsed_s":5}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","elapsed_s":5,"done_bytes":5}"#,
            r#"{"v":1,"type":"prompt","id":"p","kind":"choice","label":"l"}"#,
            r#"{"v":1,"type":"prompt","id":"p","kind":"confirm","label":"l","default":"true"}"#,
            r#"{"v":1,"type":"prompt","id":"p","kind":"text","label":"l","default":false}"#,
            r#"{"v":1,"type":"prompt","id":"p","kind":"secret","label":"l","default":"hunter2"}"#,
            r#"{"v":1,"type":"prompt","id":"p","kind":"choice","label":"l","choices":[{"value":"usb","label":"U"}],"default":"lan"}"#,
            r#"{"v":1,"type":"result","status":"failed"}"#,
            r#"{"v":1,"type":"result","status":"cancelled","rollback":"maybe"}"#,
            r#"{"v":1,"type":"result","status":"cancelled","speed":{"up_kbps":1,"slow":false}}"#,
            r#"{"v":1,"type":"result","status":"ok","hub":{"address":"h"}}"#,
            r#"{"v":1,"type":"result","status":"ok"}"#,
            r#"{"v":1,"type":"log","level":"trace","message":"m"}"#,
            r#"{"v":1,"type":"log","level":"debug","source":"serial","message":"m"}"#,
            r#"{"v":1,"type":"hub","kind":"pro","address":"h","name":"n"}"#,
            r#"{"v":1,"type":"hub","kind":"ng","name":"n"}"#,
            r#"{"v":1,"type":"hub","kind":"ng","address":"h"}"#,
        ] {
            assert!(
                matches!(parse_line(line), Err(LineError::Invalid(_))),
                "accepted {line}"
            );
        }
    }

    #[test]
    fn accepts_the_edges_of_the_rules() {
        let full = r#"{"v":1,"type":"step","id":"deploy","status":"progress","message":"m","percent":100}"#;
        assert!(parse_line(full).is_ok());
        let no_percent = r#"{"v":1,"type":"step","id":"deploy","status":"progress","message":"m"}"#;
        assert!(parse_line(no_percent).is_ok());
        // A transfer whose total the tool does not know, one that has ended, a wait past its limit.
        for line in [
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","done_bytes":0}"#,
            r#"{"v":1,"type":"step","id":"backup","status":"progress","message":"m","percent":100,"done_bytes":9,"total_bytes":9}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","elapsed_s":700,"limit_s":600}"#,
            r#"{"v":1,"type":"step","id":"kernel6","status":"progress","message":"m","elapsed_s":3}"#,
        ] {
            assert!(parse_line(line).is_ok(), "refused {line}");
        }
        let cancelled = r#"{"v":1,"type":"result","status":"cancelled"}"#;
        assert!(parse_line(cancelled).is_ok());
        // Once the address is known, failed and cancelled results name the Hub without a web UI.
        let failed = r#"{"v":1,"type":"result","status":"failed","hub":{"address":"h"},"error":{"step":"kernel6","code":"kernel6_failed","message":"m"}}"#;
        assert!(parse_line(failed).is_ok());
        let stopped = r#"{"v":1,"type":"result","status":"cancelled","hub":{"address":"h"}}"#;
        assert!(parse_line(stopped).is_ok());
        // A skipped backup with no way back, and the remote's link speed.
        let unsafe_ok = r#"{"v":1,"type":"result","status":"ok","remote":{"address":"r","paired":false},"rollback":"none","speed":{"up_kbps":180,"down_kbps":900,"slow":true}}"#;
        let Ok(Event::Result(result)) = parse_line(unsafe_ok) else {
            panic!("refused {unsafe_ok}")
        };
        assert_eq!(result.rollback, Some(Rollback::None));
        assert_eq!(
            result.speed,
            Some(LinkSpeed {
                up_kbps: 180,
                down_kbps: 900,
                slow: true
            })
        );
        // As install_hub.py sends them: a boolean default for a confirm, a value for a choice.
        let confirm = r#"{"v":1,"type":"prompt","id":"battery","kind":"confirm","label":"l","default":false}"#;
        assert!(parse_line(confirm).is_ok());
        let text = r#"{"v":1,"type":"prompt","id":"hub_ip","kind":"text","label":"l","default":"192.0.2.1"}"#;
        assert!(parse_line(text).is_ok());
    }

    /// Lines `tools/install_hub.py --json` wrote (#712 at 13744e00), recorded with no network
    /// and no Hub on USB: the USB path to the failed root step, the LAN path to the failed root
    /// step, and a SIGINT while the root tool runs (a stand-in that sleeps).
    const RECORDED: [&str; 3] = [
        include_str!("../../tests/recorded/usb-no-hub.jsonl"),
        include_str!("../../tests/recorded/lan-unreachable.jsonl"),
        include_str!("../../tests/recorded/lan-cancelled-in-root.jsonl"),
    ];

    #[test]
    fn reads_every_line_install_hub_py_wrote() {
        let events: Vec<Event> = RECORDED
            .iter()
            .flat_map(|recording| recording.lines())
            .map(|line| parse_line(line).unwrap_or_else(|error| panic!("{error}: {line}")))
            .collect();
        let wifi_setup = events.iter().find_map(|event| match event {
            Event::Prompt(prompt) if prompt.kind == PromptKind::Confirm => Some(prompt),
            _ => None,
        });
        assert_eq!(wifi_setup.unwrap().default, Some(AnswerValue::Bool(false)));
        let results: Vec<&ResultEvent> = events
            .iter()
            .filter_map(|event| match event {
                Event::Result(result) => Some(result),
                _ => None,
            })
            .collect();
        // Before the address is known, then after: the Hub by its address alone.
        let named = |result: &ResultEvent| result.hub.as_ref().map(|hub| hub.address.clone());
        let summary: Vec<_> = results
            .iter()
            .map(|result| {
                (
                    result.status,
                    result.error.as_ref().map(|e| e.code.as_str()),
                    named(result),
                )
            })
            .collect();
        let address = Some("192.0.2.1".to_owned());
        assert_eq!(
            summary,
            [
                (ResultStatus::Failed, Some("root_failed"), None),
                (ResultStatus::Failed, Some("root_failed"), address.clone()),
                (ResultStatus::Cancelled, Some("interrupted"), address),
            ]
        );
    }

    /// install_remote.py --json, its tools and SSH faked as in tests/test_install_remote.py.
    #[test]
    fn reads_every_line_install_remote_py_wrote() {
        let events: Vec<Event> = include_str!("../../tests/recorded/remote-stock-ok.jsonl")
            .lines()
            .map(|line| parse_line(line).unwrap_or_else(|error| panic!("{error}: {line}")))
            .collect();
        let steps: Vec<StepId> = events
            .iter()
            .filter_map(|event| match event {
                Event::Step(step) if step.status == StepStatus::Done => Some(step.id),
                _ => None,
            })
            .collect();
        assert_eq!(
            steps,
            [
                StepId::Detect,
                StepId::Root,
                StepId::Backup,
                StepId::Kernel6,
                StepId::Deploy,
                StepId::Verify
            ]
        );
        let Some(Event::Result(result)) = events.last() else {
            panic!("no result last")
        };
        assert_eq!(result.status, ResultStatus::Ok);
        let remote = result.remote.as_ref().unwrap();
        assert_eq!(remote.address, "192.168.2.1");
        assert!(remote.paired && remote.version.is_some());
        assert!(result.hub.is_none() && result.backup.is_some());
        assert_eq!(
            parse_line(r#"{"v":1,"type":"usb","hub":true}"#).unwrap(),
            Event::Usb(UsbEvent { hub: true })
        );
        let network = parse_line(
            r#"{"v":1,"type":"step","id":"network","status":"skipped","message":"m","key":"network.remote_up"}"#,
        )
        .unwrap();
        assert!(matches!(
            network,
            Event::Step(StepEvent {
                id: StepId::Network,
                ..
            })
        ));
        assert_eq!(
            parse_line(r#"{"v":1,"type":"log","level":"debug","source":"remote","message":"6.18.2-harmony"}"#)
                .unwrap(),
            Event::Log(LogEvent {
                level: LogLevel::Debug,
                source: Some(LogSource::Remote),
                message: "6.18.2-harmony".into()
            })
        );
    }

    #[test]
    fn checks_that_a_reply_fits_its_prompt() {
        let text = AnswerValue::Text("usb".into());
        assert!(prompt(PromptKind::Text).accepts(&answer(text.clone())));
        assert!(prompt(PromptKind::Secret).accepts(&answer(text.clone())));
        assert!(prompt(PromptKind::Choice).accepts(&answer(text.clone())));
        assert!(!prompt(PromptKind::Choice).accepts(&answer(AnswerValue::Text("lan".into()))));
        assert!(prompt(PromptKind::Confirm).accepts(&answer(AnswerValue::Bool(false))));
        assert!(!prompt(PromptKind::Confirm).accepts(&answer(text.clone())));
        assert!(!prompt(PromptKind::Text).accepts(&answer(AnswerValue::Bool(true))));
        let other = Reply::Answer {
            id: "q".into(),
            value: text,
        };
        assert!(!prompt(PromptKind::Text).accepts(&other));
        let cancel = Reply::Cancel {
            id: "p".into(),
            cancel: true,
        };
        assert!(prompt(PromptKind::Confirm).accepts(&cancel));
        let not_cancelled = Reply::Cancel {
            id: "p".into(),
            cancel: false,
        };
        assert!(!prompt(PromptKind::Confirm).accepts(&not_cancelled));
        let other_cancel = Reply::Cancel {
            id: "q".into(),
            cancel: true,
        };
        assert!(!prompt(PromptKind::Confirm).accepts(&other_cancel));
    }

    #[test]
    fn writes_replies_as_the_contract_says() {
        let secret = answer(AnswerValue::Text("hunter2".into()));
        assert_eq!(
            serde_json::to_string(&secret).unwrap(),
            r#"{"id":"p","value":"hunter2"}"#
        );
        assert_eq!(
            serde_json::to_string(&answer(AnswerValue::Bool(true))).unwrap(),
            r#"{"id":"p","value":true}"#
        );
        let cancel = Reply::Cancel {
            id: "p".into(),
            cancel: true,
        };
        assert_eq!(
            serde_json::to_string(&cancel).unwrap(),
            r#"{"id":"p","cancel":true}"#
        );
    }

    #[test]
    fn never_logs_a_secret() {
        let reply = answer(AnswerValue::Text("hunter2".into()));
        let logged = prompt(PromptKind::Secret).loggable(&reply);
        assert!(!serde_json::to_string(&logged).unwrap().contains("hunter2"));
        assert_eq!(prompt(PromptKind::Text).loggable(&reply), reply);
    }
}
