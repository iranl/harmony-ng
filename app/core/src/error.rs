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
//! | 8 | Device busy (reserved for M1) | none yet |
//! | 9 | Precondition failed (reserved for M2 and M3) | none yet |
//! | 10 | Verification failed (reserved for M2 and M3) | none yet |
//! | 11 | Interrupted, can resume (reserved for M3) | none yet |
//! | 101 | Internal error (panic) | none, a bug in `hng` |
//!
//! Code 1 is deliberately unused: every failure has a precise variant, so a
//! script can tell a missing feature (3) from a bad invocation (2).
//!
//! Codes 6 to 11 are reserved for the device flows of the later milestones so
//! the contract stays stable, but no variant exists until a call site returns
//! it: the enum carries no branches that M0 cannot produce.
//!
//! Code 101 is Rust's panic exit code: a bug in the tool, never a device or an
//! argument result, and not part of the JSON error contract.

use serde::Serialize;
use thiserror::Error;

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
}

impl Error {
    /// Returns the stable process exit code for this error.
    pub fn exit_code(&self) -> u8 {
        match self {
            Self::InvalidArguments { .. } => 2,
            Self::NotImplemented { .. } => 3,
            Self::Io(_) => 4,
            Self::Json(_) => 5,
        }
    }

    /// Returns the stable `snake_case` name used in JSON error output.
    pub fn kind(&self) -> &'static str {
        match self {
            Self::InvalidArguments { .. } => "invalid_arguments",
            Self::NotImplemented { .. } => "not_implemented",
            Self::Io(_) => "io",
            Self::Json(_) => "json",
        }
    }

    /// Builds the machine-readable report printed with `--json`.
    pub fn report(&self) -> ErrorReport {
        ErrorReport {
            kind: self.kind(),
            message: self.message(),
            exit_code: self.exit_code(),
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
        }
    }
}

/// A machine-readable description of an [`Error`].
///
/// `kind` and `exit_code` are stable; `message` is for people and its wording
/// may change.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct ErrorReport {
    /// Stable `snake_case` error kind.
    pub kind: &'static str,
    /// Human-readable detail, without the kind prefix and not a stable field.
    pub message: String,
    /// Process exit code returned by the command.
    pub exit_code: u8,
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
