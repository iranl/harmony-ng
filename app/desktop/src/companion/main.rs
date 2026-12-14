//! Native Harmony-NG Companion. Only explicit actions ever operate equipment.
//! All discovery, HTTP, WebSocket and authentication work happens off the UI thread.
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod api;
mod demo;
mod edit;
mod editor;
use hng_desktop::icons;
mod map_view;
use hng_desktop::{mapper, model};
mod ui;

use api::{Client, Error, Event, Listener, Origin};
use editor::Editor;
use gpui::{
    actions, div, prelude::*, px, size, AnyElement, App, Bounds, Context, Div, Entity, FocusHandle,
    Focusable, FontWeight, KeyBinding, KeyDownEvent, Role, SharedString, TitlebarOptions, Window,
    WindowBounds, WindowOptions,
};
use hng_core::hub::account::ram::Confirmed;
use hng_core::hub::{
    account,
    discover::{self, FoundHub},
    remotes::{self, Lights},
};
use hng_desktop::account_form::{self, Choice, Form, Selection, SignIn, Submission};
use hng_desktop::equipment::{self, Area, Link, Panel};
use hng_desktop::{
    remote_art,
    text_field::{self, TextField},
    theme,
};
use model::{Command, Hub, Page, State};
use serde_json::Value;
use std::sync::Arc;
use std::time::{Duration, Instant};

actions!(companion, [Submit, FocusNext, FocusPrevious]);

#[derive(Clone, Copy, PartialEq, Eq)]
enum Tab {
    Pad,
    Details,
    Commands,
}

/// Light the raw key and keep its model-specific caption after release.
#[derive(Default)]
struct RemoteFeedback {
    lights: Lights,
    last: Option<(String, String)>,
}

impl RemoteFeedback {
    fn key(&mut self, remote: &remotes::Remote, key: &remotes::KeyPress, now: u64) {
        self.lights.key(remote, key, now);
        if remote.family == remotes::Family::SmartKeyboard {
            // Provide temporary feedback without retaining typed digits.
            self.last = None;
        } else if key.press {
            let label = remote
                .model
                .companion_home_label(&key.button)
                .map(str::to_owned)
                .unwrap_or_else(|| remote_art::key_words(&key.button));
            self.last = Some((remote.name.clone(), label));
        }
    }
}

#[test]
fn keyboard_fits_the_tile_and_does_not_keep_a_typed_digit() {
    let mut inventory = remotes::Remotes::default();
    inventory.apply_rf_status(&serde_json::json!({"slots": [
        {"slot": 4, "active": true, "model": "smart_keyboard"}
    ]}));
    let remote = &inventory.rf[0];
    let (w, h) = remote.display_model().design().fit(181., 408.);
    assert!(w <= 181. && h > 0. && h < w);
    let mut feedback = RemoteFeedback::default();
    let key = remotes::KeyPress {
        slot: Some(4),
        button: "Number1".into(),
        source: remotes::KeySource::Rf,
        press: true,
    };
    feedback.key(remote, &key, 100);
    assert!(feedback.lights.lit(&remote.id, "Number1", 110));
    assert!(feedback.last.is_none());
    feedback.lights.expire(100 + remotes::GLOW_MS);
    assert!(!feedback.lights.active(100));
}

#[test]
fn companion_key_feedback_preserves_the_remote_name_and_raw_button() {
    let mut inventory = remotes::Remotes::default();
    inventory.apply_rf_status(&serde_json::json!({"slots": [
        {"slot": 1, "active": true, "model": "companion", "model_name": "Den"},
        {"slot": 2, "active": true, "model": "elite", "model_name": "Screen"}
    ]}));
    let mut feedback = RemoteFeedback::default();
    let mut now = 1000;
    for (slot, name, button, label) in [
        (1, "Den", "Ha1", "Light 1 · HA1"),
        (1, "Den", "Ha2", "Light 2 · HA2"),
        (1, "Den", "Ha3", "Plug 1 · HA3"),
        (1, "Den", "Ha4", "Plug 2 · HA4"),
        (1, "Den", "RockerUp", "Rocker up"),
        (1, "Den", "RockerDown", "Rocker down"),
        (1, "Den", "VolumeUp", "Volume up"),
        (2, "Screen", "Ha2", "Ha2"),
    ] {
        let mut key = remotes::KeyPress {
            slot: Some(slot),
            button: button.into(),
            press: true,
            source: remotes::KeySource::Rf,
        };
        let remote = inventory.who_pressed(&key).unwrap();
        feedback.key(remote, &key, now);
        assert!(feedback.lights.lit(&remote.id, button, now + 1));
        let expected = (name.to_owned(), label.to_owned());
        assert_eq!(feedback.last.as_ref(), Some(&expected));

        key.press = false;
        now += remotes::LIT_MIN_MS + 1;
        feedback.key(remote, &key, now);
        assert!(!feedback.lights.lit(&remote.id, button, now + 1));
        assert_eq!(feedback.last.as_ref(), Some(&expected));

        // A late release of another key must not replace the most recent press.
        key.button = "Select".into();
        feedback.key(remote, &key, now + 2);
        assert_eq!(feedback.last.as_ref(), Some(&expected));
        now += 500;
    }
}

struct Companion {
    root: FocusHandle,
    pad: FocusHandle,
    address: Entity<TextField>,
    form: Form,
    saved: Option<Vec<account::Profile>>,
    forget: Option<account::Profile>,
    filter: Entity<TextField>,
    nearby: Arc<[FoundHub]>,
    confirmed: Arc<Confirmed>,
    searching: bool,
    login: Option<Origin>,
    preview_only: bool,
    client: Option<Client>,
    session: u64,
    hub: Option<Hub>,
    stream: Option<Listener>,
    live: bool,
    online: bool,
    polling: bool,
    last_check: Instant,
    need_sync: bool,
    page: Page,
    follow: bool,
    tab: Tab,
    sidebar: bool,
    editor: Option<Editor>,
    library: Option<Entity<Panel>>,
    demo_link: Option<Link>,
    mapper: Option<mapper::Draft>,
    demo_maps: std::collections::HashMap<String, Value>,
    pending: Option<&'static str>,
    problem: Option<String>,
    feedback: Option<(String, Instant)>,
    remote_feedback: RemoteFeedback,
    epoch: Instant,
    width: f32,
    height: f32,
}

fn field(
    label: &'static str,
    placeholder: &'static str,
    cx: &mut Context<Companion>,
) -> Entity<TextField> {
    cx.new(|cx| TextField::new(label, placeholder, cx))
}
fn set(field: &Entity<TextField>, value: &str, cx: &mut Context<Companion>) {
    field.update(cx, |f, cx| f.set_text(value, cx));
}

impl SignIn for Companion {
    fn form(&mut self) -> &mut Form {
        &mut self.form
    }
    fn authenticate(&mut self, choice: Choice, cx: &mut Context<Self>) {
        let Some(origin) = self.login.clone() else {
            return;
        };
        if self.pending.is_some() || self.preview_only || self.hub.is_some() {
            return;
        }
        match self.form.take(choice, cx) {
            Ok(submit) => self.authorize(origin, Some(submit), cx),
            Err(msg) => {
                self.problem = Some(msg.into());
                cx.notify();
            }
        }
    }
}

enum OpenResult {
    Challenge(Origin, Selection),
    Connected(Box<(Client, Hub)>),
}

const CLIENT: account::App = account::App::Companion;

fn open_hub(
    origin: Origin,
    nearby: Arc<[FoundHub]>,
    confirmed: Arc<Confirmed>,
    submit: Option<Submission>,
    attempt: account::Attempt,
) -> api::Result<OpenResult> {
    if !attempt.active() {
        return Err(Error::Account(account::Error::Cancelled));
    }
    let (client, challenge) = if let Some(post) = submit {
        let mut client = Client::new(origin);
        if let Some(target) = &post.target {
            if target.origin() != client.origin.display() {
                return Err(Error::Address);
            }
            let access = post.authenticate(CLIENT).map_err(Error::Account)?;
            client.attach(access)?;
        } else {
            if !matches!(post.choice, Choice::Password(account::Mode::Once))
                || !post.attempt.active()
            {
                return Err(Error::Address);
            }
            client.login(&post.username, &post.password)?;
        }
        drop(post);
        (client, None)
    } else {
        let (origin, mut selection) = origin.challenge(&nearby)?;
        let mut client = Client::new(origin);
        client.check_gateway()?;
        if let Some(access) = selection
            .restore(CLIENT, &attempt)
            .map_err(Error::Account)?
        {
            client.attach(access)?
        }
        (client, Some(selection))
    };
    if !attempt.active() {
        return Err(Error::Account(account::Error::Cancelled));
    }
    match client.load(&nearby, &confirmed) {
        Ok(hub) => Ok(OpenResult::Connected(Box::new((client, hub)))),
        Err(Error::Login) if challenge.is_some() && !client.signed_in() => {
            Ok(OpenResult::Challenge(client.origin, challenge.unwrap()))
        }
        Err(error) => {
            // A transport error does not revoke an existing remembered login.
            if client.signed_in() && !client.remembered() {
                let _ = client.logout();
            }
            Err(error)
        }
    }
}

impl Companion {
    fn new(
        window: &mut Window,
        cx: &mut Context<Self>,
        preview_only: bool,
        address: Option<String>,
    ) -> Self {
        let filter = field("Filter commands", "Search commands", cx);
        cx.observe(&filter, |_, _, cx| cx.notify()).detach();
        let mut app = Self {
            root: cx.focus_handle(),
            pad: cx.focus_handle().tab_stop(true),
            address: field("Hub address", "harmony-hub.local or 192.168.1.50", cx),
            form: Form::new(cx),
            saved: None,
            forget: None,
            filter,
            nearby: Arc::default(),
            confirmed: Arc::default(),
            searching: false,
            login: None,
            preview_only,
            client: None,
            session: 0,
            hub: None,
            stream: None,
            live: false,
            online: false,
            polling: false,
            last_check: Instant::now(),
            need_sync: false,
            page: Page::Home,
            follow: true,
            tab: Tab::Pad,
            sidebar: false,
            editor: None,
            library: None,
            demo_link: None,
            mapper: None,
            demo_maps: Default::default(),
            pending: None,
            problem: None,
            feedback: None,
            remote_feedback: RemoteFeedback::default(),
            epoch: Instant::now(),
            width: 1100.,
            height: 780.,
        };
        if preview_only {
            app.open_demo(window, cx);
        } else if let Some(address) = address {
            set(&app.address, &address, cx);
            app.connect(cx);
        } else {
            app.discover_for_startup(account_form::supports_saved(CLIENT), cx);
            window.focus(&app.address.read(cx).focus_handle(cx), cx);
        }
        cx.spawn(async move |weak, cx| loop {
            let Ok(speed) = weak.update(cx, |this, cx| this.tick(cx)) else {
                break;
            };
            cx.background_executor().timer(speed).await;
        })
        .detach();
        app
    }

    fn open_equipment(&mut self, area: Area, cx: &mut Context<Self>) {
        self.equipment_page(area, None, cx)
    }
    fn equipment_page(
        &mut self,
        area: Area,
        remote: Option<remotes::Remote>,
        cx: &mut Context<Self>,
    ) {
        if !self.may_operate() {
            return;
        }
        let Some(hub) = self.hub.as_ref().filter(|h| h.admin) else {
            return;
        };
        let source = if let Some(client) = self.client.clone() {
            Link::live(move |call| client.equipment(call)).bound_to(hub.unit.as_deref())
        } else {
            self.demo_link
                .get_or_insert_with(|| {
                    Link::preview(
                        hub.devices.iter().map(|d| d.raw.clone()).collect(),
                        vec![
                            "apple-tv".into(),
                            hng_core::hub::plugins::PS3_BD_REMOTE_ID.into(),
                        ],
                    )
                })
                .clone()
        };
        let session = self.session;
        let panel = cx.new(|cx| Panel::open(source, area, false, hub.name.clone(), remote, cx));
        cx.subscribe(&panel, move |this, entity, ev: &equipment::Event, cx| {
            if this.session != session || this.library.as_ref() != Some(&entity) {
                return;
            }
            let panel = entity.read(cx);
            let dirty = panel.changed();
            if let Some(h) = &mut this.hub {
                if let Some(rows) = panel.demo_devices() {
                    h.devices = rows
                        .into_iter()
                        .filter_map(model::Device::from_row)
                        .collect()
                }
                if let Some(hands) = panel.demo_remotes() {
                    h.remotes = hands
                }
            }
            this.library = None;
            if let equipment::Event::Map(remote) = ev {
                this.page = Page::Remotes;
                if !this.need_sync && (this.demo() || !dirty) {
                    this.open_map(remote.clone(), cx)
                } else {
                    this.refresh_then_map(Some(remote.clone()), cx)
                }
            } else if (dirty || this.need_sync) && !this.demo() {
                this.refresh(cx)
            }
            cx.notify()
        })
        .detach();
        self.sidebar = false;
        self.library = Some(panel);
        cx.notify()
    }
    fn demo(&self) -> bool {
        self.hub.is_some() && self.client.is_none()
    }
    fn may_operate(&self) -> bool {
        self.online
            && self.pending.is_none()
            && self.editor.is_none()
            && self.mapper.is_none()
            && self.library.is_none()
            && !self.need_sync
            && self.hub.as_ref().is_some_and(|h| !h.state.busy)
    }
    fn pad_enabled(&self) -> bool {
        self.may_operate()
            && self.hub.as_ref().is_some_and(|h| match &self.page {
                Page::Activity(k) => h.state.running(k),
                Page::Device(k) => h.device(k).is_some(),
                _ => false,
            })
    }
    fn discover(&mut self, cx: &mut Context<Self>) {
        self.discover_for_startup(false, cx)
    }
    fn discover_for_startup(&mut self, startup: bool, cx: &mut Context<Self>) {
        if self.preview_only || self.searching || self.hub.is_some() {
            return;
        }
        self.searching = true;
        self.nearby = Arc::default();
        let session = self.session;
        cx.spawn(async move |this, cx| {
            let (hubs, preferred) = cx
                .background_executor()
                .spawn(async move {
                    let found = discover::discover(discover::LISTEN);
                    let preferred = if startup {
                        account_form::accounts(CLIENT).startup_hub(&found)
                    } else {
                        None
                    };
                    (found, preferred)
                })
                .await;
            let _ = this.update(cx, |this, cx| {
                if this.session == session {
                    this.searching = false;
                    this.nearby = hubs.into();
                    if let Some(address) = preferred.filter(|_| {
                        this.pending.is_none()
                            && this.login.is_none()
                            && this.saved.is_none()
                            && this.problem.is_none()
                            && this.address.read(cx).text().is_empty()
                    }) {
                        set(&this.address, &address.to_string(), cx);
                        this.connect(cx);
                    }
                    cx.notify();
                }
            });
        })
        .detach();
        cx.notify();
    }
    fn connect(&mut self, cx: &mut Context<Self>) {
        if self.preview_only || self.pending.is_some() || self.hub.is_some() {
            return;
        }
        if self.login.is_some() {
            self.authenticate(Choice::Password(account::Mode::Once), cx);
            return;
        }
        self.form.reset(cx);
        self.saved = None;
        self.forget = None;
        match Origin::parse(self.address.read(cx).text()) {
            Ok(origin) => self.authorize(origin, None, cx),
            Err(e) => {
                self.problem = Some(e.message());
                cx.notify();
            }
        }
    }

    fn authorize(
        &mut self,
        origin: Origin,
        submission: Option<Submission>,
        cx: &mut Context<Self>,
    ) {
        let signing = submission.is_some();
        self.pending = Some(if signing {
            "Signing in…"
        } else {
            "Connecting…"
        });
        self.problem = None;
        self.searching = false;
        self.session += 1;
        let session = self.session;
        let attempt = self.form.attempt.clone();
        let nearby = self.nearby.clone();
        let confirmed = self.confirmed.clone();
        cx.spawn(async move |this, cx| {
            let fence = attempt.clone();
            let result = cx
                .background_executor()
                .spawn(async move { open_hub(origin, nearby, confirmed, submission, fence) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if this.session != session || !this.form.attempt.current(&attempt) {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(OpenResult::Connected(connection)) => {
                        let (client, hub) = *connection;
                        this.login = None;
                        this.form.reset(cx);
                        this.problem = client.access().and_then(|a| a.notice.map(String::from));
                        this.stream = Some(Listener::start(client.clone()));
                        this.client = Some(client);
                        this.replace(hub, true);
                    }
                    Ok(OpenResult::Challenge(origin, selection)) => {
                        this.login = Some(origin);
                        this.form.set(selection, cx);
                    }
                    Err(e) => {
                        if matches!(
                            e,
                            Error::Account(account::Error::Changed | account::Error::AuthOff)
                                | Error::Gateway
                        ) {
                            this.form.reset(cx);
                            this.login = None;
                        } else if matches!(e, Error::Account(account::Error::Revoked)) {
                            if let Some(s) = &mut this.form.selection {
                                s.profiles.clear()
                            }
                        }
                        this.problem = Some(if signing && e == Error::Login {
                            "Check your Hub username and password.".into()
                        } else {
                            e.message()
                        });
                    }
                }
                cx.notify();
            });
        })
        .detach();
        cx.notify();
    }
    fn saved_accounts(&mut self, cx: &mut Context<Self>) {
        if self.preview_only || self.login.is_some() || self.pending.is_some() {
            return;
        }
        self.forget = None;
        if self.saved.take().is_none() {
            self.update_saved(None, cx);
        }
        cx.notify();
    }
    // Secret Service and the Flatpak portal can wait for the desktop.
    // Keep that work off the event thread and discard stale replies.
    fn update_saved(&mut self, remove: Option<account::Profile>, cx: &mut Context<Self>) {
        let session = self.session;
        self.pending = Some("Checking saved accounts…");
        self.problem = None;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    let accounts = account_form::accounts(CLIENT);
                    if let Some(item) = remove {
                        accounts.forget(&item)?;
                    }
                    accounts.profiles()
                })
                .await;
            let _ = this.update(cx, |this, cx| {
                if session != this.session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(profiles) => this.saved = Some(profiles),
                    Err(e) => {
                        this.saved = None;
                        this.problem = Some(e.message().into());
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn forget_account(&mut self, item: account::Profile, cx: &mut Context<Self>) {
        if self.preview_only || self.pending.is_some() || self.login.is_some() {
            return;
        }
        let Some(saved) = self.saved.as_ref() else {
            return;
        };
        if !saved.contains(&item) {
            return;
        }
        if self.forget.as_ref() != Some(&item) {
            self.forget = Some(item)
        } else {
            self.forget = None;
            self.update_saved(Some(item), cx);
        }
        cx.notify()
    }
    fn switch_hub(&mut self, cx: &mut Context<Self>) {
        if self.pending.is_some()
            || self.editor.is_some()
            || self.mapper.is_some()
            || self.library.is_some()
            || self.preview_only
        {
            return;
        }
        self.reset(cx);
        self.discover(cx)
    }

    fn replace(&mut self, hub: Hub, first: bool) {
        // Only a completed load for the current session can update history.
        if let (Some(id), Some(mb)) = (&hub.measured_unit, hub.ram_mb) {
            Arc::make_mut(&mut self.confirmed).record(id, mb);
        }
        if first
            || self.follow
            || match &self.page {
                Page::Activity(k) => hub.activity(k).is_none(),
                Page::Device(k) => hub.device(k).is_none(),
                _ => false,
            }
        {
            self.page = hub.selected();
            self.follow = true;
            self.tab = Tab::Pad;
        }
        if !hub.admin {
            self.editor = None;
        }
        self.last_check = Instant::now();
        self.hub = Some(hub);
        self.online = true;
    }
    fn open_demo(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        if self.pending.is_some() || self.client.is_some() {
            return;
        }
        self.session += 1;
        self.searching = false;
        self.login = None;
        self.problem = None;
        self.form.reset(cx);
        self.saved = None;
        self.forget = None;
        let mut home = demo::home();
        home.devices.push(demo::matter_buttons());
        self.replace(home, true);
        window.focus(&self.pad, cx);
        cx.notify();
    }
    fn reset(&mut self, cx: &mut Context<Self>) {
        self.session += 1;
        self.stream = None;
        self.client = None;
        self.mapper = None;
        self.library = None;
        self.demo_link = None;
        self.demo_maps.clear();
        self.hub = None;
        self.online = false;
        self.live = false;
        self.need_sync = false;
        self.polling = false;
        self.pending = None;
        self.searching = false;
        self.editor = None;
        self.problem = None;
        self.feedback = None;
        self.remote_feedback = RemoteFeedback::default();
        self.sidebar = false;
        self.login = None;
        self.page = Page::Home;
        self.follow = true;
        self.form.reset(cx);
        self.saved = None;
        self.forget = None;
        set(&self.filter, "", cx);
        cx.notify();
    }
    fn disconnect(&mut self, cx: &mut Context<Self>) {
        if self.preview_only
            || self.pending.is_some()
            || self.editor.is_some()
            || self.mapper.is_some()
            || self.library.is_some()
        {
            return;
        }
        let old = self.client.take();
        self.reset(cx);
        let session = self.session;
        if let Some(client) = old.filter(Client::signed_in) {
            self.pending = Some("Signing out…");
            cx.spawn(async move |this, cx| {
                let result = cx
                    .background_executor()
                    .spawn(async move { client.logout() })
                    .await;
                let _ = this.update(cx, |this, cx| {
                    if this.session != session {
                        return;
                    }
                    this.pending = None;
                    if let Err(e) = result {
                        this.problem = match e {
                            Error::Login => None,
                            Error::Account(e) => Some(e.message().into()),
                            _ => Some(
                                "Session ended locally. The Hub could not confirm sign-out.".into(),
                            ),
                        }
                    }
                    cx.notify();
                });
            })
            .detach();
        }
        self.discover(cx);
    }

    fn failed(&mut self, e: Error, cx: &mut Context<Self>) {
        self.pending = None;
        if matches!(
            e,
            Error::Login
                | Error::Account(
                    account::Error::Changed | account::Error::Revoked | account::Error::AuthOff
                )
        ) {
            self.reset(cx);
            self.problem = Some(
                "Your Hub session ended. Select the Hub again to check its identity and sign in."
                    .into(),
            );
        } else {
            self.problem = Some(e.message());
            if matches!(e, Error::Network | Error::Invalid) {
                self.online = false;
            }
        }
        cx.notify();
    }

    fn choose(&mut self, page: Page, window: &mut Window, cx: &mut Context<Self>) {
        if self.editor.is_some() || self.mapper.is_some() || self.library.is_some() {
            return;
        }
        self.follow = self.hub.as_ref().is_some_and(|h| page == h.selected());
        self.page = page;
        self.tab = Tab::Pad;
        self.sidebar = false;
        self.feedback = None;
        if self.online {
            self.problem = None;
        }
        set(&self.filter, "", cx);
        window.focus(&self.pad, cx);
        cx.notify();
    }
    fn refresh(&mut self, cx: &mut Context<Self>) {
        self.refresh_then_map(None, cx)
    }
    fn refresh_then_map(&mut self, remote: Option<remotes::Remote>, cx: &mut Context<Self>) {
        if self.pending.is_some()
            || self.editor.is_some()
            || self.mapper.is_some()
            || self.library.is_some()
        {
            return;
        }
        let Some(client) = self.client.clone() else {
            return;
        };
        let nearby = self.nearby.clone();
        let confirmed = self.confirmed.clone();
        self.pending = Some("Refreshing…");
        self.need_sync = false;
        self.problem = None;
        let session = self.session;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.load(&nearby, &confirmed) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if this.session != session {
                    return;
                }
                this.pending = None;
                this.last_check = Instant::now();
                match result {
                    Ok(hub) => {
                        this.replace(hub, false);
                        if let Some(r) = remote {
                            if this
                                .hub
                                .as_ref()
                                .and_then(|h| h.remotes.get(&r.id))
                                .is_some_and(|fresh| fresh.kind == r.kind && fresh.model == r.model)
                                && this.may_operate()
                            {
                                this.open_map(r, cx)
                            } else {
                                this.problem = Some(
                                    "Check the current remote and Hub status before mapping."
                                        .into(),
                                )
                            }
                        }
                    }
                    Err(e) => {
                        this.online = false;
                        this.failed(e, cx);
                    }
                }
                cx.notify();
            });
        })
        .detach();
        cx.notify();
    }

    fn apply_state(&mut self, state: State) {
        let Some(hub) = &mut self.hub else { return };
        hub.state = state;
        if self.follow
            && self.editor.is_none()
            && self.mapper.is_none()
            && self.library.is_none()
            && self.page != hub.selected()
        {
            self.page = hub.selected();
            self.tab = Tab::Pad;
        }
    }
    fn poll(&mut self, cx: &mut Context<Self>) {
        if self.polling || self.pending.is_some() {
            return;
        }
        let Some(client) = self.client.clone() else {
            return;
        };
        self.polling = true;
        self.last_check = Instant::now();
        let session = self.session;
        let started = self.last_check;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.current() })
                .await;
            let _ = this.update(cx, |this, cx| {
                if session != this.session {
                    return;
                }
                this.polling = false;
                if this.pending.is_some() || started != this.last_check {
                    return;
                }
                match result {
                    Ok(state) => {
                        if !this.online {
                            this.online = true;
                            this.need_sync = true;
                            this.problem = None;
                        }
                        this.apply_state(state);
                    }
                    Err(e) => {
                        this.online = false;
                        this.failed(e, cx);
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }
    fn now(&self) -> u64 {
        self.epoch.elapsed().as_millis() as u64
    }
    fn on_wire(&mut self, text: &str) {
        let Ok(value) = serde_json::from_str::<Value>(text) else {
            return;
        };
        if let Some(state) = State::from_event(&value) {
            self.apply_state(state);
            if self.online {
                self.last_check = Instant::now();
            }
        } else if value["type"] == "config_changed" {
            self.need_sync = true;
        }
        let now = self.now();
        let Some(hub) = &mut self.hub else { return };
        let event = remotes::parse_event(text);
        if let remotes::Event::Key(key) = &event {
            if let Some(remote) = hub.remotes.who_pressed(key) {
                self.remote_feedback.key(remote, key, now);
            }
        }
        hub.remotes.apply(&event);
    }

    fn tick(&mut self, cx: &mut Context<Self>) -> Duration {
        if self.hub.is_none() {
            return Duration::from_millis(180);
        }
        let mut redraw = false;
        let events: Vec<_> = self
            .stream
            .as_ref()
            .map(|s| s.events.try_iter().take(32).collect())
            .unwrap_or_default();
        for event in events {
            redraw = true;
            match event {
                Event::Connected => {
                    self.live = true;
                }
                Event::Lost => {
                    self.live = false;
                    self.last_check = Instant::now() - Duration::from_secs(5);
                }
                Event::Text(text) => self.on_wire(&text),
            }
        }
        if self
            .feedback
            .as_ref()
            .is_some_and(|(_, at)| at.elapsed() > Duration::from_millis(2600))
        {
            self.feedback = None;
            redraw = true;
        }
        if self.need_sync
            && self.online
            && self.pending.is_none()
            && self.editor.is_none()
            && self.mapper.is_none()
            && self.library.is_none()
        {
            self.refresh(cx);
        } else if self.last_check.elapsed()
            > Duration::from_secs(if self.live && self.online { 12 } else { 3 })
        {
            self.poll(cx);
        }
        let lighting = self.page == Page::Remotes
            && self
                .remote_feedback
                .lights
                .active(self.now().saturating_sub(60));
        self.remote_feedback.lights.expire(self.now());
        if redraw || lighting {
            cx.notify();
        }
        Duration::from_millis(if lighting {
            25
        } else if self.stream.is_some() {
            65
        } else {
            160
        })
    }

    fn press(&mut self, key: &str, window: &mut Window, cx: &mut Context<Self>) {
        if !self.pad_enabled() {
            return;
        }
        let Some(command) = self.hub.as_ref().and_then(|h| h.resolve(&self.page, key)) else {
            return;
        };
        window.focus(&self.pad, cx);
        self.send(command, cx);
    }

    fn send(&mut self, command: Command, cx: &mut Context<Self>) {
        if !self.pad_enabled() {
            return;
        }
        let Some(device) = self.hub.as_ref().and_then(|h| h.device(&command.device)) else {
            return;
        };
        if !device.distinct(&command) {
            return;
        }
        let feedback = format!(
            "{}  ·  {}",
            device.name,
            remote_art::key_words(&command.name)
        );
        self.problem = None;
        let Some(client) = self.client.clone() else {
            self.feedback = Some((feedback, Instant::now()));
            cx.notify();
            return;
        };
        self.pending = Some("Sending…");
        let session = self.session;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { client.send(&command) })
                .await;
            let _ = this.update(cx, |this, cx| {
                if this.session != session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(()) => this.feedback = Some((feedback, Instant::now())),
                    Err(e) => this.failed(e, cx),
                }
                cx.notify();
            });
        })
        .detach();
        cx.notify();
    }

    fn switch(&mut self, key: Option<String>, window: &mut Window, cx: &mut Context<Self>) {
        if !self.may_operate() {
            return;
        }
        let Some(hub) = &self.hub else { return };
        if match &key {
            Some(a) => hub.activity(a).is_none() || hub.state.running(a),
            None => hub.state.phase == 0,
        } {
            return;
        }
        self.problem = None;
        self.feedback = None;
        self.follow = true;
        self.sidebar = false;
        self.tab = Tab::Pad;
        window.focus(&self.pad, cx);
        let Some(client) = self.client.clone() else {
            let state = State {
                phase: if key.is_some() { 2 } else { 0 },
                activity: key.unwrap_or_else(|| "-1".into()),
                ..Default::default()
            };
            self.apply_state(state);
            cx.notify();
            return;
        };
        self.pending = Some(if key.is_some() {
            "Starting…"
        } else {
            "Powering off…"
        });
        let session = self.session;
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    client.switch(key.as_deref())?;
                    client.current()
                })
                .await;
            let _ = this.update(cx, |this, cx| {
                if this.session != session {
                    return;
                }
                this.pending = None;
                match result {
                    Ok(state) => {
                        this.apply_state(state);
                        this.last_check = Instant::now() - Duration::from_secs(11);
                    }
                    Err(e) => this.failed(e, cx),
                }
                cx.notify();
            });
        })
        .detach();
        cx.notify();
    }
    fn key_down(&mut self, event: &KeyDownEvent, window: &mut Window, cx: &mut Context<Self>) {
        let stroke = &event.keystroke;
        if !self.pad.is_focused(window)
            || self.sidebar
            || self.tab != Tab::Pad
            || stroke.modifiers.control
            || stroke.modifiers.platform
            || stroke.modifiers.alt
            || !self.pad_enabled()
        {
            return;
        }
        let key = match stroke.key.as_str() {
            "up" => "DirectionUp",
            "down" => "DirectionDown",
            "left" => "DirectionLeft",
            "right" => "DirectionRight",
            "enter" => "Select",
            "backspace" => "Back",
            "h" => "Home",
            "m" => "VolumeMute",
            "p" => "Pause",
            "=" | "+" => "VolumeUp",
            "-" => "VolumeDown",
            "space" => {
                if self
                    .hub
                    .as_ref()
                    .and_then(|h| h.resolve(&self.page, "Play"))
                    .is_some()
                {
                    "Play"
                } else {
                    "PlayPause"
                }
            }
            _ => return,
        };
        if event.is_held
            && !matches!(
                key,
                "DirectionUp"
                    | "DirectionDown"
                    | "DirectionLeft"
                    | "DirectionRight"
                    | "VolumeUp"
                    | "VolumeDown"
            )
        {
            return;
        }
        cx.stop_propagation();
        self.press(key, window, cx);
    }
}

impl Render for Companion {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        self.width = window.viewport_size().width.into();
        self.height = window.viewport_size().height.into();
        let content = if let Some(hub) = &self.hub {
            if let Some(panel) = &self.library {
                panel.clone().into_any_element()
            } else if let Some(draft) = &self.mapper {
                self.map_view(hub, draft, cx)
            } else if let Some(editor) = &self.editor {
                self.edit_view(hub, editor, cx)
            } else {
                self.console(hub, cx)
            }
        } else {
            self.connect_view(cx)
        };
        div()
            .size_full()
            .flex()
            .flex_col()
            .bg(theme::canvas())
            .text_color(theme::text())
            .text_size(px(14.))
            .key_context("Companion")
            .track_focus(&self.root)
            .on_action(cx.listener(|this, _: &Submit, window, cx| {
                if this.login.is_some() {
                    this.form.next_field(window, cx)
                } else if this.hub.is_none() {
                    this.connect(cx);
                }
            }))
            .on_action(cx.listener(|_, _: &FocusNext, window, cx| window.focus_next(cx)))
            .on_action(cx.listener(|_, _: &FocusPrevious, window, cx| window.focus_prev(cx)))
            .on_key_down(cx.listener(Self::key_down))
            .child(content)
    }
}

// Give the standalone app its own launcher and window identity. An existing
// Setup package can keep its launcher and command through upgrades and removal.
fn launcher(executable: &std::path::Path) -> (&'static str, &'static str) {
    if executable.ends_with("harmony-ng-companion-app") {
        (
            "harmony-ng-companion-app",
            "io.github.avias8.harmonyng.companion",
        )
    } else {
        ("harmony-ng-companion", "harmony-ng-companion")
    }
}

#[test]
fn standalone_and_bundled_launchers_are_distinct() {
    use std::path::Path;
    let app = launcher(Path::new("/app/bin/harmony-ng-companion-app"));
    assert_eq!(
        app,
        launcher(Path::new("/usr/bin/harmony-ng-companion-app"))
    );
    assert_eq!(app.1, "io.github.avias8.harmonyng.companion");
    let bundle = launcher(Path::new("/usr/lib/harmony-ng/harmony-ng-companion"));
    assert_eq!(bundle.1, "harmony-ng-companion");
    assert_ne!(bundle.0, app.0);
}

fn main() {
    let (command, app_id) = launcher(&std::env::current_exe().unwrap_or_default());
    let mut preview = false;
    let mut address = None;
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--preview" => preview = true,
            "--version" => {
                let version = include_str!("../../assets/companion-version.txt").trim();
                match option_env!("HNG_COMPANION_PREVIEW") {
                    Some(n) if !n.is_empty() => {
                        println!("Harmony-NG Companion {version}-preview.{n}")
                    }
                    _ => println!("Harmony-NG Companion {version}"),
                }
                return;
            }
            "--connect" => {
                address = args.next();
                if address.is_none() {
                    eprintln!("Enter a Hub address after --connect.");
                    std::process::exit(2)
                }
            }
            "--help" | "-h" => {
                println!("{command} [--preview | --connect HOST[:PORT]] [--version]");
                return;
            }
            _ => {
                eprintln!("Unknown argument. See --help.");
                std::process::exit(2)
            }
        }
    }
    gpui_platform::application().run(move |cx: &mut App| {
        text_field::bind_keys(cx);
        cx.bind_keys([
            KeyBinding::new("enter", Submit, Some("TextField")),
            KeyBinding::new("tab", FocusNext, None),
            KeyBinding::new("shift-tab", FocusPrevious, None),
        ]);
        let (w, h) = cx
            .primary_display()
            .map(|d| {
                let s = d.visible_bounds().size;
                (
                    (f32::from(s.width) - 64.).clamp(386., 1160.),
                    (f32::from(s.height) - 66.).clamp(510., 810.),
                )
            })
            .unwrap_or((1060., 730.));
        let bounds = Bounds::centered(None, size(px(w), px(h)), cx);
        cx.open_window(
            WindowOptions {
                app_id: Some(app_id.into()),
                titlebar: Some(TitlebarOptions {
                    title: Some(
                        if preview {
                            "Harmony-NG Companion Preview"
                        } else {
                            "Harmony-NG Companion"
                        }
                        .into(),
                    ),
                    ..Default::default()
                }),
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                window_min_size: Some(size(px(386.), px(510.))),
                ..Default::default()
            },
            move |window, cx| cx.new(|cx| Companion::new(window, cx, preview, address)),
        )
        .detach_and_log_err(cx);
        cx.on_window_closed(|cx, _| {
            if cx.windows().is_empty() {
                cx.quit()
            }
        })
        .detach();
        cx.activate(true);
    });
}
