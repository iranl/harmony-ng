//! MCP Resources & Resource Templates exposing live Harmony-NG state (`harmony://...`).
use crate::{
    api::{self, Operation},
    policy::{valid_device_id, Config},
    server::Shared,
};
use rmcp::{
    model::{
        ListResourceTemplatesResult, ListResourcesResult, ReadResourceResponse, ReadResourceResult,
        Resource, ResourceContents, ResourceTemplate,
    },
    ErrorData as McpError,
};
use serde_json::json;

pub const MIME_JSON: &str = "application/json";

#[derive(Debug, PartialEq, Eq)]
pub enum Target {
    Hubs,
    Status { alias: String },
    Activities { alias: String },
    Devices { alias: String },
    DeviceCommands { alias: String, device_id: String },
    Remotes { alias: String },
    RemoteMapping { alias: String, slot: u8 },
    Health { alias: String },
    Plugins { alias: String },
    BackupSummary { alias: String },
    Events { alias: String },
}

pub fn list_resources(cfg: &Config) -> ListResourcesResult {
    let mut items = vec![Resource::new("harmony://hubs", "Enrolled Harmony Hubs")
        .with_description(
            "Configured Hub aliases, effective permissions, and policy flags (no network traffic).",
        )
        .with_mime_type(MIME_JSON)];
    for alias in cfg.hubs.keys() {
        for (suffix, title, desc) in [
            (
                "status",
                "Status",
                "Live firmware, activity, and busy state",
            ),
            (
                "activities",
                "Activities",
                "Configured activities, IDs, and start permissions",
            ),
            (
                "devices",
                "Devices",
                "Sanitized device inventory without secrets or IR codes",
            ),
            (
                "remotes",
                "Remotes",
                "Paired RF/Bluetooth remotes, sync state, and battery",
            ),
            (
                "health",
                "Health",
                "System info, memory, flash storage, services, MQTT, and updates",
            ),
            (
                "plugins",
                "Plugins",
                "Installed plugins, versions, runtime state, and storage",
            ),
            (
                "backup-summary",
                "Backup summary",
                "Redacted config size, storage, device/activity counts (no secrets)",
            ),
            (
                "events",
                "Recent events",
                "Buffered sanitized WebSocket push events for this Hub",
            ),
        ] {
            items.push(
                Resource::new(
                    format!("harmony://hub/{alias}/{suffix}"),
                    format!("{alias} — {title}"),
                )
                .with_description(desc)
                .with_mime_type(MIME_JSON),
            );
        }
    }
    ListResourcesResult::with_all_items(items)
}

pub fn list_resource_templates() -> ListResourceTemplatesResult {
    let templates = vec![
        ResourceTemplate::new("harmony://hub/{alias}/status", "Hub status")
            .with_description("Live status for an enrolled Hub alias.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/activities", "Hub activities")
            .with_description("Activities and approval flags for an enrolled Hub alias.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/devices", "Hub devices")
            .with_description("Sanitized device inventory for an enrolled Hub alias.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new(
            "harmony://hub/{alias}/devices/{device_id}/commands",
            "Device commands",
        )
        .with_description("Sanitized command list (no raw IR codes) for a device.")
        .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/remotes", "Hub remotes")
            .with_description("Paired remotes, battery, and sync status.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new(
            "harmony://hub/{alias}/remotes/{slot}/mapping",
            "Remote button map",
        )
        .with_description("Sanitized button, layer, and screen mappings for remote slot 1..6.")
        .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/health", "Hub health")
            .with_description("RAM, flash storage, services, sanitized network, and update status.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/plugins", "Hub plugins")
            .with_description("Installed plugins, runtime status, and storage.")
            .with_mime_type(MIME_JSON),
        ResourceTemplate::new(
            "harmony://hub/{alias}/backup-summary",
            "Redacted backup summary",
        )
        .with_description("Config sizes, storage, and inventory counts without secrets.")
        .with_mime_type(MIME_JSON),
        ResourceTemplate::new("harmony://hub/{alias}/events", "Buffered Hub events")
            .with_description("Recent sanitized WebSocket push events for an enrolled Hub.")
            .with_mime_type(MIME_JSON),
    ];
    ListResourceTemplatesResult::with_all_items(templates)
}

pub fn parse_uri(uri: &str) -> Result<Target, McpError> {
    if uri == "harmony://hubs" {
        return Ok(Target::Hubs);
    }
    let rest = uri.strip_prefix("harmony://hub/").ok_or_else(|| {
        McpError::resource_not_found(format!("Unknown Harmony resource URI: {uri}"), None)
    })?;
    let parts: Vec<&str> = rest.split('/').collect();
    match parts.as_slice() {
        [alias, "status"] if !alias.is_empty() => Ok(Target::Status {
            alias: (*alias).to_string(),
        }),
        [alias, "activities"] if !alias.is_empty() => Ok(Target::Activities {
            alias: (*alias).to_string(),
        }),
        [alias, "devices"] if !alias.is_empty() => Ok(Target::Devices {
            alias: (*alias).to_string(),
        }),
        [alias, "devices", dev_id, "commands"] if !alias.is_empty() && valid_device_id(dev_id) => {
            Ok(Target::DeviceCommands {
                alias: (*alias).to_string(),
                device_id: (*dev_id).to_string(),
            })
        }
        [alias, "remotes"] if !alias.is_empty() => Ok(Target::Remotes {
            alias: (*alias).to_string(),
        }),
        [alias, "remotes", slot, "mapping"] if !alias.is_empty() => {
            let slot_n: u8 = slot.parse().map_err(|_| {
                McpError::invalid_params("Remote slot must be an integer between 1 and 6", None)
            })?;
            if !(1..=6).contains(&slot_n) {
                return Err(McpError::invalid_params(
                    "Remote slot must be an integer between 1 and 6",
                    None,
                ));
            }
            Ok(Target::RemoteMapping {
                alias: (*alias).to_string(),
                slot: slot_n,
            })
        }
        [alias, "health"] if !alias.is_empty() => Ok(Target::Health {
            alias: (*alias).to_string(),
        }),
        [alias, "plugins"] if !alias.is_empty() => Ok(Target::Plugins {
            alias: (*alias).to_string(),
        }),
        [alias, "backup-summary"] if !alias.is_empty() => Ok(Target::BackupSummary {
            alias: (*alias).to_string(),
        }),
        [alias, "events"] if !alias.is_empty() => Ok(Target::Events {
            alias: (*alias).to_string(),
        }),
        _ => Err(McpError::resource_not_found(
            format!("Unknown Harmony resource URI: {uri}"),
            None,
        )),
    }
}

impl Target {
    /// True when reading this resource performs no Hub network I/O.
    pub fn is_in_memory(&self) -> bool {
        matches!(self, Self::Hubs | Self::Events { .. })
    }
}

pub fn read_target(
    shared: &Shared,
    uri: &str,
    target: Target,
) -> Result<ReadResourceResponse, McpError> {
    let value = match target {
        Target::Hubs => {
            let hubs: Vec<_> = shared
                .config
                .hubs
                .iter()
                .map(|(alias, hub)| {
                    hub.grants_summary(
                        alias,
                        shared.config.controls_enabled,
                        shared.config.admin_enabled,
                    )
                })
                .collect();
            json!({ "hubs": hubs })
        }
        Target::Status { alias } => run_target(shared, &alias, Operation::Status)?,
        Target::Activities { alias } => run_target(shared, &alias, Operation::Activities)?,
        Target::Devices { alias } => run_target(shared, &alias, Operation::Devices)?,
        Target::DeviceCommands { alias, device_id } => {
            run_target(shared, &alias, Operation::DeviceCommands { device_id })?
        }
        Target::Remotes { alias } => run_target(shared, &alias, Operation::Remotes)?,
        Target::RemoteMapping { alias, slot } => run_target(
            shared,
            &alias,
            Operation::RemoteMapping {
                slot,
                activity_id: None,
            },
        )?,
        Target::Health { alias } => run_target(shared, &alias, Operation::Health)?,
        Target::Plugins { alias } => run_target(
            shared,
            &alias,
            Operation::Plugins {
                include_marketplace: false,
            },
        )?,
        Target::BackupSummary { alias } => run_target(shared, &alias, Operation::BackupSummary)?,
        Target::Events { alias } => {
            if shared.config.hub(&alias).is_none() {
                return Err(McpError::resource_not_found(
                    format!("Unknown Hub alias: {alias}"),
                    None,
                ));
            }
            let events = shared.events.recent(&alias, &[], 50);
            json!({
                "hub": alias,
                "returned": events.len(),
                "events": events,
            })
        }
    };
    let text = serde_json::to_string_pretty(&value)
        .map_err(|_| McpError::internal_error("Failed to serialize resource payload", None))?;
    Ok(ReadResourceResult::new(vec![
        ResourceContents::text(text, uri).with_mime_type(MIME_JSON)
    ])
    .into())
}

fn run_target(shared: &Shared, alias: &str, op: Operation) -> Result<serde_json::Value, McpError> {
    let hub = shared
        .config
        .hub(alias)
        .ok_or_else(|| McpError::resource_not_found(format!("Unknown Hub alias: {alias}"), None))?;
    api::run(&shared.ctx, hub, op).map_err(|e| McpError::internal_error(e.to_string(), None))
}
