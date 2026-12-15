//! A small blocking client for the Hub's HTTP API (docs/API.md). Every call runs on a background
//! thread of the app; the UI never waits on the network.
//!
//! Sign-in follows the Svelte app (`app/ui/src/lib/services/auth.ts`) and the Android app: the
//! password is used once to make a personal access token, the session is ended, and only the token
//! is kept (docs/API.md 11).

use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
};
use std::time::Duration;

use serde::{Deserialize, Deserializer, Serialize};
use serde_json::{Value, json};

#[derive(Debug, Clone, PartialEq)]
pub enum HubError {
    /// 401: no login, or the token no longer works.
    Unauthorized,
    /// 429 while the account is locked out; seconds to wait when the Hub says.
    Locked(Option<u64>),
    /// Any other answer that is not 2xx.
    Status(u16, String),
    /// No answer: wrong address, Hub off, or no permission to use the local network.
    Unreachable(String),
    /// An answer that is not what the API documents.
    Bad(String),
}

impl std::fmt::Display for HubError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            HubError::Unauthorized => write!(f, "Sign in again. Your Hub session ended."),
            HubError::Status(403, _) => write!(
                f,
                "Administrator required. Sign in as a Hub administrator to make this change."
            ),
            HubError::Status(502..=504, _) | HubError::Unreachable(_) => {
                write!(f, "Hub unavailable. Check your connection and try again.")
            }
            HubError::Locked(Some(s)) => write!(f, "Too many tries. Try again in {s} s."),
            HubError::Locked(None) => write!(f, "Too many tries. Try again later."),
            HubError::Status(code, msg) if msg.is_empty() => write!(f, "The Hub answered {code}"),
            HubError::Status(code, msg) => write!(f, "{msg} ({code})"),
            HubError::Bad(msg) => write!(f, "{msg}"),
        }
    }
}

pub type HubResult<T> = Result<T, HubError>;

/// How a key is sent: a whole tap, or the three parts of a held key.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum KeyAction {
    Tap,
    Press,
    Hold,
    Release,
}

impl KeyAction {
    pub fn name(self) -> Option<&'static str> {
        match self {
            KeyAction::Tap => None,
            KeyAction::Press => Some("press"),
            KeyAction::Hold => Some("hold"),
            KeyAction::Release => Some("release"),
        }
    }
}

fn agent(timeout: Duration) -> ureq::Agent {
    ureq::Agent::config_builder()
        .timeout_global(Some(timeout))
        .max_redirects(0)
        .http_status_as_error(false)
        .build()
        .into()
}

/// One Hub, at `origin` (`http://10.0.0.245:8089`), with the token to send if any.
#[derive(Clone)]
pub struct Hub {
    memory: ram::ConnectionRam,
    pub origin: String,
    token: Option<String>,
    agent: ureq::Agent,
    rejected: Arc<AtomicBool>,
    #[cfg(target_os = "android")]
    unit: Arc<std::sync::OnceLock<String>>,
}

#[cfg(target_os = "android")]
#[path = "../../gpui-android/companion/access.rs"]
mod android_access;

#[cfg(any(target_os = "android", all(test, not(target_vendor = "apple"))))]
#[path = "../../gpui-android/companion/updates.rs"]
mod android_updates;

#[path = "../../companion_ram.rs"]
mod ram;

impl Hub {
    pub fn same_connection(&self, other: &Self) -> bool {
        Arc::ptr_eq(&self.rejected, &other.rejected)
    }

    pub fn new(origin: &str, token: Option<String>) -> Self {
        Hub {
            memory: Default::default(),
            origin: origin.trim_end_matches('/').to_string(),
            token,
            agent: agent(Duration::from_secs(8)),
            rejected: Default::default(),
            #[cfg(target_os = "android")]
            unit: Default::default(),
        }
    }

    pub fn token(&self) -> Option<&str> {
        self.token.as_deref()
    }

    pub fn with_token(&self, token: Option<String>) -> Self {
        Hub {
            memory: if token == self.token {
                self.memory.clone()
            } else {
                Default::default()
            },
            rejected: if token == self.token {
                self.rejected.clone()
            } else {
                Default::default()
            },
            token,
            ..self.clone()
        }
    }

    // All workers for this grant stop together, including the native library bridge.
    pub fn rejected(&self) -> bool {
        self.rejected.load(Ordering::Acquire)
    }

    pub fn reject(&self) {
        if self.token.is_some() {
            self.rejected.store(true, Ordering::Release);
        }
    }

    fn url(&self, path: &str) -> String {
        format!("{}{}", self.origin, path)
    }

    fn call(
        &self,
        method: &str,
        path: &str,
        body: Option<&Value>,
        bearer: Option<&str>,
    ) -> HubResult<Value> {
        if normalize_origin(&self.origin).is_none() {
            return Err(HubError::Bad("Invalid Hub address.".into()));
        }
        let url = self.url(path);
        if self.rejected() {
            return Err(HubError::Unauthorized);
        }
        let token = bearer.or(self.token.as_deref());
        let auth = token.map(|t| format!("Bearer {t}"));
        let result = match method {
            "GET" => {
                let mut req = self.agent.get(&url);
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
            }
            "DELETE" => {
                let mut req = self.agent.delete(&url);
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
            }
            _ => {
                let mut req = self.agent.post(&url);
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                match body {
                    Some(b) => req.send_json(b),
                    None => req.send_empty(),
                }
            }
        };
        let mut response = result.map_err(|e| HubError::Unreachable(e.to_string()))?;
        let status = response.status().as_u16();
        if status == 401 && bearer.is_none() {
            self.reject();
            return Err(HubError::Unauthorized);
        }
        let text = response
            .body_mut()
            .read_to_string()
            .map_err(|e| HubError::Unreachable(e.to_string()))?;
        let value: Value = serde_json::from_str(&text).unwrap_or(Value::Null);
        match status {
            200..=299 => Ok(value),
            401 => Err(HubError::Unauthorized),
            429 => Err(HubError::Locked(
                value.get("retry_after").and_then(Value::as_u64),
            )),
            _ => Err(HubError::Status(
                status,
                value
                    .get("error")
                    .and_then(Value::as_str)
                    .unwrap_or_default()
                    .to_string(),
            )),
        }
    }

    pub fn get(&self, path: &str) -> HubResult<Value> {
        let value = self.call("GET", path, None, None)?;
        #[cfg(target_os = "android")]
        if path == "/api/status" {
            self.check_unit(value["hub_id"].as_str())?;
        }
        Ok(value)
    }

    pub fn post(&self, path: &str, body: Value) -> HubResult<Value> {
        #[cfg(target_os = "android")]
        self.check_edit(path, Some(&body))?;
        self.call("POST", path, Some(&body), None)
    }

    /// A POST that may take up to `wait`: a plugin install, which the Hub downloads first.
    pub fn post_waiting(&self, path: &str, body: Value, wait: Duration) -> HubResult<Value> {
        let slow = Hub {
            agent: agent(wait),
            ..self.clone()
        };
        slow.post(path, body)
    }

    /// One request the remotes screen describes (`hng_remotes::api`): its status and body.
    pub fn raw(&self, call: &hng_remotes::api::Call) -> Result<(u16, Vec<u8>), String> {
        self.raw_json(
            call.timeout,
            call.path,
            matches!(call.method, hng_remotes::api::Method::Get),
            call.body.as_deref(),
        )
    }

    pub fn plugin_raw(&self, call: &hng_plugins::api::Call) -> Result<(u16, Vec<u8>), String> {
        self.raw_json(
            call.timeout,
            call.path,
            matches!(call.method, hng_plugins::api::Method::Get),
            call.body.as_deref(),
        )
    }

    fn raw_json(
        &self,
        timeout: Duration,
        path: &str,
        get: bool,
        body: Option<&str>,
    ) -> Result<(u16, Vec<u8>), String> {
        if self.rejected() {
            return Ok((401, Vec::new()));
        }
        #[cfg(target_os = "android")]
        if !get {
            self.check_edit(path, None).map_err(|e| e.to_string())?;
        }
        let agent = agent(timeout);
        let url = self.url(path);
        let auth = self.token.as_deref().map(|t| format!("Bearer {t}"));
        let result = match get {
            true => {
                let mut req = agent.get(&url);
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.call()
            }
            false => {
                let mut req = agent.post(&url).header("Content-Type", "application/json");
                if let Some(a) = &auth {
                    req = req.header("Authorization", a);
                }
                req.send(body.unwrap_or_default())
            }
        };
        let mut response = result.map_err(|e| e.to_string())?;
        let status = response.status().as_u16();
        if status == 401 {
            self.reject();
            return Ok((status, Vec::new()));
        }
        let body = response
            .body_mut()
            .read_to_vec()
            .map_err(|e| e.to_string())?;
        Ok((status, body))
    }

    // ---- The Hub itself (docs/API.md 1.2, 2) ---------------------------------------------------

    /// `GET /api/status`: its name, version and whether an update runs. Any session.
    pub fn status(&self, sources: &crate::discovery::MemorySources) -> HubResult<HubStatus> {
        self.status_from(self.get("/api/status")?, sources, || {
            self.get("/api/system-info")
        })
    }

    pub(crate) fn status_from(
        &self,
        raw: Value,
        sources: &crate::discovery::MemorySources,
        legacy: impl FnOnce() -> HubResult<Value>,
    ) -> HubResult<HubStatus> {
        let mut status: HubStatus = parse(raw.clone())?;
        let id = raw["hub_id"]
            .as_str()
            .filter(|s| crate::discovery::identity(s));
        let authenticated = self.token.is_some() && raw["auth_enabled"] != false;
        if authenticated {
            status.authenticated_id = id.map(str::to_owned);
        }
        let direct = ram::label(&raw);
        let prior = id.and_then(|v| sources.prior(v, std::time::Instant::now()));
        if authenticated && direct != "RAM unknown" {
            status.ram = direct;
            status.confirmed_id = id.map(str::to_owned);
        } else if let Some(label) = prior {
            status.ram = label;
        } else if authenticated {
            status.ram = self.memory.read(&raw, || match legacy() {
                Err(HubError::Unauthorized) => Err(HubError::Unauthorized),
                Ok(value) if value.get("hub_id").is_some() && value["hub_id"] != raw["hub_id"] => {
                    Ok(Value::Null)
                }
                result => Ok(result.unwrap_or(Value::Null)),
            })?;
            if status.ram != "RAM unknown" {
                status.confirmed_id = id.map(str::to_owned);
            }
        } else {
            status.ram = direct;
        }
        Ok(status)
    }

    /// `GET /api/update-status`: what it runs and what it could update to. Admin.
    pub fn update_status(&self) -> HubResult<UpdateStatus> {
        parse(self.get("/api/update-status")?)
    }

    /// `POST /api/update-check`: asks the update source for a newer release. Admin; the Hub
    /// downloads the release's version file first.
    pub fn update_check(&self) -> HubResult<UpdateStatus> {
        parse(self.post_waiting("/api/update-check", json!({}), Duration::from_secs(45))?)
    }

    /// `POST /api/update-apply`: the Hub downloads, checks and installs the release, then
    /// restarts its services. Admin. Gives the id of this run when the Hub has one.
    pub fn update_apply(&self) -> HubResult<Option<String>> {
        let answer = self.post_waiting("/api/update-apply", json!({}), Duration::from_secs(20))?;
        Ok(answer
            .get("update_run")
            .and_then(Value::as_str)
            .map(str::to_string))
    }

    // ---- Remote -------------------------------------------------------------------------------

    /// `GET /api/auth/me` with the current token.
    pub fn me(&self) -> HubResult<Me> {
        parse(self.get("/api/auth/me")?)
    }

    pub fn activities(&self) -> HubResult<ActivityList> {
        parse(self.get("/api/activities")?)
    }

    pub fn current(&self) -> HubResult<CurrentActivity> {
        parse(self.get("/api/activity")?)
    }

    pub fn devices(&self) -> HubResult<Vec<Device>> {
        #[derive(Deserialize)]
        struct Inventory {
            #[serde(default)]
            devices: Vec<Device>,
        }
        Ok(parse::<Inventory>(self.get("/api/inventory")?)?.devices)
    }

    pub fn start(&self, activity_id: &str) -> HubResult<()> {
        self.post("/api/activity", json!({ "activity": activity_id }))
            .map(|_| ())
    }

    pub fn power_off(&self) -> HubResult<()> {
        self.post("/api/poweroff", json!({})).map(|_| ())
    }

    /// Sends a device command as a person's press (`live`, docs/API.md 5.4). `Tap` is one whole
    /// keystroke; `Press`, `Hold` and `Release` keep a key down so the Hub repeats it as the
    /// device's own remote does, until the release (or 600 ms without a hold).
    pub fn send(&self, device_id: &str, command: &str, action: KeyAction) -> HubResult<()> {
        let mut body = json!({ "deviceId": device_id, "command": command, "live": true });
        if let Some(action) = action.name() {
            body["action"] = json!(action);
        }
        self.post("/api/ir-send", body).map(|_| ())
    }

    /// The Hub's key setup for its touchscreen remote (docs/API.md 7.6), from the slot of the
    /// paired remote with a screen. `Ok(None)` when this login may not read it or the Hub has
    /// none: the app then guesses every key.
    pub fn remote_map(&self) -> HubResult<Option<Value>> {
        let slot = match self.get("/api/rf/status") {
            Ok(status) => crate::setup::pick_slot(&status),
            Err(HubError::Unauthorized) => return Err(HubError::Unauthorized),
            Err(_) => 1,
        };
        match self.get(&format!("/api/rf-mapping?slot={slot}")) {
            Ok(map) => Ok(Some(map)),
            Err(HubError::Unauthorized) => Err(HubError::Unauthorized),
            Err(HubError::Unreachable(e)) => Err(HubError::Unreachable(e)),
            Err(_) => Ok(None),
        }
    }

    /// The end of one of the Hub's logs (`GET /api/logs`, docs/API.md 1.7), for a problem report.
    pub fn logs(&self, source: &str) -> HubResult<String> {
        let v = self.get(&format!("/api/logs?source={source}"))?;
        v.get("logs")
            .and_then(Value::as_str)
            .map(str::to_string)
            .ok_or_else(|| HubError::Bad("No log in the answer".into()))
    }

    /// Help (docs/API.md 4.11): the Hub sends the running activity's commands again, except power
    /// toggles, and returns the devices with only a toggle, to ask whether each is on.
    pub fn help(&self) -> HubResult<Vec<ToggleDevice>> {
        #[derive(Deserialize)]
        struct Answer {
            #[serde(default, rename = "toggleDevices")]
            toggle_devices: Vec<ToggleDevice>,
        }
        Ok(parse::<Answer>(self.post("/api/activity/help", json!({}))?)?.toggle_devices)
    }

    /// Answers Help's question for one device: `on: false` sends its power toggle.
    pub fn help_answer(&self, device: &str, on: bool) -> HubResult<()> {
        self.post(
            "/api/activity/help/answer",
            json!({ "device": device, "on": on }),
        )
        .map(|_| ())
    }

    // ---- Sign-in ------------------------------------------------------------------------------

    /// Signs in with the password once and returns what to keep. `Ok(None)`: authentication is off
    /// on this Hub, so there is nothing to keep.
    pub fn sign_in(
        &self,
        username: &str,
        password: &str,
        token_name: &str,
    ) -> HubResult<Option<StoredLogin>> {
        self.authenticate(username, password, Some(token_name))
    }

    /// A temporary sign-in must never request a personal access token.
    pub fn sign_in_once(&self, username: &str, password: &str) -> HubResult<Option<StoredLogin>> {
        self.authenticate(username, password, None)
    }

    fn authenticate(
        &self,
        username: &str,
        password: &str,
        token_name: Option<&str>,
    ) -> HubResult<Option<StoredLogin>> {
        let anon = self.with_token(None);
        match anon.me() {
            Ok(me) if !me.auth_enabled => return Ok(None),
            Ok(_) | Err(HubError::Unauthorized) => {}
            Err(e) => return Err(e),
        }
        let login = anon.call(
            "POST",
            "/api/auth/token",
            Some(&json!({ "username": username, "password": password })),
            None,
        )?;
        let session = str_field(&login, "access_token")
            .ok_or_else(|| HubError::Bad("The Hub sent no token".into()))?;
        let username = str_field(&login, "username").unwrap_or_else(|| username.to_string());
        // A token response is not proof the Hub checked credentials. Probe before
        // persisting anything or asking for a long-lived token.
        let account = anon.with_token(Some(session.clone())).me()?;
        if !account.verified() {
            return Err(HubError::Bad("The Hub didn’t verify this login.".into()));
        }
        let policy = account.lifecycle;
        let issued_seconds = login["expires_in"].as_u64().filter(|v| *v > 0);
        let role = account
            .role
            .or_else(|| str_field(&login, "role"))
            .unwrap_or_else(|| "user".into());

        let unit = if token_name.is_some() || cfg!(target_os = "android") {
            let status = anon.call("GET", "/api/status", None, Some(&session))?;
            str_field(&status, "hub_id").filter(|id| crate::store::factory_id(id))
        } else {
            None
        };
        #[cfg(target_os = "android")]
        if let Some(expected) = crate::store::saved_hubs().into_iter()
            .find(|h| h.origin == self.origin).and_then(|h| h.unit)
            && unit.as_deref() != Some(expected.as_str())
        {
            let _ = anon.call("POST", "/api/auth/logout", None, Some(&session));
            return Err(HubError::Bad("This address belongs to a different Hub. Check the address and select your Hub again.".into()));
        }
        #[cfg(target_os = "android")]
        if let Err(e) = self.check_unit(unit.as_deref()) {
            let _ = anon.call("POST", "/api/auth/logout", None, Some(&session));
            return Err(e);
        }
        let Some(token_name) = token_name.filter(|_| unit.is_some()) else {
            return Ok(Some(StoredLogin {
                unit,
                policy,
                issued_seconds,
                token: session,
                token_id: None,
                username,
                role,
            }));
        };
        let temporary = StoredLogin {
            unit, policy, issued_seconds, token: session, token_id: None, username, role,
        };
        let result = self.personal_login(&temporary, token_name);
        if matches!(&result, Err(HubError::Status(403, _))) {
            return Ok(Some(StoredLogin {
                unit: if cfg!(target_os = "android") { temporary.unit } else { None },
                ..temporary
            }));
        }
        let _ = anon.revoke(&temporary);
        result
    }

    fn personal_login(&self, temporary: &StoredLogin, token_name: &str) -> HubResult<Option<StoredLogin>> {
        let anon = self.with_token(None);
        let StoredLogin { unit, policy, token: session, username, role, .. } = temporary.clone();
        let made = anon.call(
            "POST",
            "/api/auth/tokens",
            Some(&json!({ "name": token_name, "role": role })),
            Some(&session),
        );
        match made {
            Ok(made) => {
                let token = str_field(&made, "token")
                    .ok_or_else(|| HubError::Bad("The Hub sent no token".into()));
                let id = str_field(&made, "id")
                    .filter(|id| {
                        id.len() == 12
                            && id
                                .strip_prefix("tok_")
                                .is_some_and(|s| s.bytes().all(|b| b.is_ascii_hexdigit()))
                    })
                    .ok_or_else(|| HubError::Bad("The Hub returned an invalid token ID.".into()))?;
                let token = token?;
                if token.len() != 36
                    || !token
                        .strip_prefix("pat_")
                        .is_some_and(|s| s.bytes().all(|b| b.is_ascii_hexdigit()))
                {
                    return Err(HubError::Bad("Invalid device token.".into()));
                }
                let grant = StoredLogin {
                    unit,
                    token,
                    policy,
                    issued_seconds: None,
                    token_id: Some(id),
                    role: str_field(&made, "role").unwrap_or(role.clone()),
                    username: username.clone(),
                };
                #[cfg(target_os = "android")]
                {
                    // A successful issue response alone is not a usable grant.
                    let check = anon.with_token(Some(grant.token.clone()));
                    let verified = check.me().is_ok_and(|me| me.verified() && me.role.as_deref() == Some(grant.role.as_str()))
                        && check.get("/api/status").is_ok_and(|s| s["hub_id"].as_str() == grant.unit.as_deref());
                    if !verified {
                        let _ = anon.revoke(&grant);
                        return Err(HubError::Bad("Couldn’t verify the new login on this Hub. Try signing in once.".into()));
                    }
                }
                Ok(Some(grant))
            }
            Err(HubError::Status(409, msg)) if msg.to_lowercase().contains("authentication") => Ok(None),
            Err(e) => Err(e),
        }
    }

    /// Android postpones issuance until the selected screen still owns the session.
    /// Call this on a worker, after the UI has rechecked its generation.
    pub fn persist_login(&self, login: StoredLogin) -> (StoredLogin, Result<(), String>) {
        #[cfg(target_os = "android")]
        { self.android_remember(login) }
        #[cfg(not(target_os = "android"))]
        {
            let saved = crate::store::save_login(&self.origin, &login);
            (login, saved)
        }
    }

    /// A local deletion, an empty response or a rejected bearer cannot confirm revocation.
    pub fn revoke(&self, login: &StoredLogin) -> HubResult<()> {
        let anon = self.with_token(None);
        let reply = match &login.token_id {
            Some(id) => anon.call(
                "DELETE",
                &format!("/api/auth/tokens?id={}", encode(id)),
                None,
                Some(&login.token),
            ),
            None if login.token.starts_with("pat_") => {
                return Err(HubError::Bad("Missing token ID.".into()));
            }
            None => anon.call("POST", "/api/auth/logout", None, Some(&login.token)),
        }?;
        if reply.get("ok").and_then(Value::as_bool) == Some(true) {
            Ok(())
        } else {
            Err(HubError::Bad("The Hub didn’t confirm sign-out.".into()))
        }
    }
}

/// Name of the app's access token: "Harmony-NG app (<device>, <date>)", at most 63 bytes, as the
/// Svelte app names it (`appTokenName`).
/// A device Help asks about: its power command is a toggle.
#[derive(Clone, Debug, Deserialize, PartialEq)]
pub struct ToggleDevice {
    #[serde(deserialize_with = "id")]
    pub id: String,
    pub name: String,
}

pub fn token_name(device: &str, date: &str) -> String {
    const MAX: usize = 63;
    if cfg!(target_os = "android") {
        return format!("Harmony-NG Companion (Android {date})");
    }
    let fixed = format!("Harmony-NG app (, {date})").len();
    let mut room = MAX.saturating_sub(fixed + 1);
    let mut cut = String::new();
    for ch in device.trim().chars() {
        if ch.len_utf8() > room {
            break;
        }
        room -= ch.len_utf8();
        cut.push(ch);
    }
    let cut = cut.trim();
    if cut.is_empty() {
        format!("Harmony-NG app ({date})")
    } else {
        format!("Harmony-NG app ({cut}, {date})")
    }
}

fn encode(s: &str) -> String {
    s.bytes()
        .map(|b| match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => {
                (b as char).to_string()
            }
            _ => format!("%{b:02X}"),
        })
        .collect()
}

fn str_field(v: &Value, key: &str) -> Option<String> {
    v.get(key)
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
        .map(str::to_string)
}

fn parse<T: for<'de> Deserialize<'de>>(v: Value) -> HubResult<T> {
    serde_json::from_value(v).map_err(|e| HubError::Bad(format!("Unexpected answer: {e}")))
}

/// What is kept in the Keychain for one Hub; the same JSON as the Svelte app's `StoredLogin`.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StoredLogin {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub unit: Option<String>,
    // Per-connection metadata. Never reconstruct a deadline from a saved credential.
    #[serde(skip)]
    pub policy: Option<AccessPolicy>,
    #[serde(skip)]
    pub issued_seconds: Option<u64>,
    pub token: String,
    pub token_id: Option<String>,
    pub username: String,
    pub role: String,
}

/// What `GET /api/status` says of the Hub, as far as the Hubs screen shows it.
#[derive(Clone, Debug, Default, Deserialize)]
pub struct HubStatus {
    #[serde(skip)]
    pub ram: &'static str,
    #[serde(skip)]
    pub confirmed_id: Option<String>,
    #[serde(skip)]
    pub authenticated_id: Option<String>,
    #[serde(default)]
    pub hub_name: Option<String>,
    /// Harmony-NG's version.
    #[serde(default)]
    pub version: Option<String>,
    #[serde(default)]
    pub free_kb: Option<u64>,
    #[serde(default)]
    pub total_kb: Option<u64>,
}

/// `GET /api/update-status` and the answer of `POST /api/update-check` (docs/API.md 2.1, 2.2).
#[derive(Clone, Debug, Default, Deserialize)]
pub struct UpdateStatus {
    #[serde(default)]
    pub current_version: Option<String>,
    /// The newest release the update source has.
    #[serde(default)]
    pub remote_version: Option<String>,
    /// The Hub's own rule: also the way back from a development build. Never compare versions.
    #[serde(default)]
    pub update_available: bool,
    /// `false`: the release is shown but installs with the release bundle, from a computer.
    #[serde(default = "yes")]
    pub ota_installable: bool,
    #[serde(default)]
    pub release_url: Option<String>,
    /// The next major version, installed from a computer only; `""` when none.
    #[serde(default)]
    pub next_major_version: Option<String>,
    #[serde(default)]
    pub channel: Option<String>,
    #[serde(default)]
    pub updating: bool,
    /// `idle`, `running`, `restarting`, `failed`.
    #[serde(default)]
    pub update_state: Option<String>,
    /// The update's last line of output while it runs.
    #[serde(default)]
    pub update_step: Option<String>,
    #[serde(default)]
    pub update_error: Option<String>,
    #[serde(default)]
    pub update_target: Option<String>,
    /// The check's sentence (`POST /api/update-check` only).
    #[serde(default)]
    pub message: Option<String>,
}

impl UpdateStatus {
    pub fn state(&self) -> &str {
        self.update_state.as_deref().unwrap_or("idle")
    }

    /// A release this phone can install: newer by the Hub's rule, and an online update.
    pub fn installable(&self) -> bool {
        #[cfg(target_os = "android")]
        if !self.android_forward() || self.state() != "idle" {
            return false;
        }
        self.update_available && self.ota_installable && !self.updating
    }

    /// A newer major version, installed from a computer.
    pub fn next_major(&self) -> Option<&str> {
        self.next_major_version.as_deref().filter(|v| !v.is_empty())
    }
}

#[derive(Clone, Debug, Deserialize)]
pub struct Me {
    pub role: Option<String>,
    #[serde(default, deserialize_with = "optional_policy")]
    pub lifecycle: Option<AccessPolicy>,
    #[serde(default = "yes")]
    pub auth_enabled: bool,
    #[serde(default)]
    pub authenticated: bool,
}

impl Me {
    pub fn verified(&self) -> bool {
        self.auth_enabled && self.authenticated
    }
}

#[derive(Clone, Copy, Debug, Deserialize, PartialEq)]
pub struct AccessPolicy {
    version: u32,
    session_ttl_seconds: u64,
    session_sliding: bool,
    pub pat_expires: bool,
}

impl AccessPolicy {
    pub fn session_limit(self) -> String {
        let seconds = self.session_ttl_seconds;
        let duration = if seconds % 3600 == 0 {
            format!("{} h", seconds / 3600)
        } else {
            format!("{seconds} s")
        };
        let rule = if self.session_sliding {
            "sliding"
        } else {
            "from sign-in"
        };
        format!("{duration} {rule}")
    }
}

fn optional_policy<'de, D: Deserializer<'de>>(d: D) -> Result<Option<AccessPolicy>, D::Error> {
    let value = Value::deserialize(d)?;
    Ok(serde_json::from_value::<AccessPolicy>(value)
        .ok()
        .filter(|p| p.version == 1 && p.session_ttl_seconds > 0))
}

fn yes() -> bool {
    true
}

#[path = "hub/activities.rs"]
mod activities;
pub use activities::{Activity, ActivityList, sorted_activities};
use activities::{id, optional_id};

/// `state`: 0 idle, 1 starting, 2 running, 3 stopping (docs/API.md 4.2). Also the `activity_state`
/// event of the WebSocket (10.8), which has the same shape.
#[derive(Clone, Debug, Default, Deserialize, PartialEq)]
pub struct CurrentActivity {
    #[serde(deserialize_with = "id")]
    pub activity: String,
    #[serde(default)]
    pub state: i64,
    /// The request waiting behind the running transition, if any.
    #[serde(default, deserialize_with = "optional_id")]
    pub queued: Option<String>,
}

/// One step of an activity switch, from the `activity_progress` event (docs/API.md 10.9).
#[derive(Clone, Debug, Default, Deserialize, PartialEq)]
pub struct Progress {
    #[serde(default, rename = "activityId", deserialize_with = "id")]
    pub activity: String,
    #[serde(default, rename = "stateCode")]
    pub state: i64,
    #[serde(default, rename = "currentStep")]
    pub step: u32,
    #[serde(default, rename = "totalSteps")]
    pub total: u32,
    #[serde(default, rename = "stepDesc")]
    pub desc: String,
    #[serde(default)]
    pub error: Option<i64>,
}

/// What a state source says about a device (docs/API.md 13.5). `None` means not known.
#[derive(Clone, Debug, Default, Deserialize, PartialEq)]
pub struct DeviceState {
    #[serde(deserialize_with = "id")]
    pub device: String,
    #[serde(default)]
    pub removed: bool,
    #[serde(default)]
    pub available: Option<bool>,
    #[serde(default)]
    pub power: Option<String>,
    #[serde(default)]
    pub input: Option<String>,
    #[serde(default)]
    pub volume: Option<f64>,
    #[serde(default)]
    pub muted: Option<bool>,
    #[serde(default)]
    pub playing: Option<String>,
    #[serde(default)]
    pub app: Option<String>,
}

impl DeviceState {
    /// Short facts for the state strip: "on", "HDMI 2", "Vol 35", "Muted", "Playing", "Netflix".
    pub fn facts(&self) -> Vec<String> {
        let mut out = Vec::new();
        if self.available == Some(false) {
            out.push("state unknown".to_string());
            return out;
        }
        if let Some(p) = self.power.as_deref().filter(|p| !p.is_empty()) {
            out.push(p.to_string());
        }
        if let Some(i) = self.input.as_deref().filter(|i| !i.is_empty()) {
            out.push(i.to_string());
        }
        if self.muted == Some(true) {
            out.push("Muted".into());
        } else if let Some(v) = self.volume {
            out.push(format!("Vol {}", (v * 100.).round() as i64));
        }
        if let Some(p) = self.playing.as_deref().filter(|p| !p.is_empty()) {
            let mut c = p.chars();
            let word: String = c
                .next()
                .map(|f| f.to_uppercase().chain(c).collect())
                .unwrap_or_default();
            out.push(word);
        }
        if let Some(a) = self.app.as_deref().filter(|a| !a.is_empty()) {
            out.push(a.to_string());
        }
        out
    }
}

impl CurrentActivity {
    pub fn running_id(&self) -> Option<&str> {
        (self.activity != "-1" && !self.activity.is_empty()).then_some(self.activity.as_str())
    }
}

#[derive(Clone, Debug, Deserialize)]
pub struct Device {
    #[serde(deserialize_with = "id")]
    pub id: String,
    #[serde(default)]
    pub name: String,
    #[serde(default, rename = "hideOnRemote")]
    pub hide_on_remote: bool,
    #[serde(default, rename = "hideInDevicesTab")]
    pub hide_in_devices_tab: bool,
    #[serde(default, rename = "type")]
    pub kind: String,
    #[serde(default)]
    pub model: String,
    /// The Bluetooth host this device is (or is linked to): keys and text can be typed into it.
    #[serde(default)]
    pub bdaddr: String,
    #[serde(default)]
    pub commands: Vec<Value>,
}

impl Device {
    /// Command names once each; entries are objects or, on old files, names.
    pub fn command_names(&self) -> Vec<String> {
        let mut names: Vec<String> = Vec::new();
        for c in &self.commands {
            let name = match c {
                Value::String(s) => Some(s.as_str()),
                Value::Object(o) => o.get("name").and_then(Value::as_str),
                _ => None,
            };
            if let Some(n) = name.filter(|n| !n.is_empty())
                && !names.iter().any(|x| x == n)
            {
                names.push(n.to_string());
            }
        }
        names
    }
}

/// The activity's devices in its own order, without those hidden on the remote.
pub fn activity_devices(activity: &Activity, devices: &[Device]) -> Vec<Device> {
    let mut out: Vec<Device> = Vec::new();
    for id in &activity.device_ids {
        if let Some(d) = devices.iter().find(|d| &d.id == id)
            && !d.hide_on_remote
            && !out.iter().any(|o| o.id == d.id)
        {
            out.push(d.clone());
        }
    }
    out
}

/// Turns what a person typed into an origin: `10.0.0.5` → `http://10.0.0.5:8089`.
pub fn normalize_origin(input: &str) -> Option<String> {
    let s = input.trim().trim_end_matches('/');
    #[cfg(all(target_os = "android", feature = "lab"))]
    if !matches!(s, "http://127.0.0.1:18189" | "127.0.0.1:18189") { return None; }
    if s.is_empty() || s.contains(' ') {
        return None;
    }
    let with_scheme = if s.starts_with("http://") || s.starts_with("https://") {
        s.to_string()
    } else {
        format!("http://{s}")
    };
    let after = with_scheme.split_once("://")?.1;
    let uri = with_scheme.parse::<ureq::http::Uri>().ok()?;
    #[cfg(all(target_os = "android", not(feature = "lab")))]
    if !crate::android::hub_address(uri.host()?) {
        return None;
    }
    if uri
        .host()?
        .trim_end_matches('.')
        .eq_ignore_ascii_case("harmony-ng.downwithmusk.ca")
        || after.contains(['/', '@', '#', '?', '%', '\\'])
    {
        return None;
    }
    let has_port = after
        .rsplit_once(':')
        .is_some_and(|(_, p)| !p.is_empty() && p.chars().all(|c| c.is_ascii_digit()));
    Some(if has_port {
        with_scheme
    } else {
        format!("{with_scheme}:8089")
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn memory_is_scoped_to_current_hub_and_session() {
        let first = Hub::new("http://first.invalid", None);
        assert!(first.same_connection(&first.clone()));
        assert!(!first.same_connection(&Hub::new("http://second.invalid", None)));
        assert!(!first.same_connection(&Hub::new(&first.origin, None)));
        assert!(!first.same_connection(&first.with_token(Some("fixture".into()))));
    }

    #[test]
    fn origins() {
        assert_eq!(
            normalize_origin("10.0.0.5").as_deref(),
            Some("http://10.0.0.5:8089")
        );
        assert_eq!(
            normalize_origin(" http://hub.local:80/ ").as_deref(),
            Some("http://hub.local:80")
        );
        assert_eq!(
            normalize_origin("https://HARMONY-NG.downwithmusk.ca.:443"),
            None
        );
        assert_eq!(normalize_origin("http://name@hub.local"), None);
        assert_eq!(normalize_origin(""), None);
        assert_eq!(normalize_origin("http://x/y"), None);
    }

    #[test]
    fn token_names_fit() {
        assert_eq!(
            token_name("iPhone", "2026-12-11"),
            "Harmony-NG app (iPhone, 2026-12-11)"
        );
        assert_eq!(token_name("", "2026-12-11"), "Harmony-NG app (2026-12-11)");
        assert!(token_name(&"é".repeat(80), "2026-12-11").len() <= 63);
    }

    #[test]
    fn hidden_network_copy_still_resolves_by_id() {
        let devices: Vec<Device> = serde_json::from_str(
            r#"[{"id":3,"name":"TV"},{"id":8,"hideOnRemote":true,"hideInDevicesTab":true}]"#,
        )
        .unwrap();
        assert_eq!(devices.iter().filter(|d| !d.hide_in_devices_tab).count(), 1);
        assert!(devices.iter().any(|d| d.id == "8" && d.hide_on_remote));
    }

    #[test]
    fn models_parse() {
        let list: ActivityList = serde_json::from_value(json!({
            "activities": [
                {"id": 2, "name": "B", "order": 2, "deviceIds": ["1", 7]},
                {"id": "1", "name": "A", "order": 1}
            ],
            "currentId": "-1", "state": 0
        }))
        .unwrap();
        let sorted = sorted_activities(list.activities);
        assert_eq!(sorted[0].name, "A");
        assert_eq!(sorted[1].device_ids, vec!["1", "7"]);

        let d: Device = serde_json::from_value(json!({
            "id": "7", "name": "TV",
            "commands": [{"name": "PowerOn"}, "Mute", {"name": "PowerOn"}, {"x": 1}]
        }))
        .unwrap();
        assert_eq!(d.command_names(), vec!["PowerOn", "Mute"]);

        let cur: CurrentActivity =
            serde_json::from_value(json!({"activity": "-1", "state": 0})).unwrap();
        assert_eq!(cur.running_id(), None);
    }

    #[test]
    fn events_parse() {
        let state: CurrentActivity = serde_json::from_value(json!({
            "type": "activity_state", "activity": "12", "state": 1, "queued": "-1"
        }))
        .unwrap();
        assert_eq!(state.queued.as_deref(), Some("-1"));
        let state: CurrentActivity =
            serde_json::from_value(json!({"activity": 12, "state": 2, "queued": null})).unwrap();
        assert_eq!(
            (state.running_id(), state.queued.as_deref()),
            (Some("12"), None)
        );

        let p: Progress = serde_json::from_value(json!({
            "type": "activity_progress", "activityId": "12", "stateCode": 1,
            "currentStep": 2, "totalSteps": 6, "stepDesc": "TV PowerOn"
        }))
        .unwrap();
        assert_eq!((p.step, p.total, p.desc.as_str()), (2, 6, "TV PowerOn"));

        let s: DeviceState = serde_json::from_value(json!({
            "device": "3", "source": "ha", "available": true, "power": "on", "input": "HDMI 2",
            "volume": 0.35, "muted": false, "playing": "playing", "app": null
        }))
        .unwrap();
        assert_eq!(s.facts(), vec!["on", "HDMI 2", "Vol 35", "Playing"]);
        let gone: DeviceState =
            serde_json::from_value(json!({"device": "7", "removed": true})).unwrap();
        assert!(gone.removed);
    }

    #[test]
    fn lifecycle_is_optional_and_never_proves_authentication() {
        for raw in [
            json!(null),
            json!({"version":2}),
            json!({"version":1,"pat_expires":"no"}),
        ] {
            let me: Me = serde_json::from_value(
                json!({"auth_enabled":true,"authenticated":true,"lifecycle":raw}),
            )
            .unwrap();
            assert!(me.verified() && me.lifecycle.is_none());
        }
        let me: Me = serde_json::from_value(json!({
            "auth_enabled": false, "authenticated": true,
            "lifecycle": {
                "version": 1, "session_ttl_seconds": 86400,
                "session_sliding": false, "pat_expires": false, "other": 1
            }
        }))
        .unwrap();
        assert!(!me.verified());
        assert_eq!(me.lifecycle.unwrap().session_limit(), "24 h from sign-in");
    }

    #[test]
    fn stored_login_matches_svelte_shape() {
        let v = serde_json::to_value(StoredLogin {
            unit: None,
            policy: None,
            issued_seconds: Some(86400),
            token: "pat_x".into(),
            token_id: Some("tok_1".into()),
            username: "avi".into(),
            role: "admin".into(),
        })
        .unwrap();
        assert_eq!(
            v,
            json!({"token": "pat_x", "tokenId": "tok_1", "username": "avi", "role": "admin"})
        );
    }
}
