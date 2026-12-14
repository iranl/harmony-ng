//! Connect another app: an admin personal access token for a client that cannot sign in itself
//! (Home Assistant, a script). The key is shown once, with Copy, and kept nowhere: not in the
//! app's settings, not in the Harmony-NG folder (it may be synced). Leaving the step forgets it.

use hng_core::hub::plugins::api::{self, NewToken};
use hng_core::hub::plugins::{self};

use super::*;
use crate::flows::{FINISHED, WORK};
use crate::install::Stop;
use crate::plugins::{stop, stop_for};

pub struct ConnectApp {
    pub name: Entity<TextField>,
    pub making: bool,
    /// The key just made: on screen only, until the step closes.
    pub made: Option<NewToken>,
    pub copied: bool,
    pub problem: Option<Stop>,
}

impl Setup {
    /// Only for the existing admin client workflow. Legacy sessions without
    /// role metadata still rely on the Hub's own authorization checks.
    pub(super) fn can_connect_admin_app(&self) -> bool {
        let p = &self.plugins;
        p.pebble.is_none()
            && p.session.as_ref().is_some_and(|session| {
                let role = session
                    .access()
                    .map(|a| a.role())
                    .or_else(|| p.auth.as_ref().and_then(|a| a.role.as_deref()));
                session.signed_in()
                    && !session.expired()
                    && p.host.as_ref() == Some(&session.host)
                    && role.is_none_or(|role| role == "admin")
            })
    }

    pub fn open_connect_app(&mut self, cx: &mut Context<Self>) {
        if !self.can_connect_admin_app() {
            return;
        }
        self.close_connect_app();
        let name = cx.new(|cx| TextField::new(text::APP_NAME, text::APP_NAME_HINT, cx));
        self.plugins.close_matter();
        self.close_device();
        self.plugins.connect = Some(ConnectApp {
            name,
            making: false,
            made: None,
            copied: false,
            problem: None,
        });
        self.step = FINISHED;
        cx.notify();
    }

    pub fn close_connect_app(&mut self) {
        self.plugins.connect = None;
        self.plugins.pebble = None;
    }

    fn make_key(&mut self, cx: &mut Context<Self>) {
        if !self.can_connect_admin_app() {
            return;
        }
        let Some(session) = self.plugins.session.clone() else {
            return;
        };
        let Some(c) = &mut self.plugins.connect else {
            return;
        };
        if c.making || c.made.is_some() {
            return;
        }
        let name = c.name.read(cx).text().trim().to_owned();
        if let Err(problem) = text::check_app_name(&name) {
            c.problem = Some(stop(problem));
            cx.notify();
            return;
        }
        c.problem = None;
        c.making = true;
        let form = c.name.entity_id();
        let host = session.host.clone();
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        std::thread::sleep(Duration::from_millis(600));
                        return Ok(sim_key(&name));
                    }
                    plugins::request(&session, api::create_token(&name), api::read_new_token)
                        .map_err(|e| stop_for(&e, text::Doing::Answer))
                })
                .await;
            this.update(cx, |this, cx| {
                // A completed request belongs only to the form that started it.
                if !this.can_connect_admin_app() || this.plugins.host.as_ref() != Some(&host) {
                    return;
                }
                if let Some(c) = this
                    .plugins
                    .connect
                    .as_mut()
                    .filter(|c| c.name.entity_id() == form && c.making)
                {
                    c.making = false;
                    match result {
                        Ok(token) => c.made = Some(token),
                        Err(stop) => c.problem = Some(stop),
                    }
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// The step: the app's name, then the key once.
    pub fn connect_app_view(&self, c: &ConnectApp, cx: &mut Context<Self>) -> AnyElement {
        let mut content = div().flex().flex_col().gap_3();
        if let Some(made) = &c.made {
            let said = text::key_made(&made.name);
            let form = c.name.entity_id();
            content = content
                .child(notice_card(theme::warning(), said.title, said.detail))
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap_3()
                        .p(px(16.0))
                        .rounded(px(theme::RADIUS_SMALL_CARD))
                        .bg(theme::card())
                        .child(
                            div()
                                .flex_1()
                                .min_w_0()
                                .font_family(MONOSPACE)
                                .text_size(px(15.0))
                                .child(made.token.clone()),
                        )
                        .child(
                            div()
                                .id("copy-key")
                                .aria_label("Copy the key")
                                .focusable()
                                .tab_stop(true)
                                .flex_none()
                                .px(px(12.0))
                                .py(px(6.0))
                                .rounded_full()
                                .bg(theme::key_raised())
                                .text_size(px(13.0))
                                .cursor_pointer()
                                .hover(|style| style.bg(theme::primary_container()))
                                .on_click(cx.listener(move |this, _, _, cx| {
                                    if !this.can_connect_admin_app() {
                                        return;
                                    }
                                    let Some(c) = this
                                        .plugins
                                        .connect
                                        .as_mut()
                                        .filter(|c| c.name.entity_id() == form)
                                    else {
                                        return;
                                    };
                                    let Some(key) = &c.made else { return };
                                    cx.write_to_clipboard(ClipboardItem::new_string(
                                        key.token.clone(),
                                    ));
                                    c.copied = true;
                                    cx.notify();
                                }))
                                .child(if c.copied { text::COPIED } else { text::COPY }),
                        ),
                );
            let where_ = text::keys_in_web_ui();
            content = content.child(notice_card(theme::primary(), where_.title, where_.detail));
        } else {
            content = content
                .child(field_label(text::APP_NAME))
                .child(c.name.clone());
            if c.making || c.made.is_some() {
                content = content.child(status_chip(theme::primary(), text::MAKING_KEY, true));
            }
        }
        if let Some(stop) = &c.problem {
            content = content.child(problem_card(stop.title.clone(), stop.detail.clone()));
        }
        let heading = text::connect_app_heading();
        let back = secondary_button("connect-back", text::MORE_PLUGINS, cx, |this, _, cx| {
            this.close_connect_app();
            this.step = WORK;
            cx.notify();
        });
        let forward = if c.made.is_some() {
            primary_button(
                "connect-another",
                text::ANOTHER_KEY,
                true,
                cx,
                |this, _, cx| this.open_connect_app(cx),
            )
            .into_any_element()
        } else {
            primary_button(
                "connect-make",
                text::MAKE_KEY,
                !c.making,
                cx,
                |this, _, cx| this.make_key(cx),
            )
            .into_any_element()
        };
        step_layout(
            self.narrow,
            hub_illustration(if c.making {
                HubLook::Working
            } else if c.made.is_some() {
                HubLook::Live
            } else {
                HubLook::Idle
            }),
            heading.title,
            heading.detail,
            content,
            footer(Some(back.into_any_element()), forward),
        )
        .into_any_element()
    }
}

/// The simulated Hub's key: plainly made up.
pub(crate) fn sim_key(name: &str) -> NewToken {
    NewToken {
        id: "tok_simulated".to_owned(),
        name: name.to_owned(),
        role: "admin".to_owned(),
        token: "pat_simulated0000000000000000000".to_owned(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gpui::TestAppContext;
    use hng_core::net::Host;

    #[test]
    fn simulated_admin_reply_is_scoped_to_the_form_that_requested_it() {
        for reopen in [false, true] {
            let mut app = TestAppContext::single();
            let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
            win.update(&mut app, |this, _, cx| {
                this.flow = Some(Flow::Plugins);
                this.step = WORK;
                let host = Host::parse("192.168.1.50").unwrap();
                this.plugins.host = Some(host.clone());
                this.plugins.session = Some(plugins::Session::simulated(host));
                this.open_connect_app(cx);
                let form = this.plugins.connect.as_ref().unwrap();
                assert!(!form.making && form.made.is_none());
                form.name
                    .update(cx, |f, cx| f.set_text("Fictional client", cx));
                this.make_key(cx);
                assert!(this.plugins.connect.as_ref().unwrap().making);
                if reopen {
                    this.close_connect_app();
                    this.open_connect_app(cx);
                    // Simulate another client waiting for its own answer.
                    this.plugins.connect.as_mut().unwrap().making = true;
                }
            })
            .unwrap();
            app.run_until_parked();
            win.update(&mut app, |this, _, _| {
                let form = this.plugins.connect.as_ref().unwrap();
                assert_eq!(form.making, reopen);
                if reopen {
                    assert!(form.made.is_none());
                } else {
                    assert_eq!(form.made.as_ref().unwrap().role, "admin");
                }
                assert!(!form.copied);
            })
            .unwrap();
        }
    }
}
