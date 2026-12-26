//! Closed set of Harmony-NG operations. No agent-supplied hosts, paths or arbitrary bodies.
//!
//! Every answer is projected field by field: configuration secrets, tokens, passwords,
//! Wi-Fi PSKs, account names, MAC/radio/Bluetooth addresses, command hex codes and pairing
//! codes are never forwarded.
use crate::{
    error::{Code, Reply, ToolError},
    identity::{Finder, Identity},
    policy::{valid_device_id, Hub},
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
/// Hub limit for a single remote slot mapping JSON body (`docs/API.md` 7.6).
const MAX_MAPPING_BYTES: usize = 262_144;

/// Owned description of a single Harmony-NG operation across all three tiers.
#[derive(Debug, Clone)]
pub enum Operation {
    // Tier 1: Read & Diagnostics
    Status,
    Activities,
    ActivityDetails {
        activity_id: String,
        slot: Option<u8>,
    },
    Devices,
    DeviceCommands {
        device_id: String,
    },
    Plugins {
        include_marketplace: bool,
    },
    Remotes,
    RemoteMapping {
        slot: u8,
        activity_id: Option<String>,
    },
    SleepTimer,
    Health,
    Logs {
        source: String,
        max_lines: usize,
    },
    RemoteConfig {
        slot: u8,
        include_direct_buttons: bool,
    },
    BtRemoteMapping,
    VirtualRemoteLayout,
    BackupSummary,

    // Tier 2: Day-to-Day Controls (`--enable-controls` + per-Hub grant)
    Start {
        activity_id: Option<String>,
        activity_name: Option<String>,
        dry_run: bool,
    },
    PowerOff {
        dry_run: bool,
    },
    SendCommand {
        device_id: String,
        command: String,
        command_id: Option<String>,
        transport: Option<String>,
        plugin: Option<String>,
        action: String,
        value: Option<Value>,
        wait: Option<u64>,
        dry_run: bool,
    },
    ActivityKey {
        slot: u8,
        button: String,
        action: String,
        dry_run: bool,
    },
    DevicePower {
        device_id: String,
        power: String,
        dry_run: bool,
    },
    Favorite {
        slot: u8,
        label: String,
        dry_run: bool,
    },
    SleepTimerSet {
        minutes: u16,
        activity_id: Option<String>,
        dry_run: bool,
    },
    ActivityHelp {
        activity_id: Option<String>,
        answer_device_id: Option<String>,
        device_is_on: Option<bool>,
        dry_run: bool,
    },
    ActivityCancel {
        dry_run: bool,
    },
    RemoteSync {
        action: String,
        slot: Option<u8>,
        dry_run: bool,
    },
    SetLed {
        mode: String,
        dry_run: bool,
    },
    SetRfLayer {
        slot: u8,
        on: bool,
        name: Option<String>,
        dry_run: bool,
    },
    RemoteSleep {
        slot: u8,
        dry_run: bool,
    },
    ActivityTestSequence {
        steps: Vec<Value>,
        dry_run: bool,
    },

    // Tier 3: Authoring & Maintenance (`--enable-admin` + `hub.admin`)
    SaveActivity {
        payload: Value,
        dry_run: bool,
    },
    DeleteActivity {
        activity_id: String,
        dry_run: bool,
    },
    SaveDevice {
        payload: Value,
        dry_run: bool,
    },
    DeleteDevice {
        device_id: String,
        dry_run: bool,
    },
    SaveCommand {
        payload: Value,
        dry_run: bool,
    },
    DeleteCommand {
        device_id: String,
        name: String,
        command_id: Option<String>,
        dry_run: bool,
    },
    SaveRemoteMapping {
        slot: u8,
        mapping: Option<Value>,
        copy_from_slot: Option<u8>,
        copy_settings: bool,
        dry_run: bool,
    },
    PluginManage {
        action: String,
        id: Option<String>,
        dry_run: bool,
    },
    UpdateCheck {
        dry_run: bool,
    },
    SaveRemoteConfig {
        slot: u8,
        settings: Option<Value>,
        direct_buttons: Option<Value>,
        dry_run: bool,
    },
    SaveBtRemoteMapping {
        mapping: Value,
        dry_run: bool,
    },
    SaveVirtualRemoteLayout {
        layouts: Value,
        dry_run: bool,
    },
    CommandsBatch {
        device_id: String,
        commands: Vec<Value>,
        dry_run: bool,
    },
}

impl Operation {
    pub fn tier(&self) -> Option<&'static str> {
        match self {
            Operation::Status
            | Operation::Activities
            | Operation::ActivityDetails { .. }
            | Operation::Devices
            | Operation::DeviceCommands { .. }
            | Operation::Plugins { .. }
            | Operation::Remotes
            | Operation::RemoteMapping { .. }
            | Operation::SleepTimer
            | Operation::Health
            | Operation::Logs { .. }
            | Operation::RemoteConfig { .. }
            | Operation::BtRemoteMapping
            | Operation::VirtualRemoteLayout
            | Operation::BackupSummary => None,
            Operation::Start { .. }
            | Operation::PowerOff { .. }
            | Operation::SendCommand { .. }
            | Operation::ActivityKey { .. }
            | Operation::DevicePower { .. }
            | Operation::Favorite { .. }
            | Operation::SleepTimerSet { .. }
            | Operation::ActivityHelp { .. }
            | Operation::ActivityCancel { .. }
            | Operation::RemoteSync { .. }
            | Operation::SetLed { .. }
            | Operation::SetRfLayer { .. }
            | Operation::RemoteSleep { .. }
            | Operation::ActivityTestSequence { .. } => Some("control"),
            Operation::SaveActivity { .. }
            | Operation::DeleteActivity { .. }
            | Operation::SaveDevice { .. }
            | Operation::DeleteDevice { .. }
            | Operation::SaveCommand { .. }
            | Operation::DeleteCommand { .. }
            | Operation::SaveRemoteMapping { .. }
            | Operation::PluginManage { .. }
            | Operation::UpdateCheck { .. }
            | Operation::SaveRemoteConfig { .. }
            | Operation::SaveBtRemoteMapping { .. }
            | Operation::SaveVirtualRemoteLayout { .. }
            | Operation::CommandsBatch { .. } => Some("admin"),
        }
    }
}

pub trait Api {
    /// A read. Implementations may retry a failed connection.
    fn get(&self, path: &str) -> Reply;
    /// A mutating command. Never retried: a lost answer is reported as uncertain.
    fn post(&self, path: &str, body: Value) -> Reply;
    /// A DELETE request. Never retried: a lost answer is reported as uncertain.
    fn delete(&self, path: &str) -> Reply;
}

/// How patient the client is. The Hub answers most routes within a few
/// hundred milliseconds; an activity start answers before its commands run.
/// `long_wait` has the routes that answer only once a longer job is done.
#[derive(Debug, Clone)]
pub struct Timing {
    pub connect: Duration,
    pub request: Duration,
    /// Delays before the second and later attempts of a read.
    pub read_retries: Vec<Duration>,
}

/// How long to wait for a route that answers only when its work is done; `None` for the others.
fn long_wait(path: &str, body: &Value) -> Option<Duration> {
    let secs = match path {
        // The Hub downloads for up to 120 s, then unpacks.
        "/api/plugins/install" | "/api/plugins/pull" => 130,
        // The Hub sends the steps first: up to 23 s each (delay, gap between devices, hold). It
        // starts none after 300 s.
        "/api/activity-test-sequence" => {
            12 + (body["steps"].as_array().map_or(0, Vec::len) as u64 * 23).min(323)
        }
        _ => return None,
    };
    Some(Duration::from_secs(secs))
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

enum Method<'a> {
    Get,
    Post(&'a Value),
    Delete,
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

    fn send(&self, path: &str, method: Method<'_>) -> Result<Value, Sent> {
        let url = format!("{}{}", self.base, path);
        let auth = self.token.as_ref().map(|t| format!("Bearer {t}"));
        let result = match method {
            Method::Get => {
                let mut req = self.agent.get(&url).header("Accept", "application/json");
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
            }
            Method::Post(b) => {
                let mut req = self
                    .agent
                    .post(&url)
                    .header("Accept", "application/json")
                    .header("Content-Type", "application/json");
                if let Some(wait) = long_wait(path, b) {
                    req = req.config().timeout_global(Some(wait)).build();
                }
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.send(b.to_string())
            }
            Method::Delete => {
                let mut req = self.agent.delete(&url).header("Accept", "application/json");
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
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

    fn map_write_err(sent: Sent) -> ToolError {
        match sent {
            Sent::NotSent(e) => {
                ToolError::new(e.code, format!("{} No command was sent.", e.message))
            }
            Sent::Maybe(e) if e.code == Code::HubError => e.final_answer(),
            Sent::Maybe(e)
                if matches!(
                    e.code,
                    Code::Busy
                        | Code::Conflict
                        | Code::AuthRequired
                        | Code::Forbidden
                        | Code::NotFound
                        | Code::InvalidInput
                ) =>
            {
                e
            }
            Sent::Maybe(_) => ToolError::new(
                Code::Uncertain,
                "The command may or may not have run. Read harmony_status before sending another.",
            ),
        }
    }
}

impl Api for Lan {
    fn get(&self, path: &str) -> Reply {
        let mut delays = self.retries.iter();
        loop {
            let err = match self.send(path, Method::Get) {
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

    fn post(&self, path: &str, body: Value) -> Reply {
        self.send(path, Method::Post(&body))
            .map_err(Self::map_write_err)
    }

    fn delete(&self, path: &str) -> Reply {
        self.send(path, Method::Delete).map_err(Self::map_write_err)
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

fn invalid_input(msg: impl Into<String>) -> ToolError {
    ToolError::new(Code::InvalidInput, msg)
}

fn safe_conflict_detail(body: &[u8]) -> Option<Value> {
    let v: Value = serde_json::from_slice(body).ok()?;
    let mut detail = serde_json::Map::new();
    detail.insert("status".into(), json!(409));
    if let Some(reason) = v["reason"].as_str().and_then(|s| safe_token(s, 48)) {
        detail.insert("reason".into(), json!(reason));
    }
    if let Some(err) = v["error"].as_str() {
        let clean = redact_secrets(err);
        let clipped: String = clean
            .chars()
            .filter(|c| !c.is_control())
            .take(120)
            .collect();
        if !clipped.is_empty() {
            detail.insert("message".into(), json!(clipped));
        }
    }
    Some(Value::Object(detail))
}

fn safe_token(s: &str, max_len: usize) -> Option<String> {
    if !s.is_empty()
        && s.len() <= max_len
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
    {
        Some(s.to_string())
    } else {
        None
    }
}

pub(crate) fn status_reply(status: u16, body: &[u8], token_sent: bool) -> Reply {
    match status {
        200..=299 => serde_json::from_slice(body).map_err(|_| invalid()),
        400 => Err(ToolError::new(
            Code::InvalidInput,
            "The Hub rejected the request parameters.",
        )
        .with_detail(json!({"status": 400}))),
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
            "The token's role cannot use this route. Plugin, remote and admin routes need an admin token.",
        )),
        404 => Err(ToolError::new(
            Code::NotFound,
            "This Hub's firmware does not offer this route or the requested item was not found.",
        )),
        409 => {
            let mut err = ToolError::new(
                Code::Conflict,
                "The Hub refused the request because of a state conflict (for example busy, unbound key, no running activity, or item in use).",
            );
            if let Some(detail) = safe_conflict_detail(body) {
                err = err.with_detail(detail);
            }
            Err(err)
        }
        413 => Err(ToolError::new(
            Code::InvalidInput,
            "The payload exceeds the Hub's storage size limit.",
        )
        .with_detail(json!({"status": 413}))),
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
pub fn run(ctx: &Context, hub: &Hub, op: Operation) -> Reply {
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

fn not_approved(what: &str) -> ToolError {
    ToolError::new(
        Code::NotApproved,
        format!("The owner has not approved {what} for this Hub."),
    )
}

pub(crate) fn authorize(hub: &Hub, op: &Operation) -> Result<(), ToolError> {
    match op {
        Operation::Start {
            activity_id: Some(aid),
            ..
        } if !hub.can_start_activity(aid) => Err(not_approved("starting this activity")),
        Operation::Start {
            activity_id: None, ..
        } if !hub.daily_controls && hub.activities.is_empty() => {
            Err(not_approved("starting activities"))
        }
        Operation::PowerOff { .. } if !hub.can_power_off() => Err(not_approved("power off")),
        Operation::SendCommand { device_id, .. } if !hub.can_send_command(device_id) => {
            Err(not_approved("sending commands to this device"))
        }
        Operation::ActivityKey { .. }
        | Operation::Favorite { .. }
        | Operation::SetRfLayer { .. }
            if !hub.can_activity_key() =>
        {
            Err(not_approved("remote keys, layers, or favorites"))
        }
        Operation::DevicePower { device_id, .. } if !hub.can_device_power(device_id) => {
            Err(not_approved("powering this device"))
        }
        Operation::ActivityTestSequence { steps, .. } => {
            if !hub.commands && !hub.daily_controls {
                return Err(not_approved("running test sequences"));
            }
            for step in steps {
                if let Some(did) = step
                    .get("deviceId")
                    .or_else(|| step.get("device_id"))
                    .and_then(id)
                {
                    if !hub.can_send_command(&did) {
                        return Err(not_approved(
                            "sending commands to a device in this sequence",
                        ));
                    }
                }
            }
            Ok(())
        }
        Operation::SleepTimerSet { .. } if !hub.can_sleep_timer() => {
            Err(not_approved("setting the sleep timer"))
        }
        Operation::ActivityHelp { .. }
        | Operation::ActivityCancel { .. }
        | Operation::RemoteSync { .. }
        | Operation::RemoteSleep { .. }
            if !hub.can_remote_sync() =>
        {
            Err(not_approved("sync, sleep, help, or cancel controls"))
        }
        Operation::SetLed { .. } if !hub.can_set_led() => Err(not_approved("changing the Hub LED")),
        Operation::SaveActivity { .. }
        | Operation::DeleteActivity { .. }
        | Operation::SaveDevice { .. }
        | Operation::DeleteDevice { .. }
        | Operation::SaveCommand { .. }
        | Operation::DeleteCommand { .. }
        | Operation::SaveRemoteMapping { .. }
        | Operation::PluginManage { .. }
        | Operation::UpdateCheck { .. }
        | Operation::SaveRemoteConfig { .. }
        | Operation::SaveBtRemoteMapping { .. }
        | Operation::SaveVirtualRemoteLayout { .. }
        | Operation::CommandsBatch { .. }
            if !hub.can_admin() =>
        {
            Err(not_approved("admin authoring or maintenance"))
        }
        _ => Ok(()),
    }
}

/// Text from the Hub, with control characters removed and a length cap:
/// names are user data and may carry anything.
fn text(v: &Value) -> Option<String> {
    v.as_str()
        .map(|s| s.chars().filter(|c| !c.is_control()).take(96).collect())
}

fn text_cap(v: &Value, cap: usize) -> Option<String> {
    v.as_str()
        .map(|s| s.chars().filter(|c| !c.is_control()).take(cap).collect())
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

fn valid_slot(slot: u8) -> Result<u8, ToolError> {
    if (1..=6).contains(&slot) {
        Ok(slot)
    } else {
        Err(invalid_input("slot must be between 1 and 6."))
    }
}

fn valid_key_name(name: &str) -> Result<(), ToolError> {
    if !name.is_empty()
        && name.len() <= 63
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
    {
        Ok(())
    } else {
        Err(invalid_input(
            "button must be 1 to 63 characters of A-Z, a-z, 0-9, _ or -.",
        ))
    }
}

fn valid_key_action(action: &str) -> Result<&'static str, ToolError> {
    match action {
        "tap" => Ok("tap"),
        "press" | "down" => Ok("press"),
        "hold" | "repeat" => Ok("hold"),
        "release" | "up" => Ok("release"),
        _ => Err(invalid_input("action must be tap, press, hold or release.")),
    }
}

fn valid_sha256(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit())
}

/// Masks common secret patterns (`Bearer ...`, `Authorization: ...`, `token=...`,
/// `password=...`, `psk=...`, `secret=...`) in diagnostic log lines or error strings.
pub fn redact_secrets(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for (idx, line) in input.split('\n').enumerate() {
        if idx > 0 {
            out.push('\n');
        }
        out.push_str(&redact_line(line));
    }
    out
}

fn redact_line(line: &str) -> String {
    let lower = line.to_ascii_lowercase();
    let mut out = String::with_capacity(line.len());
    let mut pos = 0usize;
    let bytes = line.as_bytes();
    while pos < bytes.len() {
        let rest_lower = &lower[pos..];
        let mut matched: Option<(usize, &str)> = None;
        for (prefix, replacement) in [
            ("authorization:", "Authorization: [REDACTED]"),
            ("bearer ", "Bearer [REDACTED]"),
            ("password=", "password=[REDACTED]"),
            ("password\":", "password\":\"[REDACTED]\""),
            ("token=", "token=[REDACTED]"),
            ("token\":", "token\":\"[REDACTED]\""),
            ("psk=", "psk=[REDACTED]"),
            ("secret=", "secret=[REDACTED]"),
        ] {
            if rest_lower.starts_with(prefix) {
                matched = Some((prefix.len(), replacement));
                break;
            }
        }
        if let Some((plen, replacement)) = matched {
            out.push_str(replacement);
            pos += plen;
            // Skip quoted JSON value or whitespace-delimited value
            if replacement.ends_with('"') {
                while pos < bytes.len() && bytes[pos].is_ascii_whitespace() {
                    pos += 1;
                }
                if pos < bytes.len() && bytes[pos] == b'"' {
                    pos += 1;
                    while pos < bytes.len() && bytes[pos] != b'"' {
                        if bytes[pos] == b'\\' && pos + 1 < bytes.len() {
                            pos += 2;
                        } else {
                            pos += 1;
                        }
                    }
                    if pos < bytes.len() {
                        pos += 1;
                    }
                }
            } else if replacement.starts_with("Authorization:") {
                // Redact the rest of the header value to end of line
                pos = bytes.len();
            } else {
                while pos < bytes.len()
                    && !matches!(bytes[pos], b' ' | b'\t' | b'&' | b';' | b',' | b'"' | b'\'')
                {
                    pos += 1;
                }
            }
        } else {
            let ch = line[pos..].chars().next().unwrap_or(' ');
            out.push(ch);
            pos += ch.len_utf8();
        }
    }
    out
}

const FORBIDDEN_DEVICE_KEYS: &[&str] = &[
    "httppassword",
    "httptoken",
    "httpuser",
    "password",
    "token",
    "psk",
    "secret",
    "authorization",
];

fn contains_secret_key(v: &Value) -> Option<String> {
    match v {
        Value::Object(map) => {
            for (k, val) in map {
                let kl = k.to_ascii_lowercase();
                if FORBIDDEN_DEVICE_KEYS.contains(&kl.as_str()) {
                    return Some(k.clone());
                }
                if let Some(found) = contains_secret_key(val) {
                    return Some(found);
                }
            }
            None
        }
        Value::Array(arr) => arr.iter().find_map(contains_secret_key),
        _ => None,
    }
}

fn sanitize_sequence(seq: &Value) -> Vec<Value> {
    seq.as_array()
        .map(|arr| {
            arr.iter()
                .take(128)
                .map(|step| {
                    json!({
                        "type": text(&step["type"]),
                        "device_id": id(&step["deviceId"]),
                        "command": text(&step["command"]),
                        "delay_ms": step["delay"].as_u64(),
                        "hold_ms": step["hold"].as_u64(),
                    })
                })
                .collect()
        })
        .unwrap_or_default()
}

fn sanitize_device_ids(v: &Value) -> Vec<String> {
    match v {
        Value::Array(arr) => arr.iter().take(64).filter_map(id).collect(),
        Value::String(s) => s
            .split(',')
            .map(str::trim)
            .filter(|x| !x.is_empty())
            .take(64)
            .map(|x| x.chars().filter(|c| !c.is_control()).take(32).collect())
            .collect(),
        _ => Vec::new(),
    }
}

fn sanitize_sleep_timer(v: &Value) -> Value {
    json!({
        "active": v["active"].as_bool().unwrap_or(false),
        "activity_id": id(&v["activity"]),
        "minutes": v["minutes"].as_u64(),
        "ends_at": v["endsAt"].as_u64(),
        "remaining_s": v["remainingS"].as_u64(),
    })
}

fn sanitize_command_row(c: &Value) -> Value {
    let range = c["range"].as_array().and_then(|r| {
        if r.len() == 2 {
            Some(json!([r[0].as_i64()?, r[1].as_i64()?]))
        } else {
            None
        }
    });
    let is_macro = c["transport"].as_str() == Some("macro")
        || c["macroSteps"].as_array().is_some_and(|a| !a.is_empty());
    json!({
        "name": text(&c["name"]),
        "command_id": text(&c["id"]).or_else(|| text(&c["commandId"])),
        "transport": text(&c["transport"]),
        "plugin": text(&c["plugin"]),
        "command_class": text(&c["commandClass"]),
        "range": range,
        "repeats": c["repeats"].as_u64(),
        "port": c["port"].as_u64(),
        "is_macro": is_macro,
    })
}

fn sanitize_binding(v: &Value) -> Value {
    if v.is_null() {
        return Value::Null;
    }
    let Some(obj) = v.as_object() else {
        return Value::Null;
    };
    let mut out = serde_json::Map::new();
    // Every field a binding can have (docs/API.md 7.6): a client sends the map back whole, so one
    // left out here would be lost on that save.
    for k in [
        "action",
        "type",
        "deviceId",
        "targetDevice",
        "command",
        "commandId",
        "transport",
        "plugin",
        "value",
        "activity",
        "activityId",
        "targetActivity",
        "layer",
        "label",
        "icon",
        "name",
        "width",
        "iconOnly",
        "minutes",
        "confirm",
        "longPressMs",
        "doublePressMs",
    ] {
        let val = match obj.get(k) {
            Some(val @ (Value::Number(_) | Value::Bool(_))) => Some(val.clone()),
            val => val.and_then(text).map(Value::String),
        };
        if let Some(val) = val {
            out.insert(k.to_string(), val);
        }
    }
    for nested in ["longPress", "doublePress", "on", "off"] {
        if let Some(nv) = obj.get(nested) {
            out.insert(nested.to_string(), sanitize_binding(nv));
        }
    }
    Value::Object(out)
}

fn sanitize_binding_map(v: &Value) -> Value {
    let Some(obj) = v.as_object() else {
        return json!({});
    };
    let mut out = serde_json::Map::new();
    for (k, val) in obj.iter().take(128) {
        let Some(ck) = text(&json!(k)) else { continue };
        match val {
            Value::Array(arr) if matches!(ck.as_str(), "screen_buttons" | "favorites") => {
                out.insert(
                    ck,
                    Value::Array(arr.iter().take(64).map(sanitize_binding).collect()),
                );
            }
            Value::Array(_) if ck == "deviceOrder" => {
                out.insert(ck, json!(sanitize_device_ids(val)));
            }
            Value::Bool(b) => {
                out.insert(ck, json!(b));
            }
            Value::String(_) if matches!(ck.as_str(), "numpadDevice" | "startPage" | "icon") => {
                out.insert(ck, json!(text(val)));
            }
            // The screen's navigation keys: a key name for each role.
            Value::Object(roles) if ck == "navKeys" => {
                let roles: serde_json::Map<_, _> = roles
                    .iter()
                    .take(16)
                    .filter_map(|(role, key)| Some((text(&json!(role))?, json!(text(key)?))))
                    .collect();
                out.insert(ck, Value::Object(roles));
            }
            // A key bound to null sends nothing, unlike one the entry does not have.
            Value::Object(_) | Value::Null => {
                out.insert(ck, sanitize_binding(val));
            }
            _ => {}
        }
    }
    Value::Object(out)
}

/// The bindings of a stored map by activity, layer or device id.
fn sanitize_sections(v: &Value) -> Value {
    let mut out = serde_json::Map::new();
    for (key, body) in v.as_object().into_iter().flatten().take(64) {
        if let Some(key) = text(&json!(key)) {
            out.insert(key, sanitize_binding_map(body));
        }
    }
    Value::Object(out)
}

/// A save replaces the whole Bluetooth map, and `BtRemoteMapping` leaves out the parts with a
/// Bluetooth address (`remote`, `keyboard`) and any field it does not know: what the client does
/// not send of those stays as stored.
fn keep_unshown(mapping: &mut Value, stored: &Value) {
    let (Some(new), Some(old)) = (mapping.as_object_mut(), stored.as_object()) else {
        return;
    };
    for (key, value) in old {
        match new.get_mut(key) {
            Some(sent) if key == "remote" => keep_unshown(sent, value),
            None if !matches!(key.as_str(), "ok" | "activities" | "layers" | "layerSlot") => {
                new.insert(key.clone(), value.clone());
            }
            _ => {}
        }
    }
}

fn resolve_activity(
    api: &impl Api,
    activity_id: Option<&str>,
    activity_name: Option<&str>,
) -> Result<(String, String), ToolError> {
    let list = api.get("/api/activities")?;
    let items = rows(&list, "activities")?;
    if let Some(target_id) = activity_id {
        if let Some(a) = items
            .iter()
            .find(|a| id(&a["id"]).as_deref() == Some(target_id))
        {
            return Ok((
                target_id.to_string(),
                text(&a["name"]).unwrap_or_else(|| target_id.to_string()),
            ));
        }
        return Err(ToolError::new(
            Code::NotFound,
            "The requested activity id is not on the Hub.",
        ));
    }
    if let Some(target_name) = activity_name {
        let wanted = target_name.trim().to_ascii_lowercase();
        let matches: Vec<(String, String)> = items
            .iter()
            .filter_map(|a| {
                let aid = id(&a["id"])?;
                let name = text(&a["name"])?;
                name.trim()
                    .eq_ignore_ascii_case(&wanted)
                    .then_some((aid, name))
            })
            .collect();
        return match matches.as_slice() {
            [one] => Ok(one.clone()),
            [] => Err(ToolError::new(
                Code::NotFound,
                "No activity matched that name. Call harmony_activities to check exact names and IDs.",
            )),
            _ => Err(invalid_input(
                "Multiple activities share that name. Specify activity_id instead.",
            )),
        };
    }
    Err(invalid_input(
        "Provide either activity_id or activity_name.",
    ))
}

fn busy() -> ToolError {
    ToolError::new(
        Code::Busy,
        "An activity change or update is running, or the state is unknown. No command was sent.",
    )
}

fn check_idle(api: &impl Api, status: &Value) -> Result<String, ToolError> {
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
    Ok(now.unwrap())
}

fn sanitize_plan_steps(v: &Value) -> Vec<Value> {
    v.as_array()
        .map(|arr| {
            arr.iter()
                .take(128)
                .map(|s| {
                    json!({
                        "description": text(&s["description"]),
                        "type": s["type"].as_u64(),
                        "device_id": id(&s["deviceId"]),
                        "command": text(&s["command"]),
                        "delay_ms": s["delayMs"].as_u64(),
                    })
                })
                .collect()
        })
        .unwrap_or_default()
}

pub(crate) fn execute(hub: &Hub, api: &impl Api, op: Operation) -> Reply {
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
        Operation::Status => {
            let sleep_timer = api.get("/api/sleep-timer").ok().map(|t| {
                json!({
                    "active": t["active"].as_bool().unwrap_or(false),
                    "remaining_s": t["remainingS"].as_u64(),
                })
            });
            Ok(json!({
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
                "sleep_timer": sleep_timer,
                "capabilities": status["capabilities"].as_array().map(|c| {
                    c.iter()
                        .take(64)
                        .filter_map(|v| text(v).filter(|s| s.len() <= 32))
                        .collect::<Vec<_>>()
                }),
            }))
        }
        Operation::Activities => {
            let v = api.get("/api/activities")?;
            let activities = rows(&v, "activities")?
                .iter()
                .take(256)
                .map(|a| {
                    let aid = id(&a["id"]);
                    let approved = aid.as_ref().is_some_and(|s| hub.can_start_activity(s));
                    json!({
                        "id": aid,
                        "name": text(&a["name"]),
                        "type": text(&a["type"]),
                        "icon": text(&a["icon"]),
                        "order": a["order"].as_u64(),
                        "device_ids": sanitize_device_ids(&a["deviceIds"]),
                        "approved_for_start": approved,
                    })
                })
                .collect::<Vec<_>>();
            Ok(json!({
                "current": id(&v["currentId"]),
                "state": v["state"].as_u64(),
                "power_off_approved": hub.can_power_off(),
                "activities": activities,
            }))
        }
        Operation::ActivityDetails { activity_id, slot } => {
            let v = api.get("/api/activities")?;
            let current = id(&v["currentId"]);
            let entry = rows(&v, "activities")?
                .iter()
                .find(|a| id(&a["id"]).as_deref() == Some(&activity_id))
                .ok_or_else(|| {
                    ToolError::new(
                        Code::NotFound,
                        "The requested activity id is not on the Hub.",
                    )
                })?;
            let slot_n = valid_slot(slot.unwrap_or(1))?;
            let keys = api
                .get(&format!("/api/activity-keys?slot={slot_n}"))
                .ok()
                .and_then(|k| {
                    k["keys"]
                        .as_array()
                        .map(|arr| arr.iter().take(128).filter_map(text).collect::<Vec<_>>())
                });
            let favorites = api
                .get(&format!(
                    "/api/favorites?slot={slot_n}&activity={activity_id}"
                ))
                .ok()
                .and_then(|f| {
                    f["favorites"].as_array().map(|arr| {
                        arr.iter()
                            .take(64)
                            .map(|item| {
                                json!({
                                    "label": text(&item["label"]),
                                    "device_id": id(&item["deviceId"]),
                                    "command": text(&item["command"]),
                                    "action": text(&item["action"]),
                                })
                            })
                            .collect::<Vec<_>>()
                    })
                });
            Ok(json!({
                "id": id(&entry["id"]),
                "name": text(&entry["name"]),
                "type": text(&entry["type"]),
                "icon": text(&entry["icon"]),
                "order": entry["order"].as_u64(),
                "running": current.as_deref() == Some(&activity_id),
                "approved_for_start": hub.can_start_activity(&activity_id),
                "device_ids": sanitize_device_ids(&entry["deviceIds"]),
                "start_sequence": sanitize_sequence(&entry["startSequence"]),
                "stop_sequence": sanitize_sequence(&entry["stopSequence"]),
                "slot": slot_n,
                "active_keys": keys,
                "favorites": favorites,
            }))
        }
        Operation::Devices => {
            let v = api.get("/api/inventory")?;
            let devices = rows(&v, "devices")?
                .iter()
                .take(512)
                .map(|d| {
                    let did = id(&d["id"]);
                    let inputs = d["inputs"].as_array().map(|i| {
                        i.iter()
                            .take(64)
                            .map(|x| {
                                json!({
                                    "name": text(&x["name"]),
                                    "command": text(&x["command"]),
                                })
                            })
                            .collect::<Vec<_>>()
                    });
                    json!({
                        "id": did,
                        "name": text(&d["name"]),
                        "type": text(&d["type"]),
                        "manufacturer": text(&d["manufacturer"]),
                        "model": text(&d["model"]),
                        "plugin": text(&d["plugin"]),
                        "state_source": text(&d["stateSource"]),
                        "power_state": text(&d["powerState"]),
                        "is_power_always_on": d["isPowerAlwaysOn"].as_bool(),
                        "hide_on_remote": d["hideOnRemote"].as_bool(),
                        "command_count": d["commands"].as_array().map(Vec::len),
                        "inputs": inputs,
                    })
                })
                .collect::<Vec<_>>();
            Ok(json!({"devices": devices}))
        }
        Operation::DeviceCommands { device_id } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            let inv = api.get("/api/inventory")?;
            let device = rows(&inv, "devices")?
                .iter()
                .find(|d| id(&d["id"]).as_deref() == Some(&device_id))
                .ok_or_else(|| {
                    ToolError::new(Code::NotFound, "The requested device id is not on the Hub.")
                })?;
            let cmds_resp = api.get(&format!("/api/device-commands?deviceId={device_id}"))?;
            let commands = cmds_resp["commands"]
                .as_array()
                .map(|arr| {
                    arr.iter()
                        .take(512)
                        .map(sanitize_command_row)
                        .collect::<Vec<_>>()
                })
                .unwrap_or_default();
            Ok(json!({
                "device_id": device_id,
                "name": text(&device["name"]),
                "type": text(&device["type"]),
                "plugin": text(&device["plugin"]),
                "commands": commands,
            }))
        }
        Operation::Plugins {
            include_marketplace,
        } => {
            let v = api.get("/api/plugins")?;
            let plugins = rows(&v, "plugins")?
                .iter()
                .take(128)
                .map(|p| {
                    json!({
                        "id": text(&p["id"]),
                        "name": text(&p["name"]),
                        "version": text(&p["version"]),
                        "enabled": p["enabled"].as_bool(),
                        "running": p["running"].as_bool(),
                        "stopped": p["stopped"].as_bool(),
                        "restarts": p["restarts"].as_u64(),
                        "size_bytes": p["size_bytes"].as_u64(),
                    })
                })
                .collect::<Vec<_>>();
            let mut out = json!({
                "plugins": plugins,
                "free_bytes": v.pointer("/storage/free_bytes").and_then(Value::as_u64),
                "total_bytes": v.pointer("/storage/total_bytes").and_then(Value::as_u64),
            });
            if include_marketplace {
                let marketplace = api
                    .get("/api/plugins/marketplace")
                    .ok()
                    .and_then(|m| {
                        m["marketplace"].as_array().map(|arr| {
                            arr.iter()
                                .take(128)
                                .map(|p| {
                                    json!({
                                        "id": text(&p["id"]),
                                        "name": text(&p["name"]),
                                        "version": text(&p["version"]),
                                        "description": text_cap(&p["description"], 200),
                                        "compatible": p["compatible"].as_bool(),
                                        "incompatible_reason": text_cap(&p["incompatible_reason"], 128),
                                        "url": text_cap(&p["download_url"], 256).or_else(|| text_cap(&p["url"], 256)),
                                        "sha256": text(&p["sha256"]).filter(|s| valid_sha256(s)),
                                    })
                                })
                                .collect::<Vec<_>>()
                        })
                    })
                    .unwrap_or_default();
                out["marketplace"] = json!(marketplace);
            }
            Ok(out)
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
                            let link_ack_pct = r
                                .pointer("/link/ack_percent")
                                .or_else(|| r.pointer("/stats/ack_pct"))
                                .and_then(Value::as_u64);
                            json!({
                                "slot": r["slot"].as_u64(),
                                "model": text(&r["model_name"]).or_else(|| text(&r["model"])),
                                "active": r["active"].as_bool(),
                                "has_screen": r["has_screen"].as_bool(),
                                "in_sync": r["in_sync"].as_bool(),
                                "sync_pending": r["sync_pending"].as_bool(),
                                "software": text(&r["sw_version"]),
                                "battery_percent": battery["percent"].as_u64(),
                                "charging": battery["charging"].as_bool(),
                                "last_seen_s": r["last_seen_s"].as_u64(),
                                "rf_link_ack_pct": link_ack_pct,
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
        Operation::RemoteMapping { slot, activity_id } => {
            let slot = valid_slot(slot)?;
            let map = api.get(&format!("/api/rf-mapping?slot={slot}"))?;
            let activities = map["activities"]
                .as_object()
                .map(|m| {
                    let mut out = serde_json::Map::new();
                    for (aid, body) in m.iter().take(64) {
                        if activity_id.as_deref().is_some_and(|w| w != aid) {
                            continue;
                        }
                        if let Some(caid) = text(&json!(aid)) {
                            out.insert(caid, sanitize_binding_map(body));
                        }
                    }
                    Value::Object(out)
                })
                .unwrap_or_else(|| json!({}));
            let active_layer = api.get("/api/rf/layer").ok().and_then(|l| {
                l["slots"]
                    .as_array()?
                    .iter()
                    .find(|s| s["slot"].as_u64() == Some(u64::from(slot)))
                    .map(|s| {
                        json!({
                            "on": s["on"].as_bool().unwrap_or(false),
                            "activity": id(&s["activity"]),
                            "name": text(&s["name"]),
                        })
                    })
            });
            let active_keys = api
                .get(&format!("/api/activity-keys?slot={slot}"))
                .ok()
                .and_then(|k| {
                    k["keys"]
                        .as_array()
                        .map(|arr| arr.iter().take(128).filter_map(text).collect::<Vec<_>>())
                });
            let fav_route = match activity_id.as_deref() {
                Some(aid) if aid.bytes().all(|b| b.is_ascii_digit()) && !aid.is_empty() => {
                    format!("/api/favorites?slot={slot}&activity={aid}")
                }
                _ => format!("/api/favorites?slot={slot}"),
            };
            let favorites = api.get(&fav_route).ok().and_then(|f| {
                f["favorites"].as_array().map(|arr| {
                    arr.iter()
                        .take(64)
                        .map(|item| {
                            json!({
                                "label": text(&item["label"]),
                                "device_id": id(&item["deviceId"]),
                                "command": text(&item["command"]),
                                "action": text(&item["action"]),
                            })
                        })
                        .collect::<Vec<_>>()
                })
            });
            Ok(json!({
                "slot": slot,
                "active_layer": active_layer,
                "active_keys": active_keys,
                "favorites": favorites,
                "activities": activities,
                "layers": sanitize_sections(&map["layers"]),
                "devices": sanitize_sections(&map["devices"]),
                "deviceOrder": map["deviceOrder"]
                    .is_array()
                    .then(|| sanitize_device_ids(&map["deviceOrder"])),
            }))
        }
        Operation::SleepTimer => {
            let v = api.get("/api/sleep-timer")?;
            Ok(sanitize_sleep_timer(&v))
        }
        Operation::Health => {
            let system = api.get("/api/system-info").ok().map(|s| {
                json!({
                    "uptime": text(&s["uptime"]),
                    "loadavg": text(&s["loadavg"]),
                    "kernel": text_cap(&s["kernel"], 128),
                    "version": text(&s["version"]),
                    "commit": text(&s["commit"]),
                    "platform": text(&s["platform"]),
                    "mem_total_kb": s["mem_total_kb"].as_u64(),
                    "mem_free_kb": s["mem_free_kb"].as_u64(),
                    "mem_available_kb": s["mem_available_kb"].as_u64(),
                    "zram_available": s["zram_available"].as_bool(),
                    "swap_total_kb": s["swap_total_kb"].as_u64(),
                    "swap_used_kb": s["swap_used_kb"].as_u64(),
                    "log_level_name": text(&s["log_level_name"]),
                    "debug_logging": s["debug_logging"].as_bool(),
                })
            });
            let storage = api.get("/api/disk-space").ok().map(|d| {
                json!({
                    "total_kb": d["total_kb"].as_u64(),
                    "free_kb": d["free_kb"].as_u64(),
                    "used_kb": d["used_kb"].as_u64(),
                    "percent_free": d["percent_free"].as_u64(),
                    "cache_total_kb": d["cache_total_kb"].as_u64(),
                    "cache_free_kb": d["cache_free_kb"].as_u64(),
                    "cache_percent_free": d["cache_percent_free"].as_u64(),
                    "cache_shared": d["cache_shared"].as_bool(),
                })
            });
            let services = api.get("/api/services").ok().map(|s| {
                json!({
                    "rf_enabled": s["rf_enabled"].as_bool(),
                    "rf_running": s["rf_running"].as_bool(),
                    "bt_enabled": s["bt_enabled"].as_bool(),
                    "bt_running": s["bt_running"].as_bool(),
                })
            });
            // Strictly omit MAC addresses, SSIDs, fallback SSIDs, and raw ifconfig.
            let network = api.get("/api/network-status").ok().map(|n| {
                json!({
                    "active_interface": text(&n["active_interface"]),
                    "connection_type": text(&n["connection_type"]),
                    "mode": text(&n["mode"]),
                    "eth_present": n["eth_present"].as_bool(),
                    "eth_onboard": n["eth_onboard"].as_bool(),
                    "eth_carrier": n["eth_carrier"].as_bool(),
                    "wifi_connected": n["wifi_connected"].as_bool(),
                    "wifi_country": text(&n["wifi_country"]),
                    "wifi_usb_adapter": n["wifi_usb_adapter"].as_bool(),
                    "usb_host_mode": n["usb_host_mode"].as_bool(),
                })
            });
            let mqtt = api.get("/api/mqtt-status").ok().map(|m| {
                json!({
                    "enabled": m["enabled"].as_bool(),
                    "connected": m["connected"].as_bool(),
                    "base_topic": text(&m["base_topic"]),
                })
            });
            let settings = api.get("/api/settings").ok().map(|s| {
                json!({
                    "hub_name": text(&s["hub_name"]),
                    "led_mode": text(&s["led_mode"]),
                    "timezone": text(&s["timezone"]),
                    "dry_run": s["dry_run"].as_bool(),
                    "mdns_enabled": s["mdns_enabled"].as_bool(),
                    "legacy_enabled": s["legacy_enabled"].as_bool(),
                    "ntp_server": text(&s["ntp_server"]),
                })
            });
            let update = api.get("/api/update-status").ok().map(|u| {
                json!({
                    "current_version": text(&u["current_version"]).or_else(|| text(&u["version"])),
                    "latest_version": text(&u["latest_version"]).or_else(|| text(&u["remote_version"])),
                    "update_available": u["update_available"].as_bool().or_else(|| u["has_update"].as_bool()),
                    "channel": text(&u["channel"]),
                    "ota_installable": u["ota_installable"].as_bool(),
                    "platform": text(&u["platform"]),
                })
            });
            Ok(json!({
                "verified": true,
                "name": text(&status["hub_name"]),
                "version": text(&status["version"]),
                "system": system,
                "storage": storage,
                "services": services,
                "network": network,
                "mqtt": mqtt,
                "settings": settings,
                "update": update,
            }))
        }
        Operation::Logs { source, max_lines } => {
            let src = match source.as_str() {
                "daemon" | "btstack" | "rf" | "system" | "network" => source.as_str(),
                _ => {
                    return Err(invalid_input(
                        "source must be one of daemon, btstack, rf, system or network.",
                    ))
                }
            };
            let limit = max_lines.clamp(1, 200);
            let v = api.get(&format!("/api/logs?source={src}"))?;
            let raw = v["logs"].as_str().unwrap_or("");
            let lines: Vec<String> = raw.lines().map(redact_secrets).collect();
            let start = lines.len().saturating_sub(limit);
            let tail = &lines[start..];
            Ok(json!({
                "source": text(&v["source"]).unwrap_or_else(|| src.to_string()),
                "line_count": tail.len(),
                "total_lines": lines.len(),
                "lines": tail,
            }))
        }

        // ----------------------------------------------------------- Tier 2 Controls
        Operation::Start {
            activity_id,
            activity_name,
            dry_run,
        } => {
            let (resolved_id, resolved_name) =
                resolve_activity(api, activity_id.as_deref(), activity_name.as_deref())?;
            if !hub.can_start_activity(&resolved_id) {
                return Err(not_approved("starting this activity"));
            }
            let now = check_idle(api, &status)?;
            if dry_run {
                let preview = api
                    .post(
                        "/api/activity",
                        json!({"activity": resolved_id, "dry_run": true}),
                    )
                    .ok()
                    .map(|p| sanitize_plan_steps(&p["steps"]));
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "activity_id": resolved_id,
                    "activity_name": resolved_name,
                    "already_active": now == resolved_id,
                    "steps": preview,
                }));
            }
            if now == resolved_id {
                return Ok(json!({
                    "sent": false,
                    "already_active": true,
                    "activity_id": resolved_id,
                    "activity_name": resolved_name,
                }));
            }
            let response = api.post("/api/activity", json!({"activity": resolved_id}))?;
            if response["success"] != true {
                return Err(ToolError::new(
                    Code::Uncertain,
                    "The Hub did not confirm the command. Read harmony_status before retrying.",
                ));
            }
            Ok(json!({
                "sent": true,
                "activity_id": resolved_id,
                "activity_name": resolved_name,
                "state": text(&response["state"]),
            }))
        }
        Operation::PowerOff { dry_run } => {
            let now = check_idle(api, &status)?;
            if dry_run {
                let preview = api
                    .post("/api/poweroff", json!({"dry_run": true}))
                    .ok()
                    .map(|p| sanitize_plan_steps(&p["steps"]));
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "already_off": now == "-1",
                    "steps": preview,
                }));
            }
            if now == "-1" {
                return Ok(json!({"sent": false, "already_off": true}));
            }
            let response = api.post("/api/poweroff", json!({}))?;
            if response["success"] != true {
                return Err(ToolError::new(
                    Code::Uncertain,
                    "The Hub did not confirm the command. Read harmony_status before retrying.",
                ));
            }
            Ok(json!({"sent": true, "state": text(&response["state"])}))
        }
        Operation::SendCommand {
            device_id,
            command,
            command_id,
            transport,
            plugin,
            action,
            value,
            wait,
            dry_run,
        } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            if command.trim().is_empty() || command.len() > 64 {
                return Err(invalid_input("command must be 1 to 64 characters."));
            }
            let action = valid_key_action(&action)?;
            let inv = api.get("/api/inventory")?;
            let dev = rows(&inv, "devices")?
                .iter()
                .find(|d| id(&d["id"]).as_deref() == Some(&device_id))
                .ok_or_else(|| {
                    ToolError::new(Code::NotFound, "The requested device id is not on the Hub.")
                })?;
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "device_id": device_id,
                    "device_name": text(&dev["name"]),
                    "command": command,
                    "command_id": command_id,
                    "transport": transport,
                    "plugin": plugin,
                    "action": action,
                    "has_value": value.is_some(),
                }));
            }
            let mut body = json!({
                "deviceId": device_id,
                "command": command,
                "action": action,
            });
            if let Some(cid) = command_id {
                body["commandId"] = json!(cid);
            }
            if let Some(t) = transport {
                body["transport"] = json!(t);
            }
            if let Some(p) = plugin {
                body["plugin"] = json!(p);
            }
            if let Some(v) = value {
                body["value"] = v;
            }
            if let Some(ms) = wait {
                body["wait"] = json!(ms.clamp(1, 2000));
            }
            let resp = api.post("/api/ir-send", body)?;
            Ok(json!({
                "sent": true,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "device_id": device_id,
                "command": command,
                "action": action,
                "reply": resp.get("reply").map(|r| json!({
                    "ok": r["ok"].as_bool(),
                    "pending": r["pending"].as_bool(),
                    "reason": text(&r["reason"]),
                })),
            }))
        }
        Operation::ActivityKey {
            slot,
            button,
            action,
            dry_run,
        } => {
            let slot = valid_slot(slot)?;
            valid_key_name(&button)?;
            let action = valid_key_action(&action)?;
            if dry_run {
                let bound = api
                    .get(&format!("/api/activity-keys?slot={slot}"))
                    .ok()
                    .and_then(|k| {
                        k["keys"].as_array().map(|arr| {
                            arr.iter().any(|x| {
                                x.as_str().is_some_and(|s| s.eq_ignore_ascii_case(&button))
                            })
                        })
                    });
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "slot": slot,
                    "button": button,
                    "action": action,
                    "currently_bound": bound,
                }));
            }
            let resp = api.post(
                "/api/activity-key",
                json!({"slot": slot, "button": button, "action": action}),
            )?;
            Ok(json!({
                "sent": true,
                "slot": slot,
                "button": button,
                "action": action,
                "kind": text(&resp["kind"]),
                "device_id": id(&resp["deviceId"]),
                "command": text(&resp["command"]),
                "activity": id(&resp["activity"]),
            }))
        }
        Operation::DevicePower {
            device_id,
            power,
            dry_run,
        } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            if !matches!(power.as_str(), "on" | "off") {
                return Err(invalid_input("power must be \"on\" or \"off\"."));
            }
            let resp = api.post(
                "/api/device-power",
                json!({"device": device_id, "power": power, "dry_run": dry_run}),
            )?;
            Ok(json!({
                "dry_run": dry_run,
                "sent": !dry_run && resp["state"].as_str() == Some("started"),
                "device_id": id(&resp["device"]).unwrap_or(device_id),
                "name": text(&resp["name"]),
                "power": text(&resp["power"]),
                "state": text(&resp["state"]),
                "reason": text(&resp["reason"]),
                "duration_ms": resp["durationMs"].as_u64(),
                "steps": sanitize_plan_steps(&resp["steps"]),
            }))
        }
        Operation::Favorite {
            slot,
            label,
            dry_run,
        } => {
            let slot = valid_slot(slot)?;
            let trimmed = label.trim();
            if trimmed.is_empty() || trimmed.len() > 64 {
                return Err(invalid_input("label must be 1 to 64 characters."));
            }
            if dry_run {
                let matched = api
                    .get(&format!("/api/favorites?slot={slot}"))
                    .ok()
                    .and_then(|f| {
                        f["favorites"].as_array().map(|arr| {
                            arr.iter().any(|item| {
                                item["label"]
                                    .as_str()
                                    .is_some_and(|s| s.eq_ignore_ascii_case(trimmed))
                            })
                        })
                    });
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "slot": slot,
                    "label": trimmed,
                    "matched_favorite": matched,
                }));
            }
            let resp = api.post("/api/favorite", json!({"slot": slot, "label": trimmed}))?;
            Ok(json!({
                "sent": true,
                "slot": slot,
                "label": trimmed,
                "kind": text(&resp["kind"]),
                "device_id": id(&resp["deviceId"]),
                "command": text(&resp["command"]),
            }))
        }
        Operation::SleepTimerSet {
            minutes,
            activity_id,
            dry_run,
        } => {
            if minutes > 240 {
                return Err(invalid_input("minutes must be between 0 and 240."));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "minutes": minutes,
                    "activity_id": activity_id,
                    "action": if minutes == 0 { "cancel" } else { "set" },
                }));
            }
            let resp = if minutes == 0 {
                api.delete("/api/sleep-timer")?
            } else {
                let mut body = json!({"minutes": minutes});
                if let Some(aid) = activity_id {
                    body["activity"] = json!(aid);
                }
                api.post("/api/sleep-timer", body)?
            };
            Ok(sanitize_sleep_timer(&resp))
        }
        Operation::ActivityHelp {
            activity_id,
            answer_device_id,
            device_is_on,
            dry_run,
        } => {
            if let Some(dev_id) = answer_device_id {
                let is_on = device_is_on.ok_or_else(|| {
                    invalid_input("device_is_on is required when answer_device_id is provided.")
                })?;
                if !valid_device_id(&dev_id) {
                    return Err(invalid_input(
                        "answer_device_id contains invalid characters.",
                    ));
                }
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "device_id": dev_id,
                        "device_is_on": is_on,
                    }));
                }
                let resp = api.post(
                    "/api/activity/help/answer",
                    json!({"device": dev_id, "on": is_on}),
                )?;
                return Ok(json!({
                    "success": resp["success"].as_bool().unwrap_or(true),
                    "sent": resp["sent"].as_bool(),
                    "device_id": dev_id,
                    "device_is_on": is_on,
                }));
            }
            let mut body = json!({"dry_run": dry_run});
            if let Some(aid) = activity_id {
                body["activity"] = json!(aid);
            }
            let resp = api.post("/api/activity/help", body)?;
            let toggles = resp["toggleDevices"]
                .as_array()
                .map(|arr| {
                    arr.iter()
                        .take(32)
                        .map(|d| {
                            json!({
                                "id": id(&d["id"]),
                                "name": text(&d["name"]),
                                "command": text(&d["command"]),
                            })
                        })
                        .collect::<Vec<_>>()
                })
                .unwrap_or_default();
            Ok(json!({
                "dry_run": dry_run,
                "success": resp["success"].as_bool().unwrap_or(true),
                "activity": id(&resp["activity"]),
                "toggle_devices": toggles,
                "preview": resp.get("preview").map(|p| sanitize_plan_steps(&p["steps"])),
            }))
        }
        Operation::ActivityCancel { dry_run } => {
            if dry_run {
                let current = api.get("/api/activity").ok();
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "current_activity": current.as_ref().and_then(|c| id(&c["activity"])),
                    "busy": current.as_ref().and_then(|c| c["busy"].as_bool()),
                }));
            }
            let resp = api.post("/api/activity-cancel", json!({}))?;
            Ok(json!({
                "sent": true,
                "success": resp["success"].as_bool().unwrap_or(true),
                "message": text(&resp["message"]),
            }))
        }
        Operation::RemoteSync {
            action,
            slot,
            dry_run,
        } => {
            let route = match action.as_str() {
                "push_config" => "/api/rf/push-config".to_string(),
                "sync" => "/api/sync".to_string(),
                "wake" => {
                    let s = valid_slot(slot.ok_or_else(|| {
                        invalid_input("slot (1..6) is required when action is \"wake\".")
                    })?)?;
                    format!("/api/rf/wake?slot={s}")
                }
                _ => return Err(invalid_input("action must be push_config, sync or wake.")),
            };
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "action": action,
                    "slot": slot,
                }));
            }
            let resp = api.post(&route, json!({}))?;
            Ok(json!({
                "sent": true,
                "action": action,
                "slot": slot,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "message": text(&resp["message"]),
            }))
        }
        Operation::SetLed { mode, dry_run } => {
            if !matches!(mode.as_str(), "green" | "amber" | "red" | "off") {
                return Err(invalid_input("mode must be green, amber, red or off."));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "led_mode": mode,
                }));
            }
            let resp = api.post("/api/settings", json!({"led_mode": mode}))?;
            Ok(json!({
                "sent": true,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "led_mode": text(&resp["led_mode"]).unwrap_or(mode),
            }))
        }

        // ----------------------------------------------------------- Tier 3 Admin
        Operation::SaveActivity { payload, dry_run } => {
            let obj = payload
                .as_object()
                .ok_or_else(|| invalid_input("payload must be a JSON object."))?;
            let creating = !obj.contains_key("id") && !obj.contains_key("activityId");
            if creating
                && obj
                    .get("name")
                    .and_then(Value::as_str)
                    .is_none_or(|s| s.trim().is_empty())
            {
                return Err(invalid_input(
                    "name is required when creating a new activity.",
                ));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "creating": creating,
                    "id": obj.get("id").or_else(|| obj.get("activityId")).and_then(id),
                    "name": obj.get("name").and_then(text),
                }));
            }
            let resp = api.post("/api/activity-save", payload)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "creating": creating,
                "message": text(&resp["message"]),
            }))
        }
        Operation::DeleteActivity {
            activity_id,
            dry_run,
        } => {
            if activity_id.is_empty() || !activity_id.bytes().all(|b| b.is_ascii_digit()) {
                return Err(invalid_input("activity_id must be numeric."));
            }
            if dry_run {
                let list = api.get("/api/activities")?;
                let current = id(&list["currentId"]);
                let entry = rows(&list, "activities")?
                    .iter()
                    .find(|a| id(&a["id"]).as_deref() == Some(&activity_id));
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "activity_id": activity_id,
                    "exists": entry.is_some(),
                    "name": entry.and_then(|a| text(&a["name"])),
                    "is_currently_running": current.as_deref() == Some(&activity_id),
                }));
            }
            let resp = api.post("/api/activity-delete", json!({"id": activity_id}))?;
            Ok(json!({
                "deleted": resp["ok"].as_bool().unwrap_or(false),
                "activity_id": activity_id,
            }))
        }
        Operation::SaveDevice { payload, dry_run } => {
            if !payload.is_object() {
                return Err(invalid_input("payload must be a JSON object."));
            }
            if let Some(secret_key) = contains_secret_key(&payload) {
                return Err(invalid_input(format!(
                    "Field \"{secret_key}\" is not permitted over MCP. Configure device credentials directly in the Hub web UI."
                )));
            }
            let creating = !payload.get("deviceId").is_some_and(|v| !v.is_null())
                && !payload.get("id").is_some_and(|v| !v.is_null());
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "creating": creating,
                    "device_id": payload.get("deviceId").or_else(|| payload.get("id")).and_then(id),
                    "name": payload.get("name").and_then(text),
                    "type": payload.get("type").and_then(text),
                }));
            }
            let resp = api.post("/api/device-save", payload)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "device_id": id(&resp["deviceId"]).or_else(|| id(&resp["id"])),
            }))
        }
        Operation::DeleteDevice { device_id, dry_run } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            if dry_run {
                let inv = api.get("/api/inventory")?;
                let entry = rows(&inv, "devices")?
                    .iter()
                    .find(|d| id(&d["id"]).as_deref() == Some(&device_id));
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "device_id": device_id,
                    "exists": entry.is_some(),
                    "name": entry.and_then(|d| text(&d["name"])),
                }));
            }
            let resp = api.post("/api/device-delete", json!({"deviceId": device_id}))?;
            Ok(json!({
                "deleted": resp["ok"].as_bool().unwrap_or(false),
                "device_id": device_id,
            }))
        }
        Operation::SaveCommand { payload, dry_run } => {
            let obj = payload
                .as_object()
                .ok_or_else(|| invalid_input("payload must be a JSON object."))?;
            let did = obj
                .get("deviceId")
                .or_else(|| obj.get("id"))
                .and_then(id)
                .ok_or_else(|| invalid_input("deviceId is required."))?;
            let name = obj
                .get("name")
                .and_then(Value::as_str)
                .filter(|s| !s.trim().is_empty())
                .ok_or_else(|| invalid_input("name is required."))?
                .to_string();
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "device_id": did,
                    "name": name,
                }));
            }
            let resp = api.post("/api/command-save", payload)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "device_id": did,
                "name": name,
            }))
        }
        Operation::DeleteCommand {
            device_id,
            name,
            command_id,
            dry_run,
        } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            if name.trim().is_empty() && command_id.as_deref().is_none_or(str::is_empty) {
                return Err(invalid_input("Provide command name or command_id."));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "device_id": device_id,
                    "name": name,
                    "command_id": command_id,
                }));
            }
            let mut body = json!({"deviceId": device_id, "name": name});
            if let Some(cid) = &command_id {
                body["commandId"] = json!(cid);
            }
            let resp = api.post("/api/command-delete", body)?;
            Ok(json!({
                "deleted": resp["ok"].as_bool().unwrap_or(false),
                "device_id": device_id,
                "name": name,
            }))
        }
        Operation::SaveRemoteMapping {
            slot,
            mapping,
            copy_from_slot,
            copy_settings,
            dry_run,
        } => {
            let slot = valid_slot(slot)?;
            if let Some(from) = copy_from_slot {
                let from = valid_slot(from)?;
                if from == slot {
                    return Err(invalid_input("copy_from_slot must differ from slot."));
                }
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "mode": "copy",
                        "from": from,
                        "to": slot,
                        "copy_settings": copy_settings,
                    }));
                }
                let resp = api.post(
                    "/api/rf-mapping-copy",
                    json!({
                        "from": from,
                        "to": slot,
                        "copyMappings": true,
                        "copySettings": copy_settings,
                    }),
                )?;
                return Ok(json!({
                    "saved": resp["ok"].as_bool().unwrap_or(true),
                    "from": from,
                    "to": slot,
                    "copied_mappings": resp["copiedMappings"].as_bool(),
                    "copied_settings": resp["copiedSettings"].as_bool(),
                    "sanitized_for_screenless": resp["sanitizedForScreenless"].as_bool(),
                }));
            }
            let mapping = mapping.ok_or_else(|| {
                invalid_input("Provide either mapping JSON object or copy_from_slot.")
            })?;
            if !mapping.is_object() {
                return Err(invalid_input("mapping must be a JSON object."));
            }
            let size = mapping.to_string().len();
            if size >= MAX_MAPPING_BYTES {
                return Err(invalid_input(format!(
                    "mapping exceeds the Hub's {MAX_MAPPING_BYTES}-byte limit ({size} bytes)."
                )));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "mode": "save",
                    "slot": slot,
                    "byte_size": size,
                }));
            }
            let resp = api.post(&format!("/api/rf-mapping-save?slot={slot}"), mapping)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "slot": slot,
                "byte_size": size,
            }))
        }
        Operation::PluginManage {
            action,
            id: plugin_id,
            dry_run,
        } => match action.as_str() {
            "start" | "stop" | "restart" | "enable" | "disable" => {
                let pid = plugin_id
                    .filter(|s| valid_device_id(s))
                    .ok_or_else(|| invalid_input("A valid plugin id is required."))?;
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "action": action,
                        "id": pid,
                    }));
                }
                let resp = api.post("/api/plugins/action", json!({"id": pid, "action": action}))?;
                Ok(json!({
                    "ok": resp["ok"].as_bool().unwrap_or(true),
                    "id": pid,
                    "action": action,
                    "running": resp["running"].as_bool(),
                }))
            }
            "install" => {
                let pid = plugin_id
                    .filter(|s| valid_device_id(s))
                    .ok_or_else(|| {
                        invalid_input(
                            "Plugin install over MCP requires a plugin id from the Hub's signed marketplace catalog.",
                        )
                    })?;
                let cat = api.get("/api/plugins/marketplace")?;
                let matches: Vec<&Value> = rows(&cat, "marketplace")?
                    .iter()
                    .filter(|entry| entry["id"].as_str() == Some(pid.as_str()))
                    .collect();
                let entry = match matches.as_slice() {
                    [] => {
                        return Err(invalid_input(format!(
                            "Plugin '{pid}' was not found in the Hub's signed marketplace catalog."
                        )))
                    }
                    [only] => *only,
                    _ => {
                        return Err(invalid_input(format!(
                        "Multiple marketplace entries matched '{pid}'; install it from the Hub UI."
                    )))
                    }
                };
                if entry["compatible"].as_bool() == Some(false) {
                    return Err(invalid_input(format!(
                        "Plugin '{pid}' is marked incompatible with this Hub."
                    )));
                }
                let install_url = entry["download_url"]
                    .as_str()
                    .filter(|u| u.starts_with("https://") && u.len() <= 512 && !u.contains(' '))
                    .ok_or_else(|| {
                        invalid_input(format!(
                            "Marketplace entry for '{pid}' has no valid https:// download_url."
                        ))
                    })?;
                let digest = entry["sha256"]
                    .as_str()
                    .filter(|h| valid_sha256(h))
                    .ok_or_else(|| {
                        invalid_input(format!(
                            "Marketplace entry for '{pid}' has no valid 64-character hex sha256 checksum."
                        ))
                    })?;
                let version = text(&entry["version"]);
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "action": "install",
                        "id": pid,
                        "version": version,
                        "download_url": install_url,
                        "sha256": digest,
                    }));
                }
                let resp = api.post(
                    "/api/plugins/install",
                    json!({"url": install_url, "sha256": digest}),
                )?;
                Ok(json!({
                    "ok": resp["ok"].as_bool().unwrap_or(true),
                    "action": "install",
                    "id": pid,
                    "version": version,
                    "message": text(&resp["message"]),
                }))
            }
            "uninstall" => {
                let pid = plugin_id
                    .filter(|s| valid_device_id(s))
                    .ok_or_else(|| invalid_input("A valid plugin id is required."))?;
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "action": "uninstall",
                        "id": pid,
                    }));
                }
                let resp = api.post("/api/plugins/uninstall", json!({"id": pid}))?;
                Ok(json!({
                    "ok": resp["ok"].as_bool().unwrap_or(true),
                    "id": pid,
                    "action": "uninstall",
                }))
            }
            "pull" => {
                let pid = plugin_id
                    .filter(|s| valid_device_id(s))
                    .ok_or_else(|| invalid_input("A valid plugin id is required."))?;
                if dry_run {
                    return Ok(json!({
                        "dry_run": true,
                        "sent": false,
                        "action": "pull",
                        "id": pid,
                    }));
                }
                let resp = api.post("/api/plugins/pull", json!({"id": pid}))?;
                Ok(json!({
                    "ok": resp["ok"].as_bool().unwrap_or(true),
                    "id": pid,
                    "action": "pull",
                    "message": text(&resp["message"]),
                }))
            }
            _ => Err(invalid_input(
                "action must be start, stop, restart, enable, disable, install, uninstall or pull.",
            )),
        },
        Operation::UpdateCheck { dry_run } => {
            if dry_run {
                let u = api.get("/api/update-status")?;
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "current_version": text(&u["current_version"]).or_else(|| text(&u["version"])),
                    "latest_version": text(&u["latest_version"]).or_else(|| text(&u["remote_version"])),
                    "update_available": u["update_available"].as_bool().or_else(|| u["has_update"].as_bool()),
                    "channel": text(&u["channel"]),
                    "ota_installable": u["ota_installable"].as_bool(),
                }));
            }
            // No custom repo or token overrides permitted through MCP.
            let resp = api.post("/api/update-check", json!({}))?;
            Ok(json!({
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "current_version": text(&resp["current_version"]),
                "remote_version": text(&resp["remote_version"]),
                "has_update": resp["has_update"].as_bool(),
                "update_available": resp["update_available"].as_bool(),
                "ota_installable": resp["ota_installable"].as_bool(),
                "channel": text(&resp["channel"]),
                "message": text_cap(&resp["message"], 200),
            }))
        }

        // ----------------------------------------------------------- Gap-Closure Reads
        Operation::RemoteConfig {
            slot,
            include_direct_buttons,
        } => {
            let slot = valid_slot(slot)?;
            let cfg = api.get(&format!("/api/rf/remote-config?slot={slot}"))?;
            let mut out = json!({
                "slot": slot,
                "model": text(&cfg["model"]),
                "has_screen": cfg["has_screen"].as_bool(),
                "supports_ota": cfg["supports_ota"].as_bool(),
                "in_sync": cfg["in_sync"].as_bool(),
                "brightness": cfg["brightness"].as_u64(),
                "timeout": cfg["timeout"].as_u64(),
                "touch_enabled": cfg["touchEnabled"].as_bool().or_else(|| cfg["touch"].as_bool()),
                "cap_buttons_enabled": cfg["capButtonsEnabled"].as_bool().or_else(|| cfg["cap_buttons"].as_bool()),
                "gyro_enabled": cfg["gyroEnabled"].as_bool().or_else(|| cfg["gyro"].as_bool()),
                "btn_backlight": cfg["btnBacklight"].as_u64().or_else(|| cfg["btn_backlight"].as_u64()),
                "night_start": cfg["nightStart"].as_u64().or_else(|| cfg["night_start"].as_u64()),
                "night_end": cfg["nightEnd"].as_u64().or_else(|| cfg["night_end"].as_u64()),
                "confirm_activity": cfg["confirmActivity"].as_bool().or_else(|| cfg["confirm_act"].as_bool()),
                "touch_sensitivity": cfg["touchSensitivity"].as_u64().or_else(|| cfg["touch_sensitivity"].as_u64()),
                "language": text(&cfg["language"]),
                "theme": text(&cfg["theme"]),
                "layout": text(&cfg["layout"]),
                "font_size": text(&cfg["fontSize"]).or_else(|| text(&cfg["font_size"])),
                "numpad_enabled": cfg["numpadEnabled"].as_bool(),
                "key_ack_enabled": cfg["keyAckEnabled"].as_bool().or_else(|| cfg["key_ack"].as_bool()),
                "long_press_ms": cfg["longPressMs"].as_u64().or_else(|| cfg["long_press_ms"].as_u64()),
                "double_press_ms": cfg["doublePressMs"].as_u64().or_else(|| cfg["double_press_ms"].as_u64()),
                "nav_keys_active": cfg["navKeysActive"].as_bool(),
                "usb_eth": cfg["usbEth"].as_bool().or_else(|| cfg["usbeth"].as_bool()),
            });
            if include_direct_buttons {
                if let Ok(db) = api.get(&format!("/api/rf/remote-direct-buttons?slot={slot}")) {
                    out["direct_buttons"] = json!({
                        "page1": db["page1"],
                        "page2": db["page2"],
                        "buttons": db["buttons"],
                    });
                }
            }
            Ok(out)
        }
        Operation::BtRemoteMapping => {
            let map = api.get("/api/remote-mapping")?;
            let remote_name = map.pointer("/remote/name").and_then(text);
            // Omit remote.bdaddr and keyboard.source strictly.
            Ok(json!({
                "remote_name": remote_name,
                "activities": sanitize_sections(&map["activities"]),
                "layers": sanitize_sections(&map["layers"]),
                "layerSlot": map["layerSlot"].as_u64(),
            }))
        }
        Operation::VirtualRemoteLayout => {
            let raw = api.get("/api/ui-remote-layout")?;
            let layouts = raw.get("layouts").cloned().unwrap_or_else(|| {
                if let Some(obj) = raw.as_object() {
                    let mut clean = obj.clone();
                    clean.remove("ok");
                    Value::Object(clean)
                } else {
                    json!({})
                }
            });
            Ok(json!({ "layouts": layouts }))
        }
        Operation::BackupSummary => {
            let disk = api.get("/api/disk-space").ok();
            let acts = api.get("/api/activities").ok();
            let inv = api.get("/api/inventory").ok();
            let plugins = api.get("/api/plugins").ok();
            let rf = api.get("/api/rf/status").ok();
            let bt = api.get("/api/bt-status").ok();

            let mut device_types: std::collections::BTreeMap<String, usize> =
                std::collections::BTreeMap::new();
            let device_count = inv
                .as_ref()
                .and_then(|v| v["devices"].as_array())
                .map(|arr| {
                    for d in arr {
                        let t = text(&d["type"]).unwrap_or_else(|| "Unknown".into());
                        *device_types.entry(t).or_default() += 1;
                    }
                    arr.len()
                });
            let activity_count = acts
                .as_ref()
                .and_then(|v| v["activities"].as_array())
                .map(Vec::len);
            let plugin_count = plugins
                .as_ref()
                .and_then(|v| v["plugins"].as_array())
                .map(Vec::len);
            let remotes_summary = rf
                .as_ref()
                .and_then(|v| v["slots"].as_array())
                .map(|slots| {
                    slots
                        .iter()
                        .filter(|r| {
                            r["active"] == true
                                || !matches!(r["model"].as_str(), None | Some("" | "unknown"))
                        })
                        .map(|r| {
                            json!({
                                "slot": r["slot"].as_u64(),
                                "model": text(&r["model_name"]).or_else(|| text(&r["model"])),
                                "in_sync": r["in_sync"].as_bool(),
                                "sync_pending": r["sync_pending"].as_bool(),
                            })
                        })
                        .collect::<Vec<_>>()
                });
            Ok(json!({
                "verified": true,
                "name": text(&status["hub_name"]),
                "version": text(&status["version"]),
                "config_size": {
                    "devices_bytes": status["devicesBytes"].as_u64(),
                    "config_max_bytes": status["configMaxBytes"].as_u64(),
                },
                "storage": disk.map(|d| json!({
                    "total_kb": d["total_kb"].as_u64(),
                    "free_kb": d["free_kb"].as_u64(),
                    "used_kb": d["used_kb"].as_u64(),
                    "percent_free": d["percent_free"].as_u64(),
                    "cache_total_kb": d["cache_total_kb"].as_u64(),
                    "cache_free_kb": d["cache_free_kb"].as_u64(),
                    "cache_percent_free": d["cache_percent_free"].as_u64(),
                })),
                "counts": {
                    "activities": activity_count,
                    "devices": device_count,
                    "devices_by_type": device_types,
                    "plugins": plugin_count,
                    "bt_known_hosts": bt.and_then(|b| b["hosts"].as_array().map(Vec::len)),
                },
                "remotes": remotes_summary,
                "note": "Redacted summary only. Full backup bundles contain Wi-Fi, MQTT, HTTP, and Bluetooth keys and are exported only in the Hub web UI or Setup app."
            }))
        }

        // ----------------------------------------------------------- Gap-Closure Controls
        Operation::SetRfLayer {
            slot,
            on,
            name,
            dry_run,
        } => {
            let slot = valid_slot(slot)?;
            if let Some(n) = &name {
                if n.is_empty()
                    || n.len() > 23
                    || !n
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
                    || n.bytes().all(|b| b.is_ascii_digit())
                {
                    return Err(invalid_input(
                        "layer name must be 1..23 chars of A-Z, a-z, 0-9, _ or - (and not digits only).",
                    ));
                }
            }
            if dry_run {
                let current = api.get("/api/rf/layer").ok().and_then(|l| {
                    l["slots"]
                        .as_array()?
                        .iter()
                        .find(|s| s["slot"].as_u64() == Some(u64::from(slot)))
                        .cloned()
                });
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "slot": slot,
                    "on": on,
                    "name": name,
                    "current": current.map(|s| json!({
                        "on": s["on"].as_bool(),
                        "activity": id(&s["activity"]),
                        "name": text(&s["name"]),
                    })),
                }));
            }
            let mut body = json!({"slot": slot, "on": if on { 1 } else { 0 }});
            if let Some(n) = &name {
                body["name"] = json!(n);
            }
            let resp = api.post("/api/rf/layer", body)?;
            let slot_state = resp["slots"].as_array().and_then(|arr| {
                arr.iter()
                    .find(|s| s["slot"].as_u64() == Some(u64::from(slot)))
                    .map(|s| {
                        json!({
                            "slot": slot,
                            "on": s["on"].as_bool(),
                            "activity": id(&s["activity"]),
                            "name": text(&s["name"]),
                        })
                    })
            });
            Ok(json!({
                "sent": true,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "slot_state": slot_state,
            }))
        }
        Operation::RemoteSleep { slot, dry_run } => {
            if slot > 6 {
                return Err(invalid_input("slot must be 0 (all remotes) or 1..6."));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "slot": slot,
                    "target": if slot == 0 { "all_remotes" } else { "single_slot" },
                }));
            }
            let resp = api.post(&format!("/api/rf/sleep?slot={slot}"), json!({}))?;
            Ok(json!({
                "sent": true,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "slot": resp["slot"].as_u64().unwrap_or(u64::from(slot)),
                "dispatched": resp["sent"].as_u64(),
                "status": text(&resp["status"]),
            }))
        }
        Operation::ActivityTestSequence { steps, dry_run } => {
            if steps.is_empty() {
                return Err(invalid_input("steps must contain at least 1 step."));
            }
            if steps.len() > 64 {
                return Err(invalid_input("steps cannot exceed 64 entries."));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "step_count": steps.len(),
                    "steps": sanitize_sequence(&Value::Array(steps)),
                }));
            }
            let resp = api.post("/api/activity-test-sequence", json!({"steps": steps}))?;
            Ok(json!({
                "sent": true,
                "ok": resp["ok"].as_bool().unwrap_or(true),
                "executed": resp["executed"].as_u64(),
            }))
        }

        // ----------------------------------------------------------- Gap-Closure Admin
        Operation::SaveRemoteConfig {
            slot,
            settings,
            direct_buttons,
            dry_run,
        } => {
            let slot = valid_slot(slot)?;
            if settings.is_none() && direct_buttons.is_none() {
                return Err(invalid_input(
                    "Provide settings and/or direct_buttons to update.",
                ));
            }
            let mut merged_out = None;
            let mut changed_keys = Vec::new();
            if let Some(patch) = settings {
                let patch_obj = patch
                    .as_object()
                    .ok_or_else(|| invalid_input("settings must be a JSON object."))?;
                // Read-merge-write so omitted settings are preserved instead of reset to defaults.
                let current = api.get(&format!("/api/rf/remote-config?slot={slot}"))?;
                let mut merged = serde_json::Map::new();
                for key in [
                    "brightness",
                    "timeout",
                    "touchEnabled",
                    "capButtonsEnabled",
                    "gyroEnabled",
                    "btnBacklight",
                    "nightStart",
                    "nightEnd",
                    "navToggleKey",
                    "navToggleMode",
                    "confirmActivity",
                    "touchSensitivity",
                    "usbEth",
                    "noScreen",
                    "debugLogging",
                    "language",
                    "theme",
                    "layout",
                    "fontSize",
                    "numpadEnabled",
                    "keyAckEnabled",
                    "longPressMs",
                    "doublePressMs",
                ] {
                    if let Some(v) = current.get(key) {
                        merged.insert(key.to_string(), v.clone());
                    }
                }
                for (k, v) in patch_obj {
                    changed_keys.push(k.clone());
                    merged.insert(k.clone(), v.clone());
                }
                merged_out = Some(Value::Object(merged));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "slot": slot,
                    "changed_settings": changed_keys,
                    "has_direct_buttons": direct_buttons.is_some(),
                }));
            }
            let mut status_out = None;
            if let Some(merged) = merged_out {
                let r = api.post(&format!("/api/rf/remote-config?slot={slot}"), merged)?;
                status_out = text(&r["status"]);
            }
            let mut direct_saved = false;
            if let Some(db) = direct_buttons {
                if !db.is_object() {
                    return Err(invalid_input("direct_buttons must be a JSON object."));
                }
                let r = api.post(&format!("/api/rf/remote-direct-buttons?slot={slot}"), db)?;
                direct_saved = r["ok"].as_bool().unwrap_or(true);
            }
            Ok(json!({
                "saved": true,
                "slot": slot,
                "changed_settings": changed_keys,
                "status": status_out,
                "direct_buttons_saved": direct_saved,
            }))
        }
        Operation::SaveBtRemoteMapping {
            mut mapping,
            dry_run,
        } => {
            if !mapping.is_object() {
                return Err(invalid_input("mapping must be a JSON object."));
            }
            if let Some(secret_key) = contains_secret_key(&mapping) {
                return Err(invalid_input(format!(
                    "Field \"{secret_key}\" is not permitted over MCP."
                )));
            }
            if mapping.pointer("/remote/bdaddr").is_some() || mapping.get("bdaddr").is_some() {
                return Err(invalid_input("Modifying bdaddr is not permitted over MCP."));
            }
            keep_unshown(&mut mapping, &api.get("/api/remote-mapping")?);
            let size = mapping.to_string().len();
            if size >= MAX_MAPPING_BYTES {
                return Err(invalid_input(format!(
                    "mapping exceeds the Hub's {MAX_MAPPING_BYTES}-byte limit ({size} bytes)."
                )));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "byte_size": size,
                }));
            }
            let resp = api.post("/api/remote-mapping-save", mapping)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "byte_size": size,
            }))
        }
        Operation::SaveVirtualRemoteLayout { layouts, dry_run } => {
            if !layouts.is_object() {
                return Err(invalid_input("layouts must be a JSON object."));
            }
            // The Hub stores the body as its file, which has the layouts under this key.
            // A client may also pass that whole file.
            let whole =
                layouts.as_object().is_some_and(|o| o.len() == 1) && layouts["layouts"].is_object();
            let layouts = if whole {
                layouts
            } else {
                json!({ "layouts": layouts })
            };
            let size = layouts.to_string().len();
            if size >= MAX_MAPPING_BYTES {
                return Err(invalid_input(format!(
                    "layouts exceeds the Hub's {MAX_MAPPING_BYTES}-byte limit ({size} bytes)."
                )));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "byte_size": size,
                }));
            }
            let resp = api.post("/api/ui-remote-layout", layouts)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "byte_size": size,
            }))
        }
        Operation::CommandsBatch {
            device_id,
            commands,
            dry_run,
        } => {
            if !valid_device_id(&device_id) {
                return Err(invalid_input("device_id contains invalid characters."));
            }
            if commands.is_empty() {
                return Err(invalid_input("commands must contain at least 1 entry."));
            }
            if let Some(secret_key) = contains_secret_key(&Value::Array(commands.clone())) {
                return Err(invalid_input(format!(
                    "Field \"{secret_key}\" is not permitted over MCP."
                )));
            }
            let body = json!({"deviceId": device_id, "commands": commands});
            let size = body.to_string().len();
            if size > 65_536 {
                return Err(invalid_input(format!(
                    "batch body exceeds the Hub's 64 KB limit ({size} bytes); split into smaller batches."
                )));
            }
            if dry_run {
                return Ok(json!({
                    "dry_run": true,
                    "sent": false,
                    "device_id": device_id,
                    "command_count": commands.len(),
                    "byte_size": size,
                }));
            }
            let resp = api.post("/api/commands-batch", body)?;
            Ok(json!({
                "saved": resp["ok"].as_bool().unwrap_or(true),
                "device_id": device_id,
                "count": resp["count"].as_u64(),
            }))
        }
    }
}
