//! The editor uses the same Hub session as Companion. It never calls send or switch.
use super::*;
use crate::{
    mapper::{
        matter::{matter_device, targets},
        Action, Draft, Scope, Source, Target,
    },
    ui::*,
};
use remotes::{Kind, Remote};
use serde_json::json;

fn chip(selected: bool) -> Style {
    if selected {
        Style::Selected
    } else {
        Style::Normal
    }
}
fn row() -> Div {
    line().flex_wrap().gap_2().flex_none()
}

fn label(d: &Draft, k: &str) -> String {
    if let Some(name) = d.remote.model.companion_home_label(k) {
        return name.into();
    }
    if let Some(s) = d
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
        "back" => "Circle".into(),
        "home" => "PS".into(),
        "popupmenu" => "Pop-up menu".into(),
        "topmenu" => "Top menu".into(),
        _ => remote_art::key_words(k),
    }
}
fn describe(d: &Draft, h: &Hub, k: &str) -> String {
    let mut b = d.binding(k);
    let mut prefix = "";
    if b.is_null() {
        if let Some(inherited) = d.inherited(k) {
            b = inherited;
            prefix = "Inherited · ";
        } else if let Scope::Device(id) = &d.scope {
            if let Some(dev) = h.device(id) {
                if let Some(c) = dev.commands.iter().find(|c| d.hard_key(dev, c) == Some(k)) {
                    return format!("Automatic · {}", c.name);
                }
            }
        }
    }
    if b.is_null() {
        return "Unassigned".into();
    }
    let action = b
        .get("action")
        .or_else(|| b.get("type"))
        .and_then(Value::as_str);
    let device = b["deviceId"].as_str().and_then(|id| h.device(id));
    let cmd = b["command"].as_str().unwrap_or("Command");
    let text = match action {
        Some("activity_start") => format!(
            "Start {}",
            b["activityId"]
                .as_str()
                .and_then(|id| h.activity(id))
                .map(|a| a.name.as_str())
                .unwrap_or("unknown activity")
        ),
        Some("activity_stop") => "Stop current activity".into(),
        _ if device.is_some_and(|dev| matter_device(&dev.raw)) => {
            let label = targets(h)
                .into_iter()
                .find(|(_, c)| c.name == cmd && b["deviceId"] == c.device)
                .map_or_else(|| cmd.to_owned(), |(label, _)| label);
            format!("Matter · {label}")
        }
        _ if device.is_some() => format!("{} · {cmd}", device.unwrap().name),
        _ => format!("{} · {cmd}", action.unwrap_or("Existing action")),
    };
    format!("{prefix}{text}")
}

impl Companion {
    pub fn open_map(&mut self, remote: Remote, cx: &mut Context<Self>) {
        if !self.may_operate() {
            return;
        }
        if remote.kind == Kind::Ps3 {
            self.equipment_page(Area::Remotes, Some(remote), cx);
            return;
        }
        let Some(hub) = self.hub.as_ref().filter(|h| h.admin).cloned() else {
            return;
        };
        self.problem = None;
        self.follow = false;
        set(&self.filter, "", cx);
        let Some(client) = self.client.clone() else {
            let source = Source {
                kind: remote.kind,
                identity: remote.id.clone(),
                scoped: remote.kind == Kind::Ps3,
                profile: None,
            };
            let map = self
                .demo_maps
                .get(&remote.id)
                .cloned()
                .unwrap_or_else(|| json!({"activities":{},"devices":{}}));
            match Draft::open(remote, source, map, &hub) {
                Ok(mut draft) => {
                    draft.plugins.matter_ready = true;
                    self.mapper = Some(draft);
                }
                Err(e) => self.failed(e, cx),
            }
            cx.notify();
            return;
        };
        let session = self.session;
        self.pending = Some("Reading buttons…");
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.open_map(remote, &hub) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if session != this.session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(draft) => this.mapper = Some(draft),
                    Err(e) => this.failed(e, cx),
                }
                cx.notify()
            });
        })
        .detach();
        cx.notify()
    }
    fn save_map(&mut self, cx: &mut Context<Self>) {
        if self.pending.is_some() || !self.online {
            return;
        }
        let Some(draft) = self.mapper.clone().filter(|d| d.dirty()) else {
            return;
        };
        let Some(hub) = self.hub.clone().filter(|h| h.admin) else {
            return;
        };
        self.problem = None;
        let Some(client) = self.client.clone() else {
            self.demo_maps
                .insert(draft.remote.id.clone(), draft.map.clone());
            self.map_saved(cx);
            return;
        };
        let session = self.session;
        self.pending = Some("Saving…");
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.save_map(&draft, &hub) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if session != this.session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(()) => {
                        this.need_sync = true;
                        this.map_saved(cx)
                    }
                    Err(e) => {
                        this.need_sync = true;
                        // Reopen against the current inventory before another attempt.
                        this.mapper = None;
                        this.failed(e, cx)
                    }
                }
                cx.notify()
            });
        })
        .detach();
        cx.notify();
    }
    fn map_saved(&mut self, cx: &mut Context<Self>) {
        if let Some(d) = &mut self.mapper {
            d.saved = true;
            d.before = d.map.clone();
        }
        cx.notify()
    }
    fn change_map(&mut self, cx: &mut Context<Self>, f: impl FnOnce(&mut Draft)) {
        if self.pending.is_none() {
            if let Some(d) = &mut self.mapper {
                let old = (d.scope.clone(), d.target.clone());
                f(d);
                if old.0 != d.scope || old.1 != d.target {
                    set(&self.filter, "", cx);
                }
                cx.notify()
            }
        }
    }
    fn map_action(&mut self, action: Action, cx: &mut Context<Self>) {
        if self.pending.is_some() {
            return;
        }
        if let (Some(d), Some(hub)) = (&mut self.mapper, &self.hub) {
            self.problem = d.edit(hub, action).err().map(|e| e.message());
            cx.notify()
        }
    }
    fn map_remote(&self, h: &Hub, d: &Draft, cx: &mut Context<Self>) -> Div {
        let design = d.remote.model.design();
        let height = (self.height - 180.).clamp(545., 770.);
        let scale = height / design.height;
        let mut drawing = remote_art::remote_drawing(
            design,
            height,
            |key| key.names.contains(&d.selected.as_str()),
            0.,
            false,
        );
        if let (Some(screen), Scope::Device(id)) = (design.screen, &d.scope) {
            if let Some(dev) = h.device(id) {
                let labels = d.screen_labels(dev);
                let mut preview = stack()
                    .absolute()
                    .left(px(screen.x * scale))
                    .top(px(screen.y * scale))
                    .w(px(screen.w * scale))
                    .h(px(screen.h * scale))
                    .bg(theme::canvas())
                    .overflow_hidden()
                    .rounded(px(10.))
                    .p_2()
                    .gap_1()
                    .text_size(px(11.))
                    .child(
                        div()
                            .truncate()
                            .text_color(theme::primary())
                            .child(format!("On screen · {}", labels.len())),
                    );
                for text in labels
                    .iter()
                    .take(((screen.h * scale - 40.) / 21.).max(0.) as usize)
                {
                    preview = preview.child(div().flex_none().truncate().child(text.clone()))
                }
                drawing = drawing.child(preview)
            }
        }
        for (i, key) in design.keys.iter().enumerate() {
            let Some(&k) = key.names.first() else {
                continue;
            };
            if !d.allows(k) {
                continue;
            }
            let r = key.rect;
            let mut zone = div()
                .absolute()
                .left(px(r.x * scale))
                .top(px(r.y * scale))
                .w(px(r.w * scale))
                .h(px(r.h * scale))
                .rounded(px(if key.round { 22. } else { 6. }))
                .hover(|s| s.bg(gpui::rgba(0x57bef952)));
            if d.binding(k).is_object() {
                zone = zone.child(
                    div()
                        .absolute()
                        .right_0()
                        .top_0()
                        .size(px(6.))
                        .rounded_full()
                        .bg(theme::live()),
                )
            }
            let hint = format!("{} · {}", label(d, k), describe(d, h, k));
            drawing = drawing.child(
                control(
                    zone,
                    format!("key{i}"),
                    hint.clone(),
                    self.pending.is_none(),
                    cx,
                    move |this, _, cx| this.change_map(cx, |d| d.selected = k.into()),
                )
                .tooltip(move |_, cx| cx.new(|_| KeyHint(hint.clone())).into()),
            );
        }
        let mut panel = stack().flex_none().items_center().gap_2().child(drawing);
        if let Some(profile) = &d.source.profile {
            for (i, k) in profile
                .buttons
                .keys()
                .filter(|k| design.key_for(k).is_none())
                .enumerate()
            {
                let k = k.clone();
                panel = panel.child(button(
                    format!("extra{i}"),
                    label(d, &k),
                    chip(d.selected == k),
                    true,
                    cx,
                    move |this, _, cx| this.change_map(cx, |d| d.selected = k.clone()),
                ));
            }
        }
        panel
    }
    fn map_context(&self, h: &Hub, d: &Draft, cx: &mut Context<Self>) -> Div {
        let mut choices = row().child(button(
            "default",
            "Default",
            chip(d.scope == Scope::Default),
            true,
            cx,
            |this, _, cx| this.change_map(cx, |d| d.scope = Scope::Default),
        ));
        for (i, a) in h.activities.iter().enumerate() {
            let scope = Scope::Activity(a.id.clone());
            choices = choices.child(button(
                format!("context{i}"),
                a.name.clone(),
                chip(d.scope == scope),
                true,
                cx,
                move |this, _, cx| this.change_map(cx, |d| d.scope = scope.clone()),
            ));
        }
        let mut panel = card()
            .child(caption("DEFAULT OR ACTIVITY OVERRIDE"))
            .child(choices);
        if d.remote.touchscreen.is_some() {
            let mut devices = row();
            for (i, dev) in h
                .devices
                .iter()
                .enumerate()
                .filter(|(_, dev)| !matter_device(&dev.raw))
            {
                let scope = Scope::Device(dev.id.clone());
                devices = devices.child(button(
                    format!("device{i}"),
                    dev.name.clone(),
                    chip(d.scope == scope),
                    true,
                    cx,
                    move |this, _, cx| this.change_map(cx, |d| d.scope = scope.clone()),
                ));
            }
            panel = panel
                .child(caption("WHEN BROWSING A DEVICE"))
                .child(devices);
        }
        panel
    }
    fn map_options(&self, h: &Hub, d: &Draft, cx: &mut Context<Self>) -> Div {
        let mut panel = card()
            .child(
                row()
                    .child(title(label(d, &d.selected)))
                    .child(fill())
                    .child(button(
                        "reset-key",
                        "Reset button",
                        Style::Normal,
                        !d.binding(&d.selected).is_null(),
                        cx,
                        |this, _, cx| this.map_action(Action::Clear, cx),
                    )),
            )
            .child(
                div()
                    .text_color(theme::primary())
                    .child(describe(d, h, &d.selected)),
            );
        let device_mode = matches!(d.scope, Scope::Device(_));
        let id = if let Scope::Device(id) = &d.scope {
            panel=panel.child(small("Bound commands stay on the keys. Choose which other commands appear on this device’s touchscreen list."));
            Some(id.as_str())
        } else {
            let mut actions = row()
                .child(button(
                    "activities",
                    "Activities",
                    chip(d.target == Target::Activities),
                    true,
                    cx,
                    |this, _, cx| this.change_map(cx, |d| d.target = Target::Activities),
                ))
                .child(button(
                    "matter",
                    "Matter",
                    chip(d.target == Target::Matter),
                    true,
                    cx,
                    |this, _, cx| this.change_map(cx, |d| d.target = Target::Matter),
                ));
            for (i, dev) in h
                .devices
                .iter()
                .enumerate()
                .filter(|(_, dev)| !matter_device(&dev.raw))
            {
                let id = dev.id.clone();
                actions = actions.child(button(
                    format!("target{i}"),
                    dev.name.clone(),
                    chip(d.target.device_id() == Some(&id)),
                    true,
                    cx,
                    move |this, _, cx| {
                        this.change_map(cx, |d| d.target = Target::Device(id.clone()))
                    },
                ));
            }
            panel = panel.child(caption("CHOOSE AN ACTION")).child(actions);
            if d.target == Target::Matter {
                if !d.plugins.matter_ready {
                    return panel.child(small("Check that the Matter bridge is running in Setup, then reopen this remote."));
                }
                let buttons = targets(h);
                if buttons.is_empty() {
                    return panel.child(small("No Matter buttons are available. Check the bridge’s remote key settings, then reopen this remote."));
                }
                let mut choices = row();
                let current = d.binding(&d.selected);
                for (i, (name, cmd)) in buttons.into_iter().enumerate() {
                    let enabled = h
                        .device(&cmd.device)
                        .is_some_and(|dev| d.can_map(dev, &cmd));
                    choices = choices.child(button(
                        format!("matter-{i}"),
                        name,
                        chip(current["deviceId"] == cmd.device && current["command"] == cmd.name),
                        enabled,
                        cx,
                        move |this, _, cx| this.map_action(Action::Bind(cmd.clone()), cx),
                    ));
                }
                return panel
                    .child(small(
                        "Choose a button here, then set its automation in your home app.",
                    ))
                    .child(choices);
            }
            d.target.device_id()
        };
        if let Some(dev) = id.and_then(|id| h.device(id)) {
            if dev.commands.is_empty() {
                panel = panel.child(small("No commands for this device."))
            }
            let query = self.filter.read(cx).text().trim().to_lowercase();
            panel = panel.child(self.filter.clone());
            let mut count = 0;
            let mut list = stack().gap_1().flex_none();
            for (i, c) in dev.commands.iter().enumerate() {
                if !query.is_empty()
                    && !format!("{} {}", c.name, c.subtitle())
                        .to_lowercase()
                        .contains(&query)
                {
                    continue;
                }
                count += 1;
                let mut name = stack()
                    .flex_1()
                    .child(div().truncate().child(c.name.clone()));
                let sub = c.subtitle();
                if !sub.is_empty() {
                    name = name.child(small(sub).truncate())
                }
                let mut item = line().gap_2().py_1().flex_none().child(name);
                let can = d.can_map(dev, c);
                if device_mode {
                    if let Some(k) = d.hard_key(dev, c) {
                        item = item.child(small(label(d, k)).text_color(theme::live()));
                    } else {
                        let on = d.visible(dev, c);
                        let cmd = c.clone();
                        item = item.child(button(
                            format!("visible{i}"),
                            if on { "On screen" } else { "Hidden" },
                            chip(on),
                            can,
                            cx,
                            move |this, _, cx| this.map_action(Action::Toggle(cmd.clone()), cx),
                        ));
                    }
                }
                let cmd = c.clone();
                item = item.child(button(
                    format!("bind{i}"),
                    if can { "Bind" } else { "Unavailable" },
                    Style::Normal,
                    can,
                    cx,
                    move |this, _, cx| this.map_action(Action::Bind(cmd.clone()), cx),
                ));
                list = list.child(item);
            }
            if count == 0 && !query.is_empty() {
                list = list.child(small("No matching commands."));
            }
            panel = panel.child(list)
        } else {
            let mut choices = row();
            for (i, a) in h.activities.iter().enumerate() {
                let id = a.id.clone();
                choices = choices.child(button(
                    format!("start{i}"),
                    format!("Start {}", a.name),
                    Style::Normal,
                    true,
                    cx,
                    move |this, _, cx| this.map_action(Action::Start(id.clone()), cx),
                ));
            }
            panel = panel.child(choices.child(button(
                "stop",
                "Stop current activity",
                Style::Normal,
                true,
                cx,
                |this, _, cx| this.map_action(Action::Stop, cx),
            )));
        }
        panel
    }
    pub fn map_view(&self, h: &Hub, d: &Draft, cx: &mut Context<Self>) -> AnyElement {
        let bar = row()
            .px_4()
            .py_3()
            .child(title("Map buttons"))
            .when(self.width > 820., |v| {
                v.child(
                    small(format!(
                        "{}  →  {}",
                        label(d, &d.selected),
                        describe(d, h, &d.selected)
                    ))
                    .max_w(px(self.width - 520.))
                    .truncate(),
                )
            })
            .child(fill())
            .child(button(
                "close-map",
                if d.dirty() { "Discard changes" } else { "Done" },
                Style::Normal,
                self.pending.is_none(),
                cx,
                |this, _, cx| {
                    this.mapper = None;
                    this.problem = None;
                    cx.notify()
                },
            ))
            .child(button(
                "save-map",
                self.pending.unwrap_or(if self.demo() {
                    "Save demo"
                } else {
                    "Save to Hub"
                }),
                Style::Accent,
                d.dirty() && self.pending.is_none() && self.online,
                cx,
                |this, _, cx| this.save_map(cx),
            ));
        let left = self.map_remote(h, d, cx);
        let mut details=stack().gap_3().p_4().child(title(d.remote.name.clone()))
            .child(small("Choose a button on the drawing. Green dots mark assignments. Editing sends no commands."));
        if let Some(p) = &d.source.profile {
            if !p.steps.is_empty() {
                details = details.child(caption("PLUGIN SETUP GUIDE"));
                for step in &p.steps {
                    details = details.child(small(step.clone()));
                }
            }
        }
        if d.legacy() {
            details=details.child(warning("This Hub uses one Bluetooth map. A future Bluetooth LE remote will share these assignments."));
        }
        details = details
            .child(self.map_context(h, d, cx))
            .child(self.map_options(h, d, cx));
        let mut view = stack().size_full().child(bar);
        if let Some(p) = &self.problem {
            view = view.child(warning(p));
        }
        if d.saved {
            view = view.child(div().px_4().pb_2().text_color(theme::live()).child(
                if self.demo() {
                    "Saved for this demo session."
                } else if d.source.kind == Kind::Ps3 {
                    "Saved and verified on this Hub."
                } else {
                    "Saved and verified on this Hub. Use Push settings to sync the handset."
                },
            ));
        }
        if self.width < 700. {
            view.child(
                div()
                    .id("mapper-small")
                    .flex_1()
                    .min_h_0()
                    .overflow_y_scroll()
                    .child(left)
                    .child(details),
            )
            .into_any_element()
        } else {
            view.child(
                div()
                    .flex()
                    .flex_1()
                    .min_h_0()
                    .child(
                        div()
                            .id("handset")
                            .w(px(280.))
                            .flex_none()
                            .pt_3()
                            .overflow_y_scroll()
                            .child(left),
                    )
                    .child(
                        div()
                            .id("actions")
                            .flex_1()
                            .min_w_0()
                            .overflow_y_scroll()
                            .child(details),
                    ),
            )
            .into_any_element()
        }
    }
}
struct KeyHint(String);
impl Render for KeyHint {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        div()
            .bg(theme::key_raised())
            .text_color(theme::text())
            .rounded_md()
            .p_2()
            .child(self.0.clone())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(slot: u8) -> (Hub, Draft) {
        let mut hub = demo::home();
        hub.devices.insert(0, demo::matter_buttons());
        let remote = hub
            .remotes
            .rf
            .iter()
            .find(|r| r.kind == Kind::Rf { slot })
            .unwrap()
            .clone();
        let source = Source {
            kind: remote.kind,
            identity: remote.id.clone(),
            scoped: false,
            profile: None,
        };
        let mut draft = Draft::open(
            remote,
            source,
            json!({"slot":slot,"activities":{},"devices":{}}),
            &hub,
        )
        .unwrap();
        draft.plugins = Source::plugin_state(
            &json!({"plugins":[{"id":"harmony-matter","running":true,"enabled":true}]}),
        )
        .unwrap();
        (hub, draft)
    }

    #[test]
    fn rf_matter_labels_follow_default_override_and_reset() {
        let (hub, mut d) = fixture(1);
        d.selected = "Ha2".into();
        let buttons = targets(&hub);
        d.edit(&hub, Action::Bind(buttons[0].1.clone())).unwrap();
        assert_eq!(
            describe(&d, &hub, "Ha2"),
            "Matter · Button 1 · Reading lights"
        );
        assert_eq!(d.binding("Ha2")["command"], "Button1");
        assert!(d.binding("Ha3").is_null());
        d.scope = Scope::Activity("2".into());
        d.edit(&hub, Action::Bind(buttons[1].1.clone())).unwrap();
        assert_eq!(describe(&d, &hub, "Ha2"), "Matter · Button 2 · Curtains");
        d.edit(&hub, Action::Clear).unwrap();
        assert_eq!(
            describe(&d, &hub, "Ha2"),
            "Inherited · Matter · Button 1 · Reading lights"
        );
    }

    #[test]
    fn rf_matter_is_never_a_touchscreen_device() {
        let (hub, mut d) = fixture(2);
        assert_eq!(d.scope, Scope::Device("1".into()));
        let cmd = targets(&hub)[0].1.clone();
        d.scope = Scope::Device(cmd.device.clone());
        assert!(d.edit(&hub, Action::Toggle(cmd.clone())).is_err());
        assert!(d.edit(&hub, Action::Bind(cmd.clone())).is_err());
        assert!(!d.dirty());
        d.scope = Scope::Default;
        d.edit(&hub, Action::Bind(cmd)).unwrap();
        assert_eq!(d.map["devices"], json!({}));
    }
}
