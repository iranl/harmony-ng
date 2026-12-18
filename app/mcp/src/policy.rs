//! The owner supplies the policy when starting the process. No tool can change it.
use serde::Deserialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    net::Ipv4Addr,
};

/// Prefix every Hub token variable must carry, so a config cannot name an
/// unrelated secret of the environment (a cloud key, a shell token).
pub const TOKEN_ENV_PREFIX: &str = "HNG_MCP_TOKEN_";

#[derive(Debug, Default, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Config {
    #[serde(default)]
    pub hubs: BTreeMap<String, Hub>,
    /// Addresses no Hub entry may use (a router, a NAS), as a guard against
    /// a mistyped address.
    #[serde(default)]
    pub blocked_addresses: BTreeSet<Ipv4Addr>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Hub {
    /// The Hub's private IPv4 address. Never taken from a tool call.
    pub address: Ipv4Addr,
    /// The Hub's unit id, as `hub_id` of `GET /api/status` and the TXT `id`
    /// of its mDNS record report it (`hng hub discover` prints it).
    pub unit_id: String,
    /// Name of the environment variable holding a Hub access token.
    pub token_env: Option<String>,
    /// Before a token is sent, require the Hub's own mDNS record for this
    /// address and unit id. On by default. Turn it off only on a network
    /// where multicast is blocked and the address is reserved in DHCP.
    #[serde(default = "yes")]
    pub confirm_by_mdns: bool,
    #[serde(default)]
    pub activities: BTreeSet<String>,
    #[serde(default)]
    pub power_off: bool,
}

fn yes() -> bool {
    true
}

#[derive(Debug, PartialEq, Eq)]
pub struct ConfigError(pub String);

impl std::fmt::Display for ConfigError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for ConfigError {}

fn bad(alias: &str, why: &str) -> ConfigError {
    ConfigError(format!("Hub entry \"{alias}\": {why}"))
}

impl Config {
    pub fn parse(bytes: &[u8], controls: bool) -> Result<Self, ConfigError> {
        let mut cfg: Self = serde_json::from_slice(bytes).map_err(|e| {
            // serde reports the line and column and the unknown or missing
            // field, never the value, so it is safe to show.
            ConfigError(format!("Invalid Harmony MCP configuration: {e}"))
        })?;
        let mut addresses = cfg.blocked_addresses.clone();
        let mut identities = BTreeSet::new();
        for (alias, hub) in &mut cfg.hubs {
            if !valid_alias(alias) {
                return Err(ConfigError(
                    "Hub aliases must be 1 to 40 characters of A-Z, a-z, 0-9, - and _".into(),
                ));
            }
            if !hub.address.is_private() {
                return Err(bad(alias, "address must be a private IPv4 address"));
            }
            if !addresses.insert(hub.address) {
                return Err(bad(alias, "address is blocked or used by another entry"));
            }
            if !valid_unit_id(&hub.unit_id) {
                return Err(bad(
                    alias,
                    "unit_id must be the Hub's hub_id (1 to 64 of A-Z, a-z, 0-9 and -)",
                ));
            }
            if !identities.insert(hub.unit_id.to_ascii_lowercase()) {
                return Err(bad(alias, "unit_id is used by another entry"));
            }
            if let Some(id) = hub.activities.iter().find(|s| !valid_activity(s)) {
                return Err(bad(alias, &format!("activity id \"{id}\" is not a number")));
            }
            if hub
                .token_env
                .as_deref()
                .is_some_and(|s| !valid_token_env(s))
            {
                return Err(bad(
                    alias,
                    "token_env must be an upper-case variable name starting with HNG_MCP_TOKEN_",
                ));
            }
            if !controls {
                hub.activities.clear();
                hub.power_off = false;
            }
        }
        Ok(cfg)
    }

    pub fn hub(&self, name: &str) -> Option<&Hub> {
        self.hubs.get(name)
    }

    pub fn controls_granted(&self) -> (bool, bool) {
        (
            self.hubs.values().any(|h| !h.activities.is_empty()),
            self.hubs.values().any(|h| h.power_off),
        )
    }
}

pub fn valid_alias(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 40
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-_".contains(&b))
}

pub fn valid_unit_id(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 64
        && !s.eq_ignore_ascii_case("unknown")
        && s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
}

pub fn valid_activity(s: &str) -> bool {
    !s.is_empty() && s.len() <= 32 && s.bytes().all(|b| b.is_ascii_digit())
}

fn valid_token_env(s: &str) -> bool {
    s.len() > TOKEN_ENV_PREFIX.len()
        && s.len() <= 64
        && s.starts_with(TOKEN_ENV_PREFIX)
        && s.bytes()
            .all(|b| b.is_ascii_uppercase() || b.is_ascii_digit() || b == b'_')
}

/// A token as the Hub issues them (`hht_…`, `pat_…`): printable ASCII
/// without spaces, so it can never split or inject an HTTP header.
pub fn valid_token(v: &str) -> bool {
    (8..=1024).contains(&v.len()) && v.bytes().all(|b| b.is_ascii_graphic())
}

impl Hub {
    pub fn matches_unit(&self, id: &str) -> bool {
        self.unit_id.eq_ignore_ascii_case(id)
    }

    /// Reads the token from the environment at call time, so the owner can
    /// rotate it without editing the config (a restart is still needed for
    /// the client's environment to change).
    pub fn token(&self) -> Option<Result<String, ()>> {
        let key = self.token_env.as_ref()?;
        Some(std::env::var(key).ok().filter(|v| valid_token(v)).ok_or(()))
    }
}
