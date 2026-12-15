//! Existing-owner touchscreen updates. The transport is injected so none of the
//! tests open a socket. An unidentified or stock remote is never a target.
mod backup;
mod package;
mod update;

pub use package::{Package, RELEASE};
pub use update::{already_installed, inspect, install, verify, Checked, Connection};
pub type Result<T> = std::result::Result<T, &'static str>;
