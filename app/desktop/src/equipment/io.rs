use hng_core::hub::{
    plugins::{
        self as p,
        api::{self, Call, Method},
        Entry, OnHub,
    },
    remotes::{self as r, Kind, Remote, Remotes},
};
use serde_json::{json, Value};
use std::{
    sync::{Arc, Mutex},
    time::Duration,
};
pub type Result<T> = std::result::Result<T, String>;
const STALE: &str = "The Hub changed. Refresh and review the new list before continuing.";
const CHECK: &str = "Couldn’t confirm the change. Refresh before trying again.";
const MISSING: &str =
    "This Hub couldn’t provide its full inventory. Refresh and check your access.";
type Transport = dyn Fn(Call) -> Result<Value> + Send + Sync;

/// Supplement an authenticated inventory with the same Hub's available RAM.
/// Details are optional. Never infer availability from capacity or free pages.
pub fn supplement_memory<E>(
    hub: &mut OnHub,
    status: &Value,
    fetch: impl FnOnce() -> std::result::Result<Value, E>,
) -> std::result::Result<(), E> {
    use crate::mapper::Source;
    let Some(id) = Source::unit_id(status) else {
        return Ok(());
    };
    if status["auth_enabled"] != true || status["role"] != "admin" {
        return Ok(());
    }
    hub.resources.system(status);
    if hub.resources.needs_memory() {
        let system = fetch()?;
        // Older responses have no ID. The caller has already pinned the peer.
        if system.get("hub_id").is_none() || Source::unit_id(&system) == Some(id) {
            hub.resources.system(&system);
        }
    }
    Ok(())
}

#[derive(Clone)]
pub struct Link {
    pub demo: bool,
    send: Arc<Transport>,
    unit: Arc<std::sync::OnceLock<String>>,
}
impl Link {
    pub fn live(send: impl Fn(Call) -> Result<Value> + Send + Sync + 'static) -> Self {
        Self {
            demo: false,
            unit: Default::default(),
            send: Arc::new(send),
        }
    }
    pub fn setup(session: p::Session) -> Self {
        Self::live(move |call| {
            let legacy_list = call.path == "/api/plugins" && call.body.is_none();
            let answer = p::request(&session, call, api::read::<Value>);
            if legacy_list
                && matches!(
                    answer,
                    Err(p::PluginError::Hub(api::Problem::Refused {
                        status: 404,
                        ..
                    }))
                )
            {
                return Ok(json!({"plugins":[],"unsupported":true}));
            }
            answer.map_err(|e|match e{
                p::PluginError::Hub(api::Problem::Refused{status:409,..})=>"This item is busy or in use. Check devices, activity steps and button bindings first.",
                _=>"The Hub couldn’t complete the request. Check the connection and administrator sign-in."
            }.into())
        })
    }
    pub fn bound_to(self, id: Option<&str>) -> Self {
        // A Companion selection with no usable ID must not bind itself later.
        let _ = self.unit.set(id.unwrap_or_default().to_owned());
        self
    }
    pub(super) fn matches_unit(&self, unit: &str) -> bool {
        self.unit.get().is_none_or(|expected| expected == unit)
    }
    pub(super) fn pin_panel(&self) -> Result<Value> {
        let status = self.get("/api/status")?;
        let unit = crate::mapper::Source::unit_id(&status).ok_or(STALE)?;
        if self.unit.get_or_init(|| unit.to_owned()) != unit {
            return Err(STALE.into());
        }
        Ok(status)
    }
    pub fn call(&self, call: Call) -> Result<Value> {
        if matches!(call.method, Method::Post) && call.path != "/api/remote-mapping-save" {
            // The map editor checks its original snapshot immediately before its POST.
            if !self.demo {
                let expected = self.unit.get().ok_or(STALE)?;
                let latest = self.get("/api/status")?;
                if !crate::mapper::Source::admin_for(&latest, expected) {
                    return Err(STALE.into());
                }
            }
        }
        let response = (self.send)(call)?;
        if !response.is_object() || response["ok"] == false || response["success"] == false {
            return Err(CHECK.into());
        }
        Ok(response)
    }
    fn remote(&self, call: r::api::Call) -> Result<Value> {
        self.call(Call {
            method: if call.body.is_some() {
                Method::Post
            } else {
                Method::Get
            },
            path: call.path,
            body: call.body,
            timeout: call.timeout,
        })
    }
    pub fn get(&self, path: &'static str) -> Result<Value> {
        self.call(Call {
            method: Method::Get,
            path,
            body: None,
            timeout: api::TIMEOUT,
        })
    }
    pub fn write(&self, path: &'static str, body: Value) -> Result<Value> {
        let path = match path {
            "device-save" => "/api/device-save",
            "device-delete" => "/api/device-delete",
            "commands-batch" => "/api/commands-batch",
            _ => return Err(CHECK.into()),
        };
        self.call(Call {
            method: Method::Post,
            path,
            body: Some(body.to_string()),
            timeout: api::TIMEOUT,
        })
    }
    fn installed(&self) -> Result<OnHub> {
        let result = self.call(api::on_hub())?;
        if result["unsupported"] == true {
            return Err(MISSING.into());
        }
        OnHub::inventory(&result).map_err(|_| MISSING.into())
    }
    pub fn catalog(&self) -> Result<Catalog> {
        // Write preflights check fresh storage. Optional diagnostics never
        // delay a confirmation or participate in equality checks.
        self.catalog_for(None)
    }

    pub(super) fn catalog_for(&self, status: Option<&Value>) -> Result<Catalog> {
        let mut installed = self.installed()?;
        let raw = self.call(api::marketplace()).ok();
        if let Some(market) = &raw {
            installed.resources.market(market);
        }
        if let Some(status) = status.filter(|_| !self.demo) {
            let unit = crate::mapper::Source::unit_id(status).ok_or(STALE)?;
            if self.unit.get().map(String::as_str) != Some(unit) {
                return Err(STALE.into());
            }
            supplement_memory(&mut installed, status, || -> Result<Value> {
                Ok(self.get("/api/system-info").unwrap_or(Value::Null))
            })?;
        }
        let offers = raw.and_then(|v| api::read_marketplace(200, v.to_string().as_bytes()).ok());
        let offline = offers.is_none();
        let entries = p::release_library(offers.unwrap_or_default(), &installed);
        Ok(Catalog {
            installed,
            entries,
            offline,
        })
    }
    pub fn plugins(&self, entry: &Entry, remove: bool) -> Result<()> {
        let id = entry.id();
        if entry.protected_apple_tv() || entry.kind().is_none() {
            return Err(STALE.into());
        }
        let current = self.catalog()?;
        if current.installed.update_pending(id)
            || current.entries.iter().filter(|e| e.id() == id).count() != 1
            || !current.entries.contains(entry)
            || current
                .installed
                .plugins
                .iter()
                .filter(|p| p.id == id)
                .count()
                != usize::from(entry.installed.is_some())
        {
            return Err(STALE.into());
        }
        if remove {
            if entry.installed.is_none() {
                return Err(STALE.into());
            }
            if inventory(self)?.iter().any(|row| uses(row, id)) {
                return Err("Remove or migrate devices using this plugin first.".into());
            }
            if id == p::PS3_BD_REMOTE_ID {
                let hands = self.remotes()?;
                if hands.bt.is_none() || hands.list.ps3.is_some() || hands.list.ps3_pairing {
                    return Err(
                        "Check Bluetooth and unpair the PS3 remote before removing this plugin."
                            .into(),
                    );
                }
            }
            self.call(api::remove(id))?;
            if self.installed()?.plugins.iter().any(|p| p.id == id) {
                return Err(CHECK.into());
            }
        } else {
            let offer = entry
                .offer
                .as_ref()
                .filter(|_| entry.can_install())
                .ok_or(STALE)?;
            current
                .installed
                .check_space(offer)
                .map_err(|_| "There isn’t enough free space on this Hub.")?;
            api::check_install_ack(&self.call(api::install(offer))?).map_err(|_| CHECK)?;
            if !self.installed()?.verified_after(offer, &current.installed) {
                return Err(CHECK.into());
            }
        }
        Ok(())
    }
    pub fn activate(&self, expected: p::BundledAction) -> Result<()> {
        let id = p::PS3_BD_REMOTE_ID;
        if self.installed()?.bundled_action(id) != Some(expected) {
            return Err(STALE.into());
        }
        self.call(api::activate_bundled(id, expected))?;
        if !self.installed()?.active(id) {
            return Err(CHECK.into());
        }
        Ok(())
    }
    pub fn delete(&self, row: &Value) -> Result<()> {
        let key = id(row)?;
        if !inventory(self)?.contains(row) {
            return Err(STALE.into());
        }
        self.write("device-delete", json!({"deviceId":key}))?;
        if inventory(self)?
            .iter()
            .any(|v| id(v).ok().as_ref() == Some(&key))
        {
            return Err(CHECK.into());
        }
        Ok(())
    }
    pub fn remotes(&self) -> Result<Hands> {
        let rf = self.remote(r::api::rf_status()).ok();
        let bt = self.remote(r::api::bt_status()).ok();
        if rf.is_none() && bt.is_none() {
            return Err(MISSING.into());
        }
        let mut list = Remotes::default();
        if let Some(ref v) = rf {
            list.apply_rf_status(v)
        }
        if let Some(ref v) = bt {
            list.apply_bt_status(v)
        }
        Ok(Hands { list, rf, bt })
    }
    pub fn unpair(&self, handset: &Remote, identity: &str) -> Result<()> {
        let now = self.remotes()?;
        if now.identity(handset).as_deref() != Some(identity)
            || now
                .list
                .get(&handset.id)
                .is_none_or(|r| r.kind != handset.kind || r.model != handset.model)
        {
            return Err(STALE.into());
        }
        self.remote(r::api::unpair(handset))?;
        for _ in 0..5 {
            let after = self.remotes()?;
            let absent = match handset.kind {
                Kind::Rf { slot } => after
                    .rf
                    .as_ref()
                    .and_then(|s| slot_row(s, slot))
                    .is_some_and(|s| s["active"] == false),
                Kind::Ps3 => after.bt.as_ref().is_some_and(|b| {
                    b["running"] != false && b.get("backend").is_some() && after.list.ps3.is_none()
                }),
                Kind::Bluetooth => false,
            };
            if absent {
                return Ok(());
            }
            std::thread::sleep(Duration::from_millis(350));
        }
        Err(CHECK.into())
    }
    pub fn pair(&self, sony: bool) -> Result<()> {
        let now = self.remotes()?;
        let slot = if sony {
            if now.bt.is_none() || now.list.ps3.is_some() || now.list.ps3_pairing {
                return Err(STALE.into());
            }
            if !now.list.ps3_supported && !self.installed()?.active(p::PS3_BD_REMOTE_ID) {
                return Err("Enable the PS3 remote plugin before pairing.".into());
            }
            self.remote(r::api::pair_ps3())?;
            None
        } else {
            let slot = r::available_slot(now.rf.as_ref().ok_or(MISSING)?).map_err(|_| {
                "No free radio slot or the Hub is busy. Refresh and check the remote list."
            })?;
            if self.remote(r::api::pair_rf(slot).ok_or(STALE)?)?["status"] != "pairing_started" {
                return Err(CHECK.into());
            }
            Some(slot)
        };
        for _ in 0..if sony { 16 } else { 34 } {
            if !self.demo {
                std::thread::sleep(Duration::from_secs(1))
            }
            let found = if let Some(slot) = slot {
                let rf = self.remote(r::api::rf_status())?;
                slot_row(&rf, slot).is_some_and(|row| row["active"] == true)
            } else {
                let mut list = Remotes::default();
                list.apply_bt_status(&self.remote(r::api::bt_status())?);
                list.ps3.is_some()
            };
            if found {
                return Ok(());
            }
        }
        Err("Couldn’t verify pairing. Refresh and retry with the remote close to the Hub.".into())
    }
}
pub struct Catalog {
    pub installed: OnHub,
    pub entries: Vec<Entry>,
    pub offline: bool,
}
pub struct Hands {
    pub list: Remotes,
    pub rf: Option<Value>,
    pub bt: Option<Value>,
}
fn slot_row(status: &Value, slot: u8) -> Option<&Value> {
    status["slots"]
        .as_array()?
        .iter()
        .find(|s| s["slot"] == slot)
}
impl Hands {
    pub fn identity(&self, r: &Remote) -> Option<String> {
        let id = match r.kind {
            Kind::Rf { slot } => {
                let row = slot_row(self.rf.as_ref()?, slot)?;
                row["remote_id"]
                    .as_str()
                    .filter(|v| !v.is_empty())
                    .or_else(|| row["rf_address"].as_str())
                    .or_else(|| row["address"].as_str())?
            }
            Kind::Ps3 => self.bt.as_ref()?["bd_remote"]["addr"].as_str()?,
            Kind::Bluetooth => return None,
        };
        (!matches!(id, "" | "None" | "00000000" | "00:00:00:00:00:00")).then(|| id.to_owned())
    }
}
pub fn id(v: &Value) -> Result<String> {
    match &v["id"] {
        Value::String(s) if !s.is_empty() && !s.contains(char::is_control) => Ok(s.clone()),
        Value::Number(n) if n.is_u64() => Ok(n.to_string()),
        _ => Err(MISSING.into()),
    }
}
pub fn inventory(link: &Link) -> Result<Vec<Value>> {
    let rows = link.get("/api/inventory")?["devices"].take();
    let Value::Array(rows) = rows else {
        return Err(MISSING.into());
    };
    let mut ids = std::collections::HashSet::new();
    for d in &rows {
        if !ids.insert(id(d)?) || !d["name"].is_string() {
            return Err(MISSING.into());
        }
    }
    Ok(rows)
}
pub fn uses(v: &Value, key: &str) -> bool {
    v["plugin"] == key
        || v["type"] == format!("plugin:{key}")
        || v["plugins"].get(key).is_some()
        || ["commands", "transports"].iter().any(|k| {
            v[k].as_array()
                .is_some_and(|rows| rows.iter().any(|c| c["plugin"] == key))
        })
}

// Deterministic, local-only transport, isolated from real sessions and the public archive.
impl Link {
    pub fn preview(rows: Vec<Value>, active: Vec<String>) -> Self {
        let mut slots = Vec::new();
        for slot in 1..=6 {
            slots.push(json!({"slot":slot,"model":if slot==1{"companion"}else{"elite"},"active":slot<=2,"rf_address":format!("{slot:08X}"),"battery":{"percent":84},"sw_version":"4.0.2"}));
        }
        let mut plugins = vec![];
        for key in active {
            if let Some(item) = sample(&key) {
                plugins.push(item)
            }
        }
        let demo = Mutex::new((rows, slots, plugins, true, 100u64, json!({"activities":{}})));
        Self {
            demo: true,
            unit: Default::default(),
            send: Arc::new(move |call| {
                let mut demo = demo.lock().unwrap();
                let (rows, slots, plugins, paired, next, mapping) = &mut *demo;
                let mut body: Value =
                    serde_json::from_str(call.body.as_deref().unwrap_or("{}")).unwrap();
                match call.path {
                    "/api/status" => {
                        return Ok(
                            json!({"hub_name":"Simulated Hub","hub_id":"demo","role":"admin"}),
                        )
                    }
                    "/api/activities" => {
                        return Ok(
                            json!({"activities":crate::demo_home::home().activities.iter().map(|a|&a.raw).collect::<Vec<_>>()}),
                        )
                    }
                    "/api/remote-mapping" => return Ok(mapping.clone()),
                    "/api/remote-mapping-save" => *mapping = body,
                    "/api/plugins/pair" => {
                        return Ok(if body["action"] == "start" {
                            json!({"ok":true,"stage":"pin"})
                        } else {
                            json!({"ok":true,"stage":"done"})
                        })
                    }
                    "/api/devices" | "/api/inventory" => return Ok(json!({"devices":rows})),
                    "/api/plugins" => {
                        return Ok(json!({"plugins":plugins,"bundled":[p::PS3_BD_REMOTE_ID]}))
                    }
                    "/api/plugins/marketplace" => {
                        return Ok(
                            json!({"marketplace":[{"id":"roku-ecp","name":"Roku","version":"1.0.0","description":"Control Roku TVs and players on your Wi-Fi network.","download_url":"https://example.invalid/roku","sha256":"a".repeat(64)}]}),
                        )
                    }
                    "/api/plugins/uninstall" => plugins.retain(|e| e["id"] != body["id"]),
                    "/api/plugins/install" => {
                        let key = if body["bundled"].is_string() {
                            p::PS3_BD_REMOTE_ID
                        } else if body["url"] == "https://example.invalid/roku" {
                            "roku-ecp"
                        } else {
                            "apple-tv"
                        };
                        plugins.push(sample(key).ok_or(CHECK)?)
                    }
                    "/api/device-delete" => {
                        if matches!(body["deviceId"].as_str(), Some("1" | "2" | "3" | "4")) {
                            return Err("This device belongs to a demo activity. Remove that reference first.".into());
                        }
                        rows.retain(|r| r["id"] != body["deviceId"]);
                    }
                    "/api/device-save" if body["deviceId"].is_string() => {
                        let row = rows
                            .iter_mut()
                            .find(|v| v["id"] == body["deviceId"])
                            .ok_or(CHECK)?;
                        for (key, value) in body.as_object().ok_or(CHECK)? {
                            if key != "deviceId" && key != "expectedPairHost" {
                                row[key] = value.clone()
                            }
                        }
                        return Ok(json!({"deviceId":row["id"],"ok":true}));
                    }
                    "/api/device-save" | "/ir/new-device" => {
                        *next += 1;
                        body["id"] = json!(next.to_string());
                        if let Some(s) = body["commands"].as_str() {
                            body["commands"] = serde_json::from_str(s).map_err(|_| CHECK)?;
                        }
                        if body["plugin"] == "apple-tv" {
                            if let Some(config) = body["config"].as_str() {
                                body["config"] = serde_json::from_str(config).map_err(|_| CHECK)?
                            }
                        } else {
                            body.as_object_mut().ok_or(CHECK)?.remove("config");
                        }
                        rows.push(body);
                        return Ok(json!({"deviceId":next.to_string(),"ok":true}));
                    }
                    "/api/commands-batch" => {
                        let row = rows
                            .iter_mut()
                            .find(|r| r["id"] == body["deviceId"])
                            .ok_or(CHECK)?;
                        let batch = body["commands"].as_array().ok_or(CHECK)?;
                        row["commands"]
                            .as_array_mut()
                            .ok_or(CHECK)?
                            .extend(batch.clone());
                        return Ok(json!({"count":batch.len()}));
                    }
                    "/api/rf/status" => {
                        return Ok(
                            json!({"ok":true,"running":true,"ota":{"in_progress":false},"slots":slots,"pairing_active":false}),
                        )
                    }
                    "/api/bt-status" => {
                        return Ok(
                            json!({"running":true,"backend":"btstack","bd_remote":{"scoped_mapping":true,"addr":if *paired{"02:00:00:00:00:01"}else{""},"pairing":false}}),
                        )
                    }
                    "/api/bt-bd-remote" => *paired = body["action"] == "pair",
                    "/api/rf/unpair" => {
                        slots
                            .iter_mut()
                            .find(|s| s["slot"] == body["slot"])
                            .ok_or(CHECK)?["active"] = json!(false)
                    }
                    path if path.starts_with("/api/rf/pair?slot=") => {
                        let n = path
                            .split('=')
                            .next_back()
                            .and_then(|v| v.parse::<usize>().ok())
                            .ok_or(CHECK)?;
                        let row = slots.get_mut(n - 1).ok_or(CHECK)?;
                        row["active"] = json!(true);
                        row["model"] = json!("smart_control");
                        return Ok(json!({"status":"pairing_started"}));
                    }
                    _ => return Err("Unavailable in the demo.".into()),
                }
                Ok(json!({"ok":true}))
            }),
        }
    }
}
fn sample(key: &str) -> Option<Value> {
    let mut apple: Value =
        serde_json::from_str(include_str!("../../assets/apple-tv-preview.json")).ok()?;
    apple["kind"] = json!("device");
    apple["fork_source"] = json!(true);
    Some(match key {
        "apple-tv" => {
            json!({"id":key,"version":"1.1.0","name":"Apple TV","enabled":true,"running":true,"manifest":apple,"device_definition":apple["device_definition"]})
        }
        p::PS3_BD_REMOTE_ID => {
            let m: Value = serde_json::from_str(include_str!(
                "../../../../plugins/ps3-bd-remote/manifest.json"
            ))
            .ok()?;
            json!({"id":key,"version":m["version"],"name":"PS3 Blu-ray remote","enabled":true,"running":true,"manifest":m})
        }
        "roku-ecp" => {
            json!({"id":key,"version":"1.0.0","name":"Roku","enabled":true,"running":true,"manifest":{"kind":"device"},"device_definition":{"display_name":"Roku","config_fields":[{"key":"host","label":"Roku address"}],"default_commands":[{"name":"Play","raw":"Play"}]}})
        }
        _ => return None,
    })
}
