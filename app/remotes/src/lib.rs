//! The remotes screen of the Harmony-NG apps: the setup app on a computer and the phone app use
//! this crate, so both show the same remotes, drawn the same way, light the same keys and say the
//! same things. The spec is `docs/REMOTES_SCREEN.md` of the harmony-ng-apps repository.
//!
//! - [`Remotes`]: the remotes a Hub knows, from `GET /api/rf/status` and `GET /api/bt-status` or
//!   the WebSocket's `snapshot`, `rf_status` and `bt_status` events.
//! - [`parse_event`]: one WebSocket frame (`ws://<hub>:8089/ws`); [`Remotes::who_pressed`] says
//!   which remote a `button` event came from.
//! - [`Lights`]: which keys are lit and which remotes glow, by the clock the app passes in.
//! - [`design`]: each remote's drawing (body, screen, keys) in its own units, the same in every
//!   app. [`api`]: unpair and the PS3 remote's pairing. [`text`]: every sentence on the screen.
//!
//! Addresses (MACs, RF addresses) are kept for the requests but never shown.

use serde_json::Value;

pub mod api;
pub mod design;
pub mod input;
pub mod playback;
pub mod radio;
pub mod text;

pub use design::{Family, Model};

/// How the Hub reaches a remote.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    /// One of the RF radio's six slots (Harmony remotes).
    Rf { slot: u8 },
    /// The Bluetooth LE remote the Hub is pinned to (a Google TV style remote).
    Bluetooth,
    /// The PlayStation 3 Blu-ray remote (Bluetooth classic).
    Ps3,
}

/// What a remote reports of its battery.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Battery {
    pub percent: u8,
    pub charging: bool,
}

/// An RF slot can be paired long before a touchscreen reports any Harmony-NG software.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TouchscreenFirmware {
    Unconfirmed,
    NeedsUsbUpdate,
    /// The Hub's remote software needs the Linux 6.18 system and this remote still runs its
    /// original kernel: Setup moves it over USB (`needs_kernel6`), then RF updates work.
    NeedsKernel6,
    Reported,
}

impl TouchscreenFirmware {
    fn from_slot(model: Model, slot: &Value) -> Option<Self> {
        // A Juniper handset can be known before its skin identifies the exact product.
        let screen = match model {
            Model::Unknown => match slot.get("equad_id").and_then(Value::as_u64) {
                Some(id) => id == 0x4021,
                None => slot.get("has_screen").and_then(Value::as_bool) == Some(true),
            },
            _ => matches!(model.family(), Family::Ultimate | Family::Elite),
        };
        if !screen {
            return None;
        }
        if slot.get("needs_kernel6").and_then(Value::as_bool) == Some(true) {
            return Some(Self::NeedsKernel6);
        }
        if slot.get("needs_usb").and_then(Value::as_bool) == Some(true) {
            return Some(Self::NeedsUsbUpdate);
        }
        // The Hub reports three numeric fields. Neither in_sync nor an OTA offer
        // is evidence that a remote has actually reported its software.
        let version = slot
            .get("sw_version")
            .and_then(Value::as_str)
            .unwrap_or_default();
        let mut fields = version.trim().trim_start_matches('v').split('.');
        let reported = (0..3).all(|_| fields.next().is_some_and(|s| s.parse::<u32>().is_ok()))
            && fields.next().is_none();
        Some(if reported {
            Self::Reported
        } else {
            Self::Unconfirmed
        })
    }
}

/// A remote the Hub knows.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Remote {
    /// Stable across restarts: the RF remote's `remote_id`, or `bluetooth` / `ps3`.
    pub id: String,
    pub kind: Kind,
    /// The product, as the Hub tells it.
    pub model: Model,
    /// Absent for screenless or unidentified remotes without a touchscreen indication.
    pub touchscreen: Option<TouchscreenFirmware>,
    /// Its drawing. An unknown slot can be shown as a keyboard for this view.
    pub family: Family,
    /// The model's name ("Harmony Companion"), for people.
    pub name: String,
    pub battery: Option<Battery>,
    /// Linked now (Bluetooth), or heard from in the last minute (RF).
    pub connected: bool,
}

impl Remote {
    /// Use a manually selected keyboard drawing without changing the Hub's model or ID.
    pub fn display_model(&self) -> Model {
        if self.model == Model::Unknown && self.family == Family::SmartKeyboard {
            Model::SmartKeyboard
        } else {
            self.model
        }
    }
}

/// The remotes a Hub knows, kept current from its status objects.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Remotes {
    pub rf: Vec<Remote>,
    pub bluetooth: Option<Remote>,
    pub ps3: Option<Remote>,
    /// `hub_rf` runs (the RF radio answers).
    pub rf_running: bool,
    /// The Hub reports a PS3 remote, paired or being paired. A Hub that has neither leaves the
    /// object out, so `false` does not mean that it cannot pair one.
    pub ps3_supported: bool,
    /// The Hub is looking for a PS3 remote to pair.
    pub ps3_pairing: bool,
}

/// An RF remote heard from within this many seconds counts as connected.
const RF_RECENT_S: u64 = 60;

/// An address the Hub reports for a remote it has: not empty, not all zero.
fn real_address(v: Option<&Value>) -> bool {
    v.and_then(Value::as_str)
        .is_some_and(|a| !a.is_empty() && a.chars().any(|c| c.is_ascii_hexdigit() && c != '0'))
}

// Older Hubs may have a product name but no model id. Never infer a keyboard
// from a HID event (Companions send those too), a generic "Smart" or a skin.
fn rf_model(slot: &Value, number: u8) -> Model {
    let id = slot
        .get("model")
        .and_then(Value::as_str)
        .unwrap_or("unknown");
    if id == "unknown" {
        // An identified touchscreen, Sprite or receiver takes precedence over a label.
        if matches!(
            slot.get("equad_id").and_then(Value::as_u64),
            Some(0x4021 | 0x401e | 0x4026 | 0x4027 | 0x880e)
        ) {
            return Model::Unknown;
        }
        let label = slot.get("name").and_then(Value::as_str).unwrap_or_default();
        let product = slot.get("model_name").and_then(Value::as_str);
        if matches!(
            product,
            Some("Harmony Smart Keyboard" | "Harmony Smart Keyboard Remote")
        ) || label == "Smart Keyboard"
            || label == format!("Smart Keyboard (Slot {number})")
        {
            return Model::SmartKeyboard;
        }
    }
    Model::from_rf_id(id)
}

impl Remotes {
    /// Every remote, RF slots first, in the order the Hub numbers them.
    pub fn list(&self) -> Vec<&Remote> {
        self.rf
            .iter()
            .chain(self.bluetooth.as_ref())
            .chain(self.ps3.as_ref())
            .collect()
    }

    pub fn get(&self, id: &str) -> Option<&Remote> {
        self.list().into_iter().find(|r| r.id == id)
    }

    /// Local drawing choice only. A later identification by the Hub wins.
    pub fn toggle_keyboard(&mut self, id: &str) {
        if let Some(remote) = self
            .rf
            .iter_mut()
            .find(|r| r.id == id && r.model == Model::Unknown)
        {
            remote.family = match remote.family {
                Family::SmartKeyboard => Family::Generic,
                _ => Family::SmartKeyboard,
            };
        }
    }

    /// From the `GET /api/rf/status` object (or the `rf_status` event, which is the same).
    pub fn apply_rf_status(&mut self, status: &Value) {
        self.rf_running = status.get("running").and_then(Value::as_bool) != Some(false);
        let slots = status.get("slots").and_then(Value::as_array);
        self.rf = slots
            .into_iter()
            .flatten()
            .filter(|s| s.get("active").and_then(Value::as_bool) == Some(true))
            .filter_map(|s| {
                let slot = u8::try_from(s.get("slot")?.as_u64()?).ok()?;
                let model = rf_model(s, slot);
                let name = s
                    .get("model_name")
                    .and_then(Value::as_str)
                    .map(str::to_owned)
                    .unwrap_or_else(|| model.name().to_owned());
                let id = s
                    .get("remote_id")
                    .and_then(Value::as_str)
                    .filter(|i| !i.is_empty())
                    .map(str::to_owned)
                    .unwrap_or_else(|| format!("rf-slot-{slot}"));
                let family = if model == Model::Unknown
                    && self.rf.iter().any(|old| {
                        old.id == id
                            && old.kind == Kind::Rf { slot }
                            && old.model == Model::Unknown
                            && old.family == Family::SmartKeyboard
                    }) {
                    Family::SmartKeyboard
                } else {
                    model.family()
                };
                let battery = s.get("battery").and_then(|b| {
                    Some(Battery {
                        percent: u8::try_from(b.get("percent")?.as_u64()?.min(100)).ok()?,
                        charging: b.get("charging").and_then(Value::as_bool).unwrap_or(false),
                    })
                });
                let connected = s
                    .pointer("/link/last_seen_s")
                    .and_then(Value::as_u64)
                    .is_some_and(|age| age <= RF_RECENT_S);
                Some(Remote {
                    id,
                    kind: Kind::Rf { slot },
                    model,
                    touchscreen: TouchscreenFirmware::from_slot(model, s),
                    family,
                    name,
                    battery,
                    connected,
                })
            })
            .collect();
    }

    /// From the `GET /api/bt-status` object (or the `bt_status` event).
    pub fn apply_bt_status(&mut self, status: &Value) {
        let running = status.get("running").and_then(Value::as_bool) != Some(false);
        let pinned =
            real_address(status.get("target")) || real_address(status.pointer("/remote/addr"));
        self.bluetooth = (running && pinned).then(|| Remote {
            id: "bluetooth".to_owned(),
            kind: Kind::Bluetooth,
            model: Model::Bluetooth,
            touchscreen: None,
            family: Family::Bluetooth,
            name: Family::Bluetooth.name().to_owned(),
            battery: None,
            connected: status.pointer("/remote/connected").and_then(Value::as_bool) == Some(true),
        });
        // `bd_remote` is the name in the firmware of avias8's fork before 4.2
        let bd = ["classic_input", "bd_remote"]
            .iter()
            .find_map(|key| status.get(key).filter(|v| v.is_object()));
        self.ps3_supported = bd.is_some();
        self.ps3_pairing = bd
            .and_then(|b| b.get("pairing")?.as_bool())
            .unwrap_or(false);
        self.ps3 = bd.filter(|b| real_address(b.get("addr"))).map(|b| Remote {
            id: "ps3".to_owned(),
            kind: Kind::Ps3,
            model: Model::Ps3,
            touchscreen: None,
            family: Family::Ps3,
            name: Family::Ps3.name().to_owned(),
            battery: None,
            connected: b.get("connected").and_then(Value::as_bool) == Some(true),
        });
    }

    /// Takes in one WebSocket event; `true` when the list may have changed.
    pub fn apply(&mut self, event: &Event) -> bool {
        match event {
            Event::Snapshot {
                rf_status,
                bt_status,
            } => {
                if let Some(rf) = rf_status {
                    self.apply_rf_status(rf);
                }
                if let Some(bt) = bt_status {
                    self.apply_bt_status(bt);
                }
                true
            }
            Event::RfStatus(v) => {
                self.apply_rf_status(v);
                true
            }
            Event::BtStatus(v) => {
                self.apply_bt_status(v);
                true
            }
            Event::Key(_) | Event::Other => false,
        }
    }

    /// The remote a key came from. RF keys carry their slot. The Bluetooth LE remote and the PS3
    /// remote both report as `bt_remote` with no address. It was the PS3 remote when its link is up
    /// (it connects for its key presses), or when the name is one of its keys and not one the
    /// Bluetooth LE remote sends. Any other name is the Bluetooth LE remote's, which also sends
    /// generic ones (`consumer_0x00ab`).
    pub fn who_pressed(&self, key: &KeyPress) -> Option<&Remote> {
        match key.source {
            KeySource::Rf => {
                let slot = key.slot?;
                self.rf.iter().find(|r| r.kind == Kind::Rf { slot })
            }
            KeySource::Bluetooth => {
                let name = key.button.as_str();
                let ps3_only = design::ps3().key_for(name).is_some()
                    && !design::BLUETOOTH_NAMES.contains(&name);
                match (&self.bluetooth, &self.ps3) {
                    (_, Some(ps3)) if ps3_only || ps3.connected => Some(ps3),
                    (Some(bt), _) => Some(bt),
                    (None, ps3) => ps3.as_ref(),
                }
            }
            KeySource::Other => None,
        }
    }
}

/// Where a key event came from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeySource {
    /// An RF remote (`remote_rf`).
    Rf,
    /// The Bluetooth LE or PS3 remote (`bt_remote`).
    Bluetooth,
    /// Not a physical remote: the API, MQTT.
    Other,
}

/// A key pressed or let go on a physical remote (the `button` event).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct KeyPress {
    pub slot: Option<u8>,
    /// The key's name as that remote's keymap knows it (`VolumeUp`, `vol_up`, `triangle`).
    pub button: String,
    pub press: bool,
    pub source: KeySource,
}

/// One WebSocket frame, as far as the remotes screen cares.
#[derive(Debug, Clone, PartialEq)]
pub enum Event {
    Snapshot {
        rf_status: Option<Value>,
        bt_status: Option<Value>,
    },
    RfStatus(Value),
    BtStatus(Value),
    Key(KeyPress),
    Other,
}

/// Reads one text frame of the Hub's WebSocket.
pub fn parse_event(text: &str) -> Event {
    let Ok(v) = serde_json::from_str::<Value>(text) else {
        return Event::Other;
    };
    let not_null = |key: &str| v.get(key).filter(|x| x.is_object()).cloned();
    match v.get("type").and_then(Value::as_str) {
        Some("snapshot") => Event::Snapshot {
            rf_status: not_null("rf_status"),
            bt_status: not_null("bt_status"),
        },
        Some("rf_status") => Event::RfStatus(v),
        Some("bt_status") => Event::BtStatus(v),
        Some("button") => {
            let source = match v.get("source").and_then(Value::as_str) {
                Some("remote_rf") => KeySource::Rf,
                Some("bt_remote") => KeySource::Bluetooth,
                _ => KeySource::Other,
            };
            let (Some(button), Some(action)) = (
                v.get("button").and_then(Value::as_str),
                v.get("action").and_then(Value::as_str),
            ) else {
                return Event::Other;
            };
            Event::Key(KeyPress {
                slot: v
                    .get("slot")
                    .and_then(Value::as_u64)
                    .and_then(|s| u8::try_from(s).ok()),
                button: button.to_owned(),
                press: action == "press",
                source,
            })
        }
        _ => Event::Other,
    }
}

/// How long a key stays lit after its press when no release comes (an RF release can be lost,
/// and a held key sends nothing more).
pub const LIT_MAX_MS: u64 = 1500;
/// The shortest a key is lit, so a quick tap is seen.
pub const LIT_MIN_MS: u64 = 180;
/// How long a remote glows after a key of it.
pub const GLOW_MS: u64 = 1600;

/// Lit keys and glowing remotes. Times are the app's clock in milliseconds.
#[derive(Debug, Clone, Default)]
pub struct Lights {
    keys: Vec<LitKey>,
    glows: Vec<(String, u64)>,
    /// The last key of each remote that its drawing has no place for, to name it in words.
    pub unplaced: Vec<(String, String, u64)>,
}

#[derive(Debug, Clone)]
struct LitKey {
    remote: String,
    key: String,
    pressed: u64,
    until: u64,
}

impl Lights {
    /// A key event of `remote` at `now`.
    pub fn key(&mut self, remote: &Remote, key: &KeyPress, now: u64) {
        self.expire(now);
        let placed = remote.family.design().key_for(&key.button).is_some();
        // The fallback caption and key history must never contain arbitrary
        // keyboard input. Only known remote controls have lighting state.
        if remote.family == Family::SmartKeyboard && !placed {
            return;
        }
        if key.press {
            self.glows.retain(|(id, _)| id != &remote.id);
            self.glows.push((remote.id.clone(), now + GLOW_MS));
            if !placed {
                self.unplaced.retain(|(id, _, _)| id != &remote.id);
                self.unplaced
                    .push((remote.id.clone(), key.button.clone(), now + GLOW_MS));
            }
            // RF keyboard dispatch has one active control. Do not accumulate
            // a sequence of recent digits when the user moves to another key.
            self.keys.retain(|k| {
                k.remote != remote.id
                    || (remote.family != Family::SmartKeyboard && k.key != key.button)
            });
            self.keys.push(LitKey {
                remote: remote.id.clone(),
                key: key.button.clone(),
                pressed: now,
                until: now + LIT_MAX_MS,
            });
        } else if let Some(k) = self
            .keys
            .iter_mut()
            .find(|k| k.remote == remote.id && k.key == key.button)
        {
            k.until = now.max(k.pressed + LIT_MIN_MS);
        }
    }

    /// Whether `key` of `remote` is lit.
    pub fn lit(&self, remote: &str, key: &str, now: u64) -> bool {
        self.keys
            .iter()
            .any(|k| k.remote == remote && k.key == key && now < k.until)
    }

    /// How strongly `remote` glows, 1 just after a key of it, fading to 0.
    pub fn glow(&self, remote: &str, now: u64) -> f32 {
        self.glows
            .iter()
            .find(|(id, _)| id == remote)
            .map(|(_, until)| {
                let left = until.saturating_sub(now) as f32;
                (left / GLOW_MS as f32).clamp(0.0, 1.0)
            })
            .unwrap_or(0.0)
    }

    /// The key of `remote` pressed last that its drawing does not show, while it is recent.
    pub fn unplaced(&self, remote: &str, now: u64) -> Option<&str> {
        self.unplaced
            .iter()
            .find(|(id, _, until)| id == remote && now < *until)
            .map(|(_, key, _)| key.as_str())
    }

    /// Something is lit or glowing: the app keeps redrawing until it is not.
    pub fn active(&self, now: u64) -> bool {
        self.keys.iter().any(|k| now < k.until) || self.glows.iter().any(|(_, u)| now < *u)
    }

    /// Drop stale controls even if no further event arrives. Call on animation ticks.
    pub fn expire(&mut self, now: u64) {
        self.keys.retain(|k| now < k.until);
        self.glows.retain(|(_, u)| now < *u);
        self.unplaced.retain(|(_, _, u)| now < *u);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn touchscreen_firmware_follows_active_slots_and_live_version_reports() {
        use TouchscreenFirmware::*;
        let mut list = Remotes::default();
        for id in [
            "ultimate",
            "ultimate_one",
            "ultimate_home",
            "touch",
            "elite",
            "950",
            "pro_2400",
        ] {
            let mut status = json!({"slots":[{"active":true,"slot":1,"model":id,
                "sw_version":"unknown","in_sync":true,"ota_sent":"4.0.2"}]});
            list.apply_rf_status(&status);
            assert_eq!(list.rf[0].touchscreen, Some(Unconfirmed), "{id}");
            status["slots"][0]["sw_version"] = json!("4.0.2");
            list.apply(&Event::Snapshot {
                rf_status: Some(status.clone()),
                bt_status: None,
            });
            assert_eq!(list.rf[0].touchscreen, Some(Reported));
            status["slots"][0]["needs_usb"] = json!(true);
            list.apply_rf_status(&status);
            assert_eq!(list.rf[0].touchscreen, Some(NeedsUsbUpdate));
            // the move to 6.18 comes before any USB or RF update
            status["slots"][0]["needs_kernel6"] = json!(true);
            list.apply_rf_status(&status);
            assert_eq!(list.rf[0].touchscreen, Some(NeedsKernel6));
            status["slots"][0]["needs_kernel6"] = json!(false);
            status["slots"][0]["active"] = json!(false);
            list.apply_rf_status(&status);
            assert!(list.rf.is_empty());
        }
    }

    #[test]
    fn touchscreen_detection_respects_model_and_hardware_evidence() {
        use TouchscreenFirmware::*;
        let mut list = Remotes::default();
        list.apply_rf_status(&json!({"slots":[
            {"active":true,"slot":1,"model":"companion","has_screen":true},
            {"active":true,"slot":2,"model":"smart_control"},
            {"active":true,"slot":3,"model":"unknown"},
            {"active":true,"slot":4,"model":"unknown","equad_id":0x4021},
            {"active":true,"slot":5,"model":"unknown","has_screen":true,"sw_version":"N/A"},
            {"active":true,"slot":6,"model":"unknown","equad_id":1,"has_screen":true}
        ]}));
        assert_eq!(
            list.rf.iter().map(|r| r.touchscreen).collect::<Vec<_>>(),
            [None, None, None, Some(Unconfirmed), Some(Unconfirmed), None]
        );
    }

    fn rf_status() -> Value {
        json!({"running": true, "ok": true, "slots": [
            {"slot": 1, "model": "ultimate", "model_name": "Harmony Ultimate", "active": true,
             "remote_id": "20140101120000-000002", "address": "12345678",
             "battery": {"percent": 87, "charging": false}, "link": {"last_seen_s": 2}},
            {"slot": 2, "model": "companion", "model_name": null, "active": true,
             "remote_id": "", "link": {"last_seen_s": 4000}},
            {"slot": 3, "active": false}
        ]})
    }

    fn bt_status(bd: Value) -> Value {
        json!({"running": true, "target": "11:22:33:44:55:66",
               "remote": {"connected": true, "addr": "11:22:33:44:55:66"}, "classic_input": bd})
    }

    #[test]
    fn the_rf_slots_become_remotes() {
        let mut r = Remotes::default();
        r.apply_rf_status(&rf_status());
        assert!(r.rf_running);
        assert_eq!(r.rf.len(), 2, "an inactive slot is no remote");
        assert_eq!(r.rf[0].id, "20140101120000-000002");
        assert_eq!(r.rf[0].family, Family::Ultimate);
        assert_eq!(r.rf[0].model, Model::Ultimate);
        assert_eq!(
            r.rf[0].battery,
            Some(Battery {
                percent: 87,
                charging: false
            })
        );
        assert!(r.rf[0].connected);
        assert_eq!(r.rf[1].id, "rf-slot-2", "no remote_id: the slot");
        assert_eq!(
            r.rf[1].name, "Harmony Companion",
            "no model_name: the model's"
        );
        assert!(!r.rf[1].connected, "not heard from in an hour");
    }

    #[test]
    fn each_model_is_drawn_as_its_body() {
        let mut r = Remotes::default();
        r.apply_rf_status(&json!({"running": true, "slots": [
            {"slot": 1, "model": "950", "model_name": null, "active": true},
            {"slot": 2, "model": "pro_2400", "model_name": "Harmony Pro 2400 Remote", "active": true},
            {"slot": 3, "model": "smart_control", "model_name": null, "active": true},
            {"slot": 4, "model": "unknown", "model_name": null, "active": true}
        ]}));
        let got: Vec<_> =
            r.rf.iter()
                .map(|x| (x.model, x.family, x.name.as_str()))
                .collect();
        assert_eq!(
            got,
            [
                (Model::Harmony950, Family::Elite, "Harmony 950"),
                (Model::Pro2400, Family::Elite, "Harmony Pro 2400 Remote"),
                (
                    Model::SmartControl,
                    Family::SmartControl,
                    "Harmony Smart Control"
                ),
                (Model::Unknown, Family::Generic, "Harmony remote"),
            ]
        );
    }

    #[test]
    fn keyboard_needs_positive_identification() {
        let mut r = Remotes::default();
        r.apply_rf_status(&json!({"slots": [
            {"slot":1,"active":true,"model":"smart_keyboard"},
            {"slot":2,"active":true,"model":"unknown","model_name":"Harmony Smart Keyboard"},
            {"slot":3,"active":true,"name":"Smart Keyboard (Slot 3)"},
            {"slot":4,"active":true,"model":"unknown","equad_id":16417,"skin":108,"name":"Smart Keyboard"},
            {"slot":5,"active":true,"model":"companion","name":"Smart Keyboard"},
            {"slot":6,"active":true,"model":"unknown","name":"Smart"}
        ]}));
        for remote in &r.rf[..3] {
            assert_eq!(remote.model, Model::SmartKeyboard);
            assert_eq!(remote.family, Family::SmartKeyboard);
            assert_eq!(remote.name, "Harmony Smart Keyboard");
        }
        assert_eq!(r.rf[3].model, Model::Unknown);
        assert_eq!(r.rf[4].model, Model::Companion);
        assert_eq!(r.rf[5].model, Model::Unknown);
    }

    #[test]
    fn manual_keyboard_view_is_local_and_only_for_unknown_slots() {
        let mut r = Remotes::default();
        let mut status = json!({"slots":[{"slot":3,"active":true,"model":"unknown"}]});
        r.apply_rf_status(&status);
        let id = "rf-slot-3";
        r.toggle_keyboard(id);
        r.apply_rf_status(&status);
        assert_eq!(r.rf[0].family, Family::SmartKeyboard);
        assert_eq!(r.rf[0].model, Model::Unknown);
        assert_eq!(r.rf[0].display_model(), Model::SmartKeyboard);
        r.toggle_keyboard(id);
        assert_eq!(r.rf[0].display_model(), Model::Unknown);
        assert_eq!(r.rf[0].family, Family::Generic);
        r.toggle_keyboard(id);
        status["slots"][0]["model"] = json!("ultimate_home");
        r.apply_rf_status(&status);
        r.toggle_keyboard(id);
        assert_eq!(r.rf[0].family, Family::Ultimate);
        assert!(text::layout_switch(&r.rf[0]).is_none());
    }

    #[test]
    fn keyboard_feedback_only_lights_named_controls_in_its_slot() {
        let mut r = Remotes::default();
        r.apply(&parse_event(
            r#"{"type":"snapshot","rf_status":{"slots":[
            {"slot":1,"model":"companion","active":true},
            {"slot":2,"model":"smart_keyboard","active":true}]}}"#,
        ));
        let mut lights = Lights::default();
        let keyboard = &r.rf[1];
        let event = |name: &str, action: &str, t, lights: &mut Lights| {
            let Event::Key(k) = parse_event(
                &json!({
                    "type":"button", "slot":2, "source":"remote_rf", "button":name,
                    "action":action
                })
                .to_string(),
            ) else {
                panic!()
            };
            lights.key(r.who_pressed(&k).unwrap(), &k, t);
        };
        for name in ["Unknown", "A", "KeyA", "V", "Text"] {
            event(name, "press", 0, &mut lights);
        }
        assert!(lights.keys.is_empty() && lights.unplaced.is_empty() && !lights.active(0));
        for (name, label) in [
            ("Escape", "Esc"),
            ("Tab", "Tab"),
            ("Insert", "Ins"),
            ("Delete", "Del"),
            ("Backspace", "⌫"),
            ("Home", "◀"),
            ("End", "▶"),
            ("Number0", "0"),
            ("Number7", "7"),
            ("NumberEnter", "Enter"),
            ("DirectionUp", "▲"),
            ("DirectionDown", "▼"),
            ("DirectionLeft", "◀"),
            ("DirectionRight", "▶"),
            ("VolumeUp", "V+"),
            ("Play", "▶"),
            ("Red", "B"),
            ("Green", "V"),
            ("Yellow", "N"),
            ("Blue", "M"),
        ] {
            assert_eq!(keyboard.family.design().key_for(name).unwrap().label, label);
            event(name, "press", 100, &mut lights);
            event(name, "release", 110, &mut lights);
            assert!(lights.lit(&keyboard.id, name, 120));
            assert!(!lights.lit(&r.rf[0].id, name, 120));
            assert!(!lights.lit(&keyboard.id, name, 100 + LIT_MIN_MS));
            assert_eq!(lights.keys.len(), 1);
        }
        lights.expire(100 + LIT_MIN_MS);
        assert!(lights.keys.is_empty());
    }

    #[test]
    fn the_bluetooth_remotes_come_from_bt_status() {
        let mut r = Remotes::default();
        r.apply_bt_status(
            &json!({"running": true, "target": "", "remote": {"connected": false, "addr": ""}}),
        );
        assert_eq!(r.bluetooth, None, "no pinned remote");
        assert!(!r.ps3_supported, "no PS3 remote paired or being paired");
        r.apply_bt_status(&bt_status(
            json!({"addr": "00:00:00:00:00:00", "connected": false, "pairing": true}),
        ));
        assert!(r.bluetooth.as_ref().unwrap().connected);
        assert!(r.ps3_supported && r.ps3_pairing);
        assert_eq!(r.ps3, None, "an all-zero address is no remote");
        r.apply_bt_status(&bt_status(
            json!({"addr": "00:11:22:33:44:55", "connected": false, "pairing": false}),
        ));
        assert_eq!(r.ps3.as_ref().unwrap().family, Family::Ps3);
        let ids: Vec<&str> = r.list().iter().map(|x| x.id.as_str()).collect();
        assert_eq!(ids, ["bluetooth", "ps3"]);
        r.apply_bt_status(&json!({"bd_remote": {"addr": "00:11:22:33:44:55"}}));
        assert!(r.ps3.is_some(), "the fork's older name");
    }

    #[test]
    fn events_parse() {
        let snap = parse_event(
            &json!({"type": "snapshot", "rf_status": rf_status(), "bt_status": null}).to_string(),
        );
        let mut r = Remotes::default();
        assert!(r.apply(&snap));
        assert_eq!(r.rf.len(), 2);
        assert_eq!(
            parse_event(
                r#"{"type":"button","seq":22,"slot":1,"button":"VolumeUp","action":"press","source":"remote_rf"}"#
            ),
            Event::Key(KeyPress {
                slot: Some(1),
                button: "VolumeUp".into(),
                press: true,
                source: KeySource::Rf
            })
        );
        assert_eq!(parse_event("not json"), Event::Other);
        assert_eq!(parse_event(r#"{"type":"activity_state"}"#), Event::Other);
    }

    #[test]
    fn a_key_is_traced_to_its_remote() {
        let mut r = Remotes::default();
        r.apply_rf_status(&rf_status());
        r.apply_bt_status(&bt_status(
            json!({"addr": "00:11:22:33:44:55", "connected": false}),
        ));
        let key = |source, slot, button: &str| KeyPress {
            slot,
            button: button.into(),
            press: true,
            source,
        };
        assert_eq!(
            r.who_pressed(&key(KeySource::Rf, Some(2), "Select"))
                .unwrap()
                .id,
            "rf-slot-2"
        );
        assert_eq!(r.who_pressed(&key(KeySource::Rf, Some(5), "Select")), None);
        // `stop` and `rewind` are sent by both remotes, `consumer_0x00ab` is a key with no name
        for (button, id) in [
            ("up", "bluetooth"),
            ("tv", "bluetooth"),
            ("play_pause", "bluetooth"),
            ("page_up", "bluetooth"),
            ("stop", "bluetooth"),
            ("rewind", "bluetooth"),
            ("consumer_0x00ab", "bluetooth"),
            ("triangle", "ps3"),
            ("play", "ps3"),
            ("fastforward", "ps3"),
        ] {
            let from = r.who_pressed(&key(KeySource::Bluetooth, None, button));
            assert_eq!(from.unwrap().id, id, "{button}");
        }
        r.apply_bt_status(&bt_status(
            json!({"addr": "00:11:22:33:44:55", "connected": true}),
        ));
        assert_eq!(
            r.who_pressed(&key(KeySource::Bluetooth, None, "up"))
                .unwrap()
                .id,
            "ps3",
            "its link is up for its keys"
        );
        assert_eq!(
            r.who_pressed(&key(KeySource::Other, None, "up")),
            None,
            "the API is no remote"
        );
    }

    #[test]
    fn keys_light_and_fade() {
        let mut r = Remotes::default();
        r.apply_rf_status(&rf_status());
        let remote = r.rf[0].clone();
        let mut lights = Lights::default();
        let press = |button: &str, press| KeyPress {
            slot: Some(1),
            button: button.into(),
            press,
            source: KeySource::Rf,
        };
        lights.key(&remote, &press("VolumeUp", true), 1000);
        assert!(lights.lit(&remote.id, "VolumeUp", 1050));
        assert!((lights.glow(&remote.id, 1000) - 1.0).abs() < 1e-6);
        lights.key(&remote, &press("VolumeUp", false), 1050);
        assert!(
            lights.lit(&remote.id, "VolumeUp", 1100),
            "a tap stays lit a moment"
        );
        assert!(!lights.lit(&remote.id, "VolumeUp", 1000 + LIT_MIN_MS));
        lights.key(&remote, &press("Select", true), 2000);
        assert!(
            !lights.lit(&remote.id, "Select", 2000 + LIT_MAX_MS),
            "a lost release ends"
        );
        assert!(lights.active(2000 + LIT_MAX_MS));
        assert!(!lights.active(2000 + GLOW_MS));
        lights.key(&remote, &press("NoSuchKey", true), 5000);
        assert_eq!(lights.unplaced(&remote.id, 5100), Some("NoSuchKey"));
    }
}
