//! Display-only estimates. Keep classification independent of access and update policy.
use crate::mdns::FoundHub;
use std::collections::HashMap;

mod capacity;
pub use capacity::{capacity_mb, label};

/// Process-local only. Populate with verified status or admin measurements,
/// never with discovery hints, names, addresses or unauthenticated samples.
#[derive(Default, Clone)]
pub struct Confirmed(HashMap<String, u8>);

impl Confirmed {
    pub fn record(&mut self, id: &str, mb: u8) {
        if super::valid_id(id) && matches!(mb, 32 | 64) {
            if let Some(slot) = self.0.get_mut(id) {
                *slot = mb;
            } else {
                self.0.insert(id.to_owned(), mb);
            }
        }
    }
    pub fn lookup(&self, id: &str, nearby: &[FoundHub]) -> Option<u8> {
        if !super::valid_id(id) {
            return None;
        }
        nearby
            .iter()
            .find(|h| h.id == id)
            .and_then(FoundHub::ram_mb)
            .or_else(|| self.0.get(id).copied())
    }
}

/// Stored on a signed-in Setup connection only. An absent field and a
/// present but invalid measurement are deliberately different states.
#[derive(Default)]
pub(super) struct Session {
    status: std::sync::OnceLock<Report>,
    legacy: std::sync::OnceLock<Result<Option<u8>, super::Error>>,
}

#[derive(Clone, Copy)]
enum Report {
    Measured(Option<u8>),
    Missing { admin: bool },
}
impl Session {
    pub(super) fn observe(&self, body: &serde_json::Value) {
        let report = if body["auth_enabled"] == false {
            Report::Measured(None)
        } else if let Some(total) = body.get("mem_total_kb") {
            Report::Measured(capacity_mb(total.as_u64()))
        } else {
            Report::Missing {
                admin: body["role"] == "admin",
            }
        };
        let _ = self.status.set(report);
    }
}
impl Confirmed {
    pub fn saved(&self, profile: &super::Profile, nearby: &[FoundHub]) -> Option<u8> {
        self.lookup(&profile.unit, nearby)
    }
    pub fn connected(&self, access: &super::Access, nearby: &[FoundHub]) -> Option<u8> {
        let unit = access.target.unit.as_deref()?;
        if let Some(Report::Measured(mb)) = access.ram.status.get() {
            return *mb;
        }
        self.lookup(unit, nearby)
            .or_else(|| access.ram.legacy.get().copied()?.ok().flatten())
    }
    /// Call only after the UI's attempt/session guard has accepted a response.
    pub fn remember(&mut self, access: &super::Access) {
        let Some(unit) = access.target.unit.as_deref() else {
            return;
        };
        let confirmed = match access.ram.status.get() {
            Some(Report::Measured(mb)) => *mb,
            _ => access
                .ram
                .legacy
                .get()
                .copied()
                .and_then(Result::ok)
                .flatten(),
        };
        if let Some(mb) = confirmed {
            self.record(unit, mb);
        }
    }
}

impl super::Accounts<'_> {
    /// Reuse a verified sign-in response. Older identified Hubs may supply
    /// an optional measurement once, using the existing checked transport.
    pub fn setup_ram(
        &self,
        a: &super::Access,
        nearby: &[FoundHub],
        history: &Confirmed,
    ) -> Result<(), super::Error> {
        use super::Error;
        if self.app != super::App::Setup || !a.target.identified() {
            return Ok(());
        }
        if a.ram.status.get().is_none() {
            match self.check_unit(a) {
                Ok(()) => (),
                Err(e @ (Error::Changed | Error::Revoked | Error::AuthOff | Error::Cancelled)) => {
                    return Err(e)
                }
                Err(_) => return Ok(()),
            }
        }
        if a.role() != "admin"
            || !matches!(a.ram.status.get(), Some(Report::Missing { admin: true }))
            || history.connected(a, nearby).is_some()
        {
            return Ok(());
        }
        let read = a.ram.legacy.get_or_init(|| {
            match self.send(
                a.target(),
                "GET",
                "/api/system-info",
                Some(a.bearer()),
                None,
            ) {
                Ok(info)
                    if info
                        .get("hub_id")
                        .is_none_or(|id| id.as_str() == a.target.unit.as_deref())
                        && info
                            .get("hub_name")
                            .is_none_or(|name| name == a.target.name()) =>
                {
                    Ok(capacity_mb(info["mem_total_kb"].as_u64()))
                }
                Err(e @ (Error::Changed | Error::Revoked | Error::AuthOff | Error::Cancelled)) => {
                    Err(e)
                }
                _ => Ok(None),
            }
        });
        (*read).map(|_| ())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::mdns::RamHint;
    #[test]
    fn only_a_stable_identity_survives_dhcp_and_fresh_txt_wins() {
        let mut history = Confirmed::default();
        let mut hub = FoundHub {
            id: "first".into(),
            name: "Room".into(),
            address: [192, 168, 1, 1].into(),
            auth: true,
            version: None,
            ram: None,
        };
        history.record("first", 32);
        history.record("unknown", 64);
        assert_eq!(history.lookup("unknown", &[]), None);
        hub.id = "second".into();
        assert_eq!(history.lookup("second", &[hub.clone()]), None);
        hub.ram = RamHint::new(64, 30);
        assert_eq!(history.lookup("first", &[hub.clone()]), Some(32));
        hub.address = [192, 168, 1, 2].into();
        hub.id = "first".into();
        assert_eq!(history.lookup("first", &[hub.clone()]), Some(64));
        hub.ram = None;
        assert_eq!(history.lookup("first", &[hub]), Some(32));
    }
}
