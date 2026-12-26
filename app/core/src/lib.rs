//! Core library for the Harmony-NG device tools.
//!
//! `hng-core` is the single implementation that both the `hng` command-line
//! tool and the desktop app call. It is built in milestones: the first group
//! below holds the foundations (errors, output, version information, secrets
//! and the step engine), the SSH client and the release check; the other
//! device modules in the second group are empty stubs until their port from
//! the Python tools lands.
//!
//! See `docs/APP_TOOLS_DESIGN.md` in the repository for the architecture and
//! the milestones.

pub mod error;
pub mod output;
pub mod secret;
pub mod steps;
pub mod version;

pub mod fastboot;
pub mod hub;
pub mod net;
pub mod release;
pub mod remote;
pub mod ssh;
pub mod stock_fw;
pub mod usb;
