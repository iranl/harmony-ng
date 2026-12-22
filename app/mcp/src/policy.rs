//! The owner supplies the policy when starting the process. No tool can change it.
use serde::Deserialize;
use serde_json::{json, Value};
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
    #[serde(skip)]
    pub controls_enabled: bool,
    #[serde(skip)]
    pub admin_enabled: bool,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Hub {
    /// The Hub's private IPv4 address. Never taken from a tool call.
    pub address: Ipv4Addr,
    /// The Hub's unit id, as `hub_id` of `GET /api/status` and the TXT `id`
    /// of its mDNS record report it (`hng-mcp --discover` prints it).
    pub unit_id: String,
    /// Name of the environment variable holding a Hub access token.
    pub token_env: Option<String>,
    /// Before a token is sent, require the Hub's own mDNS record for this
    /// address and unit id. On by default. Turn it off only on a network
    /// where multicast is blocked and the address is reserved in DHCP.
    #[serde(default = "yes")]
    pub confirm_by_mdns: bool,
    /// Activity IDs permitted to start (`"*"` permits any activity on this Hub).
    #[serde(default)]
    pub activities: BTreeSet<String>,
    #[serde(default)]
    pub power_off: bool,
    /// Convenience preset granting all Tier 2 day-to-day controls when
    /// `--enable-controls` is active.
    #[serde(default)]
    pub daily_controls: bool,
    /// Allow `harmony_send_command`.
    #[serde(default)]
    pub commands: bool,
    /// Optional device ID allowlist for `commands` and `device_power`.
    /// Empty allows any device on the Hub when the corresponding grant is enabled.
    #[serde(default)]
    pub allowed_devices: BTreeSet<String>,
    /// Allow `harmony_activity_key` and `harmony_favorite`.
    #[serde(default)]
    pub activity_keys: bool,
    /// Allow `harmony_device_power`.
    #[serde(default)]
    pub device_power: bool,
    /// Allow `harmony_sleep_timer_set`.
    #[serde(default)]
    pub sleep_timer: bool,
    /// Allow `harmony_remote_sync`, `harmony_activity_help`, and `harmony_activity_cancel`.
    #[serde(default)]
    pub remote_sync: bool,
    /// Allow `harmony_set_led`.
    #[serde(default)]
    pub led: bool,
    /// Allow Tier 3 authoring & maintenance tools when `--enable-admin` is active.
    #[serde(default)]
    pub admin: bool,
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
    pub fn parse(
        bytes: &[u8],
        controls_enabled: bool,
        admin_enabled: bool,
    ) -> Result<Self, ConfigError> {
        let mut cfg: Self = serde_json::from_slice(bytes).map_err(|e| {
            // serde reports the line and column and the unknown or missing
            // field, never the value, so it is safe to show.
            ConfigError(format!("Invalid Harmony MCP configuration: {e}"))
        })?;
        cfg.controls_enabled = controls_enabled;
        cfg.admin_enabled = admin_enabled;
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
            if let Some(id) = hub
                .activities
                .iter()
                .find(|s| s.as_str() != "*" && !valid_activity(s))
            {
                return Err(bad(
                    alias,
                    &format!("activity id \"{id}\" must be a number or \"*\""),
                ));
            }
            if let Some(dev) = hub.allowed_devices.iter().find(|s| !valid_device_id(s)) {
                return Err(bad(
                    alias,
                    &format!("allowed_devices entry \"{dev}\" is not a valid device id"),
                ));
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
            if !controls_enabled {
                hub.activities.clear();
                hub.power_off = false;
                hub.daily_controls = false;
                hub.commands = false;
                hub.activity_keys = false;
                hub.device_power = false;
                hub.sleep_timer = false;
                hub.remote_sync = false;
                hub.led = false;
            }
            if !admin_enabled {
                hub.admin = false;
            }
        }
        Ok(cfg)
    }

    pub fn hub(&self, name: &str) -> Option<&Hub> {
        self.hubs.get(name)
    }

    /// Which Tier 2 control tool groups should be exposed by the router.
    pub fn control_routes(&self) -> ControlRoutes {
        let on = self.controls_enabled;
        ControlRoutes {
            start_activity: on
                && self
                    .hubs
                    .values()
                    .any(|h| h.daily_controls || !h.activities.is_empty()),
            power_off: on && self.hubs.values().any(Hub::can_power_off),
            send_command: on && self.hubs.values().any(|h| h.daily_controls || h.commands),
            activity_keys: on && self.hubs.values().any(Hub::can_activity_key),
            device_power: on
                && self
                    .hubs
                    .values()
                    .any(|h| h.daily_controls || h.device_power),
            sleep_timer: on && self.hubs.values().any(Hub::can_sleep_timer),
            remote_sync: on && self.hubs.values().any(Hub::can_remote_sync),
            led: on && self.hubs.values().any(Hub::can_set_led),
        }
    }

    pub fn admin_routes(&self) -> bool {
        self.admin_enabled && self.hubs.values().any(Hub::can_admin)
    }
}

#[derive(Debug, Clone, Copy, Default)]
pub struct ControlRoutes {
    pub start_activity: bool,
    pub power_off: bool,
    pub send_command: bool,
    pub activity_keys: bool,
    pub device_power: bool,
    pub sleep_timer: bool,
    pub remote_sync: bool,
    pub led: bool,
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

pub fn valid_device_id(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 32
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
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

    pub fn can_start_activity(&self, id: &str) -> bool {
        self.daily_controls || self.activities.contains("*") || self.activities.contains(id)
    }

    pub fn can_power_off(&self) -> bool {
        self.power_off || self.daily_controls
    }

    pub fn can_send_command(&self, device_id: &str) -> bool {
        (self.commands || self.daily_controls)
            && (self.allowed_devices.is_empty() || self.allowed_devices.contains(device_id))
    }

    pub fn can_activity_key(&self) -> bool {
        self.activity_keys || self.daily_controls
    }

    pub fn can_device_power(&self, device_id: &str) -> bool {
        (self.device_power || self.daily_controls)
            && (self.allowed_devices.is_empty() || self.allowed_devices.contains(device_id))
    }

    pub fn can_sleep_timer(&self) -> bool {
        self.sleep_timer || self.daily_controls
    }

    pub fn can_remote_sync(&self) -> bool {
        self.remote_sync || self.daily_controls
    }

    pub fn can_set_led(&self) -> bool {
        self.led || self.daily_controls
    }

    pub fn can_admin(&self) -> bool {
        self.admin
    }

    pub fn grants_summary(
        &self,
        alias: &str,
        controls_enabled: bool,
        admin_enabled: bool,
    ) -> Value {
        let activities: Vec<&str> = if controls_enabled {
            if self.daily_controls || self.activities.contains("*") {
                vec!["*"]
            } else {
                self.activities.iter().map(String::as_str).collect()
            }
        } else {
            Vec::new()
        };
        let allowed_devices: Vec<&str> = if controls_enabled {
            self.allowed_devices.iter().map(String::as_str).collect()
        } else {
            Vec::new()
        };
        json!({
            "hub": alias,
            "token_configured": self.token_env.is_some(),
            "confirm_by_mdns": self.confirm_by_mdns,
            "daily_controls": controls_enabled && self.daily_controls,
            "allowed_activities": activities,
            "power_off": controls_enabled && self.can_power_off(),
            "commands": controls_enabled && (self.commands || self.daily_controls),
            "allowed_devices": allowed_devices,
            "activity_keys": controls_enabled && self.can_activity_key(),
            "device_power": controls_enabled && (self.device_power || self.daily_controls),
            "sleep_timer": controls_enabled && self.can_sleep_timer(),
            "remote_sync": controls_enabled && self.can_remote_sync(),
            "led": controls_enabled && self.can_set_led(),
            "admin": admin_enabled && self.can_admin(),
        })
    }

    /// Reads the token from the environment at call time, so the owner can
    /// rotate it without editing the config (a restart is still needed for
    /// the client's environment to change).
    pub fn token(&self) -> Option<Result<String, ()>> {
        let key = self.token_env.as_ref()?;
        Some(std::env::var(key).ok().filter(|v| valid_token(v)).ok_or(()))
    }
}
