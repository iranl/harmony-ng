//! The phone already holds a token for a Hub with sign-in on, so it goes straight to the list. A
//! Hub with sign-in off is offered to turn it on, with an admin account made here; the phone then
//! signs in as usual and keeps a token. The passwords are emptied once they have done their work.

mod bridge;
mod device;
use gpui::{
    ClickEvent, Context, Div, Entity, FontWeight, IntoElement, ParentElement, SharedString, Styled,
    Task, TextContentType, div, prelude::*, px,
};
use hng_plugins::{BundledAction, Kind, PS3_BD_REMOTE_ID};

use super::{HngApp, Screen};
use crate::hub::{self, HubError, StoredLogin};
use crate::plugins::{self, Entry, OnHub, PluginError, State, Stop};
use crate::problems::Problem;
use crate::store;
use crate::text_input::TextInput;
use crate::theme::{self, size};
use crate::ui::{self, Tone};

/// What runs.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Busy {
    Looking,
    SigningIn,
    Saving,
    Installing(String),
    Removing(String),
}

pub struct Plugins {
    username: Entity<TextInput>,
    password: Entity<TextInput>,
    confirm: Entity<TextInput>,
    /// The Hub's sign-in is off: the turn-on form comes first.
    sign_in_off: bool,
    on_hub: Option<OnHub>,
    show_usage: bool,
    expanded: Option<String>,
    entries: Vec<Entry>,
    busy: Option<Busy>,
    problem: Option<Stop>,
    /// The kept problem behind it, for Copy.
    kept: Option<Problem>,
    /// A line on what the last action did ("… was removed").
    notice: Option<String>,
    kind: Option<Kind>,
    /// The whole library, every kind: opened only when the user asks for it.
    all: bool,
    /// A plugin to install as soon as the Hub's lists are read and its sign-in is on
    /// (the Hub page's "Add Matter support").
    pending: Option<String>,
    /// Opened from the Hub page, which Back and Done return to.
    from_hub_page: bool,
    removing: Option<usize>,
    form: Option<device::Form>,
    bridge: Option<bridge::Recovery>,
    work: Option<Task<()>>,
}

impl Plugins {
    pub fn new(cx: &mut Context<HngApp>) -> Self {
        Plugins {
            username: cx.new(|cx| {
                let mut input = TextInput::new("User name", TextContentType::Username, cx);
                input.set_text("admin", cx);
                input
            }),
            password: cx.new(|cx| TextInput::new("Password", TextContentType::Password, cx)),
            confirm: cx.new(|cx| TextInput::new("Password again", TextContentType::Password, cx)),
            sign_in_off: false,
            on_hub: None,
            show_usage: false,
            expanded: None,
            entries: Vec::new(),
            busy: None,
            problem: None,
            kept: None,
            notice: None,
            kind: None,
            all: false,
            pending: None,
            from_hub_page: false,
            removing: None,
            form: None,
            bridge: None,
            work: None,
        }
    }
}

/// What the background work gives back.
type Lists = (OnHub, Vec<Entry>);

impl Plugins {
    pub(super) fn scroll_id(&self) -> &'static str {
        if self.form.is_some() {
            "plugin-device"
        } else if self.bridge.is_some() {
            "matter-setup"
        } else {
            "plugins"
        }
    }
    fn title(&self) -> &'static str {
        if self.all {
            return "Plugin library";
        }
        match self.kind {
            None => "Matter",
            Some(Kind::Remote) => "Remote plugins",
            Some(Kind::Device) => "Device plugins",
        }
    }
}

impl HngApp {
    /// The Hub page's Matter row: the Matter bridge's entry.
    pub(super) fn open_plugins(&mut self, cx: &mut Context<Self>) {
        self.library(None, true, cx)
    }
    /// The Hub page's "Add Matter support": the Matter entry, installing at once. The free-space
    /// and sign-in checks of a tap on Install still come first.
    pub(super) fn add_matter(&mut self, cx: &mut Context<Self>) {
        self.library(None, true, cx);
        self.plugins.pending = Some(hng_plugins::matter::MATTER_ID.to_owned());
    }
    /// The Hub page's Matter row once the bridge is installed: how to add it to a home app.
    pub(super) fn open_matter_pairing(&mut self, cx: &mut Context<Self>) {
        self.library(None, true, cx);
        self.plugins.bridge = Some(bridge::Recovery::new(false, cx));
    }
    /// The Hub page's "More plugins": every plugin the Hub has or can get.
    pub(super) fn open_plugin_library(&mut self, cx: &mut Context<Self>) {
        self.library(None, true, cx);
        self.plugins.all = true;
    }
    pub(super) fn open_device_plugins(&mut self, cx: &mut Context<Self>) {
        self.library(Some(Kind::Device), false, cx)
    }
    pub(super) fn open_remote_plugins(&mut self, cx: &mut Context<Self>) {
        self.remotes.stop();
        self.library(Some(Kind::Remote), false, cx)
    }
    fn library(&mut self, kind: Option<Kind>, from_hub_page: bool, cx: &mut Context<Self>) {
        self.leave_remote();
        self.plugins = Plugins::new(cx);
        self.plugins.kind = kind;
        self.plugins.from_hub_page = from_hub_page;
        self.screen = Screen::Plugins;
        self.look_for_plugins(cx);
    }
    /// Installs the plugin the Hub page asked for, once the lists are in and sign-in is on.
    fn install_pending(&mut self, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        if p.sign_in_off || p.busy.is_some() || p.on_hub.is_none() {
            return;
        }
        let Some(id) = p.pending.take() else { return };
        match p.entries.iter().position(|e| e.id() == id) {
            Some(i) if p.entries[i].can_install() => self.plugin_install(i, cx),
            // already there (installed meanwhile) or the Hub cannot run it: the row says why
            _ => {}
        }
    }
    pub(super) fn close_plugins(&mut self, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        if p.busy.is_some() && p.busy != Some(Busy::Looking) {
            return;
        }
        if p.form.take().is_some() || p.bridge.take().is_some() {
            p.work = None;
            cx.notify();
            return;
        }
        let kind = p.kind;
        let from_hub_page = p.from_hub_page;
        self.plugins = Plugins::new(cx);
        if from_hub_page {
            self.open_hub_page(cx)
        } else if kind == Some(Kind::Remote) {
            self.open_remotes(cx)
        } else {
            self.show_remote(cx)
        }
    }
    fn restore_remote(&mut self, action: BundledAction, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        if self.plugins.busy.is_some() {
            return;
        }
        self.plugins.busy = Some(Busy::Installing(PS3_BD_REMOTE_ID.into()));
        self.plugins.problem = None;
        self.plugins.work = Some(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move { plugins::activate(&hub, action) })
                .await;
            this.update(cx, |this, cx| {
                this.plugins.busy = None;
                match result {
                    Ok(()) => this.close_plugins(cx),
                    Err(e) => {
                        this.plugins.problem = Some(Stop::new("Check remote support", e));
                        cx.notify();
                    }
                }
            })
            .ok();
        }));
        cx.notify();
    }

    /// Looks at the Hub: its sign-in, then its lists.
    fn look_for_plugins(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let p = &mut self.plugins;
        p.busy = Some(Busy::Looking);
        p.problem = None;
        p.notice = None;
        p.removing = None;
        p.entries.clear();
        p.on_hub = None;
        cx.notify();
        let task = cx.spawn(async move |this, cx| {
            let found = cx
                .background_spawn(async move {
                    let on = plugins::sign_in_on(&hub)?;
                    let lists = plugins::lists(&hub)?;
                    Ok::<_, PluginError>((on, lists))
                })
                .await;
            this.update(cx, |this, cx| {
                this.plugins.busy = None;
                match found {
                    Ok((on, (on_hub, entries))) => {
                        let p = &mut this.plugins;
                        p.sign_in_off = !on;
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        this.install_pending(cx);
                    }
                    Err(e) => this.plugin_stop(stop_with_request(
                        &e,
                        "list its plugins",
                        "GET /api/plugins",
                    )),
                }
                cx.notify();
            })
            .ok();
        });
        self.plugins.work = Some(task);
    }

    /// Keeps a problem for Copy and shows it on the screen.
    fn plugin_stop(&mut self, (stop, request): (Stop, String)) {
        let kept = self
            .problems
            .record(format!("{}: {}", stop.title, stop.detail), request);
        self.plugins.kept = Some(kept);
        self.plugins.problem = Some(stop);
    }

    /// Turns the Hub's sign-in on with the account typed here, then signs in with it.
    fn plugins_turn_on(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let generation = self.access_generation;
        let p = &mut self.plugins;
        if p.busy.is_some() {
            return;
        }
        let username = p.username.read(cx).text().trim().to_string();
        let password = p.password.read(cx).text();
        let confirm = p.confirm.read(cx).text();
        if let Some(stop) = plugins::check_turn_on(&username, &password, &confirm) {
            self.plugin_stop((stop, "Turn on sign-in: the form, nothing sent".into()));
            cx.notify();
            return;
        }
        p.problem = None;
        p.busy = Some(Busy::SigningIn);
        cx.notify();
        let name = hub::token_name(&store::device_name(), &store::today());
        let task = cx.spawn(async move |this, cx| {
            let attempt = hub.clone();
            let result = cx
                .background_spawn(async move {
                    plugins::turn_on_sign_in(&attempt, &username, &password).map_err(|e| {
                        stop_with_request(
                            &PluginError::from(e),
                            "turn its sign-in on",
                            "POST /api/system-action",
                        )
                    })?;
                    let login =
                        attempt
                            .sign_in(&username, &password, &name)
                            .map_err(|e| match e {
                                HubError::Unauthorized => {
                                    (plugins::wrong_password(), "POST /api/auth/token 401".into())
                                }
                                e => stop_with_request(
                                    &PluginError::from(e),
                                    "sign you in",
                                    "POST /api/auth/token",
                                ),
                            })?;
                    let signed = attempt.with_token(login.as_ref().map(|l| l.token.clone()));
                    let lists = plugins::lists(&signed).map_err(|e| {
                        stop_with_request(&e, "list its plugins", "GET /api/plugins")
                    })?;
                    Ok::<(Option<StoredLogin>, Lists), (Stop, String)>((login, lists))
                })
                .await;
            this.update(cx, |this, cx| {
                if this.access_generation != generation
                    || !this
                        .hub
                        .as_ref()
                        .is_some_and(|current| current.same_connection(&hub))
                {
                    return;
                }
                this.plugins.busy = None;
                match result {
                    Ok((login, (on_hub, entries))) => {
                        // the passwords have done their work: they leave the screen and memory
                        let p = &mut this.plugins;
                        p.password.update(cx, |f, cx| f.set_text("", cx));
                        p.confirm.update(cx, |f, cx| f.set_text("", cx));
                        p.sign_in_off = false;
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        this.temporary_login = false;
                        if let Some(login) = &login
                            && let Err(e) = store::save_login(&hub.origin, login)
                        {
                            this.temporary_login = true;
                            this.show_snack(
                                "Signed in once. Couldn’t save this account.",
                                false,
                                cx,
                            );
                            log::warn!("could not keep the token: {e}");
                        }
                        this.hub = Some(hub.with_token(login.as_ref().map(|l| l.token.clone())));
                        this.login = login;
                        this.install_pending(cx);
                    }
                    Err(stop) => this.plugin_stop(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self.plugins.work = Some(task);
    }

    fn plugin_install(&mut self, index: usize, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let p = &mut self.plugins;
        let Some(entry) = p.entries.get(index).cloned() else {
            return;
        };
        let Some(offer) = entry.offer.clone() else {
            return;
        };
        if p.busy.is_some() {
            return;
        }
        p.notice = None;
        if let Err(no_room) = plugins::fits(&offer, p.on_hub.as_ref().and_then(|h| h.storage)) {
            let stop = plugins::no_room(&offer.name, no_room);
            self.plugin_stop((
                stop,
                format!("{} {}: {no_room:?}, nothing sent", offer.id, offer.version),
            ));
            cx.notify();
            return;
        }
        if !entry.can_install() {
            return;
        }
        p.removing = None;
        p.problem = None;
        p.busy = Some(Busy::Installing(offer.id.clone()));
        cx.notify();
        let task = cx.spawn(async move |this, cx| {
            let chosen = offer.clone();
            let result = cx
                .background_spawn(async move {
                    plugins::install(&hub, &chosen).map_err(|e| {
                        stop_with_request(&e, "install it", "POST /api/plugins/install")
                    })?;
                    plugins::lists(&hub)
                        .map_err(|e| stop_with_request(&e, "list its plugins", "GET /api/plugins"))
                })
                .await;
            this.update(cx, |this, cx| {
                this.plugins.busy = None;
                match result {
                    Ok((on_hub, entries)) => {
                        let p = &mut this.plugins;
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        p.notice = Some(format!("{} {} installed", offer.name, offer.version));
                        if offer.id == hng_plugins::matter::MATTER_ID && entry.installed.is_none() {
                            p.bridge = Some(bridge::Recovery::new(true, cx));
                        }
                    }
                    Err(stop) => this.plugin_stop(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self.plugins.work = Some(task);
    }

    fn plugin_remove(&mut self, index: usize, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let p = &mut self.plugins;
        let Some(entry) = p.entries.get(index).cloned() else {
            return;
        };
        if p.busy.is_some() {
            return;
        }
        if entry.protected_apple_tv() {
            return;
        }
        if p.removing != Some(index) {
            p.removing = Some(index);
            cx.notify();
            return;
        }
        p.removing = None;
        let id = entry.id().to_owned();
        let name = entry.name().to_owned();
        p.problem = None;
        p.notice = None;
        p.busy = Some(Busy::Removing(id.clone()));
        cx.notify();
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move {
                    plugins::remove(&hub, &entry).map_err(|e| {
                        stop_with_request(&e, "remove it", "POST /api/plugins/uninstall")
                    })?;
                    plugins::lists(&hub)
                        .map_err(|e| stop_with_request(&e, "list its plugins", "GET /api/plugins"))
                })
                .await;
            this.update(cx, |this, cx| {
                this.plugins.busy = None;
                match result {
                    Ok((on_hub, entries)) => {
                        let p = &mut this.plugins;
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        p.notice = Some(if id == PS3_BD_REMOTE_ID {
                            hng_plugins::text::PS3_REMOVED.to_owned()
                        } else {
                            hng_plugins::text::removed(&name)
                        });
                    }
                    Err(stop) => this.plugin_stop(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self.plugins.work = Some(task);
    }

    // ---- Views ------------------------------------------------------------------------------

    pub(super) fn plugins_view(&mut self, width: f32, cx: &mut Context<Self>) -> gpui::AnyElement {
        let p = &self.plugins;
        if p.busy == Some(Busy::Looking) {
            return heading(p.title(), format!("Looking at {}…", self.hub_name)).into_any_element();
        }
        if let Some(form) = &p.form {
            return form.view(cx).into_any_element();
        }
        if let Some(bridge) = &p.bridge {
            return bridge.view(cx).into_any_element();
        }
        if p.sign_in_off {
            return self.plugins_turn_on_view(cx).into_any_element();
        }
        self.plugins_list(width, cx).into_any_element()
    }

    fn plugins_list(&mut self, width: f32, cx: &mut Context<Self>) -> Div {
        let p = &self.plugins;
        let busy = p.busy.clone();
        let mut body =
            div().flex().flex_col().gap_3().child(
                div()
                    .flex()
                    .items_center()
                    .justify_between()
                    .child(ui::screen_title(p.title()))
                    .when(busy.is_none(), |v| {
                        v.child(
                            ui::button("plugins-refresh", "Refresh", Tone::Tonal)
                                .bg(theme::canvas())
                                .text_color(theme::accent())
                                .px_2()
                                .h(px(44.))
                                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                                    this.look_for_plugins(cx)
                                })),
                        )
                    }),
            );
        if let Some(on) = &p.on_hub {
            let count = p
                .entries
                .iter()
                .filter(|e| (p.all || e.kind() == p.kind) && e.installed.is_some())
                .count();
            body = body.child(
                ui::hub_panel(0x155879)
                    .flex_row_reverse()
                    .py_4()
                    .child(ui::hub_art(85.))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .flex()
                            .flex_col()
                            .gap_1()
                            .child(
                                div()
                                    .text_size(px(21.))
                                    .font_weight(FontWeight::SEMIBOLD)
                                    .child(self.hub_name.to_string()),
                            )
                            .child(
                                div()
                                    .text_size(px(14.))
                                    .text_color(theme::on_accent_container())
                                    .child(match count {
                                        0 => "No plugins installed".into(),
                                        1 => "1 plugin installed".into(),
                                        n => format!("{n} plugins installed"),
                                    }),
                            )
                            .child(
                                div()
                                    .flex()
                                    .items_center()
                                    .gap_1()
                                    .text_size(px(14.))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(theme::accent())
                                    .child(if p.show_usage {
                                        "Hide details"
                                    } else {
                                        "Hub details"
                                    })
                                    .child(ui::icon(
                                        if p.show_usage {
                                            "chevron-up"
                                        } else {
                                            "chevron-down"
                                        },
                                        16.,
                                        theme::accent(),
                                    )),
                            ),
                    )
                    .id("hub-usage")
                    .active(|v| v.opacity(0.8))
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                        this.plugins.show_usage = !this.plugins.show_usage;
                        cx.notify()
                    })),
            );
            if p.show_usage {
                body = body.child(
                    card()
                        .gap_3()
                        .child(meter(
                            "Storage",
                            on.storage_usage(),
                            on.storage.map(|s| (s.total_bytes, s.free_bytes)),
                            theme::accent(),
                        ))
                        .child(meter(
                            "Memory",
                            on.resources.memory_usage(),
                            on.resources.memory_bytes(),
                            theme::live(),
                        )),
                );
            }
        }
        if p.kind != Some(Kind::Device) && !p.all {
            body = body.child(ui::subtitle(if p.kind.is_none() {
                "Connect your activities and buttons to Apple Home or Google Home."
            } else {
                "Pair Bluetooth handsets in Remotes."
            }));
        } else if p.all {
            body = body.child(ui::subtitle(hng_plugins::text::library_heading().detail));
        }
        if let Some(stop) = p.problem.clone() {
            body = body.child(self.stop_card(stop, cx));
            if matches!(self.plugins.problem.as_ref(), Some(s) if s.title == "Signed out") {
                body = body.child(
                    ui::button("plugins-sign-in", "Sign in", Tone::Filled)
                        .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.show_sign_in(cx))),
                );
            } else if self.plugins.on_hub.is_none() {
                body = body.child(
                    ui::button("plugins-retry", "Try again", Tone::Tonal).on_click(
                        cx.listener(|this, _: &ClickEvent, _, cx| this.look_for_plugins(cx)),
                    ),
                );
            }
        }
        let p = &self.plugins;
        if let Some(notice) = &p.notice {
            body = body.child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .child(ui::dot(theme::live()))
                    .child(div().flex_1().min_w_0().child(ui::subtitle(notice.clone()))),
            );
        }
        let action = p
            .on_hub
            .as_ref()
            .and_then(|h| h.bundled_action(PS3_BD_REMOTE_ID));
        if p.kind == Some(Kind::Remote) {
            if let Some(action) = action {
                let label = match action {
                    BundledAction::Enable => "Enable plugin",
                    BundledAction::Restore => "Restore offline",
                };
                body = body.child(
                    card()
                        .child(row_title("PS3 Blu-ray remote"))
                        .child(ui::subtitle(
                            "Included with this Hub’s firmware. No download needed.",
                        ))
                        .child(
                            ui::button(
                                "restore-remote",
                                if busy.is_some() { "Working…" } else { label },
                                Tone::Filled,
                            )
                            .on_click(cx.listener(
                                move |this, _: &ClickEvent, _, cx| this.restore_remote(action, cx),
                            )),
                        ),
                );
            } else if p.on_hub.is_some() && !p.entries.iter().any(|e| e.kind() == p.kind) {
                body=body.child(ui::subtitle("No remote plugins available. Older Hubs may support PS3 pairing directly in Remotes."));
            }
        }
        let split = width >= 740.;
        let mut sections = div().flex().gap_4().when(!split, |d| d.flex_col());
        for installed in [true, false] {
            let mut group = div()
                .flex()
                .flex_col()
                .rounded(px(20.))
                .bg(theme::card())
                .overflow_hidden();
            let mut n = 0;
            for (i, entry) in p
                .entries
                .iter()
                .enumerate()
                .filter(|(_, e)| (p.all || e.kind() == p.kind) && e.installed.is_some() == installed)
            {
                if entry.id() == PS3_BD_REMOTE_ID && action.is_some() && !installed {
                    continue;
                }
                if n > 0 {
                    group = group.child(div().ml(px(70.)).h(px(1.)).bg(theme::border()));
                }
                group = group.child(plugin_row(
                    i,
                    entry,
                    busy.as_ref(),
                    p.removing == Some(i),
                    p,
                    cx,
                ));
                n += 1;
            }
            if n > 0 {
                let section = div()
                    .flex()
                    .flex_col()
                    .gap_3()
                    .when(split, |d| d.flex_1().min_w_0())
                    .child(
                        div()
                            .pt_2()
                            .px_1()
                            .text_size(px(18.))
                            .font_weight(FontWeight::SEMIBOLD)
                            .child(if installed { "Installed" } else { "Discover" }),
                    )
                    .child(group);
                sections = sections.child(section);
            }
        }
        body.child(sections)
    }

    fn plugins_turn_on_view(&mut self, cx: &mut Context<Self>) -> Div {
        let p = &self.plugins;
        let busy = p.busy.is_some();
        let mut body = heading(
            "Turn on the Hub's sign-in",
            format!(
                "The Hub at {} has no admin account yet. Keep the password somewhere safe.",
                self.hub_name
            ),
        )
        .child(
            card()
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap_2()
                        .child(ui::dot(theme::warning()))
                        .child(row_title("Sign-in is off on this Hub")),
                )
                .child(ui::subtitle(
                    "Anyone on your network can change it, and a plugin runs with full rights on \
                     it, so the Hub installs plugins only with sign-in on. Make its admin account \
                     here: the web UI asks for it from then on.",
                )),
        )
        .child(p.username.clone())
        .child(p.password.clone())
        .child(p.confirm.clone());
        if busy {
            body = body.child(ui::subtitle("Turning sign-in on…"));
        } else if let Some(stop) = p.problem.clone() {
            body = body.child(self.stop_card(stop, cx));
        }
        body.child(
            ui::button(
                "plugins-turn-on",
                if busy {
                    "Turning sign-in on…"
                } else {
                    "Turn on sign-in"
                },
                Tone::Filled,
            )
            .mt_2()
            .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.plugins_turn_on(cx))),
        )
        .child(
            ui::button("plugins-back", "Back", Tone::Tonal).on_click(cx.listener(
                |this, _: &ClickEvent, _, cx| {
                    if this.plugins.busy.is_none() {
                        this.close_plugins(cx)
                    }
                },
            )),
        )
    }

    /// A problem: its title, what to do, and Copy for the problem kept with it.
    fn stop_card(&self, stop: Stop, cx: &mut Context<Self>) -> Div {
        card()
            .child(
                div()
                    .flex()
                    .items_start()
                    .gap_2()
                    .text_size(px(size::BODY))
                    .text_color(theme::error())
                    .child(ui::icon("alert", 18., theme::error()))
                    .child(div().flex_1().min_w_0().child(stop.title)),
            )
            .child(ui::subtitle(stop.detail))
            .when_some(self.plugins.kept.clone(), |d, problem| {
                d.child(
                    div().flex().justify_end().child(
                        super::copy_chip("copy-plugin-problem")
                            .child("Copy")
                            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                                this.copy_problem(&problem, cx)
                            })),
                    ),
                )
            })
    }
}

/// The stop for an error, and the request it came from for the copied problem.
fn stop_with_request(error: &PluginError, doing: &str, request: &str) -> (Stop, String) {
    (
        plugins::stop_for(error, doing),
        format!("{request}\n{error:?}"),
    )
}

fn heading(title: impl Into<SharedString>, help: impl Into<SharedString>) -> Div {
    div().flex().flex_col().gap_3().child(
        div()
            .flex()
            .flex_col()
            .gap_1()
            .pb_2()
            .child(ui::screen_title(title))
            .child(ui::subtitle(help)),
    )
}

fn card() -> Div {
    div()
        .flex()
        .flex_col()
        .gap_2()
        .p_4()
        .rounded(px(20.))
        .bg(theme::card())
}

fn row_title(text: impl Into<SharedString>) -> Div {
    div()
        .font_weight(FontWeight::MEDIUM)
        .text_size(px(size::ROW))
        .child(text.into())
}

fn meter(name: &'static str, usage: String, bytes: Option<(u64, u64)>, tint: gpui::Hsla) -> Div {
    let mut v = div()
        .flex()
        .flex_col()
        .gap_1()
        .child(
            div()
                .text_size(px(15.))
                .font_weight(FontWeight::MEDIUM)
                .child(name),
        )
        .child(
            div()
                .text_color(theme::muted())
                .text_size(px(13.))
                .child(usage),
        );
    if let Some((total, free)) = bytes.filter(|(t, f)| *t > 0 && f <= t) {
        v = v.child(
            div()
                .mt_1()
                .h(px(6.))
                .rounded_full()
                .bg(theme::key_raised())
                .child(
                    div()
                        .h_full()
                        .rounded_full()
                        .bg(tint)
                        .w(gpui::relative((total - free) as f32 / total as f32)),
                ),
        );
    }
    v
}

fn tile(entry: &Entry) -> Div {
    let name = entry.name().to_ascii_lowercase();
    let (icon, color) = match entry.kind() {
        None => ("home", theme::live()),
        Some(Kind::Remote) => ("remote", gpui::rgb(0xc4a5ff).into()),
        _ if name.contains("receiver") || name.contains("audio") => ("volume", theme::live()),
        _ if name.contains("player") => ("movie", gpui::rgb(0xfdbb83).into()),
        _ if name.contains("tv") => ("tv", theme::accent()),
        _ => ("signal", gpui::rgb(0xb5baff).into()),
    };
    div()
        .flex_none()
        .flex()
        .items_center()
        .justify_center()
        .rounded(px(13.))
        .size(px(44.))
        .bg(color.opacity(0.13))
        .child(ui::icon(icon, 24., color))
}

fn plugin_row(
    index: usize,
    entry: &Entry,
    busy: Option<&Busy>,
    confirming: bool,
    p: &Plugins,
    cx: &mut Context<HngApp>,
) -> Div {
    let incompatible = hng_plugins::text::incompatible(entry);
    let this_one = busy.and_then(|b| match b {
        Busy::Installing(id) | Busy::Removing(id) if id == entry.id() => Some(b.clone()),
        _ => None,
    });
    let free_hand = busy.is_none();
    let advice = p
        .on_hub
        .as_ref()
        .map(|h| h.advice(entry))
        .unwrap_or_default();
    let expanded = confirming || p.expanded.as_deref() == Some(entry.id());
    let id = entry.id().to_owned();
    let (label, tint) = if !advice.label.is_empty() {
        let color = match advice.label {
            "Likely to fit" => theme::live(),
            "Not enough space" => theme::error(),
            "Memory may be too low" => theme::warning(),
            _ => theme::muted(),
        };
        (advice.label.to_owned(), color)
    } else if let Some(item) = entry.installed.as_ref().filter(|i| {
        i.running
            && i.compatible
            && i.enabled
            && !matches!(entry.state(), State::OtherSource { .. })
    }) {
        (format!("Running · v{}", item.version), theme::live())
    } else {
        (hng_plugins::text::row_line(entry), theme::muted())
    };
    let mut head = div().flex().items_center().gap_2().child(
        div()
            .id(("plugin-info", index))
            .flex()
            .items_center()
            .gap_3()
            .flex_1()
            .min_w_0()
            .child(tile(entry))
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .child(
                        div()
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_size(px(16.))
                            .child(entry.name().to_owned()),
                    )
                    .child(div().text_size(px(13.)).text_color(tint).child(label)),
            )
            .child(ui::icon(
                if expanded {
                    "chevron-up"
                } else {
                    "chevron-down"
                },
                16.,
                theme::muted(),
            ))
            .active(|v| v.opacity(0.7))
            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                if this.plugins.busy.is_none() {
                    this.plugins.removing = None;
                    this.plugins.expanded = if expanded { None } else { Some(id.clone()) };
                    cx.notify()
                }
            })),
    );
    let protected = entry.protected_apple_tv();
    if !protected && !confirming {
        if let Some(label) = hng_plugins::text::install_button(entry) {
            let enabled = free_hand && incompatible.is_none() && !advice.blocked;
            if enabled {
                head = head.child(
                    ui::button(("plugin-install", index), label, Tone::Tonal)
                        .px_3()
                        .h(px(44.))
                        .flex_none()
                        .text_color(theme::accent())
                        .bg(theme::accent_container().opacity(0.45))
                        .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                            this.plugin_install(index, cx)
                        })),
                );
            }
        } else if free_hand
            && entry
                .device_setup()
                .is_some_and(|(p, _)| p.compatible && p.running && p.enabled)
        {
            head =
                head.child(
                    ui::button(("device-setup", index), "Set up", Tone::Tonal)
                        .h(px(44.))
                        .px_3()
                        .flex_none()
                        .text_color(theme::accent())
                        .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                            this.start_device(index, cx)
                        })),
                );
        }
    }
    let mut row = div().flex().flex_col().p_4().gap_2().child(head);
    if expanded {
        if !advice.label.is_empty() {
            row = row.child(ui::subtitle(hng_plugins::text::row_line(entry)));
        }
        if !entry.description().is_empty() {
            row = row.child(
                div()
                    .text_size(px(size::BODY))
                    .child(entry.description().to_owned()),
            );
        }
    }
    if (expanded || p.show_usage) && !advice.detail.is_empty() {
        row = row.child(
            div()
                .text_size(px(13.))
                .text_color(theme::muted())
                .child(advice.detail),
        );
    }
    if let Some(why) = incompatible.clone() {
        row = row.child(
            div()
                .text_size(px(size::BODY))
                .text_color(theme::error())
                .child(why),
        );
    }
    if let Some(running) = this_one {
        row = row.child(ui::subtitle(match running {
            Busy::Installing(_) => "The Hub downloads and installs it (up to two minutes)…",
            _ => "Removing…",
        }));
    }
    if entry.protected_apple_tv() {
        return row.child(ui::subtitle(
            "This Apple TV installation uses a different pairing format. It will stay unchanged.",
        ));
    }
    let mut buttons = div().flex().flex_col().gap_2().pt_1();
    if expanded
        && !confirming
        && free_hand
        && hng_plugins::text::install_button(entry).is_some()
        && entry
            .device_setup()
            .is_some_and(|(p, _)| p.compatible && p.running && p.enabled)
    {
        buttons = buttons.child(
            ui::button(("device-setup", index), "Set up device", Tone::Tonal).on_click(
                cx.listener(move |this, _: &ClickEvent, _, cx| this.start_device(index, cx)),
            ),
        );
    }
    if free_hand
        && entry.installed.is_some()
        && entry.kind().is_none()
        && !matches!(entry.state(), State::OtherSource { .. })
    {
        buttons = buttons.child(
            ui::button("recover", hng_plugins::text::PAIR, Tone::Filled).on_click(cx.listener(
                |this, _: &ClickEvent, _, cx| {
                    this.plugins.bridge = Some(bridge::Recovery::new(false, cx));
                    cx.notify()
                },
            )),
        );
    }
    if free_hand && entry.id() == PS3_BD_REMOTE_ID && entry.installed.is_some() {
        buttons = buttons.child(
            ui::button("pair-ps3", "Open Remotes", Tone::Filled)
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.close_plugins(cx))),
        );
    }
    if expanded && entry.installed.is_some() {
        if confirming {
            row = row.child(ui::subtitle(hng_plugins::text::removal_warning(entry.id())));
            buttons = buttons.child(ui::button("cancel-remove", "Cancel", Tone::Tonal).on_click(
                cx.listener(|this, _: &ClickEvent, _, cx| {
                    this.plugins.removing = None;
                    cx.notify()
                }),
            ));
        }
        buttons = buttons.child(
            ui::button(
                ("plugin-remove", index),
                if confirming {
                    "Confirm removal"
                } else {
                    "Remove"
                },
                Tone::Tonal,
            )
            .h(px(40.))
            .when(!free_hand, |b| b.opacity(0.4))
            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                if free_hand {
                    this.plugin_remove(index, cx)
                }
            })),
        );
    }
    if expanded || entry.kind().is_none() || entry.id() == PS3_BD_REMOTE_ID {
        row.child(buttons)
    } else {
        row
    }
}

// Deterministic simulator layouts. No Hub, discovery, Keychain access or credentials.
#[cfg(all(target_os = "ios", target_abi = "sim", debug_assertions))]
impl HngApp {
    pub(super) fn preview_plugins(&mut self, cx: &mut Context<Self>) -> bool {
        let Ok(scene) = std::env::var("HNG_PLUGIN_PREVIEW") else {
            return false;
        };
        let kind = match scene.as_str() {
            "apple" | "devices" | "connect" | "new" => Some(Kind::Device),
            "remotes" => Some(Kind::Remote),
            "matter" | "codes" => None,
            _ => return false,
        };
        let mut hub=OnHub::inventory(&serde_json::json!({
            "storage":{"total_bytes":10485760,"free_bytes":2700000},
            "mem_total_kb":61440,"mem_available_kb":8192,
            "platform":"v4","ipv6_available":true,"bundled":["ps3-bd-remote"],
            "plugins":[{"size_bytes":216000,"rss_kb":640,"id":"apple-tv","name":"Apple TV","version":"1.1.0","enabled":true,"running":true,
            "manifest":{"homepage":"https://github.com/avias8/harmony-ng-plugins/tree/main/apple-tv","pairing":{"type":"pin_display","pin_length":4}},
            "device_definition":{"display_name":"Apple TV","config_fields":[{"key":"host","label":"IP address or hostname","placeholder":"tv.local"},{"key":"port","type":"number","label":"Port (optional)","placeholder":"Automatic"},{"key":"mac","label":"MAC address","placeholder":"Learned automatically"}],"default_commands":[{"name":"Play"}]}},
            {"id":"harmony-matter","name":"Matter","version":"0.3.1","enabled":true,"running":true}]
        })).unwrap();
        self.hub_name = "Living Room".into();
        self.screen = Screen::Plugins;
        let p = &mut self.plugins;
        p.kind = kind;
        p.show_usage = std::env::var_os("HNG_PLUGIN_DETAILS").is_some();
        if std::env::var_os("HNG_PLUGIN_EXPAND").is_some() {
            p.expanded = Some("apple-tv".into());
        }
        let market = serde_json::json!({"marketplace":[
            {"id":"demo-audio","name":"Network receiver","version":"1.0","download_url":"https://example.invalid/audio","sha256":"a".repeat(64),"unpacked_bytes":524288,"ram_required_kb":1024},
            {"id":"demo-player","name":"Media player","version":"1.0","download_url":"https://example.invalid/player","sha256":"b".repeat(64),"unpacked_bytes":3145728}
        ]});
        hub.resources.market(&market);
        p.entries = hng_plugins::release_library(
            serde_json::from_value(market["marketplace"].clone()).unwrap(),
            &hub,
        );
        p.on_hub = Some(hub);
        if scene == "codes" {
            bridge::verify_example();
            p.bridge = Some(bridge::Recovery::new(true, cx))
        }
        if matches!(scene.as_str(), "apple" | "connect" | "new") {
            let i = p.entries.iter().position(|e| e.id() == "apple-tv").unwrap();
            let mut f = device::Form::new(i, p.entries[i].clone(), cx);
            let inv=hng_plugins::pair::apple_tv::read(200,br#"{"devices":[
              {"id":"3","type":"IR","name":"Living Room Apple TV","manufacturer":"Apple","model":"Apple TV 4K","commands":[{"name":"Play"}]},
              {"id":"8","type":"plugin:apple-tv","plugin":"apple-tv","name":"Apple TV","config":{"host":"tv.local","port":0}}
            ]}"#).unwrap();
            let target = inv.saved().next().unwrap().1;
            f.loaded(Ok(inv));
            if scene == "apple" {
                f.reuse(target)
            }
            if scene == "new" {
                f.preview_new()
            }
            p.form = Some(f);
        }
        true
    }
}
