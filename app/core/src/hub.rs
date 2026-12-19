//! Hub operations: discovery, root, Wi-Fi, backup, system, deploy and status.
//!
//! Port target: `tools/root_hub_usb.py`, `tools/set_wifi_usb.py`,
//! `tools/backup_hub.py`, `tools/restore_stock.py`, `tools/install_kernel6.py`,
//! `tools/rollback_kernel6.py` and `build/deploy_hub.py`
//! (`docs/APP_TOOLS_DESIGN.md`, sections 3 and 4). [`discover`],
//! [`status`], [`wifi`] and [`ssh_key`] have landed; the root, backup,
//! system and deploy come with the rest of milestones M2 and M3.

mod discover;
pub mod ssh_key;
pub mod status;
pub mod wifi;

pub use discover::{discover, DiscoveredHub, Discovery, SERVICE_TYPE};
