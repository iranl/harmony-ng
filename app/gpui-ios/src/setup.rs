//! The key setup the Hub keeps for its touchscreen remote (`GET /api/rf-mapping`, docs/API.md
//! 7.6): which device and command each key sends in each activity, the activity's on-screen
//! buttons and favourites, and the number pad's device. The phone uses the same setup as the
//! Harmony Ultimate it replaces, so a key does the same on both; a key the setup leaves out falls
//! back to the guess of `keypad.rs`.

use serde_json::{Map, Value, json};

/// What the setup says a key does.
#[derive(Clone, Debug, PartialEq)]
pub enum Bound {
    /// Sends this device's command.
    Send { device_id: String, command: String },
    /// Bound to nothing on purpose (`{}`, or not an object): the key sends nothing.
    Nothing,
    /// An action the phone does not do (layers, activity keys, the sleep timer): left to the guess.
    Other,
}

/// How wide an on-screen button is.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Width {
    Full,
    Half,
    Third,
}

/// An on-screen button or favourite.
#[derive(Clone, Debug, PartialEq)]
pub struct Button {
    pub label: String,
    pub device_id: String,
    pub command: String,
    pub icon_only: bool,
    pub confirm: bool,
    pub width: Width,
}

/// One activity's part of the setup.
#[derive(Clone, Debug, Default)]
pub struct Setup {
    /// The activity's own entry.
    own: Option<Map<String, Value>>,
    /// Then, in order: `"-1"`, `"default"`, and the map's only activity.
    fallback: Vec<Option<Map<String, Value>>>,
    pub buttons: Vec<Button>,
    pub favorites: Vec<Button>,
    pub numpad_device: Option<String>,
    pub numpad_disabled: bool,
}

impl Setup {
    /// The setup for `activity` from a whole `GET /api/rf-mapping` answer.
    pub fn for_activity(map: &Value, activity: &str) -> Setup {
        // An older map has the activities at the top level.
        let activities = match map.get("activities").and_then(Value::as_object) {
            Some(a) => a.clone(),
            None => map
                .as_object()
                .map(|m| {
                    m.iter()
                        .filter(|(k, _)| !matches!(k.as_str(), "layers" | "devices"))
                        .map(|(k, v)| (k.clone(), v.clone()))
                        .collect()
                })
                .unwrap_or_default(),
        };
        let entry = |id: &str| -> Option<Option<Map<String, Value>>> {
            activities.get(id).map(|v| v.as_object().cloned())
        };
        let own = activities.get(activity).and_then(Value::as_object).cloned();
        let mut fallback = Vec::new();
        for id in ["-1", "default"] {
            if let Some(e) = entry(id) {
                fallback.push(e);
            }
        }
        let filled: Vec<&String> = activities
            .iter()
            .filter(|(_, v)| v.as_object().is_some_and(|o| !o.is_empty()))
            .map(|(k, _)| k)
            .collect();
        if let [only] = filled.as_slice()
            && only.as_str() != activity
        {
            fallback.push(entry(only).flatten());
        }

        // The screen options are the activity's, or the fallback entry's when it has none.
        let options = own
            .clone()
            .or_else(|| fallback.iter().flatten().next().cloned())
            .unwrap_or_default();
        let list = |name: &str, third: bool| -> Vec<Button> {
            options
                .get(name)
                .and_then(Value::as_array)
                .map(|a| a.iter().filter_map(|b| button(b, third)).collect())
                .unwrap_or_default()
        };
        let favorites = if options.get("favoritesEnabled").and_then(Value::as_bool) == Some(false) {
            Vec::new()
        } else {
            let icon_only = options.get("favoritesIconOnly").and_then(Value::as_bool) == Some(true);
            list("favorites", true)
                .into_iter()
                .map(|b| Button {
                    icon_only: b.icon_only || icon_only,
                    ..b
                })
                .collect()
        };
        Setup {
            buttons: list("screen_buttons", false),
            favorites,
            numpad_device: options
                .get("numpadDevice")
                .and_then(id_string)
                .filter(|s| !s.is_empty()),
            numpad_disabled: options.get("numpadDisabled").and_then(Value::as_bool) == Some(true),
            own,
            fallback,
        }
    }

    /// The setup of a device's own page (`devices.<id>` of the map, docs/API.md 7.6): its key
    /// bindings and its screen buttons, a button without a `deviceId` going to the device. No
    /// fallback: a key the page leaves out is matched against the device's own commands, as the
    /// Hub does for the remote's Device Browser.
    ///
    /// A chosen device takes every key: a binding or button of the page that sends to another
    /// device is left out, so its key falls to this device's own command (or does nothing).
    pub fn for_device(map: &Value, device_id: &str) -> Setup {
        let elsewhere = |v: &Value| {
            v.get("deviceId")
                .and_then(id_string)
                .is_some_and(|id| id != device_id)
        };
        let own = map
            .get("devices")
            .and_then(|d| d.get(device_id))
            .and_then(Value::as_object)
            .map(|o| {
                o.iter()
                    .filter(|(k, v)| k.as_str() == "screen_buttons" || !elsewhere(v))
                    .map(|(k, v)| (k.clone(), v.clone()))
                    .collect::<Map<String, Value>>()
            });
        let buttons = own
            .as_ref()
            .and_then(|o| o.get("screen_buttons"))
            .and_then(Value::as_array)
            .map(|a| {
                a.iter()
                    .filter(|b| !elsewhere(b))
                    .filter_map(|b| {
                        let mut b = b.clone();
                        if let Some(o) = b.as_object_mut() {
                            o.entry("deviceId").or_insert_with(|| json!(device_id));
                        }
                        button(&b, false)
                    })
                    .collect()
            })
            .unwrap_or_default();
        Setup {
            buttons,
            own,
            ..Setup::default()
        }
    }

    /// What the activity's own entry binds the key to.
    pub fn own_key(&self, name: &str) -> Option<Bound> {
        self.own.as_ref()?.get(name).map(bound)
    }

    /// What the fallback entries bind the key to; a fallback entry that is not an object ends the
    /// search, as on the remote.
    pub fn fallback_key(&self, name: &str) -> Option<Bound> {
        for entry in &self.fallback {
            match entry {
                None => return Some(Bound::Nothing),
                Some(e) => {
                    if let Some(v) = e.get(name) {
                        return Some(bound(v));
                    }
                }
            }
        }
        None
    }

    /// The key as the remote would look it up: the activity's entry, then the fallbacks.
    #[cfg(test)]
    pub fn key(&self, name: &str) -> Option<Bound> {
        self.own_key(name).or_else(|| self.fallback_key(name))
    }
}

fn bound(v: &Value) -> Bound {
    let Some(o) = v.as_object() else {
        return Bound::Nothing;
    };
    if o.is_empty() {
        return Bound::Nothing;
    }
    let action = o
        .get("action")
        .and_then(Value::as_str)
        .unwrap_or("device_cmd");
    let device = o.get("deviceId").and_then(id_string);
    let command = o.get("command").and_then(Value::as_str);
    match (action, device, command) {
        ("device_cmd", Some(device_id), Some(command)) if !command.is_empty() => Bound::Send {
            device_id,
            command: command.to_string(),
        },
        _ => Bound::Other,
    }
}

fn button(v: &Value, third: bool) -> Option<Button> {
    let o = v.as_object()?;
    if o.get("action")
        .and_then(Value::as_str)
        .unwrap_or("device_cmd")
        != "device_cmd"
    {
        return None;
    }
    let device_id = o.get("deviceId").and_then(id_string)?;
    let command = o.get("command").and_then(Value::as_str)?.to_string();
    let label = o
        .get("label")
        .and_then(Value::as_str)
        .filter(|s| !s.trim().is_empty())
        .map(str::to_string)
        .unwrap_or_else(|| command.clone());
    let width = if third {
        Width::Third
    } else {
        match o.get("width") {
            Some(Value::String(s)) if s == "half" || s == "50" => Width::Half,
            Some(Value::String(s)) if s == "third" || s == "33" => Width::Third,
            Some(Value::Number(n)) if n.as_f64() == Some(50.) => Width::Half,
            Some(Value::Number(n)) if n.as_f64() == Some(33.) => Width::Third,
            _ => Width::Full,
        }
    };
    let has_icon = o
        .get("icon")
        .and_then(Value::as_str)
        .is_some_and(|s| !s.is_empty());
    Some(Button {
        label,
        device_id,
        command,
        icon_only: has_icon && o.get("iconOnly").and_then(Value::as_bool) == Some(true),
        confirm: o.get("confirm").and_then(Value::as_bool) == Some(true),
        width,
    })
}

/// A device id as a string, whether the map holds it as a string or a number.
fn id_string(v: &Value) -> Option<String> {
    match v {
        Value::String(s) => Some(s.clone()),
        Value::Number(n) => Some(n.to_string()),
        _ => None,
    }
}

/// The slot whose map to use: the first paired remote with a screen (the Ultimate the phone
/// replaces), else the first paired remote, else slot 1. From a `GET /api/rf/status` answer.
pub fn pick_slot(status: &Value) -> u32 {
    let slots: &[Value] = status
        .get("slots")
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .unwrap_or_default();
    let paired = |s: &&Value| {
        s.get("remote_id")
            .and_then(Value::as_str)
            .is_some_and(|r| !r.is_empty())
            || s.get("active").and_then(Value::as_bool) == Some(true)
    };
    slots
        .iter()
        .filter(paired)
        .find(|s| s.get("has_screen").and_then(Value::as_bool) == Some(true))
        .or_else(|| slots.iter().find(paired))
        .and_then(|s| s.get("slot").and_then(Value::as_u64))
        .map(|n| n as u32)
        .unwrap_or(1)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn map() -> Value {
        json!({
            "activities": {
                "-1": {"VolumeUp": {"action": "device_cmd", "deviceId": "2", "command": "Volume Up"}},
                "101": {
                    "DirectionUp": {"action": "device_cmd", "deviceId": 5, "command": "Up"},
                    "Dvr": {},
                    "Guide": {"action": "layer_toggle", "on": {}, "off": {}},
                    "screen_buttons": [
                        {"label": "Netflix", "deviceId": "1", "command": "Netflix", "width": "half"},
                        {"label": "Sleep", "action": "sleep_timer"},
                        {"label": "", "deviceId": "1", "command": "Apps", "confirm": true}
                    ],
                    "favorites": [{"label": "CBC", "deviceId": "5", "command": "Fav1", "icon": "cbc"}],
                    "favoritesIconOnly": true,
                    "numpadDevice": "5"
                }
            },
            "layers": {}
        })
    }

    #[test]
    fn keys_follow_the_remote() {
        let s = Setup::for_activity(&map(), "101");
        assert_eq!(
            s.key("DirectionUp"),
            Some(Bound::Send {
                device_id: "5".into(),
                command: "Up".into()
            })
        );
        assert_eq!(s.key("Dvr"), Some(Bound::Nothing));
        assert_eq!(s.key("Guide"), Some(Bound::Other));
        // Not in the activity: the "-1" entry.
        assert_eq!(
            s.key("VolumeUp"),
            Some(Bound::Send {
                device_id: "2".into(),
                command: "Volume Up".into()
            })
        );
        assert_eq!(s.key("Menu"), None);
        // Another activity gets only the fallback.
        let other = Setup::for_activity(&map(), "102");
        assert_eq!(other.key("DirectionUp"), None);
        assert!(other.buttons.is_empty());
    }

    #[test]
    fn screen_options() {
        let s = Setup::for_activity(&map(), "101");
        assert_eq!(s.buttons.len(), 2, "the sleep timer button is left out");
        assert_eq!(s.buttons[0].width, Width::Half);
        assert_eq!(s.buttons[1].label, "Apps");
        assert!(s.buttons[1].confirm);
        assert_eq!(s.favorites.len(), 1);
        assert!(s.favorites[0].icon_only);
        assert_eq!(s.numpad_device.as_deref(), Some("5"));
    }

    #[test]
    fn only_activity_and_old_maps() {
        let only = json!({"activities": {"7": {"Select": {"deviceId": "3", "command": "OK"}}}});
        let s = Setup::for_activity(&only, "8");
        assert!(matches!(s.key("Select"), Some(Bound::Send { .. })));
        let old = json!({"7": {"Select": {"deviceId": "3", "command": "OK"}}, "layers": {}});
        assert!(matches!(
            Setup::for_activity(&old, "7").key("Select"),
            Some(Bound::Send { .. })
        ));
        let stop = json!({"activities": {"-1": null, "default": {"Select": {"deviceId": "3", "command": "OK"}}}});
        assert_eq!(
            Setup::for_activity(&stop, "1").key("Select"),
            Some(Bound::Nothing)
        );
    }

    #[test]
    fn slot() {
        let status = json!({"slots": [
            {"slot": 1, "remote_id": "", "has_screen": true},
            {"slot": 2, "remote_id": "x", "has_screen": false},
            {"slot": 3, "remote_id": "y", "has_screen": true}
        ]});
        assert_eq!(pick_slot(&status), 3);
        assert_eq!(pick_slot(&json!({})), 1);
    }

    #[test]
    fn a_device_page() {
        let map = json!({
            "activities": {"101": {"VolumeUp": {"deviceId": "2", "command": "Volume Up"}}},
            "devices": {"5": {
                "Select": {"deviceId": "5", "command": "Enter"},
                "VolumeDown": {"deviceId": "2", "command": "Volume Down"},
                "screen_buttons": [
                    {"label": "Guide", "command": "Guide"},
                    {"label": "TV power", "deviceId": "1", "command": "PowerToggle"}
                ]
            }}
        });
        let page = Setup::for_device(&map, "5");
        assert_eq!(
            page.key("Select"),
            Some(Bound::Send {
                device_id: "5".into(),
                command: "Enter".into()
            })
        );
        // Not the activities' bindings: the device's own commands answer those.
        assert_eq!(page.key("VolumeUp"), None);
        // Nor the page's bindings to another device: the chosen device takes every key.
        assert_eq!(page.key("VolumeDown"), None);
        let to: Vec<(&str, &str)> = page
            .buttons
            .iter()
            .map(|b| (b.device_id.as_str(), b.command.as_str()))
            .collect();
        assert_eq!(to, [("5", "Guide")]);
        // A device without a page: nothing set, everything matched by name.
        assert!(Setup::for_device(&map, "3").buttons.is_empty());
    }
}
