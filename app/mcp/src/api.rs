//! Closed set of Harmony-NG operations. No agent-supplied hosts, paths or request bodies.
//!
//! Every answer is projected field by field: configuration, logs, URLs, raw errors, tokens,
//! account names, radio and Bluetooth addresses, command codes and pairing codes are never
//! forwarded.
use crate::{
    error::{Code, Reply, ToolError},
    identity::{Finder, Identity},
    policy::Hub,
};
use serde_json::{json, Value};
use std::{
    net::{Ipv4Addr, SocketAddrV4},
    time::Duration,
};

/// The port of the Hub's HTTP API (`docs/API.md`).
pub const API_PORT: u16 = 8089;
/// `devices.json` may reach 1 MB (`configMaxBytes`); leave room for the JSON around it.
const MAX_BODY: u64 = 4 * 1024 * 1024;

pub enum Operation<'a> {
    Status,
    Activities,
    Devices,
    Plugins,
    Remotes,
    Start(&'a str),
    PowerOff,
}

impl Operation<'_> {
    fn is_control(&self) -> bool {
        matches!(self, Operation::Start(_) | Operation::PowerOff)
    }
}

pub trait Api {
    /// A read. Implementations may retry a failed connection.
    fn get(&self, path: &'static str) -> Reply;
    /// A command. Never retried: a lost answer is reported as uncertain.
    fn post(&self, path: &'static str, body: Value) -> Reply;
}

/// How patient the client is. The Hub answers most routes within a few
/// hundred milliseconds; an activity start answers before its commands run.
#[derive(Debug, Clone)]
pub struct Timing {
    pub connect: Duration,
    pub request: Duration,
    /// Delays before the second and later attempts of a read.
    pub read_retries: Vec<Duration>,
}

impl Default for Timing {
    fn default() -> Self {
        Self {
            connect: Duration::from_secs(3),
            request: Duration::from_secs(8),
            read_retries: vec![Duration::from_millis(300), Duration::from_millis(1000)],
        }
    }
}

/// Everything a call needs besides the Hub entry. Shared by every session.
pub struct Context {
    pub port: u16,
    pub timing: Timing,
    pub identity: Identity,
    pub finder: Box<dyn Finder>,
}

pub struct Lan {
    base: String,
    token: Option<String>,
    agent: ureq::Agent,
    retries: Vec<Duration>,
}

enum Sent {
    /// The request never reached the Hub.
    NotSent(ToolError),
    /// The request may have reached the Hub.
    Maybe(ToolError),
}

impl Lan {
    pub fn new(addr: SocketAddrV4, token: Option<String>, timing: &Timing) -> Self {
        let agent: ureq::Agent = ureq::Agent::config_builder()
            // A Hub token must never go to a proxy or follow a redirect elsewhere.
            .proxy(None)
            .max_redirects(0)
            .max_redirects_will_error(false)
            .http_status_as_error(false)
            .timeout_connect(Some(timing.connect))
            .timeout_global(Some(timing.request))
            .user_agent(concat!("hng-mcp/", env!("CARGO_PKG_VERSION")))
            .build()
            .into();
        Self {
            base: format!("http://{addr}"),
            token,
            agent,
            retries: timing.read_retries.clone(),
        }
    }

    fn send(&self, path: &str, body: Option<&Value>) -> Result<Value, Sent> {
        let url = format!("{}{}", self.base, path);
        let auth = self.token.as_ref().map(|t| format!("Bearer {t}"));
        let result = match body {
            None => {
                let mut req = self.agent.get(&url).header("Accept", "application/json");
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
            }
            Some(b) => {
                let mut req = self
                    .agent
                    .post(&url)
                    .header("Accept", "application/json")
                    .header("Content-Type", "application/json");
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.send(b.to_string())
            }
        };
        let mut response = result.map_err(transport_error)?;
        let status = response.status().as_u16();
        let bytes = response
            .body_mut()
            .with_config()
            .limit(MAX_BODY)
            .read_to_vec()
            .map_err(|e| match e {
                ureq::Error::BodyExceedsLimit(_) => Sent::Maybe(invalid()),
                other => match transport_error(other) {
                    Sent::NotSent(e) | Sent::Maybe(e) => Sent::Maybe(e),
                },
            })?;
        status_reply(status, &bytes, self.token.is_some()).map_err(Sent::Maybe)
    }
}

impl Api for Lan {
    fn get(&self, path: &'static str) -> Reply {
        let mut delays = self.retries.iter();
        loop {
            let err = match self.send(path, None) {
                Ok(v) => return Ok(v),
                Err(Sent::NotSent(e) | Sent::Maybe(e)) => e,
            };
            // A read changes nothing on the Hub, so a dropped connection, a
            // timeout or a restarting daemon can be tried again.
            match (err.code.retryable(), delays.next()) {
                (true, Some(delay)) if err.code != Code::Busy => std::thread::sleep(*delay),
                _ => return Err(err),
            }
        }
    }

    fn post(&self, path: &'static str, body: Value) -> Reply {
        self.send(path, Some(&body)).map_err(|sent| match sent {
            Sent::NotSent(e) => {
                ToolError::new(e.code, format!("{} No command was sent.", e.message))
            }
            // An unknown activity, or a transition the Hub could not build.
            Sent::Maybe(e) if e.code == Code::HubError => e.final_answer(),
            Sent::Maybe(e)
                if matches!(
                    e.code,
                    Code::Busy | Code::AuthRequired | Code::Forbidden | Code::NotFound
                ) =>
            {
                e
            }
            Sent::Maybe(_) => ToolError::new(
                Code::Uncertain,
                "The command may or may not have run. Read harmony_status before sending another.",
            ),
        })
    }
}

fn transport_error(e: ureq::Error) -> Sent {
    use std::io::ErrorKind::*;
    let unreachable = || {
        ToolError::new(
            Code::Unreachable,
            "Hub unreachable. Check that it is powered, on Wi-Fi and at the configured address.",
        )
    };
    let timeout = || {
        ToolError::new(
            Code::Timeout,
            "The Hub did not answer in time. It may be busy or restarting.",
        )
    };
    match e {
        ureq::Error::ConnectionFailed | ureq::Error::HostNotFound => Sent::NotSent(unreachable()),
        ureq::Error::Io(io) => match io.kind() {
            ConnectionRefused | HostUnreachable | NetworkUnreachable | AddrNotAvailable => {
                Sent::NotSent(unreachable())
            }
            TimedOut | WouldBlock => Sent::Maybe(timeout()),
            _ => Sent::Maybe(unreachable()),
        },
        ureq::Error::Timeout(t) => {
            if matches!(t, ureq::Timeout::Connect | ureq::Timeout::Resolve) {
                Sent::NotSent(timeout())
            } else {
                Sent::Maybe(timeout())
            }
        }
        _ => Sent::Maybe(invalid()),
    }
}

fn invalid() -> ToolError {
    ToolError::new(
        Code::InvalidResponse,
        "Unexpected Hub response. Check that the Hub runs a current Harmony-NG release.",
    )
}

pub(crate) fn status_reply(status: u16, body: &[u8], token_sent: bool) -> Reply {
    match status {
        200..=299 => serde_json::from_slice(body).map_err(|_| invalid()),
        401 if token_sent => Err(ToolError::new(
            Code::AuthRequired,
            "The Hub refused the configured token (expired, deleted, or authentication was reset). The owner can create a new one on the Hub. Never ask for it in chat.",
        )),
        401 => Err(ToolError::new(
            Code::AuthRequired,
            "This Hub requires authentication. The owner can set token_env for it in the local config. Never ask for a token in chat.",
        )),
        403 => Err(ToolError::new(
            Code::Forbidden,
            "The token's role cannot use this route. Plugin and remote data need an admin token.",
        )),
        404 => Err(ToolError::new(
            Code::NotFound,
            "This Hub's firmware does not offer this route. Update Harmony-NG on the Hub.",
        )),
        409 => Err(ToolError::new(
            Code::Busy,
            "The Hub is busy with another operation. Try again shortly.",
        )),
        _ => Err(ToolError::new(
            Code::HubError,
            "The Hub reported an error. Check it in the Harmony-NG app.",
        )
        .with_detail(json!({"status": status}))),
    }
}

/// The battery block of a remote, or null while it is the placeholder the Hub sends before the
/// remote's first report (docs/API.md 7.1). `reported_at` alone does not tell: it is also null
/// for a real report while the Hub's clock is not set.
fn reported_battery(battery: &Value) -> &Value {
    if battery["reported_at"].is_null() && battery["voltage_mv"] == 0 {
        &Value::Null
    } else {
        battery
    }
}

/// Runs one operation against the Hub at its configured address.
pub fn run(ctx: &Context, hub: &Hub, op: Operation<'_>) -> Reply {
    authorize(hub, &op)?;
    let token = match hub.token() {
        None => None,
        Some(Err(())) => {
            return Err(ToolError::new(
                Code::TokenMissing,
                "The token variable for this Hub is missing or malformed in the server's environment. The owner sets it where the client starts the server.",
            ))
        }
        Some(Ok(token)) => {
            // Do not send a bearer credential blindly to an old DHCP lease.
            if hub.confirm_by_mdns {
                ctx.identity.confirm(hub, ctx.finder.as_ref())?;
            }
            Some(token)
        }
    };
    let lan = Lan::new(SocketAddrV4::new(hub.address, ctx.port), token, &ctx.timing);
    let result = execute(hub, &lan, op);
    if let Err(e) = &result {
        if matches!(
            e.code,
            Code::IdentityMismatch | Code::Unreachable | Code::Timeout | Code::AuthRequired
        ) {
            ctx.identity.forget(hub);
        }
        if matches!(
            e.code,
            Code::Unreachable | Code::Timeout | Code::IdentityMismatch
        ) {
            return Err(moved_hint(ctx, hub, e.clone()));
        }
    }
    result
}

/// After a failure, look for the Hub's own mDNS record: a Hub that got a
/// new DHCP lease is reported with its new address so the owner can
/// update the config. The server never follows it by itself.
fn moved_hint(ctx: &Context, hub: &Hub, err: ToolError) -> ToolError {
    let Ok(seen) = ctx.finder.find() else {
        return err;
    };
    let elsewhere: Vec<Ipv4Addr> = seen
        .iter()
        .filter(|s| s.unit_id.as_deref().is_some_and(|id| hub.matches_unit(id)))
        .flat_map(|s| s.addresses.iter().copied())
        .filter(|a| *a != hub.address && a.is_private())
        .collect();
    if elsewhere.is_empty() {
        return err;
    }
    ToolError::new(
        err.code,
        format!(
            "{} The Hub advertises itself at another address. The owner should confirm it and update the address in the local config.",
            err.message
        ),
    )
    .with_detail(json!({"advertised_addresses": elsewhere}))
}

fn authorize(hub: &Hub, op: &Operation<'_>) -> Result<(), ToolError> {
    match op {
        Operation::Start(id) if !hub.activities.contains(*id) => Err(ToolError::new(
            Code::NotApproved,
            "The owner has not approved this activity for this Hub.",
        )),
        Operation::PowerOff if !hub.power_off => Err(ToolError::new(
            Code::NotApproved,
            "The owner has not approved power off for this Hub.",
        )),
        _ => Ok(()),
    }
}

/// Text from the Hub, with control characters removed and a length cap:
/// names are user data and may carry anything.
fn text(v: &Value) -> Option<String> {
    v.as_str()
        .map(|s| s.chars().filter(|c| !c.is_control()).take(96).collect())
}
/// An id the Hub may send as a string or a number.
fn id(v: &Value) -> Option<String> {
    match v {
        Value::Number(n) => Some(n.to_string()),
        _ => text(v),
    }
}
fn rows<'a>(v: &'a Value, field: &str) -> Result<&'a [Value], ToolError> {
    v[field].as_array().map(Vec::as_slice).ok_or_else(invalid)
}

pub(crate) fn execute(hub: &Hub, api: &impl Api, op: Operation<'_>) -> Reply {
    authorize(hub, &op)?;
    let status = api.get("/api/status")?;
    if !status["hub_id"]
        .as_str()
        .is_some_and(|id| hub.matches_unit(id))
    {
        return Err(ToolError::new(
            Code::IdentityMismatch,
            "The device at this address is not the configured Hub. Only its status was read, and nothing else was sent or returned. The owner should check the address and unit_id.",
        ));
    }
    match op {
        Operation::Status => Ok(json!({
            "verified": true,
            "name": text(&status["hub_name"]),
            "version": text(&status["version"]),
            "api_version": status["api_version"].as_u64(),
            "activity": id(&status["activity"]),
            "state": status["state"].as_u64(),
            "busy": status["busy"].as_bool(),
            "updating": status["updating"].as_bool(),
            "update_state": text(&status["update_state"]),
            "free_kb": status["free_kb"].as_u64(),
            "total_kb": status["total_kb"].as_u64(),
            "uptime_sec": status["uptime_sec"].as_u64(),
            "auth_enabled": status["auth_enabled"].as_bool(),
            "role": text(&status["role"]),
            "mqtt_connected": status.pointer("/mqtt/connected").and_then(Value::as_bool),
            "capabilities": status["capabilities"].as_array().map(|c| c.iter().take(64).filter_map(|v| text(v).filter(|s| s.len() <= 32)).collect::<Vec<_>>()),
        })),
        Operation::Activities => {
            let v = api.get("/api/activities")?;
            let activities = rows(&v, "activities")?
                .iter()
                .take(256)
                .map(|a| {
                    let aid = id(&a["id"]);
                    json!({
                        "id": aid,
                        "name": text(&a["name"]),
                        "approved_for_start": aid.as_ref().is_some_and(|s| hub.activities.contains(s)),
                    })
                })
                .collect::<Vec<_>>();
            Ok(json!({
                "current": id(&v["currentId"]),
                "state": v["state"].as_u64(),
                "power_off_approved": hub.power_off,
                "activities": activities,
            }))
        }
        Operation::Devices => {
            let v = api.get("/api/inventory")?;
            let devices = rows(&v, "devices")?
                .iter()
                .take(512)
                .map(|d| {
                    json!({
                        "id": id(&d["id"]), "name": text(&d["name"]), "type": text(&d["type"]),
                        "manufacturer": text(&d["manufacturer"]), "model": text(&d["model"]),
                        "plugin": text(&d["plugin"]),
                        "command_count": d["commands"].as_array().map(Vec::len),
                        "inputs": d["inputs"].as_array().map(|i| i.iter().take(64).filter_map(|x| text(&x["name"])).collect::<Vec<_>>()),
                    })
                })
                .collect::<Vec<_>>();
            Ok(json!({"devices": devices}))
        }
        Operation::Plugins => {
            let v = api.get("/api/plugins")?;
            let plugins = rows(&v, "plugins")?
                .iter()
                .take(128)
                .map(|p| {
                    json!({
                        "id": text(&p["id"]), "name": text(&p["name"]), "version": text(&p["version"]),
                        "enabled": p["enabled"].as_bool(), "running": p["running"].as_bool(),
                        "stopped": p["stopped"].as_bool(), "restarts": p["restarts"].as_u64(),
                        "size_bytes": p["size_bytes"].as_u64(),
                    })
                })
                .collect::<Vec<_>>();
            Ok(json!({
                "plugins": plugins,
                "free_bytes": v.pointer("/storage/free_bytes").and_then(Value::as_u64),
                "total_bytes": v.pointer("/storage/total_bytes").and_then(Value::as_u64),
            }))
        }
        Operation::Remotes => {
            let rf = api.get("/api/rf/status")?;
            let slots = rf["slots"]
                .as_array()
                .map(|s| {
                    s.iter()
                        .take(16)
                        // An empty slot reports model "unknown" and battery 0: leave it out.
                        .filter(|r| {
                            r["active"] == true
                                || !matches!(r["model"].as_str(), None | Some("" | "unknown"))
                        })
                        .map(|r| {
                            let battery = reported_battery(&r["battery"]);
                            json!({
                                "slot": r["slot"].as_u64(),
                                "model": text(&r["model_name"]).or_else(|| text(&r["model"])),
                                "active": r["active"].as_bool(),
                                "in_sync": r["in_sync"].as_bool(),
                                "software": text(&r["sw_version"]),
                                "battery_percent": battery["percent"].as_u64(),
                                "charging": battery["charging"].as_bool(),
                                "update_available": r["ota_available"].as_bool(),
                            })
                        })
                        .collect::<Vec<_>>()
                })
                .unwrap_or_default();
            // Bluetooth is optional: a Hub with hub_btstack stopped still has RF remotes.
            let bt = api.get("/api/bt-status").ok().map(|b| {
                json!({
                    "running": b["running"].as_bool(),
                    "connected": b["connected"].as_bool(),
                    "pairing": b["pairing"].as_bool(),
                    "known_hosts": b["hosts"].as_array().map(Vec::len),
                })
            });
            Ok(json!({
                "rf_running": rf["running"].as_bool(),
                "remotes": slots,
                "bluetooth": bt,
            }))
        }
        Operation::Start(_) | Operation::PowerOff => control(api, &status, op),
    }
}

fn busy() -> ToolError {
    ToolError::new(
        Code::Busy,
        "An activity change or update is running, or the state is unknown. No command was sent.",
    )
}

fn control(api: &impl Api, status: &Value, op: Operation<'_>) -> Reply {
    debug_assert!(op.is_control());
    if status["updating"] != false || status["busy"] != false {
        return Err(busy());
    }
    let current = api.get("/api/activity")?;
    let now = id(&current["activity"]);
    if now.is_none()
        || current["busy"] != false
        || current["sending"] != false
        || !current["queued"].is_null()
    {
        return Err(busy());
    }
    let (route, body) = match op {
        Operation::Start(target) => {
            let list = api.get("/api/activities")?;
            if !rows(&list, "activities")?
                .iter()
                .any(|a| id(&a["id"]).as_deref() == Some(target))
            {
                return Err(ToolError::new(
                    Code::NotFound,
                    "The approved activity is no longer on the Hub. The owner should review the grants.",
                ));
            }
            if now.as_deref() == Some(target) {
                return Ok(json!({"sent": false, "already_active": true}));
            }
            ("/api/activity", json!({"activity": target}))
        }
        Operation::PowerOff => {
            if now.as_deref() == Some("-1") {
                return Ok(json!({"sent": false, "already_off": true}));
            }
            ("/api/poweroff", json!({}))
        }
        _ => unreachable!(),
    };
    let response = api.post(route, body)?;
    if response["success"] != true {
        return Err(ToolError::new(
            Code::Uncertain,
            "The Hub did not confirm the command. Read harmony_status before retrying.",
        ));
    }
    Ok(json!({"sent": true, "state": text(&response["state"])}))
}
