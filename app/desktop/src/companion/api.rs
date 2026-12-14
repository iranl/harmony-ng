//! Single-origin REST and WebSocket sessions. Companion may retain a verified per-Hub grant.
//! Do not follow redirects, consult proxy settings, or log server bodies.
use crate::model::{Command, Hub, State};
use hng_core::hub::{
    account::{self, Access, App as ClientApp},
    discover::FoundHub,
};
use hng_core::net::{Host, API_PORT};
use hng_desktop::account_form::Selection;
use serde_json::{json, Value};
use std::{
    io::ErrorKind,
    net::{TcpStream, ToSocketAddrs},
    sync::{mpsc, Arc, OnceLock},
    thread,
    time::{Duration, Instant},
};
use tungstenite::{client::IntoClientRequest, protocol::WebSocketConfig, Message};
use ureq::Agent;
use zeroize::Zeroizing;

const HTTP_LIMIT: u64 = 4 * 1024 * 1024;
const FRAME_LIMIT: usize = 1024 * 1024;

pub use hng_desktop::map_error::{Error, Result};
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Origin {
    host: Host,
    port: u16,
    tls: bool,
}

impl Origin {
    pub fn parse(value: &str) -> Result<Self> {
        let input = value.trim();
        let (tls, address) = match input.split_once("://") {
            Some((scheme, rest)) if scheme.eq_ignore_ascii_case("https") => (true, rest),
            Some((scheme, rest)) if scheme.eq_ignore_ascii_case("http") => (false, rest),
            None => (false, input),
            _ => return Err(Error::Address),
        };
        let address = address.strip_suffix('/').unwrap_or(address);
        if address.contains(char::is_whitespace) || address.contains(['@', '/', '?', '#', '\\']) {
            return Err(Error::Address);
        }
        let (name, port) = if let Some(literal) = address.strip_prefix('[') {
            let (name, suffix) = literal.split_once(']').ok_or(Error::Address)?;
            if name.parse::<std::net::Ipv6Addr>().is_err() {
                return Err(Error::Address);
            }
            (
                name,
                if suffix.is_empty() {
                    None
                } else {
                    Some(suffix.strip_prefix(':').ok_or(Error::Address)?)
                },
            )
        } else if address.matches(':').count() == 1 {
            let (name, port) = address.split_once(':').unwrap();
            (name, Some(port))
        } else {
            (address, None)
        };
        let host = Host::parse(name).map_err(|_| Error::Address)?;
        if account::reserved(host.as_str()) {
            return Err(Error::Address);
        }
        let port = match port {
            None if tls => 443,
            None => API_PORT,
            Some(s) => s
                .parse::<u16>()
                .ok()
                .filter(|&v| v > 0 && s.bytes().all(|b| b.is_ascii_digit()))
                .ok_or(Error::Address)?,
        };
        Ok(Self { host, port, tls })
    }
    fn url(&self, socket: bool) -> String {
        let scheme = match (self.tls, socket) {
            (true, true) => "wss",
            (true, false) => "https",
            (false, true) => "ws",
            (false, false) => "http",
        };
        format!("{scheme}://{}:{}", self.host.for_url(), self.port)
    }
    pub fn display(&self) -> String {
        self.url(false)
    }
    pub fn direct(&self) -> bool {
        !self.tls && self.port == API_PORT
    }
    pub fn challenge(mut self, nearby: &[FoundHub]) -> Result<(Self, Selection)> {
        let name = self.host.as_str().to_string();
        let selection = if self.direct() {
            let hub = nearby.iter().find(|hub| hub.address.to_string() == name);
            let selected =
                Selection::local(ClientApp::Companion, &name, hub).map_err(Error::Account)?;
            let ip = selected.target.as_ref().ok_or(Error::Address)?.ip();
            self.host = Host::parse(&ip.to_string()).map_err(|_| Error::Address)?;
            selected
        } else {
            if !self.tls {
                let ip = account::local_address(&name).map_err(Error::Account)?;
                self.host = Host::parse(&ip.to_string()).map_err(|_| Error::Address)?;
            }
            let mut s = Selection::once(name, self.display(), self.tls);
            s.note=Some("Custom address. Check that you trust this endpoint before signing in. This session stays in memory.");
            s
        };
        Ok((self, selection))
    }
}

struct LegacyRam {
    unit: String,
    total: Option<u64>,
}

#[derive(Clone)]
pub struct Client {
    // Refresh tasks clone this client. Only retain the measurement, never
    // the full system diagnostics, and never share a cache between logins.
    legacy_ram: Arc<OnceLock<Result<LegacyRam>>>,
    pub origin: Origin,
    agent: Agent,
    token: Option<Zeroizing<String>>,
    access: Option<Access>,
}

impl Client {
    pub fn new(origin: Origin) -> Self {
        let _ = rustls::crypto::aws_lc_rs::default_provider().install_default();
        let agent = Agent::config_builder()
            .proxy(None)
            .http_status_as_error(false)
            .max_redirects(0)
            .max_redirects_will_error(false)
            .timeout_connect(Some(Duration::from_secs(4)))
            .timeout_global(Some(Duration::from_secs(12)))
            .build()
            .into();
        Self {
            origin,
            agent,
            token: None,
            access: None,
            legacy_ram: Arc::default(),
        }
    }
    pub fn signed_in(&self) -> bool {
        self.token.is_some() || self.access.is_some()
    }
    pub fn attach(&mut self, access: Access) -> Result<()> {
        if access.target().origin() != self.origin.display() {
            return Err(Error::Address);
        }
        self.legacy_ram = Arc::default();
        self.access = Some(access);
        Ok(())
    }
    pub fn access(&self) -> Option<&Access> {
        self.access.as_ref()
    }
    pub fn remembered(&self) -> bool {
        self.access.as_ref().is_some_and(|a| a.profile().is_some())
    }
    fn bearer(&self) -> Option<&str> {
        self.access
            .as_ref()
            .map(Access::bearer)
            .or_else(|| self.token.as_ref().map(|s| s.as_str()))
    }
    fn verify_peer(&self) -> Result<()> {
        if account::reserved(self.origin.host.as_str()) {
            return Err(Error::Address);
        }
        if let Some(a) = &self.access {
            if a.target().origin() != self.origin.display() {
                return Err(Error::Address);
            }
            a.target().verify().map_err(Error::Account)?;
        }
        Ok(())
    }
    /// A browser identity challenge is separate from a Hub login. Require
    /// the firmware's public health reply before offering a custom endpoint
    /// any credentials. Do not follow redirects or forward web cookies.
    pub fn check_gateway(&self) -> Result<()> {
        if self.origin.direct() {
            return Ok(());
        }
        self.verify_peer()?;
        let mut reply = self
            .agent
            .get(format!("{}/health", self.origin.display()))
            .call()
            .map_err(|_| Error::Network)?;
        if reply.status().as_u16() != 200 {
            return Err(Error::Gateway);
        }
        let bytes = reply
            .body_mut()
            .with_config()
            .limit(8192)
            .read_to_vec()
            .map_err(|_| Error::Gateway)?;
        let health: Value = serde_json::from_slice(&bytes).map_err(|_| Error::Gateway)?;
        if health["status"] != "ok" || health["service"] != "hub_daemon" {
            return Err(Error::Gateway);
        }
        Ok(())
    }
    pub fn equipment(
        &self,
        call: hng_core::hub::plugins::api::Call,
    ) -> std::result::Result<Value, String> {
        let path = match call.path {
            "/ir/new-device" => "new-device",
            path => path
                .strip_prefix("/api/")
                .ok_or("Unsupported Hub action.")?,
        };
        let body = call
            .body
            .as_deref()
            .map(serde_json::from_str)
            .transpose()
            .map_err(|_| "Invalid Hub request.")?;
        let reply = self.request_timeout(path, body, call.timeout);
        if path == "plugins" && matches!(reply, Err(Error::Http(404))) {
            return Ok(json!({"plugins":[],"unsupported":true}));
        }
        reply.map_err(|e|match e{
            Error::Http(409)=>"This item is busy or in use. Check devices, activity steps and button bindings first.".to_string(),
            other=>other.message(),
        })
    }
    fn request(&self, path: &str, body: Option<Value>) -> Result<Value> {
        self.request_timeout(path, body, Duration::from_secs(12))
    }
    fn request_timeout(&self, path: &str, body: Option<Value>, timeout: Duration) -> Result<Value> {
        self.verify_peer()?;
        let url = format!("{}/api/{path}", self.origin.url(false));
        let reply = if let Some(body) = body {
            let mut req = self.agent.post(&url).content_type("application/json");
            if let Some(token) = self.bearer() {
                req = req.header("Authorization", format!("Bearer {token}"));
            }
            req.config()
                .timeout_global(Some(timeout))
                .build()
                .send(body.to_string())
        } else {
            let mut req = self.agent.get(&url);
            if let Some(token) = self.bearer() {
                req = req.header("Authorization", format!("Bearer {token}"));
            }
            if path == "system-info" {
                req.config()
                    .timeout_global(Some(Duration::from_secs(2)))
                    .build()
                    .call()
            } else {
                req.config().timeout_global(Some(timeout)).build().call()
            }
        };
        let mut reply = reply.map_err(|_| Error::Network)?;
        match reply.status().as_u16() {
            401 => return Err(Error::Login),
            200..=299 => (),
            code => return Err(Error::Http(code)),
        }
        let bytes = Zeroizing::new(
            reply
                .body_mut()
                .with_config()
                .limit(HTTP_LIMIT)
                .read_to_vec()
                .map_err(|_| Error::Invalid)?,
        );
        let v: Value = serde_json::from_slice(&bytes).map_err(|_| Error::Invalid)?;
        if !v.is_object() {
            return Err(Error::Invalid);
        }
        if v["ok"] == false || v["success"] == false {
            return Err(Error::Rejected);
        }
        Ok(v)
    }
    pub fn login(&mut self, username: &str, password: &str) -> Result<()> {
        if self.origin.direct() || self.signed_in() {
            return Err(Error::Address);
        }
        self.check_gateway()?;
        match self.request("auth/me", None) {
            Err(Error::Login) => {}
            Ok(me) if me["auth_enabled"] == true => {}
            Ok(_) => return Err(Error::Account(account::Error::AuthOff)),
            Err(Error::Http(300..=399 | 403)) => return Err(Error::Gateway),
            Err(e) => return Err(e),
        }
        let body = json!({"username":username,"password":password});
        let mut reply = self.request("auth/token", Some(body))?;
        if reply["username"]
            .as_str()
            .is_some_and(|reply_user| reply_user != username)
        {
            return Err(Error::Invalid);
        }
        let Value::String(token) = reply["access_token"].take() else {
            return Err(Error::Invalid);
        };
        if !account::temporary_bearer(&token) {
            return Err(Error::Invalid);
        }
        self.legacy_ram = Arc::default();
        self.token = Some(Zeroizing::new(token));
        Ok(())
    }
    pub fn logout(self) -> Result<()> {
        if let Some(a) = &self.access {
            return hng_desktop::account_form::accounts(ClientApp::Companion)
                .sign_out(a)
                .map_err(Error::Account);
        }
        if self.signed_in() {
            let reply = self.request("auth/logout", Some(json!({})))?;
            if reply["ok"] != true {
                return Err(Error::Invalid);
            }
        }
        Ok(())
    }
    pub fn current(&self) -> Result<State> {
        State::read(&self.request("activity", None)?).ok_or(Error::Invalid)
    }
    fn optional(&self, path: &str) -> Result<Value> {
        match self.request(path, None) {
            Err(Error::Http(403 | 404 | 501)) => Ok(Value::Null),
            other => other,
        }
    }
    fn add_legacy_ram(&self, status: &mut Value) -> Result<()> {
        if !self.signed_in()
            || status.get("mem_total_kb").is_some()
            || status["role"] != "admin"
            || status["auth_enabled"] == false
        {
            return Ok(());
        }
        let Some(unit) = status["hub_id"]
            .as_str()
            .filter(|s| !s.is_empty() && *s != "unknown")
        else {
            return Ok(());
        };
        let sample = self
            .legacy_ram
            .get_or_init(|| {
                let total = match self.request("system-info", None) {
                    Ok(info)
                        if info.get("hub_id").is_none_or(|id| id == unit)
                            && info
                                .get("hub_name")
                                .is_none_or(|n| n == &status["hub_name"]) =>
                    {
                        info["mem_total_kb"].as_u64()
                    }
                    Err(e @ (Error::Login | Error::Account(_) | Error::Address)) => return Err(e),
                    _ => None, // optional on older Hubs, including 403 and 404
                };
                Ok(LegacyRam {
                    unit: unit.to_owned(),
                    total,
                })
            })
            .as_ref()
            .map_err(|e| *e)?;
        if sample.unit == unit {
            if let Some(total) = sample.total {
                status["mem_total_kb"] = Value::from(total);
            }
        }
        Ok(())
    }

    fn display_hint(
        &self,
        status: &mut Value,
        nearby: &[FoundHub],
        confirmed: &account::ram::Confirmed,
    ) -> Result<Option<u8>> {
        // A present but unsupported total stays unknown. A hint never becomes
        // a synthetic measurement or supplies evidence about account identity.
        if status.get("mem_total_kb").is_some() {
            return Ok(None);
        }
        if let Some(id) = status["hub_id"].as_str() {
            if let Some(mb) = confirmed.lookup(id, nearby) {
                return Ok(Some(mb));
            }
        }
        self.add_legacy_ram(status)?;
        Ok(None)
    }

    pub fn load(&self, nearby: &[FoundHub], confirmed: &account::ram::Confirmed) -> Result<Hub> {
        let mut status = self.request("status", None)?;
        if !status["hub_name"].is_string() {
            return Err(Error::Invalid);
        }
        let hint = self.display_hint(&mut status, nearby, confirmed)?;
        let measured_unit = if self.signed_in()
            && status["auth_enabled"] != false
            && status["mem_total_kb"].is_u64()
        {
            status["hub_id"].as_str().map(str::to_owned)
        } else {
            None
        };
        let acts = self.request("activities", None)?["activities"].take();
        let devices = self.request("inventory", None)?["devices"].take();
        let rf = self.optional("rf/status")?;
        let bt = self.optional("bt-status")?;
        let mapping = match preferred_slot(&rf) {
            Some(slot) => self.optional(&format!("rf-mapping?slot={slot}"))?,
            None => Value::Null,
        };
        let state = self.request("activity", None)?;
        let mut hub = Hub::from_json(status, acts, devices, state).ok_or(Error::Invalid)?;
        if rf.is_object() {
            hub.remotes.apply_rf_status(&rf);
        }
        if bt.is_object() {
            hub.remotes.apply_bt_status(&bt);
        }
        hub.measured_unit = measured_unit;
        hub.ram_mb = hub.ram_mb.or(hint);
        hub.mapping = mapping;
        Ok(hub)
    }
    pub fn send(&self, command: &Command) -> Result<()> {
        let mut body = command.body();
        body["live"] = json!(true);
        self.request("ir-send", Some(body)).map(|_| ())
    }
    pub fn switch(&self, activity: Option<&str>) -> Result<()> {
        match activity {
            None => self.request("poweroff", Some(json!({}))),
            Some(key) => self.request("activity", Some(json!({"activity":key}))),
        }
        .map(|_| ())
    }
    fn check_admin(&self, unit: &str) -> Result<()> {
        let status = self.request("status", None)?;
        if !crate::mapper::Source::admin_for(&status, unit) {
            return Err(Error::Rejected);
        }
        Ok(())
    }
    fn map_source(
        &self,
        remote: &hng_core::hub::remotes::Remote,
    ) -> Result<(crate::mapper::Source, crate::mapper::PluginState)> {
        let path = if remote.kind == hng_core::hub::remotes::Kind::Ps3 {
            "bt-status"
        } else {
            "rf/status"
        };
        let mut source = crate::mapper::Source::read(remote, &self.request(path, None)?)?;
        let plugins = match self.request("plugins", None) {
            Err(Error::Http(404 | 501)) => json!({"plugins":[]}),
            result => result?,
        };
        source.installed(&plugins)?;
        Ok((source, crate::mapper::Source::plugin_state(&plugins)?))
    }
    pub fn open_map(
        &self,
        remote: hng_core::hub::remotes::Remote,
        hub: &Hub,
    ) -> Result<crate::mapper::Draft> {
        let unit = hub.unit.as_deref().ok_or(Error::Rejected)?;
        let (source, plugins) = self.map_source(&remote)?;
        let map = self.request(&source.path(false), None)?;
        self.check_admin(unit)?;
        let mut draft = crate::mapper::Draft::open(remote, source, map, hub)?;
        draft.plugins = plugins;
        Ok(draft)
    }
    pub fn save_map(&self, draft: &crate::mapper::Draft, hub: &Hub) -> Result<()> {
        if !hub.admin || !draft.dirty() {
            return Err(Error::Rejected);
        }
        let unit = hub.unit.as_deref().ok_or(Error::Rejected)?;
        let status = self.request("status", None)?;
        if status["hub_name"] != hub.name
            || !crate::mapper::Source::admin_for(&status, unit)
            || crate::mapper::Draft::inventory(hub) != draft.initial_inventory
        {
            return Err(Error::Rejected);
        }
        // A map is a whole-file replacement. Never replay a failed POST or
        // apply a draft after a pairing, inventory or concurrent edit changed.
        let fresh = Hub::from_json(
            status,
            self.request("activities", None)?["activities"].take(),
            self.request("inventory", None)?["devices"].take(),
            json!({"state":0,"activity":"-1"}),
        )
        .ok_or(Error::Invalid)?;
        let (source, plugins) = self.map_source(&draft.remote)?;
        if crate::mapper::Draft::inventory(&fresh) != draft.initial_inventory
            || source != draft.source
            || plugins != draft.plugins
            || self.request(&draft.source.path(false), None)? != draft.before
        {
            return Err(Error::Validation(
                "The Hub changed. Reopen the mapper to review the latest settings.",
            ));
        }
        let body = draft.map.clone();
        self.check_admin(unit)?;
        let ack = self
            .request(&draft.source.path(true), Some(body))
            .map_err(|_| Error::SaveUnconfirmed)?;
        if ack["ok"].as_bool() != Some(true)
            || self.request(&draft.source.path(false), None).as_ref() != Ok(&draft.map)
            || self.check_admin(unit).is_err()
        {
            return Err(Error::SaveUnconfirmed);
        }
        Ok(())
    }

    pub fn save(&self, draft: &crate::edit::Draft, unit: Option<&str>) -> Result<()> {
        let unit = unit.ok_or(Error::Rejected)?;
        let (route, field, save) = draft.routes();
        let fresh = self.request(route, None)?;
        if let Some(body) = draft.validate(&fresh[field]).map_err(Error::Validation)? {
            // A new activity has no ID. Retrying after a lost reply could
            // create a second activity. Only the write can be uncertain.
            self.check_admin(unit)?;
            match self.request(save, Some(body)) {
                Ok(reply) if reply["ok"].as_bool() == Some(true) => {
                    self.check_admin(unit).map_err(|_| Error::SaveUnconfirmed)?
                }
                Ok(_) | Err(Error::Network | Error::Invalid | Error::Http(500..=599)) => {
                    return Err(Error::SaveUnconfirmed);
                }
                Err(e) => return Err(e),
            }
        }
        Ok(())
    }
}

fn preferred_slot(rf: &Value) -> Option<u8> {
    let valid = rf["slots"]
        .as_array()?
        .iter()
        .filter(|r| r["active"] == true)
        .filter_map(|r| {
            Some((
                r["has_screen"] == true,
                u8::try_from(r["slot"].as_u64()?).ok()?,
            ))
        });
    valid
        .min_by_key(|(screen, _)| !screen)
        .map(|(_, slot)| slot)
}

pub enum Event {
    Connected,
    Text(String),
    Lost,
}

pub struct Listener {
    pub events: mpsc::Receiver<Event>,
    // Dropping the view cancels the worker even when no events are arriving.
    _cancel: mpsc::Sender<()>,
}

impl Listener {
    pub fn start(client: Client) -> Self {
        let (tx, events) = mpsc::sync_channel(96);
        let (cancel, rx) = mpsc::channel();
        thread::spawn(move || {
            let mut backoff = 1;
            loop {
                if rx.try_recv() != Err(mpsc::TryRecvError::Empty) {
                    return;
                }
                let since = Instant::now();
                let _ = client.read_events(&tx, &rx);
                if tx.send(Event::Lost).is_err() {
                    return;
                }
                if since.elapsed() > Duration::from_secs(20) {
                    backoff = 1;
                }
                if rx.recv_timeout(Duration::from_secs(backoff))
                    != Err(mpsc::RecvTimeoutError::Timeout)
                {
                    return;
                }
                backoff = (backoff * 2).min(25);
            }
        });
        Self {
            events,
            _cancel: cancel,
        }
    }
}

impl Client {
    fn read_events(&self, tx: &mpsc::SyncSender<Event>, cancel: &mpsc::Receiver<()>) -> Option<()> {
        self.verify_peer().ok()?;
        let addrs = (self.origin.host.as_str(), self.origin.port)
            .to_socket_addrs()
            .ok()?;
        let socket = addrs.take(4).find_map(|address| {
            TcpStream::connect_timeout(&address, Duration::from_secs(4)).ok()
        })?;
        socket.set_read_timeout(Some(Duration::from_secs(6))).ok()?;
        socket
            .set_write_timeout(Some(Duration::from_secs(4)))
            .ok()?;
        let timeout = socket.try_clone().ok()?;
        let mut req = format!("{}/ws", self.origin.url(true))
            .into_client_request()
            .ok()?;
        if let Some(token) = self.bearer() {
            let mut value: tungstenite::http::HeaderValue =
                format!("Bearer {token}").parse().ok()?;
            value.set_sensitive(true);
            req.headers_mut().insert("authorization", value);
        }
        let config = WebSocketConfig::default()
            .max_frame_size(Some(FRAME_LIMIT))
            .max_message_size(Some(FRAME_LIMIT));
        let (mut ws, _) =
            tungstenite::client_tls_with_config(req, socket, Some(config), None).ok()?;
        timeout
            .set_read_timeout(Some(Duration::from_millis(450)))
            .ok()?;
        tx.send(Event::Connected).ok()?;
        let mut last = Instant::now();
        let mut ping = Instant::now();
        while cancel.try_recv() == Err(mpsc::TryRecvError::Empty) {
            match ws.read() {
                Ok(Message::Close(_)) => break,
                Ok(message) => {
                    last = Instant::now();
                    match message {
                        Message::Text(body) => tx.send(Event::Text(body.to_string())).ok()?,
                        Message::Ping(_) => ws.flush().ok()?,
                        _ => (),
                    }
                }
                Err(tungstenite::Error::Io(e))
                    if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {}
                Err(_) => break,
            }
            if last.elapsed() > Duration::from_secs(38) {
                break;
            }
            if ping.elapsed() > Duration::from_secs(15) {
                ws.send(Message::Ping(Vec::new().into())).ok()?;
                ping = Instant::now();
            }
        }
        let _ = ws.close(None);
        Some(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn accepts_only_an_origin_and_keeps_tls() {
        assert_eq!(
            Origin::parse(" Living-room.local/ ").unwrap().display(),
            "http://Living-room.local:8089"
        );
        assert_eq!(
            Origin::parse("https://[::1]/").unwrap().url(true),
            "wss://[::1]:443"
        );
        assert_eq!(
            Origin::parse("192.0.2.3:8090").unwrap().display(),
            "http://192.0.2.3:8090"
        );
        for bad in [
            "",
            "https://",
            "[bad]",
            "admin:key@abc",
            "abc?x",
            "https://hub:0",
            "host:65536",
            "host:",
            "hub://bad",
            "hub/api/status",
            "example//",
            "host\\a",
            "a#b",
            "host\nname",
        ] {
            assert_eq!(Origin::parse(bad), Err(Error::Address), "{bad}");
        }
    }
    // Exercise the actual HTTP stack. A redirect must reach neither
    // another origin nor a second endpoint on the authenticated Hub.
    fn respond_once(headers: String, body: &'static str) -> (Client, thread::JoinHandle<()>) {
        use std::io::{BufRead, BufReader, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let origin = Origin::parse(&listener.local_addr().unwrap().to_string()).unwrap();
        let worker = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            stream
                .set_read_timeout(Some(Duration::from_secs(5)))
                .unwrap();
            let request: Vec<String> = BufReader::new(&stream)
                .lines()
                .map_while(|v| {
                    let line = v.unwrap();
                    (!line.is_empty()).then_some(line)
                })
                .collect();
            assert_eq!(request[0], "GET /api/status HTTP/1.1");
            assert!(request
                .iter()
                .any(|line| line.eq_ignore_ascii_case("authorization: Bearer fixture")));
            write!(
                stream,
                "HTTP/1.1 {headers}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                body.len()
            )
            .unwrap();
        });
        let mut client = Client::new(origin);
        client.token = Some(Zeroizing::new("fixture".into()));
        (client, worker)
    }

    #[test]
    fn explicit_https_and_ports_survive_without_loading_windows_accounts() {
        for (address, expected, socket) in [
            (
                "https://hub.example/",
                "https://hub.example:443",
                "wss://hub.example:443",
            ),
            (
                "https://hub.example:9443",
                "https://hub.example:9443",
                "wss://hub.example:9443",
            ),
            (
                "127.0.0.1:9091",
                "http://127.0.0.1:9091",
                "ws://127.0.0.1:9091",
            ),
        ] {
            let (origin, selection) = Origin::parse(address).unwrap().challenge(&[]).unwrap();
            assert_eq!(origin.display(), expected);
            assert_eq!(origin.url(true), socket);
            assert!(selection.target.is_none() && selection.profiles.is_empty());
        }
        for bad in [
            account::AUTOFILL_URL,
            "http://harmony-ng.downwithmusk.ca:8089",
            "HARMONY-NG.DOWNWITHMUSK.CA",
            "https://user:pass@hub.test",
            "https://hub.test/?token=example",
            "https://hub.test/path",
        ] {
            assert!(Origin::parse(bad).is_err());
        }
        assert!(Origin::parse("192.0.2.7:9999")
            .unwrap()
            .challenge(&[])
            .is_err());
    }

    fn local_fixture(
        responses: Vec<(&'static str, &'static str)>,
    ) -> (Client, thread::JoinHandle<Vec<(String, bool)>>) {
        use std::io::{BufRead, BufReader, Read, Write};
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        l.set_nonblocking(true).unwrap();
        let origin = Origin::parse(&l.local_addr().unwrap().to_string()).unwrap();
        let worker = thread::spawn(move || {
            let mut calls = vec![];
            for (status, body) in responses {
                let start = Instant::now();
                let mut stream = loop {
                    if let Ok((c, _)) = l.accept() {
                        break c;
                    }
                    if start.elapsed() > Duration::from_secs(5) {
                        panic!("fixture request timed out")
                    }
                    thread::sleep(Duration::from_millis(3))
                };
                stream.set_nonblocking(false).unwrap();
                stream
                    .set_read_timeout(Some(Duration::from_secs(4)))
                    .unwrap();
                let mut reader = BufReader::new(&stream);
                let mut request = String::new();
                reader.read_line(&mut request).unwrap();
                let mut length = 0;
                let mut authorized = false;
                loop {
                    let mut line = String::new();
                    reader.read_line(&mut line).unwrap();
                    if line.trim().is_empty() {
                        break;
                    }
                    if let Some((name, value)) = line.split_once(':') {
                        if name.eq_ignore_ascii_case("content-length") {
                            length = value.trim().parse::<usize>().unwrap();
                        }
                        if name.eq_ignore_ascii_case("authorization") {
                            authorized = true;
                        }
                    }
                }
                let mut data = Zeroizing::new(vec![0; length]);
                reader.read_exact(&mut data).unwrap();
                if request.starts_with("POST /api/auth/token ") {
                    let login: Value = serde_json::from_slice(&data).unwrap();
                    assert!(login["username"] == "operator" && login["password"] == "fixture")
                }
                calls.push((request.trim().to_string(), authorized));
                write!(stream,"HTTP/1.1 {status}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",body.len()).unwrap();
            }
            calls
        });
        (Client::new(origin), worker)
    }

    #[test]
    fn mapper_roundtrip_only_updates_the_selected_map_and_checks_for_stale_or_lost_replies() {
        use crate::mapper::Action;
        const STATUS: &str = r#"{"hub_id":"desk","hub_name":"Desk","role":"admin"}"#;
        const ACTS: &str = r#"{"activities":[]}"#;
        const DEV: &str = r#"{"devices":[{"id":"1","name":"TV","commands":["VolumeUp"]}]}"#;
        const BT: &str =
            r#"{"running":true,"bd_remote":{"addr":"02:00:00:00:00:01","scoped_mapping":true}}"#;
        const MAP: &str = r#"{"activities":{}}"#;
        const SAVED: &str = r#"{"activities":{"-1":{"ps3:play":{"action":"device_cmd","command":"VolumeUp","deviceId":"1","type":"command"}}}}"#;
        let mut h = Hub::from_json(
            serde_json::from_str(STATUS).unwrap(),
            json!([]),
            serde_json::from_str::<Value>(DEV).unwrap()["devices"].take(),
            json!({"state":0,"activity":"-1"}),
        )
        .unwrap();
        h.remotes
            .apply_bt_status(&serde_json::from_str(BT).unwrap());
        const PLUGINS: &str = r#"{"plugins":[]}"#;
        const SWITCH: &str = r#"{"hub_id":"other","hub_name":"Desk","role":"admin"}"#;
        const USER: &str = r#"{"hub_id":"desk","role":"user","auth_enabled":false}"#;
        const ACK: &str = r#"{"ok":true}"#;
        for (fresh, tail, writes_expected, expected) in [
            (MAP, vec![STATUS, ACK, SAVED, STATUS], 1, Ok(())),
            (MAP, vec![STATUS, ACK, MAP], 1, Err(Error::SaveUnconfirmed)),
            (
                MAP,
                vec![STATUS, ACK, SAVED, SWITCH],
                1,
                Err(Error::SaveUnconfirmed),
            ),
            (
                MAP,
                vec![STATUS, r#"{"ok":1}"#],
                1,
                Err(Error::SaveUnconfirmed),
            ),
            (
                MAP,
                vec![STATUS, r#"{"ok":"true"}"#],
                1,
                Err(Error::SaveUnconfirmed),
            ),
            (MAP, vec![STATUS, "{"], 1, Err(Error::SaveUnconfirmed)),
            (MAP, vec![SWITCH], 0, Err(Error::Rejected)),
            (MAP, vec![USER], 0, Err(Error::Rejected)),
            (
                SAVED,
                vec![],
                0,
                Err(Error::Validation(
                    "The Hub changed. Reopen the mapper to review the latest settings.",
                )),
            ),
        ] {
            let mut replies = vec![
                BT, PLUGINS, MAP, STATUS, STATUS, ACTS, DEV, BT, PLUGINS, fresh,
            ];
            replies.extend(tail);
            let (client, worker) =
                local_fixture(replies.into_iter().map(|body| ("200 OK", body)).collect());
            let mut draft = client.open_map(h.remotes.ps3.clone().unwrap(), &h).unwrap();
            draft
                .edit(&h, Action::Bind(h.devices[0].commands[0].clone()))
                .unwrap();
            assert_eq!(draft.map, serde_json::from_str::<Value>(SAVED).unwrap());
            assert_eq!(client.save_map(&draft, &h), expected);
            let calls = worker.join().unwrap();
            let writes: Vec<_> = calls
                .iter()
                .filter(|(req, _)| req.starts_with("POST "))
                .collect();
            assert_eq!(writes.len(), writes_expected);
            assert!(writes
                .iter()
                .all(|(req, _)| req.starts_with("POST /api/remote-mapping-save ")));
        }
    }

    #[test]
    fn late_replacement_cancels_rf_and_activity_edits_without_writing() {
        const STATUS: &str = r#"{"hub_id":"a","role":"admin","hub_name":"Den"}"#;
        const OTHER: &str = r#"{"hub_id":"b","role":"admin","hub_name":"Den"}"#;
        const RF: &str = r#"{"running":true,"slots":[{"slot":1,"model":"companion","active":true,"rf_address":"11223344"}]}"#;
        const PLUGINS: &str = r#"{"plugins":[]}"#;
        const ACTS: &str = r#"{"activities":[]}"#;
        let mut h = Hub::from_json(
            serde_json::from_str(STATUS).unwrap(),
            json!([]),
            json!([]),
            json!({"state":0,"activity":"-1"}),
        )
        .unwrap();
        h.remotes
            .apply_rf_status(&serde_json::from_str(RF).unwrap());
        let replies = [
            RF,
            PLUGINS,
            "{}",
            STATUS,
            STATUS,
            ACTS,
            r#"{"devices":[]}"#,
            RF,
            PLUGINS,
            "{}",
            OTHER,
            ACTS,
            OTHER,
        ];
        let (client, worker) = local_fixture(replies.into_iter().map(|s| ("200 OK", s)).collect());
        let remote = h.remotes.list()[0].clone();
        let mut draft = client.open_map(remote, &h).unwrap();
        draft.edit(&h, crate::mapper::Action::Stop).unwrap();
        assert_eq!(client.save_map(&draft, &h), Err(Error::Rejected));
        let mut activity = crate::edit::Draft::new(1);
        activity.value["name"] = json!("Listen");
        activity.toggle("2").unwrap();
        assert_eq!(client.save(&activity, Some("a")), Err(Error::Rejected));
        let calls = worker.join().unwrap();
        assert_eq!(calls.len(), replies.len());
        assert!(calls.iter().all(|(request, _)| request.starts_with("GET ")));
    }

    #[test]
    fn current_hub_reports_memory_without_a_diagnostics_request() {
        let (client, worker) = local_fixture(vec![
            (
                "200 OK",
                r#"{"hub_name":"Desk","hub_id":"desk","role":"admin","mem_total_kb":30720}"#,
            ),
            ("200 OK", r#"{"activities":[]}"#),
            ("200 OK", r#"{"devices":[]}"#),
            ("403 Forbidden", "{}"),
            ("403 Forbidden", "{}"),
            ("200 OK", r#"{"activity":"-1","state":0}"#),
        ]);
        let nearby = [FoundHub {
            id: "desk".into(),
            name: "Room".into(),
            address: [192, 168, 1, 1].into(),
            auth: true,
            version: None,
            ram: account::mdns::RamHint::new(64, 30),
        }];
        let hub = client.load(&nearby, &Default::default()).unwrap();
        assert_eq!(hub.measured_unit, None);
        assert_eq!(hub.subtitle(true), "32 MB RAM");
        assert!(worker
            .join()
            .unwrap()
            .iter()
            .all(|(p, _)| !p.contains("system-info")));
    }

    #[test]
    fn legacy_measurement_is_admin_only_and_scoped_to_the_connection_and_unit() {
        let (mut client, worker) = local_fixture(vec![(
            "200 OK",
            r#"{"hub_name":"Desk","mem_total_kb":61440,"mem_free_kb":30720}"#,
        )]);
        client.token = Some(Zeroizing::new("fixture".into()));
        let original = json!({"role":"admin","hub_id":"desk","hub_name":"Desk"});
        let mut disabled = json!({"role":"admin","hub_id":"desk","auth_enabled":false});
        client.add_legacy_ram(&mut disabled).unwrap();
        assert!(disabled.get("mem_total_kb").is_none());
        let mut confirmed = account::ram::Confirmed::default();
        confirmed.record("desk", 32);
        let nearby = [FoundHub {
            id: "desk".into(),
            name: "Room".into(),
            address: [192, 168, 1, 1].into(),
            auth: true,
            version: None,
            ram: account::mdns::RamHint::new(64, 30),
        }];
        let mut old = original.clone();
        assert_eq!(
            client.display_hint(&mut old, &nearby, &confirmed).unwrap(),
            Some(64)
        );
        assert_eq!(
            client.display_hint(&mut old, &[], &confirmed).unwrap(),
            Some(32)
        );
        assert!(old.get("mem_total_kb").is_none());
        let mut user = json!({"role":"user","hub_id":"desk"});
        client.add_legacy_ram(&mut user).unwrap();
        assert!(user.get("mem_total_kb").is_none());
        for c in [&client, &client.clone()] {
            let mut read = original.clone();
            c.add_legacy_ram(&mut read).unwrap();
            assert_eq!(read["mem_total_kb"], 61440);
            assert!(read.get("mem_free_kb").is_none());
        }
        let mut other = json!({"role":"admin","hub_id":"other","hub_name":"Desk"});
        client.add_legacy_ram(&mut other).unwrap();
        assert!(other.get("mem_total_kb").is_none());
        assert_eq!(
            worker.join().unwrap(),
            vec![("GET /api/system-info HTTP/1.1".into(), true)]
        );
        let (mut next, worker) = local_fixture(vec![("200 OK", r#"{"mem_total_kb":30720}"#)]);
        next.token = Some(Zeroizing::new("fixture".into()));
        next.add_legacy_ram(&mut other).unwrap();
        assert_eq!(other["mem_total_kb"], 30720);
        worker.join().unwrap();
    }

    #[test]
    fn diagnostics_failure_does_not_hide_the_controls_or_revoked_access() {
        for (code, body) in [
            ("403 Forbidden", "{}"),
            ("404 Not Found", "{}"),
            ("200 OK", "not-json"),
            ("200 OK", r#"{"mem_total_kb":"61440"}"#),
            ("200 OK", r#"{"hub_id":"other","mem_total_kb":61440}"#),
            (
                "200 OK",
                r#"{"mem_available_kb":61440,"swap_total_kb":32768}"#,
            ),
            ("401 Unauthorized", "{}"),
        ] {
            let (mut client, worker) = local_fixture(vec![(code, body)]);
            client.token = Some(Zeroizing::new("fixture".into()));
            let mut status = json!({"role":"admin","hub_id":"fixture"});
            let expected = if code.starts_with("401") {
                Err(Error::Login)
            } else {
                Ok(())
            };
            assert_eq!(client.add_legacy_ram(&mut status), expected);
            assert!(status.get("mem_total_kb").is_none());
            worker.join().unwrap();
        }
    }

    #[test]
    fn browser_challenge_does_not_get_a_hub_login() {
        for (code, body) in [
            ("302 Found\r\nLocation: https://gateway.invalid/login", ""),
            ("403 Forbidden", ""),
            ("200 OK", "<html>Sign in</html>"),
        ] {
            let (mut client, worker) = local_fixture(vec![(code, body)]);
            assert_eq!(client.login("operator", "fixture"), Err(Error::Gateway));
            let seen = worker.join().unwrap();
            assert_eq!(seen, vec![("GET /health HTTP/1.1".to_string(), false)]);
            assert!(!client.signed_in());
        }
    }

    #[test]
    fn custom_local_port_logs_in_once_then_uses_header_and_signs_out() {
        let (mut client, worker) = local_fixture(vec![
            ("200 OK", r#"{"status":"ok","service":"hub_daemon"}"#),
            ("401 Unauthorized", "{}"),
            (
                "200 OK",
                r#"{"access_token":"fixture-only","username":"operator","role":"user"}"#,
            ),
            ("200 OK", r#"{"ok":true}"#),
            ("200 OK", r#"{"ok":true}"#),
        ]);
        client.login("operator", "fixture").unwrap();
        assert!(client.signed_in() && !client.remembered());
        client.request("status", None).unwrap();
        client.logout().unwrap();
        assert_eq!(
            worker.join().unwrap(),
            vec![
                ("GET /health HTTP/1.1".into(), false),
                ("GET /api/auth/me HTTP/1.1".into(), false),
                ("POST /api/auth/token HTTP/1.1".into(), false),
                ("GET /api/status HTTP/1.1".into(), true),
                ("POST /api/auth/logout HTTP/1.1".into(), true)
            ]
        );
    }
    #[test]
    fn custom_endpoint_rejects_a_different_user_or_persistent_grant() {
        for reply in [
            r#"{"access_token":"pat_fixture","username":"operator"}"#,
            r#"{"access_token":"short-lived","username":"other"}"#,
            r#"{"access_token":"bad\\nheader"}"#,
        ] {
            let (mut client, worker) = local_fixture(vec![
                ("200 OK", r#"{"status":"ok","service":"hub_daemon"}"#),
                ("200 OK", r#"{"auth_enabled":true,"authenticated":false}"#),
                ("200 OK", reply),
            ]);
            assert_eq!(client.login("operator", "fixture"), Err(Error::Invalid));
            assert!(!client.signed_in());
            worker.join().unwrap();
        }
    }

    #[test]
    fn refuses_auth_redirects() {
        let other = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        other.set_nonblocking(true).unwrap();
        let location = format!("http://{}/elsewhere", other.local_addr().unwrap());
        let (client, worker) = respond_once(format!("302 Found\r\nLocation: {location}"), "{}");
        assert_eq!(client.request("status", None), Err(Error::Http(302)));
        worker.join().unwrap();
        assert_eq!(other.accept().unwrap_err().kind(), ErrorKind::WouldBlock);
    }

    #[test]
    fn classifies_expired_sessions_and_invalid_responses() {
        for (status, body, error) in [
            ("401 Unauthorized", "private server text", Error::Login),
            ("403 Forbidden", "private server text", Error::Http(403)),
            ("200 OK", "[]", Error::Invalid),
            ("200 OK", "private server text", Error::Invalid),
            (
                "200 OK",
                r#"{"ok":false,"error":"private server text"}"#,
                Error::Rejected,
            ),
        ] {
            let (client, worker) = respond_once(status.into(), body);
            assert_eq!(client.request("status", None), Err(error));
            assert!(!error.message().contains("private"));
            worker.join().unwrap();
        }
    }

    #[test]
    fn prefers_touchscreen_mapping() {
        assert_eq!(
            preferred_slot(
                &json!({"slots":[{"active":true,"slot":1},{"active":false,"slot":2,"has_screen":true},{"active":true,"slot":3,"has_screen":true}]})
            ),
            Some(3)
        );
    }
}
