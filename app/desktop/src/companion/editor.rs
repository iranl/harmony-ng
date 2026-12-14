//! An editor is isolated from live controls. No actions from an edited
//! sequence are executed on the Hub when browsing, previewing or saving.
use super::*;
use crate::{
    edit::{self, Draft, Kind, DELAYS, OPTIONS, START, STOP},
    model::{number, text},
    ui::{
        button, caption, card, control, fill, icon_button, line, small, stack, step_text, warning,
        Style,
    },
};
use serde_json::json;

pub struct Editor {
    draft: Draft,
    unconfirmed: bool,
    unit: Option<String>,
    name: Entity<TextField>,
    order: Entity<TextField>,
    delays: [Entity<TextField>; 4],
    seq: &'static str,
    device: Option<String>,
    timing: Option<usize>,
    delay: Entity<TextField>,
    hold: Entity<TextField>,
    search: Entity<TextField>,
}

type Check<T> = Result<T, &'static str>;

fn input(label: &'static str, value: &str, cx: &mut Context<Companion>) -> Entity<TextField> {
    let editor = field(label, label, cx);
    set(&editor, value, cx);
    editor
}
fn integer(field: &Entity<TextField>, cx: &App) -> Check<i64> {
    field
        .read(cx)
        .text()
        .trim()
        .parse()
        .map_err(|_| "Use a whole number for each time or order.")
}

impl Editor {
    fn new(draft: Draft, unit: Option<String>, cx: &mut Context<Companion>) -> Self {
        let value = &draft.value;
        let name = input("Name", text(value, "name"), cx);
        let order = input(
            "Order",
            &number(&value["order"]).unwrap_or(1).to_string(),
            cx,
        );
        let delays = DELAYS.map(|(field, label, default, _)| {
            input(
                label,
                &number(&value[field]).unwrap_or(default).to_string(),
                cx,
            )
        });
        let search = field("Sequence command search", "Find a command", cx);
        cx.observe(&search, |_, _, cx| cx.notify()).detach();
        Self {
            draft,
            unconfirmed: false,
            unit,
            name,
            order,
            delays,
            seq: START,
            device: None,
            timing: None,
            delay: input("Delay in milliseconds", "1000", cx),
            hold: input("Hold in milliseconds", "0", cx),
            search,
        }
    }
    fn prepared(&self, cx: &App) -> Check<Draft> {
        if self.timing.is_some() {
            return Err("Apply the step timing or cancel that change first.");
        }
        let mut draft = self.draft.clone();
        draft.value["name"] = json!(self.name.read(cx).text().trim());
        match draft.kind {
            Kind::Activity => {
                let order = integer(&self.order, cx)?;
                if order != number(&draft.value["order"]).unwrap_or(1) || draft.original.is_none() {
                    draft.value["order"] = json!(order);
                }
            }
            Kind::Device => {
                for (field, (k, _, default, _)) in self.delays.iter().zip(DELAYS) {
                    let n = integer(field, cx)?;
                    if n != number(&draft.value[k]).unwrap_or(default) {
                        draft.value[k] = json!(n);
                    }
                }
            }
        }
        Ok(draft)
    }
    fn clear_step(&mut self, cx: &mut Context<Companion>) {
        self.device = None;
        self.timing = None;
        set(&self.search, "", cx);
        set(&self.delay, "1000", cx);
        set(&self.hold, "0", cx);
    }
}

impl Companion {
    pub fn open_editor(&mut self, new: bool, window: &mut Window, cx: &mut Context<Self>) {
        if !self.may_operate() {
            return;
        }
        let Some(hub) = self.hub.as_ref().filter(|h| h.admin) else {
            return;
        };
        let draft = if new {
            let order = hub
                .activities
                .iter()
                .filter_map(|a| number(&a.raw["order"]))
                .max()
                .unwrap_or(0);
            Ok(Draft::new(order.saturating_add(1)))
        } else {
            match &self.page {
                Page::Activity(k) => hub
                    .activity(k)
                    .ok_or("Refresh the activity list.")
                    .and_then(Draft::activity),
                Page::Device(k) => hub
                    .device(k)
                    .map(Draft::device)
                    .ok_or("Refresh the device list."),
                _ => return,
            }
        };
        match draft {
            Ok(draft) => {
                let editor = Editor::new(draft, hub.unit.clone(), cx);
                window.focus(&editor.name.read(cx).focus_handle(cx), cx);
                self.editor = Some(editor);
                self.sidebar = false;
                self.problem = None;
                self.feedback = None;
            }
            Err(msg) => self.problem = Some(msg.into()),
        }
        cx.notify();
    }
    fn change(
        &mut self,
        cx: &mut Context<Self>,
        action: impl FnOnce(&mut Editor, &mut Context<Self>) -> Check<()>,
    ) {
        if self.pending.is_some() {
            return;
        }
        if let Some(editor) = self.editor.as_mut() {
            self.problem = action(editor, cx).err().map(String::from);
            cx.notify();
        }
    }
    fn save(&mut self, cx: &mut Context<Self>) {
        if self.pending.is_some()
            || !self.online
            || !self.hub.as_ref().is_some_and(|h| h.admin && !h.state.busy)
        {
            return;
        }
        let Some(editor) = self.editor.as_ref().filter(|e| !e.unconfirmed) else {
            return;
        };
        let draft = match editor.prepared(cx) {
            Ok(draft) => draft,
            Err(msg) => {
                self.problem = Some(msg.into());
                cx.notify();
                return;
            }
        };
        let existing = draft.original.is_some();
        self.problem = None;
        let Some(client) = self.client.clone() else {
            if let Some(hub) = self.hub.as_mut() {
                match demo::save(hub, &draft) {
                    Ok(()) => {
                        self.editor = None;
                        if !existing {
                            if let Some(key) = hub
                                .activities
                                .iter()
                                .find(|a| number(&a.raw["id"]) == Some(hub.activities.len() as i64))
                            {
                                self.page = Page::Activity(key.id.clone());
                                self.follow = false;
                            }
                        }
                        self.feedback = Some(("Saved in this demo".into(), Instant::now()));
                    }
                    Err(msg) => self.problem = Some(msg.into()),
                }
            }
            cx.notify();
            return;
        };
        let unit = self.editor.as_ref().and_then(|editor| editor.unit.clone());
        self.pending = Some("Saving…");
        let session = self.session;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.save(&draft, unit.as_deref()) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if session != this.session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(()) => {
                        this.editor = None;
                        if !existing {
                            this.follow = false;
                            this.page = Page::Home;
                        }
                        this.feedback = Some(("Saved on the Hub".into(), Instant::now()));
                        this.refresh(cx);
                    }
                    Err(Error::SaveUnconfirmed) => {
                        if let Some(editor) = &mut this.editor {
                            editor.unconfirmed = true;
                        }
                        this.need_sync = true;
                    }
                    Err(e) => this.failed(e, cx),
                }
                cx.notify();
            });
        })
        .detach();
        cx.notify();
    }

    pub fn edit_view(&self, hub: &Hub, editor: &Editor, cx: &mut Context<Self>) -> AnyElement {
        let activity = editor.draft.kind == Kind::Activity;
        let narrow = self.width < 895.;
        let heading = if editor.draft.original.is_none() {
            "New activity"
        } else if activity {
            "Edit activity"
        } else {
            "Edit device"
        };
        let header = line()
            .flex_none()
            .px_4()
            .py_3()
            .bg(theme::nav())
            .gap_2()
            .child(
                div()
                    .flex_1()
                    .truncate()
                    .font_weight(FontWeight::SEMIBOLD)
                    .text_size(px(17.))
                    .child(heading),
            )
            .child(button(
                "discard",
                if editor.unconfirmed {
                    "Close"
                } else {
                    "Cancel"
                },
                Style::Normal,
                self.pending.is_none(),
                cx,
                |this, w, cx| {
                    this.editor = None;
                    this.problem = None;
                    w.focus(&this.pad, cx);
                    cx.notify();
                },
            ))
            .child(button(
                "save",
                self.pending.unwrap_or("Save"),
                Style::Accent,
                self.pending.is_none()
                    && self.online
                    && !hub.state.busy
                    && editor.timing.is_none()
                    && !editor.unconfirmed,
                cx,
                |this, _, cx| this.save(cx),
            ));
        let mut left = stack()
            .gap_4()
            .when(!narrow, |v| v.w(px(337.)).flex_none())
            .when(narrow, |v| v.w_full());
        left = left.child(
            card()
                .child(caption("NAME"))
                .child(editor.name.clone())
                .when(activity, |v| {
                    v.child(caption("DISPLAY ORDER  ·  1–99"))
                        .child(editor.order.clone())
                }),
        );
        if activity {
            let mut members = card()
                .child(caption("INCLUDED DEVICES"))
                .child(small("Choose the devices this activity uses."));
            for (i, d) in hub.devices.iter().enumerate() {
                let key = d.id.clone();
                members = members.child(toggle_row(
                    format!("member-select{i}"),
                    &d.name,
                    editor.draft.includes(&key),
                    cx,
                    move |this, _, cx| {
                        this.change(cx, |e, cx| {
                            e.draft.toggle(&key)?;
                            if e.device.as_ref() == Some(&key) {
                                e.clear_step(cx);
                            }
                            Ok(())
                        });
                    },
                ));
            }
            if hub.devices.is_empty() {
                members = members.child(small("Add devices in Harmony-NG Setup first."));
            }
            left = left.child(members);
        } else {
            let mut options = card().child(caption("BEHAVIOR"));
            for (k, label) in OPTIONS {
                let selected = editor.draft.value[k] == true;
                options = options.child(toggle_row(k, label, selected, cx, move |this, _, cx| {
                    this.change(cx, |e, _| {
                        e.draft.value[k] = json!(!selected);
                        Ok(())
                    });
                }));
            }
            left = left.child(options);
        }
        let right = if activity {
            self.sequence_view(hub, editor, cx)
        } else {
            self.device_view(editor, cx)
        };
        let layout = div()
            .flex()
            .w_full()
            .max_w(px(1050.))
            .items_start()
            .gap_4()
            .p_4()
            .when(narrow, |v| v.flex_col())
            .child(left)
            .child(
                stack()
                    .min_w_0()
                    .when(narrow, |v| v.w_full())
                    .when(!narrow, |v| v.flex_1())
                    .child(right),
            );
        stack()
            .size_full()
            .child(header)
            .when_some(self.problem.as_ref(), |v, p| v.child(warning(p)))
            .when(editor.unconfirmed, |v| {
                v.child(warning(&Error::SaveUnconfirmed.message()))
            })
            .when(
                self.need_sync && !editor.unconfirmed && self.problem.is_none(),
                |v| {
                    v.child(warning(
                        "The Hub changed. Saving will check for conflicting edits.",
                    ))
                },
            )
            .child(
                div()
                    .id("edit-scroll")
                    .overflow_y_scroll()
                    .flex_1()
                    .min_h_0()
                    .child(line().justify_center().child(layout)),
            )
            .into_any_element()
    }
    fn device_view(&self, editor: &Editor, cx: &mut Context<Self>) -> Div {
        let mut delays = card().child(caption("DELAYS IN MILLISECONDS"));
        for (field, (_, label, _, max)) in editor.delays.iter().zip(DELAYS) {
            delays = delays.child(
                line()
                    .w_full()
                    .justify_between()
                    .gap_2()
                    .child(
                        stack()
                            .flex_1()
                            .child(label)
                            .child(small(format!("0–{max} ms"))),
                    )
                    .child(div().w(px(112.)).child(field.clone())),
            );
        }
        let mut section = stack().gap_4().child(delays);
        if let Some(mask) = editor.draft.value["controlPort"]
            .as_i64()
            .filter(|v| (0..=7).contains(v))
        {
            let mut emitters = card().child(caption("IR EMITTERS"));
            for (bit, label) in [(1, "Hub"), (2, "Port 1"), (4, "Port 2")] {
                emitters = emitters.child(toggle_row(
                    format!("ir{bit}"),
                    label,
                    mask & bit != 0,
                    cx,
                    move |this, _, cx| {
                        this.change(cx, |e, _| {
                            e.draft.value["controlPort"] = json!(mask ^ bit);
                            Ok(())
                        });
                    },
                ));
            }
            section = section.child(emitters);
        }
        section
    }

    fn sequence_view(&self, hub: &Hub, editor: &Editor, cx: &mut Context<Self>) -> Div {
        let mut tabs = line().gap_2();
        for (s, label) in [(START, "Start"), (STOP, "Stop")] {
            tabs = tabs.child(button(
                s,
                label,
                if editor.seq == s {
                    Style::Selected
                } else {
                    Style::Normal
                },
                editor.timing.is_none(),
                cx,
                move |this, _, cx| {
                    this.change(cx, |e, cx| {
                        e.clear_step(cx);
                        e.seq = s;
                        Ok(())
                    });
                },
            ));
        }
        let seq = editor.seq;
        let steps = editor.draft.steps(seq);
        let mut section = card()
            .child(caption("ACTIVITY SEQUENCES"))
            .child(tabs)
            .child(small(
            "Steps run in order when the activity starts or stops. Editing here sends no commands.",
        ));
        if steps.is_empty() {
            section = section.child(small("No steps yet."));
        }
        for (i, row) in steps.iter().enumerate() {
            let mut buttons = line().gap_1();
            let unlocked = editor.timing.is_none();
            if matches!(text(row, "type"), "Command" | "BTCommand" | "Delay" | "") {
                buttons = buttons.child(icon_button(
                    format!("time{i}"),
                    "clock",
                    "Edit timing",
                    unlocked,
                    cx,
                    move |this, _, cx| {
                        this.change(cx, |e, cx| {
                            e.clear_step(cx);
                            e.timing = Some(i);
                            let row = &e.draft.steps(seq)[i];
                            set(
                                &e.delay,
                                &number(&row["delay"]).unwrap_or(0).to_string(),
                                cx,
                            );
                            set(&e.hold, &number(&row["hold"]).unwrap_or(0).to_string(), cx);
                            Ok(())
                        })
                    },
                ));
            }
            for (change, key, label, enable) in [
                (-1, "DirectionUp", "Move up", i > 0),
                (1, "DirectionDown", "Move down", i + 1 < steps.len()),
                (0, "close", "Remove step", true),
            ] {
                buttons = buttons.child(icon_button(
                    format!("step{i}-{change}"),
                    key,
                    label,
                    enable && unlocked,
                    cx,
                    move |this, _, cx| {
                        this.change(cx, |e, _| {
                            e.draft.move_or_delete(seq, i, change);
                            Ok(())
                        })
                    },
                ));
            }
            let compact = self.width < 640.;
            section = section.child(
                div()
                    .flex()
                    .flex_none()
                    .when(compact, |v| v.flex_col())
                    .when(!compact, |v| v.items_center())
                    .gap_2()
                    .p_2()
                    .rounded(px(11.))
                    .bg(theme::nav())
                    .child(
                        div()
                            .text_size(px(13.))
                            .when(!compact, |v| v.flex_1())
                            .child(format!("{}. {}", i + 1, step_text(row, hub))),
                    )
                    .child(buttons),
            );
            if editor.timing == Some(i) {
                section = section.child(
                    stack()
                        .gap_2()
                        .child(small("Delay after step (ms)"))
                        .child(editor.delay.clone())
                        .when(edit::can_hold(row), |v| {
                            v.child(small("Hold (ms)")).child(editor.hold.clone())
                        })
                        .child(
                            line()
                                .gap_2()
                                .child(button(
                                    "cancel-time",
                                    "Cancel",
                                    Style::Normal,
                                    true,
                                    cx,
                                    |this, _, cx| {
                                        this.change(cx, |e, cx| {
                                            e.clear_step(cx);
                                            Ok(())
                                        })
                                    },
                                ))
                                .child(button(
                                    "apply-time",
                                    "Apply",
                                    Style::Accent,
                                    true,
                                    cx,
                                    move |this, _, cx| {
                                        this.change(cx, |e, cx| {
                                            e.draft.timing(
                                                seq,
                                                i,
                                                integer(&e.delay, cx)?,
                                                integer(&e.hold, cx)?,
                                            )?;
                                            e.clear_step(cx);
                                            Ok(())
                                        })
                                    },
                                )),
                        ),
                );
            }
        }
        let mut body = stack().gap_4().child(section);
        if editor.timing.is_none() {
            let mut add = card().child(caption("ADD A STEP")).child(
                line()
                    .gap_2()
                    .child(div().flex_1().child(editor.delay.clone()))
                    .child(button(
                        "add-wait",
                        "Add delay (ms)",
                        Style::Normal,
                        true,
                        cx,
                        |this, _, cx| {
                            this.change(cx, |e, cx| {
                                let ms = integer(&e.delay, cx)?;
                                e.draft.add(e.seq, json!({"type":"Delay","delay":ms}))
                            })
                        },
                    )),
            );
            let mut devices = line().flex_wrap().gap_2();
            for (i, d) in hub
                .devices
                .iter()
                .enumerate()
                .filter(|(_, d)| editor.draft.includes(&d.id))
            {
                let key = d.id.clone();
                let selected = editor.device.as_ref() == Some(&key);
                devices = devices.child(button(
                    format!("choose-command{i}"),
                    d.name.clone(),
                    if selected {
                        Style::Selected
                    } else {
                        Style::Normal
                    },
                    true,
                    cx,
                    move |this, _, cx| {
                        this.change(cx, |e, cx| {
                            e.device = (!selected).then(|| key.clone());
                            set(&e.search, "", cx);
                            Ok(())
                        })
                    },
                ));
            }
            add = add
                .child(small("Choose an included device to add a command."))
                .child(devices);
            if let Some(d) = editor.device.as_ref().and_then(|k| hub.device(k)) {
                let query = editor.search.read(cx).text().trim().to_lowercase();
                let mut commands = stack().gap_1();
                for (i, c) in d.commands.iter().enumerate() {
                    let sub = c.subtitle();
                    let label = if sub.is_empty() {
                        c.name.clone()
                    } else {
                        format!("{} · {sub}", c.name)
                    };
                    if !label.to_lowercase().contains(&query) {
                        continue;
                    }
                    let mut step = c.body();
                    step["type"] = json!("Command");
                    let row = line()
                        .rounded(px(10.))
                        .bg(theme::key())
                        .px_3()
                        .py_2()
                        .gap_2()
                        .hover(|s| s.bg(theme::key_raised()))
                        .child(div().flex_1().truncate().child(label.clone()))
                        .child(icons::glyph("plus", icons::BLUE, 15.));
                    commands = commands.child(control(
                        row,
                        format!("append{i}"),
                        label,
                        d.distinct(c),
                        cx,
                        move |this, _, cx| {
                            this.change(cx, |e, cx| {
                                e.draft.add(e.seq, step.clone())?;
                                e.clear_step(cx);
                                Ok(())
                            })
                        },
                    ));
                }
                add = add.child(editor.search.clone()).child(
                    div()
                        .id("add-scroll")
                        .max_h(px(240.))
                        .overflow_y_scroll()
                        .child(commands),
                );
            }
            body = body.child(add);
        }
        body
    }
}

fn toggle_row(
    id: impl Into<SharedString>,
    label: &str,
    selected: bool,
    cx: &mut Context<Companion>,
    action: impl Fn(&mut Companion, &mut Window, &mut Context<Companion>) + 'static,
) -> AnyElement {
    let layout = line()
        .px_2()
        .py_2()
        .gap_2()
        .flex_none()
        .rounded(px(10.))
        .bg(if selected {
            theme::running()
        } else {
            theme::key()
        })
        .hover(|s| s.bg(theme::key_raised()))
        .child(
            line()
                .justify_center()
                .size(px(22.))
                .rounded(px(6.))
                .bg(if selected {
                    theme::primary()
                } else {
                    theme::nav()
                })
                .when(selected, |v| {
                    v.child(icons::glyph("check", icons::DARK, 15.))
                }),
        )
        .child(div().min_w_0().child(label.to_owned()))
        .child(fill());
    control(
        layout,
        id,
        format!("{} {label}", if selected { "Deselect" } else { "Select" }),
        true,
        cx,
        action,
    )
    .into_any_element()
}
