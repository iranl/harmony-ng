//! Pair the physical Sony BD remote to the Hub. This is separate from making
//! the Hub emulate a remote to control a PlayStation.
use super::{Busy, RemotesScreen, Stop, send, stop_for, unreachable};
use crate::hub::Hub;
use hng_remotes::{
    api::{self, Problem},
    text,
};
use std::time::Duration;

pub(super) const SEARCH_SECONDS: u64 = 11;
const LIMIT: Duration = Duration::from_secs(20);

pub(super) enum Start {
    Searching,
    Unavailable(Stop),
}

pub(super) fn start(hub: &Hub) -> Result<Start, Stop> {
    let (status, body) = hub.raw(&api::pair_ps3()).map_err(|e| unreachable(&e))?;
    response(status, &body)
}

fn response(status: u16, body: &[u8]) -> Result<Start, Stop> {
    super::require_access(status)?;
    match api::read(status, body) {
        Ok(v) if v["ok"] == true => Ok(Start::Searching),
        Ok(v) => Err(Stop {
            title: "Pairing could not start".into(),
            detail: v["error"]
                .as_str()
                .unwrap_or("The Hub did not confirm the request.")
                .into(),
            sign_in: false,
        }),
        Err(Problem::NotSupported) => Ok(Start::Unavailable(Stop {
            title: "PS3 pairing unavailable".into(),
            detail: "This Hub needs a Harmony-NG build with PS3 Blu-ray remote support.".into(),
            sign_in: false,
        })),
        Err(Problem::BluetoothOff) => Ok(Start::Unavailable(stop_for(
            &Problem::BluetoothOff,
            "start pairing",
        ))),
        Err(problem) => Err(stop_for(&problem, "start pairing")),
    }
}

pub(super) fn status(hub: &Hub) -> Result<serde_json::Value, Stop> {
    let mut call = api::bt_status();
    call.timeout = Duration::from_secs(3);
    let bt = send(hub, call, "check Bluetooth")?;
    if bt["running"] == false {
        return Err(stop_for(&Problem::BluetoothOff, "check Bluetooth"));
    }
    if !bt.is_object() || bt["ok"] == false {
        return Err(stop_for(
            &Problem::BadAnswer("Invalid Bluetooth status".into()),
            "check Bluetooth",
        ));
    }
    Ok(bt)
}

impl RemotesScreen {
    pub(super) fn can_pair(&self) -> bool {
        // Firmware omits bd_remote until the first search. Its absence alone
        // says nothing about whether POST /api/bt-bd-remote is implemented.
        self.loaded
            && self.busy.is_none()
            && self.confirm.is_none()
            && self.bt_issue.is_none()
            && self.remotes.ps3.is_none()
            && !self.problem.as_ref().is_some_and(|p| p.sign_in)
    }

    pub(super) fn finish_pair(&mut self, result: Result<(), Stop>) {
        self.busy = None;
        self.pair_task = None;
        self.pair_started = None;
        match result {
            Ok(()) => {
                self.notice = Some("PS3 Blu-ray remote paired".into());
                self.problem = None;
            }
            Err(stop) => self.problem = Some(stop),
        }
    }

    // A successful POST only starts discovery. Wait for a registered address,
    // even if the remote has already gone to sleep by the time we read it.
    pub(super) fn check_pair(&mut self, now: u64, read: Result<serde_json::Value, Stop>) {
        if self.busy != Some(Busy::Pairing) {
            return;
        }
        let Some(started) = self.pair_started else {
            return;
        };
        let elapsed = Duration::from_millis(now.saturating_sub(started));
        match read {
            Ok(bt) => self.remotes.apply_bt_status(&bt),
            Err(stop) => {
                if stop.sign_in || elapsed >= LIMIT {
                    self.finish_pair(Err(stop));
                }
                return;
            }
        }
        if self.remotes.ps3.is_some() {
            self.finish_pair(Ok(()));
        } else if elapsed >= LIMIT
            || (!self.remotes.ps3_pairing && elapsed.as_secs() >= SEARCH_SECONDS)
        {
            self.finish_pair(Err(Stop {
                title: text::PS3_NOT_FOUND.0.into(),
                detail: text::PS3_NOT_FOUND.1.into(),
                sign_in: false,
            }));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn searching() -> RemotesScreen {
        let mut screen = RemotesScreen::new();
        screen.loaded = true;
        screen.busy = Some(Busy::Pairing);
        screen.pair_started = Some(0);
        screen
    }

    #[test]
    fn first_pair_does_not_need_a_previous_registration() {
        let mut screen = RemotesScreen::new();
        screen.loaded = true;
        screen.remotes.apply_bt_status(&json!({"running":true}));
        assert!(!screen.remotes.ps3_supported);
        assert!(screen.can_pair());
        screen.confirm = Some("rf-slot-1".into());
        assert!(!screen.can_pair());
        screen.confirm = None;
        screen.busy = Some(Busy::Pairing);
        assert!(!screen.can_pair());
    }

    #[test]
    fn pair_acknowledgement_is_not_proof_of_registration() {
        assert!(matches!(
            response(200, br#"{"ok":true,"action":"pair"}"#),
            Ok(Start::Searching)
        ));
        let mut screen = searching();
        screen.check_pair(1000, Ok(json!({"running":true})));
        screen.check_pair(
            2000,
            Ok(json!({"bd_remote":{"addr":"00:00:00:00:00:00","pairing":true}})),
        );
        assert_eq!(screen.busy, Some(Busy::Pairing));
        assert!(screen.notice.is_none());
        screen.check_pair(
            3000,
            Ok(json!({"bd_remote":{"addr":"01:23:45:67:89:AB","connected":false}})),
        );
        assert!(screen.notice.is_some());
        assert!(screen.busy.is_none());
        assert!(screen.remotes.ps3.is_some());
        assert!(!screen.can_pair());
    }

    #[test]
    fn the_pair_request_handles_admin_bluetooth_and_firmware_errors() {
        for (code, expected) in [(401, "Sign in again"), (403, "Administrator required")] {
            assert!(matches!(
                response(code, b""),
                Err(Stop { sign_in: true, title, .. }) if title == expected
            ));
        }
        for code in [404, 503] {
            assert!(matches!(response(code, b""), Ok(Start::Unavailable(_))));
        }
        assert!(response(200, br#"{"ok":false}"#).is_err());
        assert!(response(200, b"invalid").is_err());
    }

    #[test]
    fn a_stale_search_or_lost_network_cannot_lock_out_retry() {
        let mut screen = searching();
        screen.check_pair(12_000, Ok(json!({"bd_remote":{"pairing":true}})));
        assert_eq!(screen.busy, Some(Busy::Pairing));
        screen.check_pair(20_000, Ok(json!({"bd_remote":{"pairing":true}})));
        assert!(screen.problem.is_some() && screen.can_pair());
        let mut screen = searching();
        screen.check_pair(11_000, Ok(json!({"running":true})));
        assert!(screen.problem.is_some() && screen.can_pair());
        let mut screen = searching();
        screen.check_pair(1000, Err(unreachable("Offline")));
        assert_eq!(screen.busy, Some(Busy::Pairing));
        screen.check_pair(20_000, Err(unreachable("Offline")));
        assert!(screen.problem.is_some() && screen.can_pair());
    }

    #[test]
    fn expired_admin_login_stops_polling_and_leaving_ignores_late_results() {
        let mut screen = searching();
        screen.check_pair(
            1000,
            Err(stop_for(&Problem::SignInNeeded, "check registration")),
        );
        assert!(screen.busy.is_none() && !screen.can_pair());
        let mut screen = searching();
        screen.stop();
        screen.check_pair(5000, Ok(json!({"bd_remote":{"addr":"01:23:45:67:89:AB"}})));
        assert!(screen.remotes.ps3.is_none());
        assert!(screen.notice.is_none());
    }
}
