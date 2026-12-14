//! Follows the Hub's event stream (docs/API.md 10) on a thread of its own, so the remote shows what
//! the Hub does as it happens instead of polling. Reconnects by itself, with the first frame of
//! every connection a full snapshot (10.14), so nothing missed while away stays wrong. Actions
//! that exist only on the WebSocket (`bt_text`, `bt_key`, 10.7) go out on the same connection.

use std::collections::HashMap;
use std::io::ErrorKind;
use std::net::{TcpStream, ToSocketAddrs};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

use hng_remotes::playback::{PlaybackFrame, SleepTimer};
use serde_json::{Value, json};
use tungstenite::client::IntoClientRequest;
use tungstenite::http::HeaderValue;
use tungstenite::{Message, WebSocket};

use crate::hub::{CurrentActivity, DeviceState, Hub, Progress};

#[derive(Debug, Clone)]
pub enum Event {
    /// Connected (or connected again): what follows is current.
    Connected,
    /// The connection dropped; it is being made again.
    Disconnected,
    /// The token was refused.
    Unauthorized,
    Forbidden,
    Activity(CurrentActivity),
    SleepTimer(Option<SleepTimer>),
    Progress(Progress),
    /// Device state entries, each whole; the snapshot sends all of them with `full` true.
    Devices {
        states: Vec<DeviceState>,
        full: bool,
    },
    /// A configuration file changed: reload the inventory.
    ConfigChanged,
    /// The Hub refused an action this app sent (its `ack` with `ok` false): what it was (a
    /// key's command, the text), when known.
    Refused {
        action: String,
        detail: String,
        what: Option<String>,
    },
    /// What the remotes screen follows: the remotes' status and the keys pressed on them.
    Remotes(hng_remotes::Event),
}

/// Stops the thread when dropped.
pub struct Live {
    stop: Arc<AtomicBool>,
    outbox: Outbox,
}

/// The sending side of the live connection, for other threads (the key sender).
#[derive(Clone)]
pub struct Outbox {
    /// The connection is up: actions sent now go out at once.
    epoch: Arc<AtomicUsize>,
    out: mpsc::Sender<(usize, Value)>,
}

impl Outbox {
    #[cfg(test)]
    pub fn is_up(&self) -> bool {
        self.epoch() % 2 == 1
    }

    // Odd epochs identify a connected socket, even epochs an HTTP-only interval.
    pub fn epoch(&self) -> usize {
        self.epoch.load(Ordering::Acquire)
    }

    /// As `Live::send`.
    pub fn send(&self, action: Value) -> Result<(), &'static str> {
        self.send_at(self.epoch(), action)
    }

    pub fn send_at(&self, epoch: usize, action: Value) -> Result<(), &'static str> {
        if epoch % 2 == 0 || self.epoch() != epoch {
            return Err("The Hub's live connection is down");
        }
        self.out
            .send((epoch, action))
            .map_err(|_| "The Hub's live connection is closed")
    }
}

impl Live {
    pub fn outbox(&self) -> Outbox {
        self.outbox.clone()
    }

    /// Sends an action (`{"action": "bt_text", ...}`) on the live connection, in order with the
    /// ones before it. While the connection is down nothing is queued: a key typed then would
    /// arrive late, so the caller is told instead.
    pub fn send(&self, action: Value) -> Result<(), &'static str> {
        self.outbox.send(action)
    }
}

impl Drop for Live {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
    }
}

pub fn follow(hub: &Hub) -> (Live, async_channel::Receiver<Event>) {
    let (tx, rx) = async_channel::unbounded();
    let (out, outbox) = mpsc::channel();
    let stop = Arc::new(AtomicBool::new(false));
    let epoch = Arc::new(AtomicUsize::new(0));
    let url = ws_url(&hub.origin);
    let token = hub.token().map(str::to_string);
    let link = Link {
        stop: stop.clone(),
        epoch: epoch.clone(),
        hub: hub.clone(),
        outbox,
    };
    thread::Builder::new()
        .name("hub-events".into())
        .spawn(move || run(&url, token.as_deref(), &link, &tx))
        .expect("thread");
    (
        Live {
            stop,
            outbox: Outbox { epoch, out },
        },
        rx,
    )
}

/// `http://10.0.0.5:8089` → `ws://10.0.0.5:8089/ws`.
pub fn ws_url(origin: &str) -> String {
    let rest = origin
        .trim_end_matches('/')
        .trim_start_matches("http://")
        .trim_start_matches("https://");
    format!("ws://{rest}/ws")
}

/// The thread's side of `Live`.
struct Link {
    stop: Arc<AtomicBool>,
    epoch: Arc<AtomicUsize>,
    hub: Hub,
    outbox: mpsc::Receiver<(usize, Value)>,
}

fn run(url: &str, token: Option<&str>, link: &Link, tx: &async_channel::Sender<Event>) {
    let stop = &*link.stop;
    let mut wait = Duration::from_millis(500);
    let mut connected = false;
    while !stop.load(Ordering::Relaxed) {
        if link.hub.rejected() {
            let _ = tx.send_blocking(Event::Unauthorized);
            return;
        }
        match connect(url, token) {
            Ok(mut ws) => {
                wait = Duration::from_millis(500);
                connected = true;
                // Anything left from a connection that dropped is stale.
                while link.outbox.try_recv().is_ok() {}
                link.epoch.fetch_add(1, Ordering::AcqRel);
                if tx.send_blocking(Event::Connected).is_err() {
                    return;
                }
                read(&mut ws, link, tx);
                link.epoch.fetch_add(1, Ordering::AcqRel);
                let _ = ws.close(None);
                if stop.load(Ordering::Relaxed) || tx.send_blocking(Event::Disconnected).is_err() {
                    return;
                }
            }
            Err(Failure::Forbidden) => {
                let _ = tx.send_blocking(Event::Forbidden);
                return;
            }
            Err(Failure::Unauthorized) => {
                link.hub.reject();
                let _ = tx.send_blocking(Event::Unauthorized);
                return;
            }
            Err(Failure::Other(e)) => {
                log::info!("hub events: {e}");
                if connected {
                    connected = false;
                    if tx.send_blocking(Event::Disconnected).is_err() {
                        return;
                    }
                }
            }
        }
        // Wait in small steps so a stop is seen quickly.
        let until = Instant::now() + wait;
        while Instant::now() < until && !stop.load(Ordering::Relaxed) {
            thread::sleep(Duration::from_millis(100));
        }
        wait = (wait * 2).min(Duration::from_secs(8));
    }
}

enum Failure {
    Unauthorized,
    Forbidden,
    Other(String),
}

fn connect(url: &str, token: Option<&str>) -> Result<WebSocket<TcpStream>, Failure> {
    let other = |e: &dyn std::fmt::Display| Failure::Other(e.to_string());
    let mut request = url.into_client_request().map_err(|e| other(&e))?;
    if let Some(t) = token {
        let value = HeaderValue::from_str(&format!("Bearer {t}")).map_err(|e| other(&e))?;
        request.headers_mut().insert("Authorization", value);
    }
    let host = request.uri().host().unwrap_or_default().to_string();
    let port = request.uri().port_u16().unwrap_or(80);
    let addr = (host.as_str(), port)
        .to_socket_addrs()
        .map_err(|e| other(&e))?
        .next()
        .ok_or_else(|| Failure::Other(format!("no address for {host}")))?;
    let stream =
        TcpStream::connect_timeout(&addr, Duration::from_secs(4)).map_err(|e| other(&e))?;
    stream.set_nodelay(true).ok();
    stream
        .set_read_timeout(Some(Duration::from_secs(4)))
        .map_err(|e| other(&e))?;
    match tungstenite::client(request, stream) {
        Ok((ws, _)) => {
            // Use a short timeout for key delivery only after the handshake completes.
            ws.get_ref()
                .set_read_timeout(Some(Duration::from_millis(10)))
                .map_err(|e| other(&e))?;
            Ok(ws)
        }
        Err(tungstenite::HandshakeError::Failure(tungstenite::Error::Http(r)))
            if r.status() == 401 =>
        {
            Err(Failure::Unauthorized)
        }
        Err(tungstenite::HandshakeError::Failure(tungstenite::Error::Http(r)))
            if r.status() == 403 =>
        {
            Err(Failure::Forbidden)
        }
        Err(e) => Err(other(&e)),
    }
}

fn read(ws: &mut WebSocket<TcpStream>, link: &Link, tx: &async_channel::Sender<Event>) {
    let stop = &*link.stop;
    let mut last_seen = Instant::now();
    let mut pinged = false;
    let mut msg_id: u64 = 0;
    // What each action sent was, until its ack, to name it in a refusal.
    let mut sent: HashMap<u64, String> = HashMap::new();
    let epoch = link.epoch.load(Ordering::Acquire);
    while !stop.load(Ordering::Relaxed) && !link.hub.rejected() {
        while let Ok((issued, mut action)) = link.outbox.try_recv() {
            if stop.load(Ordering::Relaxed) || link.hub.rejected() {
                return;
            }
            if issued != epoch {
                continue;
            }
            msg_id += 1;
            action["msgId"] = json!(msg_id);
            if sent.len() > 256 {
                sent.clear();
            }
            let what = ["command", "text", "key"]
                .iter()
                .find_map(|k| action.get(*k).and_then(Value::as_str));
            if let Some(what) = what {
                sent.insert(msg_id, what.to_string());
            }
            // Batched: a swipe's keys go out together, flushed once.
            if ws.write(Message::text(action.to_string())).is_err() {
                return;
            }
        }
        if ws.flush().is_err() {
            return;
        }
        match ws.read() {
            Ok(Message::Text(text)) => {
                last_seen = Instant::now();
                pinged = false;
                if let Ok(value) = serde_json::from_str::<Value>(text.as_str()) {
                    let acked = (value.get("type").and_then(Value::as_str) == Some("ack"))
                        .then(|| value.get("msgId").and_then(Value::as_u64))
                        .flatten()
                        .and_then(|id| sent.remove(&id));
                    for mut event in parse(&value) {
                        if let Event::Refused { what, .. } = &mut event {
                            *what = acked.clone();
                        }
                        if tx.send_blocking(event).is_err() {
                            return;
                        }
                    }
                }
            }
            Ok(Message::Close(_)) => return,
            Ok(_) => {
                last_seen = Instant::now();
                pinged = false;
            }
            Err(tungstenite::Error::Io(e))
                if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {}
            Err(e) => {
                log::info!("hub events: {e}");
                return;
            }
        }
        // A quiet Hub is asked once after 20 s; no answer within 8 s means the link is gone (an
        // iPhone that slept, a Hub that rebooted), which a blocked read would not notice.
        let quiet = last_seen.elapsed();
        if quiet > Duration::from_secs(28) {
            return;
        }
        if quiet > Duration::from_secs(20) && !pinged {
            pinged = true;
            let ping = json!({"action": "ping"}).to_string();
            if ws.send(Message::text(ping)).is_err() {
                return;
            }
        }
    }
}

/// The events of one frame the remote cares about.
pub fn parse(v: &Value) -> Vec<Event> {
    let frame = PlaybackFrame::parse(v);
    let mut out = Vec::new();
    if let Some(activity) = frame.activity
        && let Ok(state) = serde_json::from_value::<CurrentActivity>(activity.clone())
        && !state.activity.is_empty()
        && (0..=3).contains(&state.state)
        && activity.get("state").is_some()
    {
        out.push(Event::Activity(state));
    }
    if let Some(timer) = frame.timer {
        // Never associate a partial snapshot with a previously running activity.
        let valid = v["type"] != "snapshot" || !out.is_empty();
        out.push(Event::SleepTimer(if valid {
            SleepTimer::parse(timer)
        } else {
            None
        }));
    }
    out.extend(parse_remote_state(v));
    if let Some(Value::String(kind)) = v.get("type")
        && matches!(
            kind.as_str(),
            "snapshot" | "rf_status" | "bt_status" | "button"
        )
    {
        let event = hng_remotes::parse_event(&v.to_string());
        if event != hng_remotes::Event::Other {
            out.push(Event::Remotes(event));
        }
    }
    out
}

fn parse_remote_state(v: &Value) -> Vec<Event> {
    let kind = v.get("type").and_then(Value::as_str).unwrap_or_default();
    let states = |v: Option<&Value>| -> Vec<DeviceState> {
        v.and_then(Value::as_array)
            .map(|items| {
                items
                    .iter()
                    .filter_map(|i| serde_json::from_value(i.clone()).ok())
                    .collect()
            })
            .unwrap_or_default()
    };
    match kind {
        "activity_progress" => serde_json::from_value(v.clone())
            .ok()
            .map(Event::Progress)
            .into_iter()
            .collect(),
        "device_state" => vec![Event::Devices {
            states: states(v.get("devices")),
            full: false,
        }],
        "config_changed" => {
            let files = v.get("files").and_then(Value::as_array);
            let matters = files.is_none_or(|f| {
                f.iter()
                    .any(|x| matches!(x.as_str(), Some("devices" | "activities" | "remote_map")))
            });
            if matters {
                vec![Event::ConfigChanged]
            } else {
                Vec::new()
            }
        }
        "snapshot" => vec![Event::Devices {
            states: states(v.get("device_state")),
            full: true,
        }],
        "ack" if v.get("ok") == Some(&Value::Bool(false)) => {
            let action = v.get("action").and_then(Value::as_str).unwrap_or("action");
            let code = v.get("code").and_then(Value::as_u64);
            let error = v.get("error").and_then(Value::as_str).unwrap_or("refused");
            vec![Event::Refused {
                action: action.to_string(),
                detail: match code {
                    Some(c) => format!("{error} ({c})"),
                    None => error.to_string(),
                },
                what: None,
            }]
        }
        _ => Vec::new(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn refusals() {
        let ok = json!({"type": "ack", "action": "bt_text", "ok": true, "msgId": 3});
        assert!(parse(&ok).is_empty());
        let no = json!({"type": "ack", "action": "bt_key", "ok": false, "code": 503,
                        "error": "hub_btstack is not running"});
        match parse(&no).as_slice() {
            [Event::Refused { action, detail, .. }] => {
                assert_eq!(action, "bt_key");
                assert_eq!(detail, "hub_btstack is not running (503)");
            }
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn urls() {
        assert_eq!(ws_url("http://10.0.0.5:8089"), "ws://10.0.0.5:8089/ws");
        assert_eq!(ws_url("http://hub.local:8089/"), "ws://hub.local:8089/ws");
    }

    #[test]
    fn frames() {
        let snap = json!({"type": "snapshot",
            "activity_state": {"type": "activity_state", "activity": "12", "state": 2, "queued": null},
            "device_state": [{"device": "5", "available": true, "power": "on"}]});
        let events = parse(&snap);
        assert!(matches!(&events[0], Event::Activity(a) if a.activity == "12" && a.state == 2));
        assert!(matches!(&events[1], Event::SleepTimer(None)));
        assert!(
            matches!(&events[2], Event::Devices { states, full: true } if states[0].device == "5")
        );

        let only_settings = json!({"type": "config_changed", "files": ["settings"]});
        assert!(parse(&only_settings).is_empty());
        let devices = json!({"type": "config_changed", "files": ["settings", "devices"]});
        assert!(matches!(parse(&devices)[0], Event::ConfigChanged));
        let keys = json!({"type": "config_changed", "files": ["remote_map"]});
        assert!(matches!(parse(&keys)[0], Event::ConfigChanged));
        let press = json!({"type": "button", "source": "remote_rf", "slot": 2,
            "button": "VolumeUp", "action": "press"});
        assert!(matches!(
            &parse(&press)[..],
            [Event::Remotes(hng_remotes::Event::Key(k))] if k.button == "VolumeUp" && k.slot == Some(2)
        ));
        // the remotes' status is the remotes screen's alone
        assert!(matches!(
            &parse(&json!({"type": "bt_status"}))[..],
            [Event::Remotes(hng_remotes::Event::BtStatus(_))]
        ));
        assert!(parse(&json!({"type": "hub_status"})).is_empty());
        let partial = json!({"type":"snapshot", "activity_state":null,
                             "sleep_timer":{"active":true,"activity":"12","remainingS":60}});
        assert!(matches!(parse(&partial)[0], Event::SleepTimer(None)));
    }
}

#[cfg(all(test, any(target_os = "macos", target_os = "linux")))]
mod reconnect {
    use super::*;
    use crate::hub::KeyAction;
    use std::io::{BufRead, BufReader};
    use std::process::{Child, Command, Stdio};

    struct Fixture(Child);
    impl Drop for Fixture {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    fn receive(events: &async_channel::Receiver<Event>) -> Option<Event> {
        let start = Instant::now();
        loop {
            match events.try_recv() {
                Ok(event) => return Some(event),
                Err(async_channel::TryRecvError::Closed) => return None,
                Err(async_channel::TryRecvError::Empty) => {
                    assert!(start.elapsed() < Duration::from_secs(8), "event timeout");
                    thread::sleep(Duration::from_millis(10));
                }
            }
        }
    }

    fn fixture(scenario: &str) -> (Fixture, Hub, Hub) {
        let mut server = Fixture(
            Command::new("python3")
                .current_dir(env!("CARGO_MANIFEST_DIR"))
                .args(["-B", "../macos-companion/Tests/fixture.py", "0", scenario])
                .stdout(Stdio::piped())
                .spawn()
                .unwrap(),
        );
        let mut port = String::new();
        BufReader::new(server.0.stdout.take().unwrap())
            .read_line(&mut port)
            .unwrap();
        let port = port.trim().parse::<u16>().unwrap();
        let anon = Hub::new(&format!("http://127.0.0.1:{port}"), None);
        let login = anon.sign_in("alex", "demo", "fixture").unwrap().unwrap();
        let hub = anon.with_token(Some(login.token));
        (server, anon, hub)
    }

    #[test]
    fn temporary_and_remembered_sign_out_require_confirmation() {
        let (_server, anon, _) = fixture("--lifecycle");
        let control = |mode: &str| anon.get(&format!("/api/test/{mode}")).unwrap();
        let before = control("issued");
        let session = anon.sign_in_once("alex", "demo").unwrap().unwrap();
        assert_eq!(control("issued"), before);
        assert!(session.token_id.is_none());
        assert_eq!(session.issued_seconds, Some(86400));
        assert_eq!(session.policy.unwrap().session_limit(), "24 h from sign-in");
        control("issue");
        let personal = anon.sign_in("alex", "demo", "fixture").unwrap().unwrap();
        assert_eq!(personal.unit.as_deref(), Some("12345678901234-123456"));
        assert!(personal.token_id.is_some());
        assert!(personal.issued_seconds.is_none());
        assert!(!personal.policy.unwrap().pat_expires);
        for login in [&session, &personal] {
            control("offline");
            assert!(anon.revoke(login).is_err());
            control("ambiguous");
            assert!(anon.revoke(login).is_err());
            control("online");
            assert!(anon.revoke(login).is_ok());
        }
        control("expire");
        assert!(anon.revoke(&session).is_err());
    }

    #[test]
    fn authenticated_lifecycle() {
        let (_server, anon, hub) = fixture("--lifecycle");
        let reader = hub.clone();
        let control = |mode: &str| anon.get(&format!("/api/test/{mode}")).unwrap();
        control("offline");
        let offline = hub.start("3").unwrap_err();
        assert!(offline.to_string().starts_with("Hub unavailable"));
        assert!(!hub.rejected());
        control("online");
        assert_eq!(reader.current().unwrap().activity, "2");
        control("forbidden");
        let denied = hub.start("3").unwrap_err();
        assert!(denied.to_string().starts_with("Administrator required"));
        let (_socket, events) = follow(&reader);
        assert!(matches!(receive(&events), Some(Event::Forbidden)));
        assert!(receive(&events).is_none());
        assert!(!hub.rejected());
        control("online");
        hub.start("3").unwrap();
        control("expire");
        let expired = reader.current().unwrap_err();
        assert!(expired.to_string().starts_with("Sign in again"));
        assert!(hub.rejected());
        assert_eq!(hub.power_off(), Err(crate::hub::HubError::Unauthorized));
        assert!(matches!(
            hub.raw(&hng_remotes::api::rf_status()),
            Ok((401, _))
        ));
        let (_socket, events) = follow(&hub);
        assert!(matches!(receive(&events), Some(Event::Unauthorized)));
        assert!(receive(&events).is_none());
        let login = hub.sign_in("alex", "demo", "fixture").unwrap().unwrap();
        let fresh = hub.with_token(Some(login.token));
        assert_eq!(fresh.current().unwrap().activity, "3");
        assert!(reader.rejected());
        assert_eq!(
            control("stats"),
            json!({"attempts":3,"accepted":1,"rejected":1})
        );
    }

    #[test]
    fn socket_rejection_stops_http_workers() {
        let (_server, anon, hub) = fixture("--lifecycle");
        anon.get("/api/test/expire").unwrap();
        let (_socket, events) = follow(&hub);
        assert!(matches!(receive(&events), Some(Event::Unauthorized)));
        assert!(receive(&events).is_none());
        assert!(hub.rejected());
        assert_eq!(hub.start("3"), Err(crate::hub::HubError::Unauthorized));
        assert_eq!(
            anon.get("/api/test/stats").unwrap(),
            json!({"attempts":0,"accepted":0,"rejected":1})
        );
    }

    #[test]
    fn signed_in_reconnect_restores_both_fields_without_replay() {
        let (_server, _anon, hub) = fixture("--reconnect");
        assert_eq!(hub.current().unwrap().activity, "-1");
        let (live, events) = follow(&hub);
        let next = || receive(&events).expect("event stream closed");
        assert!(matches!(next(), Event::Connected));
        assert!(matches!(next(), Event::Activity(a) if a.state == 0));
        assert!(matches!(next(), Event::SleepTimer(None)));
        assert!(matches!(next(), Event::Devices { full: true, .. }));
        let original = live.outbox().epoch();
        hub.send("1", "Up", KeyAction::Tap).unwrap();
        hub.start("3").unwrap();
        loop {
            match next() {
                Event::Disconnected => break,
                Event::Remotes(_) => continue,
                e => panic!("expected disconnect, got {e:?}"),
            }
        }
        assert!(!live.outbox().is_up());
        assert!(matches!(next(), Event::Connected));
        assert!(
            live.outbox()
                .send_at(original, json!({"action":"send_command"}))
                .is_err()
        );
        // The server repeats its state. Neither frame is an instruction to send anything.
        for _ in 0..2 {
            let activity = loop {
                match next() {
                    Event::Activity(a) => break a,
                    Event::Remotes(_) => continue,
                    event => panic!("unexpected {event:?}"),
                }
            };
            assert_eq!(activity.running_id(), Some("3"));
            assert_eq!(activity.state, 2);
            assert!(
                matches!(next(), Event::SleepTimer(Some(t)) if t.seconds_for(activity.running_id()) == Some(895))
            );
            assert!(
                matches!(next(), Event::Devices { states, full: true } if states[0].device == "1")
            );
        }
        let log = hub.get("/api/test/reconnect").unwrap();
        assert_eq!(log["connections"], 2);
        assert_eq!(log["writes"].as_array().unwrap().len(), 2);
        assert_eq!(log["writes"][0][0], "ir-send");
        assert_eq!(log["writes"][0][1]["command"], "Up");
        assert_eq!(log["writes"][1], json!(["activity", {"activity":"3"}]));
    }
}
