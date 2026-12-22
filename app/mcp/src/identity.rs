//! Confirms over mDNS that a configured address still belongs to the
//! configured Hub before a token is sent to it.
//!
//! The Hub's HTTP API and mDNS are unencrypted. This guards against a
//! mistaken identity (a DHCP lease handed to another device) on a trusted
//! network; it cannot authenticate a hostile peer on the LAN.
use crate::{
    error::{Code, ToolError},
    policy::Hub,
};
use std::{
    collections::HashMap,
    net::{IpAddr, Ipv4Addr},
    sync::Mutex,
    time::{Duration, Instant},
};

/// How long an mDNS browse waits for answers. The Hub answers within a
/// second on a quiet network.
pub const BROWSE: Duration = Duration::from_secs(3);
/// How long a confirmation is reused. A DHCP lease does not move faster.
pub const CONFIRMED_FOR: Duration = Duration::from_secs(600);

/// One Hub record as mDNS reports it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Seen {
    pub unit_id: Option<String>,
    pub addresses: Vec<Ipv4Addr>,
    pub auth: Option<bool>,
    pub firmware: Option<String>,
}

pub trait Finder: Send + Sync {
    fn find(&self) -> Result<Vec<Seen>, ToolError>;
}

/// The real finder, through upstream `hng-core`.
pub struct Mdns;

impl Finder for Mdns {
    fn find(&self) -> Result<Vec<Seen>, ToolError> {
        let found = hng_core::hub::discover(BROWSE).map_err(|_| {
            ToolError::new(
                Code::DiscoveryUnavailable,
                "mDNS discovery could not start on this computer (firewall or no IPv4 network).",
            )
        })?;
        Ok(found
            .hubs
            .into_iter()
            .map(|h| Seen {
                unit_id: h.unit_id,
                addresses: h
                    .addresses
                    .into_iter()
                    .filter_map(|a| match a {
                        IpAddr::V4(v4) => Some(v4),
                        IpAddr::V6(_) => None,
                    })
                    .collect(),
                auth: h.auth,
                firmware: h.firmware_version,
            })
            .collect())
    }
}

#[derive(Default)]
pub struct Identity {
    confirmed: Mutex<HashMap<String, (Ipv4Addr, Instant)>>,
    ttl: Option<Duration>,
}

impl Identity {
    pub fn new(ttl: Duration) -> Self {
        Self {
            confirmed: Mutex::default(),
            ttl: Some(ttl),
        }
    }

    fn key(hub: &Hub) -> String {
        hub.unit_id.to_ascii_lowercase()
    }

    pub fn confirm(&self, hub: &Hub, finder: &dyn Finder) -> Result<(), ToolError> {
        let ttl = self.ttl.unwrap_or(CONFIRMED_FOR);
        {
            let cache = self.confirmed.lock().unwrap_or_else(|p| p.into_inner());
            if let Some((addr, at)) = cache.get(&Self::key(hub)) {
                if *addr == hub.address && at.elapsed() < ttl {
                    return Ok(());
                }
            }
        }
        let seen = finder.find().map_err(|e| {
            ToolError::new(
                Code::IdentityUnconfirmed,
                format!("{} No token was sent.", e.message),
            )
        })?;
        check(hub, &seen)?;
        self.confirmed
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .insert(Self::key(hub), (hub.address, Instant::now()));
        Ok(())
    }

    pub fn forget(&self, hub: &Hub) {
        self.confirmed
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .remove(&Self::key(hub));
    }
}

/// The address must be advertised under the configured unit id, and by no
/// other unit.
pub fn check(hub: &Hub, seen: &[Seen]) -> Result<(), ToolError> {
    let at_address = |s: &&Seen| s.addresses.contains(&hub.address);
    let ours = |s: &Seen| s.unit_id.as_deref().is_some_and(|id| hub.matches_unit(id));
    if seen.iter().filter(at_address).any(|s| !ours(s)) {
        return Err(ToolError::new(
            Code::IdentityMismatch,
            "Another Hub advertises the configured address. No token was sent. The owner should check the address and unit_id.",
        ));
    }
    if seen.iter().filter(at_address).any(ours) {
        return Ok(());
    }
    Err(ToolError::new(
        Code::IdentityUnconfirmed,
        "The Hub's mDNS record was not seen at the configured address, so no token was sent. Check that mDNS is on in the Hub's settings and that multicast reaches this computer.",
    ))
}
