//! The remotes a Hub knows, unpairing one and pairing a PS3 remote (`hng_remotes`, its spec
//! `docs/REMOTES_SCREEN.md`), over the Hub's REST API with a [`Session`]. The live key presses
//! come over [`super::live`].

use hng_remotes::api::{Call, Method, Problem};
use serde_json::Value;

use super::plugins::Session;
use crate::net::{NetError, Request};

pub use hng_remotes::*;

/// Why a remotes request failed.
#[derive(Debug, thiserror::Error)]
pub enum RemotesError {
    #[error(transparent)]
    Net(#[from] NetError),
    #[error("{0}")]
    Hub(#[from] Problem),
}

fn send(session: &Session, call: &Call) -> Result<Value, RemotesError> {
    let request = match call.method {
        Method::Get => Request::get(call.path),
        Method::Post => Request::post(call.path, call.body.as_deref().unwrap_or("{}")),
    };
    let response = session.exchange(request, call.timeout)?;
    Ok(api::read(response.status, &response.body)?)
}

/// The remotes, read once (the WebSocket's snapshot gives the same).
pub fn list(session: &Session) -> Result<Remotes, RemotesError> {
    let mut remotes = Remotes::default();
    remotes.apply_rf_status(&send(session, &api::rf_status())?);
    // a Hub without Bluetooth still has its RF remotes
    if let Ok(bt) = send(session, &api::bt_status()) {
        remotes.apply_bt_status(&bt);
    }
    Ok(remotes)
}

/// Unpairs `remote` (unchecking it).
pub fn unpair(session: &Session, remote: &Remote) -> Result<(), RemotesError> {
    send(session, &api::unpair(remote)).map(|_| ())
}

/// Starts the Hub's search for a PS3 remote held in pairing.
pub fn pair_ps3(session: &Session) -> Result<(), RemotesError> {
    send(session, &api::pair_ps3()).map(|_| ())
}

/// The Hub rejects occupied slots too. Do not use a cached UI list to pick a slot.
#[derive(Debug, thiserror::Error)]
pub enum RadioError {
    #[error(transparent)]
    Request(#[from] RemotesError),
    #[error("The Hub is already pairing or updating a remote. Wait for it to finish.")]
    Busy,
    #[error("All six remote slots are in use. Check the list before removing a remote.")]
    Full,
    #[error("Setup couldn’t verify the Hub’s radio status. Check its connection and firmware.")]
    Status,
    #[error("The Hub didn’t confirm the search. Check the list before trying again.")]
    Unconfirmed,
}

pub fn available_slot(status: &Value) -> Result<u8, RadioError> {
    use hng_remotes::radio::{self, SlotError};
    radio::available_slot(status).map_err(|error| match error {
        SlotError::Busy => RadioError::Busy,
        SlotError::Full => RadioError::Full,
        SlotError::Status => RadioError::Status,
    })
}

fn start_search(
    mut request: impl FnMut(&Call) -> Result<Value, RemotesError>,
) -> Result<u8, RadioError> {
    let slot = available_slot(&request(&api::rf_status())?)?;
    let reply = request(&api::pair_rf(slot).ok_or(RadioError::Status)?)?;
    if reply["status"] != "pairing_started" {
        return Err(RadioError::Unconfirmed);
    }
    Ok(slot)
}

/// Acknowledgement only. The requested slot has to become active to confirm a pairing.
pub fn pair_rf(session: &Session) -> Result<u8, RadioError> {
    start_search(|call| send(session, call))
}

pub fn radio_status(session: &Session) -> Result<Value, RemotesError> {
    send(session, &api::rf_status())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn status() -> Value {
        let slots: Vec<_> = (1..=6)
            .rev()
            .map(|n| json!({"slot":n, "active":n==1}))
            .collect();
        json!({"running":true,"ok":true,"ota":{"in_progress":false},"pairing_active":false,"slots":slots})
    }

    #[test]
    fn rf_pair_only_targets_a_specific_unused_slot() {
        assert!(api::pair_rf(0).is_none());
        assert!(api::pair_rf(7).is_none());
        for slot in 1..=6 {
            let mut value = status();
            for row in value["slots"].as_array_mut().unwrap() {
                row["active"] = json!(row["slot"] != slot);
            }
            let mut calls = 0;
            let started = start_search(|call| {
                calls += 1;
                if calls == 1 {
                    assert_eq!(call, &api::rf_status());
                    return Ok(value.clone());
                }
                assert_eq!(call.method, Method::Post);
                assert_eq!(call.path, format!("/api/rf/pair?slot={slot}"));
                Ok(json!({"status":"pairing_started"}))
            });
            assert_eq!(started.unwrap(), slot);
            assert_eq!(calls, 2);
        }
    }

    #[test]
    fn rf_pair_skips_ambiguous_or_busy_hubs_without_a_post() {
        let mut full = status();
        for slot in full["slots"].as_array_mut().unwrap() {
            slot["active"] = json!(true);
        }
        let mut cases = vec![full, json!({})];
        for (path, field) in [
            ("/running", json!(false)),
            ("/pairing_active", json!(true)),
            ("/pairing_active", Value::Null),
            ("/ota/in_progress", json!(true)),
            ("/slots/0/active", Value::Null),
            ("/slots/0/slot", json!(1)),
            ("/slots/0/slot", json!(7)),
            ("/slots", json!([{"slot":1,"active":false}])),
        ] {
            let mut v = status();
            *v.pointer_mut(path).unwrap() = field;
            cases.push(v);
        }
        for value in cases {
            assert!(start_search(|call| {
                assert_eq!(call, &api::rf_status());
                Ok(value.clone())
            })
            .is_err());
        }
    }

    #[test]
    fn rf_pair_does_not_retry_a_refusal_or_accept_an_unexpected_ack() {
        for refused in [true, false] {
            let mut calls = 0;
            assert!(start_search(|call| {
                calls += 1;
                if call.method == Method::Get {
                    return Ok(status());
                }
                if refused {
                    return Err(Problem::Refused {
                        status: 409,
                        message: String::new(),
                    }
                    .into());
                }
                Ok(json!({"ok":true}))
            })
            .is_err());
            assert_eq!(calls, 2);
        }
    }
}
