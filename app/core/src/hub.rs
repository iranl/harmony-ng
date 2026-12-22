//! Hub operations: discovery, root, Wi-Fi, backup, system, deploy and status.
//!
//! Port target: `tools/root_hub_usb.py`, `tools/set_wifi_usb.py`,
//! `tools/backup_hub.py`, `tools/restore_stock.py`, `tools/install_kernel6.py`,
//! `tools/rollback_kernel6.py` and `build/deploy_hub.py`
//! (`docs/APP_TOOLS_DESIGN.md`, sections 3 and 4). [`discover`] and
//! [`status`] have landed; the rest comes with milestones M2 and M3.

mod discover;
pub mod status;

pub use discover::{discover, DiscoveredHub, Discovery, SERVICE_TYPE};
