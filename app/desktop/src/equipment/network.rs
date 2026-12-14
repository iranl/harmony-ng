//! Manifest-driven forms use only typed plugin operations. Credentials never enter the IR client.
use super::*;
use p::pair::{self, apple_tv as apple, AppleTvTarget, DeviceDefinition, Next, PairKind, PairSpec};
use serde_json::Map;

type Config = Map<String, Value>;
const CHANGED: &str = "The installed plugin changed or stopped. Refresh the Hub before continuing.";
const UNCERTAIN: &str =
    "Couldn’t verify the saved device. Refresh and check your devices before trying again.";
const BAD: &str = "Check the device settings and try again.";
pub(super) struct Form {
    pub entry: Entry,
    pub fields: Vec<Entity<TextField>>,
    pub pin: Entity<TextField>,
    pub state: Phase,
    pub apple: Option<apple::Inventory>,
}
pub(super) enum Phase {
    Fill,
    Code(Connection),
    Ready(Connection),
}
#[derive(Clone)]
pub(super) struct Connection {
    config: Config,
    host: String,
    pub target: Option<AppleTvTarget>,
}
impl Form {
    pub fn definition(&self) -> (&DeviceDefinition, Option<&PairSpec>) {
        let (i, d) = self
            .entry
            .device_setup()
            .expect("validated device definition");
        (d, i.pairing().filter(|s| s.supported))
    }
    fn connection(&self, cx: &Context<Panel>) -> Result<Connection> {
        let (def, spec) = self.definition();
        let typed = def
            .config_fields
            .iter()
            .zip(&self.fields)
            .map(|(f, entity)| {
                let text = entity.read(cx).text().trim();
                if text.len() > 1024
                    || text.chars().any(char::is_control)
                    || (!text.is_empty()
                        && match f.kind.as_str() {
                            "number" => !text.parse::<f64>().is_ok_and(f64::is_finite),
                            "boolean" => !matches!(
                                text,
                                "1" | "0" | "true" | "false" | "yes" | "no" | "on" | "off"
                            ),
                            _ => false,
                        })
                {
                    return Err(BAD.to_string());
                }
                Ok((f.key.clone(), text.to_owned()))
            })
            .collect::<Result<Vec<_>>>()?;
        let config = def.config(&typed);
        for f in pair::required(def, spec) {
            if !config.contains_key(&f.key) && !spec.is_some_and(|s| s.kind == PairKind::Listen) {
                return Err(format!("Enter {} to continue.", f.label));
            }
        }
        let host = def
            .host_field()
            .and_then(|f| config.get(&f.key))
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_string();
        if spec.is_some_and(PairSpec::needs_host) && host.is_empty() {
            return Err("Enter the device address.".into());
        }
        let target = if self.apple.is_some() {
            let port = typed
                .iter()
                .find(|(k, _)| k == "port")
                .map(|(_, v)| v.as_str())
                .unwrap_or("");
            Some(AppleTvTarget::parse(&host, port)?)
        } else {
            None
        };
        Ok(Connection {
            config,
            host,
            target,
        })
    }
}
impl Link {
    fn check_definition(&self, entry: &Entry) -> Result<()> {
        let hub: OnHub =
            serde_json::from_value(self.call(p::api::on_hub())?).map_err(|_| CHANGED)?;
        let mut installed = hub.plugins.iter().filter(|v| v.id == entry.id());
        if !hub.active(entry.id())
            || installed.next() != entry.installed.as_ref()
            || installed.next().is_some()
            || entry.device_setup().is_none()
        {
            return Err(CHANGED.into());
        }
        Ok(())
    }
    fn apple_inventory(&self) -> Result<apple::Inventory> {
        apple::read(200, self.call(apple::devices())?.to_string().as_bytes())
            .map_err(|_| "Couldn’t verify the Apple TV list.".into())
    }
    fn connect(&self, entry: &Entry, mut conn: Connection, pin: Option<String>) -> Result<Phase> {
        let (installed, def) = entry.device_setup().ok_or(CHANGED)?;
        let spec = installed.pairing().filter(|s| s.supported).ok_or(CHANGED)?;
        let key = entry.id();
        let mut call = if let Some(ref target) = conn.target {
            target.request(spec, pin.as_deref())
        } else if let Some(code) = &pin {
            pair::pin(key, spec, &conn.host, code)
        } else {
            pair::start(key, spec, &conn.host)
        };
        let started = std::time::Instant::now();
        let mut timeout = spec.timeout_s.unwrap_or(30).min(120) + 2;
        loop {
            self.check_definition(entry)?;
            let answer =
                pair::read(200, self.call(call)?.to_string().as_bytes()).map_err(|_| BAD)?;
            match pair::next(spec.kind, &answer, pin.is_some()) {
                Next::Done(extra) => {
                    for (k, v) in extra {
                        if k != "pin" && def.config_fields.iter().any(|f| f.key == k) {
                            conn.config.insert(k, v);
                        }
                    }
                    return Ok(Phase::Ready(conn));
                }
                Next::EnterCode => return Ok(Phase::Code(conn)),
                Next::Wait => {
                    if let Some(t) = answer.timeout_s {
                        timeout = t.min(120) + 2
                    }
                    if started.elapsed().as_secs() >= u64::from(timeout) {
                        return Err("Pairing timed out. Check your device and start again.".into());
                    }
                    std::thread::sleep(std::time::Duration::from_secs(1));
                    call = pair::status(key);
                }
                Next::Failed(_) => {
                    return Err("Pairing failed. Check the device and try again.".into())
                }
            }
        }
    }
    fn write_network(&self, entry: &Entry, call: p::api::Call) -> Result<String> {
        self.check_definition(entry)?;
        let response = self.call(call).map_err(|_| UNCERTAIN)?;
        pair::read_saved(200, response.to_string().as_bytes()).map_err(|_| UNCERTAIN.into())
    }
    fn add_network(&self, entry: &Entry, name: &str, config: &Config) -> Result<()> {
        let (installed, definition) = entry.device_setup().ok_or(CHANGED)?;
        if entry.id() == "apple-tv" {
            return Err(CHANGED.into());
        }
        for field in pair::required(definition, installed.pairing()) {
            if !config.contains_key(&field.key) {
                return Err(format!("Check {} and try again.", field.label));
            }
        }
        let before = io::inventory(self)?;
        if before.iter().any(|d| {
            d["name"]
                .as_str()
                .is_some_and(|n| n.trim().eq_ignore_ascii_case(name))
        }) {
            return Err("Choose a unique name for this device.".into());
        }
        let id = self.write_network(
            entry,
            pair::save_device(entry.id(), definition, name, config),
        )?;
        if before.iter().any(|d| io::id(d).ok().as_ref() == Some(&id)) {
            return Err(UNCERTAIN.into());
        }
        let after = io::inventory(self).map_err(|_| UNCERTAIN)?;
        if !after.iter().any(|d| {
            io::id(d).ok().as_ref() == Some(&id) && d["name"] == name && io::uses(d, entry.id())
        }) {
            return Err(UNCERTAIN.into());
        }
        Ok(())
    }
}
impl Panel {
    pub(super) fn configure(&mut self, entry: &Entry, cx: &mut Context<Self>) {
        let entry = entry.clone();
        let check = entry.clone();
        self.work(
            "Checking installed plugin…",
            cx,
            move |link| {
                link.check_definition(&check)?;
                if check.id() == "apple-tv" {
                    Ok(Some(link.apple_inventory()?))
                } else {
                    Ok(None)
                }
            },
            move |s, apple, cx| {
                let (_, def) = entry.device_setup().unwrap();
                let fields = def
                    .config_fields
                    .iter()
                    .map(|f| {
                        cx.new(|cx| {
                            let t = TextField::new(
                                f.label.clone(),
                                f.placeholder.clone().unwrap_or_else(|| {
                                    f.default.as_ref().map_or(String::new(), |v| v.to_string())
                                }),
                                cx,
                            );
                            if f.secret() {
                                t.password()
                            } else {
                                t
                            }
                        })
                    })
                    .collect();
                let pin =
                    cx.new(|cx| TextField::new("Pairing code", "Code on device", cx).password());
                s.name.update(cx, |v, cx| v.set_text(entry.name(), cx));
                s.go(
                    Screen::Network(Box::new(Form {
                        entry,
                        fields,
                        pin,
                        state: Phase::Fill,
                        apple,
                    })),
                    cx,
                )
            },
        );
    }
    pub(super) fn existing_tv(&mut self, target: AppleTvTarget, cx: &mut Context<Self>) {
        if let Screen::Network(f) = &mut self.screen {
            if !f
                .apple
                .as_ref()
                .is_some_and(|a| a.saved().any(|(_, t)| t == target))
            {
                return;
            }
            f.state = Phase::Ready(Connection {
                config: Map::new(),
                host: target.host().into(),
                target: Some(target),
            });
            self.problem = None;
            cx.notify()
        }
    }
    pub(super) fn connect_network(&mut self, cx: &mut Context<Self>) {
        let Screen::Network(f) = &mut self.screen else {
            return;
        };
        let entry = f.entry.clone();
        let (conn, pin) = match &f.state {
            Phase::Fill => match f.connection(cx) {
                Ok(c) => (c, None),
                Err(msg) => {
                    self.problem = Some(msg);
                    cx.notify();
                    return;
                }
            },
            Phase::Code(c) => {
                let val = f.pin.read(cx).text().trim().to_owned();
                if val.is_empty()
                    || val.len() > 64
                    || f.definition()
                        .1
                        .and_then(|s| s.pin_length)
                        .is_some_and(|n| val.len() != n as usize)
                    || (c.target.is_some() && !val.bytes().all(|b| b.is_ascii_digit()))
                {
                    self.problem = Some("Check the pairing code and try again.".into());
                    cx.notify();
                    return;
                }
                f.pin.update(cx, |v, cx| v.set_text("", cx));
                (c.clone(), Some(val))
            }
            Phase::Ready(_) => return,
        };
        self.work(
            "Waiting for the device…",
            cx,
            move |link| link.connect(&entry, conn, pin),
            |s, state, cx| {
                if let Screen::Network(f) = &mut s.screen {
                    f.state = state
                }
                cx.notify()
            },
        )
    }
    pub(super) fn save_network(&mut self, choice: Option<apple::Choice>, cx: &mut Context<Self>) {
        let Screen::Network(f) = &self.screen else {
            return;
        };
        let name = self.name.read(cx).text().trim().to_owned();
        if !archive::clean(&name) {
            self.problem = Some("Enter a valid device name.".into());
            cx.notify();
            return;
        }
        let entry = f.entry.clone();
        let (def, spec) = f.definition();
        let conn = match &f.state {
            Phase::Ready(conn) => conn.clone(),
            Phase::Fill if !pair::must_pair(spec) => match f.connection(cx) {
                Ok(c) => c,
                Err(msg) => {
                    self.problem = Some(msg);
                    cx.notify();
                    return;
                }
            },
            _ => return,
        };
        let action = if let Some(inv) = &f.apple {
            let (Some(target), Some(choice)) = (&conn.target, choice) else {
                return;
            };
            let plan = match inv.plan(target, &choice, def, &name, &conn.config) {
                Ok(p) => p,
                Err(msg) => {
                    self.problem = Some(msg.into());
                    cx.notify();
                    return;
                }
            };
            Some((inv.clone(), plan))
        } else {
            None
        };
        self.changed = true;
        self.work(
            "Saving and verifying the network device…",
            cx,
            move |link| {
                if let Some((before, plan)) = action {
                    link.check_definition(&entry)?;
                    plan.execute(
                        &before,
                        || link.apple_inventory(),
                        |call| link.write_network(&entry, call),
                        String::from,
                    )?;
                    Ok(())
                } else {
                    link.add_network(&entry, &name, &conn.config)
                }
            },
            |s, _, cx| s.complete("Network device verified.", cx),
        )
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    fn find(link: &Link, id: &str) -> Entry {
        link.catalog()
            .unwrap()
            .entries
            .into_iter()
            .find(|e| e.id() == id)
            .unwrap()
    }
    #[test]
    fn manifest_add_verify_and_remove() {
        let link = Link::preview(vec![], vec!["roku-ecp".into()]);
        let e = find(&link, "roku-ecp");
        assert!(link.add_network(&e, "Player", &Map::new()).is_err());
        let cfg = Map::from_iter([("host".to_string(), json!("192.0.2.8"))]);
        link.add_network(&e, "Player", &cfg).unwrap();
        assert!(link.add_network(&e, "Player", &cfg).is_err());
        assert!(link.plugins(&e, true).is_err());
        let player = io::inventory(&link).unwrap().pop().unwrap();
        link.delete(&player).unwrap();
        assert!(link.catalog().unwrap().installed.active(e.id()));
        link.plugins(&e, true).unwrap();
        assert!(link.add_network(&e, "Player", &cfg).is_err())
    }
    #[test]
    fn apple_pairing_and_combine_before_hiding_duplicate() {
        let ir = json!({"id":"7","type":"IR","name":"Apple TV","manufacturer":"Apple","commands":[{"name":"Learned","keyCode":"IR:custom"}]});
        let link = Link::preview(vec![ir], vec!["apple-tv".into()]);
        let entry = find(&link, "apple-tv");
        let target = AppleTvTarget::parse("192.0.2.8", "0").unwrap();
        let c = Connection {
            config: Map::new(),
            host: target.host().to_owned(),
            target: Some(target.clone()),
        };
        let Phase::Code(c) = link.connect(&entry, c, None).unwrap() else {
            panic!()
        };
        let Phase::Ready(c) = link.connect(&entry, c, Some("0012".into())).unwrap() else {
            panic!()
        };
        for choice in [apple::Choice::New, apple::Choice::Combine("7".into())] {
            let before = link.apple_inventory().unwrap();
            let plan = before
                .plan(
                    &target,
                    &choice,
                    entry.device_setup().unwrap().1,
                    "Network",
                    &c.config,
                )
                .unwrap();
            plan.execute(
                &before,
                || link.apple_inventory(),
                |call| link.write_network(&entry, call),
                String::from,
            )
            .unwrap();
        }
        let rows = io::inventory(&link).unwrap();
        assert_eq!(rows.len(), 2);
        assert_eq!(rows[0]["id"], "7");
        assert_eq!(rows[0]["commands"][0]["keyCode"], "IR:custom");
        assert_eq!(rows[1]["hideOnRemote"], true);
    }
    #[test]
    fn private_or_changed_plugin_stops_before_a_write() {
        let link = Link::preview(vec![], vec!["apple-tv".into()]);
        let old = find(&link, "apple-tv");
        let private = Link::live(|call| {
            assert_eq!(call.method, p::api::Method::Get);
            Ok(
                json!({"plugins":[{"id":"apple-tv","version":"0.2.0","name":"Private","running":true,"enabled":true}]}),
            )
        });
        assert!(find(&private, "apple-tv").protected_apple_tv());
        assert!(private.plugins(&old, true).is_err());
        assert!(private.check_definition(&old).is_err())
    }
}
