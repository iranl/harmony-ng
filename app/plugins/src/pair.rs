//! Setting up a device a plugin controls, with no web UI: its settings (the plugin manifest's
//! `device_definition`), its pairing (`POST /api/plugins/pair`, `docs/PLUGINS.md`), then the
//! Hub device (`POST /ir/new-device`, as the web UI saves it).
//!
//! Two things the web UI gets wrong and the apps do not: a `listen` pairing that
//! `requires_host` (wol's Find MAC) is sent its host, and the settings a pairing returns
//! (`config`) are kept.

use serde::Deserialize;
use serde_json::{json, Map, Value};

use crate::api::{hub_error, Call, Method, Problem, TIMEOUT};

pub mod apple_tv;

/// The manifest's `pairing` block.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct PairSpec {
    #[serde(default = "crate::yes")]
    pub supported: bool,
    #[serde(rename = "type", default)]
    pub kind: PairKind,
    #[serde(default)]
    pub title: Option<String>,
    #[serde(default)]
    pub button_label: Option<String>,
    #[serde(default)]
    pub description: Option<String>,
    #[serde(default)]
    pub instructions: Option<String>,
    #[serde(default)]
    pub prompt: Option<String>,
    #[serde(default)]
    pub pin_length: Option<u32>,
    /// Missing: needed, but for `listen`.
    #[serde(default)]
    pub requires_host: Option<bool>,
    #[serde(default)]
    pub timeout_s: Option<u32>,
}

/// How a plugin pairs.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PairKind {
    /// The device shows a code; the user types it here (Android TV, Apple TV, PS5).
    #[default]
    PinDisplay,
    /// The user accepts the Hub on the device (LG, Samsung); the app checks until it is done.
    Confirm,
    /// The plugin listens or looks something up (Switch 2's wake, wol's MAC); the app checks.
    Listen,
    #[serde(other)]
    Unknown,
}

impl PairSpec {
    pub fn needs_host(&self) -> bool {
        self.requires_host.unwrap_or(self.kind != PairKind::Listen)
    }

    /// How long to keep checking a `confirm` or `listen` pairing, as the web UI does.
    pub fn wait_s(&self, answered: Option<u32>) -> u32 {
        answered.or(self.timeout_s).unwrap_or(30) + 2
    }
}

/// The manifest's `device_definition`: what a Hub device of this plugin holds.
#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
pub struct DeviceDefinition {
    #[serde(default)]
    pub device_type: String,
    #[serde(default)]
    pub display_name: String,
    #[serde(default)]
    pub config_fields: Vec<ConfigField>,
    #[serde(default)]
    pub default_commands: Vec<Value>,
}

/// One setting of a device.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct ConfigField {
    pub key: String,
    #[serde(default)]
    pub label: String,
    /// `string`, `number`, `password`, `boolean`.
    #[serde(rename = "type", default = "string")]
    pub kind: String,
    #[serde(default)]
    pub placeholder: Option<String>,
    #[serde(default)]
    pub default: Option<Value>,
}

fn string() -> String {
    "string".to_owned()
}

impl ConfigField {
    pub fn secret(&self) -> bool {
        self.kind == "password"
    }

    /// Shown at first; the rest under "More settings". A field with a default, an optional one
    /// or one a pairing fills in is not; the host a pairing needs always is.
    pub fn essential(&self, spec: Option<&PairSpec>) -> bool {
        let label = self.label.to_ascii_lowercase();
        let host = is_host(&self.key);
        (host && spec.is_some_and(|s| s.supported && s.needs_host()))
            || (self.default.is_none()
                && !label.contains("optional")
                && !label.contains("auto-filled"))
    }
}

fn is_host(key: &str) -> bool {
    key == "host" || key == "ip_address"
}

impl DeviceDefinition {
    /// The field the device's address goes in.
    pub fn host_field(&self) -> Option<&ConfigField> {
        self.config_fields.iter().find(|f| is_host(&f.key))
    }

    /// The device's settings from what was typed (`key`, text): numbers as numbers, empty ones
    /// left out (the Hub fills in the defaults).
    pub fn config(&self, typed: &[(String, String)]) -> Map<String, Value> {
        let mut config = Map::new();
        for field in &self.config_fields {
            let Some((_, text)) = typed.iter().find(|(k, _)| *k == field.key) else {
                continue;
            };
            let text = text.trim();
            if text.is_empty() {
                continue;
            }
            let value = match field.kind.as_str() {
                "number" => match text.parse::<f64>() {
                    Ok(n) if n.fract() == 0.0 && n.abs() < 1e15 => json!(n as i64),
                    Ok(n) => json!(n),
                    Err(_) => json!(text),
                },
                "boolean" => json!(matches!(text, "true" | "1" | "yes" | "on")),
                _ => json!(text),
            };
            config.insert(field.key.clone(), value);
        }
        config
    }
}

/// The fields that must be filled before the device is added: with no pairing, every
/// essential one; with a `listen` pairing, those it fills (not the host it looks at); with a PIN
/// or an accept on the device, the host (the pairing does the rest, see [`must_pair`]).
pub fn required<'a>(
    definition: &'a DeviceDefinition,
    spec: Option<&PairSpec>,
) -> Vec<&'a ConfigField> {
    let fields = definition
        .config_fields
        .iter()
        .filter(|f| f.essential(spec));
    match spec.filter(|s| s.supported) {
        None => fields.collect(),
        Some(s) if s.kind == PairKind::Listen => fields.filter(|f| !is_host(&f.key)).collect(),
        Some(_) => fields.filter(|f| is_host(&f.key)).collect(),
    }
}

/// Whether the device must be paired before it is added: a PIN or an accept on the device makes
/// the keys the plugin needs. A `listen` pairing only fills fields the user may type.
pub fn must_pair(spec: Option<&PairSpec>) -> bool {
    spec.is_some_and(|s| s.supported && matches!(s.kind, PairKind::PinDisplay | PairKind::Confirm))
}

/// Keep the same Companion Link endpoint through both requests and the saved
/// configuration. A blank port and zero both mean automatic discovery.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AppleTvTarget {
    host: String,
    port: u16,
}

impl AppleTvTarget {
    pub fn parse(host: &str, port: &str) -> Result<Self, &'static str> {
        let host = host.trim();
        // The Hub and plugin both have a 64-byte host buffer including the terminator.
        if host.is_empty()
            || host.len() > 63
            || host.starts_with(['.', '-'])
            || !host
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-'))
        {
            return Err("Enter the Apple TV IP address or host name without a URL or port (up to 63 characters).");
        }
        const INVALID_PORT: &str =
            "Use a port from 1 to 65535 or leave it blank for automatic discovery.";
        let port = match port.trim() {
            "" => 0,
            s if s.bytes().all(|b| b.is_ascii_digit()) => {
                s.parse::<u16>().map_err(|_| INVALID_PORT)?
            }
            _ => return Err(INVALID_PORT),
        };
        Ok(Self {
            host: host.into(),
            port,
        })
    }

    pub fn host(&self) -> &str {
        &self.host
    }
    pub fn port(&self) -> u16 {
        self.port
    }

    pub fn address(&self) -> String {
        if self.port == 0 {
            self.host.clone()
        } else {
            format!("{}:{}", self.host, self.port)
        }
    }

    pub fn request(&self, spec: &PairSpec, pin: Option<&str>) -> Call {
        let mut body = json!({"id":"apple-tv", "host": self.host, "action": "start"});
        if self.port != 0 {
            body["port"] = json!(self.port);
        }
        if let Some(code) = pin {
            body["action"] = json!("pin");
            body["pin"] = json!(code.trim());
        }
        pair_call(body, spec)
    }
}

/// Starts a pairing (`action: start`): the plugin starts if it is not running. `host` is sent
/// whenever the spec needs one (so wol's Find MAC works).
pub fn start(id: &str, spec: &PairSpec, host: &str) -> Call {
    pair_call(
        json!({ "id": id, "action": "start", "host": host_for(spec, host) }),
        spec,
    )
}

/// The code the device showed (`action: pin`), trimmed and in capitals as the plugins expect.
pub fn pin(id: &str, spec: &PairSpec, host: &str, code: &str) -> Call {
    pair_call(
        json!({ "id": id, "action": "pin", "host": host_for(spec, host), "pin": pin_text(code) }),
        spec,
    )
}

/// How a `confirm` or `listen` pairing stands (`action: status`): sends nothing to the plugin.
pub fn status(id: &str) -> Call {
    Call {
        method: Method::Post,
        path: "/api/plugins/pair",
        body: Some(json!({ "id": id, "action": "status" }).to_string()),
        timeout: TIMEOUT,
    }
}

fn host_for(spec: &PairSpec, host: &str) -> String {
    if spec.needs_host() {
        host.trim().to_owned()
    } else {
        String::new()
    }
}

/// A PIN as the plugins take it.
pub fn pin_text(code: &str) -> String {
    code.trim().to_ascii_uppercase()
}

fn pair_call(body: Value, spec: &PairSpec) -> Call {
    // the Hub waits up to 15 s for the plugin; a little more here
    let wait = spec.timeout_s.unwrap_or(15).min(15) as u64 + 10;
    Call {
        method: Method::Post,
        path: "/api/plugins/pair",
        body: Some(body.to_string()),
        timeout: std::time::Duration::from_secs(wait.max(TIMEOUT.as_secs())),
    }
}

/// The Hub's answer to a pairing call (`common/plugin.h`'s status, or the Hub's own).
#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
pub struct Answer {
    #[serde(default)]
    pub ok: bool,
    #[serde(default)]
    pub stage: String,
    #[serde(default)]
    pub message: Option<String>,
    #[serde(default)]
    pub error: Option<String>,
    /// Settings the pairing found or made (only the device's own fields).
    #[serde(default)]
    pub config: Map<String, Value>,
    #[serde(default)]
    pub timeout_s: Option<u32>,
}

/// Reads a pairing call's answer. The Hub sends a failed pairing as `400` with the answer.
pub fn read(status: u16, body: &[u8]) -> Result<Answer, Problem> {
    match status {
        200 | 400 => match serde_json::from_slice::<Answer>(body) {
            Ok(a) if status == 200 || !a.stage.is_empty() => Ok(a),
            _ => Err(Problem::Refused {
                status,
                message: hub_error(status, body),
            }),
        },
        401 => Err(Problem::SignInNeeded),
        status => Err(Problem::Refused {
            status,
            message: hub_error(status, body),
        }),
    }
}

/// What the app does next.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Next {
    /// Ask for the code the device shows.
    EnterCode,
    /// Check again in a second (`status`).
    Wait,
    /// Paired: these settings go into the device.
    Done(Map<String, Value>),
    /// The plugin's sentence, or none.
    Failed(Option<String>),
}

/// The next step after an answer. `code_sent`: this answers the code.
pub fn next(kind: PairKind, answer: &Answer, code_sent: bool) -> Next {
    let said = answer
        .message
        .clone()
        .or_else(|| answer.error.clone())
        .filter(|m| !m.trim().is_empty());
    if !answer.ok || answer.stage == "error" {
        return Next::Failed(said);
    }
    if answer.stage == "done" {
        return Next::Done(answer.config.clone());
    }
    match kind {
        PairKind::PinDisplay | PairKind::Unknown if code_sent => Next::Failed(said),
        PairKind::PinDisplay | PairKind::Unknown => Next::EnterCode,
        PairKind::Confirm | PairKind::Listen => Next::Wait,
    }
}

/// Adds the device to the Hub, as the web UI does: its settings and its plugin's default
/// commands. Read with [`read_saved`].
pub fn save_device(
    id: &str,
    definition: &DeviceDefinition,
    name: &str,
    config: &Map<String, Value>,
) -> Call {
    let body = json!({
        "name": name.trim(),
        "manufacturer": definition.display_name,
        "model": "Plugin",
        "type": format!("plugin:{id}"),
        "plugin": id,
        "config": Value::Object(config.clone()).to_string(),
        "commands": Value::Array(definition.default_commands.clone()).to_string(),
    });
    Call {
        method: Method::Post,
        path: "/ir/new-device",
        body: Some(body.to_string()),
        timeout: TIMEOUT,
    }
}

/// The new device's id.
pub fn read_saved(status: u16, body: &[u8]) -> Result<String, Problem> {
    #[derive(Deserialize)]
    struct Saved {
        #[serde(default)]
        ok: bool,
        #[serde(rename = "deviceId", default)]
        device_id: Option<Value>,
        #[serde(default)]
        id: Option<Value>,
    }
    let saved: Saved = crate::api::read(status, body)?;
    let id = saved.device_id.or(saved.id).map(|v| match v {
        Value::String(s) => s,
        other => other.to_string(),
    });
    match id {
        Some(id) if saved.ok && !id.is_empty() => Ok(id),
        _ => Err(Problem::BadAnswer("no device id".to_owned())),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn spec(json: &str) -> PairSpec {
        serde_json::from_str(json).unwrap()
    }

    fn definition(json: &str) -> DeviceDefinition {
        serde_json::from_str(json).unwrap()
    }

    const PS5_REMOTE: &str = r#"{"device_type":"ps5","display_name":"PlayStation 5","config_fields":[
        {"key":"host","label":"PS5 IP Address / Hostname","type":"string"},
        {"key":"account_id","label":"PSN Account ID","type":"string"},
        {"key":"link_pin","label":"Link Device PIN (optional one-time 8-digit PIN)","type":"password"},
        {"key":"regist_key","label":"Registration Key (auto-filled by pairing, or manual)","type":"string"},
        {"key":"idle_timeout_s","label":"Idle Session Timeout","type":"number","default":300}],
        "default_commands":[{"name":"PowerOn","keyCode":"PLUGIN:ps5-remote:PowerOn"}]}"#;

    #[test]
    fn the_first_fields_are_the_ones_without_defaults() {
        let d = definition(PS5_REMOTE);
        let shown: Vec<&str> = d
            .config_fields
            .iter()
            .filter(|f| f.essential(None))
            .map(|f| f.key.as_str())
            .collect();
        assert_eq!(shown, ["host", "account_id"]);
        // wol: the host is optional, but Find MAC needs it
        let wol = definition(
            r#"{"config_fields":[{"key":"mac","label":"MAC Address"},
            {"key":"host","label":"Hostname / IP Address (optional, for Find MAC)"}]}"#,
        );
        let find = spec(r#"{"type":"listen","requires_host":true}"#);
        assert!(wol.config_fields.iter().all(|f| f.essential(Some(&find))));
        assert!(!wol.config_fields[1].essential(None));
    }

    #[test]
    fn what_must_be_filled_depends_on_the_pairing() {
        let keys = |d: &DeviceDefinition, s: Option<&PairSpec>| -> Vec<String> {
            required(d, s).iter().map(|f| f.key.clone()).collect()
        };
        let ps5 = definition(PS5_REMOTE);
        let pin8 = spec(r#"{"type":"pin_display","pin_length":8}"#);
        assert_eq!(keys(&ps5, Some(&pin8)), ["host"]);
        assert!(must_pair(Some(&pin8)));
        let wol = definition(
            r#"{"config_fields":[{"key":"mac","label":"MAC Address"},
            {"key":"host","label":"Hostname / IP Address (optional, for Find MAC)"}]}"#,
        );
        let find = spec(r#"{"type":"listen","requires_host":true}"#);
        assert_eq!(keys(&wol, Some(&find)), ["mac"]);
        assert!(!must_pair(Some(&find)));
        let bravia = definition(
            r#"{"config_fields":[{"key":"host","label":"Hostname / IP Address"},
            {"key":"psk","label":"Pre-Shared Key","type":"password"},
            {"key":"mac","label":"MAC Address (optional, for Wake-on-LAN)"}]}"#,
        );
        assert_eq!(keys(&bravia, None), ["host", "psk"]);
        assert!(!must_pair(None));
    }

    #[test]
    fn typed_settings_become_the_config() {
        let d = definition(PS5_REMOTE);
        let typed = [
            ("host".to_owned(), " 192.168.1.80 ".to_owned()),
            ("account_id".to_owned(), String::new()),
            ("idle_timeout_s".to_owned(), "0".to_owned()),
        ];
        let c = d.config(&typed);
        assert_eq!(c.get("host"), Some(&json!("192.168.1.80")));
        assert_eq!(c.get("idle_timeout_s"), Some(&json!(0)));
        assert!(!c.contains_key("account_id"));
    }

    #[test]
    fn apple_tv_keeps_its_port_and_leading_zero_across_both_steps() {
        let spec = spec(r#"{"type":"pin_display","pin_length":4}"#);
        let tv = AppleTvTarget::parse(" den.local ", " 49153 ").unwrap();
        let body = |tv: &AppleTvTarget, pin| {
            let call = tv.request(&spec, pin);
            assert_eq!(call.path, "/api/plugins/pair");
            serde_json::from_str::<Value>(&call.body.unwrap()).unwrap()
        };
        assert_eq!(tv.address(), "den.local:49153");
        assert_eq!(
            body(&tv, None),
            json!({"id":"apple-tv", "action":"start","host":"den.local","port":49153})
        );
        assert_eq!(
            body(&tv, Some("0420")),
            json!({"id":"apple-tv","action":"pin","host":"den.local","port":49153,"pin":"0420"})
        );
        let auto = AppleTvTarget::parse("den.local", "").unwrap();
        assert_eq!(AppleTvTarget::parse("den.local", "0").unwrap(), auto);
        assert_ne!(tv, auto);
        assert_ne!(tv, AppleTvTarget::parse("den.local", "49154").unwrap());
        assert_ne!(tv, AppleTvTarget::parse("bed.local", "49153").unwrap());
        assert!(body(&auto, None).get("port").is_none());
        for bad in ["-1", "+1", "0.5", "1e2", "65536", "NaN"] {
            assert!(AppleTvTarget::parse("den.local", bad).is_err());
        }
        for bad in ["", "http://den.local", "den.local:55", &"a".repeat(64)] {
            assert!(AppleTvTarget::parse(bad, "").is_err());
        }
    }

    #[test]
    fn a_listen_pairing_that_needs_a_host_gets_it() {
        let wol = spec(r#"{"type":"listen","requires_host":true,"timeout_s":5}"#);
        let body = start("wol", &wol, "192.168.1.20").body.unwrap();
        assert!(body.contains("\"host\":\"192.168.1.20\""), "{body}");
        let switch = spec(r#"{"type":"listen","requires_host":false}"#);
        let body = start("switch2-wake", &switch, "192.168.1.20").body.unwrap();
        assert!(body.contains("\"host\":\"\""), "{body}");
        let tv = spec(r#"{"pin_length":6}"#);
        assert_eq!(tv.kind, PairKind::PinDisplay);
        assert!(pin("android-tv", &tv, "tv", " ab12cd ")
            .body
            .unwrap()
            .contains("\"pin\":\"AB12CD\""));
        assert_eq!(wol.wait_s(None), 7);
        assert_eq!(spec("{}").wait_s(None), 32);
    }

    #[test]
    fn answers_lead_to_the_next_step() {
        let a = |j: &str| read(200, j.as_bytes()).unwrap();
        assert_eq!(
            next(
                PairKind::PinDisplay,
                &a(r#"{"ok":true,"stage":"need_pin"}"#),
                false
            ),
            Next::EnterCode
        );
        let done = a(r#"{"ok":true,"stage":"done","config":{"mac":"AA:BB:CC:DD:EE:FF"}}"#);
        match next(PairKind::Listen, &done, false) {
            Next::Done(c) => assert_eq!(c.get("mac"), Some(&json!("AA:BB:CC:DD:EE:FF"))),
            other => panic!("{other:?}"),
        }
        assert_eq!(
            next(
                PairKind::Confirm,
                &a(r#"{"ok":true,"stage":"confirm_on_device"}"#),
                false
            ),
            Next::Wait
        );
        // a failed pairing comes as 400 with its answer
        let failed = read(
            400,
            br#"{"ok":false,"stage":"error","message":"Device did not respond"}"#,
        )
        .unwrap();
        assert_eq!(
            next(PairKind::PinDisplay, &failed, false),
            Next::Failed(Some("Device did not respond".into()))
        );
        // a 400 without one is the Hub refusing the request
        assert!(matches!(
            read(400, br#"{"ok":false,"error":"Missing host"}"#),
            Err(Problem::Refused { status: 400, .. })
        ));
        assert_eq!(read(401, b""), Err(Problem::SignInNeeded));
    }

    #[test]
    fn the_device_is_saved_as_the_web_ui_saves_it() {
        let d = definition(PS5_REMOTE);
        let mut config = Map::new();
        config.insert("host".into(), json!("192.168.1.80"));
        let call = save_device("ps5-remote", &d, " PS5 ", &config);
        assert_eq!(call.path, "/ir/new-device");
        let body: Value = serde_json::from_str(call.body.as_deref().unwrap()).unwrap();
        assert_eq!(body["name"], "PS5");
        assert_eq!(body["type"], "plugin:ps5-remote");
        assert_eq!(body["manufacturer"], "PlayStation 5");
        // config and commands go as JSON strings
        assert_eq!(body["config"], r#"{"host":"192.168.1.80"}"#);
        assert!(body["commands"]
            .as_str()
            .unwrap()
            .contains("PLUGIN:ps5-remote:PowerOn"));
        assert_eq!(
            read_saved(200, br#"{"ok":true,"deviceId":"7","id":"7"}"#),
            Ok("7".to_owned())
        );
        assert_eq!(
            read_saved(200, br#"{"ok":true,"deviceId":12}"#),
            Ok("12".to_owned())
        );
        assert!(read_saved(200, br#"{"ok":false}"#).is_err());
    }
}
