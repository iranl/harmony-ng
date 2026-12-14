//! The input mapper only reads Hub state and writes the reviewed key map.
//! No activity, device, plugin install or commissioning actions are issued.
use super::*;
use crate::{
    mapper::{Action as Edit, Draft, Source},
    model::Hub,
};
use p::api::{Call, Method, TIMEOUT};
use serde_json::json;
const BAD: &str = "Check the Hub, remote and administrator access, then reopen the mapper.";
const STALE: &str = "The Hub, remote or assignments changed. Reopen the mapper before saving.";
const LOST: &str = "Save could not be confirmed. Reopen the mapper to check what was saved.";
use crate::mapper::matter::MATTER;

#[derive(Clone, PartialEq)]
pub enum Tab {
    Activities,
    Matter,
    Devices,
}
#[derive(Clone)]
pub struct Editor {
    pub draft: Draft,
    pub hub: Hub,
    unit: String,
    pub tab: Tab,
    pub discard: bool,
    pub blocked: bool,
}

pub(super) use crate::mapper::matter::{matter_device, targets};
impl Editor {
    pub fn load(link: &Link, remote: &Remote) -> Result<Self> {
        if remote.kind != r::Kind::Ps3 {
            return Err(BAD.into());
        }
        let status = link.get("/api/status")?;
        let unit = Source::unit_id(&status).ok_or(BAD)?.to_owned();
        if !Source::admin_for(&status, &unit) || !link.matches_unit(&unit) {
            return Err(BAD.into());
        }
        let mut hub = Hub::from_json(
            status,
            link.get("/api/activities")?["activities"].take(),
            link.get("/api/inventory")?["devices"].take(),
            json!({"state":0,"activity":"-1"}),
        )
        .filter(|h| h.admin)
        .ok_or(BAD)?;

        if link.demo && !hub.devices.iter().any(|dev| matter_device(&dev.raw)) {
            let cmds:Vec<_>=(1..=6).map(|i|json!({"name":format!("Button{i}"),"keyCode":format!("PLUGIN:harmony-matter:Button{i}")})).collect();
            hub.devices.push(crate::model::Device::from_row(json!({"id":"demo-matter","plugin":MATTER,"name":"Matter buttons","hideOnRemote":true,"commands":cmds})).unwrap());
        }
        let mut source =
            Source::read(remote, &link.get("/api/bt-status")?).map_err(|e| e.message())?;
        let plugins = link.get("/api/plugins")?;
        source.installed(&plugins).map_err(|e| e.message())?;
        let map = link.get("/api/remote-mapping")?;
        let mut draft = Draft::open(remote.clone(), source, map, &hub).map_err(|e| e.message())?;
        draft.plugins = Source::plugin_state(&plugins).map_err(|e| e.message())?;
        draft.plugins.matter_ready |= link.demo;
        Ok(Self {
            draft,
            hub,
            unit,
            tab: Tab::Activities,
            discard: false,
            blocked: false,
        })
    }
    pub fn save(&self, link: &Link) -> Result<()> {
        if self.blocked || !self.draft.dirty() || !self.hub.admin {
            return Err(BAD.into());
        }
        let fresh = Self::load(link, &self.draft.remote)?;
        if self.hub.name != fresh.hub.name
            || self.unit != fresh.unit
            || self.draft.source != fresh.draft.source
            || self.draft.plugins != fresh.draft.plugins
            || self.draft.before != fresh.draft.before
            || !self.hub.activities.iter().map(|a| &a.raw).eq(fresh
                .hub
                .activities
                .iter()
                .map(|a| &a.raw))
            || !self
                .hub
                .devices
                .iter()
                .map(|d| &d.raw)
                .eq(fresh.hub.devices.iter().map(|d| &d.raw))
        {
            return Err(STALE.into());
        }
        let body = self.draft.map.to_string();
        if !Source::admin_for(&link.get("/api/status")?, &self.unit) {
            return Err(STALE.into());
        }
        let reply = link
            .call(Call {
                method: Method::Post,
                path: "/api/remote-mapping-save",
                body: Some(body),
                timeout: TIMEOUT,
            })
            .map_err(|_| LOST)?;
        if reply["ok"].as_bool() != Some(true)
            || link.get("/api/remote-mapping").map_err(|_| LOST)? != self.draft.map
            || Source::unit_id(&link.get("/api/status").map_err(|_| LOST)?)
                != Some(self.unit.as_str())
        {
            return Err(LOST.into());
        }
        Ok(())
    }
    pub fn label(&self, k: &str) -> String {
        if let Some(s) = self
            .draft
            .source
            .profile
            .as_ref()
            .and_then(|p| p.buttons.get(k))
            .filter(|s| s.as_str() != k)
        {
            return s.clone();
        }
        match k {
            "select" => "Enter".into(),
            "selectbutton" => "Select".into(),
            "home" => "PS".into(),
            "back" => "Circle".into(),
            _ => crate::remote_art::key_words(k),
        }
    }
    pub fn describe(&self, k: &str) -> String {
        let d = &self.draft;
        let (b, prefix) = if d.binding(k).is_object() {
            (d.binding(k), "")
        } else if let Some(b) = d.inherited(k) {
            (b, "Inherited · ")
        } else {
            return "Unassigned".into();
        };
        let action = b["action"].as_str().or(b["type"].as_str());
        let text = match action {
            Some("activity_start") => format!(
                "Start {}",
                b["activityId"]
                    .as_str()
                    .and_then(|id| self.hub.activity(id))
                    .map_or("unknown activity", |a| &a.name)
            ),
            Some("activity_stop") => "Stop current activity".into(),
            _ => {
                let dev = b["deviceId"].as_str().and_then(|id| self.hub.device(id));
                let command = b["command"].as_str().unwrap_or("Existing command");
                if dev.is_some_and(|x| matter_device(&x.raw)) {
                    format!(
                        "Matter · {}",
                        targets(&self.hub)
                            .into_iter()
                            .find(|(_, c)| c.name == command && b["deviceId"] == c.device)
                            .map(|(text, _)| text)
                            .unwrap_or_else(|| command.into())
                    )
                } else {
                    format!("{} · {command}", dev.map_or("Device", |d| &d.name))
                }
            }
        };
        format!("{prefix}{text}")
    }
    fn edit(&mut self, action: Edit) -> Result<()> {
        self.draft.edit(&self.hub, action).map_err(|e| e.message())
    }
}
impl Panel {
    pub(super) fn map_input(&mut self, remote: Remote, cx: &mut Context<Self>) {
        self.work(
            "Checking remote and assignments…",
            cx,
            move |link| Editor::load(&link, &remote),
            |s, e, cx| s.go(Screen::Input(Box::new(e)), cx),
        )
    }
    pub(super) fn input_change(
        &mut self,
        cx: &mut Context<Self>,
        change: impl FnOnce(&mut Editor),
    ) {
        if let Screen::Input(e) = &mut self.screen {
            if !e.blocked {
                change(e);
                self.problem = None;
                self.notice = None;
                cx.notify()
            }
        }
    }
    pub(super) fn input_edit(&mut self, edit: Edit, cx: &mut Context<Self>) {
        if let Screen::Input(e) = &mut self.screen {
            if !e.blocked {
                self.problem = e.edit(edit).err();
                self.notice = None;
                cx.notify()
            }
        }
    }
    pub(super) fn save_input(&mut self, cx: &mut Context<Self>) {
        let Screen::Input(e) = &mut self.screen else {
            return;
        };
        if e.blocked || !e.draft.dirty() {
            return;
        }
        let pending = e.clone();
        e.blocked = true;
        self.changed = true;
        self.work(
            "Saving and checking assignments…",
            cx,
            move |link| pending.save(&link),
            |s, _, cx| {
                if let Screen::Input(e) = &mut s.screen {
                    e.blocked = false;
                    e.draft.before = e.draft.map.clone();
                    e.draft.saved = true;
                    cx.notify()
                }
            },
        );
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    fn fixture() -> (Link, Remote) {
        let link = Link::preview(vec![], vec![p::PS3_BD_REMOTE_ID.into()]);
        let remote = link.remotes().unwrap().list.ps3.unwrap();
        (link, remote)
    }
    #[test]
    fn photo_activity_matter_save_reopen_and_clear() {
        let (link, remote) = fixture();
        let mut e = Editor::load(&link, &remote).unwrap();
        assert_eq!(crate::input_art::PS3.len(), 51);
        for &(key, _, _) in crate::input_art::PS3 {
            assert!(e.draft.allows(key))
        }
        e.draft.selected = "home".into();
        e.edit(Edit::Start("2".into())).unwrap();
        e.draft.selected = "red".into();
        let targets = targets(&e.hub);
        assert_eq!(targets.len(), 6);
        e.edit(Edit::Bind(targets[1].1.clone())).unwrap();
        e.draft.scope = crate::mapper::Scope::Activity("2".into());
        assert!(e.describe("red").contains("Inherited"));
        e.edit(Edit::Bind(targets[2].1.clone())).unwrap();
        e.save(&link).unwrap();
        let mut saved = Editor::load(&link, &remote).unwrap();
        assert_eq!(
            saved.draft.map["activities"]["-1"]["ps3:home"]["activityId"],
            "2"
        );
        assert_eq!(
            saved.draft.map["activities"]["-1"]["ps3:red"]["command"],
            "Button2"
        );
        assert_eq!(
            saved.draft.map["activities"]["2"]["ps3:red"]["command"],
            "Button3"
        );
        assert!(saved.describe("red").contains("Matter"));
        saved.draft.selected = "red".into();
        saved.edit(Edit::Clear).unwrap();
        saved.save(&link).unwrap();
        assert!(Editor::load(&link, &remote)
            .unwrap()
            .draft
            .binding("red")
            .is_null());
    }
    #[test]
    fn stale_draft_never_overwrites_newer_map() {
        let (link, remote) = fixture();
        let mut e = Editor::load(&link, &remote).unwrap();
        let mut old = e.clone();
        e.edit(Edit::Stop).unwrap();
        old.edit(Edit::Start("1".into())).unwrap();
        e.save(&link).unwrap();
        assert_eq!(old.save(&link), Err(STALE.into()));
        assert_eq!(link.get("/api/remote-mapping").unwrap(), e.draft.map);
    }
    #[test]
    fn mapping_save_fences_the_last_read_and_never_replays_a_post() {
        use std::sync::{
            atomic::{AtomicUsize, Ordering::SeqCst},
            Arc,
        };
        for scenario in [
            "switch",
            "lost-admin",
            "plugin",
            "interrupted",
            "number",
            "string",
            "partial",
        ] {
            let (base, remote) = fixture();
            let mut e = Editor::load(&base, &remote).unwrap();
            e.edit(Edit::Stop).unwrap();
            let writes = Arc::new(AtomicUsize::new(0));
            let posts = writes.clone();
            let reads = AtomicUsize::new(0);
            let mut link = Link::live(move |call| {
                if call.path == "/api/status" && reads.fetch_add(1, SeqCst) > 0 {
                    match scenario {
                        "switch" => return Ok(json!({"hub_id":"new","role":"admin"})),
                        "lost-admin" => {
                            return Ok(json!({"hub_id":"demo","role":"user","auth_enabled":false}))
                        }
                        _ => {}
                    }
                }
                if scenario == "plugin" && call.path == "/api/plugins" {
                    let mut data = base.call(call)?;
                    data["plugins"][0]["version"] = json!("changed");
                    return Ok(data);
                }
                if matches!(call.method, Method::Post) {
                    assert_eq!(call.path, "/api/remote-mapping-save");
                    posts.fetch_add(1, SeqCst);
                    return match scenario {
                        "number" => Ok(json!({"ok":1})),
                        "string" => Ok(json!({"ok":"true"})),
                        "partial" => Ok(json!({"ok":true})),
                        _ => Err("Disconnected".into()),
                    };
                }
                base.call(call)
            });
            link.demo = true;
            let changed = matches!(scenario, "switch" | "lost-admin" | "plugin");
            assert_eq!(
                e.save(&link),
                Err(if changed { STALE } else { LOST }.into()),
                "{scenario}"
            );
            assert_eq!(writes.load(SeqCst), usize::from(!changed), "{scenario}");
        }
    }
    #[test]
    fn equipment_writes_require_the_selected_administrator() {
        for status in [
            json!({"hub_id":"other","role":"admin"}),
            json!({"hub_id":"desk","role":"user"}),
        ] {
            let link = Link::live(move |call| {
                assert_eq!(call.path, "/api/status");
                Ok(status.clone())
            })
            .bound_to(Some("desk"));
            assert!(link.write("device-save", json!({"name":"TV"})).is_err());
        }
    }
    #[test]
    fn changed_identity_after_write_is_unconfirmed() {
        let (link, remote) = fixture();
        let mut e = Editor::load(&link, &remote).unwrap();
        e.edit(Edit::Stop).unwrap();
        let posted = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
        let sent = posted.clone();
        let mut changing = Link::live(move |call| {
            use std::sync::atomic::Ordering::SeqCst;
            if call.path == "/api/remote-mapping-save" {
                assert!(!sent.swap(true, SeqCst));
            } else if call.path == "/api/status" && sent.load(SeqCst) {
                return Ok(json!({"hub_id":"different"}));
            }
            link.call(call)
        });
        changing.demo = true;
        assert_eq!(e.save(&changing), Err(LOST.into()));
        assert!(posted.load(std::sync::atomic::Ordering::SeqCst));
    }
    #[test]
    fn dormant_bridge_and_unregistered_art_block_edits() {
        let bridge = json!({"id":MATTER,"enabled":true,"running":true});
        assert!(
            Source::plugin_state(&json!({"plugins":[bridge]}))
                .unwrap()
                .matter_ready
        );
        assert!(
            !Source::plugin_state(&json!({"plugins":[bridge, bridge]}))
                .unwrap()
                .matter_ready
        );
        let (link, remote) = fixture();
        let mut e = Editor::load(&link, &remote).unwrap();
        e.draft.plugins.matter_ready = false;
        let c = targets(&e.hub)[0].1.clone();
        assert!(e.edit(Edit::Bind(c)).is_err());
        let mut plugins = link.get("/api/plugins").unwrap();
        plugins["plugins"][0]["manifest"]["remote_definition"]["mapper"]["image"] =
            json!("b".repeat(64));
        assert!(e.draft.source.installed(&plugins).is_err());
        assert!(!e.draft.dirty());
    }
    #[test]
    fn only_real_button_commands_are_candidates() {
        let mut h = crate::demo_home::home();
        h.devices.push(crate::model::Device::from_row(json!({"id":"40","name":"Bridge","plugin":"harmony-matter","commands":[{"name":"Button1","label":"Curtains"},{"name":"Button02"},{"name":"Button8"},{"name":"Button3","keyCode":"PLUGIN:other:Button3"},{"name":"PowerOn"}]})).unwrap());
        let result = targets(&h);
        assert_eq!(result.len(), 1);
        assert!(result[0].0.contains("Curtains"));
        assert_eq!(result[0].1.body()["deviceId"], "40");
    }
}
