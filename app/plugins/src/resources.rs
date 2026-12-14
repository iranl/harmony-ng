//! Read-only planning. Storage is the plugin filesystem. Memory is a separate,
//! fluctuating estimate. Neither one is a guarantee of successful installation.
use crate::{shown_size, Entry, NoRoom, Offer, OnHub, RESERVE};
use serde_json::Value;
use std::collections::HashMap;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Resources {
    reserve: u64,
    reuse: bool,
    window: Option<u64>,
    memory: Option<(u64, u64)>, // total and available bytes
    installed: HashMap<String, Observed>,
    estimates: HashMap<(String, String, String), Option<u64>>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Observed {
    disk: Option<u64>,
    rss: Option<u64>,
    paused: bool,
    pending: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum SpacePlan {
    Full,
    CheckOnHub,
    Unknown,
}

#[derive(Default, Debug)]
pub struct Advice {
    pub label: &'static str,
    pub detail: String,
    pub blocked: bool,
}

fn kib(v: &Value) -> Option<u64> {
    v.as_u64()?.checked_mul(1024)
}

fn size(n: Option<u64>) -> String {
    n.map(shown_size).unwrap_or_else(|| "unknown".into())
}

fn usage(total: u64, available: u64) -> String {
    format!(
        "{} of {} used · {} available",
        shown_size(total - available),
        shown_size(total),
        shown_size(available)
    )
}

impl OnHub {
    /// Keep transient measurements out of Installed equality. A changing RSS
    /// must never be treated as a change of pairing or installed version.
    pub fn inventory(raw: &Value) -> Result<Self, serde_json::Error> {
        let mut hub: Self = serde_json::from_value(raw.clone())?;
        if hub
            .storage
            .is_some_and(|s| s.total_bytes == 0 || s.free_bytes > s.total_bytes)
        {
            hub.storage = None;
        }
        let s = &raw["storage"];
        hub.resources.reserve = s["reserve_bytes"].as_u64().unwrap_or_default();
        hub.resources.reuse =
            s["reuse_unchanged"].as_bool() == Some(true) && hub.resources.reserve >= RESERVE;
        hub.resources.window = s["update_window_bytes"].as_u64().filter(|n| *n > 0);
        for row in raw["plugins"].as_array().into_iter().flatten() {
            let Some(id) = row["id"].as_str() else {
                continue;
            };
            let rss = if row["running"] == true {
                kib(&row["rss_kb"]).filter(|n| *n > 0)
            } else {
                None
            };
            hub.resources.installed.insert(
                id.into(),
                Observed {
                    disk: row["size_bytes"].as_u64(),
                    rss,
                    // An absent or failed process is not proof of an owner's choice.
                    paused: row["running"] == false
                        && (row["enabled"] == false
                            || (row["enabled"] == true && row["stopped"] == true)),
                    pending: row["update_pending"] == true,
                },
            );
        }
        hub.resources.memory = memory(raw);
        Ok(hub)
    }

    pub fn intentionally_stopped(&self, id: &str) -> bool {
        self.resources
            .installed
            .get(id)
            .is_some_and(|row| row.paused)
    }

    pub fn update_pending(&self, id: &str) -> bool {
        self.resources
            .installed
            .get(id)
            .is_some_and(|row| row.pending)
    }

    pub fn storage_usage(&self) -> String {
        self.storage
            .filter(|s| s.total_bytes > 0 && s.free_bytes <= s.total_bytes)
            .map(|s| usage(s.total_bytes, s.free_bytes))
            .unwrap_or_else(|| "Unknown".into())
    }

    fn reserve(&self) -> u64 {
        self.resources.reserve.max(RESERVE)
    }

    /// A positive answer permits a request. Only the Hub can compare the
    /// actual package bytes and observe flash consumption during staging.
    pub fn check_space(&self, offer: &Offer) -> Result<(), NoRoom> {
        self.space_plan(offer).map(|_| ())
    }

    fn space_plan(&self, offer: &Offer) -> Result<SpacePlan, NoRoom> {
        let Some(storage) = self.storage else {
            return Ok(SpacePlan::Unknown);
        };
        let reserve = self.reserve();
        let free = storage.free_bytes;
        let Some(size) = offer.unpacked_bytes.filter(|n| *n > 0) else {
            return if free <= reserve {
                Err(NoRoom {
                    need: reserve.saturating_add(1),
                    free,
                })
            } else {
                Ok(SpacePlan::Unknown)
            };
        };
        let Some(need) = size.checked_add(reserve) else {
            return Err(NoRoom {
                need: u64::MAX,
                free,
            });
        };
        if free >= need {
            return Ok(SpacePlan::Full);
        }
        let blocked = Err(NoRoom { need, free });
        if !self.resources.reuse || free <= reserve || !offer.compatible {
            return blocked;
        }
        let mut rows = self.plugins.iter().filter(|i| i.id == offer.id);
        let Some(old) = rows.next() else {
            return blocked;
        };
        if rows.next().is_some()
            || !crate::same_source(old, offer)
            || !crate::compare_versions(&old.version, &offer.version).is_lt()
        {
            return blocked;
        }
        // Installed size is only an upper bound on reusable bytes. Never
        // subtract it from the displayed cost or promise the update fits.
        let possible = self
            .resources
            .installed
            .get(&offer.id)
            .and_then(|row| row.disk)
            .is_some_and(|disk| disk <= storage.total_bytes && disk >= need - free);
        let window = self.resources.window.is_some_and(|n| n <= free - reserve);
        if !possible && !window {
            return blocked;
        }
        Ok(SpacePlan::CheckOnHub)
    }

    pub fn advice(&self, entry: &Entry) -> Advice {
        if self.update_pending(entry.id()) {
            return Advice {
                label: "Recovery needed",
                detail: "The Hub couldn’t match the saved settings to a plugin version. Keep both versions and the plugin data for recovery.".into(),
                blocked: true,
            };
        }
        let mut lines = vec![];
        if let Some(item) = &entry.installed {
            let (disk, rss) = self
                .resources
                .installed
                .get(entry.id())
                .map(|row| (row.disk, row.rss))
                .unwrap_or_default();
            let ram = if !item.running {
                "not running".into()
            } else {
                size(rss)
            };
            lines.push(format!("Installed {} · RAM {}", size(disk), ram));
            if self.intentionally_stopped(entry.id()) && entry.can_install() && self.resources.reuse
            {
                lines.push("This plugin will stay stopped after the update.".into());
            }
        }
        let mut advice = Advice::default();
        if let Some(o) = entry.offer.as_ref().filter(|_| entry.can_install()) {
            let storage = o.unpacked_bytes.filter(|n| *n > 0);
            let ram = self
                .resources
                .estimates
                .get(&(
                    o.id.clone(),
                    o.version.clone(),
                    o.sha256.to_ascii_lowercase(),
                ))
                .copied()
                .flatten();
            let space = self.space_plan(o);
            let reserve = self.reserve();
            let ram_ok = ram
                .zip(self.resources.memory)
                .map(|(n, (_, free))| n <= free);
            advice.blocked = space.is_err();
            advice.label = match (space, ram_ok) {
                (Err(_), _) => "Not enough space",
                (_, Some(false)) => "Memory may be too low",
                (Ok(SpacePlan::CheckOnHub), _) => "Hub will check space",
                (Ok(SpacePlan::Full), Some(true)) => "Likely to fit",
                _ => "Can’t confirm yet",
            };
            if space == Ok(SpacePlan::Full) && ram_ok.is_none() {
                lines.push(
                    "There’s enough storage. RAM requirements or availability are unknown.".into(),
                );
            }
            let action = if space == Ok(SpacePlan::CheckOnHub) {
                lines.push("The Hub checks for unchanged files and keeps the old version until the new one fits.".into());
                "A full copy"
            } else if entry.installed.is_some() {
                "Update"
            } else {
                "Install"
            };
            lines.push(format!(
                "{action} needs {} storage + {} reserve · Estimated RAM {}",
                size(storage),
                shown_size(reserve),
                size(ram)
            ));
            if let Err(NoRoom { need, free }) = space {
                if need > free {
                    lines.push(format!(
                        "Free at least {} KB more and refresh.",
                        (need - free).div_ceil(1024)
                    ));
                }
            }
        }
        advice.detail = lines.join("\n");
        advice
    }
}

fn memory(raw: &Value) -> Option<(u64, u64)> {
    let total = kib(&raw["mem_total_kb"])?;
    let available = kib(&raw["mem_available_kb"])?;
    (total > 0 && available <= total).then_some((total, available))
}

impl Resources {
    pub fn needs_memory(&self) -> bool {
        self.memory.is_none()
    }

    pub fn system(&mut self, raw: &Value) {
        if self.needs_memory() {
            self.memory = memory(raw);
        }
    }

    pub fn memory_bytes(&self) -> Option<(u64, u64)> {
        self.memory
    }

    pub fn memory_usage(&self) -> String {
        self.memory
            .map(|(total, available)| usage(total, available))
            .unwrap_or_else(|| "Unknown".into())
    }

    /// Only display a forecast for the exact package selected by the catalog.
    pub fn market(&mut self, raw: &Value) {
        self.estimates.clear();
        for row in raw["marketplace"].as_array().into_iter().flatten() {
            if let (Some(id), Some(version), Some(hash)) = (
                row["id"].as_str(),
                row["version"].as_str(),
                row["sha256"].as_str(),
            ) {
                if hash.len() != 64 || !hash.bytes().all(|b| b.is_ascii_hexdigit()) {
                    continue;
                }
                self.estimates
                    .entry((id.into(), version.into(), hash.to_ascii_lowercase()))
                    .and_modify(|n| *n = None)
                    .or_insert(kib(&row["ram_required_kb"]).filter(|n| *n > 0));
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn sample() -> (OnHub, Entry, Value) {
        let mut offer = crate::tests::offer("audio", "2.0.0");
        offer.unpacked_bytes = Some(1024);
        let mut hub = OnHub::inventory(&json!({
            "plugins":[], "storage":{"total_bytes": 1048576, "free_bytes":RESERVE+1024},
            "mem_total_kb":32768, "mem_available_kb":1024
        }))
        .unwrap();
        let market = json!({"marketplace":[{"id":"audio","version":"2.0.0","sha256":"0".repeat(64),"ram_required_kb":1024}]});
        hub.resources.market(&market);
        (
            hub,
            Entry {
                installed: None,
                offer: Some(offer),
            },
            market,
        )
    }

    #[test]
    fn paused_update_preserves_mode_without_covering_up_a_failed_start() {
        let offer = crate::tests::offer("audio", "2.0.0");
        let inventory = |version: &str, enabled: bool, stopped: bool, pending: bool| {
            OnHub::inventory(&json!({"plugins":[{
                "id":"audio","name":"Audio","version":version,"running":false,
                "enabled":enabled,"stopped":stopped,"update_pending":pending
            }]}))
            .unwrap()
        };
        for (enabled, stopped) in [(false, false), (true, true)] {
            let before = inventory("1.0.0", enabled, stopped, false);
            let after = inventory("2.0.0", enabled, stopped, false);
            assert!(after.verified_after(&offer, &before));
            assert!(!inventory("2.0.0", true, false, false).verified_after(&offer, &before));
            assert!(!inventory("2.0.0", enabled, stopped, true).verified_after(&offer, &before));
            assert!(!after.verified_after(&offer, &inventory("1.0.0", true, false, false)));
            assert!(!after.verified_after(&offer, &after));
        }
    }

    #[test]
    fn duplicate_or_unexpectedly_stopped_releases_are_unconfirmed() {
        let offer = crate::tests::offer("audio", "2.0.0");
        let inventory = |v: &str, running: bool| {
            OnHub::inventory(&json!({"plugins":[{
                "id":"audio","name":"Audio","version":v,"enabled":true,"running":running
            }]}))
            .unwrap()
        };
        let mut before = inventory("1.0.0", true);
        let mut after = inventory("2.0.0", true);
        assert!(after.verified_after(&offer, &before));
        assert!(!inventory("2.0.0", false).verified_after(&offer, &before));
        after.plugins.push(after.plugins[0].clone());
        assert!(!after.verified_after(&offer, &before));
        assert!(!crate::verified_install(&offer, &after));
        after.plugins.pop();
        before.plugins.push(before.plugins[0].clone());
        assert!(!after.verified_after(&offer, &before));
    }

    #[test]
    fn reserve_boundary_and_overflow() {
        let (mut hub, mut entry, _) = sample();
        assert_eq!(hub.advice(&entry).label, "Likely to fit");
        hub.storage.as_mut().unwrap().free_bytes -= 1;
        assert!(hub.advice(&entry).blocked);
        assert!(hub.advice(&entry).detail.contains("1 KB more"));
        entry.offer.as_mut().unwrap().unpacked_bytes = Some(u64::MAX);
        assert!(hub.advice(&entry).blocked);
        assert!(crate::fits(entry.offer.as_ref().unwrap(), hub.storage).is_err());
    }

    #[test]
    fn only_matching_updates_can_request_a_measured_check() {
        let (_, mut entry, _) = sample();
        let mut raw = json!({
            "plugins":[{"id":"audio","name":"Audio","version":"1.0.0","size_bytes":1024}],
            "storage":{"total_bytes":1048576, "free_bytes":RESERVE+32,
                       "reuse_unchanged":true, "reserve_bytes":RESERVE}
        });
        let hub = OnHub::inventory(&raw).unwrap();
        entry.installed = Some(hub.plugins[0].clone());
        let offer = entry.offer.as_ref().unwrap();
        let advice = hub.advice(&entry);
        assert!(!advice.blocked && advice.detail.contains("unchanged files"));
        assert_eq!(advice.label, "Hub will check space");
        assert!(hub.check_space(offer).is_ok());
        assert!(crate::fits(offer, hub.storage).is_err());
        for (key, value) in [
            ("free_bytes", json!(RESERVE)),
            ("reuse_unchanged", json!("true")),
            ("reuse_unchanged", json!(false)),
            ("reserve_bytes", json!(RESERVE + 64)),
            ("reserve_bytes", json!(0)),
        ] {
            let mut old = raw.clone();
            old["storage"][key] = value;
            assert!(OnHub::inventory(&old).unwrap().check_space(offer).is_err());
        }
        let mut another = offer.clone();
        another.id = "different".into();
        assert!(hub.check_space(&another).is_err());
        another = offer.clone();
        another.version = "1.0.0".into();
        assert!(hub.check_space(&another).is_err());
        another = offer.clone();
        another.unpacked_bytes = Some(u64::MAX);
        assert!(hub.check_space(&another).is_err());
        raw["plugins"][0]["manifest"] = json!({"author":"Another source"});
        another = offer.clone();
        another.author = Some("Original".into());
        assert!(OnHub::inventory(&raw)
            .unwrap()
            .check_space(&another)
            .is_err());
        raw["plugins"] = json!([]);
        assert!(OnHub::inventory(&raw).unwrap().check_space(offer).is_err());
    }

    #[test]
    fn window_is_only_permission_to_check_and_never_a_compression_estimate() {
        let (_, mut entry, _) = sample();
        let offer = entry.offer.as_mut().unwrap();
        offer.unpacked_bytes = Some(614400);
        let mut raw = json!({
            "plugins":[{"id":"audio","name":"Audio","version":"1.0.0","size_bytes":100}],
            "storage":{"total_bytes":1048576, "free_bytes":RESERVE+65536,
                       "reuse_unchanged":true,"reserve_bytes":RESERVE}
        });
        assert!(OnHub::inventory(&raw).unwrap().check_space(offer).is_err());
        raw["storage"]["update_window_bytes"] = json!(65536);
        let hub = OnHub::inventory(&raw).unwrap();
        assert!(hub.check_space(offer).is_ok());
        entry.installed = Some(hub.plugins[0].clone());
        assert_eq!(hub.advice(&entry).label, "Hub will check space");
        raw["storage"]["free_bytes"] = json!(RESERVE + 65535);
        assert!(OnHub::inventory(&raw).unwrap().advice(&entry).blocked);
    }

    #[test]
    fn requires_exact_unique_offer() {
        let (mut hub, mut entry, mut raw) = sample();
        raw["marketplace"][0]["sha256"] = json!("a".repeat(64));
        hub.resources.market(&raw);
        assert_eq!(hub.advice(&entry).label, "Can’t confirm yet");
        entry.offer.as_mut().unwrap().sha256 = "A".repeat(64);
        assert_eq!(hub.advice(&entry).label, "Likely to fit");
        let duplicate = raw["marketplace"][0].clone();
        raw["marketplace"].as_array_mut().unwrap().push(duplicate);
        hub.resources.market(&raw);
        assert_eq!(hub.advice(&entry).label, "Can’t confirm yet");
        entry.offer.as_mut().unwrap().compatible = false;
        assert!(hub.advice(&entry).label.is_empty());
    }

    #[test]
    fn older_hub_never_guesses_from_free_or_total() {
        let (_, entry, market) = sample();
        let mut hub=OnHub::inventory(&json!({"plugins":[],"mem_total_kb":65536,"mem_free_kb":1048,"storage":{"total_bytes":1,"free_bytes":2}})).unwrap();
        hub.resources.market(&market);
        hub.resources
            .system(&json!({"mem_total_kb":16,"mem_available_kb":32}));
        assert_eq!(hub.resources.memory_usage(), "Unknown");
        assert_eq!(hub.advice(&entry).label, "Can’t confirm yet");
        hub.resources
            .system(&json!({"mem_total_kb":32768,"mem_available_kb":0}));
        assert_eq!(hub.advice(&entry).label, "Memory may be too low");
        assert!(!hub.advice(&entry).blocked);
    }

    #[test]
    fn runtime_memory_is_independent_of_identity_and_update_cost() {
        let (mut hub, mut entry, _) = sample();
        let mut raw = json!({"plugins":[{"id":"audio","name":"audio","version":"1.0.0","running":true,"size_bytes":4096,"rss_kb":120}]});
        let old = OnHub::inventory(&raw).unwrap();
        entry.installed = Some(old.plugins[0].clone());
        hub.resources.installed = old.resources.installed;
        hub.storage.as_mut().unwrap().free_bytes -= 1;
        let advice = hub.advice(&entry);
        assert!(advice.detail.contains("Installed 4 KB · RAM 120 KB"));
        assert!(advice.blocked);
        raw["plugins"][0]["rss_kb"] = json!(256);
        assert_eq!(old.plugins, OnHub::inventory(&raw).unwrap().plugins);
        raw["plugins"][0]["running"] = json!(false);
        let stopped = OnHub::inventory(&raw).unwrap();
        entry.installed = Some(stopped.plugins[0].clone());
        assert!(stopped.advice(&entry).detail.contains("not running"));
    }
}
