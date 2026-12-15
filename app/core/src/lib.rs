//! Core library for the Harmony-NG device tools.
//!
//! `hng-core` is the single implementation that both the `hng` command-line
//! tool and the desktop app call. It is built in milestones: this version
//! carries the foundations (errors, output, version information) and the SSH
//! client and read-only plugin resource planning. The remaining device
//! modules are stubs until their port from the Python tools lands.
//!
//! See `docs/APP_TOOLS_DESIGN.md` in the repository for the architecture and
//! the milestones.

pub mod error;
pub mod output;
pub mod plugin_contract;
pub mod plugin_measurements;
pub mod plugins;
pub mod version;

pub mod hub;
pub mod release;
pub mod remote;
pub mod ssh;
pub mod steps;
pub mod stock_fw;
pub mod usb;
