//! One Apple TV in the remote browser. Keep the original device id so activity
//! steps, remote maps and other devices can keep referring to it.
use super::{AppleTvTarget, Call, DeviceDefinition, Method, Problem, TIMEOUT};
use serde_json::{json, Map, Value};

pub fn devices() -> Call {
    Call {
        method: Method::Get,
        path: "/api/devices",
        body: None,
        timeout: TIMEOUT,
    }
}

#[derive(Clone, PartialEq, Eq)]
pub struct Inventory(Vec<Value>);

#[derive(Clone, PartialEq, Eq)]
pub enum Choice {
    Combine(String),
    Use(String),
    Finish(String),
    New,
}

fn text<'a>(d: &'a Value, key: &str) -> &'a str {
    d[key].as_str().unwrap_or_default()
}

fn visible(d: &Value) -> bool {
    d["hideOnRemote"] != true && d["hideInDevicesTab"] != true
}

fn infrared(d: &Value) -> bool {
    let model = text(d, "model").to_ascii_lowercase();
    let name = text(d, "name").to_ascii_lowercase();
    let maker = text(d, "manufacturer");
    visible(d)
        && text(d, "type").eq_ignore_ascii_case("IR")
        && text(d, "plugin").is_empty()
        && d["plugins"].is_null()
        && (maker.eq_ignore_ascii_case("Apple")
            || maker.eq_ignore_ascii_case("Apple Inc.")
            || maker.is_empty())
        && (model.contains("apple tv")
            || name.contains("apple tv")
            || (!maker.is_empty() && model.contains("tv")))
        && d["commands"].is_array()
}

fn network(d: &Value) -> bool {
    d["plugin"] == "apple-tv"
        || d["type"] == "plugin:apple-tv"
        || d["plugins"]["apple-tv"].is_object()
}

fn endpoint(d: &Value) -> Option<AppleTvTarget> {
    let cfg = &d["config"];
    let port = match &cfg["port"] {
        Value::Null => String::new(),
        Value::String(s) => s.clone(),
        v => v.to_string(),
    };
    AppleTvTarget::parse(text(cfg, "host"), &port).ok()
}

pub fn read(status: u16, bytes: &[u8]) -> Result<Inventory, Problem> {
    #[derive(serde::Deserialize)]
    struct Response {
        devices: Vec<Value>,
    }
    let mut result = Vec::new();
    let mut ids = std::collections::HashSet::new();
    for mut d in crate::api::read::<Response>(status, bytes)?.devices {
        let id = match &d["id"] {
            Value::String(s) => s.clone(),
            v if v.is_u64() => v.to_string(),
            _ => String::new(),
        };
        if id.trim().is_empty() || id.len() >= 32 || !ids.insert(id.clone()) {
            return Err(Problem::BadAnswer("Missing or duplicate device id".into()));
        }
        if network(&d) || infrared(&d) {
            d["id"] = json!(id);
            result.push(d);
        }
    }
    Ok(Inventory(result))
}

impl Inventory {
    fn find(&self, id: &str) -> Option<&Value> {
        self.0.iter().find(|d| d["id"] == id)
    }

    pub fn name(&self, id: &str) -> &str {
        self.find(id).map(|d| text(d, "name")).unwrap_or_default()
    }

    pub fn saved(&self) -> impl Iterator<Item = (&str, AppleTvTarget)> {
        self.0
            .iter()
            .filter(|d| network(d) && visible(d))
            .filter_map(|d| Some((text(d, "name"), endpoint(d)?)))
    }

    // A saved host is a single pairing identity, even if the optional port changed.
    fn matching(&self, target: &AppleTvTarget) -> impl Iterator<Item = &Value> {
        let host = target.host.clone();
        self.0.iter().filter(move |d| {
            network(d)
                && [&d["config"], &d["plugins"]["apple-tv"]]
                    .iter()
                    .any(|cfg| text(cfg, "host").eq_ignore_ascii_case(&host))
        })
    }

    pub fn choices(&self, target: &AppleTvTarget) -> Result<Vec<Choice>, &'static str> {
        let matches: Vec<_> = self.matching(target).collect();
        let visible: Vec<_> = matches.iter().copied().filter(|d| visible(d)).collect();
        if visible.is_empty() && !matches.is_empty() {
            return Err(
                "This Apple TV is hidden. Check its visibility in the Hub before continuing.",
            );
        }
        if visible.len() == 2
            && visible
                .iter()
                .all(|d| endpoint(d).as_ref() == Some(target) && d["plugin"] == "apple-tv")
            && visible.iter().filter(|d| d["type"] == "Combined").count() == 1
        {
            let combined = visible.iter().find(|d| d["type"] == "Combined").unwrap();
            if combined_apple_tv(combined) {
                return Ok(vec![Choice::Finish(text(combined, "id").into())]);
            }
        }
        if visible.len() > 1 {
            return Err("More than one network device uses this address. Check the Hub’s devices before continuing.");
        }
        let mut choices = Vec::new();
        if let Some(existing) = visible.first() {
            if !endpoint(existing)
                .is_some_and(|t| t.port == target.port && t.host.eq_ignore_ascii_case(&target.host))
                || existing["plugin"] != "apple-tv"
            {
                return Err("An existing device uses this address with different settings. Check its Companion port and address.");
            }
            if existing["type"] == "Combined" {
                return Ok(vec![Choice::Use(text(existing, "id").into())]);
            }
        }
        for d in self.0.iter().filter(|d| infrared(d)) {
            choices.push(Choice::Combine(text(d, "id").into()));
        }
        choices.push(
            visible
                .first()
                .map(|d| Choice::Use(text(d, "id").into()))
                .unwrap_or(Choice::New),
        );
        Ok(choices)
    }
}

fn combined_apple_tv(d: &Value) -> bool {
    d["type"] == "Combined"
        && d["transports"]
            .as_array()
            .is_some_and(|ts| ts.iter().any(|t| t == "ir") && ts.iter().any(|t| t == "plugin"))
        && d["commands"].as_array().is_some_and(|cmds| {
            cmds.iter().any(|c| {
                c["transport"] == "plugin" && text(c, "keyCode").starts_with("PLUGIN:apple-tv:")
            })
        })
}

fn update(body: Value) -> Call {
    Call {
        method: Method::Post,
        path: "/api/device-save",
        body: Some(body.to_string()),
        timeout: TIMEOUT,
    }
}

// Keep each original command's name and id, including learned keys. Matching
// network commands take over with the IR code retained as an alternative.
fn combine(ir: &Value, def: &DeviceDefinition, cfg: &Value) -> Result<Call, &'static str> {
    let mut commands = Vec::new();
    let mut names = std::collections::HashSet::new();
    let defaults = &def.default_commands;
    if defaults.is_empty()
        || defaults.iter().any(|c| {
            !text(c, "keyCode").starts_with("PLUGIN:apple-tv:") || text(c, "name").is_empty()
        })
    {
        return Err("Check the installed Apple TV plugin’s commands before combining devices.");
    }
    for c in ir["commands"]
        .as_array()
        .ok_or("Could not read the infrared commands.")?
    {
        let name = text(c, "name");
        if name.is_empty() || !names.insert(name) {
            return Err("Fix the missing or duplicate infrared command names in the Hub first.");
        }
        let mut cmd = c.clone();
        let equivalent = match name {
            "Up" => "DirectionUp",
            "Down" => "DirectionDown",
            "Left" => "DirectionLeft",
            "Right" => "DirectionRight",
            "OK" | "Enter" => "Select",
            "Exit" => "Back",
            other => other,
        };
        if let Some(net) = defaults.iter().find(|p| p["name"] == equivalent) {
            let code = [text(c, "keyCode"), text(c, "raw")]
                .into_iter()
                .find(|v| !v.is_empty());
            if let Some(code) = code {
                cmd["irKeyCode"] = json!(code);
            }
            cmd["transport"] = json!("plugin");
            cmd["plugin"] = json!("apple-tv");
            cmd["keyCode"] = net["keyCode"].clone();
            cmd["raw"] = net["keyCode"].clone();
        } else {
            cmd["transport"] = json!("ir");
        }
        commands.push(cmd);
    }
    for c in defaults {
        if names.insert(text(c, "name")) {
            commands.push(
                json!({"name":c["name"],"keyCode":c["keyCode"],"raw":c["keyCode"],
                "transport":"plugin","plugin":"apple-tv"}),
            );
        }
    }
    Ok(update(
        json!({"deviceId":ir["id"],"type":"Combined","transports":["ir","plugin"],
        "plugin":"apple-tv","config":cfg,"plugins":{"apple-tv":cfg},"commands":commands}),
    ))
}

pub struct Plan {
    pub name: String,
    pub write: Option<Call>,
    pub id: Option<String>,
    target: AppleTvTarget,
    combined: bool,
    duplicate: Option<Value>,
}

impl Inventory {
    pub fn plan(
        &self,
        target: &AppleTvTarget,
        choice: &Choice,
        def: &DeviceDefinition,
        name: &str,
        config: &Map<String, Value>,
    ) -> Result<Plan, &'static str> {
        if !self.choices(target)?.contains(choice) {
            return Err("Choose an Apple TV again.");
        }
        let mut plan = Plan {
            name: name.into(),
            write: None,
            id: None,
            target: target.clone(),
            combined: false,
            duplicate: None,
        };
        let mut cfg = Value::Object(config.clone());
        cfg.as_object_mut().unwrap().remove("pin");
        cfg["host"] = json!(target.host);
        cfg["port"] = json!(target.port);
        match choice {
            Choice::New => {
                plan.write = Some(super::save_device(
                    "apple-tv",
                    def,
                    name,
                    cfg.as_object().unwrap(),
                ));
            }
            Choice::Use(id) | Choice::Combine(id) | Choice::Finish(id) => {
                let d = self.find(id).ok_or("The selected Apple TV is missing.")?;
                plan.name = self.name(id).into();
                plan.id = Some(id.clone());
                plan.combined = !matches!(choice, Choice::Use(_));
                if plan.combined {
                    plan.duplicate = self
                        .matching(target)
                        .find(|v| visible(v) && v["id"] != *id)
                        .cloned();
                }
                if matches!(choice, Choice::Combine(_)) {
                    if let Some(net) = &plan.duplicate {
                        // Use this plugin's existing configuration, including its Wake-on-LAN address.
                        cfg = net["config"].clone();
                    }
                    plan.write = Some(combine(d, def, &cfg)?);
                }
            }
        }
        Ok(plan)
    }
}

impl Plan {
    /// Recheck the snapshot before writing and verify both writes independently.
    /// A lost reply never authorizes hiding a device or a blind retry.
    pub fn execute<E>(
        &self,
        before: &Inventory,
        mut load: impl FnMut() -> Result<Inventory, E>,
        mut write: impl FnMut(Call) -> Result<String, E>,
        apple_problem: impl Fn(&'static str) -> E + Copy,
    ) -> Result<String, E> {
        let mut now = load()?;
        if before != &now {
            return Err(apple_problem(
                "The Hub’s device list changed. Refresh it and choose again.",
            ));
        }
        let id = if let Some(call) = &self.write {
            let saved = write(call.clone())?;
            now = load()?;
            saved
        } else {
            self.id
                .clone()
                .ok_or_else(|| apple_problem("Choose a device."))?
        };
        if let Some(hide) = self.verify(&now, &id).map_err(apple_problem)? {
            let partial = || {
                apple_problem("The combined device is saved. Refresh the list to finish hiding the separate network entry.")
            };
            let hidden = write(hide).map_err(|_| partial())?;
            if self.duplicate_id() != Some(hidden.as_str()) {
                return Err(partial());
            }
            if self
                .verify(&load().map_err(|_| partial())?, &id)
                .map_err(|_| partial())?
                .is_some()
            {
                return Err(partial());
            }
        }
        Ok(id)
    }

    pub fn duplicate_id(&self) -> Option<&str> {
        self.duplicate.as_ref().map(|d| text(d, "id"))
    }

    // Only hide the older network row once the combined device is usable.
    // Its id stays valid for activities or maps already referring to it.
    pub fn verify(&self, now: &Inventory, id: &str) -> Result<Option<Call>, &'static str> {
        let failed = "Could not confirm the saved Apple TV. Refresh devices before trying again.";
        let d = now.find(id).ok_or(failed)?;
        if self.id.as_deref().is_some_and(|expected| expected != id)
            || !visible(d)
            || d["plugin"] != "apple-tv"
            || d["name"] != self.name
            || !endpoint(d).is_some_and(|t| {
                t.port == self.target.port && t.host.eq_ignore_ascii_case(&self.target.host)
            })
            || (self.combined && !combined_apple_tv(d))
        {
            return Err(failed);
        }
        if let Some(call) = &self.write {
            if self.combined {
                let expected: Value =
                    serde_json::from_str(call.body.as_deref().unwrap_or("")).map_err(|_| failed)?;
                let saved = d["commands"].as_array().ok_or(failed)?;
                for c in expected["commands"].as_array().ok_or(failed)? {
                    if !saved.iter().any(|s| {
                        s["name"] == c["name"]
                            && s["transport"] == c["transport"]
                            && s["keyCode"] == c["keyCode"]
                            && s["irKeyCode"] == c["irKeyCode"]
                            && (c["id"].is_null() || c["id"] == s["id"])
                    }) {
                        return Err(failed);
                    }
                }
            }
        }
        if let Some(old) = &self.duplicate {
            let net = now.find(text(old, "id")).ok_or(failed)?;
            if net == old {
                return Ok(Some(update(
                    json!({"deviceId":net["id"],"plugin":"apple-tv",
                    "expectedPairHost":net["config"]["host"],"hideOnRemote":true,"hideInDevicesTab":true}),
                )));
            }
            if net["plugin"] != "apple-tv"
                || net["commands"] != old["commands"]
                || net["hideOnRemote"] != true
                || net["hideInDevicesTab"] != true
                || endpoint(net) != endpoint(old)
            {
                return Err("The network device changed. Check the device list before hiding it.");
            }
        }
        Ok(None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tv() -> AppleTvTarget {
        AppleTvTarget::parse("tv.local", "49153").unwrap()
    }
    fn ir() -> Value {
        json!({"id":3,"type":"IR","name":"Den","manufacturer":"Apple","model":"Apple TV 4K",
            "commands":[{"name":"Home","id":"abc","keyCode":"IR123","port":2,"repeats":3},
                {"name":"Custom","id":"learned","keyCode":"456"},{"name":"Up","keyCode":"789"}]})
    }
    fn net() -> Value {
        json!({"id":"8","name":"Wi-Fi TV","plugin":"apple-tv","type":"plugin:apple-tv",
            "config":{"host":"tv.local","port":49153,"mac":"02:00:00:00:00:01"}})
    }
    fn list(devices: Vec<Value>) -> Inventory {
        read(200, json!({"devices":devices}).to_string().as_bytes()).unwrap()
    }
    fn definition() -> DeviceDefinition {
        DeviceDefinition {
            default_commands: ["Home", "DirectionUp", "AppSwitcher"]
                .iter()
                .map(|c| {
                    json!(
                {"name":c,"keyCode":format!("PLUGIN:apple-tv:{c}")})
                })
                .collect(),
            ..Default::default()
        }
    }
    fn plan(inv: &Inventory, choice: Choice) -> Plan {
        inv.plan(&tv(), &choice, &definition(), "New TV", &Map::new())
            .unwrap()
    }
    fn request(plan: &Plan) -> Value {
        serde_json::from_str(plan.write.as_ref().unwrap().body.as_deref().unwrap()).unwrap()
    }
    fn combined(plan: &Plan) -> Value {
        let mut d = request(plan);
        d["id"] = json!("3");
        d["name"] = json!("Den");
        d
    }

    #[test]
    fn ir_identity_learned_keys_and_command_ids_are_preserved() {
        let inv = list(vec![ir()]);
        let choices = inv.choices(&tv()).unwrap();
        assert!(matches!(choices.as_slice(),[Choice::Combine(id),Choice::New] if id=="3"));
        let merge = plan(&inv, choices[0].clone());
        assert_eq!(merge.name, "Den");
        assert_eq!(merge.write.as_ref().unwrap().path, "/api/device-save");
        let d = request(&merge);
        assert_eq!(d["deviceId"], "3");
        assert!(d.get("name").is_none());
        assert_eq!(d["plugins"]["apple-tv"]["port"], 49153);
        let c = &d["commands"];
        assert_eq!(c[0]["id"], "abc");
        assert_eq!(c[0]["irKeyCode"], "IR123");
        assert_eq!(c[0]["port"], 2);
        assert_eq!(c[0]["repeats"], 3);
        assert_eq!(c[1]["transport"], "ir");
        assert_eq!(c[1]["id"], "learned");
        assert_eq!(c[2]["keyCode"], "PLUGIN:apple-tv:DirectionUp");
        assert_eq!(
            c.as_array()
                .unwrap()
                .iter()
                .filter(|c| c["name"] == "Home")
                .count(),
            1
        );
        assert!(merge
            .verify(&list(vec![combined(&merge)]), "3")
            .unwrap()
            .is_none());
        assert_eq!(
            plan(&inv, Choice::New).write.unwrap().path,
            "/ir/new-device"
        );
    }

    #[test]
    fn existing_pairing_is_reused_and_only_hidden_after_verified_save() {
        let inv = list(vec![ir(), net()]);
        assert!(matches!(
            inv.choices(&tv()).unwrap().as_slice(),
            [Choice::Combine(_), Choice::Use(_)]
        ));
        assert!(plan(&inv, Choice::Use("8".into())).write.is_none());
        let merge = plan(&inv, Choice::Combine("3".into()));
        assert_eq!(request(&merge)["config"], net()["config"]);
        assert!(merge.verify(&inv, "3").is_err());
        let saved = combined(&merge);
        let mut missing = saved.clone();
        missing["commands"][0]["id"] = json!("changed");
        assert!(merge.verify(&list(vec![missing, net()]), "3").is_err());
        let mut moved = net();
        moved["config"]["host"] = json!("other.local");
        assert!(merge
            .verify(&list(vec![saved.clone(), moved]), "3")
            .is_err());
        let partial = list(vec![saved.clone(), net()]);
        let hide = merge.verify(&partial, "3").unwrap().unwrap();
        let body: Value = serde_json::from_str(&hide.body.unwrap()).unwrap();
        assert_eq!(body["deviceId"], "8");
        assert_eq!(body["expectedPairHost"], "tv.local");
        assert_eq!(body["hideOnRemote"], true);
        assert!(body.get("commands").is_none());
        let retry = plan(&partial, Choice::Finish("3".into()));
        assert!(retry.write.is_none());
        assert!(retry.verify(&partial, "3").unwrap().is_some());
        let mut old = net();
        old["hideOnRemote"] = json!(true);
        old["hideInDevicesTab"] = json!(true);
        let done = list(vec![saved, old]);
        assert!(merge.verify(&done, "3").unwrap().is_none());
        assert!(matches!(done.choices(&tv()).unwrap().as_slice(),[Choice::Use(id)] if id=="3"));
    }

    #[test]
    fn stale_and_interrupted_writes_never_hide_the_wrong_device() {
        let before = list(vec![ir(), net()]);
        let save = plan(&before, Choice::Combine("3".into()));
        let partial = list(vec![combined(&save), net()]);
        let stale = save.execute(
            &before,
            || Ok(partial.clone()),
            |_| panic!("stale write"),
            |s| s,
        );
        assert!(stale.is_err());
        let mut snapshots = [before.clone(), partial.clone()].into_iter();
        let mut writes = 0;
        let interrupted = save.execute(
            &before,
            || Ok(snapshots.next().unwrap()),
            |_| {
                writes += 1;
                if writes == 1 {
                    Ok("3".into())
                } else {
                    Err("lost response")
                }
            },
            |s| s,
        );
        assert_eq!(writes, 2);
        assert!(interrupted.unwrap_err().contains("Refresh"));
        let retry = plan(&partial, Choice::Finish("3".into()));
        let mut hidden = net();
        hidden["hideOnRemote"] = json!(true);
        hidden["hideInDevicesTab"] = json!(true);
        let after = list(vec![combined(&save), hidden]);
        let mut snapshots = [partial.clone(), after].into_iter();
        let result = retry.execute(
            &partial,
            || Ok(snapshots.next().unwrap()),
            |call| {
                let body: Value = serde_json::from_str(&call.body.unwrap()).unwrap();
                assert_eq!(body["deviceId"], "8");
                assert_eq!(body["hideOnRemote"], true);
                assert!(body.get("commands").is_none());
                Ok("8".into())
            },
            |s| s,
        );
        assert_eq!(result.unwrap(), "3");
    }

    #[test]
    fn ambiguous_or_hidden_network_entries_never_create_another_copy() {
        let mut second = net();
        second["id"] = json!(9);
        assert!(list(vec![net(), second.clone()]).choices(&tv()).is_err());
        second["hideOnRemote"] = json!(true);
        assert!(list(vec![second]).choices(&tv()).is_err());
        let another_port = AppleTvTarget::parse("tv.local", "99").unwrap();
        assert!(list(vec![net()]).choices(&another_port).is_err());
        assert!(read(200, b"{}").is_err());
        assert!(read(200, br#"{"devices":[{"id":3},{"id":"3"}]}"#).is_err());
    }

    #[test]
    fn show_each_matching_ir_device_but_leave_other_brands_and_hosts_alone() {
        let mut other = ir();
        other["id"] = json!(4);
        other["manufacturer"] = json!("Sony");
        let mut second = ir();
        second["id"] = json!("5");
        let mut elsewhere = net();
        elsewhere["config"]["host"] = json!("other.local");
        let inv = list(vec![ir(), other, second, elsewhere]);
        assert!(matches!(inv.choices(&tv()).unwrap().as_slice(),
            [Choice::Combine(a),Choice::Combine(b),Choice::New] if a=="3" && b=="5"));
        assert!(inv
            .plan(
                &tv(),
                &Choice::Combine("4".into()),
                &definition(),
                "TV",
                &Map::new()
            )
            .is_err());
        assert!(matches!(
            list(vec![]).choices(&tv()).unwrap().as_slice(),
            [Choice::New]
        ));
    }
}
