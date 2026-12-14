//! Shared entry navigation and the selected Hub's password or Keychain sign-in.
use super::{HngApp, Screen};
use crate::{
    store,
    theme::{self, size},
    ui,
};
use gpui::{
    AnyElement, ClickEvent, Context, Div, FontWeight, div, linear_color_stop, linear_gradient,
    prelude::*, px, rgb,
};

impl HngApp {
    pub(super) fn welcome_bar(&self, cx: &mut Context<Self>) -> Div {
        let back =
            self.screen == Screen::SignIn || (self.screen == Screen::Hubs && self.hubs.manual);
        div()
            .h(px(52.))
            .flex_none()
            .flex()
            .items_center()
            .px_4()
            .when(back, |d| {
                d.child(
                    div()
                        .id("other-hub")
                        .flex()
                        .items_center()
                        .h(px(44.))
                        .text_color(theme::accent())
                        .gap_1()
                        .child(ui::icon("chevron-left", 18., theme::accent()))
                        .child("Hubs")
                        .active(|s| s.opacity(0.65))
                        .on_click(cx.listener(|this, _: &ClickEvent, window, cx| {
                            window.dismiss_virtual_keyboard();
                            if this.screen == Screen::Hubs {
                                this.hubs.manual = false;
                                this.connect_error = None;
                                cx.notify();
                            } else {
                                this.choose_another_hub(cx)
                            }
                        })),
                )
                .child(div().flex_1())
            })
            .child(
                div()
                    .flex()
                    .gap_2()
                    .items_center()
                    .text_color(theme::on_accent_container())
                    .font_weight(FontWeight::MEDIUM)
                    .text_size(px(size::BODY))
                    .child(
                        gpui::img(crate::assets::APP_ICON)
                            .size(px(28.))
                            .rounded(px(6.)),
                    )
                    .child("Harmony-NG"),
            )
    }

    // GPUI draws its own fields. Offer the system picker even when the
    // keyboard has no suggestions, including on the desktop.
    #[cfg(target_vendor = "apple")]
    fn request_password(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = &self.hub else { return };
        if self.screen != Screen::SignIn || self.signing_in || self.password_request.is_some() {
            return;
        }
        let origin = hub.origin.clone();
        self.password_request = Some(cx.spawn(async move |this, cx| {
            let result = hng_apple_passwords::pick().await;
            this.update(cx, |this, cx| {
                this.password_request.take();
                if this.screen != Screen::SignIn
                    || this.signing_in
                    || !this.hub.as_ref().is_some_and(|hub| hub.origin == origin)
                {
                    return;
                }
                match result {
                    Ok(Some(login)) => {
                        if !login.username.is_empty() {
                            this.username
                                .update(cx, |u, cx| u.set_text(&login.username, cx));
                        }
                        this.password
                            .update(cx, |p, cx| p.set_text(&login.password, cx));
                        this.sign_in_error = None;
                    }
                    Ok(None) => {}
                    Err(help) => this.sign_in_error = Some(help.into()),
                }
                cx.notify();
            })
            .ok();
        }));
    }

    pub(super) fn sign_in_view(&self, available: f32, cx: &mut Context<Self>) -> AnyElement {
        // Leave both fields and the submit button visible above the software keyboard.
        // Reserve the second action’s height before sizing decorative artwork.
        let two_actions = !cfg!(feature = "manual-hub-selection");
        let art_space = available - if two_actions { 60. } else { 0. };
        let compact = art_space < 570.;
        let address = self
            .hub
            .as_ref()
            .map(|h| store::shown_address(&h.origin))
            .filter(|addr| addr.as_str() != self.hub_name.as_ref());
        let mut form = div()
            .w_full()
            .max_w(px(440.))
            .flex()
            .flex_col()
            .gap_3()
            .px(if compact { px(0.) } else { px(8.) });
        if !compact {
            let width = ((art_space - 452.) / 2.1).clamp(56., 150.);
            form = form.child(
                div()
                    .flex()
                    .items_center()
                    .justify_center()
                    .py(px(width * 0.49))
                    .child(ui::hub_art(width)),
            );
        }
        let password_row = div()
            .flex()
            .items_center()
            .gap_2()
            .child(div().min_w_0().flex_1().child(self.password.clone()));
        #[cfg(target_vendor = "apple")]
        let password_row = password_row.child(
            ui::button("autofill", "AutoFill", ui::Tone::Tonal)
                .flex_none()
                .on_click(cx.listener(|this, _: &ClickEvent, window, cx| {
                    window.dismiss_virtual_keyboard();
                    this.request_password(cx);
                })),
        );
        form = form
            .child(
                div()
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap_1()
                    .when(!compact, |d| d.pb_4().pt_1())
                    .child(
                        div()
                            .max_w_full()
                            .truncate()
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_size(px(if compact {
                                size::SHEET_TITLE
                            } else {
                                size::SCREEN_TITLE
                            }))
                            .child(self.hub_name.clone()),
                    )
                    .when(!compact, |d| {
                        d.when_some(address, |d, addr| d.child(ui::subtitle(addr)))
                    }),
            )
            .child(self.username.clone())
            .child(password_row)
            .when_some(self.sign_in_error.clone(), |d, error| {
                d.child(
                    div()
                        .flex()
                        .gap_2()
                        .items_center()
                        .rounded(px(14.))
                        .p_3()
                        .bg(theme::power())
                        .child(ui::error_text(error)),
                )
            })
            .child(
                div()
                    .id("sign-in")
                    .flex()
                    .items_center()
                    .justify_center()
                    .gap_2()
                    .mt_1()
                    .h(px(54.))
                    .rounded(px(16.))
                    .bg(linear_gradient(
                        100.,
                        linear_color_stop(rgb(0x65e1ef), 0.),
                        linear_color_stop(rgb(0x4bb4ff), 1.),
                    ))
                    .font_weight(FontWeight::SEMIBOLD)
                    .text_size(px(17.))
                    .text_color(theme::on_accent())
                    .active(|d| d.opacity(0.8))
                    .when(self.signing_in, |d| d.opacity(0.65).child("Signing in…"))
                    .when(!self.signing_in, |d| {
                        d.child(if cfg!(feature = "manual-hub-selection") {
                            "Sign in once"
                        } else {
                            "Sign in and remember"
                        })
                        .child(ui::icon(
                            "arrow-right",
                            20.,
                            theme::on_accent(),
                        ))
                    })
                    .on_click(cx.listener(|this, _: &ClickEvent, window, cx| {
                        window.dismiss_virtual_keyboard();
                        this.sign_in(cx)
                    })),
            );
        if two_actions && !self.signing_in {
            form = form.child(
                ui::button("sign-in-once", "Sign in once", ui::Tone::Tonal).on_click(cx.listener(
                    |this, _: &ClickEvent, window, cx| {
                        window.dismiss_virtual_keyboard();
                        this.submit_login(false, cx);
                    },
                )),
            );
        }
        if self.login_locked {
            form = form.child(
                ui::button("retry-unlock", "Unlock saved sign-in", ui::Tone::Tonal)
                    .child(ui::icon("unlock", 18., theme::text()))
                    .on_click(cx.listener(|this, _: &ClickEvent, window, cx| {
                        if let Some(hub) = &this.hub {
                            window.dismiss_virtual_keyboard();
                            this.open_hub(hub.origin.clone(), Some(this.hub_name.to_string()), cx);
                        }
                    })),
            );
        } else if cfg!(target_os = "ios") && !compact && two_actions {
            let message = "Unlock saved logins with Face ID, Touch ID or your passcode.";
            form = form.child(
                div()
                    .mt_2()
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap_2()
                    .child(ui::icon("lock", 18., theme::muted()))
                    .child(
                        div()
                            .max_w(px(290.))
                            .text_center()
                            .text_size(px(size::SUBTITLE))
                            .text_color(theme::muted())
                            .child(message),
                    ),
            );
        }
        if self.sign_in_error.is_some() && self.problems.len() > 0 {
            form = form.child(self.problems_row(cx));
        }
        div()
            .flex()
            .flex_col()
            .items_center()
            .child(form)
            .into_any_element()
    }
}

// Synthetic, offline sign-in states. No Hub or Keychain is opened.
#[cfg(all(target_os = "ios", target_abi = "sim", debug_assertions))]
impl HngApp {
    pub(super) fn preview_login(&mut self, cx: &mut Context<Self>) -> bool {
        let Ok(from) = std::env::var("HNG_LOGIN_PREVIEW") else {
            return false;
        };
        self.hub_name = "Living Room".into();
        self.show_sign_in(cx);
        match from.as_str() {
            "password" => self.password.update(cx, |field, cx| {
                field.set_text("example", cx);
                cx.emit(super::CompanionFilled("operator".into()));
            }),
            "username" => self.username.update(cx, |_, cx| {
                cx.emit(super::CompanionFilled("example".into()));
            }),
            _ => {}
        }
        true
    }
}
