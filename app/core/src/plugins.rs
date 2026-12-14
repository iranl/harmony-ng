//! Read-only plugin inventory and resource planning for a single Hub.
//!
//! The caller owns transport, authorization and package selection. Discard the
//! snapshot on a Hub or account change. Only the daemon can approve an install.

use serde_json::Value;
use std::collections::HashSet;

/// Default PLUGIN_FLASH_RESERVE in payload/source/plugin_mgr.c. The old
/// installation is still on disk when the Hub checks the entire new package.
/// This follows main's default: a firmware build can set another value
/// (`-DPLUGIN_FLASH_RESERVE`), and no API reports the value a Hub uses.
pub const FLASH_RESERVE: u64 = 256 * 1024;

/// Bytes on the plugin filesystem or in physical memory. Zero available is valid.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Capacity {
    pub total: u64,
    pub available: u64,
}

impl Capacity {
    fn new(total: u64, available: u64) -> Option<Self> {
        (total != 0 && available <= total).then_some(Self { total, available })
    }

    fn storage(raw: &Value) -> Option<Self> {
        Self::new(raw["total_bytes"].as_u64()?, raw["free_bytes"].as_u64()?)
    }

    fn memory(raw: &Value) -> Option<Self> {
        Self::new(kib(&raw["mem_total_kb"])?, kib(&raw["mem_available_kb"])?)
    }
}

fn kib(value: &Value) -> Option<u64> {
    value.as_u64()?.checked_mul(1024)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Device,
    Remote,
    Unknown,
}

#[derive(Debug)]
pub struct Installed<'a> {
    pub id: &'a str,
    pub name: &'a str,
    pub version: Option<&'a str>,
    pub kind: Kind,
    pub running: Option<bool>,
    pub compatible: Option<bool>,
    pub size_bytes: Option<u64>,
    /// Optional resident memory in bytes. Never infer this from disk usage.
    pub rss_bytes: Option<u64>,
    /// The manifest names another ID than the plugin's folder. The Hub lists
    /// such a plugin under the folder name; installs never create one.
    pub manifest_id_differs: bool,
}

#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum InventoryError {
    #[error("the Hub did not return a plugin list")]
    Unavailable,
    #[error("invalid installed plugin ID")]
    InvalidId,
    #[error("duplicate installed plugin ID")]
    DuplicateId,
}

#[derive(Debug)]
pub struct Inventory<'a> {
    pub installed: Vec<Installed<'a>>,
    pub storage: Option<Capacity>,
    pub memory: Option<Capacity>,
}

fn valid_id(id: &str) -> bool {
    // Same wire format as plugin_mgr_is_safe_id. Keep legacy entries visible.
    (1..=63).contains(&id.len())
        && id
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'))
}

impl<'a> Inventory<'a> {
    /// Read GET /api/plugins and, if already available for this same connection,
    /// GET /api/system-info. Incomplete counters are unknown. Do not mix reports.
    pub fn read(raw: &'a Value, system: Option<&Value>) -> Result<Self, InventoryError> {
        use InventoryError::*;
        let rows = raw["plugins"]
            .as_array()
            .filter(|_| raw["ok"] == true)
            .ok_or(Unavailable)?;
        let memory = Capacity::memory(raw).or_else(|| {
            system
                .filter(|s| s["ok"] == true)
                .and_then(Capacity::memory)
        });
        let mut seen = HashSet::with_capacity(rows.len());
        let mut installed = Vec::with_capacity(rows.len());
        for row in rows {
            let id = row["id"]
                .as_str()
                .filter(|id| valid_id(id))
                .ok_or(InvalidId)?;
            let manifest = &row["manifest"];
            // One plugin with a mismatched manifest is marked, not fatal, so
            // the user still sees the others and which one is wrong.
            let manifest_id_differs = manifest
                .get("id")
                .is_some_and(|other| other.as_str() != Some(id));
            if !seen.insert(id) {
                return Err(DuplicateId);
            }
            let running = row["running"].as_bool();
            let kind = match manifest.get("kind") {
                // Legacy device plugins predate the kind field.
                None if manifest.is_null() || manifest.is_object() => Kind::Device,
                Some(v) if v == "device" => Kind::Device,
                Some(v) if v == "remote" => Kind::Remote,
                _ => Kind::Unknown,
            };
            installed.push(Installed {
                id,
                name: row["name"]
                    .as_str()
                    .filter(|s| !s.trim().is_empty())
                    .unwrap_or(id),
                version: row["version"].as_str().filter(|s| !s.trim().is_empty()),
                kind,
                running,
                compatible: row["compatible"].as_bool(),
                size_bytes: row["size_bytes"].as_u64(),
                rss_bytes: kib(&row["rss_kb"]).filter(|&n| {
                    running == Some(true) && n > 0 && memory.is_none_or(|m| n <= m.total)
                }),
                manifest_id_differs,
            });
        }
        Ok(Self {
            installed,
            storage: Capacity::storage(&raw["storage"]),
            memory,
        })
    }
}

/// An already selected package. Matching a digest here does not authenticate it.
#[derive(Clone, Copy, Debug)]
pub struct Release<'a> {
    pub id: &'a str,
    pub version: &'a str,
    pub sha256: &'a str,
}

#[derive(Default, Debug, Clone, Copy, PartialEq, Eq)]
pub struct Estimate {
    pub unpacked_bytes: Option<u64>,
    pub ram_bytes: Option<u64>,
}

impl Release<'_> {
    /// Only use an independent list of measurements keyed by complete release.
    /// The Hub can promote a "next" release without promoting optional metrics
    /// on its marketplace row. Never use that flattened row as the estimate.
    pub fn estimate(self, measurements: &[Value]) -> Estimate {
        if !valid_id(self.id)
            || self.version.is_empty()
            || self.version.trim() != self.version
            || self.sha256.len() != 64
            || !self.sha256.bytes().all(|b| b.is_ascii_hexdigit())
        {
            return Estimate::default();
        }
        let mut matches = measurements.iter().filter(|row| {
            row["id"] == self.id
                && row["version"] == self.version
                && row["sha256"]
                    .as_str()
                    .is_some_and(|hash| hash.eq_ignore_ascii_case(self.sha256))
        });
        match (matches.next(), matches.next()) {
            (Some(row), None) => Estimate {
                unpacked_bytes: row["unpacked_bytes"].as_u64().filter(|&n| n != 0),
                ram_bytes: kib(&row["ram_required_kb"]).filter(|&n| n != 0),
            },
            _ => Estimate::default(),
        }
    }
}

impl Estimate {
    /// Compare the complete unpacked size plus reserve with available bytes.
    /// Subtract only after the reserve check, so large sizes cannot wrap.
    ///
    /// This plans the Hub's flash check only. Before it the Hub also needs the
    /// unpacked size plus 2 MiB free in `/tmp`, which no API reports, so
    /// `Some(true)` does not mean the Hub will accept the install.
    pub fn storage_fits(self, storage: Option<Capacity>) -> Option<bool> {
        let needed = self.unpacked_bytes?;
        Some(
            storage?
                .available
                .checked_sub(FLASH_RESERVE)
                .is_some_and(|free| needed <= free),
        )
    }

    /// Advisory only. Memory fluctuates and has no bearing on plugin compatibility.
    /// It is not the Hub's `/tmp` check either (see [`Estimate::storage_fits`]).
    pub fn memory_fits(self, memory: Option<Capacity>) -> Option<bool> {
        Some(self.ram_bytes? <= memory?.available)
    }
}
