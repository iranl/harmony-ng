//! Shared GPUI fields for *existing* Hub accounts. No creation, Wi-Fi or
//! device pairing screen owns these entities or receives their contents.
use crate::{text_field::TextField, theme};
use gpui::{
    div, prelude::*, px, ClipboardItem, Context, Div, Entity, Focusable, FontWeight, Role, Window,
};
use hng_core::hub::{
    account::{self, Access, App, Attempt, Error, Mode, Profile, Target},
    discover::FoundHub,
};
use zeroize::Zeroizing;

pub fn supports_saved(app: App) -> bool {
    cfg!(windows) || (cfg!(target_os = "linux") && app == App::Companion)
}

pub fn accounts(app: App) -> account::Accounts<'static> {
    #[cfg(target_os = "linux")]
    if app == App::Companion {
        return account::Accounts {
            vault: &crate::linux_vault::LinuxVault,
            ..account::desktop(app)
        };
    }
    account::desktop(app)
}

pub struct Selection {
    pub name: String,
    pub origin: String,
    pub target: Option<Target>,
    pub profiles: Vec<Profile>,
    pub note: Option<&'static str>,
    encrypted: bool,
    can_remember: bool,
    simulated: bool,
}
impl Selection {
    /// Blocking operations run on the background executor. This binds the label
    /// and destination together before showing *any* account fields.
    pub fn local(app: App, host: &str, found: Option<&FoundHub>) -> Result<Self, Error> {
        let target = Target::select(host, found)?;
        let mut note = (!target.identified()).then_some(
            "A stable Hub identity is unavailable. Check the address and sign in once.",
        );
        let mut can_remember = target.identified() && supports_saved(app);
        let profiles = if can_remember {
            accounts(app).for_hub(&target).unwrap_or_else(|_| {
                can_remember = false;
                note = Some(Error::Storage.message());
                Vec::new()
            })
        } else {
            Vec::new()
        };
        Ok(Self {
            name: target.name().into(),
            origin: target.origin(),
            target: Some(target),
            profiles,
            note,
            encrypted: false,
            can_remember,
            simulated: false,
        })
    }
    /// A manually selected custom endpoint or simulated Hub. Neither looks up
    /// nor persists any saved credential.
    pub fn once(name: String, origin: String, encrypted: bool) -> Self {
        Self {
            name,
            origin,
            encrypted,
            target: None,
            profiles: vec![],
            can_remember: false,
            simulated: false,
            note: None,
        }
    }
    pub fn preview(origin: String) -> Self {
        let mut selection = Self::once("Preview Hub".into(), origin, false);
        selection.simulated = true;
        selection
    }
    fn local_uri(&self) -> Option<String> {
        if self.simulated {
            return Some("http://harmony-ng-demo.local:8089".into());
        }
        self.target.as_ref()?.password_manager_uri()
    }
    pub fn can_remember_new(&self) -> bool {
        self.can_remember && self.profiles.is_empty()
    }
    pub fn heading(&self) -> String {
        format!("{}  ·  {}", self.name, self.origin)
    }
    pub fn restore(&mut self, app: App, attempt: &Attempt) -> Result<Option<Access>, Error> {
        let Some(target) = &self.target else {
            return Ok(None);
        };
        if self.profiles.len() != 1 {
            return Ok(None);
        }
        match accounts(app).restore(target, self.profiles.first(), attempt) {
            Ok(v) => Ok(v),
            Err(e @ (Error::Changed | Error::Cancelled | Error::AuthOff)) => Err(e),
            Err(e) => {
                if e == Error::Revoked {
                    self.profiles.clear()
                }
                self.note = Some(e.message());
                Ok(None)
            }
        }
    }
}

pub enum Choice {
    Password(Mode),
    Saved(Profile),
}

pub struct Submission {
    pub target: Option<Target>,
    pub attempt: Attempt,
    pub username: String,
    pub password: Zeroizing<String>,
    pub choice: Choice,
}
impl Submission {
    pub fn authenticate(&self, app: App) -> Result<Access, Error> {
        let hub = self.target.as_ref().ok_or(Error::Address)?;
        let client = accounts(app);
        match &self.choice {
            Choice::Password(mode) => {
                client.sign_in(hub, &self.username, &self.password, *mode, &self.attempt)
            }
            Choice::Saved(profile) => client
                .restore(hub, Some(profile), &self.attempt)?
                .ok_or(Error::Revoked),
        }
    }
}

pub trait SignIn: Sized + 'static {
    fn form(&mut self) -> &mut Form;
    fn authenticate(&mut self, choice: Choice, cx: &mut Context<Self>);
}

#[derive(Clone, Copy, Eq, PartialEq)]
enum Copied {
    Address,
    AutoFill,
    Local,
}

pub struct Form {
    user: Entity<TextField>,
    secret: Entity<TextField>,
    pub selection: Option<Selection>,
    pub attempt: Attempt,
    revealed: bool,
    help: bool,
    copied: Option<Copied>,
}
impl Drop for Form {
    fn drop(&mut self) {
        self.attempt.cancel()
    }
}

impl Form {
    pub fn new<V: 'static>(cx: &mut Context<V>) -> Self {
        Self {
            user: cx.new(|cx| TextField::new("Hub username", "Username", cx)),
            secret: cx
                .new(|cx| TextField::new("Hub account password", "Hub password", cx).password()),
            selection: None,
            attempt: Attempt::default(),
            revealed: false,
            help: false,
            copied: None,
        }
    }

    /// Drop the old field entities too. A pending IME/paste on an abandoned
    /// field cannot become input for a different Hub.
    pub fn reset<V: 'static>(&mut self, cx: &mut Context<V>) {
        self.attempt.cancel();
        self.clear(cx);
        *self = Self::new(cx);
    }
    pub fn clear<V: 'static>(&mut self, cx: &mut Context<V>) {
        self.user.update(cx, |f, cx| f.set_text("", cx));
        self.secret.update(cx, |f, cx| {
            f.set_text("", cx);
            f.set_masked(true, cx)
        });
        self.revealed = false;
        self.help = false;
        self.copied = None;
    }
    pub fn set<V: 'static>(&mut self, selection: Selection, cx: &mut Context<V>) {
        self.reset(cx);
        self.selection = Some(selection);
        self.user
            .update(cx, |f, cx| f.set_text(account::DEFAULT_USER, cx));
    }
    #[cfg(target_os = "macos")]
    pub fn autofill<V: 'static>(&mut self, username: &str, password: &str, cx: &mut Context<V>) {
        if self.selection.is_none() || password.is_empty() { return; }
        if !username.trim().is_empty() {
            self.user.update(cx, |f, cx| f.set_text(username.trim(), cx));
        }
        self.secret.update(cx, |f, cx| {
            f.set_masked(true, cx);
            f.set_text(password, cx);
        });
        self.revealed = false;
    }
    pub fn title(&self) -> String {
        self.selection
            .as_ref()
            .map(Selection::heading)
            .unwrap_or_default()
    }
    pub fn next_field<V: 'static>(&self, window: &mut Window, cx: &mut Context<V>) {
        // Enter from an edit box can only advance focus. Only activating an
        // explicit sign-in action may transmit a typed or pasted password.
        if self.user.read(cx).focus_handle(cx).is_focused(window) {
            window.focus(&self.secret.read(cx).focus_handle(cx), cx)
        } else {
            window.focus_next(cx)
        }
    }
    pub fn take<V: 'static>(
        &mut self,
        choice: Choice,
        cx: &mut Context<V>,
    ) -> Result<Submission, &'static str> {
        let selection = self.selection.as_ref().ok_or("Select your Hub again.")?;
        let username = self.user.read(cx).text().trim().to_owned();
        let mut password = Zeroizing::new(String::new());
        match &choice {
            Choice::Password(mode) => {
                if *mode == Mode::Remember && !selection.can_remember {
                    return Err("Choose Sign in once on this Hub.");
                }
                if username.is_empty() || self.secret.read(cx).text().is_empty() {
                    return Err("Enter your Hub username and password.");
                }
                password.push_str(self.secret.read(cx).text());
            }
            Choice::Saved(p) if !selection.profiles.contains(p) => {
                return Err("Select the account again.")
            }
            _ => {}
        }
        self.attempt.cancel();
        self.attempt = Attempt::default();
        let item = Submission {
            choice,
            target: selection.target.clone(),
            username: username.clone(),
            password,
            attempt: self.attempt.clone(),
        };
        // Mac keeps the masked value for corrections until success or a form reset.
        if cfg!(target_os = "macos") && matches!(item.choice, Choice::Password(_)) {
            self.secret.update(cx, |f, cx| f.set_masked(true, cx));
            self.revealed = false;
        } else {
            self.clear(cx);
        }
        self.user.update(cx, |f, cx| f.set_text(&username, cx));
        Ok(item)
    }
    pub fn render<V: SignIn>(&self, busy: bool, cx: &mut Context<V>) -> Div {
        let mut content = div().flex().flex_col().gap_2();
        let Some(selection) = &self.selection else {
            return content;
        };
        if !selection.encrypted {
            content = content.child(info(account::HTTP_WARNING).text_color(theme::warning()))
        }
        if let Some(s) = selection.note {
            content = content.child(info(s))
        }
        if busy {
            return content.child(info("Checking Hub access…"));
        }
        for (i, p) in selection.profiles.iter().cloned().enumerate() {
            content = content.child(action(
                ("use-account", i),
                format!("Continue as {} · {}", p.username, p.role),
                cx,
                move |this, cx| this.authenticate(Choice::Saved(p.clone()), cx),
            ));
        }
        let shown = self.revealed;
        content = content
            .child(label("Username"))
            .child(self.user.clone())
            .child(label("Password"))
            .child(
                div()
                    .flex()
                    .gap_2()
                    .items_center()
                    .child(div().flex_1().min_w_0().child(self.secret.clone()))
                    .child(action(
                        "reveal-hub-password",
                        if shown {
                            "Hide password"
                        } else {
                            "Show password"
                        },
                        cx,
                        |this, cx| {
                            let f = this.form();
                            f.revealed = !f.revealed;
                            let hidden = !f.revealed;
                            f.secret
                                .update(cx, |field, cx| field.set_masked(hidden, cx));
                            cx.notify();
                        },
                    )),
            );
        let mut actions = div().flex().flex_wrap().gap_2();
        if selection.can_remember {
            content = content.child(info(
                if cfg!(target_os = "linux") {
                    "On a trusted computer, Companion can save a revocable token in your desktop keyring."
                } else {
                    "On a trusted PC, Windows can save a revocable token for this account."
                },
            ));
            actions = actions.child(action(
                "remember-account",
                "Sign in and remember",
                cx,
                |this, cx| this.authenticate(Choice::Password(Mode::Remember), cx),
            ));
        }
        content = content.child(actions.child(action(
            "password-manager",
            if self.help {
                "Hide password manager help"
            } else {
                "Use a password manager"
            },
            cx,
            |this, cx| {
                let f = this.form();
                f.help = !f.help;
                f.copied = None;
                cx.notify();
            },
        )));
        if self.help {
            content = content.child(
                div()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .p_3()
                    .bg(theme::card())
                    .rounded_md()
                    .child(label(format!("Choose the login for {}", selection.name)))
                    .child(info(
                        "Paste with Ctrl+V, check the address and confirm sign-in.",
                    ))
                    .child(self.password_links(cx)),
            );
        }
        content
    }

    // A password manager can suggest multiple accounts for the shared
    // domain. The second URI is only copied on demand for the selected unit.
    pub fn password_links<V: SignIn>(&self, cx: &mut Context<V>) -> Div {
        let has_local = self
            .selection
            .as_ref()
            .and_then(Selection::local_uri)
            .is_some();
        let mut buttons = div().flex().flex_wrap().gap_2().child(action(
            "copy-autofill",
            if self.copied == Some(Copied::AutoFill) {
                "AutoFill URL copied"
            } else {
                "Copy AutoFill URL"
            },
            cx,
            |this, cx| this.form().copy_link(Copied::AutoFill, cx),
        ));
        if has_local {
            buttons = buttons.child(action(
                "copy-unit-url",
                if self.copied == Some(Copied::Local) {
                    "Hub URL copied"
                } else {
                    "Copy Hub URL"
                },
                cx,
                |this, cx| this.form().copy_link(Copied::Local, cx),
            ));
        }
        let guidance = if has_local {
            "Use one Bitwarden entry per Hub with Host matching. Save both URLs together. The local URL includes this Hub’s ID."
        } else {
            "Use a separate named entry for each Hub. No verified local hostname is available for this address."
        };
        div()
            .flex()
            .flex_col()
            .gap_1()
            .child(info(guidance))
            .child(info(
                "The AutoFill URL helps find logins. No passwords go there.",
            ))
            .child(info(account::AUTOFILL_URL).text_color(theme::primary()))
            .child(buttons)
    }

    pub fn copy_current<V: SignIn>(&self, cx: &mut Context<V>) -> impl IntoElement {
        action(
            "copy-local",
            if self.copied == Some(Copied::Address) {
                "Address copied"
            } else {
                "Copy current address"
            },
            cx,
            |this, cx| this.form().copy_link(Copied::Address, cx),
        )
    }

    fn copy_link<V: 'static>(&mut self, kind: Copied, cx: &mut Context<V>) {
        let Some(selection) = &self.selection else {
            return;
        };
        let value = match kind {
            Copied::Address => selection.origin.clone(),
            Copied::AutoFill => account::AUTOFILL_URL.to_owned(),
            Copied::Local => {
                let Some(uri) = selection.local_uri() else {
                    return;
                };
                uri
            }
        };
        cx.write_to_clipboard(ClipboardItem::new_string(value));
        self.copied = Some(kind);
        cx.notify();
    }
}

pub fn action<V: 'static>(
    id: impl Into<gpui::ElementId>,
    text: impl Into<String>,
    cx: &mut Context<V>,
    run: impl Fn(&mut V, &mut Context<V>) + 'static,
) -> impl IntoElement {
    let text = text.into();
    div()
        .id(id.into())
        .role(Role::Button)
        .aria_label(text.clone())
        .focusable()
        .tab_stop(true)
        .cursor_pointer()
        .flex_none()
        .rounded_lg()
        .px_3()
        .py_2()
        .text_size(px(13.))
        .font_weight(FontWeight::MEDIUM)
        .bg(theme::key_raised())
        .text_color(theme::text())
        .border_1()
        .border_color(theme::divider())
        .focus(|s| s.border_color(theme::primary()))
        .hover(|s| s.bg(theme::primary_container()))
        .on_click(cx.listener(move |this, _, _, cx| run(this, cx)))
        .child(text)
}

pub fn label(text: impl Into<String>) -> Div {
    div()
        .text_size(px(14.))
        .font_weight(FontWeight::MEDIUM)
        .child(text.into())
}
pub fn info(text: impl Into<String>) -> Div {
    div()
        .text_size(px(13.))
        .line_height(px(18.))
        .text_color(theme::text_variant())
        .child(text.into())
}

#[cfg(all(test, any(windows, target_os = "linux")))]
mod tests {
    use super::*;
    use gpui::{actions, KeyBinding, TestAppContext};
    actions!(fixture, [Advance, TabForward]);
    struct LoginView {
        form: Form,
        confirmed: bool,
    }
    impl SignIn for LoginView {
        fn form(&mut self) -> &mut Form {
            &mut self.form
        }
        fn authenticate(&mut self, choice: Choice, cx: &mut Context<Self>) {
            let post = self.form.take(choice, cx).unwrap();
            assert!(post.username == "operator" && post.password.as_str() == "sample paste");
            self.confirmed = true;
        }
    }
    impl Render for LoginView {
        fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
            div()
                .on_action(cx.listener(|this, _: &Advance, w, cx| this.form.next_field(w, cx)))
                .on_action(cx.listener(|_, _: &TabForward, w, cx| w.focus_next(cx)))
                .child(self.form.render(false, cx))
                .child(action("once", "Sign in once", cx, |this, cx| {
                    this.authenticate(Choice::Password(Mode::Once), cx)
                }))
        }
    }
    fn chosen(name: &str) -> Selection {
        Selection::once(name.into(), format!("https://{name}.example:8443"), true)
    }

    #[test]
    fn paste_type_reveal_copy_and_explicit_confirmation_in_a_test_window() {
        let mut cx = TestAppContext::single();
        cx.update(|app| {
            crate::text_field::bind_keys(app);
            app.bind_keys([
                KeyBinding::new("enter", Advance, Some("TextField")),
                KeyBinding::new("tab", TabForward, None),
            ]);
        });
        let win = cx.add_window(|_, cx| {
            let mut form = Form::new(cx);
            form.set(chosen("first"), cx);
            LoginView {
                form,
                confirmed: false,
            }
        });
        win.update(&mut cx, |view, w, cx| {
            assert!(view.form.user.read(cx).text() == "admin");
            assert!(!view.form.revealed);
            w.focus(&view.form.user.read(cx).focus_handle(cx), cx)
        })
        .unwrap();
        cx.refresh().unwrap();
        cx.simulate_keystrokes(win.into(), "ctrl-a o p e r a t o r enter");
        win.update(&mut cx, |view, w, cx| {
            assert!(view.form.secret.read(cx).focus_handle(cx).is_focused(w));
            cx.write_to_clipboard(ClipboardItem::new_string("sample paste".into()));
        })
        .unwrap();
        cx.simulate_keystrokes(win.into(), "ctrl-v enter");
        win.update(&mut cx, |view, _, cx| {
            assert!(!view.confirmed);
            assert!(view.form.secret.read(cx).text() == "sample paste");
            assert!(view.form.user.read(cx).text() == "operator");
        })
        .unwrap();
        cx.refresh().unwrap();
        // GPUI synthesizes a button click on key *release*. Text input
        // dispatches a key down only, so exercise both halves here.
        use gpui::{InputEvent, KeyDownEvent, KeyUpEvent, Keystroke};
        let key = Keystroke::parse_with_os("enter", cx.read(|app| app.platform_info().os)).unwrap();
        cx.update_window(win.into(), |_, window, app| {
            window.dispatch_event(
                KeyDownEvent {
                    keystroke: key.clone(),
                    is_held: false,
                    prefer_character_input: false,
                }
                .to_platform_input(),
                app,
            );
            window.dispatch_event(KeyUpEvent { keystroke: key }.to_platform_input(), app);
        })
        .unwrap();
        win.update(&mut cx, |view, w, cx| {
            assert!(view.form.revealed && !view.confirmed);
            w.focus(&view.form.secret.read(cx).focus_handle(cx), cx);
            cx.write_to_clipboard(ClipboardItem::new_string("unchanged".into()));
        })
        .unwrap();
        cx.simulate_keystrokes(win.into(), "ctrl-a ctrl-c ctrl-x");
        win.update(&mut cx, |view, _, cx| {
            assert!(
                cx.read_from_clipboard()
                    .and_then(|item| item.text())
                    .as_deref()
                    == Some("unchanged")
            );
            assert!(view.form.secret.read(cx).text() == "sample paste");
            view.authenticate(Choice::Password(Mode::Once), cx);
            assert!(
                view.confirmed
                    && !view.form.revealed
                    && view.form.secret.read(cx).text().is_empty()
            );
        })
        .unwrap();
    }
    #[test]
    fn password_manager_links_never_copy_the_numeric_origin_or_a_previous_selection() {
        let mut cx = TestAppContext::single();
        let win = cx.add_window(|_, cx| LoginView {
            form: Form::new(cx),
            confirmed: false,
        });
        win.update(&mut cx, |view, _, cx| {
            let form = &mut view.form;
            form.set(Selection::preview("http://192.168.1.20:8089".into()), cx);
            form.copy_link(Copied::Address, cx);
            assert!(form.copied == Some(Copied::Address));
            assert_eq!(
                cx.read_from_clipboard().unwrap().text().as_deref(),
                Some("http://192.168.1.20:8089")
            );
            form.copy_link(Copied::Local, cx);
            assert!(form.copied == Some(Copied::Local));
            assert_eq!(
                cx.read_from_clipboard().unwrap().text().as_deref(),
                Some("http://harmony-ng-demo.local:8089")
            );
            form.copy_link(Copied::AutoFill, cx);
            assert_eq!(
                cx.read_from_clipboard().unwrap().text().as_deref(),
                Some(account::AUTOFILL_URL)
            );
            form.set(chosen("gateway"), cx);
            form.copy_link(Copied::Local, cx);
            assert!(form.copied.is_none());
            assert_eq!(
                cx.read_from_clipboard().unwrap().text().as_deref(),
                Some(account::AUTOFILL_URL)
            );
            assert!(!view.confirmed);
        })
        .unwrap();
    }

    #[test]
    fn abandoned_and_cancelled_selections_cannot_populate_the_next_hub() {
        let mut cx = TestAppContext::single();
        let win = cx.add_window(|_, cx| LoginView {
            form: Form::new(cx),
            confirmed: false,
        });
        win.update(&mut cx, |view, _, cx| {
            let form = &mut view.form;
            form.set(chosen("first"), cx);
            let old = form.secret.clone();
            old.update(cx, |f, cx| f.set_text("test entry", cx));
            let attempt = form.attempt.clone();
            form.set(chosen("second"), cx);
            assert!(!attempt.active() && !form.attempt.current(&attempt));
            assert!(old.read(cx).text().is_empty());
            old.update(cx, |f, cx| f.set_text("late paste", cx));
            assert!(form.secret.read(cx).text().is_empty());
            assert!(form.take(Choice::Password(Mode::Once), cx).is_err());
            form.secret
                .update(cx, |f, cx| f.set_text("manual fallback", cx));
            assert!(form.take(Choice::Password(Mode::Remember), cx).is_err());
            assert!(form.take(Choice::Password(Mode::Once), cx).is_ok());
        })
        .unwrap();
    }
}

#[cfg(all(test, target_os = "macos"))]
#[test]
fn mac_autofill_preserves_password_until_form_reset() {
    let mut app = gpui::TestAppContext::single();
    let form = app.new(|cx| Form::new(cx));
    form.update(&mut app, |form, cx| {
        let selection = Selection::once("Demo".into(), "https://fixture.invalid".into(), true);
        form.set(selection, cx);
        form.autofill(" user+home@example.com ", " example ", cx);
        let submit = form.take(Choice::Password(Mode::Once), cx).unwrap();
        assert_eq!(submit.username, "user+home@example.com");
        assert_eq!(submit.password.as_str(), " example ");
        assert_eq!(form.secret.read(cx).text(), " example ");
        form.reset(cx);
        assert!(form.secret.read(cx).text().is_empty());
    });
}
