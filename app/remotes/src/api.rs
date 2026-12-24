//! The Hub's requests for the remotes screen (`docs/API.md` 6, 7 and 10). Each app sends them
//! with its own HTTP client and reads the answer with [`read`]. They need an admin session when
//! the Hub's sign-in is on; the WebSocket takes any session.

use std::time::Duration;

use serde_json::{json, Value};

use crate::{Kind, Remote};

/// The WebSocket's path on the Hub's port 8089; the token goes as `?token=` or `Authorization`.
pub const WS_PATH: &str = "/ws";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Method {
    Get,
    Post,
}

/// One request.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Call {
    pub method: Method,
    pub path: &'static str,
    pub body: Option<String>,
    pub timeout: Duration,
}

const TIMEOUT: Duration = Duration::from_secs(10);

fn get(path: &'static str) -> Call {
    Call {
        method: Method::Get,
        path,
        body: None,
        timeout: TIMEOUT,
    }
}

fn post(path: &'static str, body: Value) -> Call {
    Call {
        method: Method::Post,
        path,
        body: Some(body.to_string()),
        timeout: TIMEOUT,
    }
}

/// The RF remotes (`Remotes::apply_rf_status` reads it).
pub fn rf_status() -> Call {
    get("/api/rf/status")
}

/// The Bluetooth remotes (`Remotes::apply_bt_status` reads it).
pub fn bt_status() -> Call {
    get("/api/bt-status")
}

/// Unpairs `remote`: what unchecking it does. An RF remote is named by its slot: an unpair
/// without one would unpair every RF remote.
pub fn unpair(remote: &Remote) -> Call {
    match remote.kind {
        Kind::Rf { slot } => post("/api/rf/unpair", json!({ "slot": slot })),
        Kind::Bluetooth => post("/api/remote-unpair", json!({})),
        Kind::Ps3 => post("/api/bt-classic-input", json!({ "action": "forget" })),
    }
}

/// Only use a numbered RF slot. An unqualified request lets the Hub choose.
pub fn pair_rf(slot: u8) -> Option<Call> {
    let path = [
        "/api/rf/pair?slot=1",
        "/api/rf/pair?slot=2",
        "/api/rf/pair?slot=3",
        "/api/rf/pair?slot=4",
        "/api/rf/pair?slot=5",
        "/api/rf/pair?slot=6",
    ]
    .get(usize::from(slot.checked_sub(1)?))?;
    Some(post(path, json!({})))
}

/// Starts looking for a PS3 remote held in pairing (START and ENTER): the Hub looks for about
/// ten seconds, with `classic_input.pairing` true meanwhile.
pub fn pair_ps3() -> Call {
    post("/api/bt-classic-input", json!({ "action": "pair" }))
}

/// Why a request failed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Problem {
    /// No session, or it ended (`401`), or not an admin's (`403`).
    SignInNeeded,
    /// The Hub's build has no such route (`404`): older than the feature.
    NotSupported,
    /// Bluetooth is off on the Hub (`503`).
    BluetoothOff,
    /// The Hub answered with an error of its own.
    Refused { status: u16, message: String },
    /// The answer is not what the Hub sends.
    BadAnswer(String),
}

impl std::fmt::Display for Problem {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::SignInNeeded => write!(f, "sign in to the Hub as an admin first"),
            Self::NotSupported => write!(f, "this Hub's Harmony-NG does not have it"),
            Self::BluetoothOff => write!(f, "Bluetooth is off on the Hub"),
            Self::Refused { message, .. } => write!(f, "the Hub refused: {message}"),
            Self::BadAnswer(e) => write!(f, "the Hub's answer was not understood: {e}"),
        }
    }
}

impl std::error::Error for Problem {}

/// The answer's JSON, or why not.
pub fn read(status: u16, body: &[u8]) -> Result<Value, Problem> {
    let json = serde_json::from_slice::<Value>(body);
    match status {
        200 => json.map_err(|e| Problem::BadAnswer(e.to_string())),
        401 | 403 => Err(Problem::SignInNeeded),
        404 => Err(Problem::NotSupported),
        503 => Err(Problem::BluetoothOff),
        status => Err(Problem::Refused {
            status,
            message: json
                .ok()
                .and_then(|v| {
                    v.get("error")
                        .or(v.get("message"))?
                        .as_str()
                        .map(str::to_owned)
                })
                .unwrap_or_else(|| format!("HTTP {status}")),
        }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Family;

    fn remote(kind: Kind) -> Remote {
        Remote {
            id: "x".into(),
            kind,
            model: crate::Model::Unknown,
            family: Family::Generic,
            name: "x".into(),
            touchscreen: None,
            battery: None,
            connected: false,
        }
    }

    #[test]
    fn an_rf_unpair_always_names_its_slot() {
        let call = unpair(&remote(Kind::Rf { slot: 3 }));
        assert_eq!(call.path, "/api/rf/unpair");
        assert_eq!(call.body.as_deref(), Some(r#"{"slot":3}"#));
        assert_eq!(unpair(&remote(Kind::Bluetooth)).path, "/api/remote-unpair");
        assert_eq!(
            unpair(&remote(Kind::Ps3)).body.as_deref(),
            Some(r#"{"action":"forget"}"#)
        );
        assert_eq!(pair_ps3().path, "/api/bt-classic-input");
        assert_eq!(pair_ps3().body.as_deref(), Some(r#"{"action":"pair"}"#));
    }

    #[test]
    fn answers_map_to_problems() {
        assert!(read(200, br#"{"ok":true}"#).is_ok());
        assert_eq!(read(401, b""), Err(Problem::SignInNeeded));
        assert_eq!(read(404, b""), Err(Problem::NotSupported));
        assert_eq!(read(503, b"{}"), Err(Problem::BluetoothOff));
        assert_eq!(
            read(400, br#"{"ok":false,"error":"Unknown action"}"#),
            Err(Problem::Refused {
                status: 400,
                message: "Unknown action".into()
            })
        );
    }
}
