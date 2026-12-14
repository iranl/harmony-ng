use super::{Busy, HngApp, RemotesScreen, Stop, note_card, pairing, status_line};
use crate::app::hubs_screen::AfterOpen;
use crate::remote_art::remote_image;
use crate::theme::{self, size};
use crate::ui::{self, Tone};
use gpui::{
    AnyElement, ClickEvent, Context, Div, FontWeight, div, linear_color_stop, linear_gradient,
    prelude::*, px, relative, rgb,
};
use hng_remotes::{Kind, Model, Remote, text};

impl HngApp {
    pub(in crate::app) fn remotes_view(&self, width: f32, cx: &mut Context<Self>) -> AnyElement {
        let r = &self.remotes;
        let (dot, label) = match r.link {
            Some(true) => (theme::live(), "Live"),
            Some(false) => (theme::warning(), "Reconnecting"),
            None => (theme::muted(), "Connecting"),
        };
        let mut body = div()
            .w_full()
            .max_w(px(620.))
            .flex()
            .flex_col()
            .gap_3()
            .child(
                div()
                    .flex()
                    .items_center()
                    .justify_between()
                    .child(ui::screen_title("Remotes"))
                    .when(r.loaded, |d| d.child(status_line(dot, label))),
            );
        if r.busy.is_none() && !r.remotes.ps3_pairing {
            body = body.child(
                ui::button("remote-plugins", "Remote plugins", Tone::Tonal).on_click(
                    cx.listener(|this, _: &ClickEvent, _, cx| this.open_remote_plugins(cx)),
                ),
            );
        }
        if r.loaded && r.busy.is_none() && !r.remotes.ps3_pairing && r.confirm.is_none() {
            body = body.child(
                ui::button(
                    "radio-add",
                    if r.radio_prompt {
                        "Cancel"
                    } else {
                        "Pair Harmony remote"
                    },
                    Tone::Tonal,
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                    this.remotes.radio_prompt = !this.remotes.radio_prompt;
                    cx.notify();
                })),
            );
            if r.radio_prompt {
                body = body.child(ui::subtitle("Keep the remote nearby. After starting, hold Menu and Mute together or open RF Pairing on its touchscreen."))
                    .child(ui::button("radio-search","Start pairing",Tone::Filled)
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.pair_radio(cx))));
            }
        }
        if let Some(stop) = r.problem.as_ref().or(r.bt_issue.as_ref()) {
            body = body.child(self.remotes_error(stop, cx));
        }
        if !r.loaded {
            return body
                .when(r.problem.is_none(), |d| {
                    d.child(ui::subtitle("Checking paired remotes…"))
                })
                .into_any_element();
        }
        if r.link == Some(false) {
            body = body.child(ui::subtitle(
                "Live button feedback will resume when the Hub reconnects.",
            ));
        }
        if let Some(message) = &r.notice {
            body = body.child(status_line(theme::live(), message.clone()));
        }
        if r.bt_issue.is_none()
            && r.remotes.ps3.is_none()
            && !r.problem.as_ref().is_some_and(|s| s.sign_in)
        {
            body = body.child(self.ps3_card(cx));
        }

        let mut remotes = r.remotes.list();
        // Keep a newly paired remote in the same place as the pairing guide.
        remotes.sort_by_key(|remote| remote.kind != Kind::Ps3);
        if remotes.is_empty() && r.bt_issue.is_none() {
            body = body.child(note_card(
                "remote",
                "No paired remotes",
                "Choose Pair Harmony remote to get started.",
            ));
        } else if !remotes.is_empty() {
            body = body.child(
                div()
                    .flex()
                    .items_center()
                    .justify_between()
                    .pt_1()
                    .child(
                        div()
                            .text_color(theme::accent())
                            .text_size(px(size::SECTION))
                            .child(format!("Paired · {}", remotes.len())),
                    )
                    .when(r.link == Some(true), |d| {
                        d.child(ui::subtitle("Press a button to test it"))
                    }),
            );
            for (i, remote) in remotes.into_iter().enumerate() {
                body = body.child(self.remote_card(i, remote, width, cx));
            }
        }
        div().flex().justify_center().child(body).into_any_element()
    }

    fn remotes_error(&self, stop: &Stop, cx: &mut Context<Self>) -> Div {
        let sign_in = stop.sign_in;
        div()
            .flex()
            .flex_col()
            .gap_2()
            .child(note_card("alert", stop.title.clone(), stop.detail.clone()))
            .when(
                sign_in || !self.remotes.loaded || self.remotes.bt_issue.is_some(),
                |d| {
                    d.child(
                        ui::button(
                            "remotes-retry",
                            if sign_in {
                                "Sign in as admin"
                            } else {
                                "Refresh remotes"
                            },
                            Tone::Tonal,
                        )
                        .on_click(cx.listener(
                            move |this, _: &ClickEvent, _, cx| {
                                if sign_in {
                                    let from_home = this.home.remotes_from_home;
                                    this.remotes.stop();
                                    this.sign_in_for(AfterOpen::Remotes, cx);
                                    this.home.remotes_from_home = from_home;
                                } else {
                                    this.open_remotes(cx)
                                }
                            },
                        )),
                    )
                },
            )
    }

    fn ps3_card(&self, cx: &mut Context<Self>) -> Div {
        let r = &self.remotes;
        let looking = r.busy == Some(Busy::Pairing);
        let art = remote_image(
            Model::Ps3,
            206.,
            |key| key.names.iter().any(|n| matches!(*n, "start" | "select")),
            if looking { 0.78 } else { 0.28 },
            false,
        );
        let mut guide = div()
            .flex_1()
            .min_w_0()
            .flex()
            .flex_col()
            .gap_2()
            .child(
                div()
                    .text_color(theme::on_accent_container())
                    .text_size(px(size::SUBTITLE))
                    .child(if looking {
                        "Bluetooth · Pairing"
                    } else {
                        "Bluetooth"
                    }),
            )
            .child(
                div()
                    .text_size(px(size::SHEET_TITLE))
                    .font_weight(FontWeight::SEMIBOLD)
                    .child("PS3 Blu-ray remote"),
            )
            .child(
                div()
                    .text_size(px(size::SECTION))
                    .text_color(theme::on_accent_container())
                    .child(if looking {
                        "Keep holding START and ENTER near the Hub."
                    } else {
                        "Hold START and ENTER together until the light blinks, then tap Pair."
                    }),
            );
        if looking {
            let elapsed = r.pair_started.map(|ms| r.now().saturating_sub(ms) / 1000);
            let remaining = pairing::SEARCH_SECONDS.saturating_sub(elapsed.unwrap_or(0));
            let line = match elapsed {
                None => "Starting search…".into(),
                Some(_) if remaining == 0 => "Checking registration…".into(),
                Some(_) => format!("Searching… {remaining} s"),
            };
            guide = guide.child(
                div()
                    .flex()
                    .flex_col()
                    .gap_2()
                    .mt_2()
                    .child(
                        div()
                            .text_size(px(size::BODY))
                            .font_weight(FontWeight::MEDIUM)
                            .child(line),
                    )
                    .child(
                        div().h(px(5.)).rounded_full().bg(theme::key()).child(
                            div()
                                .h_full()
                                .rounded_full()
                                .bg(theme::accent())
                                .w(relative(
                                    1. - remaining as f32 / pairing::SEARCH_SECONDS as f32,
                                )),
                        ),
                    ),
            );
        } else {
            guide = guide.child(
                ui::button(
                    "ps3-pair",
                    if r.problem.is_some() {
                        "Try pairing again"
                    } else {
                        "Pair"
                    },
                    Tone::Filled,
                )
                .mt_1()
                .h(px(44.))
                .px_2()
                .when(!r.can_pair(), |b| b.opacity(0.5))
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.remote_pair_ps3(cx))),
            );
        }
        ui::hub_panel(0x135273).p_4().gap_4().child(guide).child(
            div()
                .w(px(70.))
                .flex_none()
                .flex()
                .justify_center()
                .child(art),
        )
    }

    fn remote_card(&self, i: usize, remote: &Remote, width: f32, cx: &mut Context<Self>) -> Div {
        let r = &self.remotes;
        let now = r.now();
        let heard = r.lights.glow(&remote.id, now);
        let confirming = r.confirm.as_deref() == Some(remote.id.as_str());
        let unpairing = matches!(&r.busy, Some(Busy::Unpairing(id)) if *id == remote.id);
        let display = remote.display_model();
        let wide = display == Model::SmartKeyboard;
        let max_height = (width * 0.55).clamp(170., 264.);
        let (art_width, height) = if wide {
            // Fit the whole drawing above the controls, including on compact phones.
            display.design().fit(width.min(620.) - 66., max_height)
        } else {
            (max_height * 0.49, max_height)
        };
        let art = remote_image(
            display,
            height,
            |key| {
                key.names
                    .iter()
                    .any(|name| r.lights.lit(&remote.id, name, now))
            },
            heard,
            confirming || unpairing,
        );
        let mut info = div().flex_1().min_w_0().flex().flex_col().gap_2().child(
            div()
                .font_weight(FontWeight::SEMIBOLD)
                .text_size(px(18.))
                .child(remote.name.clone()),
        );
        if confirming {
            info = info
                .child(
                    div()
                        .text_color(theme::on_power())
                        .child(text::UNPAIR_SHORT.0),
                )
                .child(ui::subtitle(text::UNPAIR_SHORT.1))
                .child(
                    ui::button(("remote-keep", i), text::KEEP, Tone::Tonal)
                        .h(px(44.))
                        .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                            this.remotes.confirm = None;
                            cx.notify()
                        })),
                )
                .child(
                    ui::button(("remote-yes", i), text::UNPAIR, Tone::Power)
                        .h(px(44.))
                        .on_click(
                            cx.listener(|this, _: &ClickEvent, _, cx| this.remote_unpair(cx)),
                        ),
                );
        } else {
            let id = remote.id.clone();
            let connection = match remote.kind {
                _ if heard > 0. => "Button received".into(),
                Kind::Rf { slot } => format!("Radio · Slot {slot}"),
                _ if remote.connected => "Bluetooth · Connected".into(),
                _ => "Bluetooth · Asleep".into(),
            };
            info = info
                .child(status_line(
                    if heard > 0. {
                        theme::accent()
                    } else if remote.connected {
                        theme::live()
                    } else {
                        theme::muted()
                    },
                    connection,
                ))
                .when_some(remote.battery, |d, b| {
                    d.child(ui::subtitle(format!(
                        "{}% battery{}",
                        b.percent,
                        if b.charging { " · Charging" } else { "" }
                    )))
                })
                .child(r.key_feedback(remote, heard > 0.))
                .when(
                    hng_input_editor::supported(remote) && r.busy.is_none(),
                    |d| {
                        let slot = match remote.kind {
                            Kind::Rf { slot } => slot,
                            _ => 0,
                        };
                        d.child(
                            ui::button(("map-input", i), "Map buttons", Tone::Tonal).on_click(
                                cx.listener(move |this, _: &ClickEvent, _, cx| {
                                    this.open_native_sheet(Some(slot), cx)
                                }),
                            ),
                        )
                    },
                )
                .child(
                    div().flex().child(
                        div()
                            .id(("remote-unpair", i))
                            .flex()
                            .items_center()
                            .gap_2()
                            .h(px(44.))
                            .text_size(px(size::SECTION))
                            .text_color(theme::muted())
                            .child(ui::icon("minus", 16., theme::muted()))
                            .child(if unpairing {
                                text::UNPAIRING
                            } else {
                                text::UNPAIR
                            })
                            .when(r.busy.is_some() || r.confirm.is_some(), |d| d.opacity(0.55))
                            .active(|s| s.opacity(0.6))
                            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                                this.remote_uncheck(id.clone(), cx)
                            })),
                    ),
                );
        }
        if let Some(label) = text::layout_switch(remote).filter(|_| !confirming && !unpairing) {
            let id = remote.id.clone();
            info = info.child(
                ui::button(("keyboard-layout", i), label, Tone::Tonal)
                    .h(px(44.))
                    .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                        this.remotes.remotes.toggle_keyboard(&id);
                        this.remotes.last_keys.remove(&id);
                        cx.notify();
                    })),
            );
        }
        div()
            .flex()
            .when(wide, |d| d.flex_col())
            .items_center()
            .gap_4()
            .p_4()
            .rounded(px(24.))
            .border_1()
            .border_color(if heard > 0. {
                theme::accent()
            } else {
                theme::border()
            })
            .bg(linear_gradient(
                110.,
                linear_color_stop(rgb(0x22344d), 0.),
                linear_color_stop(theme::card(), 0.65),
            ))
            .child(
                div()
                    .w(px(art_width))
                    .flex_none()
                    .flex()
                    .justify_center()
                    .child(art),
            )
            .child(info.when(wide, |d| d.flex_none().w_full()))
    }
}

impl RemotesScreen {
    fn key_feedback(&self, remote: &Remote, heard: bool) -> Div {
        let key = self.last_keys.get(&remote.id);
        let color = if heard {
            theme::on_accent_container()
        } else {
            theme::muted()
        };
        div()
            .flex()
            .items_center()
            .gap_2()
            .mt_1()
            .px_3()
            .h(px(42.))
            .rounded(px(12.))
            .bg(if heard {
                theme::accent_container()
            } else {
                theme::field()
            })
            .child(ui::icon("signal", 18., color))
            .child(
                div()
                    .min_w_0()
                    .truncate()
                    .text_size(px(size::SECTION))
                    .text_color(color)
                    .child(match key {
                        Some(name) if heard => name.clone(),
                        Some(name) => format!("Last · {name}"),
                        None if heard => "Button received".into(),
                        None if self.link != Some(true) => "Live test offline".into(),
                        None => "Waiting for a key".into(),
                    }),
            )
    }
}
