//! A chosen device's remote, laid out for its kind (`profiles`). Every layout reads the same way:
//! the device's card (what it is, what a source reports, its power), then what that kind of device
//! is used for most, in even tiles, then the keypad. A receiver's page scrolls through its sound
//! modes, sources, levels and options with its volume docked above the tabs. Whatever does not
//! fit is one tap away under More, a sheet of every command by group.

use gpui::{
    AnyElement, ClickEvent, Context, Div, FontWeight, ParentElement, SharedString, Stateful,
    Styled, div, prelude::*, px,
};

use super::{HngApp, Sheet};
use crate::haptics;
use crate::hub::Device;
use crate::keypad::{Binding, Key};
use crate::profiles::{self, Choice, Kind, Panel};
use crate::theme::{self, size};
use crate::ui;

const GAP: f32 = 8.;
const TILE_H: f32 = 48.;

impl HngApp {
    /// The Buttons mode of a chosen device. `transport` and `keypad` are the remote's own, used by
    /// the layouts that keep them.
    pub(super) fn device_panel(
        &mut self,
        device: &Device,
        transport: Div,
        keypad: Div,
        width: f32,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let kind = profiles::kind(device);
        let panel = profiles::panel(device, kind);
        let inner = width - 32.;
        let hub_buttons = {
            let buttons = self.keymap.setup().buttons.clone();
            (!buttons.is_empty()).then(|| self.setup_buttons("dbtn", &buttons, width, cx))
        };
        let any_transport = [Key::Rewind, Key::Play, Key::Pause, Key::FastForward]
            .iter()
            .any(|&k| self.keymap.binding(k).is_some());
        let card = self.device_card(device, kind, &panel, cx);
        let col = div()
            .flex()
            .flex_col()
            .gap_3()
            .children(hub_buttons)
            .children(card);

        match kind {
            Kind::Receiver => {
                let current = self.reported_input(device);
                col.when(!panel.modes.is_empty(), |d| {
                    d.child(section(
                        "Sound mode",
                        self.tiles(device, "mode", &panel.modes, 3, true, None, inner, cx),
                    ))
                })
                .when(!panel.inputs.is_empty(), |d| {
                    d.child(section(
                        "Source",
                        self.tiles(
                            device,
                            "src",
                            &panel.inputs,
                            3,
                            false,
                            current.as_deref(),
                            inner,
                            cx,
                        ),
                    ))
                })
                .when(!panel.steppers.is_empty(), |d| {
                    d.child(section("Levels", self.steppers(device, &panel, cx)))
                })
                .when(!panel.options.is_empty(), |d| {
                    d.child(section(
                        "Options",
                        self.tiles(device, "opt", &panel.options, 3, false, None, inner, cx),
                    ))
                })
                .when(!panel.zones.is_empty(), |d| {
                    d.child(section(
                        "Zones",
                        self.tiles(device, "zone", &panel.zones, 3, false, None, inner, cx),
                    ))
                })
                .when(
                    self.keymap.binding(Key::Up).is_some()
                        || self.keymap.binding(Key::Menu).is_some(),
                    |d| d.child(section("Setup menu", self.menu_pad(cx))),
                )
                .when(!panel.rest.is_empty(), |d| {
                    d.child(section(
                        "More commands",
                        self.tiles(device, "rest", &panel.rest, 3, false, None, inner, cx),
                    ))
                })
                .into_any_element()
            }

            Kind::Disc => col
                .children(self.primary_grid(device, kind, &panel, 1, inner, cx))
                .child(div().flex_1())
                .child(self.disc_transport(device, &panel, cx))
                .child(keypad)
                .into_any_element(),

            Kind::Display => col
                .children(self.inputs_row(device, &panel, cx))
                .children(self.primary_grid(
                    device,
                    kind,
                    &panel,
                    if any_transport { 1 } else { 2 },
                    inner,
                    cx,
                ))
                .child(div().flex_1())
                .when(any_transport, |d| d.child(transport))
                .child(keypad)
                .into_any_element(),

            Kind::Streamer | Kind::Tuner | Kind::Game | Kind::Other => col
                .children(self.primary_grid(
                    device,
                    kind,
                    &panel,
                    if any_transport { 1 } else { 2 },
                    inner,
                    cx,
                ))
                .child(div().flex_1())
                .when(any_transport, |d| d.child(transport))
                .child(keypad)
                .into_any_element(),
        }
    }

    /// What sits in place of a rocker the chosen device has no use for: a disc player's Pause and
    /// Stop, either side of the D-pad.
    pub(super) fn keypad_side(&self, left: bool, cx: &mut Context<Self>) -> Option<AnyElement> {
        let device = self.page_device()?;
        if profiles::kind(&device) != Kind::Disc {
            return None;
        }
        Some(if left {
            self.round_key(Key::Pause, "pause", 56., cx)
        } else {
            self.round_key(Key::Stop, "stop", 56., cx)
        })
    }

    /// A receiver's volume, docked above the tabs while its layout is open.
    pub(super) fn receiver_dock(&mut self, cx: &mut Context<Self>) -> Option<Div> {
        if self.screen != super::Screen::Remote || self.shown_mode() != super::Mode::Buttons {
            return None;
        }
        let device = self.page_device()?;
        if profiles::kind(&device) != Kind::Receiver {
            return None;
        }
        Some(
            div()
                .flex_none()
                .px_4()
                .pt_2()
                .pb_2()
                .bg(theme::canvas())
                .border_t_1()
                .border_color(theme::border())
                .child(self.volume_card(&device, cx)),
        )
    }

    /// Every command of the chosen device, by group: the More sheet of a device's layout.
    pub(super) fn device_sheet(&mut self, width: f32, cx: &mut Context<Self>) -> Div {
        let Some(device) = self.page_device() else {
            return div();
        };
        let kind = profiles::kind(&device);
        let panel = profiles::panel(&device, kind);
        let inner = width - 32.;
        let current = self.reported_input(&device);
        let mut body = div().flex().flex_col().gap_4().child(
            div()
                .flex()
                .flex_col()
                .gap_1()
                .child(super::sheet_title(device.name.clone()))
                .child(ui::subtitle(profiles::kind_label(&device, kind))),
        );
        for (g, (title, list)) in panel.groups(kind).into_iter().enumerate() {
            let lit = (g == 0 && !panel.inputs.is_empty())
                .then_some(current.as_deref())
                .flatten();
            body = body.child(section(
                title,
                self.tiles(&device, sheet_prefix(g), &list, 3, false, lit, inner, cx),
            ));
        }
        if !panel.steppers.is_empty() {
            body = body.child(section("Levels", self.steppers(&device, &panel, cx)));
        }
        body
    }

    fn reported_input(&self, device: &Device) -> Option<String> {
        self.device_states.get(&device.id)?.input.clone()
    }

    fn binding_for(device: &Device, command: &str) -> Binding {
        Binding {
            device_id: device.id.clone(),
            device_name: device.name.clone(),
            command: command.to_string(),
            from_setup: true,
        }
    }

    /// A button that sends one command.
    fn command_button(
        &self,
        device: &Device,
        id: SharedString,
        label: String,
        command: String,
        cx: &mut Context<Self>,
    ) -> Stateful<Div> {
        let binding = Self::binding_for(device, &command);
        div()
            .id(id)
            .flex()
            .items_center()
            .justify_center()
            .active(|s| s.opacity(0.7))
            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                haptics::tap();
                this.send_tap(&label, &binding);
                cx.notify();
            }))
    }

    /// The head of a device's remote: what it is and what a source reports, with its power on the
    /// right. Left out when it would say nothing (no power, no state).
    fn device_card(
        &self,
        device: &Device,
        kind: Kind,
        panel: &Panel,
        cx: &mut Context<Self>,
    ) -> Option<Div> {
        let state = self.device_states.get(&device.id);
        let facts = state.map(|s| s.facts().join(" · ")).unwrap_or_default();
        let has_power =
            panel.power_on.is_some() || panel.power_off.is_some() || panel.power_toggle.is_some();
        if !has_power && panel.eject.is_none() && facts.is_empty() {
            return None;
        }
        let powered = state.and_then(|s| s.power.clone());
        let on = powered.as_deref() == Some("on");
        let icon = match kind {
            Kind::Receiver => "volume",
            Kind::Disc => "movie",
            Kind::Streamer => "start",
            Kind::Tuner => "list",
            Kind::Game => "game",
            Kind::Display | Kind::Other => "tv",
        };
        Some(
            div()
                .flex()
                .items_center()
                .gap_3()
                .p_2()
                .pr_2()
                .rounded(px(20.))
                .bg(theme::card())
                .child(ui::icon_tile(icon, on))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .flex_col()
                        .child(
                            div()
                                .font_weight(FontWeight::MEDIUM)
                                .truncate()
                                .child(profiles::kind_label(device, kind)),
                        )
                        .when(!facts.is_empty(), |d| {
                            d.child(
                                div()
                                    .text_size(px(size::CAPTION))
                                    .text_color(theme::muted())
                                    .truncate()
                                    .child(facts.clone()),
                            )
                        }),
                )
                .child(self.power_control(device, panel, powered.as_deref(), cx)),
        )
    }

    /// On and Off as one segmented control (the reported one lit), or a single power key; Eject
    /// beside it when the device has one.
    fn power_control(
        &self,
        device: &Device,
        panel: &Panel,
        powered: Option<&str>,
        cx: &mut Context<Self>,
    ) -> Div {
        let mut out = div().flex().items_center().gap_2();
        if panel.power_on.is_some() || panel.power_off.is_some() {
            let mut track = div().flex().p_1().gap_1().rounded_full().bg(theme::key());
            for (id, label, cmd, lit_when, lit_bg, lit_fg) in [
                (
                    "pw-on",
                    "On",
                    panel.power_on.as_ref(),
                    "on",
                    theme::accent_container(),
                    theme::on_accent_container(),
                ),
                (
                    "pw-off",
                    "Off",
                    panel.power_off.as_ref(),
                    "off",
                    theme::key_raised(),
                    theme::text(),
                ),
            ] {
                let Some(cmd) = cmd else { continue };
                let lit = powered == Some(lit_when);
                track = track.child(
                    self.command_button(device, id.into(), label.into(), cmd.clone(), cx)
                        .h(px(34.))
                        .px_4()
                        .rounded_full()
                        .text_size(px(size::SUBTITLE))
                        .when(lit, |d| {
                            d.bg(lit_bg)
                                .text_color(lit_fg)
                                .font_weight(FontWeight::MEDIUM)
                        })
                        .when(!lit, |d| d.text_color(theme::text()))
                        .child(label),
                );
            }
            out = out.child(track);
        } else if let Some(toggle) = &panel.power_toggle {
            out = out.child(
                self.command_button(
                    device,
                    "pw-toggle".into(),
                    "Power".into(),
                    toggle.clone(),
                    cx,
                )
                .size(px(42.))
                .rounded_full()
                .bg(theme::power())
                .child(ui::icon("power", 20., theme::on_power())),
            );
        }
        if let Some(eject) = &panel.eject {
            out = out.child(
                self.command_button(device, "eject".into(), "Eject".into(), eject.clone(), cx)
                    .size(px(42.))
                    .rounded_full()
                    .bg(theme::key())
                    .child(ui::icon("eject", 20., theme::text())),
            );
        }
        out
    }

    /// A display's inputs, as one segmented control: the reported one lit. Past four, the last
    /// segment opens the sheet with them all (the reported one is always among those shown).
    fn inputs_row(&self, device: &Device, panel: &Panel, cx: &mut Context<Self>) -> Option<Div> {
        if panel.inputs.is_empty() {
            return None;
        }
        let current = self.reported_input(device);
        let max = 4;
        let more = panel.inputs.len() > max;
        let room = if more { max - 1 } else { panel.inputs.len() };
        let mut shown: Vec<Choice> = panel.inputs[..room].to_vec();
        if let Some(c) = panel
            .inputs
            .iter()
            .find(|c| profiles::is_current(c, current.as_deref()))
            && !shown.contains(c)
        {
            shown[room - 1] = c.clone();
        }
        let mut track = div().flex().p_1().gap_1().rounded(px(18.)).bg(theme::key());
        for (i, c) in shown.iter().enumerate() {
            let lit = profiles::is_current(c, current.as_deref());
            track = track.child(
                self.command_button(
                    device,
                    format!("in-{i}").into(),
                    c.label.clone(),
                    c.command.clone(),
                    cx,
                )
                .flex_1()
                .min_w_0()
                .h(px(40.))
                .px_1()
                .rounded(px(14.))
                .when(lit, |d| d.bg(theme::accent_container()))
                .child(
                    div()
                        .truncate()
                        .text_size(px(size::SUBTITLE))
                        .text_color(if lit {
                            theme::on_accent_container()
                        } else {
                            theme::text()
                        })
                        .when(lit, |d| d.font_weight(FontWeight::MEDIUM))
                        .child(c.label.clone()),
                ),
            );
        }
        if more {
            track = track.child(
                div()
                    .id("in-all")
                    .flex_1()
                    .h(px(40.))
                    .flex()
                    .items_center()
                    .justify_center()
                    .gap_1()
                    .rounded(px(14.))
                    .active(|s| s.opacity(0.7))
                    .text_size(px(size::SUBTITLE))
                    .text_color(theme::muted())
                    .child("All")
                    .child(ui::icon("chevron-down", 16., theme::muted()))
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                        this.open_sheet(Sheet::Device, cx)
                    })),
            );
        }
        Some(track)
    }

    /// The kind's most used controls after power, one row of even tiles; when there are more, the
    /// last tile opens the sheet of every command. A tuner keeps a tile for its number pad.
    fn primary_grid(
        &self,
        device: &Device,
        kind: Kind,
        panel: &Panel,
        rows: usize,
        inner: f32,
        cx: &mut Context<Self>,
    ) -> Option<Div> {
        let items = panel.primary(kind);
        let numbers = kind == Kind::Tuner && self.keymap.binding(Key::Number(1)).is_some();
        let cols = 3;
        let reserve = usize::from(numbers);
        let hidden_inputs = kind == Kind::Display && panel.inputs.len() > 4;
        let slots = cols * rows;
        let more = items.len() + reserve > slots || hidden_inputs;
        let room = if more {
            slots - 1 - reserve
        } else {
            items.len()
        };
        if room == 0 && !more && !numbers {
            return None;
        }
        let w = tile_width(inner, cols);
        let mut grid = div().flex().flex_wrap().gap_2();
        for (i, c) in items.iter().take(room).enumerate() {
            grid = grid.child(tile(
                self.command_button(
                    device,
                    format!("top-{i}").into(),
                    c.label.clone(),
                    c.command.clone(),
                    cx,
                ),
                w,
                &c.label,
                None,
                false,
            ));
        }
        if numbers {
            grid = grid.child(
                tile(div().id("numbers"), w, "123", None, false)
                    .active(|s| s.opacity(0.7))
                    .on_click(
                        cx.listener(|this, _: &ClickEvent, _, cx| this.open_sheet(Sheet::More, cx)),
                    ),
            );
        }
        if more {
            grid = grid.child(
                div()
                    .id("device-more")
                    .w(px(w))
                    .h(px(TILE_H))
                    .flex()
                    .items_center()
                    .justify_center()
                    .gap_2()
                    .rounded(px(14.))
                    .border_1()
                    .border_color(theme::border())
                    .active(|s| s.opacity(0.7))
                    .child(ui::icon("more", 18., theme::muted()))
                    .child(
                        div()
                            .text_size(px(size::SUBTITLE))
                            .text_color(theme::muted())
                            .child("More"),
                    )
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                        this.open_sheet(Sheet::Device, cx)
                    })),
            );
        }
        Some(grid)
    }

    /// Choices as a grid of even tiles, `cols` to a row; the current one (a reported source) lit.
    #[allow(clippy::too_many_arguments)]
    fn tiles(
        &self,
        device: &Device,
        prefix: &'static str,
        choices: &[Choice],
        cols: usize,
        icons: bool,
        current: Option<&str>,
        inner: f32,
        cx: &mut Context<Self>,
    ) -> Div {
        let w = tile_width(inner, cols);
        let mut grid = div().flex().flex_wrap().gap_2();
        for (i, c) in choices.iter().enumerate() {
            let icon = icons.then(|| profiles::mode_icon(c).unwrap_or("volume"));
            grid = grid.child(tile(
                self.command_button(
                    device,
                    format!("{prefix}-{i}").into(),
                    c.label.clone(),
                    c.command.clone(),
                    cx,
                ),
                w,
                &c.label,
                icon,
                profiles::is_current(c, current),
            ));
        }
        grid
    }

    /// The receiver's volume: a wide − and +, the level a source reports between them, and mute.
    fn volume_card(&self, device: &Device, cx: &mut Context<Self>) -> Div {
        let state = self.device_states.get(&device.id);
        let muted = state.and_then(|s| s.muted) == Some(true);
        let level = state
            .and_then(|s| s.volume)
            .map(|v| format!("{}", (v * 100.).round() as i64));
        let side = |this: &Self, key: Key, icon: &'static str, cx: &mut Context<Self>| {
            let el = div()
                .size(px(52.))
                .flex_none()
                .flex()
                .items_center()
                .justify_center()
                .rounded_full()
                .bg(theme::key_raised())
                .child(ui::icon(icon, 26., theme::text()));
            this.wire(el, key, |d| d.bg(theme::outline()), cx)
        };
        let mute = {
            let el = div()
                .h(px(30.))
                .px_3()
                .flex()
                .items_center()
                .gap_2()
                .rounded_full()
                .bg(if muted {
                    theme::power()
                } else {
                    theme::key_raised()
                })
                .child(ui::icon(
                    "mute",
                    18.,
                    if muted {
                        theme::on_power()
                    } else {
                        theme::text()
                    },
                ))
                .child(
                    div()
                        .text_size(px(size::CAPTION))
                        .text_color(if muted {
                            theme::on_power()
                        } else {
                            theme::text()
                        })
                        .child(if muted { "Muted" } else { "Mute" }),
                );
            self.wire(el, Key::Mute, |d| d.bg(theme::outline()), cx)
        };
        div()
            .p_2()
            .flex()
            .items_center()
            .gap_3()
            .rounded(px(26.))
            .bg(theme::key())
            .child(side(self, Key::VolumeDown, "minus", cx))
            .child(
                div()
                    .flex_1()
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap_1()
                    .child(
                        div()
                            .flex()
                            .items_baseline()
                            .gap_1()
                            .child(
                                div()
                                    .text_size(px(26.))
                                    .font_weight(FontWeight::MEDIUM)
                                    .child(level.clone().unwrap_or_else(|| "Volume".into())),
                            )
                            .when(level.is_some(), |d| {
                                d.child(
                                    div()
                                        .text_size(px(size::CAPTION))
                                        .text_color(theme::muted())
                                        .child("volume"),
                                )
                            }),
                    )
                    .child(mute),
            )
            .child(side(self, Key::VolumeUp, "plus", cx))
    }

    /// Levels, one to a row: the name, then − and +.
    fn steppers(&self, device: &Device, panel: &Panel, cx: &mut Context<Self>) -> Div {
        let mut list = div()
            .flex()
            .flex_col()
            .rounded(px(20.))
            .bg(theme::card())
            .overflow_hidden();
        for (i, s) in panel.steppers.iter().enumerate() {
            let button = |this: &Self,
                          id: String,
                          cmd: &str,
                          icon: &'static str,
                          label: String,
                          cx: &mut Context<Self>| {
                this.command_button(device, id.into(), label, cmd.to_string(), cx)
                    .size(px(40.))
                    .rounded_full()
                    .bg(theme::key())
                    .child(ui::icon(icon, 18., theme::text()))
            };
            list = list.child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .px_4()
                    .py_2()
                    .when(i > 0, |d| d.border_t_1().border_color(theme::border()))
                    .child(div().flex_1().child(s.label.clone()))
                    .child(button(
                        self,
                        format!("step-{i}-down"),
                        &s.down,
                        "minus",
                        format!("{} −", s.label),
                        cx,
                    ))
                    .child(button(
                        self,
                        format!("step-{i}-up"),
                        &s.up,
                        "plus",
                        format!("{} +", s.label),
                        cx,
                    )),
            );
        }
        list
    }

    /// A disc player's transport: chapters either side, Play raised in the middle. Pause and Stop
    /// sit beside the D-pad (`keypad_side`).
    fn disc_transport(&self, device: &Device, panel: &Panel, cx: &mut Context<Self>) -> Div {
        let flat = |this: &Self, key: Key, icon: &'static str, cx: &mut Context<Self>| {
            let el = div()
                .flex_1()
                .h(px(48.))
                .flex()
                .items_center()
                .justify_center()
                .rounded_full()
                .child(ui::icon(icon, 24., theme::text()));
            this.wire(el, key, |d| d.bg(theme::key_raised()), cx)
        };
        let chapter = |this: &Self,
                       id: &'static str,
                       cmd: Option<&String>,
                       icon: &'static str,
                       label: &'static str,
                       cx: &mut Context<Self>| match cmd {
            Some(cmd) => this
                .command_button(device, id.into(), String::from(label), cmd.clone(), cx)
                .flex_1()
                .h(px(48.))
                .rounded_full()
                .child(ui::icon(icon, 24., theme::text()))
                .into_any_element(),
            None => div().into_any_element(),
        };
        let play = {
            let el = div()
                .size(px(56.))
                .flex_none()
                .flex()
                .items_center()
                .justify_center()
                .rounded_full()
                .bg(theme::key_raised())
                .child(ui::icon("play", 28., theme::text()));
            self.wire(el, Key::Play, |d| d.bg(theme::outline()), cx)
        };
        let (previous, next) = match &panel.chapters {
            Some((p, n)) => (Some(p), Some(n)),
            None => (None, None),
        };
        div().child(
            div()
                .h(px(64.))
                .p_1()
                .flex()
                .items_center()
                .gap_1()
                .rounded_full()
                .bg(theme::key())
                .child(chapter(
                    self,
                    "ch-prev",
                    previous,
                    "skip-back",
                    "Previous",
                    cx,
                ))
                .child(flat(self, Key::Rewind, "rewind", cx))
                .child(play)
                .child(flat(self, Key::FastForward, "forward", cx))
                .child(chapter(self, "ch-next", next, "skip-forward", "Next", cx)),
        )
    }

    /// A receiver's setup menu: a small D-pad, with Back and Menu.
    fn menu_pad(&self, cx: &mut Context<Self>) -> Div {
        div()
            .flex()
            .items_center()
            .justify_center()
            .gap_4()
            .child(self.round_key(Key::Back, "back", 52., cx))
            .child(self.dpad(176., cx))
            .child(self.round_key(Key::Menu, "menu", 52., cx))
    }
}

fn section(title: &'static str, body: Div) -> Div {
    div()
        .flex()
        .flex_col()
        .gap_2()
        .child(ui::section_label(title))
        .child(body)
}

fn tile_width(inner: f32, cols: usize) -> f32 {
    ((inner - GAP * (cols as f32 - 1.)) / cols as f32).floor()
}

/// One even tile: the label (with its icon above, for a mode), lit when it is the current one.
fn tile(
    el: Stateful<Div>,
    w: f32,
    label: &str,
    icon: Option<&'static str>,
    lit: bool,
) -> Stateful<Div> {
    let fg = if lit {
        theme::on_accent_container()
    } else {
        theme::text()
    };
    el.w(px(w))
        .h(px(if icon.is_some() { 64. } else { TILE_H }))
        .px_2()
        .flex()
        .flex_col()
        .items_center()
        .justify_center()
        .gap_1()
        .rounded(px(14.))
        .bg(if lit {
            theme::accent_container()
        } else {
            theme::key()
        })
        .when_some(icon, |d, icon| d.child(ui::icon(icon, 20., fg)))
        .child(
            div()
                .max_w_full()
                .truncate()
                .text_size(px(size::SUBTITLE))
                .text_color(fg)
                .when(lit, |d| d.font_weight(FontWeight::MEDIUM))
                .child(label.to_string()),
        )
}

/// Ids for the sheet's groups, apart from the layout's.
fn sheet_prefix(group: usize) -> &'static str {
    [
        "sh0", "sh1", "sh2", "sh3", "sh4", "sh5", "sh6", "sh7", "sh8",
    ][group.min(8)]
}
