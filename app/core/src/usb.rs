//! USB HID transport and the stock Hub HID protocol.
//!
//! Ported from `tools/harmony_hid.py` (`docs/APP_TOOLS_DESIGN.md`, sections 3
//! to 5), milestone M1: finding and opening a Hub on USB, and reading its
//! and writing its files. The Wi-Fi, SSH key and root writes built on them
//! come with M2.
//!
//! - [`frame`]: the reports of the protocol, with no device behind them.
//! - [`client`]: commands and file reads over any report [`client::Transport`].
//! - [`device`]: the operating system's device behind a transport.

pub mod client;
pub mod device;
pub mod frame;

use thiserror::Error;

/// A failure while talking to a device over USB.
#[derive(Debug, Error)]
pub enum UsbError {
    /// No Hub is on USB.
    #[error("no Harmony Hub found on USB: connect it with a micro-USB data cable")]
    NotFound,

    /// A Hub is on USB, but this user may not open it.
    #[error("{detail}")]
    PermissionDenied {
        /// What to do about it.
        detail: String,
    },

    /// A Hub is on USB, but another program holds it.
    #[error("{detail}")]
    Busy {
        /// Which device, and what to do about it.
        detail: String,
    },

    /// The device left the bus.
    #[error("the device left USB (cable out, or it restarted)")]
    Gone,

    /// The operating system's USB layer failed.
    #[error("{detail}")]
    Os {
        /// The system's error.
        detail: String,
    },

    /// The device refused a request (`FF <cmd> FF 01 01 <code>`).
    #[error("{what}: the device refused it ({reason}, code 0x{code:02X})", reason = frame::refusal_reason(*code))]
    Refused {
        /// The request, such as `open /sys/sysinfo for reading`.
        what: String,
        /// The command refused ([`frame::cmd`]): a refused open and a refused write of data
        /// mean different things.
        command: u8,
        /// The refusal code.
        code: u8,
    },

    /// A request this client cannot send, such as a path that is not ASCII.
    #[error("{0}")]
    BadRequest(#[from] frame::InvalidString),

    /// The device did not answer in time.
    #[error("{what}: no answer from the device")]
    NoAnswer {
        /// The request.
        what: String,
    },

    /// The device answered with a frame this client cannot read.
    #[error("{what}: unexpected answer from the device")]
    Unexpected {
        /// The request.
        what: String,
    },

    /// A file read stopped before its size.
    #[error("{what}: stopped after {got} of {size} bytes")]
    Incomplete {
        /// The request.
        what: String,
        /// Bytes received.
        got: usize,
        /// The file's size.
        size: usize,
    },
}
