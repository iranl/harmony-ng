//! The catalog, current state and button routing. Browsing a page never
//! activates it. Only a resolved, unambiguous command can be sent.
use hng_core::hub::remotes::Remotes;
use serde_json::{json, Value};
use std::collections::HashSet;

pub fn id(value: &Value) -> Option<String> {
    match value {
        Value::String(s) if !s.is_empty() && !s.contains(char::is_control) => Some(s.clone()),
        Value::Number(n) if n.is_i64() || n.is_u64() => Some(n.to_string()),
        _ => None,
    }
}

pub fn text<'a>(v: &'a Value, key: &str) -> &'a str {
    v[key].as_str().unwrap_or_default()
}

pub fn number(v: &Value) -> Option<i64> {
    v.as_i64().or_else(|| v.as_str()?.parse().ok())
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Command {
    pub device: String,
    pub name: String,
    command_id: Option<String>,
    transport: Option<String>,
    plugin: Option<String>,
}

impl Command {
    fn parse(device: &str, entry: &Value, binding: bool) -> Option<Self> {
        let name = if binding {
            entry.get("command")?.as_str()?
        } else {
            entry.as_str().or_else(|| entry.get("name")?.as_str())?
        };
        if name.trim().is_empty() || name.contains(char::is_control) {
            return None;
        }
        let key = if binding { "commandId" } else { "id" };
        Some(Self {
            device: device.to_string(),
            name: name.into(),
            command_id: id(&entry[key]),
            transport: id(&entry["transport"]),
            plugin: id(&entry["plugin"]),
        })
    }

    pub fn body(&self) -> Value {
        let mut row = json!({"deviceId":self.device, "command": self.name});
        for (key, part) in [
            ("commandId", &self.command_id),
            ("transport", &self.transport),
            ("plugin", &self.plugin),
        ] {
            if let Some(value) = part {
                row[key] = Value::String(value.clone());
            }
        }
        row
    }

    pub fn subtitle(&self) -> String {
        [
            self.transport.as_deref(),
            self.plugin.as_deref(),
            self.command_id.as_deref(),
        ]
        .into_iter()
        .flatten()
        .collect::<Vec<_>>()
        .join(" · ")
    }
}

#[derive(Clone, Debug)]
pub struct Device {
    pub id: String,
    pub name: String,
    pub raw: Value,
    pub commands: Vec<Command>,
}

impl Device {
    pub fn from_row(raw: Value) -> Option<Self> {
        let key = id(&raw["id"])?;
        let commands = raw["commands"]
            .as_array()
            .into_iter()
            .flatten()
            .filter_map(|entry| Command::parse(&key, entry, false))
            .collect();
        Some(Self {
            name: id(&raw["name"]).unwrap_or_else(|| key.clone()),
            id: key,
            raw,
            commands,
        })
    }

    pub fn detail(&self) -> String {
        let details = [text(&self.raw, "manufacturer"), text(&self.raw, "model")].join(" ");
        if details.trim().is_empty() {
            text(&self.raw, "type").to_owned()
        } else {
            details.trim().to_owned()
        }
    }

    // A live send can silently choose the first same-named command.
    // Match the selectors that are actually present in the binding and
    // refuse stale or ambiguous entries, including a changed command ID.
    pub fn distinct(&self, cmd: &Command) -> bool {
        if self.id != cmd.device {
            return false;
        }
        let mut matches = self.commands.iter().filter(|c| {
            c.name.eq_ignore_ascii_case(&cmd.name)
                && (cmd.command_id.is_none() || c.command_id == cmd.command_id)
                && (cmd.transport.is_none() || c.transport == cmd.transport)
                && (cmd.plugin.is_none() || c.plugin == cmd.plugin)
        });
        matches
            .next()
            .is_some_and(|first| matches.all(|next| next == first))
    }
}

#[derive(Clone, Debug)]
pub struct Activity {
    pub id: String,
    pub name: String,
    pub raw: Value,
    pub members: Vec<String>,
}

impl Activity {
    fn from_row(raw: Value) -> Option<Self> {
        let key = id(&raw["id"]).filter(|key| key != "-1")?;
        let members = raw["deviceIds"]
            .as_array()
            .into_iter()
            .flatten()
            .filter_map(id)
            .collect();
        Some(Self {
            name: id(&raw["name"]).unwrap_or_else(|| key.clone()),
            id: key,
            raw,
            members,
        })
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct State {
    pub activity: String,
    pub phase: i64,
    pub busy: bool,
    pub sending: bool,
}

impl State {
    pub fn from_event(event: &Value) -> Option<Self> {
        let frame = hng_core::hub::remotes::playback::PlaybackFrame::parse(event);
        // Older builds sent the current state at the top of the snapshot.
        let row = frame
            .activity
            .or_else(|| (event["type"] == "snapshot").then_some(event))?;
        Self::read(row)
    }

    pub fn read(row: &Value) -> Option<Self> {
        let phase = number(&row["state"]).filter(|n| (0..=3).contains(n))?;
        Some(Self {
            activity: id(&row["activity"])?,
            phase,
            busy: matches!(phase, 1 | 3) || row["busy"] == true,
            sending: row["sending"] == true,
        })
    }

    pub fn running(&self, activity: &str) -> bool {
        self.phase == 2 && self.activity == activity
    }

    pub fn label(&self) -> &'static str {
        match self.phase {
            1 => "Starting",
            2 => "Playing",
            3 => "Stopping",
            _ => "All off",
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum Page {
    #[default]
    Home,
    Activity(String),
    Device(String),
    Remotes,
}

#[derive(Clone, Debug)]
pub struct Hub {
    pub name: String,
    pub version: String,
    pub ram_mb: Option<u8>,
    // Configuration writes need the selected identity even without a RAM reading.
    pub unit: Option<String>,
    pub measured_unit: Option<String>,
    pub admin: bool,
    pub activities: Vec<Activity>,
    pub devices: Vec<Device>,
    pub state: State,
    pub mapping: Value,
    pub remotes: Remotes,
}

fn rows<T>(v: Value, parse: fn(Value) -> Option<T>) -> Option<Vec<T>> {
    let Value::Array(values) = v else { return None };
    let mut ids = HashSet::new();
    values
        .into_iter()
        .filter(|row| row["id"] != "-1" && row["id"] != -1)
        .map(|row| ids.insert(id(&row["id"])?).then(|| parse(row))?)
        .collect()
}

impl Hub {
    pub fn subtitle(&self, show_version: bool) -> String {
        let memory = hng_core::hub::account::ram::label(self.ram_mb);
        if show_version && !self.version.is_empty() {
            format!("{memory}  ·  v{}", self.version)
        } else {
            memory.to_owned()
        }
    }

    pub fn from_json(
        status: Value,
        acts: Value,
        inventory: Value,
        activity: Value,
    ) -> Option<Self> {
        let mut activities = rows(acts, Activity::from_row)?;
        activities.sort_by_key(|a| number(&a.raw["order"]).unwrap_or(100));
        Some(Self {
            name: status["hub_name"].as_str()?.to_string(),
            version: text(&status, "version").to_owned(),
            ram_mb: hng_core::hub::account::ram::capacity_mb(status["mem_total_kb"].as_u64()),
            unit: crate::mapper::Source::unit_id(&status).map(str::to_owned),
            measured_unit: None,
            admin: status["role"] == "admin" || status["auth_enabled"] == false,
            activities,
            devices: rows(inventory, Device::from_row)?,
            state: State::read(&activity)?,
            mapping: Value::Null,
            remotes: Remotes::default(),
        })
    }

    pub fn activity(&self, key: &str) -> Option<&Activity> {
        self.activities.iter().find(|a| a.id == key)
    }

    pub fn device(&self, key: &str) -> Option<&Device> {
        self.devices.iter().find(|d| d.id == key)
    }

    pub fn selected(&self) -> Page {
        if self.state.phase != 0 && self.activity(&self.state.activity).is_some() {
            Page::Activity(self.state.activity.clone())
        } else {
            Page::Home
        }
    }

    fn mapped(&self, row: &Value) -> Option<Command> {
        if !matches!(row.get("action"), None | Some(Value::String(_)))
            || row.get("action").is_some() && row["action"] != "device_cmd"
        {
            return None;
        }
        let device = self.device(&id(&row["deviceId"])?)?;
        let cmd = Command::parse(&device.id, row, true)?;
        device.distinct(&cmd).then_some(cmd)
    }

    pub fn resolve(&self, page: &Page, key: &str) -> Option<Command> {
        let mut devices: Vec<_> = match page {
            Page::Activity(a) => {
                let activity = self.activity(a)?;
                let pages = self.mapping.get("activities").unwrap_or(&self.mapping);
                for k in [a.as_str(), "-1", "default"] {
                    // A null, macro or blank key is an explicit choice.
                    if let Some(page) = pages.get(k) {
                        let map = page.as_object()?;
                        if let Some(row) = map.get(key) {
                            return self.mapped(row);
                        }
                    }
                }
                activity
                    .members
                    .iter()
                    .filter_map(|d| self.device(d))
                    .collect()
            }
            Page::Device(d) => {
                if let Some(page) = self.mapping["devices"].get(d) {
                    if let Some(row) = page.as_object()?.get(key) {
                        return self.mapped(row);
                    }
                }
                vec![self.device(d)?]
            }
            _ => return None,
        };
        let volume = key.starts_with("Volume") || key == "Mute";
        devices.sort_by_key(|d| {
            let kind = text(&d.raw, "type").to_ascii_lowercase();
            let desc = format!("{kind} {}", d.name.to_ascii_lowercase());
            if ["audio", "receiver", "soundbar", "amplifier"]
                .iter()
                .any(|w| desc.contains(w))
            {
                if volume {
                    0
                } else {
                    2
                }
            } else if kind == "tv" || desc.contains("television") {
                1
            } else if volume {
                2
            } else {
                0
            }
        });
        let mut names = vec![normalized(key)];
        let extra: &[&str] = match key {
            "VolumeMute" => &["mute", "mutetoggle"],
            "Select" => &["ok", "enter", "confirm"],
            "Back" => &["return", "goback", "previous"],
            "VolumeUp" => &["volup", "volplus"],
            "VolumeDown" => &["voldown", "volminus"],
            "ChannelUp" => &["chup"],
            "ChannelDown" => &["chdown"],
            "FastForward" => &["ff", "forward"],
            "Rewind" => &["rew", "reverse"],
            "PlayPause" => &["playpausetoggle", "pauseplay"],
            "SkipForward" => &["next", "nexttrack"],
            "SkipBack" => &["prev", "previoustrack"],
            _ => &[],
        };
        names.extend(extra.iter().map(|x| x.to_string()));
        if let Some(suffix) = key.strip_prefix("Direction") {
            names.extend(
                ["", "Cursor", "Arrow", "Nav"]
                    .map(|prefix| normalized(&format!("{prefix}{suffix}"))),
            );
        }
        for device in devices {
            for name in &names {
                let mut matching = device
                    .commands
                    .iter()
                    .filter(|cmd| normalized(&cmd.name) == *name);
                if let Some(first) = matching.next() {
                    return matching.all(|c| c == first).then(|| first.clone());
                }
            }
        }
        None
    }
}

fn normalized(name: &str) -> String {
    name.chars()
        .filter(|c| c.is_alphanumeric())
        .flat_map(char::to_lowercase)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn activity_recovery_matches_the_browser_fixture() {
        let case: Value =
            serde_json::from_str(include_str!("../../fixtures/activity-reconnect.json")).unwrap();
        let first = State::from_event(&case["started"]).unwrap();
        assert!(first.running("1"));
        let after = State::from_event(&case["reconnected"]).unwrap();
        assert!(after.running("2"));
        assert!(!after.running("1"));
        assert!(State::from_event(&json!({"type":"snapshot","sleep_timer":{}})).is_none());
    }

    #[test]
    fn restore_the_activity_even_when_a_timer_is_active() {
        let snapshot: Value = serde_json::from_str(include_str!(
            "../../../../tests/fixtures/activity-reconnect.json"
        ))
        .unwrap();
        assert!(State::from_event(&snapshot).unwrap().running("3"));
        let old = json!({"type":"snapshot","state":2,"activity":4});
        assert!(State::from_event(&old).unwrap().running("4"));
    }

    #[test]
    fn ram_uses_only_known_linux_total_ranges() {
        let cases: Vec<Value> =
            serde_json::from_str(include_str!("../../../../tests/fixtures/hub_ram.json")).unwrap();
        assert!(!cases.is_empty());
        for case in cases {
            let mut status = case["status"].clone();
            status["hub_name"] = json!("Desk");
            let hub = Hub::from_json(
                status,
                json!([]),
                json!([]),
                json!({"activity":"-1","state":0}),
            )
            .unwrap();
            assert_eq!(
                hub.subtitle(false),
                case["label"].as_str().unwrap(),
                "{case}"
            );
        }
        assert_eq!(
            hng_core::hub::account::ram::capacity_mb(Some(u64::MAX)),
            None
        );
        let mut hub = sample();
        assert_eq!(hub.subtitle(false), "RAM unknown");
        hub.version = "4.0.3".into();
        hub.ram_mb = Some(64);
        assert_eq!(hub.subtitle(false), "64 MB RAM");
        assert_eq!(hub.subtitle(true), "64 MB RAM  ·  v4.0.3");
    }

    fn sample() -> Hub {
        Hub::from_json(json!({"hub_name":"Den","role":"user"}),
            json!([{"id":1,"deviceIds":[10,"20",30],"name":"Watch"}]),
            json!([{"id":10,"type":"TV","commands":["Up","VolumeUp","OK"]},
                {"id":20,"type":"Audio","commands":["Vol +","VolUp","Mute"]},
                {"id":30,"type":"Stream","commands":[{"name":"Cursor Up","transport":"bt","plugin":"box","id":4},{"name":"Play","transport":"ir"},{"name":"Play","transport":"bt"}]},
                {"id":40,"commands":["Home"]}]),json!({"activity":1,"state":2})).unwrap()
    }
    #[test]
    fn routes_navigation_and_audio_preserving_combined_ids() {
        let hub = sample();
        let p = hub.selected();
        assert_eq!(
            hub.resolve(&p, "DirectionUp").unwrap().body(),
            json!({"deviceId":"30","command":"Cursor Up","commandId":"4","transport":"bt","plugin":"box"})
        );
        assert_eq!(hub.resolve(&p, "VolumeUp").unwrap().device, "20");
        assert!(hub.resolve(&p, "Play").is_none());
        assert!(hub.resolve(&p, "Home").is_none());
        assert_eq!(
            hub.resolve(&Page::Device("10".into()), "DirectionUp")
                .unwrap()
                .name,
            "Up"
        );
        assert!(!hub.admin);
    }
    #[test]
    fn explicit_empty_and_ambiguous_bindings_never_fall_through() {
        let mut h = sample();
        let p = h.selected();
        h.mapping = json!({"activities":{"1":{"DirectionUp":null,"Select":{"action":"macro"},"Play":{"command":"Play","deviceId":30}},
            "-1":{"Select":{"deviceId":10,"command":"OK"},"VolumeUp":{"deviceId":"10","command":"VolumeUp"}}}});
        assert!(h.resolve(&p, "Select").is_none());
        assert!(h.resolve(&p, "DirectionUp").is_none());
        assert!(h.resolve(&p, "Play").is_none());
        assert_eq!(h.resolve(&p, "VolumeUp").unwrap().device, "10");
        h.mapping["activities"]["1"]["Play"]["transport"] = json!("bt");
        assert_eq!(h.resolve(&p, "Play").unwrap().body()["transport"], "bt");
    }
    #[test]
    fn selectors_must_identify_one_real_command() {
        let mut h = sample();
        let p = h.selected();
        let row = |transport| json!({"deviceId":30,"command":"Play","transport":transport});
        h.mapping = json!({"activities":{"1":{"Play":row("obsolete"),
            "Select":{"deviceId":30,"command":"Cursor Up","commandId":4},
            "Home":{"deviceId":30,"command":"Cursor Up","commandId":8}}}});
        assert!(h.resolve(&p, "Play").is_none());
        assert!(h.resolve(&p, "Home").is_none());
        assert_eq!(h.resolve(&p, "Select").unwrap().body()["commandId"], "4");
        h.mapping["activities"]["1"]["Play"] = row("ir");
        assert_eq!(h.resolve(&p, "Play").unwrap().body()["transport"], "ir");
        h.mapping = json!({"activities":{"-1":null,"default":{"Select":{"deviceId":10,"command":"OK"}}},"devices":{"10":false}});
        assert!(h.resolve(&p, "Select").is_none());
        assert!(h.resolve(&Page::Device("10".into()), "Select").is_none());
    }
    #[test]
    fn bad_states_and_duplicate_ids_fail_closed() {
        assert!(State::read(&json!({"state":4,"activity":"1"})).is_none());
        assert!(
            State::read(&json!({"state":1,"activity":"1","busy":false}))
                .unwrap()
                .busy
        );
        assert!(rows(json!([{"id":1},{"id":"1"}]), Device::from_row).is_none());
    }
}
