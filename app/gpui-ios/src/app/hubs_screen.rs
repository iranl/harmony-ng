//! The Hubs screen and the Hub page.
//!
//! Discovery and reachability checks never use saved credentials.
//!
//! The Hub page is what the setup app does for a Hub on the network (`app/desktop/src/flows.rs`),
//! as far as a phone can: what it runs, its online update (the Hub downloads, checks and installs
//! the release itself, docs/API.md 2), its remotes, its plugins, the sign-in, forgetting it.
//! Installing Harmony-NG and recovering a Hub stay with the setup app: they need the Hub on USB
//! and the backups kept on the computer.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use gpui::{
    ClickEvent, Context, Div, FontWeight, Hsla, IntoElement, ParentElement, SharedString, Styled,
    Task, div, prelude::*, px,
};

use super::remotes_screen::status_line;
use super::{CONFIRM_WINDOW, HngApp, Screen, row, row_text};
use crate::hub::{Hub, HubError, HubStatus, UpdateStatus};
use crate::plugins::{self, MatterOnHub};
use crate::store::{self, SavedHub};
use crate::theme::{self, size};
use crate::ui::{self, Tone};

/// Public help and privacy information must also be reachable without a paired Hub.
fn help_links(cx: &mut Context<HngApp>) -> Div {
    let mut links = div().flex().justify_center().gap_2();
    for (title, url) in [
        ("Support", "https://www.avivarma.ca/harmony-ng-ios/#contact"),
        (
            "Privacy Policy",
            "https://www.avivarma.ca/harmony-ng-ios/privacy/",
        ),
    ] {
        links = links.child(
            div()
                .id(title)
                .flex()
                .h(px(44.))
                .px_3()
                .items_center()
                .text_size(px(size::CAPTION))
                .text_color(theme::accent())
                .child(title)
                .on_click(cx.listener(move |_, _: &ClickEvent, _, cx| cx.open_url(url))),
        );
    }
    links
}

/// What opening a Hub leads to once it lets the phone in.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum AfterOpen {
    #[default]
    Remote,
    HubPage,
    Remotes,
}

/// What a known Hub answered on the Hubs screen.
#[derive(Debug, Clone, PartialEq)]
enum Look {
    Unchecked,
    Looking,
    Up,
    Away,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum UpdateBusy {
    Reading,
    Checking,
    Starting,
}

/// How long the update is followed at most: the Hub's own limit for a run, and the restart.
const UPDATE_FOLLOW: Duration = Duration::from_secs(40 * 60);

pub struct HubsState {
    saved: Vec<SavedHub>,
    looks: HashMap<String, Look>,
    probes: Vec<Task<()>>,
    pub(super) manual: bool,
    /// What opening a Hub leads to.
    pub after_open: AfterOpen,

    // The Hub page
    status: Option<HubStatus>,
    update: Option<UpdateStatus>,
    busy: Option<UpdateBusy>,
    /// The update's state could not be read: why.
    update_problem: Option<String>,
    /// Administrator required.
    admin_needed: bool,
    /// The version that ran when this phone started an update, and the run's id.
    started: Option<(Option<String>, Option<String>)>,
    /// The update this phone started ended: the version now.
    updated_to: Option<String>,
    /// A button that asks for a second tap ("update", "forget"), and when the first came.
    confirm: Option<(&'static str, Instant)>,
    /// The Hub's plugins, checked when the page opens: whether to offer "Add Matter support".
    /// `None` while unknown, or when the Hub's plugins cannot be listed.
    matter: Option<MatterOnHub>,
    work: Vec<Task<()>>,
    follow: Option<Task<()>>,
}

impl HubsState {
    pub fn update_known(&self) -> bool {
        self.update.is_some()
    }

    pub fn set_update(&mut self, update: UpdateStatus) {
        self.update = Some(update);
    }

    /// The release an admin can install from this phone, if there is one.
    pub fn update_ready(&self) -> Option<String> {
        self.update.as_ref().filter(|u| u.installable()).map(|u| {
            u.remote_version
                .clone()
                .unwrap_or_else(|| "the new release".into())
        })
    }

    pub fn new() -> Self {
        HubsState {
            saved: Vec::new(),
            looks: HashMap::new(),
            probes: Vec::new(),
            manual: false,
            after_open: AfterOpen::Remote,
            status: None,
            update: None,
            busy: None,
            update_problem: None,
            admin_needed: false,
            started: None,
            updated_to: None,
            confirm: None,
            matter: None,
            work: Vec::new(),
            follow: None,
        }
    }

    fn ask(&mut self, what: &'static str, cx: &mut Context<HngApp>) {
        self.confirm = Some((what, Instant::now()));
        // the button reads as before once the second tap may no longer come
        self.work.push(cx.spawn(async move |this, cx| {
            cx.background_executor().timer(CONFIRM_WINDOW).await;
            this.update(cx, |_, cx| cx.notify()).ok();
        }));
        cx.notify();
    }

    fn confirming(&self, what: &str) -> bool {
        matches!(self.confirm, Some((w, at)) if w == what && at.elapsed() < CONFIRM_WINDOW)
    }
}

/// Free space as people read it: "1.3 MB free of 5.0 MB".
fn space(status: &HubStatus) -> Option<String> {
    let (free, total) = (status.free_kb?, status.total_kb?);
    let mb = |kb: u64| format!("{:.1} MB", kb as f64 / 1024.);
    Some(format!("{} free of {}", mb(free), mb(total)))
}

/// What an update that failed to start says.
fn start_problem(e: &HubError) -> String {
    match e {
        HubError::Unauthorized | HubError::Status(403, _) => e.to_string(),
        HubError::Status(409, m) if !m.is_empty() => format!("{m}."),
        HubError::Status(409, _) => "An update is already running.".into(),
        other => format!("{other}."),
    }
}

impl HngApp {
    // ---- The Hubs screen -------------------------------------------------------------------------

    /// Switching hubs ends the local session, including any pending reads.
    pub(super) fn show_hubs(&mut self, cx: &mut Context<Self>) {
        self.leave_remote();
        self.access_generation += 1;
        self.temporary_login = false;
        self.hub = None;
        self.login = None;
        self.signing_in = false;
        #[cfg(target_vendor = "apple")]
        self.password_request.take();
        self.password.update(cx, |p, cx| p.set_text("", cx));
        self.hubs = HubsState::new();
        self.home = Default::default();
        self.plugins = super::plugin_screen::Plugins::new(cx);
        self.remotes = super::remotes_screen::RemotesScreen::new();
        self.activities.clear();
        self.devices.clear();
        self.current = Default::default();
        self.device_states.clear();
        self.loaded = false;
        self.pending = None;
        self.target = None;
        self.steps.clear();
        self.device_page = None;
        self.typed.clear();
        self.tv_text.update(cx, |t, cx| t.set_text("", cx));
        self.remote_map = None;
        self.after_start = None;
        self.keymap = Default::default();
        self.help = None;
        self.coast = None;
        self.swiping = None;
        self.confirm = None;
        self.last_sent = None;
        self.snack = None;
        self.tab = super::Tab::Activity;
        self.mode = super::Mode::Buttons;
        self.screen = Screen::Hubs;
        self.home_open = false;
        self.hubs.saved = store::saved_hubs();
        self.probe_hubs(cx);
        self.search(cx);
        cx.notify();
    }

    fn probe_hubs(&mut self, cx: &mut Context<Self>) {
        self.hubs.probes.clear();
        if cfg!(feature = "manual-hub-selection") {
            return;
        }
        for saved in self.hubs.saved.clone() {
            let origin = saved.origin;
            self.hubs.looks.insert(origin.clone(), Look::Looking);
            let hub = Hub::new(&origin, None);
            self.hubs.probes.push(cx.spawn(async move |this, cx| {
                let look = cx
                    .background_spawn(async move {
                        match hub.get("/health") {
                            Ok(_) | Err(HubError::Unauthorized | HubError::Status(..)) => Look::Up,
                            Err(_) => Look::Away,
                        }
                    })
                    .await;
                this.update(cx, |this, cx| {
                    this.hubs.looks.insert(origin, look);
                    cx.notify();
                })
                .ok();
            }));
        }
    }

    /// Where a Hub that let the phone in goes.
    pub(super) fn hub_opened(&mut self, cx: &mut Context<Self>) {
        match std::mem::take(&mut self.hubs.after_open) {
            AfterOpen::Remote => {
                self.show_remote(cx);
                self.read_selected_hardware(cx);
            }
            AfterOpen::HubPage => self.open_hub_page(cx),
            AfterOpen::Remotes => self.open_remotes(cx),
        }
    }

    fn memory_sources(&self) -> crate::discovery::MemorySources {
        crate::discovery::MemorySources {
            confirmed: self.picker_memory.confirmed.clone(),
            nearby: self.found.iter().map(|h| h.memory.clone()).collect(),
        }
    }

    // Populate the picker after explicit selection without probing any other Hub.
    fn read_selected_hardware(&mut self, cx: &mut Context<Self>) {
        let Some(connection) = self.hub.clone() else { return };
        let reader = connection.clone();
        let memory = self.memory_sources();
        cx.spawn(async move |this, cx| {
            let result = cx.background_spawn(async move { reader.status(&memory) }).await;
            this.update(cx, |this, cx| {
                if !this.hub.as_ref().is_some_and(|active| active.same_connection(&connection)) {
                    return;
                }
                match result {
                    Ok(status) => {
                        this.apply_hardware(&connection.origin, status);
                        cx.notify();
                    }
                    Err(HubError::Unauthorized) => this.session_rejected(cx),
                    Err(_) => {}
                }
            }).ok();
        }).detach();
    }

    fn apply_hardware(&mut self, origin: &str, status: HubStatus) {
        self.picker_memory.observe(
            origin,
            status.authenticated_id.as_deref(),
            status.confirmed_id.as_ref().map(|_| status.ram),
        );
        if let Some(name) = status.hub_name.as_deref().filter(|n| !n.trim().is_empty()) {
            store::name_hub(origin, name);
            self.hub_name = name.to_string().into();
        }
        self.hubs.status = Some(status);
    }

    pub(super) fn selected_ram(&self) -> Option<&'static str> {
        self.hubs.status.as_ref().map(|status| status.ram)
    }

    pub(super) fn hubs_back(&mut self, cx: &mut Context<Self>) {
        match self.screen {
            Screen::HubPage => self.show_remote(cx),
            Screen::Remotes => self.close_remotes(cx),
            Screen::Plugins => self.close_plugins(cx),
            _ => {}
        }
    }

    /// Whether the top bar has a back button.
    pub(super) fn has_back(&self) -> bool {
        matches!(
            self.screen,
            Screen::HubPage | Screen::Remotes | Screen::Plugins
        )
    }

    fn hub_card(
        &self,
        id: (&'static str, usize),
        hub: SavedHub,
        look: &Look,
        cx: &mut Context<Self>,
    ) -> impl IntoElement + use<> {
        let (dot, state, tint) = match look {
            Look::Unchecked => (theme::muted(), "Saved", 0x344256),
            Look::Up => (theme::live(), "Online", 0x175672),
            Look::Away => (theme::muted(), "Unavailable", 0x344256),
            Look::Looking => (theme::warning(), "Checking…", 0x2b4367),
        };
        let address = store::shown_address(&hub.origin);
        let saved = self.hubs.saved.iter().any(|h| h.origin == hub.origin);
        let ram = self.picker_memory.label(&hub.origin, saved, &self.found, Instant::now());
        ui::hub_panel(tint)
            .id(id)
            .active(|d| d.opacity(0.78))
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .gap_2()
                            .pb_2()
                            .text_size(px(size::SUBTITLE))
                            .text_color(dot)
                            .child(ui::dot(dot))
                            .child(state)
                            .child(ui::subtitle(ram)),
                    )
                    .child(
                        div()
                            .text_size(px(size::SHEET_TITLE))
                            .font_weight(FontWeight::SEMIBOLD)
                            .truncate()
                            .child(hub.name.clone()),
                    )
                    .when(address != hub.name, |d| {
                        d.child(ui::subtitle(address).truncate())
                    }),
            )
            .child(ui::hub_art(100.))
            .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                this.open_hub(hub.origin.clone(), Some(hub.name.clone()), cx)
            }))
    }

    pub(super) fn hubs_view(&mut self, cx: &mut Context<Self>) -> gpui::AnyElement {
        if self.hubs.manual {
            return div()
                .flex()
                .flex_col()
                .gap_4()
                .child(ui::screen_title("Add a Hub"))
                .child(
                    ui::hub_panel(0x175672)
                        .child(
                            div().flex_1().min_w_0().text_size(px(size::BODY)).child(
                                "Enter the address shown in Harmony-NG Setup on your computer.",
                            ),
                        )
                        .child(ui::hub_art(84.)),
                )
                .child(self.address.clone())
                .when_some(self.connect_error.clone(), |d, e| {
                    d.child(self.error_row(e, cx))
                })
                .child(
                    ui::button("connect", "Connect", Tone::Filled).on_click(cx.listener(
                        |this, _: &ClickEvent, window, cx| {
                            window.dismiss_virtual_keyboard();
                            this.connect_typed(cx)
                        },
                    )),
                )
                .child(ui::subtitle(
                    "USB installation and recovery are available in the desktop app.",
                ))
                .when(self.problems.len() > 0, |d| d.child(self.problems_row(cx)))
                .into_any_element();
        }
        let saved = &self.hubs.saved;
        let mut body = div()
            .flex()
            .flex_col()
            .gap_4()
            .child(ui::screen_title("Choose a Hub"))
            .when_some(self.connect_error.clone(), |d, e| {
                d.child(self.error_row(e, cx))
            });

        if !saved.is_empty() {
            let mut list = div().flex().flex_col().gap_3();
            for (i, h) in saved.iter().cloned().enumerate() {
                let look = self.hubs.looks.get(&h.origin).unwrap_or(&Look::Unchecked);
                list = list.child(self.hub_card(("saved-hub", i), h, look, cx));
            }
            body = body.child(ui::section_label("Saved")).child(list);
        }

        let mut nearby = div().flex().flex_col().gap_3();
        let mut found = false;
        for (i, hub) in self.found.iter().enumerate() {
            if self.hubs.saved.iter().any(|s| s.origin == hub.origin) {
                continue;
            }
            found = true;
            let h = SavedHub {
                unit: None,
                name: hub.name.clone(),
                origin: hub.origin.clone(),
            };
            nearby = nearby.child(self.hub_card(("nearby-hub", i), h, &Look::Up, cx));
        }
        if found {
            body = body.child(ui::section_label("Nearby")).child(nearby);
        }
        if saved.is_empty() && self.found.is_empty() {
            let (title, detail) = if self.searching {
                ("Looking for Hubs…", "Searching your Wi-Fi network.")
            } else if self.search_error.is_some() {
                (
                    "Search unavailable",
                    "Check local network access or enter the Hub address.",
                )
            } else {
                (
                    "No Hubs found",
                    "Connect to the same Wi-Fi as your Hub and try again.",
                )
            };
            body = body.child(
                div()
                    .flex()
                    .flex_col()
                    .items_center()
                    .gap_3()
                    .py_8()
                    .px_5()
                    .rounded(px(22.))
                    .bg(theme::card())
                    .text_center()
                    .child(ui::hub_photo(136.))
                    .child(div().font_weight(FontWeight::MEDIUM).child(title))
                    .child(ui::subtitle(detail)),
            );
        }
        let status = if self.searching {
            "Searching…"
        } else {
            "Search again"
        };
        body = body.child(
            div()
                .flex()
                .gap_2()
                .child(
                    ui::button("search", status, Tone::Tonal)
                        .flex_1()
                        .px_2()
                        .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                            if !this.searching {
                                this.probe_hubs(cx);
                                this.search(cx);
                            }
                        })),
                )
                .child(
                    ui::button("manual", "Enter address", Tone::Tonal)
                        .flex_1()
                        .px_2()
                        .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                            this.hubs.manual = true;
                            this.connect_error = None;
                            cx.notify();
                        })),
                ),
        );
        if self.connect_error.is_some() {
            body = body.when(self.problems.len() > 0, |d| d.child(self.problems_row(cx)));
        }
        body.child(help_links(cx)).into_any_element()
    }

    // ---- The Hub page ----------------------------------------------------------------------------

    pub(super) fn open_hub_page(&mut self, cx: &mut Context<Self>) {
        self.leave_remote();
        self.home_open = false;
        self.screen = Screen::HubPage;
        let h = &mut self.hubs;
        h.confirm = None;
        h.updated_to = None;
        if h.follow.is_none() {
            h.started = None;
        }
        self.read_hub(true, cx);
    }

    /// Reads the Hub's status and its update's state; `fresh` clears what was shown.
    fn read_hub(&mut self, fresh: bool, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let h = &mut self.hubs;
        if fresh {
            h.status = None;
            h.update = None;
            h.matter = None;
        }
        h.busy = Some(UpdateBusy::Reading);
        h.update_problem = None;
        h.admin_needed = false;
        cx.notify();
        let origin = hub.origin.clone();
        let plugin_hub = hub.clone();
        let connection = hub.clone();
        let memory = self.memory_sources();
        let task = cx.spawn(async move |this, cx| {
            let (status, update) = cx
                .background_spawn(async move { (hub.status(&memory), hub.update_status()) })
                .await;
            this.update(cx, |this, cx| {
                if !this.hub.as_ref().is_some_and(|active| active.same_connection(&connection)) {
                    return;
                }
                let h = &mut this.hubs;
                h.busy = None;
                if matches!(status, Err(HubError::Unauthorized)) {
                    return this.session_rejected(cx);
                }
                if let Ok(status) = status {
                    this.apply_hardware(&origin, status);
                }
                let h = &mut this.hubs;
                match update {
                    Ok(update) => {
                        let running = update.updating;
                        h.update = Some(update);
                        if running {
                            this.follow_update(cx);
                        }
                    }
                    Err(HubError::Unauthorized) => return this.session_rejected(cx),
                    Err(e @ HubError::Status(403, _)) => {
                        super::announce_status(&e);
                        h.admin_needed = true;
                    }
                    Err(e) => h.update_problem = Some(e.to_string()),
                }
                cx.notify();
            })
            .ok();
        });
        let plugin_connection = plugin_hub.clone();
        // The plugins are checked beside the status: a Hub without plugin support, or a login
        // that may not list them, shows no Matter offer and nothing else changes.
        let check = cx.spawn(async move |this, cx| {
            let matter = cx
                .background_spawn(async move {
                    plugins::lists(&plugin_hub)
                        .ok()
                        .and_then(|(_, entries)| plugins::matter_on_hub(&entries))
                })
                .await;
            this.update(cx, |this, cx| {
                if !this
                    .hub
                    .as_ref()
                    .is_some_and(|active| active.same_connection(&plugin_connection))
                {
                    return;
                }
                this.hubs.matter = matter;
                cx.notify();
            })
            .ok();
        });
        self.hubs.work = vec![task, check];
    }

    fn check_update(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        if self.hubs.busy.is_some() {
            return;
        }
        self.hubs.busy = Some(UpdateBusy::Checking);
        self.hubs.update_problem = None;
        self.hubs.updated_to = None;
        cx.notify();
        let task = cx.spawn(async move |this, cx| {
            let checked = cx
                .background_spawn(async move {
                    let check = hub.update_check()?;
                    // the check's answer lacks the run's state: read it whole
                    let mut status = hub.update_status()?;
                    status.message = check.message;
                    Ok::<_, HubError>(status)
                })
                .await;
            this.update(cx, |this, cx| {
                let h = &mut this.hubs;
                h.busy = None;
                match checked {
                    Ok(status) => h.update = Some(status),
                    Err(HubError::Unauthorized) => return this.session_rejected(cx),
                    Err(e @ HubError::Status(403, _)) => {
                        super::announce_status(&e);
                        h.admin_needed = true;
                    }
                    Err(e) => h.update_problem = Some(format!("The check failed: {e}.")),
                }
                cx.notify();
            })
            .ok();
        });
        self.hubs.work = vec![task];
    }

    /// The first tap asks; the second starts the Hub's own update.
    fn apply_update(&mut self, cx: &mut Context<Self>) {
        if !self.hubs.confirming("update") {
            return self.hubs.ask("update", cx);
        }
        let Some(hub) = self.hub.clone() else { return };
        let h = &mut self.hubs;
        h.confirm = None;
        h.busy = Some(UpdateBusy::Starting);
        h.update_problem = None;
        h.updated_to = None;
        let before = h.update.as_ref().and_then(|u| u.current_version.clone());
        cx.notify();
        let task = cx.spawn(async move |this, cx| {
            let started = cx.background_spawn(async move { hub.update_apply() }).await;
            this.update(cx, |this, cx| {
                let h = &mut this.hubs;
                h.busy = None;
                match started {
                    Ok(run) => {
                        h.started = Some((before, run));
                        if let Some(u) = &mut h.update {
                            u.updating = true;
                            u.update_state = Some("running".into());
                            u.update_step = None;
                        }
                        this.follow_update(cx);
                    }
                    Err(HubError::Unauthorized) => return this.session_rejected(cx),
                    Err(e) => h.update_problem = Some(start_problem(&e)),
                }
                cx.notify();
            })
            .ok();
        });
        self.hubs.work = vec![task];
    }

    /// Reads the update's state every two seconds until it ends. While the Hub's services
    /// restart nothing answers: that is the restart, not a failure.
    fn follow_update(&mut self, cx: &mut Context<Self>) {
        if self.hubs.follow.is_some() {
            return;
        }
        let Some(hub) = self.hub.clone() else { return };
        let since = Instant::now();
        self.hubs.follow = Some(cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor().timer(Duration::from_secs(2)).await;
                let reader = hub.clone();
                let read = cx
                    .background_spawn(async move { reader.update_status() })
                    .await;
                let done = this.update(cx, |this, cx| {
                    let h = &mut this.hubs;
                    let done = match read {
                        Ok(status) => {
                            let ended = !status.updating;
                            if ended {
                                let ours = h.started.take();
                                let version = status.current_version.clone();
                                if status.state() != "failed"
                                    && ours.is_some_and(|(before, _)| before != version)
                                {
                                    h.updated_to = version;
                                }
                            }
                            h.update = Some(status);
                            ended
                        }
                        // the old services stopped, the new ones are starting
                        Err(HubError::Unreachable(_)) | Err(HubError::Status(502..=504, _)) => {
                            if let Some(u) = &mut h.update {
                                u.update_state = Some("restarting".into());
                            }
                            false
                        }
                        Err(HubError::Unauthorized) => {
                            this.session_rejected(cx);
                            return true;
                        }
                        Err(e @ HubError::Status(403, _)) => {
                            super::announce_status(&e);
                            h.admin_needed = true;
                            true
                        }
                        Err(_) => false,
                    };
                    cx.notify();
                    done || since.elapsed() > UPDATE_FOLLOW || this.screen != Screen::HubPage
                });
                if !matches!(done, Ok(false)) {
                    this.update(cx, |this, _| this.hubs.follow = None).ok();
                    return;
                }
            }
        }));
    }

    fn forget_this_hub(&mut self, cx: &mut Context<Self>) {
        if !self.hubs.confirming("forget") {
            return self.hubs.ask("forget", cx);
        }
        self.hubs.confirm = None;
        let Some(hub) = self.hub.take() else { return };
        let login = self.login.take();
        self.picker_memory.forget(&hub.origin);
        let removed = store::forget_hub(&hub.origin);
        self.hubs.looks.remove(&hub.origin);
        self.hub_name = "".into();
        self.loaded = false;
        self.show_hubs(cx);
        self.finish_sign_out(hub, login, removed, cx);
    }

    /// Signs in again, as an admin, and comes back to `then`.
    pub(super) fn sign_in_for(&mut self, then: AfterOpen, cx: &mut Context<Self>) {
        self.hubs.after_open = then;
        self.show_sign_in(cx);
    }

    pub(super) fn hub_page_view(&mut self, cx: &mut Context<Self>) -> gpui::AnyElement {
        let origin = self
            .hub
            .as_ref()
            .map(|h| h.origin.clone())
            .unwrap_or_default();
        let h = &self.hubs;
        // the update's state is read last, and again during an update
        let version = h
            .update
            .as_ref()
            .and_then(|u| u.current_version.clone())
            .or_else(|| h.status.as_ref().and_then(|s| s.version.clone()));

        let header = ui::hub_panel(0x175672)
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap_1()
                    .child(ui::screen_title(self.hub_name.clone()))
                    .child(ui::subtitle(match &version {
                        Some(v) => format!("{} · Harmony-NG {v}", store::shown_address(&origin)),
                        None => store::shown_address(&origin),
                    })),
            )
            .child(ui::hub_art(80.));

        let mut facts: Vec<(&str, String)> = vec![("Address", store::shown_address(&origin))];
        if let Some(v) = &version {
            facts.push(("Harmony-NG", v.clone()));
        }
        if let Some(channel) = h.update.as_ref().and_then(|u| u.channel.clone()) {
            facts.push(("Updates", channel_name(&channel)));
        }
        if let Some(status) = &h.status {
            facts.push(("Hardware", status.ram.to_owned()));
        }
        if let Some(space) = h.status.as_ref().and_then(space) {
            facts.push(("Space", space));
        }
        facts.push((
            "Sign-in",
            match &self.login {
                Some(l) => format!("{} ({})", l.username, l.role),
                None => "None needed".into(),
            },
        ));

        if let Some(login) = &self.login {
            if let Some(policy) = login.policy {
                facts.push(("Session limit", policy.session_limit()));
                if !policy.pat_expires {
                    facts.push(("Device tokens", "No automatic expiry".into()));
                }
            } else if let Some(seconds) = login.issued_seconds {
                facts.push(("Session limit", format!("{seconds} s from sign-in")));
            }
        }
        let mut actions = div()
            .flex()
            .flex_col()
            .rounded(px(20.))
            .bg(theme::card())
            .overflow_hidden()
            .child(
                action(
                    0,
                    "remote",
                    "Remotes",
                    "The remotes it knows, live. Unpair, pair a PS3 remote.",
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.open_remotes(cx))),
            )
            .child(
                action(
                    1,
                    "home",
                    "Matter",
                    if matches!(h.matter, Some(MatterOnHub::Installed)) {
                        "Add your Hub to Apple Home or Google Home"
                    } else {
                        "Connect your smart home"
                    },
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                    if matches!(this.hubs.matter, Some(MatterOnHub::Installed)) {
                        this.open_matter_pairing(cx)
                    } else {
                        this.open_plugins(cx)
                    }
                })),
            )
            .child(
                action(
                    5,
                    "download",
                    hng_plugins::text::MORE_PLUGINS,
                    "Browse the plugin library and choose what to install",
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.open_plugin_library(cx))),
            )
            .child(
                action(
                    2,
                    "list",
                    "Activities and devices",
                    "Add and change them on its web page",
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| {
                    if let Some(hub) = &this.hub {
                        cx.open_url(&hub.origin);
                    }
                })),
            );
        if self.login.is_some() {
            actions = actions.child(
                action(
                    3,
                    "account",
                    "Sign out",
                    "Sign out here and ask the Hub to end this access",
                )
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.sign_out(cx))),
            );
        }
        let forgetting = h.confirming("forget");
        actions = actions.child(
            action(
                4,
                "trash",
                if forgetting {
                    "Tap again to forget it"
                } else {
                    "Forget this Hub"
                },
                "Out of this phone's list, its sign-in too. The Hub keeps its setup.",
            )
            .when(forgetting, |d| d.text_color(theme::error()))
            .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.forget_this_hub(cx))),
        );

        div()
            .flex()
            .flex_col()
            .gap_4()
            .child(header)
            .child(self.update_card(cx))
            .when_some(self.matter_card(cx), |d, card| d.child(card))
            .child(details(facts))
            .child(actions)
            .when(self.problems.len() > 0, |d| d.child(self.problems_row(cx)))
            .child(help_links(cx))
            .child(ui::subtitle("Harmony-NG © 2026 iranl and contributors").text_center())
            .into_any_element()
    }

    /// "Add Matter support" when the Hub lacks the bridge (`hng_plugins::missing`), or why it
    /// cannot run it yet. Nothing when the Hub has it or its plugins are unknown.
    fn matter_card(&mut self, cx: &mut Context<Self>) -> Option<Div> {
        let (title, detail, offer) = match self.hubs.matter.as_ref()? {
            MatterOnHub::Installed => return None,
            MatterOnHub::Missing(offer) => {
                let m = hng_plugins::text::missing_offer(offer);
                (m.title, m.detail, true)
            }
            MatterOnHub::CannotRun(why) => ("Matter support".to_owned(), why.clone(), false),
        };
        let card = div()
            .flex()
            .flex_col()
            .gap_3()
            .p_4()
            .rounded(px(24.))
            .bg(theme::card())
            .border_1()
            .border_color(theme::border())
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap_3()
                    .child(ui::icon_tile("home", false))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .font_weight(FontWeight::MEDIUM)
                            .text_size(px(size::ROW))
                            .child(title.clone()),
                    ),
            )
            .child(ui::subtitle(detail));
        Some(if offer {
            card.child(
                ui::button("add-matter", title, Tone::Filled)
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.add_matter(cx))),
            )
        } else {
            card
        })
    }

    fn update_card(&mut self, cx: &mut Context<Self>) -> Div {
        let h = &self.hubs;
        let card = div()
            .flex()
            .flex_col()
            .gap_3()
            .p_4()
            .rounded(px(24.))
            .bg(theme::card())
            .border_1()
            .border_color(theme::border());
        let title = |icon: &'static str, color: Hsla, text: String| {
            div()
                .flex()
                .items_center()
                .gap_3()
                .child(ui::icon(icon, 22., color))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .font_weight(FontWeight::MEDIUM)
                        .child(text),
                )
        };
        let check_button = |label: &'static str, busy: bool| {
            ui::button("update-check", label, Tone::Tonal)
                .when(busy, |b| b.opacity(0.5))
                .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.check_update(cx)))
        };

        if h.admin_needed {
            return card
                .child(title("download", theme::muted(), "Software update".into()))
                .child(ui::subtitle(
                    "Administrator required. Sign in with its admin account \
                     to see them and install them.",
                ))
                .child(
                    ui::button("update-sign-in", "Sign in as an admin", Tone::Tonal).on_click(
                        cx.listener(|this, _: &ClickEvent, _, cx| {
                            this.sign_in_for(AfterOpen::HubPage, cx)
                        }),
                    ),
                );
        }
        let Some(u) = h.update.clone() else {
            return match &h.update_problem {
                Some(p) => card
                    .child(title(
                        "alert",
                        theme::error(),
                        "Couldn't read its software".into(),
                    ))
                    .child(ui::subtitle(p.clone()))
                    .child(check_button("Try again", false)),
                None => card
                    .child(title("download", theme::muted(), "Software update".into()))
                    .child(status_line(theme::warning(), "Looking at its software…")),
            };
        };
        let current = u.current_version.clone().unwrap_or_else(|| "?".into());
        let busy = h.busy.is_some();
        let mut card = card;

        if let Some(to) = &h.updated_to {
            card = card
                .child(title(
                    "check",
                    theme::live(),
                    format!("Updated to Harmony-NG {to}"),
                ))
                .child(ui::subtitle(
                    "The Hub runs the new release. Its remote works as before.",
                ));
        } else if u.updating {
            let restarting = u.state() == "restarting";
            card = card
                .child(title(
                    "download",
                    theme::accent(),
                    if restarting {
                        "Restarting the Hub's services…".into()
                    } else {
                        format!(
                            "Updating to Harmony-NG {}…",
                            u.update_target
                                .clone()
                                .or(u.remote_version.clone())
                                .unwrap_or_default()
                        )
                    },
                ))
                .child(status_line(
                    theme::warning(),
                    if restarting {
                        "It answers again in a minute or so.".to_string()
                    } else {
                        u.update_step
                            .clone()
                            .filter(|s| !s.trim().is_empty())
                            .unwrap_or_else(|| "Downloading and checking the release…".into())
                    },
                ))
                .child(ui::subtitle(
                    "Keep the Hub plugged in. The phone can be closed: the Hub carries on.",
                ));
            return card;
        } else if u.state() == "failed" {
            card = card
                .child(title(
                    "alert",
                    theme::error(),
                    "The last update failed".into(),
                ))
                .child(ui::subtitle(
                    u.update_error
                        .clone()
                        .unwrap_or_else(|| "It ended with an error.".into()),
                ))
                .child(ui::subtitle(format!(
                    "The Hub still runs Harmony-NG {current}."
                )));
        } else if u.installable() {
            let remote = u.remote_version.clone().unwrap_or_default();
            let asking = h.confirming("update");
            card = card
                .child(title(
                    "download",
                    theme::accent(),
                    format!("Harmony-NG {remote} is ready"),
                ))
                .child(ui::subtitle(if asking {
                    "The Hub downloads it, checks its signature, installs it and restarts its \
                     services. The remote pauses for a minute or two. Tap again to start."
                        .to_string()
                } else {
                    format!("It runs {current} now.")
                }))
                .child(
                    ui::button(
                        "update-apply",
                        if asking {
                            "Tap again to update"
                        } else {
                            "Update"
                        },
                        Tone::Filled,
                    )
                    .when(busy, |b| b.opacity(0.5))
                    .on_click(cx.listener(|this, _: &ClickEvent, _, cx| this.apply_update(cx))),
                );
            if let Some(url) = u.release_url.clone() {
                card = card.child(
                    div()
                        .id("release-notes")
                        .text_size(px(size::SUBTITLE))
                        .text_color(theme::accent())
                        .child("What's new")
                        .on_click(cx.listener(move |_, _: &ClickEvent, _, cx| cx.open_url(&url))),
                );
            }
        } else if u.update_available {
            card = card
                .child(title(
                    "download",
                    theme::muted(),
                    format!(
                        "Harmony-NG {} installs from a computer",
                        u.remote_version.clone().unwrap_or_default()
                    ),
                ))
                .child(ui::subtitle(format!(
                    "It runs {current}. This release is installed with the Harmony-NG Setup app \
                     on a Mac or PC, not online."
                )));
        } else {
            card = card
                .child(title(
                    "check",
                    theme::live(),
                    format!("Harmony-NG {current} is up to date"),
                ))
                .when_some(u.message.clone(), |d, m| d.child(ui::subtitle(m)));
        }
        if let Some(next) = u.next_major() {
            card = card.child(ui::subtitle(format!(
                "Harmony-NG {next}, the next major version, installs from a computer with the \
                 Setup app."
            )));
        }
        if let Some(p) = &h.update_problem {
            card = card.child(status_line(theme::error(), p.clone()));
        }
        if !u.installable() {
            card = card.child(check_button(
                if h.busy == Some(UpdateBusy::Checking) {
                    "Checking…"
                } else {
                    "Check for updates"
                },
                busy,
            ));
        }
        card
    }
}

/// How the update channel reads.
fn channel_name(channel: &str) -> String {
    match channel {
        "stable" => "Releases".into(),
        "beta" => "Releases and betas".into(),
        "nightly" => "Nightly builds".into(),
        other => format!("Development builds ({other})"),
    }
}

/// A row of the Hub page's list.
fn action(
    i: usize,
    icon: &'static str,
    title: impl Into<SharedString>,
    detail: &'static str,
) -> gpui::Stateful<Div> {
    row(("hub-action", i), i > 0)
        .child(ui::icon_tile(icon, false))
        .child(row_text(title, detail))
        .child(ui::icon("chevron-right", 20., theme::muted()))
}

/// Label and value pairs in a card.
fn details(facts: Vec<(&str, String)>) -> Div {
    let mut card = div()
        .flex()
        .flex_col()
        .rounded(px(20.))
        .bg(theme::card())
        .px_4()
        .py_1();
    for (i, (label, value)) in facts.into_iter().enumerate() {
        card = card.child(
            div()
                .flex()
                .items_center()
                .gap_3()
                .py_3()
                .when(i > 0, |d| d.border_t_1().border_color(theme::border()))
                .child(
                    div()
                        .flex_none()
                        .text_color(theme::muted())
                        .child(label.to_string()),
                )
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .justify_end()
                        .child(div().truncate().child(value)),
                ),
        );
    }
    card
}
