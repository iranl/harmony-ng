//! Pure-Rust RFC 6455 WebSocket client for Harmony-NG Hub `/ws` push events
//! (`docs/API.md` §10) plus a bounded per-Hub sanitized event ring buffer.
//!
//! Zero external dependencies: uses `std::net::TcpStream` with strict connect/read
//! timeouts, caps HTTP 101 upgrade headers, generates a fresh unpredictable 4-byte
//! client mask per frame (RFC 6455 §5.3), reassembles fragmented text messages
//! with interleaved control frames (RFC 6455 §5.4), sends a valid `Sec-WebSocket-Key`,
//! optionally authenticates via `Authorization: Bearer <token>` (only after mDNS
//! identity verification in callers), and strictly sanitizes every event payload
//! before caching or returning it.
use crate::{
    api::redact_secrets,
    error::{Code, ToolError},
    identity::{Finder, Identity},
    policy::Hub,
};
use serde_json::{json, Value};
use std::{
    collections::{hash_map::RandomState, BTreeMap, VecDeque},
    hash::{BuildHasher, Hasher},
    io::{BufRead, BufReader, Read, Write},
    net::{SocketAddr, SocketAddrV4, TcpStream},
    sync::{
        atomic::{AtomicU64, Ordering},
        Mutex,
    },
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

const MAX_BUFFER_EVENTS: usize = 100;
const MAX_FRAME_LEN: usize = 256 * 1024;
const MAX_CONTROL_LEN: usize = 125;
const MAX_UPGRADE_HEADERS: usize = 64;
const MAX_UPGRADE_HEADER_BYTES: u64 = 16 * 1024;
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

/// Connects to `ws://<addr>/ws` and collects JSON text messages (including
/// RFC 6455 §5.4 fragmented text messages up to `MAX_FRAME_LEN` with interleaved
/// `Ping`/`Pong`/`Close` control frames) until `duration` elapses or `max_frames`
/// messages are received.
///
/// Only an idle `WouldBlock`/`TimedOut` *before* byte 0 of a frame header is
/// retried; any mid-frame timeout, premature EOF, or invalid fragmentation
/// terminates the session immediately so stream framing cannot desynchronize.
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
    let mut remaining_header_bytes = MAX_UPGRADE_HEADER_BYTES;
    let status_line = read_upgrade_line(
        &mut reader,
        &mut remaining_header_bytes,
        "Hub did not answer the WebSocket upgrade.",
    )?;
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
    let mut header_count = 0usize;
    loop {
        let line = read_upgrade_line(
            &mut reader,
            &mut remaining_header_bytes,
            "Interrupted reading WebSocket headers.",
        )?;
        if line.is_empty() {
            return Err(ToolError::new(
                Code::InvalidResponse,
                "Incomplete WebSocket upgrade headers.",
            ));
        }
        if line == "\r\n" || line == "\n" {
            break;
        }
        header_count += 1;
        if header_count > MAX_UPGRADE_HEADERS {
            return Err(ToolError::new(
                Code::InvalidResponse,
                "WebSocket upgrade response contained too many headers.",
            ));
        }
    }

    let deadline = Instant::now() + duration;
    let mut out = Vec::new();
    let mut frag = FragState::None;
    while out.len() < max_frames {
        let Some(remaining) = deadline.checked_duration_since(Instant::now()) else {
            break;
        };
        if remaining.is_zero() {
            break;
        }
        let step = remaining.min(Duration::from_millis(250));
        let _ = reader.get_ref().set_read_timeout(Some(step));
        match read_raw_frame(&mut reader) {
            Ok(FrameRead::IdleTimeout) => continue,
            Ok(FrameRead::Eof) => break,
            Err(_) => break,
            Ok(FrameRead::Frame(frame)) => match frame.opcode {
                0x0 => match &mut frag {
                    FragState::None => break,
                    FragState::Text(buf) => {
                        if buf.len().saturating_add(frame.payload.len()) > MAX_FRAME_LEN {
                            break;
                        }
                        buf.extend_from_slice(&frame.payload);
                        if frame.fin {
                            let bytes = std::mem::take(buf);
                            frag = FragState::None;
                            if let Ok(text) = std::str::from_utf8(&bytes) {
                                if let Ok(v) = serde_json::from_str::<Value>(text) {
                                    out.push(v);
                                }
                            }
                        }
                    }
                    FragState::Binary(total) => {
                        *total = total.saturating_add(frame.payload.len());
                        if *total > MAX_FRAME_LEN {
                            break;
                        }
                        if frame.fin {
                            frag = FragState::None;
                        }
                    }
                },
                0x1 => {
                    if !matches!(frag, FragState::None) {
                        break;
                    }
                    if frame.fin {
                        if let Ok(text) = std::str::from_utf8(&frame.payload) {
                            if let Ok(v) = serde_json::from_str::<Value>(text) {
                                out.push(v);
                            }
                        }
                    } else {
                        frag = FragState::Text(frame.payload);
                    }
                }
                0x2 => {
                    if !matches!(frag, FragState::None) {
                        break;
                    }
                    if !frame.fin {
                        frag = FragState::Binary(frame.payload.len());
                    }
                }
                0x8 => break,
                0x9 => {
                    let _ = write_masked_frame(&mut stream, 0xA, &frame.payload);
                }
                0xA => continue,
                _ => break,
            },
        }
    }
    let _ = write_masked_frame(&mut stream, 0x8, &[]);
    Ok(out)
}

fn read_upgrade_line(
    reader: &mut impl BufRead,
    remaining: &mut u64,
    timeout_msg: &'static str,
) -> Result<String, ToolError> {
    let cap = remaining.saturating_add(1);
    let mut line = String::new();
    let n = reader
        .by_ref()
        .take(cap)
        .read_line(&mut line)
        .map_err(|e| {
            if e.kind() == std::io::ErrorKind::InvalidData {
                ToolError::new(
                    Code::InvalidResponse,
                    "Invalid UTF-8 in WebSocket upgrade response.",
                )
            } else {
                ToolError::new(Code::Timeout, timeout_msg)
            }
        })?;
    if (n as u64) > *remaining {
        return Err(ToolError::new(
            Code::InvalidResponse,
            "WebSocket upgrade headers exceeded 16 KB limit.",
        ));
    }
    *remaining -= n as u64;
    Ok(line)
}

enum FragState {
    None,
    Text(Vec<u8>),
    Binary(usize),
}

pub(crate) struct RawFrame {
    pub(crate) fin: bool,
    pub(crate) opcode: u8,
    pub(crate) payload: Vec<u8>,
}

pub(crate) enum FrameRead {
    Frame(RawFrame),
    IdleTimeout,
    Eof,
}

pub(crate) fn read_raw_frame(r: &mut impl Read) -> std::io::Result<FrameRead> {
    let mut b0 = [0u8; 1];
    loop {
        match r.read(&mut b0) {
            Ok(0) => return Ok(FrameRead::Eof),
            Ok(_) => break,
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(e)
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                ) =>
            {
                return Ok(FrameRead::IdleTimeout);
            }
            Err(e) => return Err(e),
        }
    }
    // Once byte 0 of the header is consumed, any timeout or EOF is mid-frame and
    // must propagate as `Err` so the caller breaks rather than desynchronizing.
    let hdr0 = b0[0];
    if (hdr0 & 0x70) != 0 {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "non-zero WebSocket RSV bits",
        ));
    }
    let fin = (hdr0 & 0x80) != 0;
    let opcode = hdr0 & 0x0F;

    let mut b1 = [0u8; 1];
    r.read_exact(&mut b1)?;
    let masked = (b1[0] & 0x80) != 0;
    let len_code = b1[0] & 0x7F;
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
    if (opcode & 0x08) != 0 && (!fin || len > MAX_CONTROL_LEN) {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "invalid WebSocket control frame",
        ));
    }
    if len > MAX_FRAME_LEN {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "WebSocket frame exceeds maximum length",
        ));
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
    Ok(FrameRead::Frame(RawFrame {
        fin,
        opcode,
        payload,
    }))
}

fn next_mask_key() -> [u8; 4] {
    static SEQ: AtomicU64 = AtomicU64::new(1);
    let mut hasher = RandomState::new().build_hasher();
    hasher.write_u64(SEQ.fetch_add(1, Ordering::Relaxed));
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    hasher.write_u128(nanos);
    let h = hasher.finish();
    ((h as u32) ^ ((h >> 32) as u32)).to_ne_bytes()
}

pub(crate) fn write_masked_frame(
    w: &mut impl Write,
    opcode: u8,
    payload: &[u8],
) -> std::io::Result<()> {
    let mut frame = Vec::with_capacity(payload.len() + 14);
    frame.push(0x80 | (opcode & 0x0F));
    if payload.len() <= 125 {
        frame.push(0x80 | (payload.len() as u8));
    } else if payload.len() <= usize::from(u16::MAX) {
        frame.push(0x80 | 126);
        frame.extend_from_slice(&(payload.len() as u16).to_be_bytes());
    } else {
        frame.push(0x80 | 127);
        frame.extend_from_slice(&(payload.len() as u64).to_be_bytes());
    }
    let mask = next_mask_key();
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

fn is_sensitive_key(key: &str) -> bool {
    matches!(
        key.to_ascii_lowercase().as_str(),
        "token"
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
            | "host"
            | "hosts"
    )
}

/// Strictly strips secrets, MAC/RF addresses, hosts, raw IR hex codes, and control
/// bytes from pushed Hub WebSocket events.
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
            if k.eq_ignore_ascii_case("type")
                || k.eq_ignore_ascii_case("event")
                || is_sensitive_key(k)
            {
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
                if is_sensitive_key(k) {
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
