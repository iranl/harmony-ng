//! Core library for the Harmony-NG device tools.
//!
//! `hng-core` is the single implementation that both the `hng` command-line
//! tool and the desktop app call. It is built in milestones: the foundations
//! (errors, output and version information), the upstream SSH client (`ssh`),
//! and the fork device modules (`usb`, `hub`, `hub_ssh`, `net`, `owner_key`,
//! `release`, `remote`, `steps`, `stock_fw`).
//!
//! See `docs/APP_TOOLS_DESIGN.md` in the repository for the architecture and
//! the milestones.

pub mod error;
pub mod output;
pub mod version;

pub mod hub;
pub mod hub_ssh;
pub mod net;
pub mod owner_key;
pub mod release;
pub mod remote;
pub mod ssh;
pub mod steps;
pub mod stock_fw;
pub mod usb;
