//! The Hub only exposes initial codes to Setup via the owner's SSH session.
//! Decode the owner's setup text locally. Never log, persist or upload a payload.
use super::*;
use hng_plugins::matter;
use hng_plugins::text::HomeApp;

pub(super) struct Recovery {
    input: Entity<TextInput>,
    codes: Option<(String, Option<matter::Qr>)>,
    invalid: bool,
    /// The home app whose steps are shown. Nothing is preselected: either works, and both can
    /// share the bridge (docs/PLUGIN_LIBRARY.md, "Pairing help").
    home: Option<HomeApp>,
    /// Opened right after the bridge's install: its 15 minutes have just started.
    fresh: bool,
    /// The bridge is being restarted (`PAIR_AGAIN`).
    restarting: bool,
    /// What the last restart did.
    restart_note: Option<Result<(), &'static str>>,
}

/// The home apps the phone offers: Apple first, then Google.
const HOMES: [HomeApp; 2] = [HomeApp::Apple, HomeApp::Google];

// Weak-linked for the app's iOS 15 deployment target. The payload initializer
// and QR conversion are available from iOS 17.6.
#[cfg(target_os = "ios")]
fn decode(text: &str) -> Option<(String, Option<matter::Qr>)> {
    use objc2::{
        msg_send,
        rc::{Allocated, Retained},
        runtime::{AnyClass, AnyObject},
        sel,
    };
    use objc2_foundation::NSString;
    let class = AnyClass::get(c"MTRSetupPayload")?;
    let source = NSString::from_str(text);
    // SAFETY: MTRSetupPayload.h declares these NSString accessors and initializer.
    // The class and selector are checked on older systems before use.
    unsafe {
        let supported: bool = msg_send![class,instancesRespondToSelector:sel!(initWithPayload:)];
        if !supported {
            return None;
        }
        let allocated: Allocated<AnyObject> = msg_send![class, alloc];
        let payload: Option<Retained<AnyObject>> = msg_send![allocated,initWithPayload:&*source];
        let payload = payload?;
        let manual: Option<Retained<NSString>> = msg_send![&*payload, manualEntryCode];
        let qr: Option<Retained<NSString>> = msg_send![&*payload, qrCodeString];
        Some((
            matter::manual_code(&manual?.to_string())?,
            qr.and_then(|v| matter::qr(&v.to_string())),
        ))
    }
}

fn recover(text: &str) -> Option<(String, Option<matter::Qr>)> {
    let text = text.trim();
    if let Some(code) = matter::manual_code(text) {
        return Some((code, None));
    }
    if !text.starts_with("MT:") || text.len() > 256 || text.contains('*') {
        return None;
    }
    #[cfg(target_os = "ios")]
    return decode(text);
    #[cfg(not(target_os = "ios"))]
    None
}

impl Recovery {
    pub(super) fn new(fresh: bool, cx: &mut Context<HngApp>) -> Self {
        Self {
            input: device::input("MT:… or manual code", true, cx),
            codes: None,
            invalid: false,
            home: None,
            fresh,
            restarting: false,
            restart_note: None,
        }
    }

    pub(super) fn view(&self, cx: &mut Context<HngApp>) -> Div {
        let heading_text = hng_plugins::text::matter_heading();
        let mut body = heading(heading_text.title, heading_text.detail);
        if self.fresh {
            body = body.child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .child(ui::dot(theme::live()))
                    .child(div().flex_1().min_w_0().child(ui::subtitle(
                        "Matter bridge installed. It accepts a first home for the next 15 minutes.",
                    ))),
            );
        }
        body = body.child(self.home_choice(cx));
        if let Some(app) = self.home {
            body = body.child(steps(app));
        }
        body = body.child(self.codes_view(cx));
        body.child(self.pair_again(cx)).child(
            ui::button("matter-done", hng_plugins::text::DONE, Tone::Tonal).on_click(cx.listener(
                |this, _: &ClickEvent, _, cx| {
                    if this.plugins.bridge.as_ref().is_some_and(|b| !b.restarting) {
                        // leaves Plugins too: back where Matter was opened from
                        this.plugins.bridge = None;
                        this.close_plugins(cx)
                    }
                },
            )),
        )
    }

    /// Apple Home or Google Home, as two buttons; the chosen one is filled.
    fn home_choice(&self, cx: &mut Context<HngApp>) -> Div {
        let mut choices = div().flex().gap_2();
        for (i, app) in HOMES.into_iter().enumerate() {
            let tone = if self.home == Some(app) {
                Tone::Filled
            } else {
                Tone::Tonal
            };
            choices = choices.child(
                ui::button(("home-app", i), app.name(), tone)
                    .flex_1()
                    .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                        if let Some(bridge) = &mut this.plugins.bridge {
                            bridge.home = Some(app);
                            cx.notify()
                        }
                    })),
            );
        }
        card()
            .child(row_title(hng_plugins::text::WHICH_HOME_APP))
            .child(choices)
    }

    /// The setup code: the phone cannot read it from the bridge (no SSH), so the owner's setup
    /// text is decoded here; `no_codes(Phone)` says where it comes from.
    fn codes_view(&self, cx: &mut Context<HngApp>) -> Div {
        if let Some((manual, qr)) = &self.codes {
            let mut display = card()
                .items_center()
                .child(row_title(hng_plugins::text::SETUP_CODE))
                .child(ui::screen_title(manual.clone()));
            if let Some(qr) = qr {
                display = display.child(qr_code(qr))
            }
            return display
                .child(ui::subtitle(
                    "Type this code in your home app, or scan the QR code from another device.",
                ))
                .child(
                    ui::button("clear-codes", "Hide code", Tone::Tonal).on_click(cx.listener(
                        |this, _: &ClickEvent, _, cx| {
                            if let Some(bridge) = &mut this.plugins.bridge {
                                bridge.codes = None;
                                cx.notify()
                            }
                        },
                    )),
                );
        }
        let no_codes = hng_plugins::text::no_codes(hng_plugins::text::Device::Phone);
        card()
            .child(row_title(hng_plugins::text::SETUP_CODE))
            .child(ui::subtitle(no_codes.detail))
            .child(ui::subtitle(
                "Paste its setup text (MT:…) for both codes on iOS 17.6 or later, or type the \
                 11-digit code.",
            ))
            .child(self.input.clone())
            .when(self.invalid, |d| {
                d.child(
                    ui::subtitle("Check the setup text or use the 11-digit code.")
                        .text_color(theme::error()),
                )
            })
            .child(
                ui::button("show-codes", "Show setup code", Tone::Filled).on_click(cx.listener(
                    |this, _: &ClickEvent, w, cx| {
                        w.dismiss_virtual_keyboard();
                        let Some(bridge) = &mut this.plugins.bridge else {
                            return;
                        };
                        bridge.codes = recover(&bridge.input.read(cx).text());
                        bridge.invalid = bridge.codes.is_none();
                        bridge.input.update(cx, |f, cx| f.set_text("", cx));
                        if !bridge.invalid {
                            // the code leaves the screen after a minute
                            this.plugins.work = Some(cx.spawn(async move |this, cx| {
                                cx.background_executor()
                                    .timer(std::time::Duration::from_secs(60))
                                    .await;
                                this.update(cx, |this, cx| {
                                    if let Some(bridge) = &mut this.plugins.bridge {
                                        bridge.codes = None;
                                    }
                                    cx.notify()
                                })
                                .ok();
                            }));
                        }
                        cx.notify();
                    },
                )),
            )
            .child(ui::subtitle(
                "Codes stay on this device and disappear after one minute.",
            ))
    }

    /// Restarts the bridge, which opens its 15 minutes again with the same code.
    fn pair_again(&self, cx: &mut Context<HngApp>) -> Div {
        let label = if self.restarting {
            hng_plugins::text::PAIRING_AGAIN
        } else {
            hng_plugins::text::PAIR_AGAIN
        };
        let mut part = card()
            .child(ui::subtitle(hng_plugins::text::PAIR_AGAIN_DETAIL))
            .child(
                ui::button("matter-again", label, Tone::Tonal)
                    .when(self.restarting, |b| b.opacity(0.5))
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.restart_bridge(cx))),
            );
        match self.restart_note {
            Some(Ok(())) => {
                part = part.child(ui::subtitle(
                    "The bridge restarted. It accepts a home for 15 more minutes.",
                ))
            }
            Some(Err(why)) => part = part.child(ui::subtitle(why).text_color(theme::error())),
            None => {}
        }
        part
    }
}

impl HngApp {
    fn restart_bridge(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let Some(bridge) = &mut self.plugins.bridge else {
            return;
        };
        if bridge.restarting {
            return;
        }
        bridge.restarting = true;
        bridge.restart_note = None;
        cx.notify();
        self.plugins.work = Some(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move { plugins::restart_matter(&hub) })
                .await;
            this.update(cx, |this, cx| {
                if let Some(bridge) = &mut this.plugins.bridge {
                    bridge.restarting = false;
                    bridge.restart_note = Some(result);
                    bridge.fresh = false;
                }
                cx.notify()
            })
            .ok();
        }));
    }
}

/// The chosen home app's steps, numbered, as a phone says them (it types the code).
fn steps(app: HomeApp) -> Div {
    let mut list = card().child(row_title(format!("In {}", app.name())));
    for (i, step) in hng_plugins::text::home_steps(app, hng_plugins::text::Device::Phone)
        .into_iter()
        .enumerate()
    {
        list = list.child(
            div()
                .flex()
                .items_start()
                .gap_3()
                .text_size(px(size::BODY))
                .child(
                    div()
                        .flex_none()
                        .w(px(20.))
                        .text_color(theme::muted())
                        .child(format!("{}.", i + 1)),
                )
                .child(div().flex_1().min_w_0().child(step)),
        );
    }
    list
}

#[test]
fn accepts_manual_format_without_fabricating_a_qr() {
    let (code, qr) = recover("3497-011-2332").unwrap();
    assert_eq!(code, "3497-011-2332");
    assert!(qr.is_none());
    assert!(recover("incomplete").is_none());
    assert!(recover("MT:A*B").is_none());
}
fn qr_code(qr: &matter::Qr) -> impl IntoElement {
    let module = (220.0 / (qr.size + 8) as f32).floor();
    let mut code = div()
        .flex_none()
        .flex()
        .flex_col()
        .p(px(module * 4.0))
        .rounded(px(8.0))
        .bg(gpui::rgb(0xffffff));
    for y in 0..qr.size {
        let mut row = div().flex().h(px(module));
        let mut x = 0;
        while x < qr.size {
            let dark = qr.is_dark(x, y);
            let start = x;
            while x < qr.size && qr.is_dark(x, y) == dark {
                x += 1;
            }
            let run = div().h_full().w(px(module * (x - start) as f32));
            row = row.child(if dark {
                run.bg(gpui::rgb(0x000000))
            } else {
                run
            });
        }
        code = code.child(row);
    }
    code
}

// The public Matter example already exercised by the shared library.
// Check the weak-linked framework without rendering a pairing secret.
#[cfg(all(target_os = "ios", target_abi = "sim", debug_assertions))]
pub(super) fn verify_example() {
    let (manual, qr) = recover("MT:Y.K9042C00KA0648G00").expect("Matter example must decode");
    assert!(qr.is_some() && manual == "3497-011-2332");
}
