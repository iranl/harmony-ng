//! Pure-Rust RFC 6455 WebSocket client for Harmony-NG Hub `/ws` push events
//! (`docs/API.md` §10) plus a bounded per-Hub sanitized event ring buffer.
//!
//! Zero external dependencies: uses `std::net::TcpStream` with strict connect/read
//! timeouts, sends a valid `Sec-WebSocket-Key`, optionally authenticates via
//! `Authorization: Bearer <token>` (only after mDNS identity verification in
//! callers), and strictly sanitizes every event payload before caching or
//! returning it.
use crate::{
    api::redact_secrets,
    error::{Code, ToolError},
    identity::{Finder, Identity},
    policy::Hub,
};
use serde_json::{json, Value};
use std::{
    collections::{BTreeMap, VecDeque},
    io::{BufRead, BufReader, Read, Write},
    net::{SocketAddr, SocketAddrV4, TcpStream},
    sync::Mutex,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

const MAX_BUFFER_EVENTS: usize = 100;
const MAX_FRAME_LEN: usize = 256 * 1024;
const CONNECT_TIMEOUT: Duration = Duration::from_secs(3);

/// Bounded ring buffer of sanitized Hub WebSocket events per enrolled alias.
#[derive(Default)]
pub struct EventStore {
    buffers: Mutex<BTreeMap<String, VecDeque<Value>>>,
}

impl EventStore {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn push(&self, alias: &str, event: Value) {
        let mut map = self.buffers.lock().unwrap_or_else(|p| p.into_inner());
        let buf = map.entry(alias.to_string()).or_default();
        if buf.len() >= MAX_BUFFER_EVENTS {
            buf.pop_front();
        }
        buf.push_back(event);
    }

    pub fn recent(&self, alias: &str, types: &[String], limit: usize) -> Vec<Value> {
        let map = self.buffers.lock().unwrap_or_else(|p| p.into_inner());
        let Some(buf) = map.get(alias) else {
            return Vec::new();
        };
        let filtered: Vec<Value> = buf
            .iter()
            .filter(|ev| {
                types.is_empty()
                    || ev["type"]
                        .as_str()
                        .is_some_and(|t| types.iter().any(|w| w.eq_ignore_ascii_case(t)))
            })
            .cloned()
            .collect();
        let cap = limit.clamp(1, MAX_BUFFER_EVENTS);
        let start = filtered.len().saturating_sub(cap);
        filtered[start..].to_vec()
    }
}

pub struct CaptureRequest<'a> {
    pub port: u16,
    pub alias: &'a str,
    pub hub: &'a Hub,
    pub identity: &'a Identity,
    pub finder: &'a dyn Finder,
    pub store: &'a EventStore,
    pub wait_ms: u64,
    pub types: &'a [String],
    pub limit: usize,
}

/// Captures live `/ws` events for up to `wait_ms` (0 = buffer only), appends them
/// to `store`, and returns the sanitized event list matching `types` and `limit`.
pub fn capture(req: CaptureRequest<'_>) -> Result<Value, ToolError> {
    let CaptureRequest {
        port,
        alias,
        hub,
        identity,
        finder,
        store,
        wait_ms,
        types,
        limit,
    } = req;
    let wait_ms = wait_ms.min(15_000);
    if wait_ms == 0 {
        let events = store.recent(alias, types, limit);
        return Ok(json!({
            "hub": alias,
            "captured_now": 0,
            "returned": events.len(),
            "events": events,
        }));
    }

    let token = match hub.token() {
        None => None,
        Some(Err(())) => {
            return Err(ToolError::new(
                Code::TokenMissing,
                "The token variable for this Hub is missing or malformed.",
            ))
        }
        Some(Ok(t)) => {
            if hub.confirm_by_mdns {
                identity.confirm(hub, finder)?;
            }
            Some(t)
        }
    };

    let addr = SocketAddr::V4(SocketAddrV4::new(hub.address, port));
    let raw_events = read_ws_events(
        addr,
        token.as_deref(),
        Duration::from_millis(wait_ms),
        MAX_BUFFER_EVENTS,
    )?;

    let mut captured_now = 0usize;
    for raw in raw_events {
        let clean = sanitize_event(&raw);
        store.push(alias, clean);
        captured_now += 1;
    }

    let events = store.recent(alias, types, limit);
    Ok(json!({
        "hub": alias,
        "waited_ms": wait_ms,
        "captured_now": captured_now,
        "returned": events.len(),
        "events": events,
    }))
}

/// Connects to `ws://<addr>/ws` and collects JSON text frames until `duration`
/// elapses or `max_frames` frames are received. Exposed to tests directly.
pub(crate) fn read_ws_events(
    addr: SocketAddr,
    token: Option<&str>,
    duration: Duration,
    max_frames: usize,
) -> Result<Vec<Value>, ToolError> {
    let mut stream = TcpStream::connect_timeout(&addr, CONNECT_TIMEOUT).map_err(|_| {
        ToolError::new(
            Code::Unreachable,
            "Could not connect to the Hub WebSocket (/ws).",
        )
    })?;
    let _ = stream.set_write_timeout(Some(CONNECT_TIMEOUT));
    let _ = stream.set_read_timeout(Some(CONNECT_TIMEOUT));

    let ws_key = make_ws_key();
    let mut req = format!(
        "GET /ws HTTP/1.1\r\n\
         Host: {addr}\r\n\
         Upgrade: websocket\r\n\
         Connection: Upgrade\r\n\
         Sec-WebSocket-Key: {ws_key}\r\n\
         Sec-WebSocket-Version: 13\r\n"
    );
    if let Some(tok) = token {
        req.push_str(&format!("Authorization: Bearer {tok}\r\n"));
    }
    req.push_str("\r\n");
    stream.write_all(req.as_bytes()).map_err(|_| {
        ToolError::new(
            Code::Unreachable,
            "Failed to send WebSocket upgrade request.",
        )
    })?;
    stream.flush().ok();

    let mut reader = BufReader::new(
        stream
            .try_clone()
            .map_err(|_| ToolError::new(Code::Unreachable, "Failed to clone WebSocket stream."))?,
    );
    let mut status_line = String::new();
    reader
        .read_line(&mut status_line)
        .map_err(|_| ToolError::new(Code::Timeout, "Hub did not answer the WebSocket upgrade."))?;
    if !status_line.contains(" 101 ") {
        if status_line.contains(" 401 ") {
            return Err(ToolError::new(
                Code::AuthRequired,
                "The Hub refused WebSocket authentication.",
            ));
        }
        return Err(ToolError::new(
            Code::InvalidResponse,
            "The Hub did not accept the WebSocket upgrade.",
        ));
    }
    loop {
        let mut line = String::new();
        let n = reader
            .read_line(&mut line)
            .map_err(|_| ToolError::new(Code::Timeout, "Interrupted reading WebSocket headers."))?;
        if n == 0 || line == "\r\n" || line == "\n" {
            break;
        }
    }

    let deadline = Instant::now() + duration;
    let mut out = Vec::new();
    while out.len() < max_frames {
        let Some(remaining) = deadline.checked_duration_since(Instant::now()) else {
            break;
        };
        if remaining.is_zero() {
            break;
        }
        let step = remaining.min(Duration::from_millis(250));
        let _ = reader.get_ref().set_read_timeout(Some(step));
        match read_frame(&mut reader) {
            Ok(Some(Frame::Text(payload))) => {
                if let Ok(v) = serde_json::from_slice::<Value>(&payload) {
                    out.push(v);
                }
            }
            Ok(Some(Frame::Ping(data))) => {
                let _ = write_masked_frame(&mut stream, 0xA, &data);
            }
            Ok(Some(Frame::Close)) => break,
            Ok(Some(Frame::Other)) => continue,
            Ok(None) => break,
            Err(e)
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                ) =>
            {
                continue;
            }
            Err(_) => break,
        }
    }
    let _ = write_masked_frame(&mut stream, 0x8, &[]);
    Ok(out)
}

enum Frame {
    Text(Vec<u8>),
    Ping(Vec<u8>),
    Close,
    Other,
}

fn read_frame(r: &mut impl Read) -> std::io::Result<Option<Frame>> {
    let mut hdr = [0u8; 2];
    match r.read_exact(&mut hdr) {
        Ok(()) => {}
        Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => return Ok(None),
        Err(e) => return Err(e),
    }
    let opcode = hdr[0] & 0x0F;
    let masked = (hdr[1] & 0x80) != 0;
    let len_code = hdr[1] & 0x7F;
    let len: usize = match len_code {
        0..=125 => usize::from(len_code),
        126 => {
            let mut b = [0u8; 2];
            r.read_exact(&mut b)?;
            usize::from(u16::from_be_bytes(b))
        }
        127 => {
            let mut b = [0u8; 8];
            r.read_exact(&mut b)?;
            usize::try_from(u64::from_be_bytes(b)).unwrap_or(MAX_FRAME_LEN + 1)
        }
        _ => unreachable!(),
    };
    if len > MAX_FRAME_LEN {
        return Ok(Some(Frame::Close));
    }
    let mask = if masked {
        let mut m = [0u8; 4];
        r.read_exact(&mut m)?;
        Some(m)
    } else {
        None
    };
    let mut payload = vec![0u8; len];
    r.read_exact(&mut payload)?;
    if let Some(m) = mask {
        for (i, b) in payload.iter_mut().enumerate() {
            *b ^= m[i % 4];
        }
    }
    Ok(Some(match opcode {
        0x1 => Frame::Text(payload),
        0x8 => Frame::Close,
        0x9 => Frame::Ping(payload),
        _ => Frame::Other,
    }))
}

fn write_masked_frame(w: &mut impl Write, opcode: u8, payload: &[u8]) -> std::io::Result<()> {
    let mut frame = Vec::with_capacity(payload.len() + 8);
    frame.push(0x80 | (opcode & 0x0F));
    if payload.len() <= 125 {
        frame.push(0x80 | (payload.len() as u8));
    } else {
        frame.push(0x80 | 126);
        frame.extend_from_slice(&(payload.len() as u16).to_be_bytes());
    }
    let mask = [0x12u8, 0x34, 0x56, 0x78];
    frame.extend_from_slice(&mask);
    for (i, b) in payload.iter().enumerate() {
        frame.push(b ^ mask[i % 4]);
    }
    w.write_all(&frame)?;
    w.flush()
}

fn make_ws_key() -> String {
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(1);
    let mut bytes = [0u8; 16];
    for (i, b) in bytes.iter_mut().enumerate() {
        *b = ((nanos >> ((i * 7) % 64)) as u8) ^ ((i as u8).wrapping_mul(37));
    }
    base64_encode(&bytes)
}

fn base64_encode(input: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(input.len().div_ceil(3) * 4);
    for chunk in input.chunks(3) {
        let b0 = u32::from(chunk[0]);
        let b1 = if chunk.len() > 1 {
            u32::from(chunk[1])
        } else {
            0
        };
        let b2 = if chunk.len() > 2 {
            u32::from(chunk[2])
        } else {
            0
        };
        let triple = (b0 << 16) | (b1 << 8) | b2;
        out.push(TABLE[((triple >> 18) & 0x3F) as usize] as char);
        out.push(TABLE[((triple >> 12) & 0x3F) as usize] as char);
        if chunk.len() > 1 {
            out.push(TABLE[((triple >> 6) & 0x3F) as usize] as char);
        } else {
            out.push('=');
        }
        if chunk.len() > 2 {
            out.push(TABLE[(triple & 0x3F) as usize] as char);
        } else {
            out.push('=');
        }
    }
    out
}

/// Strictly strips secrets, MAC/RF addresses, raw IR hex codes, and control bytes
/// from pushed Hub WebSocket events.
pub fn sanitize_event(raw: &Value) -> Value {
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let ev_type = raw["type"]
        .as_str()
        .or_else(|| raw["event"].as_str())
        .map(|s| {
            s.chars()
                .filter(|c| !c.is_control())
                .take(48)
                .collect::<String>()
        })
        .unwrap_or_else(|| "unknown".to_string());
    let mut out = serde_json::Map::new();
    out.insert("received_at_s".into(), json!(ts));
    out.insert("type".into(), json!(ev_type));
    if let Some(obj) = raw.as_object() {
        for (k, v) in obj {
            let kl = k.to_ascii_lowercase();
            if matches!(
                kl.as_str(),
                "type"
                    | "event"
                    | "token"
                    | "password"
                    | "httppassword"
                    | "httptoken"
                    | "bdaddr"
                    | "mac"
                    | "address"
                    | "rf_address"
                    | "raw"
                    | "keycode"
                    | "pronto"
                    | "code"
                    | "hex"
                    | "secret"
                    | "psk"
                    | "broker"
            ) {
                continue;
            }
            if let Some(clean) = sanitize_value(v, 0) {
                out.insert(k.clone(), clean);
            }
        }
    }
    Value::Object(out)
}

fn sanitize_value(v: &Value, depth: usize) -> Option<Value> {
    if depth > 3 {
        return None;
    }
    match v {
        Value::Bool(b) => Some(json!(b)),
        Value::Number(n) => Some(Value::Number(n.clone())),
        Value::Null => Some(Value::Null),
        Value::String(s) => {
            let clean = redact_secrets(s);
            let clipped: String = clean
                .chars()
                .filter(|c| !c.is_control())
                .take(160)
                .collect();
            Some(json!(clipped))
        }
        Value::Array(arr) => Some(Value::Array(
            arr.iter()
                .take(32)
                .filter_map(|item| sanitize_value(item, depth + 1))
                .collect(),
        )),
        Value::Object(obj) => {
            let mut m = serde_json::Map::new();
            for (k, val) in obj.iter().take(32) {
                let kl = k.to_ascii_lowercase();
                if matches!(
                    kl.as_str(),
                    "token"
                        | "password"
                        | "bdaddr"
                        | "mac"
                        | "address"
                        | "rf_address"
                        | "raw"
                        | "keycode"
                        | "secret"
                        | "psk"
                        | "host"
                        | "hosts"
                ) {
                    continue;
                }
                if let Some(cv) = sanitize_value(val, depth + 1) {
                    m.insert(k.clone(), cv);
                }
            }
            Some(Value::Object(m))
        }
    }
}
