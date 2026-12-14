use super::super::input::{matter_device, targets, Editor, Tab};
use super::*;
use crate::mapper::Target;
use crate::{
    input_art as art,
    mapper::{Action as Edit, Scope},
};
use gpui::{img, rgba};
impl Panel {
    pub(super) fn input_view(&self, e: &Editor, cx: &mut Context<Self>) -> Div {
        let d = &e.draft;
        let mut header = row()
            .child(
                self.button("input-back", "‹  Remotes", Style::Plain, cx, |s, cx| {
                    if let Screen::Input(e) = &mut s.screen {
                        if e.draft.dirty() && !e.blocked {
                            e.discard = true;
                            cx.notify();
                            return;
                        }
                    }
                    s.go(Screen::Overview, cx);
                    if s.hands.is_none() {
                        s.reload(cx)
                    }
                }),
            )
            .child(title(d.remote.name.clone()))
            .child(div().flex_1())
            .child(tag(
                if self.link.demo {
                    "Preview · Simulated Hub".into()
                } else {
                    self.hub.clone()
                },
                false,
            ));
        if d.dirty() && !e.blocked && !e.discard {
            header = header.child(self.button(
                "input-save",
                if self.link.demo {
                    "Save in demo"
                } else {
                    "Save to Hub"
                },
                Style::Main,
                cx,
                |s, cx| s.save_input(cx),
            ))
        } else if !e.blocked && !e.discard {
            header = header.child(tag(if d.saved { "Saved" } else { "No changes" }, true))
        }
        let mut root = col()
            .size_full()
            .min_h_0()
            .bg(theme::canvas())
            .text_color(theme::text())
            .p_4()
            .gap_3()
            .child(header);
        if let Some(msg) = self.busy {
            root = root.child(note(msg))
        }
        if let Some(msg) = &self.problem {
            root = root.child(note(msg.clone()).text_color(theme::error()))
        }

        if e.discard {
            return root.child(
                card().child(title("Discard unsaved assignments?")).child(
                    row()
                        .child(
                            self.button("keep", "Keep editing", Style::Main, cx, |s, cx| {
                                s.input_change(cx, |e| e.discard = false)
                            }),
                        )
                        .child(
                            self.button("discard", "Discard", Style::Delete, cx, |s, cx| {
                                s.go(Screen::Overview, cx);
                                if s.hands.is_none() {
                                    s.reload(cx)
                                }
                            }),
                        ),
                ),
            );
        }
        let scale = ((self.height - 114.) / art::HEIGHT as f32).clamp(0.96, 1.45);
        let mut photo = div()
            .relative()
            .flex_none()
            .w(px(art::WIDTH as f32 * scale))
            .h(px(art::HEIGHT as f32 * scale))
            .child(img(art::image()).size_full());
        for (i, &(key, x, y)) in art::PS3.iter().enumerate() {
            if !d.allows(key) {
                continue;
            }
            let selected = d.selected == key;
            let w = if y >= 330 { 40. } else { 27. };
            let h = if y >= 330 { 28. } else { 20. };
            let name = format!("{} · {}", e.label(key), e.describe(key));
            let mut spot = div()
                .id(("input-key", i))
                .absolute()
                .role(Role::Button)
                .aria_label(name.clone())
                .left(px((x as f32 - w / 2.) * scale))
                .top(px((y as f32 - h / 2.) * scale))
                .w(px(w * scale))
                .h(px(h * scale))
                .rounded(px(6.))
                .border_2()
                .border_color(if selected { theme::primary() } else { rgba(0) })
                .when(selected, |s| s.bg(rgba(0x22b8ff4c)))
                .when(self.busy.is_none() && !e.blocked, |s| {
                    s.cursor_pointer()
                        .focusable()
                        .tab_stop(true)
                        .focus(|s| s.border_color(theme::primary()))
                        .hover(|s| s.bg(rgba(0x22b8ff55)).border_color(theme::primary()))
                        .on_click(cx.listener(move |s, _, _, cx| {
                            if s.busy.is_none() {
                                s.input_change(cx, |e| e.draft.selected = key.into())
                            }
                        }))
                        .tooltip(move |_, cx| cx.new(|_| Hint(name.clone())).into())
                });
            if d.binding(key).is_object() {
                spot = spot.child(
                    div()
                        .absolute()
                        .top_0()
                        .right_0()
                        .size(px(7.))
                        .rounded_full()
                        .bg(theme::live()),
                )
            }
            photo = photo.child(spot);
        }
        let left = col().flex_none().items_center().px_5().child(photo);
        let mut info=col().w_full().gap_3().pb_5().child(card().bg(linear_gradient(115.,linear_color_stop(rgb(0x173b55),0.),linear_color_stop(rgb(0x102035),1.)))
        .child(row().child(title(e.label(&d.selected))).child(div().flex_1())
            .when(d.binding(&d.selected).is_object(),|v|v.child(self.button("reset","Reset button",Style::Plain,cx,|s,cx|s.input_edit(Edit::Clear,cx)))))
        .child(div().text_color(theme::primary()).child(e.describe(&d.selected)))
        .child(note("Select a button on the photo. Green dots mark assignments. Editing sends no commands.")));
        let mut scope = row().child(self.button(
            "scope",
            "Default",
            if d.scope == Scope::Default {
                Style::Selected
            } else {
                Style::Plain
            },
            cx,
            |s, cx| s.input_change(cx, |e| e.draft.scope = Scope::Default),
        ));
        for (i, a) in e.hub.activities.iter().enumerate() {
            let target = Scope::Activity(a.id.clone());
            scope = scope.child(self.button(
                format!("when-{i}"),
                a.name.clone(),
                if d.scope == target {
                    Style::Selected
                } else {
                    Style::Plain
                },
                cx,
                move |s, cx| s.input_change(cx, |e| e.draft.scope = target.clone()),
            ));
        }
        info = info.child(
            card()
                .child(title("When this button works"))
                .child(scope)
                .child(note(
                    "Default applies unless the active activity has its own assignment.",
                )),
        );
        let mut tabs = row();
        for (tab, key) in [
            (Tab::Activities, "Activities"),
            (Tab::Matter, "Matter buttons"),
            (Tab::Devices, "Devices"),
        ] {
            tabs = tabs.child(self.button(
                key,
                key,
                if tab == e.tab {
                    Style::Selected
                } else {
                    Style::Plain
                },
                cx,
                move |s, cx| s.input_change(cx, |e| e.tab = tab.clone()),
            ));
        }
        let mut choices = card().gap_3().child(title("Choose an action")).child(tabs);
        match e.tab {
            Tab::Activities => {
                let mut options = row();
                for (i, a) in e.hub.activities.iter().enumerate() {
                    let id = a.id.clone();
                    options = options.child(self.button(
                        format!("start-{i}"),
                        format!("Start {}", a.name),
                        if d.binding(&d.selected)["activityId"] == id {
                            Style::Selected
                        } else {
                            Style::Plain
                        },
                        cx,
                        move |s, cx| s.input_edit(Edit::Start(id.clone()), cx),
                    ));
                }
                choices = choices.child(options.child(self.button(
                    "power-off",
                    "Stop current activity",
                    Style::Plain,
                    cx,
                    |s, cx| s.input_edit(Edit::Stop, cx),
                )))
            }
            Tab::Matter => {
                let buttons = targets(&e.hub);
                if !e.draft.plugins.matter_ready {
                    choices=choices.child(note("Open Matter in Setup and check that the bridge is running, then reopen this remote."))
                } else if buttons.is_empty() {
                    choices=choices.child(note("This bridge has no available buttons. Check its remote key settings and reopen after the bridge starts with the remote paired."))
                } else {
                    choices = choices.child(note(
                        "Choose a button here, then set its automation in your home app.",
                    ));
                    let mut options = row();
                    for (i, (label, c)) in buttons.into_iter().enumerate() {
                        options = options.child(self.button(
                            format!("matter-{i}"),
                            label,
                            if d.binding(&d.selected)["deviceId"] == c.device
                                && d.binding(&d.selected)["command"] == c.name
                            {
                                Style::Selected
                            } else {
                                Style::Plain
                            },
                            cx,
                            move |s, cx| s.input_edit(Edit::Bind(c.clone()), cx),
                        ))
                    }
                    choices = choices.child(options);
                }
            }
            Tab::Devices => {
                let mut devices = row();
                for (i, dev) in e
                    .hub
                    .devices
                    .iter()
                    .enumerate()
                    .filter(|(_, v)| !matter_device(&v.raw))
                {
                    let id = dev.id.clone();
                    devices = devices.child(self.button(
                        format!("dev-{i}"),
                        dev.name.clone(),
                        if d.target.device_id() == Some(&id) {
                            Style::Selected
                        } else {
                            Style::Plain
                        },
                        cx,
                        move |s, cx| {
                            s.query.update(cx, |f, cx| f.set_text("", cx));
                            s.input_change(cx, |e| e.draft.target = Target::Device(id.clone()))
                        },
                    ));
                }
                choices = choices.child(devices);
                if let Some(dev) = d.target.device_id().and_then(|id| e.hub.device(id)) {
                    let q = self.query.read(cx).text().to_lowercase();
                    let mut commands = row();
                    let mut count = 0;
                    for (i, c) in
                        dev.commands.iter().enumerate().filter(|(_, c)| {
                            d.can_map(dev, c) && c.name.to_lowercase().contains(&q)
                        })
                    {
                        let cmd = c.clone();
                        count += 1;
                        let label = if dev
                            .commands
                            .iter()
                            .filter(|other| other.name == c.name)
                            .count()
                            > 1
                        {
                            format!("{} · {}", c.name, c.subtitle())
                        } else {
                            c.name.clone()
                        };
                        commands = commands.child(self.button(
                            format!("cmd-{i}"),
                            label,
                            Style::Plain,
                            cx,
                            move |s, cx| s.input_edit(Edit::Bind(cmd.clone()), cx),
                        ))
                    }
                    choices = choices
                        .child(self.query.clone())
                        .child(commands)
                        .when(count == 0, |v| {
                            v.child(note("No matching commands can be mapped."))
                        })
                } else {
                    choices = choices.child(note("Add a device in Devices first."))
                }
            }
        }
        info = info.child(choices);
        if self.wide {
            root.child(
                div()
                    .flex()
                    .min_h_0()
                    .flex_1()
                    .gap_5()
                    .child(
                        div()
                            .id("plugin-photo")
                            .overflow_y_scroll()
                            .flex_none()
                            .min_h_0()
                            .child(left),
                    )
                    .child(
                        div()
                            .id("plugin-actions")
                            .min_w_0()
                            .min_h_0()
                            .flex_1()
                            .overflow_y_scroll()
                            .child(info),
                    ),
            )
        } else {
            root.child(
                div()
                    .id("plugin-small")
                    .min_h_0()
                    .flex_1()
                    .overflow_y_scroll()
                    .child(left)
                    .child(info),
            )
        }
    }
}
struct Hint(String);
impl Render for Hint {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        card().p_2().text_color(theme::text()).child(self.0.clone())
    }
}
