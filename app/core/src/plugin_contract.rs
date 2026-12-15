//! Read-only plugin API v1 preflight for tools and clients.
//!
//! An installed manifest describes a plugin. It never grants access, authenticates
//! an archive, selects an endpoint or registers a host transport. The Hub still
//! enforces authorization, platform, package integrity and lifecycle checks.

use serde_json::Value;
use std::collections::HashSet;

pub const PLUGIN_API: u64 = 1;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Role {
    Device,
    /// A declarative input source. The wire spelling is "remote".
    Input,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Plugin<'a> {
    pub id: &'a str,
    pub version: &'a str,
    pub role: Role,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq, thiserror::Error)]
pub enum Incompatible {
    #[error("This plugin predates API 1. Get an API 1 release from its publisher.")]
    MissingApi,
    #[error("Unsupported plugin API. Update the app or choose a plugin built for API 1.")]
    UnsupportedApi,
    #[error("Unknown plugin role. Choose a device or remote package built for API 1.")]
    UnknownRole,
    #[error("Unsupported or missing capability. Choose a package for this plugin type.")]
    Capability,
    #[error("Unsupported permission request. Ask the publisher for an API 1 package.")]
    Permissions,
    #[error("Invalid plugin definition. Check the package with its publisher.")]
    Definition,
    #[error("The Hub and manifest disagree. Refresh this Hub before continuing.")]
    Identity,
    #[error("The Hub has not confirmed compatibility. Check Hub and package versions.")]
    Platform,
    #[error("This remote needs a supported input profile and matching artwork.")]
    InputProfile,
}

pub(crate) fn valid_id(id: &str) -> bool {
    (1..=63).contains(&id.len())
        && id
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'))
}

pub(crate) fn valid_digest(s: &str) -> bool {
    s.len() == 64
        && s.bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

pub(crate) fn valid_version(s: &str) -> bool {
    (1..=64).contains(&s.len())
        && s.as_bytes()[0].is_ascii_digit()
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._+-".contains(&b))
}

fn valid_program(path: &str) -> bool {
    !path.is_empty()
        && path.len() < 128
        && path.split('/').all(|s| {
            !s.is_empty()
                && !s.starts_with('.')
                && s.bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b))
        })
}

fn device(m: &Value) -> bool {
    let def = &m["device_definition"];
    let prefix = format!("PLUGIN:{}:", m["id"].as_str().unwrap_or_default());
    m["entrypoint"].as_str().is_some_and(valid_program)
        && m.get("remote_definition").is_none()
        && def["device_type"].as_str().is_some_and(valid_id)
        && def["default_commands"].as_array().is_some_and(|v| {
            !v.is_empty()
                && v.iter().all(|c| {
                    c["name"].as_str().is_some_and(|s| !s.trim().is_empty())
                        && c["keyCode"]
                            .as_str()
                            .and_then(|k| k.strip_prefix(&prefix))
                            .is_some_and(|s| {
                                !s.trim().is_empty() && !s.chars().any(char::is_control)
                            })
                })
        })
}

fn input(m: &Value) -> bool {
    let def = &m["remote_definition"];
    let mapper = &def["mapper"];
    if m.get("entrypoint").is_some()
        || m.get("device_definition").is_some()
        || m.get("files").is_some()
        || !def["transport"].as_str().is_some_and(valid_id)
        || mapper["version"].as_u64() != Some(1)
        || !mapper["image"].as_str().is_some_and(valid_digest)
    {
        return false;
    }
    let Some(buttons) = def["buttons"]
        .as_object()
        .filter(|b| (1..=64).contains(&b.len()))
    else {
        return false;
    };
    let mut names = HashSet::new();
    for (code, name) in buttons {
        let Some(key) = name.as_str() else {
            return false;
        };
        if code.len() != 2
            || !code
                .bytes()
                .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
            || key.len() > 23
            || !valid_id(key)
            || key.bytes().any(|b| b.is_ascii_uppercase())
            || !names.insert(key)
        {
            return false;
        }
    }
    mapper.get("labels").is_none_or(|labels| {
        labels.as_object().is_some_and(|v| {
            v.iter().all(|(k, label)| {
                names.contains(k.as_str())
                    && label.as_str().is_some_and(|s| {
                        !s.trim().is_empty() && s.len() <= 64 && !s.chars().any(char::is_control)
                    })
            })
        })
    })
}

/// Validate a parsed manifest, independent of host support. No inference from
/// the package ID, display name, executable or presence of a device definition.
pub fn inspect(manifest: &Value) -> Result<Plugin<'_>, Incompatible> {
    use Incompatible::*;
    let m = manifest;
    match m.get("plugin_api") {
        None => return Err(MissingApi),
        Some(n) if n.as_u64() == Some(PLUGIN_API) => {}
        _ => return Err(UnsupportedApi),
    }
    let id = m["id"].as_str().filter(|s| valid_id(s)).ok_or(Definition)?;
    let version = m["version"]
        .as_str()
        .filter(|s| valid_version(s))
        .ok_or(Definition)?;
    // Capabilities describe data direction. API 1 grants no extra privileges.
    if !m["permissions"].as_array().is_some_and(Vec::is_empty) {
        return Err(Permissions);
    }
    let (role, capability, validate): (_, _, fn(&Value) -> bool) = match m["kind"].as_str() {
        Some("device") => (Role::Device, "device.commands", device),
        Some("remote") => (Role::Input, "input.buttons", input),
        _ => return Err(UnknownRole),
    };
    if !matches!(m["capabilities"].as_array().map(Vec::as_slice), Some([c]) if c == capability) {
        return Err(Capability);
    }
    if !validate(m) {
        return Err(Definition);
    }
    Ok(Plugin { id, version, role })
}

#[derive(Clone, Copy, Debug, Eq, PartialEq, thiserror::Error)]
pub enum InventoryError {
    #[error("An authorized administrator connection is required.")]
    Access,
    #[error("The plugin list is unavailable. Reconnect to this Hub.")]
    Unavailable,
    #[error("Invalid or repeated plugin ID. Refresh the Hub inventory.")]
    Identity,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Access {
    Administrator,
    Restricted,
    Unknown,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum State {
    Running,
    Disabled,
    Stopped,
    Inactive,
    Unknown,
}

fn state(row: &Value) -> State {
    match (
        row["enabled"].as_bool(),
        row["running"].as_bool(),
        row["stopped"].as_bool(),
    ) {
        (Some(true), Some(true), Some(false)) => State::Running,
        (Some(false), Some(false), _) => State::Disabled,
        (Some(true), Some(false), Some(true)) => State::Stopped,
        (Some(true), Some(false), Some(false)) => State::Inactive,
        _ => State::Unknown,
    }
}

/// Keep the observed lifecycle even for incompatible packages. Never silently
/// hide, stop or reclassify an old installation.
#[derive(Debug, Eq, PartialEq)]
pub struct Review<'a> {
    pub id: &'a str,
    pub state: State,
    pub support: Result<Plugin<'a>, Incompatible>,
}

/// Review a current GET /api/plugins response. Access comes from the host's
/// current authorized connection. The caller must discard the whole snapshot
/// on Hub, connection or account change. The input check belongs to the host:
/// compare the exact manifest against independently supported profiles and
/// checked artwork. With no registry, supply |_| false.
pub fn review<'a>(
    access: Access,
    response: &'a Value,
    supports_input: impl Fn(&Value) -> bool,
) -> Result<Vec<Review<'a>>, InventoryError> {
    if access != Access::Administrator {
        return Err(InventoryError::Access);
    }
    let rows = response["plugins"]
        .as_array()
        .filter(|_| response["ok"] == true)
        .ok_or(InventoryError::Unavailable)?;
    let mut seen = HashSet::new();
    let mut reviews = Vec::with_capacity(rows.len());
    for row in rows {
        let id = row["id"]
            .as_str()
            .filter(|s| valid_id(s) && seen.insert(*s))
            .ok_or(InventoryError::Identity)?;
        let manifest = &row["manifest"];
        let support = inspect(manifest).and_then(|plugin| {
            if id != plugin.id || row["version"].as_str() != Some(plugin.version) {
                return Err(Incompatible::Identity);
            }
            if row["compatible"] != true {
                return Err(Incompatible::Platform);
            }
            if plugin.role == Role::Input && !supports_input(manifest) {
                return Err(Incompatible::InputProfile);
            }
            Ok(plugin)
        });
        reviews.push(Review {
            id,
            state: state(row),
            support,
        });
    }
    Ok(reviews)
}
