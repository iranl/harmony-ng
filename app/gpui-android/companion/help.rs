//! Local help is available before discovery, sign-in or a working network.
use super::{HngApp, Sheet};
use crate::{theme, ui, ui::Tone};
use gpui::{ClickEvent, Context, Div, div, prelude::*, px};

const SUPPORT: &str = "https://github.com/avias8/harmony-ng";
const PRIVACY: &str = include_str!("../PRIVACY.md");

pub(super) fn help_links(cx: &mut Context<HngApp>) -> Div {
    let mut row = div().flex().justify_center().gap_2().flex_wrap();
    for (title, panel) in [("Help", Sheet::AndroidHelp), ("Privacy", Sheet::Privacy)] {
        row = row.child(
            ui::button(title, title, Tone::Tonal)
                .text_color(theme::accent())
                .on_click(
                    cx.listener(move |this, _: &ClickEvent, _, cx| this.open_sheet(panel, cx)),
                ),
        );
    }
    row
}

impl HngApp {
    pub(super) fn about_android(&self, sheet: Sheet, cx: &mut Context<Self>) -> Div {
        let privacy = sheet == Sheet::Privacy;
        let mut body = div()
            .flex()
            .flex_col()
            .gap_3()
            .w_full()
            .max_w(px(640.))
            .mx_auto()
            .child(
                div()
                    .flex()
                    .items_center()
                    .justify_between()
                    .gap_2()
                    .child(ui::screen_title(if privacy {
                        "Privacy"
                    } else {
                        "Harmony-NG"
                    }))
                    .child(
                        ui::round_button("about-close", "close", theme::key(), theme::text()).on_click(
                            cx.listener(|this, _: &ClickEvent, _, cx| {
                                this.sheet = None;
                                cx.notify();
                            }),
                        ),
                    ),
            );
        if privacy {
            for paragraph in PRIVACY.lines().filter(|line| !line.trim().is_empty()) {
                if let Some(heading) = paragraph.strip_prefix("## ") {
                    body = body.child(ui::section_label(heading.to_owned()));
                } else if !paragraph.starts_with("# ") {
                    body = body.child(ui::subtitle(paragraph.to_owned()));
                }
            }
        } else {
            body = body.child(ui::subtitle(format!(
                "Android {} · GPUI",
                env!("CARGO_PKG_VERSION")
            )));
            for (title, help) in [
                (
                    "Find a Hub",
                    "Join the same local network as your Hub. Choose Search again or Enter address. Guest networks can prevent devices from finding one another.",
                ),
                (
                    "Use Companion",
                    "Choose a Hub, then an activity or a device. Use Hub details for Matter, plugins, remotes and account access. To leave the current activity running, use Back.",
                ),
                (
                    "Use Setup",
                    "Choose Open Harmony-NG Setup on the Hubs screen. Manage a Hub works over Wi-Fi. An installation also needs USB host support, an existing owner key and a trusted record for that Hub.",
                ),
                (
                    "Connect a cable",
                    "Use a USB data cable and a host adapter. Connect only one Hub or touchscreen. Select Allow USB when asked. Touchscreen updates require Android to provide a USB Ethernet connection.",
                ),
                (
                    "Keep a backup",
                    "Save the verified ZIP somewhere private before clearing app data or uninstalling. Check that the selected document provider allows the saved file to be reopened. Keep the original owner key separately.",
                ),
                (
                    "Report a problem",
                    "Include the app version, Android version and the step that failed. Remove addresses, names, pairing codes and account details. Never send a backup or private key.",
                ),
            ] {
                body = body
                    .child(ui::section_label(title))
                    .child(ui::subtitle(help));
            }
            body = body.child(
                ui::button("project", "Open project on GitHub", Tone::Tonal).on_click(cx.listener(
                    |_, _: &ClickEvent, _, cx| crate::platform_actions::open(cx, SUPPORT),
                )),
            );
        }
        body.child(
            ui::button("about-done", "Done", Tone::Filled).on_click(cx.listener(
                |this, _: &ClickEvent, _, cx| {
                    this.sheet = None;
                    cx.notify();
                },
            )),
        )
    }
}
