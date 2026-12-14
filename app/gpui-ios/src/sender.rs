//! Sends key presses to the Hub in order, on one thread, so a key's release never overtakes its
//! press, and reports failures back to the UI.
//!
//! While the live connection is up a key goes out on it (`send_command`, docs/API.md 10.3) without
//! waiting for an answer: no request to set up, and a swipe's keys never queue behind each
//! other's round trips. The Hub's refusals come back on it as events. While it is down, keys go
//! as requests (`POST /api/ir-send`).
//!
//! The Hub drops a second tap or press of the same command of the same device within 90 ms of the
//! first (its duplicate filter, docs/API.md 5.1), so such a repeat waits until 130 ms after it:
//! a quick double press of Home (the Apple TV's app switcher) arrives as two presses.

use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

use serde_json::json;

use crate::hub::{Hub, HubError, KeyAction};
use crate::live::Outbox;

/// How far apart two presses of the same key go out: past the Hub's 90 ms duplicate filter, with
/// room for Wi-Fi jitter, and well inside a double press (the Apple TV's app switcher).
const SAME_KEY_GAP: Duration = Duration::from_millis(130);

pub struct Send {
    pub device_id: String,
    pub command: String,
    pub action: KeyAction,
}

#[derive(Debug, Clone)]
pub struct Failed {
    pub device_id: String,
    pub command: String,
    pub action: KeyAction,
    pub error: HubError,
}

pub struct Sender {
    tx: mpsc::Sender<(usize, Send)>,
    live: Option<Outbox>,
}

/// The last tap or press sent: which key, and when.
#[derive(Default)]
struct Spacing {
    last: Option<(String, String, Instant)>,
}

impl Spacing {
    /// How long `send` must wait so the Hub does not take it for a duplicate.
    fn wait(&self, send: &Send, now: Instant) -> Duration {
        if !matches!(send.action, KeyAction::Tap | KeyAction::Press) {
            return Duration::ZERO;
        }
        match &self.last {
            Some((device, command, at))
                if *device == send.device_id && *command == send.command =>
            {
                SAME_KEY_GAP.saturating_sub(now.saturating_duration_since(*at))
            }
            _ => Duration::ZERO,
        }
    }

    fn sent(&mut self, send: &Send, at: Instant) {
        if matches!(send.action, KeyAction::Tap | KeyAction::Press) {
            self.last = Some((send.device_id.clone(), send.command.clone(), at));
        }
    }
}

impl Sender {
    pub fn new(hub: Hub, live: Option<Outbox>) -> (Sender, async_channel::Receiver<Failed>) {
        let (tx, rx) = mpsc::channel::<(usize, Send)>();
        let sender = Sender {
            tx,
            live: live.clone(),
        };
        let (fail_tx, fail_rx) = async_channel::unbounded();
        thread::Builder::new()
            .name("hub-keys".into())
            .spawn(move || {
                let mut spacing = Spacing::default();
                for (epoch, send) in rx {
                    let wait = spacing.wait(&send, Instant::now());
                    if !wait.is_zero() {
                        thread::sleep(wait);
                    }
                    if fail_tx.is_closed() || hub.rejected() {
                        return;
                    }
                    if live.as_ref().is_some_and(|l| l.epoch() != epoch) {
                        continue;
                    }
                    spacing.sent(&send, Instant::now());
                    if let Some(outbox) = &live
                        && epoch % 2 == 1
                    {
                        send_live(outbox, epoch, &send);
                        continue;
                    }
                    if let Err(error) = hub.send(&send.device_id, &send.command, send.action) {
                        // A failed hold is followed by a release anyway; one report is enough.
                        if send.action == KeyAction::Hold && error != HubError::Unauthorized {
                            continue;
                        }
                        let failed = Failed {
                            device_id: send.device_id,
                            command: send.command,
                            action: send.action,
                            error,
                        };
                        if fail_tx.send_blocking(failed).is_err() {
                            return;
                        }
                    }
                }
            })
            .expect("thread");
        (sender, fail_rx)
    }

    pub fn send(&self, device_id: &str, command: &str, action: KeyAction) {
        let epoch = self.live.as_ref().map_or(0, Outbox::epoch);
        let _ = self.tx.send((
            epoch,
            Send {
                device_id: device_id.to_string(),
                command: command.to_string(),
                action,
            },
        ));
    }
}

/// Never fall back to HTTP for a key from an earlier socket.
fn send_live(live: &Outbox, epoch: usize, send: &Send) {
    let mut msg = json!({
        "action": "send_command",
        "deviceId": send.device_id,
        "command": send.command,
        "live": true,
    });
    if let Some(a) = send.action.name() {
        msg["cmdAction"] = json!(a);
    }
    let _ = live.send_at(epoch, msg);
}

#[cfg(test)]
mod tests {
    use super::*;

    fn key(command: &str, action: KeyAction) -> Send {
        Send {
            device_id: "3".into(),
            command: command.into(),
            action,
        }
    }

    #[test]
    fn a_double_press_is_spaced() {
        let t0 = Instant::now();
        let mut s = Spacing::default();
        let home = key("Home", KeyAction::Tap);
        assert_eq!(s.wait(&home, t0), Duration::ZERO);
        s.sent(&home, t0);
        // The second Home 40 ms later waits until 130 ms after the first...
        assert_eq!(
            s.wait(&home, t0 + Duration::from_millis(40)),
            Duration::from_millis(90)
        );
        // ...another key, a release or a hold does not.
        let t = t0 + Duration::from_millis(40);
        assert_eq!(s.wait(&key("Select", KeyAction::Tap), t), Duration::ZERO);
        assert_eq!(s.wait(&key("Home", KeyAction::Release), t), Duration::ZERO);
        assert_eq!(s.wait(&key("Home", KeyAction::Hold), t), Duration::ZERO);
        // Nor does one long after.
        assert_eq!(
            s.wait(&home, t0 + Duration::from_millis(150)),
            Duration::ZERO
        );
    }
}
