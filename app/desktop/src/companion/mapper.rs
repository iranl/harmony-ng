//! Remote edits never issue a command. Keep each map intact and replace only
//! the binding or device screen that was actually reviewed.
use super::{
    map_error::{Error, Result},
    model::{Command, Device, Hub},
};
use hng_core::hub::remotes::{input::Profile, Family, Kind, Remote, Remotes};
use serde_json::{json, Value};

pub mod matter {
    use super::{Command, Hub, Value};
    pub const MATTER: &str = "harmony-matter";
    include!("../../../matter_targets.rs");
}

#[derive(Clone, Default, PartialEq)]
pub struct PluginState {
    pub fingerprint: Value,
    pub matter_ready: bool,
}

#[derive(Clone, PartialEq)]
pub enum Target {
    Activities,
    Matter,
    Device(String),
}

impl Target {
    pub fn device_id(&self) -> Option<&str> {
        match self {
            Self::Device(id) => Some(id),
            _ => None,
        }
    }
}

const CHANGED: Error =
    Error::Validation("The Hub, remote or map changed. Close and reopen the mapper.");
const BAD: Error = Error::Validation("This mapping format can’t be edited safely.");
const FULL: Error = Error::Validation("This map is too large for the Hub or handset.");
const UNSUPPORTED: Error =
    Error::Validation("This command needs a more specific target or newer Hub Bluetooth support.");

#[derive(Clone, Debug, PartialEq)]
pub struct Source {
    pub kind: Kind,
    pub identity: String,
    pub scoped: bool,
    pub profile: Option<Profile>,
}

impl Source {
    pub fn unit_id(status: &Value) -> Option<&str> {
        status["hub_id"].as_str().filter(|id| {
            !id.is_empty()
                && !id.eq_ignore_ascii_case("unknown")
                && id.bytes().all(|b| b.is_ascii_graphic())
        })
    }

    pub fn admin_for(status: &Value, unit: &str) -> bool {
        status["role"] == "admin" && Self::unit_id(status) == Some(unit)
    }

    pub fn plugin_state(plugins: &Value) -> Result<PluginState> {
        let rows = plugins["plugins"].as_array().ok_or(BAD)?;
        Ok(PluginState {
            matter_ready: matter::bridge_ready(rows),
            fingerprint: Value::Array(
                rows.iter()
                    .map(|p| {
                        json!([
                            p["id"],
                            p["version"],
                            p["enabled"],
                            p["compatible"],
                            p["running"],
                            p["manifest"]
                        ])
                    })
                    .collect(),
            ),
        })
    }

    pub fn read(remote: &Remote, status: &Value) -> Result<Self> {
        let mut list = Remotes::default();
        match remote.kind {
            Kind::Ps3 => {
                list.apply_bt_status(status);
                if list.ps3.is_none() || list.ps3_pairing || status["running"] == false {
                    return Err(CHANGED);
                }
                let scoped = status["bd_remote"]["scoped_mapping"] == true;
                if !scoped && (list.bluetooth.is_some() || status["remote"]["connected"] == true) {
                    return Err(Error::Validation("Two Bluetooth inputs share this Hub’s map. Update Hub Bluetooth support before mapping the PS3 remote."));
                }
                Ok(Self {
                    kind: remote.kind,
                    identity: status["bd_remote"]["addr"].as_str().ok_or(CHANGED)?.into(),
                    scoped,
                    profile: None,
                })
            }
            Kind::Rf { slot: slot @ 1..=6 } => {
                list.apply_rf_status(status);
                let r = list.get(&remote.id).ok_or(CHANGED)?;
                if r.model != remote.model || r.kind != remote.kind || !supported(r) {
                    return Err(CHANGED);
                }
                let identity = if r.id.starts_with("rf-slot-") {
                    // Screenless RF models can omit remote_id. Slot alone
                    // is unsafe when a different handset is paired mid-edit.
                    status["slots"]
                        .as_array()
                        .and_then(|slots| slots.iter().find(|s| s["slot"] == slot))
                        .and_then(|s| s["rf_address"].as_str())
                        .filter(|addr| {
                            addr.len() == 8
                                && *addr != "00000000"
                                && addr.bytes().all(|c| c.is_ascii_hexdigit())
                        })
                        .ok_or(CHANGED)?
                        .to_owned()
                } else {
                    r.id.clone()
                };
                Ok(Self {
                    kind: r.kind,
                    identity,
                    scoped: false,
                    profile: None,
                })
            }
            _ => Err(BAD),
        }
    }
    pub fn installed(&mut self, plugins: &Value) -> Result<()> {
        // Only the transport adapter knows which plugin owns this input.
        // A marketplace entry cannot register an input by advertising a model name.
        let Kind::Ps3 = self.kind else { return Ok(()) };
        let mut matches = plugins["plugins"]
            .as_array()
            .into_iter()
            .flatten()
            .filter(|r| r["id"] == "ps3-bd-remote");
        let Some(row) = matches.next() else {
            return Ok(());
        };
        if matches.next().is_some() {
            return Err(BAD);
        }
        if row["enabled"] != true || row["running"] != true || row["compatible"] == false {
            return Err(Error::Validation(
                "Enable this remote’s input plugin in Setup first.",
            ));
        }
        let profile = Profile::parse(&row["manifest"]).ok_or(BAD)?;
        if profile.id != "ps3-bd-remote" || profile.transport != "bluetooth-bd-v1" {
            return Err(BAD);
        }
        if profile
            .image
            .as_deref()
            .is_some_and(|v| v != crate::input_art::HASH)
            || profile.buttons.len() != crate::input_art::PS3.len()
            || !crate::input_art::PS3
                .iter()
                .all(|(key, _, _)| profile.buttons.contains_key(*key))
        {
            return Err(Error::Validation(
                "This input needs matching remote artwork. Update your app or check the plugin.",
            ));
        }
        self.profile = Some(profile);
        Ok(())
    }
    pub fn path(&self, save: bool) -> String {
        let suffix = if save { "-save" } else { "" };
        match self.kind {
            Kind::Rf { slot } => format!("rf-mapping{suffix}?slot={slot}"),
            _ => format!("remote-mapping{suffix}"),
        }
    }
}

pub fn supported(remote: &Remote) -> bool {
    remote.kind == Kind::Ps3
        || matches!(remote.kind, Kind::Rf { slot: 1..=6 })
            && matches!(
                remote.family,
                Family::Elite | Family::Ultimate | Family::Companion | Family::SmartControl
            )
}

#[derive(Clone, PartialEq, Debug)]
pub enum Scope {
    Default,
    Activity(String),
    Device(String),
}

#[derive(Clone)]
pub struct Draft {
    pub source: Source,
    pub remote: Remote,
    pub before: Value,
    pub map: Value,
    pub scope: Scope,
    pub selected: String,
    pub target: Target,
    pub saved: bool,
    pub plugins: PluginState,
    pub initial_inventory: Value,
}

fn field(row: &Value, key: &str) -> Result<()> {
    if row.get(key).is_some_and(|item| !item.is_object()) {
        return Err(BAD);
    }
    Ok(())
}

pub fn keys(remote: &Remote) -> impl Iterator<Item = &'static str> {
    remote
        .model
        .design()
        .keys
        .iter()
        .filter_map(|k| k.names.first().copied())
        .filter(|k| *k != "PowerOffActivity")
}
fn possible(id: &str, n: usize) -> bool {
    !id.is_empty() && id.len() < n && !id.contains(['"', '\\']) && !id.contains(char::is_control)
}

impl Draft {
    pub fn open(remote: Remote, source: Source, map: Value, hub: &Hub) -> Result<Self> {
        if !map.is_object() || !supported(&remote) || remote.kind != source.kind {
            return Err(BAD);
        }
        if map
            .get("mappings")
            .is_some_and(|m| m.as_array().is_none_or(|a| !a.is_empty()))
            && map.get("activities").is_none()
        {
            return Err(BAD);
        }
        field(&map, "activities")?;
        field(&map, "devices")?;
        if let Kind::Rf { slot } = source.kind {
            if map.get("slot").is_some_and(|v| v != slot) {
                return Err(CHANGED);
            }
        } else if !source.scoped
            && map["remote"]["bdaddr"]
                .as_str()
                .is_some_and(|v| !v.is_empty() && v != "00:00:00:00:00:00")
        {
            return Err(Error::Validation("This Hub already has a shared Bluetooth map. Update Bluetooth support to edit just the PS3 remote."));
        }
        let selected = match &source.profile {
            Some(p) if !p.buttons.contains_key("play") => {
                p.buttons.keys().next().ok_or(BAD)?.clone()
            }
            _ if remote.kind == Kind::Ps3 => "play".into(),
            _ => "Play".into(),
        };
        let target = hub
            .devices
            .iter()
            .find(|d| !matter::matter_device(&d.raw))
            .map(|d| d.id.clone());
        let scope = if remote.touchscreen.is_none() {
            Scope::Default
        } else {
            target.clone().map(Scope::Device).unwrap_or(Scope::Default)
        };
        Ok(Self {
            source,
            remote,
            before: map.clone(),
            map,
            scope,
            selected,
            target: target.map_or(Target::Activities, Target::Device),
            saved: false,
            plugins: PluginState::default(),
            initial_inventory: Self::inventory(hub),
        })
    }
    pub fn inventory(hub: &Hub) -> Value {
        json!([
            hub.unit,
            hub.activities.iter().map(|a| &a.raw).collect::<Vec<_>>(),
            hub.devices.iter().map(|d| &d.raw).collect::<Vec<_>>()
        ])
    }
    pub fn allows(&self, k: &str) -> bool {
        self.source.profile.as_ref().map_or_else(
            || keys(&self.remote).any(|name| name == k),
            |profile| profile.buttons.contains_key(k),
        )
    }
    pub fn dirty(&self) -> bool {
        self.before != self.map
    }
    pub fn legacy(&self) -> bool {
        self.source.kind == Kind::Ps3 && !self.source.scoped
    }
    fn key(&self, k: &str) -> String {
        if self.source.scoped {
            format!("ps3:{k}")
        } else {
            k.into()
        }
    }
    fn acts(&self) -> &Value {
        self.map.get("activities").unwrap_or(&self.map)
    }
    fn default_id(&self) -> &'static str {
        if self.acts().get("-1").is_none() && self.acts()["default"].is_object() {
            "default"
        } else {
            "-1"
        }
    }
    fn group(&self) -> &Value {
        match &self.scope {
            Scope::Device(id) => &self.map["devices"][id],
            Scope::Default => &self.acts()[self.default_id()],
            Scope::Activity(id) => &self.acts()[id],
        }
    }
    pub fn binding(&self, key: &str) -> &Value {
        &self.group()[self.key(key)]
    }
    pub fn inherited(&self, key: &str) -> Option<&Value> {
        if matches!(self.scope, Scope::Device(_)) {
            return None;
        }
        let default = &self.acts()[self.default_id()];
        if matches!(self.scope, Scope::Activity(_)) && default[self.key(key)].is_object() {
            return Some(&default[self.key(key)]);
        }
        if self.source.scoped {
            return self.group().get(key).or_else(|| default.get(key));
        }
        None
    }
    fn group_mut(&mut self) -> Result<&mut Value> {
        let id = match &self.scope {
            Scope::Default => self.default_id().to_owned(),
            Scope::Activity(id) | Scope::Device(id) => id.clone(),
        };
        if self.map.get("activities").is_none()
            && self.map.as_object().is_some_and(|map| {
                map.keys().all(|k| {
                    matches!(
                        k.as_str(),
                        "slot" | "ok" | "mappings" | "devices" | "layers" | "remote"
                    )
                })
            })
        {
            self.map["activities"] = json!({});
        }
        let base = if matches!(self.scope, Scope::Device(_)) {
            &mut self.map["devices"]
        } else if self.map.get("activities").is_some() {
            &mut self.map["activities"]
        } else {
            &mut self.map
        };
        field(base, &id)?;
        if base.get(&id).is_none() {
            base[&id] = json!({})
        }
        Ok(&mut base[&id])
    }
    pub fn can_map(&self, d: &Device, c: &Command) -> bool {
        let body = c.body();
        if !d.distinct(c) || !possible(&d.id, 64) || c.name.len() >= 64 {
            return false;
        }
        if self.legacy() {
            return possible(&c.name, 64)
                && d.commands
                    .iter()
                    .filter(|x| x.name.eq_ignore_ascii_case(&c.name))
                    .count()
                    == 1
                && d.raw["controlPort"] != 32
                && !d.raw["type"]
                    .as_str()
                    .unwrap_or("")
                    .eq_ignore_ascii_case("bt")
                && !d.id.starts_with("bt");
        }
        [("commandId", 32), ("transport", 16), ("plugin", 64)]
            .iter()
            .all(|(k, n)| body[*k].as_str().is_none_or(|s| s.len() < *n))
            && body.to_string().len() < 290
    }
    pub fn edit(&mut self, hub: &Hub, action: Action) -> Result<()> {
        // Avoid leaving a partial binding if its screen list is invalid or too large.
        if !hub.admin {
            return Err(Error::Rejected);
        }
        let mut next = self.clone();
        next.saved = false;
        next.apply(hub, action)?;
        if next.map.to_string().len() >= 256 * 1024 {
            return Err(FULL);
        }
        *self = next;
        Ok(())
    }
    fn apply(&mut self, hub: &Hub, action: Action) -> Result<()> {
        if !self.allows(&self.selected) {
            return Err(BAD);
        }
        let screen = match &self.scope {
            Scope::Device(id) => Some(
                hub.device(id)
                    .filter(|d| self.remote.touchscreen.is_some() && !matter::matter_device(&d.raw))
                    .ok_or(CHANGED)?,
            ),
            Scope::Activity(id) if hub.activity(id).is_none() || !possible(id, 32) => {
                return Err(CHANGED)
            }
            _ => None,
        };
        let key = self.key(&self.selected);
        let value = match action {
            Action::Clear => None,
            Action::Start(id)
                if screen.is_none() && hub.activity(&id).is_some() && possible(&id, 32) =>
            {
                Some(json!({"action":"activity_start","type":"activity_start","activityId":id}))
            }
            Action::Stop if screen.is_none() => {
                Some(json!({"action":"activity_stop","type":"activity_stop"}))
            }
            Action::Bind(cmd) => {
                let d = hub.device(&cmd.device).ok_or(CHANGED)?;
                if screen.is_some_and(|s| s.id != d.id)
                    || !d.commands.contains(&cmd)
                    || !self.can_map(d, &cmd)
                {
                    return Err(UNSUPPORTED);
                }
                if matter::matter_device(&d.raw)
                    && (!self.plugins.matter_ready
                        || !matter::targets(hub).iter().any(|(_, c)| c == &cmd))
                {
                    return Err(Error::Validation("Check Matter in Setup first."));
                }
                let mut row = cmd.body();
                row["action"] = json!("device_cmd");
                row["type"] = json!("command");
                Some(row)
            }
            Action::Toggle(cmd) => {
                let d = screen.ok_or(BAD)?;
                if !d.commands.contains(&cmd)
                    || !self.can_map(d, &cmd)
                    || self.hard_key(d, &cmd).is_some()
                {
                    return Err(BAD);
                }
                return self.reconcile(d, Some(&cmd));
            }
            _ => return Err(BAD),
        };
        let group = self.group_mut()?.as_object_mut().ok_or(BAD)?;
        if let Some(v) = value {
            group.insert(key, v);
        } else {
            group.remove(&key);
        }
        if let Some(d) = screen {
            self.reconcile(d, None)?
        }
        Ok(())
    }
    // The Hub also routes same-name physical keys and two aliases without overrides.
    pub fn hard_key(&self, d: &Device, c: &Command) -> Option<&'static str> {
        keys(&self.remote).find(|&k| {
            let row = self.binding(k);
            if row["command"].as_str().is_some_and(|name| !name.is_empty()) {
                return matches_row(row, c);
            }
            let alias = match k {
                "VolumeMute" => "Mute",
                "Back" => "Return",
                _ => "",
            };
            c.name.eq_ignore_ascii_case(k)
                || (c.name.eq_ignore_ascii_case(alias)
                    && !d.commands.iter().any(|x| x.name.eq_ignore_ascii_case(k)))
        })
    }
    pub fn visible(&self, d: &Device, c: &Command) -> bool {
        self.hard_key(d, c).is_none()
            && self.group()["screen_buttons"]
                .as_array()
                .is_none_or(|a| a.iter().any(|r| matches_row(r, c)))
    }
    pub fn screen_labels(&self, d: &Device) -> Vec<String> {
        if let Some(rows) = self.group()["screen_buttons"].as_array() {
            rows.iter()
                .filter(|r| {
                    !d.commands
                        .iter()
                        .any(|c| matches_row(r, c) && self.hard_key(d, c).is_some())
                })
                .filter_map(|r| {
                    r["label"]
                        .as_str()
                        .filter(|v| !v.is_empty())
                        .or_else(|| r["command"].as_str())
                })
                .map(str::to_owned)
                .collect()
        } else {
            d.commands
                .iter()
                .filter(|c| self.hard_key(d, c).is_none())
                .map(|c| c.name.clone())
                .collect()
        }
    }
    fn reconcile(&mut self, d: &Device, toggle: Option<&Command>) -> Result<()> {
        let group = self.group();
        for k in ["screen_buttons", "mapper_held", "mapper_hidden"] {
            if group.get(k).is_some_and(|r| !r.is_array()) {
                return Err(BAD);
            }
        }
        let mut rows = group["screen_buttons"]
            .as_array()
            .cloned()
            .unwrap_or_else(|| d.commands.iter().map(screen_row).collect());
        // Keep original labels, icons and selectors when a physical binding
        // temporarily removes a custom row. Never change the device inventory.
        let mut held = group["mapper_held"].as_array().cloned().unwrap_or_default();
        let bound: Vec<_> = d
            .commands
            .iter()
            .filter(|c| self.hard_key(d, c).is_some())
            .collect();
        let on_key = |row: &Value| bound.iter().any(|c| matches_row(row, c));
        let mut retained = Vec::new();
        for row in held.drain(..) {
            if on_key(&row) {
                retained.push(row)
            } else {
                rows.push(row)
            }
        }
        rows.retain(|row| {
            if on_key(row) {
                retained.push(row.clone());
                false
            } else {
                true
            }
        });
        let mut hidden = group["mapper_hidden"]
            .as_array()
            .cloned()
            .unwrap_or_default();
        if let Some(cmd) = toggle {
            if rows.iter().any(|row| matches_row(row, cmd)) {
                rows.retain(|row| {
                    if matches_row(row, cmd) {
                        hidden.push(row.clone());
                        false
                    } else {
                        true
                    }
                });
            } else {
                let before = rows.len();
                hidden.retain(|row| {
                    if matches_row(row, cmd) {
                        rows.push(row.clone());
                        false
                    } else {
                        true
                    }
                });
                if rows.len() == before {
                    rows.push(screen_row(cmd))
                }
            }
        }
        if rows.len() > 255 {
            return Err(FULL);
        }
        let g = self.group_mut()?;
        g["screen_buttons"] = Value::Array(rows);
        if hidden.is_empty() {
            g.as_object_mut().unwrap().remove("mapper_hidden");
        } else {
            g["mapper_hidden"] = Value::Array(hidden)
        }
        if retained.is_empty() {
            g.as_object_mut().unwrap().remove("mapper_held");
        } else {
            g["mapper_held"] = Value::Array(retained)
        }
        Ok(())
    }
}

fn screen_row(cmd: &Command) -> Value {
    let mut row = cmd.body();
    row["label"] = json!(cmd.name);
    row
}
fn matches_row(row: &Value, c: &Command) -> bool {
    row["command"]
        .as_str()
        .is_some_and(|v| v.eq_ignore_ascii_case(&c.name))
        && row["deviceId"]
            .as_str()
            .is_none_or(|s| s.is_empty() || s == c.device)
        && ["commandId", "transport", "plugin"].iter().all(|k| {
            row[*k]
                .as_str()
                .is_none_or(|s| s.is_empty() || c.body()[*k] == s)
        })
}

#[derive(Clone)]
pub enum Action {
    Bind(Command),
    Start(String),
    Stop,
    Clear,
    Toggle(Command),
}
#[cfg(test)]
mod tests {
    use super::*;
    use crate::demo_home as demo;
    fn draft(h: &Hub, kind: Kind, map: Value) -> Draft {
        let remote = h
            .remotes
            .list()
            .into_iter()
            .find(|r| r.kind == kind)
            .unwrap();
        let source = Source {
            kind,
            identity: remote.id.clone(),
            scoped: kind == Kind::Ps3,
            profile: None,
        };
        Draft::open(remote.clone(), source, map, h).unwrap()
    }
    fn cmd(h: &Hub, id: &str, name: &str) -> Command {
        h.device(id)
            .unwrap()
            .commands
            .iter()
            .find(|c| c.name == name)
            .unwrap()
            .clone()
    }
    #[test]
    fn actual_input_profile_covers_every_button_and_only_allows_declared_names() {
        let h = demo::home();
        let mut d = draft(&h, Kind::Ps3, json!({"activities":{}}));
        let m: Value = serde_json::from_str(include_str!(
            "../../../../plugins/ps3-bd-remote/manifest.json"
        ))
        .unwrap();
        let installed =
            json!({"plugins":[{"id":m["id"],"running":true,"enabled":true,"manifest":m}]});
        d.source.installed(&installed).unwrap();
        let profile = d.source.profile.as_ref().unwrap();
        assert_eq!(profile.buttons.len(), 51);
        assert_eq!(profile.buttons.len(), keys(&d.remote).count());
        assert_eq!(profile.steps.len(), 1);
        for k in keys(&d.remote) {
            assert!(d.allows(k), "{k}");
        }
        d.selected = "missing".into();
        assert!(d.edit(&h, Action::Stop).is_err());
        assert!(!d.dirty());
    }
    #[test]
    fn ps3_maps_devices_and_activities_without_changing_the_ble_map() {
        let h = demo::home();
        let shared = json!({"action":"passthrough_bt","command":"space"});
        let mut d = draft(
            &h,
            Kind::Ps3,
            json!({"remote":{"name":"BLE"},"activities":{"default":{"play":shared}}}),
        );
        let command = cmd(&h, "3", "Play");
        d.edit(&h, Action::Bind(command.clone())).unwrap();
        assert_eq!(d.map["activities"]["default"]["play"], shared);
        assert_eq!(d.binding("play")["deviceId"], "3");
        assert_eq!(d.binding("play")["commandId"], "media_Play");
        assert_eq!(d.binding("play")["plugin"], "player");
        d.scope = Scope::Activity("2".into());
        assert_eq!(d.inherited("play").unwrap()["command"], "Play");
        d.edit(&h, Action::Bind(cmd(&h, "2", "Mute"))).unwrap();
        assert_eq!(d.map["activities"]["2"]["ps3:play"]["deviceId"], "2");
        d.selected = "home".into();
        d.edit(&h, Action::Start("1".into())).unwrap();
        assert_eq!(d.binding("home")["activityId"], "1");
        d.edit(&h, Action::Stop).unwrap();
        assert_eq!(d.binding("home")["action"], "activity_stop");
        d.edit(&h, Action::Clear).unwrap();
        assert!(d.binding("home").is_null());
        assert_eq!(d.map["remote"]["name"], "BLE");
        assert!(d.edit(&h, Action::Toggle(command)).is_err());
        assert!(d.map.get("devices").is_none());
    }
    #[test]
    fn only_an_explicit_bluetooth_capability_enables_scoped_mapping() {
        let h = demo::home();
        let remote = h.remotes.ps3.unwrap();
        for version in ["4.0.2", "4.0.3", "5.0.0"] {
            let mut bt = json!({"running":true,"version":version,
                "bd_remote":{"addr":"02:00:00:00:00:01"}});
            assert!(!Source::read(&remote, &bt).unwrap().scoped);
            bt["remote"] = json!({"addr":"11:22:33:44:55:66"});
            for flag in [json!(false), json!("true"), json!(1), Value::Null] {
                bt["bd_remote"]["scoped_mapping"] = flag;
                assert!(Source::read(&remote, &bt).is_err());
            }
            bt["bd_remote"]["scoped_mapping"] = json!(true);
            assert!(Source::read(&remote, &bt).unwrap().scoped);
        }
    }
    #[test]
    fn legacy_bt_refuses_two_paired_inputs_and_respects_flat_maps() {
        let h = demo::home();
        let remote = h.remotes.ps3.clone().unwrap();
        let mut bt = json!({"running":true,"remote":{"addr":"11:22:33:44:55:66"},"bd_remote":{"addr":"02:00:00:00:00:01"}});
        assert!(Source::read(&remote, &bt).is_err());
        bt["remote"]["addr"] = json!("");
        let src = Source::read(&remote, &bt).unwrap();
        let mut d = Draft::open(
            remote,
            src,
            json!({"-1":{"home":{"action":"activity_stop"}}}),
            &h,
        )
        .unwrap();
        d.edit(&h, Action::Bind(cmd(&h, "1", "Menu"))).unwrap();
        assert_eq!(d.map["-1"]["play"]["command"], "Menu");
        assert!(d.map.get("activities").is_none());
        assert_eq!(d.map["-1"]["home"]["action"], "activity_stop");
    }
    #[test]
    fn screen_and_device_keys_are_disjoint_and_reversible_per_slot() {
        let h = demo::home();
        let original = json!({"label":"Watch live","icon":"tv","deviceId":"1","command":"InputTV"});
        let other = json!({"VolumeUp":{"command":"Louder"}});
        let mut d = draft(
            &h,
            Kind::Rf { slot: 2 },
            json!({"slot":2,"devices":{"1":{"screen_buttons":[original]},"2":other},"layers":{"custom":{"HA":"lamp"}}}),
        );
        let input = cmd(&h, "1", "InputTV");
        let tv = h.device("1").unwrap();
        assert!(d.visible(tv, &input));
        d.edit(&h, Action::Bind(input.clone())).unwrap();
        assert_eq!(d.source.path(true), "rf-mapping-save?slot=2");
        assert!(!d.visible(tv, &input));
        assert_eq!(d.group()["screen_buttons"], json!([]));
        assert!(d.edit(&h, Action::Toggle(input.clone())).is_err());
        assert!(d.edit(&h, Action::Bind(cmd(&h, "2", "Mute"))).is_err());
        assert!(d.edit(&h, Action::Start("2".into())).is_err());
        let mut saved = draft(&h, d.source.kind, d.map);
        saved.edit(&h, Action::Clear).unwrap();
        assert_eq!(saved.group()["screen_buttons"], json!([original]));
        assert_eq!(saved.map["devices"]["2"], other);
        assert_eq!(saved.map["layers"]["custom"]["HA"], "lamp");
        assert_eq!(
            tv.raw["commands"],
            demo::home().device("1").unwrap().raw["commands"]
        );
    }
    #[test]
    fn automatic_keys_never_duplicate_and_unmapped_choices_survive() {
        let h = demo::home();
        let mut d = draft(&h, Kind::Rf { slot: 2 }, json!({}));
        let tv = h.device("1").unwrap();
        let play = cmd(&h, "1", "Play");
        let hdmi = cmd(&h, "1", "InputHDMI1");
        d.edit(&h, Action::Toggle(hdmi.clone())).unwrap();
        assert!(!d.visible(tv, &hdmi));
        assert!(!d.visible(tv, &play));
        d.edit(&h, Action::Bind(cmd(&h, "1", "InputTV"))).unwrap();
        assert!(d.visible(tv, &play));
        assert!(!d.visible(tv, &hdmi));
        d.edit(&h, Action::Toggle(hdmi.clone())).unwrap();
        assert!(d.visible(tv, &hdmi));
        assert!(d.group()["screen_buttons"]
            .as_array()
            .unwrap()
            .iter()
            .all(|row| {
                tv.commands
                    .iter()
                    .all(|c| !matches_row(row, c) || d.hard_key(tv, c).is_none())
            }));
    }
    #[test]
    fn screenless_companion_uses_activity_keys_without_a_device_list() {
        let h = demo::home();
        let mut d = draft(&h, Kind::Rf { slot: 1 }, json!({"activities":{}}));
        assert_eq!(d.scope, Scope::Default);
        d.selected = "Ha2".into();
        d.edit(&h, Action::Start("2".into())).unwrap();
        assert_eq!(d.binding("Ha2")["activityId"], "2");
        assert!(d.binding("Ha3").is_null());
        assert!(d.edit(&h, Action::Toggle(cmd(&h, "1", "Play"))).is_err());
        assert!(d.map.get("devices").is_none());
    }
    #[test]
    fn unavailable_bridges_and_invalid_targets_cannot_replace_a_saved_rf_key() {
        let mut h = demo::home();
        h.devices.push(Device::from_row(json!({"id":"42","type":"plugin:harmony-matter","commands":[
            {"name":"Button1"},{"name":"Button2","keyCode":"PLUGIN:other:Button2"},{"name":"PowerOn"}
        ]})).unwrap());
        let mut d = draft(
            &h,
            Kind::Rf { slot: 1 },
            json!({"activities":{"-1":{"Ha2":{"deviceId":"42","command":"Button1"}}}}),
        );
        d.selected = "Ha2".into();
        let bridge = json!({"id":"harmony-matter","running":true,"enabled":true});
        for rows in [
            json!([]),
            json!([bridge, bridge]),
            json!([{"id":"harmony-matter","running":false,"enabled":true}]),
            json!([{"id":"harmony-matter","running":true,"enabled":false}]),
            json!([{"id":"harmony-matter","running":true,"enabled":true,"compatible":false}]),
        ] {
            d.plugins = Source::plugin_state(&json!({"plugins":rows})).unwrap();
            assert!(d.edit(&h, Action::Bind(cmd(&h, "42", "Button1"))).is_err());
            assert!(!d.dirty());
        }
        d.plugins = Source::plugin_state(&json!({"plugins":[bridge]})).unwrap();
        for invalid in ["Button2", "PowerOn"] {
            assert!(d.edit(&h, Action::Bind(cmd(&h, "42", invalid))).is_err());
            assert!(!d.dirty());
        }
        d.plugins = PluginState::default();
        d.selected = "Ha3".into();
        d.edit(&h, Action::Bind(cmd(&h, "1", "Menu"))).unwrap();
        assert_eq!(d.binding("Ha2")["command"], "Button1");
        assert_eq!(d.binding("Ha3")["command"], "Menu");
    }

    #[test]
    fn rf_slot_reuse_does_not_identify_a_new_handset_as_the_old_one() {
        let h = demo::home();
        let remote = &h.remotes.rf[0];
        let mut status =
            json!({"slots":[{"slot":1,"model":"companion","active":true,"rf_address":"01234567"}]});
        let before = Source::read(remote, &status).unwrap();
        status["slots"][0]["rf_address"] = json!("01234568");
        assert_ne!(before, Source::read(remote, &status).unwrap());
        status["slots"][0]["rf_address"] = json!("None");
        assert!(Source::read(remote, &status).is_err());
    }
    #[test]
    fn non_admin_cannot_prepare_any_write() {
        let mut h = demo::home();
        let mut d = draft(&h, Kind::Ps3, json!({}));
        h.admin = false;
        assert!(d.edit(&h, Action::Stop).is_err());
        assert!(!d.dirty());
    }
    #[test]
    fn incompatible_maps_and_wrong_slots_cannot_be_overwritten() {
        let h = demo::home();
        let mut d = draft(
            &h,
            Kind::Rf { slot: 2 },
            json!({"devices":{"1":{"screen_buttons":{}}}}),
        );
        assert!(d.edit(&h, Action::Bind(cmd(&h, "1", "Guide"))).is_err());
        assert!(!d.dirty());
        assert!(Draft::open(d.remote, d.source, json!({"slot":3}), &h).is_err());
    }
}
