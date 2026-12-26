//! Stable errors and process exit codes.
//!
//! Every [`Error`] variant maps to a process exit code through
//! [`Error::exit_code`]. The mapping is part of the command-line contract;
//! changing a code is a breaking change.
//!
//! | Code | Meaning | Variant |
//! |---:|---|---|
//! | 0 | Success | none, see [`EXIT_SUCCESS`] |
//! | 2 | Invalid arguments | [`Error::InvalidArguments`], [`Error::InvalidKey`] |
//! | 3 | Not implemented yet | [`Error::NotImplemented`] |
//! | 4 | I/O failure | [`Error::Io`], [`Error::Device`], and the SSH errors: [`Error::SshConnection`], [`Error::HostKeyUnsupported`], [`Error::Transfer`], [`Error::Timeout`] |
//! | 5 | Output serialization failure | [`Error::Json`] |
//! | 6 | No Hub found | [`Error::NoHub`] |
//! | 7 | No permission on the USB device | [`Error::UsbPermission`] |
//! | 8 | Device busy | [`Error::DeviceBusy`] |
//! | 9 | Precondition failed | [`Error::PreconditionFailed`], [`Error::NotReady`] |
//! | 10 | Verification failed | [`Error::VerificationFailed`], [`Error::CheckFailed`] |
//! | 11 | Interrupted, can resume | [`Error::Interrupted`] |
//! | 14 | The device refused | [`Error::SshAuthentication`] |
//! | 16 | SSH host key changed or unknown | [`Error::HostKeyChanged`], [`Error::HostKeyUnknown`] |
//! | 17 | Cancelled by the user at a prompt | [`Error::Cancelled`] |
//! | 101 | Internal error (panic) | none, a bug in `hng` |
//!
//! Code 1 is deliberately unused: every failure has a precise variant, so a
//! script can tell a missing feature (3) from a bad invocation (2).
//!
//! Codes 6 and 7 come from the USB transport and the Hub lookup. Codes 8 to 11
//! and 17 come from the step engine (`docs/APP_TOOLS_CONTRACTS.md`, section 4),
//! 8 also from the USB transport, and 9 and 10 also from the device modules,
//! whose errors are sentences rather than message keys ([`Error::NotReady`]
//! and [`Error::CheckFailed`]); the SSH calls also return 11 when the
//! user cancels them. Codes 12 to 15 are agreed for the device steps
//! (section 7.4) and added with them; 14 already covers a login the device
//! refuses (7.7.13).
//!
//! Code 16 is the host key check of `docs/APP_TOOLS_CONTRACTS.md` (section 4
//! and 7.4): the user has to look at the device before anything goes on. The
//! other SSH errors share code 4 with [`Error::Io`] until they move to the
//! codes 7.4 gives them; a script tells them apart by `kind`.
//!
//! An error raised inside a step reaches the caller as [`Error::StepFailed`],
//! which keeps the kind and the code of the step's error and adds the step's
//! id to the JSON report.
//!
//! Code 101 is Rust's panic exit code: a bug in the tool, never a device or an
//! argument result, and not part of the JSON error contract.

use std::fmt;

use serde::Serialize;
use thiserror::Error;

use crate::steps::Message;

/// The exit code of a successful command.
pub const EXIT_SUCCESS: u8 = 0;

/// The exit code when a check or verification fails.
pub const EXIT_VERIFICATION_FAILED: u8 = 10;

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

    /// No Hub is on USB (or at the address given).
    #[error("{message}")]
    NoHub {
        /// What was looked for, and what to check.
        message: String,
    },

    /// A Hub is there, but this user may not open its USB device.
    #[error("{message}")]
    UsbPermission {
        /// What to do about it, such as the udev rule on Linux.
        message: String,
    },

    /// The device cannot do what was asked as it is, such as a Hub that offers
    /// no Wi-Fi setup over USB.
    #[error("{message}")]
    NotReady {
        /// What is missing.
        message: String,
    },

    /// The device did what was asked, but the check after it failed, such as
    /// a Hub that did not join the network.
    #[error("{message}")]
    CheckFailed {
        /// What the check found.
        message: String,
    },

    /// The device failed, refused a request, or did not answer.
    #[error("device error: {message}")]
    Device {
        /// What happened.
        message: String,
    },

    /// A result could not be rendered as JSON.
    #[error("JSON serialization error: {0}")]
    Json(#[from] serde_json::Error),

    /// The device is busy: another run, of this tool or of the app, or another
    /// program holds it.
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

    /// A step ran but its check found that it did not work; or a release did
    /// not pass its check (`release`: signature, channel rules, files), and
    /// nothing of it is used.
    #[error("verification failed: {mismatch}")]
    VerificationFailed {
        /// What the check found, as a message key.
        mismatch: Message,
    },

    /// An SSH key file cannot be used: not an OpenSSH private key, not
    /// Ed25519, or protected by a passphrase.
    #[error("the SSH key {path} cannot be used: {reason}")]
    InvalidKey {
        /// The key file as the user gave it.
        path: String,
        /// Why it cannot be used.
        reason: String,
    },

    /// The SSH connection to a device could not be opened, or broke.
    #[error("SSH connection to {address} failed: {reason}")]
    SshConnection {
        /// The device's address and port.
        address: String,
        /// What failed, as the SSH library or the network reported it.
        reason: String,
    },

    /// The device refused this tool's key.
    #[error("the device at {address} refused the SSH key {fingerprint} for user {user}")]
    SshAuthentication {
        /// The device's address and port.
        address: String,
        /// The user the tool logged in as.
        user: String,
        /// The SHA-256 fingerprint of the refused public key.
        fingerprint: String,
    },

    /// The device showed a host key other than the one recorded for it.
    ///
    /// Never accepted silently: a device that was rooted again, reset or
    /// replaced has a new key, but so has another machine answering at its
    /// address. The user decides: the fingerprint confirmation step shows
    /// both fingerprints and, once the user confirms, replaces the recorded
    /// key (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5).
    #[error(
        "the SSH host key of device {unit_id} is not the recorded one \
         (recorded {recorded}, offered {offered}); if the device was rooted \
         again, reset or replaced, confirm its new key with the fingerprint \
         confirmation step (\"Confirm fingerprint\"), which replaces the \
         recorded one; otherwise another machine may be answering at its address"
    )]
    HostKeyChanged {
        /// The device's unit id, the name the key is recorded under.
        unit_id: String,
        /// The SHA-256 fingerprint of the recorded key.
        recorded: String,
        /// The SHA-256 fingerprint of the key the device showed.
        offered: String,
    },

    /// The device has no recorded host key, and the step does not record new
    /// ones: only a device's first access, its factory reset and the
    /// fingerprint confirmation step do (`docs/APP_TOOLS_CONTRACTS.md`, 6.4
    /// item 5), since any other step should meet a device it knows.
    #[error(
        "device {unit_id} has no recorded SSH host key (offered {offered}); \
         check that the address is this device's, then record its key with \
         the fingerprint confirmation step (\"Confirm fingerprint\"), or run \
         its first access if it was never set up"
    )]
    HostKeyUnknown {
        /// The device's unit id, the name the key would be recorded under.
        unit_id: String,
        /// The SHA-256 fingerprint of the key the device showed.
        offered: String,
    },

    /// The device shows no host key this tool can check: the devices'
    /// servers set up by this project's tools have an Ed25519 key, and the
    /// tool takes no other kind (`docs/FIRST_INSTALL_HUB.md`, host keys).
    #[error(
        "the device at {address} shows no Ed25519 host key (it offers {offered}); \
         let its SSH server create one (Harmony-NG's SSH server on a Hub and the \
         remote's setup do), then connect again"
    )]
    HostKeyUnsupported {
        /// The device's address and port.
        address: String,
        /// The host key algorithms the device offers.
        offered: String,
    },

    /// A file transfer to or from a device failed: a command on the device
    /// failed, or the device's checksum differs from this computer's.
    #[error("transfer of {path} failed: {reason}")]
    Transfer {
        /// The file's path on the device, or on this computer for a
        /// command's output.
        path: String,
        /// What failed.
        reason: String,
    },

    /// An operation did not finish within its time limit.
    #[error("{operation} did not finish within {limit:?}")]
    Timeout {
        /// What was running, without its secret parts.
        operation: String,
        /// The time limit.
        limit: std::time::Duration,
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
    /// Builds an [`Error::Io`] that says what was being done, since a
    /// `std::io::Error` names neither the file nor the action.
    pub fn io(context: impl fmt::Display, error: std::io::Error) -> Self {
        Self::Io(std::io::Error::new(
            error.kind(),
            format!("{context}: {error}"),
        ))
    }

    /// Returns the stable process exit code for this error.
    pub fn exit_code(&self) -> u8 {
        match self {
            Self::InvalidArguments { .. } | Self::InvalidKey { .. } => 2,
            Self::NotImplemented { .. } => 3,
            Self::Io(_)
            | Self::Device { .. }
            | Self::SshConnection { .. }
            | Self::HostKeyUnsupported { .. }
            | Self::Transfer { .. }
            | Self::Timeout { .. } => 4,
            Self::Json(_) => 5,
            Self::NoHub { .. } => 6,
            Self::UsbPermission { .. } => 7,
            Self::DeviceBusy { .. } => 8,
            Self::PreconditionFailed { .. } | Self::NotReady { .. } => 9,
            Self::VerificationFailed { .. } | Self::CheckFailed { .. } => EXIT_VERIFICATION_FAILED,
            Self::Interrupted { .. } => 11,
            Self::SshAuthentication { .. } => 14,
            Self::HostKeyChanged { .. } | Self::HostKeyUnknown { .. } => 16,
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
            Self::NoHub { .. } => "no_hub",
            Self::UsbPermission { .. } => "usb_permission",
            Self::Device { .. } => "device",
            Self::NotReady { .. } => "precondition_failed",
            Self::CheckFailed { .. } => "verification_failed",
            Self::InvalidKey { .. } => "invalid_key",
            Self::SshConnection { .. } => "ssh_connection",
            Self::SshAuthentication { .. } => "ssh_authentication",
            Self::HostKeyChanged { .. } => "host_key_changed",
            Self::HostKeyUnknown { .. } => "host_key_unknown",
            Self::HostKeyUnsupported { .. } => "host_key_unsupported",
            Self::Transfer { .. } => "transfer_failed",
            Self::Timeout { .. } => "timeout",
            Self::Interrupted { .. } => "interrupted",
            Self::DeviceBusy { .. } => "device_busy",
            Self::PreconditionFailed { .. } => "precondition_failed",
            Self::VerificationFailed { .. } => "verification_failed",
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
    /// field. The later variants have no prefix: their `Display` is a sentence
    /// on its own.
    fn message(&self) -> String {
        match self {
            Self::InvalidArguments { message } => message.clone(),
            Self::NotImplemented { feature } => feature.clone(),
            Self::Io(error) => error.to_string(),
            Self::Json(error) => error.to_string(),
            Self::NoHub { message }
            | Self::UsbPermission { message }
            | Self::Device { message }
            | Self::NotReady { message }
            | Self::CheckFailed { message } => message.clone(),
            Self::InvalidKey { .. }
            | Self::SshConnection { .. }
            | Self::SshAuthentication { .. }
            | Self::HostKeyChanged { .. }
            | Self::HostKeyUnknown { .. }
            | Self::HostKeyUnsupported { .. }
            | Self::Transfer { .. }
            | Self::Timeout { .. } => self.to_string(),
            Self::Interrupted { reason } => reason.clone(),
            Self::DeviceBusy { reason } => reason.clone(),
            Self::PreconditionFailed { unmet } => unmet.to_string(),
            Self::VerificationFailed { mismatch } => mismatch.to_string(),
            Self::Cancelled { reason } => reason.clone(),
            Self::StepFailed { report, .. } => report.message.clone(),
        }
    }
}

impl From<crate::net::NetError> for Error {
    fn from(error: crate::net::NetError) -> Self {
        use crate::net::NetError;
        let message = error.to_string();
        match error {
            NetError::BadAddress(_) | NetError::BadRequest(_) => Self::InvalidArguments { message },
            NetError::Resolve { .. } | NetError::Unreachable { .. } => Self::NoHub {
                message: format!(
                    "no Harmony Hub found: {message}. Check the Hub's address in your \
                     router, and that this computer is on the Hub's network"
                ),
            },
            NetError::NotAHub { .. } => Self::NoHub { message },
            NetError::Io { .. } | NetError::BadResponse { .. } => Self::Device { message },
        }
    }
}

impl From<crate::hub::ssh_key::KeyError> for Error {
    fn from(error: crate::hub::ssh_key::KeyError) -> Self {
        use crate::hub::ssh_key::KeyError;
        match error {
            KeyError::Stock | KeyError::Refused(_) => Self::NotReady {
                message: error.to_string(),
            },
            KeyError::NotInstalled => Self::CheckFailed {
                message: error.to_string(),
            },
            KeyError::Usb(usb) => usb.into(),
        }
    }
}

impl From<crate::hub::wifi::WifiError> for Error {
    fn from(error: crate::hub::wifi::WifiError) -> Self {
        use crate::hub::wifi::WifiError;
        match error {
            WifiError::NotOffered(_) => Self::NotReady {
                message: error.to_string(),
            },
            WifiError::Rejected(_) => Self::InvalidArguments {
                message: error.to_string(),
            },
            WifiError::NotJoined { .. } => Self::CheckFailed {
                message: error.to_string(),
            },
            WifiError::Usb(usb) => usb.into(),
        }
    }
}

impl From<crate::usb::UsbError> for Error {
    fn from(error: crate::usb::UsbError) -> Self {
        use crate::usb::UsbError;
        let message = error.to_string();
        match error {
            UsbError::NotFound => Self::NoHub { message },
            UsbError::PermissionDenied { .. } => Self::UsbPermission { message },
            UsbError::Busy { .. } => Self::DeviceBusy { reason: message },
            UsbError::BadRequest(_) => Self::InvalidArguments { message },
            UsbError::Gone
            | UsbError::Os { .. }
            | UsbError::Refused { .. }
            | UsbError::NoAnswer { .. }
            | UsbError::Unexpected { .. }
            | UsbError::Incomplete { .. } => Self::Device { message },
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
    fn ssh_errors_have_stable_kinds_and_codes() {
        let text = String::new;
        let cases = [
            (
                Error::InvalidKey {
                    path: text(),
                    reason: text(),
                },
                "invalid_key",
                2,
            ),
            (
                Error::SshConnection {
                    address: text(),
                    reason: text(),
                },
                "ssh_connection",
                4,
            ),
            (
                Error::SshAuthentication {
                    address: text(),
                    user: text(),
                    fingerprint: text(),
                },
                "ssh_authentication",
                14,
            ),
            (
                Error::HostKeyChanged {
                    unit_id: text(),
                    recorded: text(),
                    offered: text(),
                },
                "host_key_changed",
                16,
            ),
            (
                Error::HostKeyUnknown {
                    unit_id: text(),
                    offered: text(),
                },
                "host_key_unknown",
                16,
            ),
            (
                Error::HostKeyUnsupported {
                    address: text(),
                    offered: text(),
                },
                "host_key_unsupported",
                4,
            ),
            (
                Error::Transfer {
                    path: text(),
                    reason: text(),
                },
                "transfer_failed",
                4,
            ),
            (
                Error::Timeout {
                    operation: text(),
                    limit: std::time::Duration::from_secs(1),
                },
                "timeout",
                4,
            ),
            (Error::Interrupted { reason: text() }, "interrupted", 11),
        ];

        for (error, kind, code) in cases {
            assert_eq!(error.kind(), kind);
            assert_eq!(error.exit_code(), code, "{kind}");
        }
    }

    #[test]
    fn an_io_error_says_what_was_being_done() {
        let error = Error::io(
            "cannot read /tmp/key",
            std::io::Error::new(std::io::ErrorKind::NotFound, "no such file"),
        );

        assert_eq!(error.kind(), "io");
        assert_eq!(error.message(), "cannot read /tmp/key: no such file");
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

    #[test]
    fn wifi_errors_map_to_expected_kinds_and_codes() {
        use crate::hub::wifi::WifiError;
        use crate::usb::UsbError;

        let refusal = || UsbError::Refused {
            what: "write /sys/wifi/connect".to_owned(),
            command: 0x03,
            code: 0x0B,
        };
        let cases = [
            (
                Error::from(WifiError::NotOffered(refusal())),
                "precondition_failed",
                9,
            ),
            (
                Error::from(WifiError::Rejected(refusal())),
                "invalid_arguments",
                2,
            ),
            (
                Error::from(WifiError::NotJoined {
                    ssid: "Home".to_owned(),
                    refusal: refusal(),
                }),
                "verification_failed",
                10,
            ),
        ];
        for (error, kind, code) in cases {
            assert_eq!(error.kind(), kind);
            assert_eq!(error.exit_code(), code, "{kind}");
        }
    }
}
