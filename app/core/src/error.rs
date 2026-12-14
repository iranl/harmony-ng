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
//! | 4 | I/O failure | [`Error::Io`], [`Error::Device`], [`Error::SshConnection`], [`Error::SshAuthentication`], [`Error::HostKeyUnsupported`], [`Error::Transfer`], [`Error::Timeout`] |
//! | 5 | Output serialization failure | [`Error::Json`] |
//! | 6 | No Hub found | [`Error::NoHub`] |
//! | 7 | No permission on the USB device | [`Error::UsbPermission`] |
//! | 8 | Device busy | [`Error::DeviceBusy`] |
//! | 9 | Precondition failed | [`Error::PreconditionFailed`] |
//! | 10 | Verification failed | [`Error::VerificationFailed`] |
//! | 11 | Interrupted, can resume | [`Error::Interrupted`] |
//! | 16 | SSH host key changed or unknown | [`Error::HostKeyChanged`], [`Error::HostKeyUnknown`] |
//! | 101 | Internal error (panic) | none, a bug in `hng` |
//!
//! Code 1 is deliberately unused: every failure has a precise variant, so a
//! script can tell a missing feature (3) from a bad invocation (2).
//!
//! Codes 6 to 10 are reserved for the device flows of the later milestones so
//! the contract stays stable, and Code 11 is the interrupted run
//! (`docs/APP_TOOLS_CONTRACTS.md`, sections 2.2 and 4); the SSH calls return
//! it when the user cancels them.
//!
//! Code 16 is the host key check of `docs/APP_TOOLS_CONTRACTS.md` (section 4
//! and 7.4): the user has to look at the device before anything goes on. The
//! other SSH errors share code 4 with [`Error::Io`] until they move to the
//! codes 7.4 gives them; a script tells them apart by `kind`.
//!
//! Code 101 is Rust's panic exit code: a bug in the tool, never a device or an
//! argument result, and not part of the JSON error contract.

use std::fmt;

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

    /// A Hub is there, but another program holds it.
    #[error("{message}")]
    DeviceBusy {
        /// Which program to close.
        message: String,
    },

    /// The device cannot do what was asked as it is, such as a Hub that offers
    /// no Wi-Fi setup over USB.
    #[error("{message}")]
    PreconditionFailed {
        /// What is missing.
        message: String,
    },

    /// The device did what was asked, but the check after it failed, such as
    /// a Hub that did not join the network.
    #[error("{message}")]
    VerificationFailed {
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
            | Self::SshAuthentication { .. }
            | Self::HostKeyUnsupported { .. }
            | Self::Transfer { .. }
            | Self::Timeout { .. } => 4,
            Self::Json(_) => 5,
            Self::NoHub { .. } => 6,
            Self::UsbPermission { .. } => 7,
            Self::DeviceBusy { .. } => 8,
            Self::PreconditionFailed { .. } => 9,
            Self::VerificationFailed { .. } => 10,
            Self::Interrupted { .. } => 11,
            Self::HostKeyChanged { .. } | Self::HostKeyUnknown { .. } => 16,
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
            Self::DeviceBusy { .. } => "device_busy",
            Self::Device { .. } => "device",
            Self::PreconditionFailed { .. } => "precondition_failed",
            Self::VerificationFailed { .. } => "verification_failed",
            Self::InvalidKey { .. } => "invalid_key",
            Self::SshConnection { .. } => "ssh_connection",
            Self::SshAuthentication { .. } => "ssh_authentication",
            Self::HostKeyChanged { .. } => "host_key_changed",
            Self::HostKeyUnknown { .. } => "host_key_unknown",
            Self::HostKeyUnsupported { .. } => "host_key_unsupported",
            Self::Transfer { .. } => "transfer_failed",
            Self::Timeout { .. } => "timeout",
            Self::Interrupted { .. } => "interrupted",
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
            | Self::DeviceBusy { message }
            | Self::Device { message }
            | Self::PreconditionFailed { message }
            | Self::VerificationFailed { message } => message.clone(),
            Self::InvalidKey { .. }
            | Self::SshConnection { .. }
            | Self::SshAuthentication { .. }
            | Self::HostKeyChanged { .. }
            | Self::HostKeyUnknown { .. }
            | Self::HostKeyUnsupported { .. }
            | Self::Transfer { .. }
            | Self::Timeout { .. } => self.to_string(),
            Self::Interrupted { reason } => reason.clone(),
        }
    }
}

impl From<crate::release::VerifyError> for Error {
    fn from(error: crate::release::VerifyError) -> Self {
        use crate::release::VerifyError;
        let message = error.to_string();
        if error.is_verification_failure() {
            return Self::VerificationFailed { message };
        }
        match error {
            VerifyError::NoSums(_) => Self::PreconditionFailed { message },
            _ => Self::InvalidArguments { message },
        }
    }
}

impl From<crate::net::NetError> for Error {
    fn from(error: crate::net::NetError) -> Self {
        use crate::net::NetError;
        let message = error.to_string();
        match error {
            NetError::BadAddress(_) => Self::InvalidArguments { message },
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
            KeyError::Stock | KeyError::Refused(_) => Self::PreconditionFailed {
                message: error.to_string(),
            },
            KeyError::NotInstalled => Self::VerificationFailed {
                message: error.to_string(),
            },
            KeyError::Usb(usb) => usb.into(),
        }
    }
}

impl From<crate::hub::root::RootError> for Error {
    fn from(error: crate::hub::root::RootError) -> Self {
        use crate::hub::root::RootError;
        match error {
            RootError::HarmonyNg | RootError::Unknown | RootError::Refused { .. } => {
                Self::PreconditionFailed {
                    message: error.to_string(),
                }
            }
            RootError::Usb(usb) => usb.into(),
        }
    }
}

impl From<crate::owner_key::KeyFileError> for Error {
    fn from(error: crate::owner_key::KeyFileError) -> Self {
        Self::InvalidArguments {
            message: error.to_string(),
        }
    }
}

impl From<crate::hub::wifi::WifiError> for Error {
    fn from(error: crate::hub::wifi::WifiError) -> Self {
        use crate::hub::wifi::WifiError;
        match error {
            WifiError::NotOffered(_) | WifiError::Rejected(_) => Self::PreconditionFailed {
                message: error.to_string(),
            },
            WifiError::NotJoined { .. } => Self::VerificationFailed {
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
            UsbError::Busy { .. } => Self::DeviceBusy { message },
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

impl From<crate::hub_ssh::SshError> for Error {
    fn from(error: crate::hub_ssh::SshError) -> Self {
        use crate::hub_ssh::SshError;
        let message = error.to_string();
        match error {
            SshError::Connect { .. } => Self::NoHub {
                message: format!(
                    "{message}. Is the Hub rooted (SSH open), and this computer on its network?"
                ),
            },
            SshError::HostKeyChanged { .. } => Self::VerificationFailed { message },
            SshError::NotAuthorized { .. } | SshError::Key { .. } => {
                Self::PreconditionFailed { message }
            }
            SshError::KnownHostsFile { .. } => Self::InvalidArguments { message },
            SshError::Broken { .. } | SshError::Timeout { .. } => Self::Device { message },
            SshError::Local(error) => Self::Io(error),
        }
    }
}

impl From<crate::hub::backup::BackupError> for Error {
    fn from(error: crate::hub::backup::BackupError) -> Self {
        use crate::hub::backup::BackupError;
        let message = error.to_string();
        match error {
            BackupError::Ssh(ssh) => ssh.into(),
            BackupError::NotStock { .. }
            | BackupError::NoBusybox
            | BackupError::BusyboxFile { .. }
            | BackupError::BusyboxDoesNotRun { .. } => Self::PreconditionFailed { message },
            BackupError::Empty { .. } | BackupError::NoEntries | BackupError::Damaged(_) => {
                Self::VerificationFailed { message }
            }
            BackupError::CheckIncomplete(_) | BackupError::Staging(_) | BackupError::Tar { .. } => {
                Self::Device { message }
            }
            BackupError::Local { error, .. } => Self::Io(error),
        }
    }
}

impl From<crate::hub::system::SystemError> for Error {
    fn from(error: crate::hub::system::SystemError) -> Self {
        use crate::hub::system::SystemError;
        let message = error.to_string();
        match error {
            SystemError::Ssh(ssh) => ssh.into(),
            SystemError::Local { error, .. } => Self::Io(error),
            SystemError::Files { .. }
            | SystemError::BadFile { .. }
            | SystemError::UnknownKernel(_)
            | SystemError::NotStock { .. }
            | SystemError::UpdateRunning
            | SystemError::NoPskey
            | SystemError::Room(_) => Self::PreconditionFailed { message },
            SystemError::Command { .. }
            | SystemError::NoPartition(_)
            | SystemError::Mismatch(_)
            | SystemError::KernelNotWritten { .. }
            | SystemError::KernelIncomplete { .. } => Self::Device { message },
            SystemError::NotBack | SystemError::BackWrong { .. } => {
                Self::VerificationFailed { message }
            }
        }
    }
}

impl From<crate::hub::config_backup::ConfigBackupError> for Error {
    fn from(error: crate::hub::config_backup::ConfigBackupError) -> Self {
        use crate::hub::config_backup::ConfigBackupError;
        let message = error.to_string();
        match error {
            ConfigBackupError::Ssh(ssh) => ssh.into(),
            ConfigBackupError::Local { error, .. } => Self::Io(error),
            ConfigBackupError::NotAHub { .. } | ConfigBackupError::NoTar => {
                Self::PreconditionFailed { message }
            }
            ConfigBackupError::Rolling { .. } => Self::Device { message },
        }
    }
}

impl From<crate::hub::rollback::RollbackError> for Error {
    fn from(error: crate::hub::rollback::RollbackError) -> Self {
        use crate::hub::rollback::RollbackError;
        let message = error.to_string();
        match error {
            RollbackError::Ssh(ssh) => ssh.into(),
            RollbackError::Local { error, .. } => Self::Io(error),
            e if e.flash_changed() => Self::Device { message },
            RollbackError::Command { .. } | RollbackError::Mismatch(_) => Self::Device { message },
            _ => Self::PreconditionFailed { message },
        }
    }
}

impl From<crate::hub::restore_stock::RestoreError> for Error {
    fn from(error: crate::hub::restore_stock::RestoreError) -> Self {
        use crate::hub::restore_stock::{Changed, RestoreError};
        let message = error.to_string();
        match error {
            RestoreError::Ssh {
                error,
                changed: Changed::Nothing,
            } => error.into(),
            RestoreError::Local { error, .. } => Self::Io(error),
            e if e.changed() == Changed::Nothing => Self::PreconditionFailed { message },
            _ => Self::Device { message },
        }
    }
}

impl From<crate::hub::setup_restore::RestoreError> for Error {
    fn from(error: crate::hub::setup_restore::RestoreError) -> Self {
        use crate::hub::setup_restore::RestoreError;
        let message = error.to_string();
        match error {
            RestoreError::Ssh(ssh) => ssh.into(),
            RestoreError::Local { error, .. } => Self::Io(error),
            RestoreError::BackupFirst(backup) => match Self::from(backup) {
                Self::PreconditionFailed { .. } => Self::PreconditionFailed { message },
                Self::Device { .. } => Self::Device { message },
                other => other,
            },
            RestoreError::NotASetupBackup { .. }
            | RestoreError::OtherHub { .. }
            | RestoreError::NoHarmonyNg { .. }
            | RestoreError::Room { .. } => Self::PreconditionFailed { message },
            RestoreError::NotSent | RestoreError::Extract { .. } => Self::Device { message },
            RestoreError::NotBack { .. } => Self::VerificationFailed { message },
        }
    }
}

impl From<crate::hub::deploy::DeployError> for Error {
    fn from(error: crate::hub::deploy::DeployError) -> Self {
        use crate::hub::deploy::DeployError;
        let message = error.to_string();
        match error {
            DeployError::Ssh(ssh) => ssh.into(),
            DeployError::Local { error, .. } => Self::Io(error),
            DeployError::Backup(backup) => match Self::from(backup) {
                Self::PreconditionFailed { .. } => Self::PreconditionFailed { message },
                Self::Device { .. } => Self::Device { message },
                other => other,
            },
            DeployError::NotAHub { .. }
            | DeployError::NotSwitched { .. }
            | DeployError::Files { .. }
            | DeployError::NotForTheHub { .. }
            | DeployError::NoPlatform { .. }
            | DeployError::PlatformUnread
            | DeployError::PlatformDiffers { .. }
            | DeployError::SystemDiffers { .. } => Self::PreconditionFailed { message },
            DeployError::NotAllDeployed { .. } | DeployError::EndedEarly { .. } => {
                Self::Device { message }
            }
            DeployError::ServicesNotBack { .. } => Self::VerificationFailed { message },
        }
    }
}

impl From<crate::hub::reset_auth::ResetAuthError> for Error {
    fn from(error: crate::hub::reset_auth::ResetAuthError) -> Self {
        use crate::hub::reset_auth::ResetAuthError;
        let message = error.to_string();
        match error {
            ResetAuthError::InvalidInput(_) => Self::InvalidArguments { message },
            ResetAuthError::Ssh(ssh) => ssh.into(),
            ResetAuthError::RemoteFailed(_) => Self::Device { message },
        }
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
    fn usb_failures_get_the_device_codes() {
        use crate::usb::UsbError;
        let cases = [
            (UsbError::NotFound, 6, "no_hub"),
            (
                UsbError::PermissionDenied {
                    detail: "udev".into(),
                },
                7,
                "usb_permission",
            ),
            (UsbError::Busy { detail: "x".into() }, 8, "device_busy"),
            (UsbError::Gone, 4, "device"),
            (
                UsbError::Refused {
                    what: "open".into(),
                    command: 0x01,
                    code: 0x0B,
                },
                4,
                "device",
            ),
        ];
        for (usb, code, kind) in cases {
            let error = Error::from(usb);
            assert_eq!((error.exit_code(), error.kind()), (code, kind));
        }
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
                4,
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
}
