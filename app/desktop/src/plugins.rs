//! Devices, remotes and Matter share Hub sign-in, the verified catalog and installation checks.
//! Matter has a separate review and pairing screen. Codes are read over SSH on demand.
//!
//! The Hub installs plugins only with its sign-in on (a plugin runs as root), so a Hub with it
//! off is offered to turn it on, with an admin account made here. Setup keeps temporary
//! sessions in memory. Windows users can opt in to a separate revocable app token.
//!
//! The work runs off the UI thread. The simulated Hub (`HNG_SIMULATE=1`) keeps its plugins in
//! memory, for trying the screens.

use std::sync::Mutex as StdMutex;

use hng_core::hub::plugins::devices::{self, Suggestion, Thing};
use hng_core::hub::plugins::matter::{self, Status};
use hng_core::hub::plugins::pair;
use hng_core::hub::plugins::text::{Doing, HomeApp, Message};
use hng_core::hub::plugins::{
    self, shown_size, Auth, Entry, Kind, Offer, OnHub, Pairing, PluginError, Problem, Session,
    State,
};
use hng_core::hub_ssh as ssh;
use hng_core::net::Host;

use super::*;
use crate::connect_app::ConnectApp;
use crate::device_setup::DeviceSetup;
use crate::flows::{FINISHED, HUB, WORK};
use crate::install::Stop;

/// The steps of the plugin library.
pub const PLUGIN_STEPS: [&str; 3] = text::STEPS;

/// What runs.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Busy {
    Looking,
    SigningIn,
    Installing(String),
    Removing(String),
}

/// What the last install did, for the last step.
#[derive(Debug, Clone)]
pub struct Installed {
    pub name: String,
    pub version: String,
    pub updated: bool,
    pub paused: bool,
    pub pairing: Option<Pairing>,
}

/// A bridge in no home accepts one for this long after it starts.
const PAIRING_WINDOW: Duration = Duration::from_secs(15 * 60);

/// The Matter screen: the bridge's codes, the home app chosen, and how its pairing stands.
pub struct MatterScreen {
    /// Still reading the codes.
    pub reading: bool,
    pub blocked: Option<matter::Blocked>,
    pub manual: Option<String>,
    payload: Option<String>,
    pub qr: Option<matter::Qr>,
    pub app: Option<HomeApp>,
    /// The homes the bridge was in when the screen opened, and now.
    pub homes_before: Option<u32>,
    pub homes_now: Option<u32>,
    /// When the bridge started, when this app started it (its install, a restart).
    pub started: Option<Instant>,
    pub restarting: bool,
    pub problem: Option<Stop>,
}

impl MatterScreen {
    fn new(started: Option<Instant>) -> Self {
        Self {
            reading: true,
            blocked: None,
            manual: None,
            payload: None,
            qr: None,
            app: Some(HomeApp::Apple),
            homes_before: None,
            homes_now: None,
            started,
            restarting: false,
            problem: None,
        }
    }

    fn status(&self) -> Status {
        matter::status(self.homes_before, self.homes_now)
    }

    fn show_codes(&self) -> bool {
        !self.reading
            && !self.restarting
            && self.blocked.is_none()
            && self.status() == Status::Waiting
            && self.minutes_left() != Some(0)
            && (self.qr.is_some() || self.manual.is_some())
    }

    fn clear_codes(&mut self) {
        self.qr = None;
        self.manual = None;
        self.payload = None;
    }

    fn read_bridge(&mut self, found: Option<matter::Pairing>) {
        self.reading = false;
        self.clear_codes();
        let found = found.unwrap_or_default();
        self.blocked = found.blocked;
        self.homes_before = found.homes;
        self.homes_now = found.homes;
        if self.blocked.is_none()
            && self.status() == Status::Waiting
            && self.minutes_left() != Some(0)
        {
            self.qr = found.qr.as_deref().and_then(matter::qr);
            self.manual = found.manual;
            self.payload = found.qr;
        }
    }

    /// Whole minutes left of the pairing window, rounded up; known only for a start this app made.
    fn minutes_left(&self) -> Option<u64> {
        self.started.map(|t| {
            PAIRING_WINDOW
                .saturating_sub(t.elapsed())
                .as_secs()
                .div_ceil(60)
        })
    }
}

pub struct PluginStep {
    pub username: Entity<TextField>,
    pub password: Entity<TextField>,
    pub confirm: Entity<TextField>,
    pub host: Option<Host>,
    pub auth: Option<Auth>,
    pub session: Option<Session>,
    pub on_hub: Option<OnHub>,
    show_usage: bool,
    pub entries: Vec<Entry>,
    pub busy: Option<Busy>,
    pub problem: Option<Stop>,
    /// A line on what the last action did ("Removed ...").
    pub notice: Option<String>,
    pub installed: Option<Installed>,
    /// Opened from the end of the install: "Finish" instead of "Back".
    pub after_install: bool,
    pub matter_direct: bool,
    /// Which list to show outside the dedicated Matter flow.
    kind: Kind,
    /// Only set between two adjacent optional steps of the same install.
    pub resume_devices: bool,
    activity_names: Option<Vec<String>>,
    confirm_remove: Option<plugins::Installed>,
    pub matter: Option<MatterScreen>,
    pub device: Option<DeviceSetup>,
    /// Connect another app: a key for Home Assistant or a script.
    pub connect: Option<ConnectApp>,
    pub(super) pebble: Option<crate::pebble::Guide>,
    /// "What do you have?": what was picked.
    pub picked: Vec<Thing>,
    /// Whether the Hub's repositories list the official one; asked when a thing is first picked.
    pub official_listed: Option<bool>,
    pub adding_repository: bool,
    /// Reads the bridge's codes, then its homes every few seconds, while the Matter screen is open.
    _poll: Option<Task<()>>,
    /// The SSH connection the Matter screen keeps open between its reads.
    ssh: Arc<StdMutex<Option<ssh::Session>>>,
}

impl PluginStep {
    pub fn new(cx: &mut Context<Setup>) -> Self {
        Self {
            username: cx.new(|cx| TextField::new(text::USER_NAME, text::USER_NAME_HINT, cx)),
            password: cx
                .new(|cx| TextField::new(text::PASSWORD, text::PASSWORD_HINT, cx).password()),
            confirm: cx.new(|cx| {
                TextField::new(text::PASSWORD_AGAIN, text::PASSWORD_AGAIN_HINT, cx).password()
            }),
            host: None,
            auth: None,
            session: None,
            on_hub: None,
            show_usage: false,
            entries: Vec::new(),
            busy: None,
            problem: None,
            notice: None,
            installed: None,
            after_install: false,
            matter_direct: false,
            kind: Kind::Device,
            resume_devices: false,
            activity_names: None,
            confirm_remove: None,
            matter: None,
            device: None,
            connect: None,
            pebble: None,
            picked: Vec::new(),
            official_listed: None,
            adding_repository: false,
            _poll: None,
            ssh: Arc::new(StdMutex::new(None)),
        }
    }

    pub(super) fn prepare_login(&mut self, cx: &mut Context<Setup>) {
        self.connect = None;
        self.pebble = None;
        self.show_usage = false;
        self.username = cx.new(|cx| {
            let mut field = TextField::new("New admin username", text::USER_NAME_HINT, cx);
            field.set_text(hng_core::hub::account::DEFAULT_USER, cx);
            field
        });
        self.password =
            cx.new(|cx| TextField::new("New Hub password", text::PASSWORD_HINT, cx).password());
        self.confirm = cx.new(|cx| {
            TextField::new("Confirm new Hub password", text::PASSWORD_AGAIN_HINT, cx).password()
        });
        self.kind = Kind::Device;
        self.activity_names = None;
        self.confirm_remove = None;
        self.installed = None;
        self.entries.clear();
        self.on_hub = None;
        self.auth = None;
        self.host = None;
        self.notice = None;
        self.picked.clear();
        self.official_listed = None;
    }

    pub(super) fn set_review(&mut self, names: Option<Vec<String>>) {
        self.activity_names = names;
    }

    /// Leaves the Matter screen: stops its reads and closes its SSH connection.
    pub fn close_matter(&mut self) {
        self.matter = None;
        self._poll = None;
        // A worker may still hold the old lock during a network timeout. Never block
        // navigation on it or share its connection with the next Hub.
        self.ssh = Arc::new(StdMutex::new(None));
    }

    /// Signed in, or the Hub's sign-in is off and nothing more can be done before it is on.
    fn signed_in(&self) -> bool {
        self.session.as_ref().is_some_and(Session::signed_in)
    }

    fn free_bytes(&self) -> Option<u64> {
        self.on_hub.as_ref()?.storage.map(|s| s.free_bytes)
    }
}

/// A shared message as a stop card.
pub(crate) fn stop(message: Message) -> Stop {
    Stop::new(message.title, message.detail)
}

/// What the screens say about a request that failed.
pub(crate) fn stop_for(error: &PluginError, doing: Doing) -> Stop {
    stop(match error {
        PluginError::Net(e) => text::no_answer(&e.to_string()),
        PluginError::Hub(problem) => text::problem(problem, doing, Device::Computer),
    })
}

/// What the Hub has and can get. The marketplace is optional: a Hub that cannot reach its
/// repositories still has the plugins built into this app.
pub(super) fn lists(session: &Session) -> Result<(OnHub, Vec<Entry>), Stop> {
    use plugins::api;
    let mut on_hub = plugins::on_hub(session).map_err(|e| stop_for(&e, Doing::ListPlugins))?;
    let optional = |call| match plugins::request(session, call, api::read::<serde_json::Value>) {
        Ok(data) => Ok(data),
        Err(e @ PluginError::Hub(Problem::SignInNeeded)) => Err(stop_for(&e, Doing::ListPlugins)),
        Err(e) if session.expired() => Err(stop_for(&e, Doing::ListPlugins)),
        Err(_) => Ok(serde_json::Value::Null),
    };
    let raw = optional(api::marketplace())?;
    on_hub.resources.market(&raw);
    if on_hub.resources.needs_memory()
        && session.token().is_some()
        && session.access().is_none_or(|a| a.role() == "admin")
    {
        let read = |path| {
            optional(api::Call {
                method: api::Method::Get,
                path,
                body: None,
                timeout: api::TIMEOUT,
            })
        };
        let status = read("/api/status")?;
        hng_desktop::equipment::supplement_memory(&mut on_hub, &status, || {
            read("/api/system-info")
        })?;
    }
    let market = api::read_marketplace(200, raw.to_string().as_bytes()).unwrap_or_default();
    let entries = plugins::release_library(market, &on_hub);
    Ok((on_hub, entries))
}

/// The look at the Hub: its sign-in, and its lists when sign-in is off (anyone may read them).
type Looked = (Host, Auth, Option<(Session, OnHub, Vec<Entry>)>);

/// Recheck the exact snapshot the owner saw. In particular, an existing
/// installation must not turn into a fresh install (or vice versa).
pub(super) fn unchanged(hub: &OnHub, id: &str, expected: Option<&plugins::Installed>) -> bool {
    let mut installed = hub.plugins.iter().filter(|p| p.id == id);
    if hub.update_pending(id) || installed.next() != expected || installed.next().is_some() {
        return false;
    }
    id != "apple-tv"
        || !plugins::release_library(vec![], hub)
            .iter()
            .any(Entry::protected_apple_tv)
}

fn install_allowed(hub: &OnHub, offer: &Offer, expected: Option<&plugins::Installed>) -> bool {
    // Resolve the public pin independently of the row the caller supplies.
    unchanged(hub, &offer.id, expected)
        && plugins::release_library(vec![offer.clone()], hub)
            .iter()
            .any(|entry| entry.offer.as_ref() == Some(offer) && entry.can_install())
}

fn plugin_changed() -> Stop {
    Stop::new(
        "The plugin changed",
        "Refresh Plugins and check its version and source before continuing.",
    )
}

fn check_install(
    before: &OnHub,
    offer: &Offer,
    expected: Option<&plugins::Installed>,
) -> Result<(), Stop> {
    if !install_allowed(before, offer, expected) {
        return Err(plugin_changed());
    }
    before
        .check_space(offer)
        .map_err(|missing| stop(text::no_room(&offer.name, missing)))
}

/// Installs, then reads the lists again.
fn install_offer(
    backend: Backend,
    session: &Session,
    offer: &Offer,
    expected: Option<&plugins::Installed>,
) -> Result<(OnHub, Vec<Entry>), Stop> {
    if backend == Backend::Simulated {
        std::thread::sleep(Duration::from_secs(3));
        return sim::install(offer);
    }
    // Check again at click time. The Hub may have changed since the library opened.
    let before = plugins::on_hub(session).map_err(|e| stop_for(&e, Doing::ListPlugins))?;
    check_install(&before, offer, expected)?;
    plugins::install(session, offer).map_err(|e| stop_for(&e, Doing::Install))?;
    let result = lists(session)?;
    verify_install(offer, &result.0, &before)?;
    Ok(result)
}

/// An HTTP success only acknowledges the request. Verify the Hub's actual inventory.
fn verify_install(offer: &Offer, hub: &OnHub, before: &OnHub) -> Result<(), Stop> {
    if !hub.verified_after(offer, before) {
        return Err(Stop::new(
            "Installation could not be confirmed",
            format!(
                "The Hub did not confirm a usable copy of {} {}. Check Plugins before retrying.",
                offer.name, offer.version
            ),
        ));
    }
    Ok(())
}

/// Runs one of the Matter commands on the Hub over SSH (the Hub's owner key, kept by the
/// install), keeping the connection for the next. `None`: no SSH, or no answer.
fn ask_bridge(
    backend: Backend,
    address: &str,
    held: &StdMutex<Option<ssh::Session>>,
    command: &'static str,
) -> Option<matter::Pairing> {
    if backend == Backend::Simulated {
        std::thread::sleep(Duration::from_millis(300));
        return sim::bridge(command);
    }
    let mut held = held.lock().unwrap_or_else(|e| e.into_inner());
    // a connection the Hub closed is opened again once
    for _ in 0..2 {
        if held.is_none() {
            *held = Some(maintain::connect(address).ok()?.0);
        }
        let session = held.as_mut()?;
        match ssh::Remote::exec(session, command, b"", Duration::from_secs(20)) {
            Ok(out) => return Some(matter::pairing(&out.stdout_text())),
            Err(_) => *held = None,
        }
    }
    None
}

fn remove_plugin(
    backend: Backend,
    session: &Session,
    expected: &plugins::Installed,
) -> Result<(OnHub, Vec<Entry>), Stop> {
    let id = &expected.id;
    if backend == Backend::Simulated {
        std::thread::sleep(Duration::from_secs(1));
        return sim::remove(id);
    }
    let before = plugins::on_hub(session).map_err(|e| stop_for(&e, Doing::ListPlugins))?;
    if !unchanged(&before, id, Some(expected)) {
        return Err(plugin_changed());
    }
    plugins::remove(session, id).map_err(|e| stop_for(&e, Doing::Remove))?;
    let result = lists(session)?;
    if result.0.plugins.iter().any(|p| p.id == *id) {
        return Err(Stop::new(
            "Removal could not be confirmed",
            "Refresh Plugins to check what is still installed.",
        ));
    }
    Ok(result)
}

impl Setup {
    /// Continue the optional setup on the just-installed Hub only.
    pub fn plugins_for(&mut self, address: &str, matter: bool, cx: &mut Context<Self>) {
        self.flow = Some(Flow::Plugins);
        self.plugins.after_install = true;
        self.plugins.matter_direct = matter;
        self.maintain
            .address
            .update(cx, |field, cx| field.set_text(address, cx));
        let p = &mut self.plugins;
        p.resume_devices = false;
        self.step = HUB;
        self.look_for_plugins(cx);
    }

    fn upgrade_bridge(&self, mut content: gpui::Div, cx: &mut Context<Self>) -> AnyElement {
        let p = &self.plugins;
        let busy = p.busy.is_some();
        let mut label = "Check pairing";
        let mut install = None;
        let mut enabled = false;
        if let Some((index, entry)) = p
            .entries
            .iter()
            .enumerate()
            .find(|(_, e)| e.id() == matter::MATTER_ID)
        {
            let reason = text::incompatible(entry);
            let available = reason.is_none();
            content = content.child(notice_card(
                if available {
                    theme::primary()
                } else {
                    theme::warning()
                },
                "Matter bridge",
                reason.unwrap_or_else(|| text::row_line(entry)),
            ));
            if available && entry.can_install() {
                label = if entry.installed.is_some() {
                    "Update Matter"
                } else {
                    "Install Matter"
                };
                install = Some(index);
                enabled = true;
            } else if entry.installed.is_some() {
                enabled = true;
            }
        } else {
            content = content.child(notice_card(
                theme::warning(),
                "Matter unavailable",
                "Continue to remotes and try Matter later from Manage a Hub.",
            ));
        }
        if busy {
            content = content.child(status_chip(theme::primary(), "Setting up Matter…", true));
        }
        let back = (!busy).then(|| {
            div()
                .flex()
                .gap_2()
                .child(secondary_button(
                    "guide-home-back",
                    "Back",
                    cx,
                    |this, _, cx| this.leave_optional(false, cx),
                ))
                .child(secondary_button(
                    "guide-home-skip",
                    "Skip",
                    cx,
                    |this, _, cx| this.leave_optional(true, cx),
                ))
                .into_any_element()
        });
        step_layout(
            self.narrow,
            hub_illustration(if busy {
                HubLook::Working
            } else {
                HubLook::Live
            }),
            "Review your activities",
            "These activities appear as switches in your home app. Check the names before pairing.",
            content,
            footer(
                back,
                primary_button(
                    "guide-bridge",
                    label,
                    enabled && !busy,
                    cx,
                    move |this, _, cx| {
                        if let Some(i) = install {
                            this.plugin_install(i, cx);
                        } else {
                            this.open_matter(None, cx);
                        }
                    },
                ),
            ),
        )
        .into_any_element()
    }

    fn record_upgrade_home(&mut self) {
        use upgrade::Home;
        let Some(g) = self.upgrade.as_mut() else {
            return;
        };
        let p = &self.plugins;
        if let Some(m) = &p.matter {
            g.home = Home::checked(
                !m.reading && !m.restarting && m.blocked.is_none() && m.problem.is_none(),
                m.homes_now,
            );
        } else if p.signed_in() {
            if !installed_bridge(&p.entries) {
                g.home = Home::Skipped;
            } else if g.home == Home::Skipped {
                g.home = Home::Installed;
            }
        }
    }

    pub fn leave_optional(&mut self, advance: bool, cx: &mut Context<Self>) {
        if self.plugins.busy.is_some() || self.plugins.matter.as_ref().is_some_and(|m| m.restarting)
        {
            return;
        }
        if self.upgrade.is_some() {
            self.record_upgrade_home();
            self.guide_to(
                if advance {
                    upgrade::Stage::Remotes
                } else {
                    upgrade::Stage::Matter
                },
                cx,
            );
            return;
        }
        let after_install = self.plugins.after_install;
        let matter = self.plugins.matter_direct;
        let carry = if after_install {
            self.take_journey()
        } else {
            None
        };
        self.go_start(cx);
        if after_install {
            self.resume_journey(carry);
            self.flow = Some(Flow::Install);
            self.plugins.resume_devices = advance && matter && self.plugins.signed_in();
            self.step = optional_target(matter, advance);
        }
        cx.notify();
    }

    /// Looks at the Hub typed in the Hub step.
    pub fn look_for_plugins(&mut self, cx: &mut Context<Self>) {
        let guide_target = self.upgrade.as_ref().map(|g| g.target.clone());
        let address = guide_target
            .as_ref()
            .map(|t| t.address.clone())
            .unwrap_or_else(|| self.maintain.address.read(cx).text().trim().to_owned());
        if address.is_empty() || self.plugins.busy.is_some() {
            return;
        }
        self.close_connect_app();
        self.plugins.show_usage = false;
        self.plugins.on_hub = None;
        self.plugins.entries.clear();
        self.open_windows_hub(address, cx);
    }

    /// Signs in, or turns the sign-in on first; checks the form before anything is sent.
    pub fn plugins_sign_in(&mut self, cx: &mut Context<Self>) {
        self.create_first_account(hng_core::hub::account::Mode::Once, cx);
    }

    fn plugin_install(&mut self, index: usize, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let (Some(session), Some(entry)) = (p.session.clone(), p.entries.get(index).cloned())
        else {
            return;
        };
        let Some(offer) = entry.offer.clone() else {
            return;
        };
        if p.busy.is_some() || !entry.can_install() {
            return;
        }
        p.notice = None;
        if let Some(no_room) = p.on_hub.as_ref().and_then(|h| h.check_space(&offer).err()) {
            p.problem = Some(stop(text::no_room(&offer.name, no_room)));
            cx.notify();
            return;
        }
        let updated = matches!(entry.state(), State::UpdateAvailable { .. });
        let setup_device = !updated && entry.kind() == Some(Kind::Device);
        p.problem = None;
        p.busy = Some(Busy::Installing(offer.id.clone()));
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let chosen = offer.clone();
            let result = cx
                .background_executor()
                .spawn(async move {
                    install_offer(backend, &session, &chosen, entry.installed.as_ref())
                })
                .await;
            this.update(cx, |this, cx| {
                let p = &mut this.plugins;
                p.busy = None;
                match result {
                    Ok((on_hub, entries)) => {
                        let paused = updated && on_hub.intentionally_stopped(&offer.id);
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        p.installed = Some(Installed {
                            name: offer.name.clone(),
                            version: offer.version.clone(),
                            updated,
                            paused,
                            pairing: offer.pairing,
                        });
                        this.step = FINISHED;
                        // Check the running bridge on upgrades too, including legacy IPv6 migrations.
                        if offer.id == matter::MATTER_ID && !paused {
                            this.open_matter(Some(Instant::now()), cx);
                        } else if setup_device {
                            this.open_device(&offer.id, cx);
                        }
                    }
                    Err(stop) => p.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    fn activate_ps3_input(&mut self, action: plugins::BundledAction, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let Some(session) = p.session.clone() else {
            return;
        };
        if p.busy.is_some() || !p.signed_in() || self.backend == Backend::Simulated {
            return;
        }
        let id = plugins::PS3_BD_REMOTE_ID;
        p.problem = None;
        p.notice = None;
        p.busy = Some(Busy::Installing(id.into()));
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    let before =
                        plugins::on_hub(&session).map_err(|e| stop_for(&e, Doing::ListPlugins))?;
                    if before.bundled_action(id) != Some(action) {
                        return Err(Stop::new(
                            "The plugin changed",
                            "Reopen Plugins to check the remote.",
                        ));
                    }
                    plugins::activate_bundled(&session, id, action)
                        .map_err(|e| stop_for(&e, Doing::Install))?;
                    let result = lists(&session)?;
                    if !result.0.active(id) {
                        return Err(Stop::new(
                            "Remote support is still off",
                            "Check the plugin status before pairing.",
                        ));
                    }
                    Ok(result)
                })
                .await;
            this.update(cx, |this, cx| {
                let p = &mut this.plugins;
                p.busy = None;
                match result {
                    Ok((hub, entries)) => {
                        p.on_hub = Some(hub);
                        p.entries = entries;
                        p.notice = Some(text::PS3_READY.into());
                    }
                    Err(stop) => p.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    fn plugin_remove(&mut self, index: usize, confirmed: bool, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let (Some(session), Some(entry)) = (p.session.clone(), p.entries.get(index)) else {
            return;
        };
        let Some(installed) = entry.installed.as_ref() else {
            return;
        };
        if p.busy.is_some() || entry.protected_apple_tv() {
            return;
        }
        if !confirmed {
            p.confirm_remove = Some(installed.clone());
            cx.notify();
            return;
        }
        let Some(expected) = p.confirm_remove.take().filter(|seen| seen == installed) else {
            p.problem = Some(plugin_changed());
            cx.notify();
            return;
        };
        let id = entry.id().to_owned();
        let name = entry.name().to_owned();
        p.problem = None;
        p.notice = None;
        p.busy = Some(Busy::Removing(id.clone()));
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { remove_plugin(backend, &session, &expected) })
                .await;
            this.update(cx, |this, cx| {
                let p = &mut this.plugins;
                p.busy = None;
                match result {
                    Ok((on_hub, entries)) => {
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        p.notice = Some(if id == matter::MATTER_ID {
                            "Matter removed. Pair again after reinstalling.".to_owned()
                        } else if id == plugins::PS3_BD_REMOTE_ID {
                            text::PS3_REMOVED.to_owned()
                        } else {
                            text::removed(&name)
                        });
                    }
                    Err(stop) => p.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// Picks or unpicks a thing; the first pick asks which repositories the Hub has.
    fn toggle_thing(&mut self, thing: Thing, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        if let Some(i) = p.picked.iter().position(|t| *t == thing) {
            p.picked.remove(i);
        } else {
            p.picked.push(thing);
        }
        if p.official_listed.is_none() {
            if let Some(session) = p.session.clone() {
                let backend = self.backend;
                let task = cx.spawn(async move |this, cx| {
                    let listed = cx
                        .background_executor()
                        .spawn(async move {
                            if backend == Backend::Simulated {
                                return Some(sim::official_listed());
                            }
                            plugins::request(
                                &session,
                                plugins::api::repositories(),
                                plugins::api::read_repositories,
                            )
                            .ok()
                            .map(|r| r.iter().any(|u| u == devices::OFFICIAL_REPOSITORY))
                        })
                        .await;
                    this.update(cx, |this, cx| {
                        this.plugins.official_listed = listed;
                        cx.notify();
                    })
                    .ok();
                });
                self._work.push(task);
            }
        }
        cx.notify();
    }

    /// Adds the official repository to the Hub's list, then reads the lists again.
    fn add_official_repository(&mut self, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let Some(session) = p.session.clone() else {
            return;
        };
        if p.busy.is_some() || p.adding_repository {
            return;
        }
        p.adding_repository = true;
        p.problem = None;
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        std::thread::sleep(Duration::from_millis(600));
                        sim::list_official();
                        return Ok(sim::lists());
                    }
                    plugins::request(
                        &session,
                        plugins::api::add_repository(devices::OFFICIAL_REPOSITORY),
                        plugins::api::read_repositories,
                    )
                    .map_err(|e| stop_for(&e, Doing::Answer))?;
                    lists(&session)
                })
                .await;
            this.update(cx, |this, cx| {
                let p = &mut this.plugins;
                p.adding_repository = false;
                match result {
                    Ok((on_hub, entries)) => {
                        p.official_listed = Some(true);
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                    }
                    Err(stop) => p.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// Opens the Matter screen: reads the bridge's codes and homes over SSH, then the homes every
    /// few seconds until it joins one. `started`: when the bridge started, if this app started it.
    pub fn open_matter(&mut self, started: Option<Instant>, cx: &mut Context<Self>) {
        let Some(host) = self.plugins.host.clone() else {
            return;
        };
        self.plugins.close_matter();
        self.plugins.matter = Some(MatterScreen::new(started));
        self.step = FINISHED;
        let backend = self.backend;
        let held = self.plugins.ssh.clone();
        let address = host.as_str().to_owned();
        let task = cx.spawn(async move |this, cx| {
            if started.is_some() && backend != Backend::Simulated {
                // the bridge makes its passcode in its first moments: let it, rather than race it
                cx.background_executor().timer(Duration::from_secs(3)).await;
            }
            let ask = |command: &'static str| {
                let (address, held) = (address.clone(), held.clone());
                move || ask_bridge(backend, &address, &held, command)
            };
            let first = cx
                .background_executor()
                .spawn({
                    let ask = ask(matter::PAIRING_COMMAND);
                    async move { ask() }
                })
                .await;
            let go_on = this
                .update(cx, |this, cx| {
                    let Some(m) = &mut this.plugins.matter else {
                        return false;
                    };
                    m.read_bridge(first);
                    cx.notify();
                    m.show_codes()
                })
                .unwrap_or(false);
            if !go_on {
                return;
            }
            // the simulated Hub answers at once: checked more often, for the demos
            let every = if backend == Backend::Simulated {
                Duration::from_secs(1)
            } else {
                Duration::from_secs(4)
            };
            loop {
                cx.background_executor().timer(every).await;
                let now = cx
                    .background_executor()
                    .spawn({
                        let ask = ask(matter::HOMES_COMMAND);
                        async move { ask() }
                    })
                    .await;
                let more = this
                    .update(cx, |this, cx| {
                        let Some(m) = &mut this.plugins.matter else {
                            return false;
                        };
                        if now
                            .as_ref()
                            .is_none_or(|n| n.blocked.is_some() || n.homes.is_none())
                        {
                            m.blocked = now.and_then(|n| n.blocked);
                            m.homes_now = None;
                            m.clear_codes();
                            cx.notify();
                            return false;
                        }
                        m.homes_now = now.and_then(|n| n.homes);
                        let more = m.show_codes();
                        if !more {
                            m.clear_codes();
                        }
                        cx.notify();
                        more
                    })
                    .unwrap_or(false);
                if !more {
                    break;
                }
            }
        });
        self.plugins._poll = Some(task);
        cx.notify();
    }

    /// Restarts the bridge: it accepts a home for 15 more minutes, with the same code.
    fn matter_pair_again(&mut self, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let Some(session) = p.session.clone() else {
            return;
        };
        let Some(m) = &mut p.matter else {
            return;
        };
        if m.restarting || m.status() != Status::Waiting || !session.signed_in() {
            return;
        }
        m.restarting = true;
        m.clear_codes();
        p._poll = None;
        m.problem = None;
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        std::thread::sleep(Duration::from_secs(1));
                        return Ok(());
                    }
                    plugins::restart(&session, matter::MATTER_ID)
                        .map_err(|e| stop_for(&e, Doing::Restart))
                })
                .await;
            this.update(cx, |this, cx| {
                if let Some(m) = &mut this.plugins.matter {
                    m.restarting = false;
                    match result {
                        Ok(()) => this.open_matter(Some(Instant::now()), cx),
                        Err(stop) => m.problem = Some(stop),
                    }
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// The sign-in, or the library.
    pub fn plugins_step(&self, cx: &mut Context<Self>) -> AnyElement {
        let p = &self.plugins;
        let back = |cx: &mut Context<Self>| {
            Some(
                secondary_button(
                    "back",
                    if self.accounts.first {
                        "Skip for now"
                    } else {
                        text::BACK
                    },
                    cx,
                    |this, window, cx| {
                        if this.accounts.first {
                            this.finish_account(cx);
                            return;
                        }
                        if this.plugins.after_install {
                            this.leave_optional(false, cx);
                            return;
                        }
                        if this.plugins.busy.is_some() {
                            return;
                        }
                        this.leave_form(cx);
                        this.plugins.session = None;
                        this.take_journey();
                        this.step = HUB;
                        this.plugins.problem = None;
                        let field = this.maintain.address.read(cx).focus_handle(cx);
                        window.focus(&field, cx);
                        cx.notify();
                    },
                )
                .into_any_element(),
            )
        };
        if !p.signed_in() {
            return self.plugins_sign_in_view(back(cx), cx);
        }
        if self.accounts.open() {
            return self.connected_apps(cx);
        }
        let busy = p.busy.is_some();
        let mut content = div()
            .flex()
            .flex_col()
            .gap_3()
            .child(self.account_status(cx));
        if let Some(hub) = &p.on_hub {
            let mut label = div().flex().flex_col().gap_1().min_w_0().flex_1();
            if let Some(host) = &p.host {
                label = label.child(
                    div()
                        .font_weight(FontWeight::MEDIUM)
                        .child(host.as_str().to_owned()),
                );
            }
            let free = p
                .free_bytes()
                .map(shown_size)
                .unwrap_or_else(|| "Unknown".into());
            label = label.child(
                div()
                    .text_size(px(13.))
                    .text_color(theme::text_variant())
                    .child(format!("{} · {free}", text::FREE_FOR_PLUGINS)),
            );
            content = content.child(
                div()
                    .flex()
                    .items_center()
                    .flex_wrap()
                    .gap_2()
                    .p(px(14.))
                    .rounded(px(theme::RADIUS_SMALL_CARD))
                    .bg(theme::card())
                    .child(label)
                    .child(row_button(
                        ("hub-usage", 0),
                        if p.show_usage {
                            "Hide details"
                        } else {
                            "Hub and plugin details"
                        },
                        false,
                        !busy,
                        cx,
                        |this, cx| {
                            this.plugins.show_usage = !this.plugins.show_usage;
                            cx.notify();
                        },
                    )),
            );
            if p.show_usage {
                content = content.child(details_card(vec![
                    ("Storage", hub.storage_usage()),
                    ("RAM", hub.resources.memory_usage()),
                ]));
            }
        }
        if let Some(stop) = &p.problem {
            content = content.child(problem_card(stop.title.clone(), stop.detail.clone()));
        }
        if let Some(notice) = &p.notice {
            content = content.child(status_chip(theme::primary(), notice, false));
        }
        if p.matter_direct {
            let installed = installed_bridge(&p.entries);
            let review = match &p.activity_names {
                Some(names) if names.is_empty() => "No activities yet. Add your own in the Hub web interface.".to_owned(),
                Some(names) => names.join("  ·  "),
                None => "Couldn’t load your activities. Review them in the Hub web interface before pairing.".to_owned(),
            };
            content = content.child(notice_card(
                theme::primary(),
                "Activities on this Hub",
                review,
            ));
            if let Some(host) = p
                .host
                .as_ref()
                .filter(|_| self.backend != Backend::Simulated)
            {
                let url = format!("http://{}:{}/", host.for_url(), hng_core::net::API_PORT);
                content = content.child(div().flex().child(row_button(
                    ("review-hub", 0),
                    "Review in Hub web interface",
                    false,
                    !busy,
                    cx,
                    move |_, cx| cx.open_url(&url),
                )));
            }
            if self.upgrade.is_some() {
                return self.upgrade_bridge(content, cx);
            }
            // Reuse the trusted offer and the compatibility checks from Plugins.
            if let Some((i, entry)) = p
                .entries
                .iter()
                .enumerate()
                .find(|(_, entry)| entry.id() == matter::MATTER_ID)
            {
                content = content.child(full_plugin_row(i, entry, p, self.narrow, cx));
            } else {
                content = content.child(notice_card(
                    theme::warning(),
                    "Matter unavailable",
                    "Check the Hub version and reopen Matter.",
                ));
            }
            return step_layout(
                self.narrow,
                hub_illustration(if busy { HubLook::Working } else { HubLook::Live }),
                if installed { "Matter settings" } else { "Set up Matter" },
                "Your home app will see these activities as switches. Review unfamiliar activities before pairing.",
                content,
                footer(back(cx), primary_button("matter-cancel", if p.after_install {"Continue to plugins"} else {"Done"}, !busy, cx,
                    |this, _, cx| this.leave_optional(true, cx))),
            ).into_any_element();
        }
        if !busy && !p.adding_repository {
            content = content.child(key_scroll::Action(
                "manage-gear".into(),
                secondary_button(
                    "manage-gear",
                    "Add or manage devices and remotes",
                    cx,
                    |this, _, cx| this.show_gear(cx),
                ),
            ));
        }
        let admin_app = self.can_connect_admin_app();
        // Apps run on the owner's phone or computer. Keep them out of both
        // installation catalogs and separate from the Hub's pairing slots.
        content = content.child(
            div()
                .flex()
                .flex_col()
                .gap_2()
                .p(px(14.))
                .rounded(px(theme::RADIUS_SMALL_CARD))
                .bg(theme::card())
                .child(
                    div()
                        .font_weight(FontWeight::MEDIUM)
                        .child("Apps and smartwatches"),
                )
                .child(hng_desktop::account_form::info(if admin_app {
                    "Set up a Pebble watch, or create an admin key for Home Assistant or a script."
                } else {
                    "Set up a Pebble watch using its paired phone."
                }))
                .child(
                    div()
                        .flex()
                        .flex_wrap()
                        .gap_2()
                        .child(self.pebble_offer(cx))
                        .when(admin_app, |b| {
                            b.child(row_button(
                                ("connect-app", 0),
                                text::CONNECT_APP,
                                false,
                                !busy && !p.adding_repository,
                                cx,
                                |this, cx| this.open_connect_app(cx),
                            ))
                        }),
                ),
        );
        let mut choices = div().flex().flex_wrap().gap_2();
        for (i, kind) in [Kind::Device, Kind::Remote].into_iter().enumerate() {
            choices = choices.child(row_button(
                ("plugin-kind", i),
                text::kind_label(kind),
                p.kind == kind,
                !busy && !p.adding_repository,
                cx,
                move |this, cx| {
                    this.plugins.confirm_remove = None;
                    this.plugins.kind = kind;
                    cx.notify();
                },
            ));
        }
        content = content.child(choices);
        let mut entries = plugin_entries(&p.entries, p.kind).peekable();
        let empty = entries.peek().is_none();
        match p.kind {
            Kind::Device => {
                if empty {
                    let message = text::nothing_to_show();
                    content = content.child(notice_card(
                        theme::text_variant(),
                        message.title,
                        message.detail,
                    ));
                }
                content = content.child(self.what_you_have(cx));
                if !p.picked.is_empty() {
                    content = content.child(field_label(text::ALL_DEVICE_PLUGINS));
                }
            }
            Kind::Remote => {
                let action = p
                    .on_hub
                    .as_ref()
                    .and_then(|h| h.bundled_action(plugins::PS3_BD_REMOTE_ID));
                if let Some(action) = action {
                    let label = match action {
                        plugins::BundledAction::Restore => text::PS3_RESTORE,
                        plugins::BundledAction::Enable => text::PS3_ENABLE,
                    };
                    let card = notice_card(theme::primary(), text::PS3_NAME, text::PS3_PRESERVED);
                    let activate = row_button(
                        ("activate-ps3-input", 0),
                        label,
                        true,
                        !busy && p.signed_in(),
                        cx,
                        move |this, cx| this.activate_ps3_input(action, cx),
                    );
                    content = content.child(card).child(div().flex().child(activate));
                } else {
                    let message = text::remote_plugins(empty);
                    content =
                        content.child(notice_card(theme::primary(), message.title, message.detail));
                }
                if !busy && !p.after_install {
                    content = content.child(self.open_remotes_button(cx));
                }
            }
        }
        for (i, entry) in entries {
            content = content.child(full_plugin_row(i, entry, p, self.narrow, cx));
        }
        let finish = if p.after_install {
            text::FINISH
        } else {
            text::DONE
        };
        step_layout(
            self.narrow,
            hub_illustration(match &p.busy {
                Some(Busy::Installing(_)) => HubLook::Writing,
                Some(Busy::Removing(_)) => HubLook::Working,
                Some(_) => HubLook::Searching,
                None if p.problem.is_some() => HubLook::Stopped,
                None => HubLook::Live,
            }),
            text::FLOW_TITLE,
            text::PLUGIN_CHOICES,
            content,
            footer(
                back(cx),
                primary_button("plugins-done", finish, !busy, cx, |this, _, cx| {
                    this.leave_optional(true, cx)
                }),
            ),
        )
        .into_any_element()
    }

    /// Open the existing pairing flow for this Hub, even with an empty remote catalog.
    fn open_remotes_button(&self, cx: &mut Context<Self>) -> impl IntoElement {
        div().flex().child(secondary_button(
            "plugin-remotes",
            text::OPEN_REMOTES,
            cx,
            |this, window, cx| {
                this.begin(Flow::Remotes, window, cx);
                this.look_for_remotes(cx);
            },
        ))
    }

    fn plugins_sign_in_view(&self, back: Option<AnyElement>, cx: &mut Context<Self>) -> AnyElement {
        let p = &self.plugins;
        let turn_on = p.auth.as_ref().is_some_and(|a| !a.auth_enabled);
        if turn_on {
            self.create_admin_view(back, cx)
        } else {
            self.hub_login_view(back, cx)
        }
    }

    /// After an install: what it was; for a new Matter bridge, the Matter screen.
    pub fn plugins_done(&self, cx: &mut Context<Self>) -> impl IntoElement {
        let p = &self.plugins;
        if let Some(m) = &p.matter {
            return self.matter_view(m, cx);
        }
        if let Some(d) = &p.device {
            return self.device_view(d, cx);
        }
        if let Some(guide) = &p.pebble {
            return self.pebble_view(guide, cx);
        }
        if let Some(c) = &p.connect {
            return self.connect_app_view(c, cx);
        }
        let Some(done) = &p.installed else {
            return div().into_any_element();
        };
        let mut content = div().flex().flex_col().gap_4().child(details_card(vec![
            (text::PLUGIN, done.name.clone()),
            (text::VERSION, done.version.clone()),
            (
                text::HUB,
                p.host
                    .as_ref()
                    .map(|h| h.as_str().to_owned())
                    .unwrap_or_default(),
            ),
        ]));
        let mut heading = text::done(done.pairing, done.updated);
        if done.paused {
            heading.detail =
                "The plugin stayed stopped. You can start it from Plugins on the Hub.".to_owned();
        } else if p.kind == Kind::Remote && !p.matter_direct {
            if p.after_install {
                heading.detail = text::REMOTE_AFTER_SETUP.to_owned();
            } else {
                heading.detail = text::REMOTE_INSTALLED.to_owned();
                content = content.child(self.open_remotes_button(cx));
            }
        }
        step_layout(
            self.narrow,
            hub_illustration(HubLook::Live),
            heading.title,
            heading.detail,
            content,
            self.plugins_done_footer(cx),
        )
        .into_any_element()
    }

    fn plugins_done_footer(&self, cx: &mut Context<Self>) -> impl IntoElement {
        footer(
            Some(
                secondary_button(
                    "more-plugins",
                    if self.plugins.matter.is_some() {
                        "Matter settings"
                    } else {
                        text::MORE_PLUGINS
                    },
                    cx,
                    |this, _, cx| {
                        if this.plugins.matter.as_ref().is_some_and(|m| m.restarting) {
                            return;
                        }
                        this.record_upgrade_home();
                        this.plugins.matter_direct = this.plugins.matter.is_some();
                        this.plugins.close_matter();
                        this.close_device();
                        this.close_connect_app();
                        this.step = WORK;
                        cx.notify();
                    },
                )
                .into_any_element(),
            ),
            primary_button(
                "plugins-finish",
                if self.upgrade.is_some() {
                    "Continue to remotes"
                } else if self.plugins.after_install && self.plugins.matter_direct {
                    "Continue to plugins"
                } else if self.plugins.after_install {
                    text::FINISH
                } else {
                    text::DONE
                },
                !self.plugins.matter.as_ref().is_some_and(|m| m.restarting),
                cx,
                |this, _, cx| this.leave_optional(true, cx),
            ),
        )
    }

    /// The Matter screen: the codes, the choice of home app and its steps, how the pairing stands.
    fn matter_view(&self, m: &MatterScreen, cx: &mut Context<Self>) -> AnyElement {
        let mut content = div().flex().flex_col().gap_4();
        let status = m.status();
        let paired = matches!(status, Status::AlreadyPaired | Status::JustPaired);
        let expired = status == Status::Waiting && m.minutes_left() == Some(0);
        let showing = m.show_codes();
        let restart_below_code = showing && !self.narrow && status == Status::Waiting;
        let mut side = hub_illustration(if paired {
            HubLook::Live
        } else if m.reading || m.restarting {
            HubLook::Working
        } else {
            HubLook::Searching
        })
        .into_any_element();
        if m.reading {
            content = content.child(status_chip(theme::primary(), text::READING_CODE, true));
        } else if let Some(reason) = m.blocked {
            let update = self.plugins.entries.iter().position(|e| {
                e.id() == matter::MATTER_ID
                    && e.can_install()
                    && matches!(e.state(), State::UpdateAvailable { .. })
            });
            let (title, detail) = match (reason, update) {
                (matter::Blocked::NoIpv6, Some(_)) => (
                    "Update Matter to enable IPv6",
                    "The new bridge asks the Hub to enable IPv6 automatically. Your saved homes stay on the Hub.",
                ),
                (matter::Blocked::NoIpv6, None) => (
                    "Matter needs IPv6",
                    "Check for a Hub update in Setup. After the Hub is back on Wi-Fi, check again.",
                ),
                (matter::Blocked::Offline, _) => (
                    "The Matter bridge is offline",
                    "Wait a few seconds and check again. If the bridge stays offline, check its settings under Matter.",
                ),
            };
            content = content.child(notice_card(theme::warning(), title, detail));
            if let Some(index) = update {
                content = content.child(row_button(
                    ("matter-update", 0),
                    "Update Matter",
                    true,
                    p_signed_in(self),
                    cx,
                    move |this, cx| {
                        this.plugins.close_matter();
                        this.step = WORK;
                        this.plugin_install(index, cx);
                    },
                ));
            }
            let started = m.started;
            content = content.child(row_button(
                ("matter-recheck", 0),
                "Check again",
                false,
                true,
                cx,
                move |this, cx| this.open_matter(started, cx),
            ));
        } else if m.restarting {
            content = content.child(status_chip(theme::primary(), text::PAIRING_AGAIN, true));
        } else if showing {
            let codes = matter_codes(m.qr.as_ref(), m.manual.as_deref(), m.payload.as_deref());
            if self.narrow {
                content = content.child(codes);
            } else {
                side = div()
                    .flex_none()
                    .id("matter-code-column")
                    .w(px(264.0))
                    .max_h_full()
                    .overflow_y_scroll()
                    .child(codes)
                    .when(restart_below_code, |column| {
                        column.child(div().mt_4().child(pair_again(false, p_signed_in(self), cx)))
                    })
                    .into_any_element();
            }
            content = content.child(home_choice(m.app, cx));
        } else if !paired && !expired {
            let none = text::no_codes(Device::Computer);
            content = content
                .child(notice_card(theme::warning(), none.title, none.detail))
                .child(row_button(
                    ("matter-retry", 0),
                    "Check again",
                    false,
                    true,
                    cx,
                    {
                        let started = m.started;
                        move |this, cx| this.open_matter(started, cx)
                    },
                ));
        }
        if !m.restarting && (paired || expired || showing) {
            let said = text::pairing_status(status, m.minutes_left());
            let colour = if expired {
                theme::warning()
            } else if paired {
                theme::live()
            } else {
                theme::primary()
            };
            content = content.child(notice_card(colour, said.title, said.detail));
            if status == Status::Waiting && !restart_below_code {
                content = content.child(pair_again(m.restarting, p_signed_in(self), cx));
            } else if paired {
                content = content.child(row_button(
                    ("matter-status", 0),
                    "Check pairing again",
                    false,
                    true,
                    cx,
                    |this, cx| this.open_matter(None, cx),
                ));
            }
            if let Some(app) = m.app.filter(|_| showing) {
                let device = if m.qr.is_some() {
                    Device::Computer
                } else {
                    Device::Phone
                };
                content = content.child(numbered_steps(text::home_steps(app, device)));
            }
        }
        if let Some(stop) = &m.problem {
            content = content.child(problem_card(stop.title.clone(), stop.detail.clone()));
        }
        let heading = if expired && !m.restarting {
            Message::new(
                "Pairing window closed",
                "Start pairing again to display the code.",
            )
        } else if m.blocked.is_some() {
            Message::new(
                "Check your Matter bridge",
                "Setup will check the connection before showing pairing instructions.",
            )
        } else if paired {
            Message::new(
                "Matter has a saved pairing",
                "If you removed this bridge, check again. Setup can show the original code once no pairings remain.",
            )
        } else {
            Message::new(
                "Connect your home app",
                if !showing {
                    "Setup checks the Matter bridge before showing a pairing code."
                } else if m.qr.is_none() {
                    "Use the manual setup code in your home app."
                } else if m.app == Some(HomeApp::Alexa) {
                    "In Amazon Alexa, add a Matter device and scan this QR code."
                } else if m.app == Some(HomeApp::Google) {
                    "In Google Home, add a Matter device and scan this QR code."
                } else {
                    "In Apple Home, tap + and choose Add Accessory to scan the code."
                },
            )
        };
        step_layout(
            self.narrow,
            side,
            heading.title,
            heading.detail,
            content,
            self.plugins_done_footer(cx),
        )
        .into_any_element()
    }

    /// `HNG_DEMO` states of the plugin library, with the simulated Hub.
    pub fn open_plugins_demo(&mut self, state: &str, window: &mut Window, cx: &mut Context<Self>) {
        sim::reset(!matches!(
            state,
            "plugins-sign-in-off" | "plugins-turn-on-short" | "plugins-pebble-open"
        ));
        self.begin(Flow::Plugins, window, cx);
        self.gear_start = state == "plugins-equipment";
        if state == "plugins-hub" {
            return;
        }
        self.maintain
            .address
            .update(cx, |field, cx| field.set_text("192.168.1.50", cx));
        let host = Host::parse("192.168.1.50").expect("an address");
        let Ok((host, auth, read)) = sim::look(host) else {
            return;
        };
        self.account_demo(&host, cx);
        let p = &mut self.plugins;
        p.host = Some(host.clone());
        p.auth = Some(auth);
        self.step = WORK;
        match state {
            "plugins-pebble" | "plugins-pebble-open" => self.open_pebble(cx),
            "plugins-sign-in-off" | "plugins-sign-in" => {}
            "plugins-connect-app" | "plugins-connect-app-made" => {
                let Ok((session, on_hub, entries)) = sim::sign_in(host, false) else {
                    return;
                };
                p.session = Some(session);
                p.on_hub = Some(on_hub);
                p.entries = entries;
                self.open_connect_app(cx);
                if let Some(c) = &mut self.plugins.connect {
                    c.name.update(cx, |f, cx| f.set_text("Home Assistant", cx));
                    if state == "plugins-connect-app-made" {
                        c.made = Some(crate::connect_app::sim_key("Home Assistant"));
                    }
                }
            }
            "plugins-turn-on-short" => {
                p.username.update(cx, |f, cx| f.set_text("admin", cx));
                p.password.update(cx, |f, cx| f.set_text("short", cx));
                p.confirm.update(cx, |f, cx| f.set_text("short", cx));
                self.plugins_sign_in(cx);
            }
            _ => {
                let _ = read;
                let Ok((session, on_hub, entries)) = sim::sign_in(host, false) else {
                    return;
                };
                p.session = Some(session);
                p.on_hub = Some(on_hub);
                p.entries = entries;
                match state {
                    "plugins-installing" => {
                        p.busy = Some(Busy::Installing("harmony-matter".into()))
                    }
                    "plugins-fork" | "plugins-no-ipv6" => {
                        p.picked = vec![Thing::AppleTv];
                        p.official_listed = Some(true);
                    }
                    "plugins-no-room" => {
                        sim::fill_flash();
                        let (on_hub, entries) = sim::lists();
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        self.plugin_install(0, cx);
                    }
                    "plugins-other-source" | "plugins-crowded" => {
                        if state == "plugins-other-source" {
                            sim::install_other_apple_tv();
                            p.picked = vec![Thing::AppleTv];
                            p.official_listed = Some(true);
                        } else if let Some(mut offer) = sim::offer("ps5-remote") {
                            // an older copy of an official plugin: Update, Set up a device, Remove
                            offer.version = "0.9.0".to_owned();
                            let _ = sim::install(&offer);
                        }
                        let (on_hub, mut entries) = sim::lists();
                        // the one row in question first, in view
                        let id = if state == "plugins-other-source" {
                            "apple-tv"
                        } else {
                            "ps5-remote"
                        };
                        if let Some(i) = entries.iter().position(|e| e.id() == id) {
                            let row = entries.remove(i);
                            entries.insert(0, row);
                        }
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                    }
                    "plugins-bridge" | "plugins-bridge-existing" => {
                        p.matter_direct = true;
                        p.activity_names = Some(vec!["Watch TV".into(), "Play a game".into()]);
                        if state == "plugins-bridge-existing" {
                            let offer = plugins::built_in()
                                .into_iter()
                                .find(|o| o.id == matter::MATTER_ID)
                                .unwrap();
                            let (on_hub, entries) = sim::install(&offer).unwrap();
                            p.on_hub = Some(on_hub);
                            p.entries = entries;
                        }
                    }
                    "plugins-short" => {
                        // the built-in plugins alone: the end of the library in view
                        sim::unlist_official();
                        let (on_hub, entries) = sim::lists();
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                    }
                    s if s.starts_with("plugins-devices") || s == "plugins-no-official" => {
                        p.picked = vec![Thing::Ps5, Thing::FireTv, Thing::SonyTv];
                        p.official_listed = Some(s != "plugins-no-official");
                        if s == "plugins-no-official" {
                            sim::unlist_official();
                            let (on_hub, entries) = sim::lists();
                            p.on_hub = Some(on_hub);
                            p.entries = entries;
                        }
                        if s == "plugins-devices-installed" {
                            for id in ["ps5-remote", "sony-bravia"] {
                                if let Some(offer) = sim::offer(id) {
                                    let _ = sim::install(&offer);
                                }
                            }
                            let (on_hub, entries) = sim::lists();
                            p.on_hub = Some(on_hub);
                            p.entries = entries;
                        }
                    }
                    s if s.starts_with("plugins-device-") => {
                        let id = match s {
                            "plugins-device-apple-tv" => "apple-tv",
                            "plugins-device-pin" => "android-tv",
                            "plugins-device-confirm" => "lg-webos",
                            "plugins-device-wol" => "wol",
                            "plugins-device-ps5" => "ps5-remote",
                            _ => "sony-bravia",
                        };
                        let offer = plugins::built_in()
                            .into_iter()
                            .find(|o| o.id == id)
                            .or_else(|| sim::offer(id));
                        if let Some(offer) = offer {
                            let _ = sim::install(&offer);
                        }
                        let (on_hub, entries) = sim::lists();
                        p.on_hub = Some(on_hub);
                        p.entries = entries;
                        self.device_demo(s, id, cx);
                    }
                    s if s == "plugins-installed" || s.starts_with("plugins-matter") => {
                        let offer = plugins::built_in().remove(0);
                        if let Ok((on_hub, entries)) = sim::install(&offer) {
                            p.on_hub = Some(on_hub);
                            p.entries = entries;
                            p.installed = Some(Installed {
                                name: offer.name,
                                version: offer.version,
                                updated: false,
                                paused: false,
                                pairing: offer.pairing,
                            });
                            self.matter_demo(s, cx);
                        }
                    }
                    _ => {}
                }
            }
        }
    }
}

impl Setup {
    /// The device setup's demo states: `-pin` (Android TV, asking for its code), `-confirm` (LG,
    /// waiting for the accept), `-wol` (Find MAC done), `-ps5`, `-bravia`, `-added`.
    fn device_demo(&mut self, state: &str, id: &str, cx: &mut Context<Self>) {
        self.open_device(id, cx);
        let Some(d) = &mut self.plugins.device else {
            return;
        };
        let set = |d: &DeviceSetup, key: &str, value: &str, cx: &mut Context<Self>| {
            if let Some((_, e)) = d.fields.iter().find(|(f, _)| f.key == key) {
                e.update(cx, |f, cx| f.set_text(value, cx));
            }
        };
        match state {
            "plugins-device-apple-tv" | "plugins-device-pin" => {
                set(d, "host", "192.0.2.42", cx);
                if id == "apple-tv" {
                    d.apple_target = d.apple_target(cx).ok();
                }
                d.pairing = crate::device_setup::PairState::EnterCode;
            }
            "plugins-device-confirm" => {
                set(d, "host", "192.168.1.80", cx);
                d.pairing = crate::device_setup::PairState::Waiting;
            }
            "plugins-device-wol" => {
                set(d, "host", "192.168.1.20", cx);
                set(d, "mac", "02:00:00:12:34:56", cx);
                d.pairing = crate::device_setup::PairState::Paired;
            }
            "plugins-device-added" => {
                d.added = Some("Living room TV".to_owned());
            }
            "plugins-device-bravia" => {
                set(d, "host", "192.168.1.90", cx);
            }
            _ => {}
        }
    }

    /// The Matter screen's demo states: `plugins-installed` (Apple Home),
    /// `plugins-matter` (Apple Home), `-google`, `-paired` (joins at the first check),
    /// `-passed` (the 15 minutes over), `-no-ssh`.
    fn matter_demo(&mut self, state: &str, cx: &mut Context<Self>) {
        self.plugins.matter_direct = true;
        self.plugins.activity_names = Some(vec!["Watch TV".into(), "Play a game".into()]);
        sim::bridge_setup(match state {
            "plugins-matter-paired" => sim::Bridge::PairsSoon,
            "plugins-matter-no-ssh" => sim::Bridge::NoSsh,
            "plugins-matter-offline" => sim::Bridge::Offline,
            "plugins-matter-no-ipv6" => sim::Bridge::NoIpv6,
            _ => sim::Bridge::Waits,
        });
        let started = if state == "plugins-matter-passed" {
            Instant::now().checked_sub(Duration::from_secs(16 * 60))
        } else {
            Some(Instant::now())
        };
        self.open_matter(started, cx);
        if let Some(m) = &mut self.plugins.matter {
            m.app = match state {
                "plugins-matter-alexa" => Some(HomeApp::Alexa),
                "plugins-matter-google" => Some(HomeApp::Google),
                _ => Some(HomeApp::Apple),
            };
        }
    }
}

impl Setup {
    /// "What do you have?": a choice per thing; the picked things' plugins, each with what it
    /// does for it; a thing's note; the official repository, when the Hub lacks it.
    fn what_you_have(&self, cx: &mut Context<Self>) -> impl IntoElement {
        let p = &self.plugins;
        let ask = text::what_do_you_have();
        let mut chips = div().flex().flex_wrap().gap_2();
        for (i, thing) in device_choices().enumerate() {
            chips = chips.child(row_button(
                ("thing", i),
                text::thing_name(thing),
                p.picked.contains(&thing),
                true,
                cx,
                move |this, cx| this.toggle_thing(thing, cx),
            ));
        }
        let mut section = div()
            .flex()
            .flex_col()
            .gap_3()
            .child(
                div()
                    .font_weight(FontWeight::MEDIUM)
                    .text_size(px(17.0))
                    .child(ask.title),
            )
            .child(
                div()
                    .text_size(px(13.0))
                    .line_height(px(20.0))
                    .text_color(theme::text_variant())
                    .child(ask.detail),
            )
            .child(chips);
        let suggested = devices::suggestions(&p.picked);
        let mut missing = false;
        for thing in p.picked.iter().filter(|t| **t != Thing::SmartHome) {
            // the note first: it says what the plugins below are for
            if let Some(note) = text::thing_note(*thing) {
                section = section.child(notice_card(theme::primary(), note.title, note.detail));
            }
            for s in suggested
                .iter()
                .filter(|s| s.thing == *thing && s.id != matter::MATTER_ID)
            {
                match p.entries.iter().position(|e| e.id() == s.id) {
                    Some(i) if p.entries[i].kind() != Some(Kind::Device) => continue,
                    Some(i) => {
                        section =
                            section.child(plugin_row(i, &p.entries[i], Some(s), p, self.narrow, cx))
                    }
                    None => {
                        missing = true;
                        section = section.child(missing_row(s, p.official_listed != Some(false)));
                    }
                }
            }
        }
        if missing && p.official_listed == Some(false) {
            let offer = text::add_repository_offer();
            section = section.child(
                div()
                    .flex()
                    .flex_col()
                    .gap_3()
                    .child(notice_card(theme::warning(), offer.title, offer.detail))
                    .child(if p.adding_repository {
                        status_chip(theme::primary(), text::ADDING_REPOSITORY, true)
                            .into_any_element()
                    } else {
                        row_button(
                            ("add-repository", 0),
                            text::ADD_REPOSITORY,
                            true,
                            p.busy.is_none(),
                            cx,
                            |this, cx| this.add_official_repository(cx),
                        )
                        .into_any_element()
                    }),
            );
        }
        section
    }
}

/// A suggested plugin the Hub's marketplace does not offer.
fn missing_row(s: &Suggestion, official_listed: bool) -> impl IntoElement {
    div()
        .flex()
        .flex_col()
        .gap(px(2.0))
        .p(px(16.0))
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::card())
        .child(
            div()
                .font_weight(FontWeight::MEDIUM)
                .child(text::plugin_name(s.id).to_owned()),
        )
        .child(
            div()
                .text_size(px(13.0))
                .line_height(px(20.0))
                .child(format!(
                    "{} · {}",
                    text::role_name(s.role),
                    text::suggestion_line(s)
                )),
        )
        .child(
            div()
                .text_size(px(13.0))
                .line_height(px(20.0))
                .text_color(theme::text_variant())
                .child(text::not_offered(official_listed)),
        )
}

fn optional_target(matter: bool, advance: bool) -> usize {
    match (matter, advance) {
        (true, false) => MATTER_STEP,
        (true, true) | (false, false) => DEVICE_STEP,
        (false, true) => DONE,
    }
}

pub(super) fn activities_for_review(backend: Backend, session: &Session) -> Option<Vec<String>> {
    if backend == Backend::Simulated {
        return Some(vec!["Watch TV".into(), "Play a game".into()]);
    }
    plugins::request(
        session,
        plugins::api::activities(),
        plugins::api::read_activity_names,
    )
    .ok()
}

fn device_choices() -> impl Iterator<Item = Thing> {
    Thing::ALL
        .into_iter()
        .filter(|thing| *thing != Thing::SmartHome)
}

fn plugin_entries(entries: &[Entry], kind: Kind) -> impl Iterator<Item = (usize, &Entry)> {
    // Preserve the original index used by install, update and removal callbacks.
    entries
        .iter()
        .enumerate()
        .filter(move |(_, entry)| entry.kind() == Some(kind))
}

fn installed_bridge(entries: &[Entry]) -> bool {
    entries
        .iter()
        .any(|entry| entry.id() == matter::MATTER_ID && entry.installed.is_some())
}

fn p_signed_in(setup: &Setup) -> bool {
    setup.plugins.signed_in()
}

/// The QR code beside the setup code.
fn matter_codes(
    qr: Option<&matter::Qr>,
    manual: Option<&str>,
    payload: Option<&str>,
) -> impl IntoElement {
    div()
        .flex()
        .flex_wrap()
        .items_center()
        .justify_center()
        .gap_4()
        .p(px(16.0))
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::key())
        .children(qr.map(qr_code))
        .when_some(payload, |d, text| {
            d.child(div().text_size(px(12.)).child(format!("For iOS • {text}")))
        })
        .children(manual.map(|code| {
            div()
                .flex()
                .flex_col()
                .items_center()
                .gap_1()
                .child(field_label("Manual setup code"))
                .child(
                    div()
                        .font_family(MONOSPACE)
                        .text_size(px(26.0))
                        .child(code.to_owned()),
                )
        }))
}

/// A QR code, dark on white with its 4-module light border, drawn as runs of modules per row.
fn qr_code(qr: &matter::Qr) -> impl IntoElement {
    const MODULE: f32 = 6.0;
    let mut code = div()
        .flex_none()
        .flex()
        .flex_col()
        .p(px(MODULE * 4.0))
        .rounded(px(8.0))
        .bg(gpui::rgb(0xffffff));
    for y in 0..qr.size {
        let mut row = div().flex().h(px(MODULE));
        let mut x = 0;
        while x < qr.size {
            let dark = qr.is_dark(x, y);
            let start = x;
            while x < qr.size && qr.is_dark(x, y) == dark {
                x += 1;
            }
            let run = div().h_full().w(px(MODULE * (x - start) as f32));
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

/// Both apps scan the same payload. The selection changes only the instructions.
fn home_choice(chosen: Option<HomeApp>, cx: &mut Context<Setup>) -> impl IntoElement {
    let mut row = div().flex().flex_wrap().gap_2();
    for (i, app) in HomeApp::ALL.into_iter().enumerate() {
        row = row.child(row_button(
            ("home-app", i),
            app.name(),
            chosen == Some(app),
            true,
            cx,
            move |this, cx| {
                if let Some(m) = &mut this.plugins.matter {
                    m.app = Some(app);
                }
                cx.notify();
            },
        ));
    }
    row
}

/// "Start pairing again", with what it does.
fn pair_again(restarting: bool, signed_in: bool, cx: &mut Context<Setup>) -> impl IntoElement {
    div()
        .flex()
        .flex_wrap()
        .items_center()
        .gap_3()
        .child(if restarting {
            status_chip(theme::primary(), text::PAIRING_AGAIN, true).into_any_element()
        } else {
            row_button(
                ("matter-pair-again", 0),
                text::PAIR_AGAIN,
                false,
                signed_in,
                cx,
                |this, cx| this.matter_pair_again(cx),
            )
            .into_any_element()
        })
        .child(
            div()
                .flex_1()
                .min_w(px(200.0))
                .text_size(px(13.0))
                .line_height(px(20.0))
                .text_color(theme::text_variant())
                .child(text::PAIR_AGAIN_DETAIL),
        )
}

fn full_plugin_row(
    index: usize,
    entry: &Entry,
    p: &PluginStep,
    narrow: bool,
    cx: &mut Context<Setup>,
) -> AnyElement {
    if !entry.protected_apple_tv()
        && entry.installed.is_some()
        && entry.installed == p.confirm_remove
    {
        let enabled = p.busy.is_none();
        return div()
            .flex()
            .flex_col()
            .gap_2()
            .child(notice_card(
                theme::warning(),
                format!("Remove {}?", entry.name()),
                text::removal_warning(entry.id()),
            ))
            .child(
                div()
                    .flex()
                    .flex_wrap()
                    .gap_2()
                    .child(row_button(
                        ("cancel-plugin-remove", index),
                        "Cancel",
                        false,
                        enabled,
                        cx,
                        |this, cx| {
                            this.plugins.confirm_remove = None;
                            cx.notify();
                        },
                    ))
                    .child(row_button(
                        ("confirm-plugin-remove", index),
                        "Remove and delete data",
                        false,
                        enabled,
                        cx,
                        move |this, cx| this.plugin_remove(index, true, cx),
                    )),
            )
            .into_any_element();
    }
    plugin_row(index, entry, None, p, narrow, cx).into_any_element()
}

/// One plugin: its name, version and state, what it does, and its buttons.
/// `suggested`: shown for a thing picked, with its role and what it does for it (element ids
/// apart from the full list's).
fn plugin_row(
    index: usize,
    entry: &Entry,
    suggested: Option<&Suggestion>,
    p: &PluginStep,
    narrow: bool,
    cx: &mut Context<Setup>,
) -> impl IntoElement {
    let busy = p.busy.as_ref();
    let advice = p
        .on_hub
        .as_ref()
        .map(|hub| hub.advice(entry))
        .unwrap_or_default();
    let key = index + if suggested.is_some() { 1000 } else { 0 };
    let line = text::row_line(entry);
    let incompatible = text::incompatible(entry);
    let this_one = busy.and_then(|b| match b {
        Busy::Installing(id) | Busy::Removing(id) if id == entry.id() => Some(b.clone()),
        _ => None,
    });
    let free_hand = busy.is_none();
    let mut buttons = div().flex().flex_wrap().gap_2().flex_none();
    let mut count = 0;
    if let Some(label) = text::install_button(entry) {
        count += 1;
        // an Advanced suggestion (AVA1) is never pressed by a casual glance
        let quiet = suggested.is_some_and(|s| s.role == devices::Role::Advanced);
        buttons = buttons.child(row_button(
            ("plugin-install", key),
            label,
            !quiet,
            free_hand && incompatible.is_none() && !advice.blocked,
            cx,
            move |this, cx| this.plugin_install(index, cx),
        ));
    }
    if entry.installed.is_some() && entry.id() == matter::MATTER_ID {
        count += 1;
        buttons = buttons.child(row_button(
            ("plugin-pair", key),
            "Show pairing code",
            text::install_button(entry).is_none(),
            free_hand,
            cx,
            move |this, cx| this.open_matter(None, cx),
        ));
    }
    if entry.device_setup().is_some() {
        let id = entry.id().to_owned();
        count += 1;
        buttons = buttons.child(row_button(
            ("plugin-device", key),
            text::SET_UP_DEVICE,
            text::install_button(entry).is_none(),
            free_hand,
            cx,
            move |this, cx| this.open_device(&id, cx),
        ));
    }
    // a suggested row is for setting things up; removing is on the full list
    if entry.installed.is_some() && suggested.is_none() && !entry.protected_apple_tv() {
        count += 1;
        buttons = buttons.child(row_button(
            ("plugin-remove", key),
            text::REMOVE,
            false,
            free_hand,
            cx,
            move |this, cx| this.plugin_remove(index, false, cx),
        ));
    }
    let mut text =
        div()
            .flex_1()
            .min_w(px(0.0))
            .flex()
            .flex_col()
            .gap(px(2.0))
            .child(div().font_weight(FontWeight::MEDIUM).child(
                if entry.id() == matter::MATTER_ID {
                    "Matter bridge".to_owned()
                } else {
                    entry.name().to_owned()
                },
            ))
            .child(
                div()
                    .text_size(px(13.0))
                    .text_color(theme::text_variant())
                    .child(line),
            );
    if !advice.label.is_empty() {
        let tint = match advice.label {
            "Likely to fit" => theme::live(),
            "Not enough space" => theme::error(),
            "Memory may be too low" => theme::warning(),
            _ => theme::text_variant(),
        };
        text = text.child(status_chip(tint, advice.label, false));
    }
    if p.show_usage && !advice.detail.is_empty() {
        text = text.child(
            div()
                .text_size(px(13.))
                .text_color(theme::text_variant())
                .child(advice.detail),
        );
    }
    if let Some(line) = suggested.and_then(|s| text::suggested_line(entry, s)) {
        text = text.child(div().text_size(px(13.0)).line_height(px(20.0)).child(line));
    } else if entry.id() != matter::MATTER_ID && !entry.description().is_empty() {
        text = text.child(
            div()
                .text_size(px(13.0))
                .line_height(px(20.0))
                .child(entry.description().to_owned()),
        );
    }
    if entry.id() == matter::MATTER_ID && entry.can_install() {
        text = text.child(div().text_size(px(13.0)).line_height(px(20.0)).child(
            "Installing Matter enables IPv6 on the Hub. Setup checks the bridge before pairing.",
        ));
    }
    if let Some(why) = incompatible {
        text = text.child(
            div()
                .text_size(px(13.0))
                .text_color(theme::error())
                .child(why),
        );
    }
    if let Some(running) = this_one {
        text = text.child(status_chip(
            theme::primary(),
            match running {
                Busy::Installing(_) => text::INSTALLING,
                _ => text::REMOVING,
            },
            true,
        ));
    }
    // beside the text while they leave it room; under it once they would squeeze it
    let under = count >= 3 || (narrow && count >= 1) || (p.show_usage && count >= 2);
    let card = div()
        .flex()
        .gap_4()
        .p(px(16.0))
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::card());
    let text = {
        use hng_desktop::icons::{device_icon, glyph, BLUE, GREEN};
        let (icon, color) = match entry.kind() {
            Some(Kind::Remote) => ("remote", 0xc4a5ff),
            Some(Kind::Device) => (device_icon(entry.name()), BLUE),
            None => ("box", GREEN),
        };
        div()
            .flex()
            .flex_1()
            .min_w_0()
            .gap_3()
            .child(
                div()
                    .size(px(42.))
                    .flex_none()
                    .flex()
                    .items_center()
                    .justify_center()
                    .rounded(px(12.))
                    .bg(theme::key())
                    .child(glyph(icon, color, 23.)),
            )
            .child(text)
    };
    if under {
        card.flex_col().gap_3().child(text).child(buttons)
    } else {
        card.items_start().child(text).child(buttons)
    }
}

/// A button on a plugin's row.
pub(crate) fn row_button(
    id: (&'static str, usize),
    label: impl Into<SharedString>,
    primary: bool,
    enabled: bool,
    cx: &mut Context<Setup>,
    on_press: impl Fn(&mut Setup, &mut Context<Setup>) + 'static,
) -> impl IntoElement {
    let label: SharedString = label.into();
    let button = div()
        .id(id)
        .role(Role::Button)
        .aria_label(label.clone())
        .px(px(18.0))
        .py(px(8.0))
        .rounded_full()
        .text_size(px(14.0))
        .font_weight(FontWeight::MEDIUM)
        .child(label);
    if !enabled {
        return button
            .bg(theme::key_raised())
            .text_color(theme::text_variant())
            .into_any_element();
    }
    let button = button
        .focus(crate::button_focus)
        .cursor_pointer()
        .on_click(cx.listener(move |this, _, _, cx| on_press(this, cx)));
    let button = if primary {
        button
            .bg(theme::primary())
            .text_color(theme::on_primary())
            .hover(|style| style.opacity(0.9))
    } else {
        button
            .bg(theme::key_raised())
            .hover(|style| style.bg(theme::primary_container()))
    };
    key_scroll::Action(id.into(), button).into_any_element()
}

/// Numbered steps in a card.
fn numbered_steps(steps: Vec<String>) -> impl IntoElement {
    let mut card = div()
        .flex()
        .flex_col()
        .gap_3()
        .p(px(16.0))
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::key());
    for (i, words) in steps.into_iter().enumerate() {
        card = card.child(
            div()
                .flex()
                .gap_3()
                .child(
                    div()
                        .flex_none()
                        .size(px(24.0))
                        .rounded_full()
                        .bg(theme::primary_container())
                        .flex()
                        .items_center()
                        .justify_center()
                        .text_size(px(13.0))
                        .font_weight(FontWeight::MEDIUM)
                        .child((i + 1).to_string()),
                )
                .child(
                    div()
                        .flex_1()
                        .min_w(px(0.0))
                        .line_height(px(22.0))
                        .child(words),
                ),
        );
    }
    card
}

/// The simulated Hub's plugins, in memory.
pub(crate) mod sim {
    use super::*;

    #[cfg(test)]
    pub static TEST_FLOW: StdMutex<()> = StdMutex::new(());

    struct SimHub {
        auth_enabled: bool,
        installed: Vec<plugins::Installed>,
        free: u64,
    }

    static HUB: StdMutex<SimHub> = StdMutex::new(SimHub {
        auth_enabled: true,
        installed: Vec::new(),
        free: 3_400_000,
    });

    fn hub() -> std::sync::MutexGuard<'static, SimHub> {
        HUB.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn reset(auth_enabled: bool) {
        let mut h = hub();
        h.auth_enabled = auth_enabled;
        h.installed = vec![plugins::Installed {
            id: "hello-plugin".to_owned(),
            name: "Hello plugin".to_owned(),
            version: "1.0.0".to_owned(),
            description: Some("An example that answers a test command.".to_owned()),
            enabled: true,
            running: true,
            compatible: true,
            device_definition: None,
            manifest: None,
        }];
        list_official();
        h.free = 3_400_000;
    }

    pub fn fill_flash() {
        hub().free = 1_900_000;
    }

    /// The official repository's plugins, as the simulated Hub's marketplace lists them: their
    /// names, and a short made-up manifest each (pairing and settings, enough for the screens).
    const OFFICIAL: &[(&str, &str, &str)] = &[
        (
            "ps5-remote",
            "PS5 Remote Play",
            r#"{"pairing":{"type":"pin_display","title":"Pair PlayStation 5","button_label":"Pair with PS5","instructions":"Open Settings › System › Remote Play › Link Device on the PS5, then press Pair with PS5.","prompt":"Enter the 8-digit PIN shown on PS5 Link Device:","pin_length":8},"device_definition":{"display_name":"PlayStation 5","config_fields":[{"key":"host","label":"PS5 IP Address / Hostname","placeholder":"192.168.1.80"},{"key":"account_id","label":"PSN Account ID"},{"key":"regist_key","label":"Registration Key (auto-filled by pairing, or manual)"},{"key":"idle_timeout_s","label":"Idle Session Timeout (seconds)","type":"number","default":300}],"default_commands":[{"name":"PowerOn","keyCode":"PLUGIN:ps5-remote:PowerOn"}]}}"#,
        ),
        (
            "ps5-wake",
            "PS5 BT Wake",
            r#"{"device_definition":{"display_name":"PlayStation (wake)","config_fields":[{"key":"host_mac","label":"PS5 Bluetooth MAC Address","placeholder":"AA:BB:CC:DD:EE:FF"},{"key":"controller_mac","label":"Controller MAC to Spoof","placeholder":"11:22:33:44:55:66"}],"default_commands":[{"name":"Wake","keyCode":"PLUGIN:ps5-wake:Wake"}]}}"#,
        ),
        (
            "ps5-ava",
            "PS5 (AVA1 / ps5upload)",
            r#"{"pairing":{"type":"pin_display","button_label":"Pair with PS5","pin_length":6},"device_definition":{"display_name":"PS5 (AVA1)","config_fields":[{"key":"host","label":"PS5 IP Address / Hostname"},{"key":"port","label":"AVA1 TCP Port","type":"number","default":9120}],"default_commands":[]}}"#,
        ),
        (
            "switch2-wake",
            "Nintendo Switch 2 BT Wake",
            r#"{"pairing":{"type":"listen","requires_host":false,"timeout_s":30,"title":"Find Switch 2","button_label":"Find Switch 2","instructions":"Put the Switch 2 to sleep, then press a button on its paired controller."},"device_definition":{"display_name":"Nintendo Switch 2","config_fields":[{"key":"switch_mac","label":"Switch 2 Bluetooth MAC Address"},{"key":"controller_mac","label":"Paired Controller MAC Address"},{"key":"controller_pid","label":"Controller Type"}],"default_commands":[{"name":"Wake","keyCode":"PLUGIN:switch2-wake:Wake"}]}}"#,
        ),
        (
            "apple-tv",
            "Apple TV (network)",
            include_str!("../assets/apple-tv-preview.json"),
        ),
        (
            "roku-ecp",
            "Roku ECP",
            r#"{"device_definition":{"display_name":"Roku","config_fields":[{"key":"ip_address","label":"Hostname / IP Address","placeholder":"192.168.1.50"},{"key":"port","label":"Port","type":"number","default":8060}],"default_commands":[]}}"#,
        ),
        (
            "android-tv",
            "Android TV / Google TV Remote",
            r#"{"pairing":{"type":"pin_display","title":"Pair Android TV","button_label":"Pair with TV","description":"Pairing is required for the Android TV / Google TV protocol.","prompt":"Enter the 6-character code shown on your TV screen:","pin_length":6},"device_definition":{"display_name":"Android TV","config_fields":[{"key":"host","label":"Hostname / IP Address","placeholder":"192.168.1.60"},{"key":"mac","label":"MAC Address (optional, for Wake-on-LAN)"}],"default_commands":[]}}"#,
        ),
        (
            "lg-webos",
            "LG webOS",
            r#"{"pairing":{"type":"confirm","timeout_s":45,"title":"Pair LG TV","button_label":"Pair with TV","description":"The TV asks whether to accept the Hub as a remote control.","instructions":"Turn the TV on, press Pair with TV, then choose Accept on the TV screen."},"device_definition":{"display_name":"LG TV","config_fields":[{"key":"host","label":"Hostname / IP Address","placeholder":"192.168.1.80"},{"key":"mac","label":"MAC Address (optional, for Wake-on-LAN)"}],"default_commands":[]}}"#,
        ),
        (
            "samsung-tv",
            "Samsung Tizen",
            r#"{"pairing":{"type":"confirm","timeout_s":45,"title":"Pair Samsung TV","button_label":"Pair with TV","instructions":"Turn the TV on, press Pair with TV, then choose Allow on the TV screen."},"device_definition":{"display_name":"Samsung TV","config_fields":[{"key":"host","label":"Hostname / IP Address"},{"key":"port","label":"Port","type":"number","default":8002}],"default_commands":[]}}"#,
        ),
        (
            "sony-bravia",
            "Sony Bravia",
            r#"{"device_definition":{"display_name":"Sony Bravia TV","config_fields":[{"key":"host","label":"Hostname / IP Address","placeholder":"192.168.1.90"},{"key":"psk","label":"Pre-Shared Key (TV: Network > IP control)","type":"password","placeholder":"0000"},{"key":"mac","label":"MAC Address (optional, for Wake-on-LAN)"}],"default_commands":[]}}"#,
        ),
        (
            "wol",
            "Wake-on-LAN",
            r#"{"pairing":{"type":"listen","requires_host":true,"timeout_s":5,"title":"Find the MAC address","button_label":"Find MAC","instructions":"Turn the device on (it must answer on the network), then press Find MAC."},"device_definition":{"display_name":"Wake-on-LAN device","config_fields":[{"key":"mac","label":"MAC Address","placeholder":"AA:BB:CC:DD:EE:FF"},{"key":"host","label":"Hostname / IP Address (optional, for Find MAC)"},{"key":"broadcast","label":"Broadcast Address (optional)"}],"default_commands":[]}}"#,
        ),
    ];

    static OFFICIAL_LISTED: std::sync::atomic::AtomicBool =
        std::sync::atomic::AtomicBool::new(true);

    pub fn official_listed() -> bool {
        OFFICIAL_LISTED.load(std::sync::atomic::Ordering::Relaxed)
    }

    pub fn list_official() {
        OFFICIAL_LISTED.store(true, std::sync::atomic::Ordering::Relaxed);
    }

    pub fn unlist_official() {
        OFFICIAL_LISTED.store(false, std::sync::atomic::Ordering::Relaxed);
    }

    pub(super) fn manifest(
        id: &str,
    ) -> (Option<pair::DeviceDefinition>, Option<plugins::Manifest>) {
        let Some((_, _, json)) = OFFICIAL.iter().find(|(i, _, _)| *i == id) else {
            return (None, None);
        };
        let parts: serde_json::Value =
            serde_json::from_str(json).expect("the simulated manifests parse");
        let part = |key: &str| parts.get(key).cloned().filter(|v| !v.is_null());
        let pairing =
            part("pairing").map(|v| serde_json::from_value(v).expect("a simulated pairing"));
        let definition = part("device_definition")
            .map(|v| serde_json::from_value(v).expect("a simulated device"));
        (
            definition,
            Some(plugins::Manifest {
                pairing,
                ..plugins::Manifest::default()
            }),
        )
    }

    /// The marketplace's offer for `id`.
    pub fn offer(id: &str) -> Option<Offer> {
        market().into_iter().find(|o| o.id == id)
    }

    /// The simulated plugins' answers to the pairing calls: a code is asked for, then taken;
    /// an accept or a listen is done at the second check.
    pub fn pair(id: &str, body: &str) -> pair::Answer {
        static CHECKS: StdMutex<u32> = StdMutex::new(0);
        let mut checks = CHECKS.lock().unwrap_or_else(|e| e.into_inner());
        let request: serde_json::Value = serde_json::from_str(body).unwrap_or_default();
        let action = request["action"].as_str().unwrap_or("");
        let kind = manifest(id)
            .1
            .and_then(|m| m.pairing)
            .map(|p| p.kind)
            .unwrap_or_default();
        let answer = match (kind, action) {
            (pair::PairKind::PinDisplay, "start") => r#"{"ok":true,"stage":"need_pin"}"#.to_owned(),
            (pair::PairKind::PinDisplay, "pin") if id == "apple-tv" => {
                if request["pin"] == "0420" {
                    r#"{"ok":true,"stage":"done","message":"Paired with Apple TV."}"#.to_owned()
                } else {
                    r#"{"ok":false,"stage":"error","message":"Incorrect preview PIN. Try 0420."}"#
                        .to_owned()
                }
            }
            (pair::PairKind::PinDisplay, _) => {
                r#"{"ok":true,"stage":"done","message":"Paired","config":{"regist_key":"made-up"}}"#
                    .to_owned()
            }
            (_, "start") => {
                *checks = 0;
                r#"{"ok":true,"stage":"listening","timeout_s":30}"#.to_owned()
            }
            _ => {
                *checks += 1;
                if *checks < 2 {
                    r#"{"ok":true,"stage":"waiting"}"#.to_owned()
                } else {
                    // locally administered addresses: made up, no device's
                    let config = match id {
                        "wol" => r#"{"mac":"02:00:00:12:34:56"}"#,
                        "switch2-wake" => {
                            r#"{"switch_mac":"02:00:00:aa:bb:01","controller_mac":"02:00:00:aa:bb:02","controller_pid":"2069"}"#
                        }
                        _ => "{}",
                    };
                    format!(r#"{{"ok":true,"stage":"done","config":{config}}}"#)
                }
            }
        };
        serde_json::from_str(&answer).expect("a simulated answer")
    }

    fn market() -> Vec<Offer> {
        let mut offers: Vec<Offer> = if official_listed() {
            OFFICIAL
                .iter()
                .map(|(id, name, _)| Offer {
                    id: (*id).to_owned(),
                    kind: plugins::Kind::Device,
                    name: (*name).to_owned(),
                    version: "1.0.0".to_owned(),
                    description: String::new(),
                    download_url: format!("https://example.invalid/{id}.tar.gz"),
                    sha256: "0".repeat(64),
                    compatible: true,
                    incompatible_reason: None,
                    unpacked_bytes: None,
                    pairing: None,
                    homepage: Some(format!(
                        "https://github.com/iranl/harmony-ng-plugins/tree/main/{id}"
                    )),
                    author: Some("Harmony-NG Community".to_owned()),
                    source: plugins::Source::Hub,
                })
                .collect()
        } else {
            Vec::new()
        };
        offers.insert(
            0,
            Offer {
                id: "hello-plugin".to_owned(),
                kind: plugins::Kind::Device,
                name: "Hello plugin".to_owned(),
                version: "1.1.0".to_owned(),
                description: "An example that answers a test command.".to_owned(),
                download_url: "https://example.invalid/hello-plugin.tar.gz".to_owned(),
                sha256: "0".repeat(64),
                compatible: true,
                incompatible_reason: None,
                unpacked_bytes: Some(40_000),
                pairing: None,
                homepage: None,
                author: None,
                source: plugins::Source::Hub,
            },
        );
        offers
    }

    pub fn lists() -> (OnHub, Vec<Entry>) {
        let h = hub();
        let on_hub = OnHub {
            resources: Default::default(),
            platform: Some("v4".to_owned()),
            bundled: vec![],
            ipv6_available: std::env::var("HNG_DEMO").as_deref() != Ok("plugins-no-ipv6"),
            plugins: h.installed.clone(),
            storage: Some(plugins::Storage {
                free_bytes: h.free,
                total_bytes: 8_000_000,
            }),
        };
        let entries = plugins::release_library(market(), &on_hub);
        (on_hub, entries)
    }

    /// As the Hub answers an anonymous `GET /api/auth/me`: `401` with its sign-in on.
    pub fn look(host: Host) -> Result<Looked, Stop> {
        let (status, body): (u16, &[u8]) = if hub().auth_enabled {
            (401, br#"{"ok":false,"error":"Authentication required"}"#)
        } else {
            (
                200,
                br#"{"ok":true,"auth_enabled":false,"authenticated":true,"username":"","role":"admin"}"#,
            )
        };
        let auth = plugins::api::read_auth(status, body)
            .map_err(|p| stop_for(&PluginError::Hub(p), Doing::Answer))?;
        let enabled = auth.auth_enabled;
        let read = (!enabled).then(|| {
            let (on_hub, entries) = lists();
            (Session::open(host.clone()), on_hub, entries)
        });
        Ok((host, auth, read))
    }

    pub fn sign_in(host: Host, turn_on: bool) -> Result<(Session, OnHub, Vec<Entry>), Stop> {
        if turn_on {
            hub().auth_enabled = true;
        }
        let session = sim_session(host);
        let (on_hub, entries) = lists();
        Ok((session, on_hub, entries))
    }

    /// A signed-in session for the simulated Hub: never sent anywhere.
    fn sim_session(host: Host) -> Session {
        Session::simulated(host)
    }

    pub fn install(offer: &Offer) -> Result<(OnHub, Vec<Entry>), Stop> {
        {
            let mut h = hub();
            h.installed.retain(|p| p.id != offer.id);
            let (device_definition, mut manifest) = manifest(&offer.id);
            // the archive's manifest says where it is published, as the catalog does
            if let Some(m) = &mut manifest {
                m.homepage = offer.homepage.clone();
                m.author = offer.author.clone();
            }
            h.installed.push(plugins::Installed {
                id: offer.id.clone(),
                name: offer.name.clone(),
                version: offer.version.clone(),
                description: Some(offer.description.clone()),
                enabled: true,
                running: true,
                compatible: true,
                device_definition,
                manifest,
            });
            h.free = h.free.saturating_sub(offer.unpacked_bytes.unwrap_or(0));
        }
        Ok(lists())
    }

    /// Another plugin under the official apple-tv's id: our apple-tv-companion, as on the Theatre
    /// Hub (version 0.2.0, published elsewhere).
    pub fn install_other_apple_tv() {
        let (device_definition, manifest) = manifest("apple-tv");
        hub().installed.push(plugins::Installed {
            id: "apple-tv".to_owned(),
            name: "Apple TV Companion".to_owned(),
            version: "0.2.0".to_owned(),
            description: Some(
                "Controls an Apple TV over the Companion protocol, as Watch Apple TV uses it."
                    .to_owned(),
            ),
            enabled: true,
            running: true,
            compatible: true,
            device_definition,
            manifest: manifest.map(|m| plugins::Manifest {
                homepage: Some("https://github.com/avias8/apple-tv-companion".to_owned()),
                author: Some("harmony-ng contributors".to_owned()),
                ..m
            }),
        });
    }

    /// How the simulated Matter bridge behaves.
    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    pub enum Bridge {
        /// In no home; joins one after a few checks, as if the user paired it.
        PairsLater,
        /// Joins a home at the first check.
        PairsSoon,
        /// Stays in no home.
        Waits,
        /// This computer has no SSH to the Hub.
        NoSsh,
        NoIpv6,
        Offline,
    }

    static BRIDGE: StdMutex<(Bridge, u32)> = StdMutex::new((Bridge::PairsLater, 0));

    pub fn bridge_setup(how: Bridge) {
        *BRIDGE.lock().unwrap_or_else(|e| e.into_inner()) = (how, 0);
    }

    /// The simulated bridge's answer to a Matter command. Its codes are made up.
    pub fn bridge(command: &str) -> Option<matter::Pairing> {
        let mut b = BRIDGE.lock().unwrap_or_else(|e| e.into_inner());
        let checks = b.1;
        let homes = match b.0 {
            Bridge::NoSsh => return None,
            Bridge::NoIpv6 => return Some(matter::pairing("bridge: no-ipv6")),
            Bridge::Offline => return Some(matter::pairing("bridge: offline")),
            Bridge::Waits => 0,
            Bridge::PairsSoon => u32::from(checks > 0) * 2,
            Bridge::PairsLater => u32::from(checks > 20) * 2,
        };
        b.1 += 1;
        let codes = if command == matter::PAIRING_COMMAND {
            "Manual pairing code: 34970112332\nQR code text:        MT:Y.K9042C00KA0648G00\n"
        } else {
            ""
        };
        Some(matter::pairing(&format!("{codes}homes: {homes}\n")))
    }

    pub fn remove(id: &str) -> Result<(OnHub, Vec<Entry>), Stop> {
        hub().installed.retain(|p| p.id != id);
        Ok(lists())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn setup_rechecks_storage_and_keeps_ram_advisory() {
        let offer = plugins::built_in()
            .into_iter()
            .find(|o| o.id == "apple-tv")
            .unwrap();
        let need = offer.unpacked_bytes.unwrap() + plugins::RESERVE;
        let mut hub = OnHub::inventory(&serde_json::json!({
            "platform":"v4","plugins":[],"mem_total_kb":30000,"mem_available_kb":0,
            "storage":{"total_bytes":8_000_000,"free_bytes":need}
        }))
        .unwrap();
        assert!(check_install(&hub, &offer, None).is_ok());
        hub.storage.as_mut().unwrap().free_bytes -= 1;
        assert!(check_install(&hub, &offer, None).is_err());
        hub.storage = None;
        assert!(check_install(&hub, &offer, None).is_ok());
        let mut changed = offer;
        changed.sha256 = "0".repeat(64);
        assert!(check_install(&hub, &changed, None).is_err());
    }

    #[test]
    fn setup_rechecks_update_capacity_without_loosening_apple_tv_identity() {
        let offer = plugins::built_in()
            .into_iter()
            .find(|o| o.id == "apple-tv")
            .unwrap();
        let mut raw = serde_json::json!({
            "platform":"v4", "plugins":[{"id":"apple-tv","name":"Apple TV","version":"1.0.1",
                "size_bytes":64000,"enabled":true,"running":true,
                "manifest":{"fork_source":true,"homepage":offer.homepage}}],
            "storage":{"total_bytes":8_000_000,"free_bytes":plugins::RESERVE+4096,
                       "reserve_bytes":plugins::RESERVE,"reuse_unchanged":true}
        });
        let mut hub = OnHub::inventory(&raw).unwrap();
        assert!(check_install(&hub, &offer, hub.plugins.first()).is_ok());
        assert!(check_install(&hub, &offer, None).is_err());
        hub.storage.as_mut().unwrap().free_bytes = plugins::RESERVE;
        assert!(check_install(&hub, &offer, hub.plugins.first()).is_err());
        raw["plugins"][0]["manifest"]["fork_source"] = false.into();
        let private = OnHub::inventory(&raw).unwrap();
        assert!(check_install(&private, &offer, private.plugins.first()).is_err());
    }

    #[test]
    fn release_rows_and_clicks_ignore_previews_and_keep_community_plugins() {
        let hub: OnHub = serde_json::from_value(serde_json::json!({
            "platform":"v4","ipv6_available":true,"plugins":[]
        }))
        .unwrap();
        let market = serde_json::json!({"marketplace":[
            {"id":"apple-tv", "name":"Apple TV", "platform":"v4","compatible":true,
             "repository":plugins::api::PREVIEW_CATALOG,"version":"1.1.1","unpacked_bytes":58626,
             "homepage":"https://github.com/avias8/harmony-ng-plugins/tree/main/apple-tv",
             "download_url":"https://github.com/avias8/harmony-ng-plugins/releases/download/apple-tv-v1.1.1/apple-tv-plugin.tar.gz","sha256":"a".repeat(64)},
            {"id":"harmony-matter","name":"Matter","platform":"v4","compatible":true,
             "repository":plugins::api::PREVIEW_CATALOG,"version":"0.3.2","unpacked_bytes":1200000,
             "homepage":"https://github.com/avias8/harmony-matter",
             "download_url":"https://github.com/avias8/harmony-matter/releases/download/v0.3.2/harmony-matter.tar.gz","sha256":"b".repeat(64)},
            {"id":"roku-ecp","name":"Roku","version":"1.0.0","compatible":true,
             "download_url":"https://example.invalid/roku.tar.gz","sha256":"c".repeat(64)}
        ]});
        let offers = plugins::api::read_marketplace(200, market.to_string().as_bytes()).unwrap();
        assert_eq!(offers.len(), 3);
        let rows = plugins::release_library(offers.clone(), &hub);
        let preview = plugins::library(plugins::built_in(), offers.clone(), &hub);
        for (id, pin, newer) in [
            ("apple-tv", "1.1.0", "1.1.1"),
            (matter::MATTER_ID, "0.3.1", "0.3.2"),
        ] {
            let row = rows.iter().find(|e| e.id() == id).unwrap();
            let pinned = row.offer.as_ref().unwrap();
            assert_eq!(pinned.version, pin);
            assert!(install_allowed(&hub, pinned, None));
            // The same fixture really would have been promoted by the old path.
            let promoted = preview
                .iter()
                .find(|e| e.id() == id)
                .unwrap()
                .offer
                .as_ref()
                .unwrap();
            assert_eq!(promoted.version, newer);
            assert!(!install_allowed(&hub, promoted, None));
            let mut tampered = pinned.clone();
            tampered.sha256 = "0".repeat(64);
            assert!(!install_allowed(&hub, &tampered, None));
            let mut newer_hub = hub.clone();
            newer_hub.plugins.push(
                serde_json::from_value(serde_json::json!({
                    "id":id,"name":id,"version":newer,"manifest":{"homepage":promoted.homepage}
                }))
                .unwrap(),
            );
            assert!(!install_allowed(
                &newer_hub,
                pinned,
                newer_hub.plugins.first()
            ));
        }
        let roku = rows.iter().find(|e| e.id() == "roku-ecp").unwrap();
        assert!(install_allowed(&hub, roku.offer.as_ref().unwrap(), None));
    }

    #[test]
    fn stale_or_private_apple_tv_cannot_pass_the_pre_write_check() {
        let offer = plugins::built_in()
            .into_iter()
            .find(|o| o.id == "apple-tv")
            .unwrap();
        let mut hub:OnHub=serde_json::from_value(serde_json::json!({
            "platform":"v4","plugins":[{"id":"apple-tv","name":"Apple TV","version":"1.0.1",
            "enabled":true,"running":true,"manifest":{"homepage":offer.homepage,"author":offer.author}}]
        })).unwrap();
        let selected = hub.plugins[0].clone();
        assert!(unchanged(&hub, "apple-tv", Some(&selected)));
        assert!(install_allowed(&hub, &offer, Some(&selected)));
        assert!(!install_allowed(&hub, &offer, None));
        for source in [
            None,
            Some("https://github.com/avias8/apple-tv-companion"),
            Some("https://github.com/iranl/harmony-ng-plugins/tree/main/another-app"),
        ] {
            hub.plugins[0].manifest.as_mut().unwrap().homepage = source.map(String::from);
            assert!(!unchanged(&hub, "apple-tv", Some(&selected)));
            assert!(!unchanged(&hub, "apple-tv", hub.plugins.first()));
            assert!(!install_allowed(&hub, &offer, hub.plugins.first()));
        }
        hub.plugins.clear();
        assert!(!unchanged(&hub, "apple-tv", Some(&selected)));
        hub.plugins.extend([selected.clone(), selected.clone()]);
        assert!(!unchanged(&hub, "apple-tv", Some(&selected)));
    }

    #[test]
    fn removal_explains_data_loss_before_confirmation() {
        assert!(text::removal_warning("apple-tv").contains("pairing data"));
        assert!(text::removal_warning(matter::MATTER_ID).contains("home connections"));
        assert!(text::removal_warning(plugins::PS3_BD_REMOTE_ID).contains("Bluetooth pairings"));
        assert!(text::removed("Apple TV").contains("pairing again"));
    }

    #[test]
    fn the_simulated_hub_installs_and_removes() {
        let _guard = sim::TEST_FLOW.lock().unwrap_or_else(|e| e.into_inner());
        sim::reset(true);
        let offer = plugins::built_in().remove(0);
        let (before, _) = sim::lists();
        let (_, entries) = sim::install(&offer).unwrap();
        assert_eq!(entries[0].state(), State::Current);
        assert!(installed_bridge(&entries));
        let (mut installed, _) = sim::lists();
        assert!(verify_install(&offer, &installed, &before).is_ok());
        installed
            .plugins
            .iter_mut()
            .find(|p| p.id == offer.id)
            .unwrap()
            .version = "0.1.0".into();
        assert!(verify_install(&offer, &installed, &before).is_err());
        let (_, entries) = sim::remove(&offer.id).unwrap();
        assert_eq!(entries[0].state(), State::Available);
        assert!(!installed_bridge(&entries));
        // the look at a Hub, in one test with the rest: the simulated Hub is shared
        let host = Host::parse("192.168.1.50").unwrap();
        let (_, auth, read) = sim::look(host.clone()).unwrap();
        assert!(
            auth.auth_enabled && !auth.authenticated,
            "the sign-in form, not Signed out"
        );
        assert!(read.is_none());
        sim::reset(false);
        let (_, auth, read) = sim::look(host).unwrap();
        assert!(!auth.auth_enabled && read.is_some());
        sim::reset(true);
        // the simulated bridge
        sim::bridge_setup(sim::Bridge::PairsSoon);
        let first = sim::bridge(matter::PAIRING_COMMAND).unwrap();
        assert_eq!(first.manual.as_deref(), Some("3497-011-2332"));
        assert!(first.qr.as_deref().and_then(matter::qr).is_some());
        let now = sim::bridge(matter::HOMES_COMMAND).unwrap();
        assert_eq!(matter::status(first.homes, now.homes), Status::JustPaired);
        sim::bridge_setup(sim::Bridge::NoSsh);
        assert!(sim::bridge(matter::PAIRING_COMMAND).is_none());
        // the official plugins: each simulated manifest parses into a device
        for offer in plugins::built_in().into_iter().skip(1).chain(
            [
                "ps5-remote",
                "ps5-wake",
                "ps5-ava",
                "switch2-wake",
                "apple-tv",
                "roku-ecp",
                "android-tv",
                "lg-webos",
                "samsung-tv",
                "sony-bravia",
                "wol",
            ]
            .into_iter()
            .filter_map(sim::offer),
        ) {
            let (on_hub, _) = sim::install(&offer).unwrap();
            let installed = on_hub.plugins.iter().find(|i| i.id == offer.id).unwrap();
            assert!(installed.device_definition.is_some(), "{}", offer.id);
        }
        sim::reset(true);
    }

    #[test]
    fn apple_tv_install_requires_a_running_device_with_a_four_digit_prompt() {
        let offer = plugins::built_in()
            .into_iter()
            .find(|o| o.id == "apple-tv")
            .unwrap();
        let (def, mut manifest) = sim::manifest("apple-tv");
        manifest.as_mut().unwrap().homepage = offer.homepage.clone();
        let mut hub: OnHub = serde_json::from_value(serde_json::json!({"platform":"v4","plugins":[{
            "id":"apple-tv","name":"Apple TV","version":offer.version,"enabled":true,"running":true
        }]}))
        .unwrap();
        hub.plugins[0].manifest = manifest;
        hub.plugins[0].device_definition = def;
        let before = OnHub::inventory(&serde_json::json!({"plugins":[]})).unwrap();
        assert!(verify_install(&offer, &hub, &before).is_ok());
        hub.plugins[0].running = false;
        assert!(verify_install(&offer, &hub, &before).is_err());
        hub.plugins[0].running = true;
        hub.plugins[0].manifest.as_mut().unwrap().kind = Kind::Remote;
        assert!(verify_install(&offer, &hub, &before).is_err());
        hub.plugins[0].manifest.as_mut().unwrap().kind = Kind::Device;
        hub.plugins[0].manifest.as_mut().unwrap().pairing = None;
        assert!(verify_install(&offer, &hub, &before).is_err());
    }

    #[test]
    fn apple_tv_preview_pairs_and_saves_real_commands_without_a_pin_in_the_device() {
        let (def, manifest) = sim::manifest("apple-tv");
        let def = def.unwrap();
        let spec = manifest.unwrap().pairing.unwrap();
        let host = "192.0.2.42";
        let target = pair::AppleTvTarget::parse(host, "49153").unwrap();
        let start = target.request(&spec, None);
        assert_eq!(
            pair::next(
                spec.kind,
                &sim::pair("apple-tv", &start.body.unwrap()),
                false
            ),
            pair::Next::EnterCode
        );
        for (code, expected) in [("1234", false), ("0420", true)] {
            let call = target.request(&spec, Some(code));
            assert_eq!(
                matches!(
                    pair::next(spec.kind, &sim::pair("apple-tv", &call.body.unwrap()), true),
                    pair::Next::Done(_)
                ),
                expected
            );
        }
        let cfg = def.config(&[
            ("host".to_owned(), host.to_owned()),
            ("port".into(), "49153".into()),
        ]);
        assert_eq!(cfg["port"], 49153);
        let body = pair::save_device("apple-tv", &def, "Apple TV", &cfg)
            .body
            .unwrap();
        assert!(body.contains(host) && body.contains("AppSwitcher"));
        assert!(!body.contains("0420"));
        assert_eq!(def.default_commands.len(), 41);
    }

    #[test]
    fn the_simulated_plugins_pair_each_way() {
        use pair::{Next, PairKind};
        let step = |id: &str, body: &str, kind: PairKind, code: bool| {
            pair::next(kind, &sim::pair(id, body), code)
        };
        // a code the TV shows
        assert_eq!(
            step(
                "android-tv",
                r#"{"action":"start"}"#,
                PairKind::PinDisplay,
                false
            ),
            Next::EnterCode
        );
        assert!(matches!(
            step(
                "android-tv",
                r#"{"action":"pin"}"#,
                PairKind::PinDisplay,
                true
            ),
            Next::Done(_)
        ));
        // an accept on the TV, then a listen that finds a MAC: done at the second check
        for (id, kind) in [("lg-webos", PairKind::Confirm), ("wol", PairKind::Listen)] {
            assert_eq!(step(id, r#"{"action":"start"}"#, kind, false), Next::Wait);
            assert_eq!(step(id, r#"{"action":"status"}"#, kind, false), Next::Wait);
            match step(id, r#"{"action":"status"}"#, kind, false) {
                Next::Done(config) if id == "wol" => assert!(config.contains_key("mac")),
                Next::Done(_) => {}
                other => panic!("{id}: {other:?}"),
            }
        }
        // every simulated plugin's manifest parses, and each defines a device
        for id in [
            "ps5-remote",
            "ps5-wake",
            "ps5-ava",
            "switch2-wake",
            "apple-tv",
            "roku-ecp",
            "android-tv",
            "lg-webos",
            "samsung-tv",
            "sony-bravia",
            "wol",
        ] {
            assert!(sim::offer(id).is_some(), "{id}");
        }
    }

    #[test]
    fn matter_precedes_device_plugins_without_changing_row_indices() {
        const { assert!(MATTER_STEP < DEVICE_STEP && DEVICE_STEP < DONE) };
        assert_eq!(optional_target(true, false), MATTER_STEP);
        assert_eq!(optional_target(true, true), DEVICE_STEP);
        assert_eq!(optional_target(false, false), DEVICE_STEP);
        assert_eq!(optional_target(false, true), DONE);
        let entries: Vec<Entry> = plugins::built_in()
            .into_iter()
            .map(|offer| Entry {
                offer: Some(offer),
                installed: None,
            })
            .collect();
        assert!(entries.iter().any(|e| e.id() == matter::MATTER_ID));
        assert!(!device_choices().any(|t| t == Thing::SmartHome));
        assert!(plugin_entries(&entries, Kind::Device).any(|(_, e)| e.id() == "apple-tv"));
        for (i, entry) in plugin_entries(&entries, Kind::Device) {
            assert_ne!(entry.id(), matter::MATTER_ID);
            assert_eq!(entries[i].id(), entry.id());
        }
    }

    #[test]
    fn input_and_device_rows_keep_their_actions_and_original_indices() {
        use serde_json::json;
        let hub: OnHub = serde_json::from_value(json!({"plugins":[
            {"id":"ps3-bd-remote","name":"PS3 Blu-ray remote","version":"1",
             "manifest":{"kind":"remote"},"device_definition":{}},
            {"id":"roku-ecp","name":"Roku","version":"1","device_definition":{}},
            {"id":"dial","name":"Dial","version":"1","manifest":{"kind":"remote"}}
        ]}))
        .unwrap();
        let mut input = sim::offer("hello-plugin").unwrap();
        input.kind = Kind::Remote;
        input.id = "handset".into();
        let mut update = input.clone();
        update.id = "ps3-bd-remote".into();
        let entries = plugins::library(plugins::built_in(), vec![input, update], &hub);
        let rows = |kind| {
            plugin_entries(&entries, kind)
                .map(|(i, entry)| (i, entry.id()))
                .collect::<Vec<_>>()
        };
        assert_eq!(rows(Kind::Device), [(1, "apple-tv"), (4, "roku-ecp")]);
        assert_eq!(
            rows(Kind::Remote),
            [(2, "handset"), (3, "ps3-bd-remote"), (5, "dial")]
        );
        assert_eq!(text::install_button(&entries[2]), Some(text::INSTALL));
        assert_eq!(text::install_button(&entries[3]), Some(text::UPDATE));
        assert_eq!(entries[5].state(), State::InstalledOnly);
        assert!(entries[4].device_setup().is_some());
        assert!(plugin_entries(&entries, Kind::Remote).all(|(_, e)| e.device_setup().is_none()));
    }

    #[test]
    fn no_remote_download_is_advertised_without_a_catalog_offer() {
        let hub: OnHub = serde_json::from_str(r#"{"plugins":[]}"#).unwrap();
        let entries = plugins::library(plugins::built_in(), vec![], &hub);
        assert!(plugin_entries(&entries, Kind::Remote).next().is_none());
        assert!(text::remote_plugins(true)
            .detail
            .contains("without a plugin"));
    }

    #[test]
    fn retry_needs_the_last_saved_pairing_to_be_gone() {
        let mut m = MatterScreen::new(None);
        let codes = "Manual pairing code: 34970112332
QR code text: MT:Y.K9042C00KA0648G00";
        for count in [2, 1, 0, 1] {
            m.read_bridge(Some(matter::pairing(&format!("{codes}\nhomes: {count}"))));
            assert_eq!(m.show_codes(), count == 0);
            assert_eq!(m.manual.is_some() && m.qr.is_some(), count == 0);
        }
    }

    #[test]
    fn matter_shortcut_needs_a_ready_unpaired_bridge() {
        let mut m = MatterScreen::new(Some(Instant::now()));
        assert_eq!(m.app, Some(HomeApp::Apple));
        let payload = "Manual pairing code: 34970112332\nQR code text: MT:Y.K9042C00KA0648G00";
        m.read_bridge(Some(matter::pairing(&format!("{payload}\nhomes: 0"))));
        assert!(m.show_codes() && m.qr.is_some() && m.manual.is_some());
        m.homes_now = Some(2);
        assert!(!m.show_codes());
        for tail in ["homes: 2", "unknown", "bridge: offline", "bridge: no-ipv6"] {
            m.read_bridge(Some(matter::pairing(&format!("{payload}\n{tail}"))));
            assert!(!m.show_codes() && m.qr.is_none() && m.manual.is_none());
        }
        m.read_bridge(None);
        assert!(!m.show_codes());
    }

    #[test]
    fn matter_manual_fallback_is_hidden_on_restart_and_timeout() {
        let mut m = MatterScreen::new(None);
        m.read_bridge(Some(matter::pairing(
            "Manual pairing code: 34970112332\nhomes: 0",
        )));
        assert!(m.show_codes() && m.qr.is_none());
        m.restarting = true;
        assert!(!m.show_codes());
        m.restarting = false;
        m.started = Instant::now().checked_sub(PAIRING_WINDOW);
        assert!(!m.show_codes());
    }

    #[test]
    fn the_matter_window_counts_down_from_a_known_start() {
        let mut m = MatterScreen::new(Some(Instant::now()));
        assert_eq!(m.minutes_left(), Some(15));
        m.started = Instant::now().checked_sub(Duration::from_secs(14 * 60 + 1));
        assert_eq!(m.minutes_left(), Some(1));
        m.started = Instant::now().checked_sub(Duration::from_secs(16 * 60));
        assert_eq!(m.minutes_left(), Some(0));
        m.started = None;
        assert_eq!(m.minutes_left(), None);
    }
}
