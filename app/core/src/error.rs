//! Stable errors and process exit codes.
//!
//! Every [`Error`] variant maps to a process exit code through
//! [`Error::exit_code`]. The mapping is part of the command-line contract;
//! changing a code is a breaking change.
//!
//! | Code | Meaning | Variant |
//! |---:|---|---|
//! | 0 | Success | none, see [`EXIT_SUCCESS`] |
//! | 2 | Invalid arguments | [`Error::InvalidArguments`] |
//! | 3 | Not implemented yet | [`Error::NotImplemented`] |
//! | 4 | I/O failure | [`Error::Io`] |
//! | 5 | Output serialization failure | [`Error::Json`] |
//! | 6 | No Hub found (reserved for M1) | none yet |
//! | 7 | No permission on the USB device (reserved for M1) | none yet |
//! | 8 | Device busy | [`Error::DeviceBusy`] |
//! | 9 | Precondition failed | [`Error::PreconditionFailed`] |
//! | 10 | Verification failed | [`Error::VerificationFailed`] |
//! | 11 | Interrupted, can resume | [`Error::Interrupted`] |
//! | 17 | Cancelled by the user at a prompt | [`Error::Cancelled`] |
//! | 101 | Internal error (panic) | none, a bug in `hng` |
//!
//! Code 1 is deliberately unused: every failure has a precise variant, so a
//! script can tell a missing feature (3) from a bad invocation (2).
//!
//! Codes 6 and 7 are reserved for the USB transport of the later milestones
//! so the contract stays stable, but no variant exists until a call site
//! returns it: reserving a code does not add dead code. Codes 8 to 11 and 17
//! come from the step engine (`docs/APP_TOOLS_CONTRACTS.md`, section 4), 8
//! also from the USB transport later; codes 12 to 16 are proposed for the
//! device steps (section 7.4) and added with them.
//!
//! An error raised inside a step reaches the caller as [`Error::StepFailed`],
//! which keeps the kind and the code of the step's error and adds the step's
//! id to the JSON report.
//!
//! Code 101 is Rust's panic exit code: a bug in the tool, never a device or an
//! argument result, and not part of the JSON error contract.

use serde::Serialize;
use thiserror::Error;

use crate::steps::Message;

/// The exit code of a successful command.
pub const EXIT_SUCCESS: u8 = 0;

/// An error returned by `hng-core` or by the `hng` command-line tool.
#[derive(Debug, Error)]
pub enum Error {
    /// A command exists but its implementation has not landed yet.
    #[error("not implemented yet: {feature}")]
    NotImplemented {
        /// The feature that is not implemented, such as `hub status`.
        feature: String,
    },

    /// The arguments cannot be used together or are otherwise invalid.
    #[error("invalid arguments: {message}")]
    InvalidArguments {
        /// What is wrong with the arguments.
        message: String,
    },

    /// A file, socket or process operation failed.
    ///
    /// Built at the call site rather than through `#[from]`, so a device
    /// failure can return its own code instead of falling into this one.
    #[error("I/O error: {0}")]
    Io(std::io::Error),

    /// A result could not be rendered as JSON.
    #[error("JSON serialization error: {0}")]
    Json(#[from] serde_json::Error),

    /// The device is busy: another run, of this tool or of the app, holds it.
    #[error("device busy: {reason}")]
    DeviceBusy {
        /// What holds the device.
        reason: String,
    },

    /// A step's precondition is not met: the step changed nothing.
    #[error("precondition failed: {unmet}")]
    PreconditionFailed {
        /// The precondition that is not met, as a message key.
        unmet: Message,
    },

    /// A step ran but its check found that it did not work.
    #[error("verification failed: {mismatch}")]
    VerificationFailed {
        /// What the check found, as a message key.
        mismatch: Message,
    },

    /// The run stopped before its end and its journal allows a resume: a
    /// cancellation at a safe point, a run that did not finish and waits for
    /// a choice, or a device state the engine cannot tell.
    #[error("interrupted: {reason}")]
    Interrupted {
        /// Why the run stopped and, when it applies, what to do next.
        reason: String,
    },

    /// The user declined a prompt, such as cancelling an `action` prompt: the
    /// run ends `cancelled`. A cancel at a safe point stays [`Error::Interrupted`].
    #[error("cancelled: {reason}")]
    Cancelled {
        /// Which prompt the user declined.
        reason: String,
    },

    /// An error raised inside a step, as the engine recorded it.
    ///
    /// The engine keeps the redacted report it wrote to the journal and the
    /// redacted text, not the step's error itself, so the error a caller
    /// prints cannot carry a secret of the run either
    /// (`docs/APP_TOOLS_CONTRACTS.md`, section 5.2).
    #[error("{text}")]
    StepFailed {
        /// The step's error report, with `step` set.
        report: ErrorReport,
        /// The plain-text form of the step's error, with the step's id.
        text: String,
    },
}

impl Error {
    /// Returns the stable process exit code for this error.
    pub fn exit_code(&self) -> u8 {
        match self {
            Self::InvalidArguments { .. } => 2,
            Self::NotImplemented { .. } => 3,
            Self::Io(_) => 4,
            Self::Json(_) => 5,
            Self::DeviceBusy { .. } => 8,
            Self::PreconditionFailed { .. } => 9,
            Self::VerificationFailed { .. } => 10,
            Self::Interrupted { .. } => 11,
            Self::Cancelled { .. } => 17,
            Self::StepFailed { report, .. } => report.exit_code,
        }
    }

    /// Returns the stable `snake_case` name used in JSON error output.
    pub fn kind(&self) -> &'static str {
        match self {
            Self::InvalidArguments { .. } => "invalid_arguments",
            Self::NotImplemented { .. } => "not_implemented",
            Self::Io(_) => "io",
            Self::Json(_) => "json",
            Self::DeviceBusy { .. } => "device_busy",
            Self::PreconditionFailed { .. } => "precondition_failed",
            Self::VerificationFailed { .. } => "verification_failed",
            Self::Interrupted { .. } => "interrupted",
            Self::Cancelled { .. } => "cancelled",
            Self::StepFailed { report, .. } => report.kind,
        }
    }

    /// Builds the machine-readable report printed with `--json`.
    pub fn report(&self) -> ErrorReport {
        match self {
            Self::StepFailed { report, .. } => report.clone(),
            _ => ErrorReport {
                kind: self.kind(),
                message: self.message(),
                exit_code: self.exit_code(),
                step: None,
            },
        }
    }

    /// The human-readable detail without the kind prefix. Plain text keeps the
    /// prefix through `Display`; the JSON object carries the kind in its own
    /// field.
    fn message(&self) -> String {
        match self {
            Self::InvalidArguments { message } => message.clone(),
            Self::NotImplemented { feature } => feature.clone(),
            Self::Io(error) => error.to_string(),
            Self::Json(error) => error.to_string(),
            Self::DeviceBusy { reason } => reason.clone(),
            Self::PreconditionFailed { unmet } => unmet.to_string(),
            Self::VerificationFailed { mismatch } => mismatch.to_string(),
            Self::Interrupted { reason } => reason.clone(),
            Self::Cancelled { reason } => reason.clone(),
            Self::StepFailed { report, .. } => report.message.clone(),
        }
    }
}

/// A machine-readable description of an [`Error`].
///
/// `kind` and `exit_code` are stable; `message` is for people and its wording
/// may change. `step` is there only for an error raised inside a step.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct ErrorReport {
    /// Stable `snake_case` error kind.
    pub kind: &'static str,
    /// Human-readable detail, without the kind prefix and not a stable field.
    pub message: String,
    /// Process exit code returned by the command.
    pub exit_code: u8,
    /// The id of the step that failed, absent outside a step.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub step: Option<String>,
}

impl ErrorReport {
    /// Renders the report as a compact JSON object.
    pub fn to_json(&self) -> Result<String, serde_json::Error> {
        serde_json::to_string(self)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample_json_error() -> serde_json::Error {
        serde_json::from_str::<serde_json::Value>("{").expect_err("invalid JSON")
    }

    fn busy() -> Error {
        Error::DeviceBusy {
            reason: "another run holds device unit-1".to_owned(),
        }
    }

    fn unmet() -> Error {
        Error::PreconditionFailed {
            unmet: Message::new("hub.wifi_down"),
        }
    }

    fn mismatch() -> Error {
        Error::VerificationFailed {
            mismatch: Message::new("backup.checksum_differs").with("name", "mtd4"),
        }
    }

    fn interrupted() -> Error {
        Error::Interrupted {
            reason: "cancelled".to_owned(),
        }
    }

    fn cancelled() -> Error {
        Error::Cancelled {
            reason: "the user cancelled prompt plug".to_owned(),
        }
    }

    /// Wraps an error the way the engine does for a step, without redaction.
    fn in_step(error: Error) -> Error {
        let mut report = error.report();
        report.step = Some("stock_backup".to_owned());
        Error::StepFailed {
            text: format!("step stock_backup: {error}"),
            report,
        }
    }

    #[test]
    fn exit_codes_are_stable() {
        let invalid = Error::InvalidArguments {
            message: String::new(),
        };
        let missing = Error::NotImplemented {
            feature: String::new(),
        };
        let io = Error::Io(std::io::Error::other("boom"));
        let json = Error::Json(sample_json_error());

        assert_eq!(EXIT_SUCCESS, 0);
        assert_eq!(invalid.exit_code(), 2);
        assert_eq!(missing.exit_code(), 3);
        assert_eq!(io.exit_code(), 4);
        assert_eq!(json.exit_code(), 5);
        assert_eq!(busy().exit_code(), 8);
        assert_eq!(unmet().exit_code(), 9);
        assert_eq!(mismatch().exit_code(), 10);
        assert_eq!(interrupted().exit_code(), 11);
        assert_eq!(cancelled().exit_code(), 17);
        assert_eq!(in_step(mismatch()).exit_code(), 10);
    }

    #[test]
    fn kinds_are_stable() {
        let invalid = Error::InvalidArguments {
            message: String::new(),
        };
        let missing = Error::NotImplemented {
            feature: String::new(),
        };
        let io = Error::Io(std::io::Error::other("boom"));
        let json = Error::Json(sample_json_error());

        assert_eq!(invalid.kind(), "invalid_arguments");
        assert_eq!(missing.kind(), "not_implemented");
        assert_eq!(io.kind(), "io");
        assert_eq!(json.kind(), "json");
        assert_eq!(busy().kind(), "device_busy");
        assert_eq!(unmet().kind(), "precondition_failed");
        assert_eq!(mismatch().kind(), "verification_failed");
        assert_eq!(interrupted().kind(), "interrupted");
        assert_eq!(cancelled().kind(), "cancelled");
        assert_eq!(in_step(interrupted()).kind(), "interrupted");
    }

    #[test]
    fn a_step_error_adds_the_step_to_the_json_report() {
        let error = in_step(mismatch());

        assert_eq!(
            error.report().to_json().expect("report serializes"),
            r#"{"kind":"verification_failed","message":"backup.checksum_differs (name=\"mtd4\")","exit_code":10,"step":"stock_backup"}"#
        );
        assert_eq!(
            error.to_string(),
            r#"step stock_backup: verification failed: backup.checksum_differs (name="mtd4")"#
        );
    }

    #[test]
    fn json_report_has_a_stable_shape() {
        let error = Error::NotImplemented {
            feature: "hub status".to_owned(),
        };
        let report = error.report();

        assert_eq!(
            report.to_json().expect("report serializes"),
            r#"{"kind":"not_implemented","message":"hub status","exit_code":3}"#
        );
    }

    #[test]
    fn the_json_message_drops_the_kind_prefix_the_plain_text_keeps() {
        let error = Error::NotImplemented {
            feature: "hub status".to_owned(),
        };

        assert_eq!(error.to_string(), "not implemented yet: hub status");
        assert_eq!(error.message(), "hub status");
    }
}
