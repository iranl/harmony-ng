//! The Windows account step is shared by install, Matter, plugins and remotes.
//! The wizard can pass a validated session to its own next step. Independent
//! management flows always select a Hub again. Simulations never read a vault.
use super::*;
use crate::install::Stop;
use hng_core::hub::{
    account::{self, App as ClientApp, Attempt as Fence, DeviceGrant, Mode, Profile},
    discover::FoundHub,
    plugins::{self as service, Auth, Entry, OnHub, Session},
    remotes::{self as radio, Remotes},
};
use hng_core::net::Host;
use hng_desktop::account_form::{self as ui, Choice, Form, Selection, SignIn, Submission};
use zeroize::Zeroizing;

const CLIENT: ClientApp = ClientApp::Setup;

#[derive(Default)]
pub(super) struct AccountsPage {
    pub first: bool,
    pub manage: bool,
    /// Session carried during this journey only. Never match merely by address.
    active: Option<Session>,
    saved: Vec<Profile>,
    forget: Option<Profile>,
    others: Vec<DeviceGrant>,
    revoke: Option<DeviceGrant>,
    device_error: Option<&'static str>,
    status: Option<&'static str>,
    guide: ClientGuide,
}

#[derive(Clone, Copy, Default, PartialEq, Eq)]
enum ClientGuide {
    #[default]
    Phone,
    Watch,
    Television,
    VisionPro,
}

impl ClientGuide {
    fn instructions(self) -> &'static str {
        match self {
            Self::Phone => "Choose this Hub in Harmony-NG on the same network. Check the address, select the matching password and confirm sign-in on your iPhone or iPad.",
            Self::Watch => "On the standalone Harmony-NG Watch app, enter this Hub’s address on trusted Wi-Fi. Tap AutoFill or type your account. Check the Hub, then sign in once or remember it.",
            Self::Television => "In Harmony-NG on Apple TV, select this Hub and choose AutoFill with iPhone or the Password field. Confirm on the TV. Anyone using that TV can use a remembered account.",
            Self::VisionPro => "In Harmony-NG on Apple Vision Pro, select this Hub on your local network, use AutoFill or type your account, and sign in once or remember it.",
        }
    }
}

fn describe_grant(device: &DeviceGrant) -> String {
    let reference = device.reference();
    if let Some(time) = device
        .created_at()
        .and_then(|s| chrono::DateTime::from_timestamp(s, 0))
    {
        let local = time.with_timezone(&chrono::Local);
        format!(
            "{} · {} · {}",
            device.name,
            local.format("%Y-%m-%d %H:%M:%S"),
            reference
        )
    } else {
        format!("{} · {}", device.name, reference)
    }
}
impl AccountsPage {
    pub fn open(&self) -> bool {
        self.manage || self.first
    }
}

fn stopped(err: account::Error) -> Stop {
    Stop::new("Check Hub access", err.message())
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Page {
    Account,
    Plugins { matter: bool },
    Remotes,
}

enum View {
    Connected(Vec<DeviceGrant>, Option<&'static str>),
    Plugins(OnHub, Vec<Entry>, Option<Vec<String>>),
    Remotes(Remotes),
}
struct Connected {
    session: Session,
    view: Result<View, Stop>,
}

fn content(
    backend: Backend,
    page: Page,
    session: Session,
    nearby: &[FoundHub],
    history: &account::ram::Confirmed,
) -> Connected {
    let simulated = backend == Backend::Simulated;
    let view = (|| {
        if !simulated {
            if let Some(access) = session.access() {
                if let Err(error) = account::desktop(CLIENT).setup_ram(access, nearby, history) {
                    session.invalidate();
                    return Err(stopped(error));
                }
            }
        }
        Ok(match page {
            Page::Account => {
                let (devices,issue)=match session.access(){
                Some(a) if a.target().identified()=> match account::desktop(CLIENT).other_devices(a){
                    Ok(d)=>(d,None),
                    Err(_)=>(vec![],Some("Couldn’t check other app sessions. Check the connection or update your Hub.")),
                },
                _=>(vec![],Some("Device management needs a verified Hub identity and compatible firmware.")),
            };
                View::Connected(devices, issue)
            }
            Page::Plugins { matter } => {
                let (hub, entries) = if simulated {
                    plugins::sim::lists()
                } else {
                    plugins::lists(&session)?
                };
                let names = if matter {
                    plugins::activities_for_review(backend, &session)
                } else {
                    None
                };
                View::Plugins(hub, entries, names)
            }
            Page::Remotes => {
                let list = if simulated {
                    remotes::sim::remotes()
                } else {
                    radio::list(&session).map_err(|e| remotes::stop_for(&e, "list its remotes"))?
                };
                View::Remotes(list)
            }
        })
    })();
    Connected { session, view }
}

fn same_journey(known: &Session, selection: &Selection) -> bool {
    !known.expired()
        && known.access().is_some_and(|a| {
            a.target().identified() && Some(a.target()) == selection.target.as_ref()
        })
}

struct Opened {
    host: Host,
    auth: Auth,
    selection: Selection,
    read: Option<Connected>,
}
struct OpenTarget<'a> {
    address: &'a str,
    expected: Option<hng_core::hub::unit_id::UnitId>,
    found: Option<&'a FoundHub>,
}
fn open(
    backend: Backend,
    page: Page,
    target: OpenTarget<'_>,
    history: &account::ram::Confirmed,
    known: Option<Session>,
    attempt: &Fence,
) -> Result<Opened, Stop> {
    let OpenTarget {
        address,
        expected,
        found,
    } = target;
    let parsed = install::host_at(address)?;
    let (host, mut selection, auth) = if backend == Backend::Simulated {
        let auth = if page == Page::Remotes {
            remotes::sim::auth()
        } else {
            plugins::sim::look(parsed.clone())?.1
        };
        (parsed.clone(), preview(&parsed), auth)
    } else {
        let selection = Selection::local(CLIENT, parsed.as_str(), found).map_err(stopped)?;
        let target = selection
            .target
            .as_ref()
            .ok_or_else(|| stopped(account::Error::Address))?;
        if expected.is_some_and(|unit| !unit.matches_account(target)) {
            return Err(Stop::new("Waiting for the same Hub",
                "The installed Hub hasn’t confirmed its identity on Wi-Fi yet. Check its address and retry. Setup has not sent a password or token."));
        }
        let host = install::host_at(&target.ip().to_string())?;
        let auth = service::auth(&host).map_err(|e| plugins::stop_for(&e, text::Doing::Answer))?;
        (host, selection, auth)
    };
    if !attempt.active() {
        return Err(stopped(account::Error::Cancelled));
    }
    let session = if auth.auth_enabled {
        match known.filter(|s| {
            same_journey(s, &selection)
                || (backend == Backend::Simulated && s.host == host && s.signed_in())
        }) {
            Some(s) => Some(s),
            None => selection
                .restore(CLIENT, attempt)
                .map_err(stopped)?
                .map(Session::account),
        }
    } else if page == Page::Remotes {
        Some(Session::open(host.clone()))
    } else {
        None
    };
    let read = session.map(|s| {
        content(
            backend,
            page,
            s,
            found.map(std::slice::from_ref).unwrap_or_default(),
            history,
        )
    });
    Ok(Opened {
        host,
        selection,
        auth,
        read,
    })
}

pub fn preview(host: &Host) -> Selection {
    Selection::preview(format!("http://{}:8089", host.for_url()))
}

/// The two credential sources have separate storage and distinct requests.
enum EntryPoint {
    Existing(Submission),
    First {
        target: Option<account::Target>,
        username: String,
        password: Zeroizing<String>,
        confirm: Zeroizing<String>,
        mode: Mode,
    },
}

impl EntryPoint {
    fn connect(&self, backend: Backend, host: Host, attempt: &Fence) -> Result<Session, Stop> {
        if !attempt.active() {
            return Err(stopped(account::Error::Cancelled));
        }
        if backend == Backend::Simulated {
            return plugins::sim::sign_in(host, matches!(self, Self::First { .. })).map(|r| r.0);
        }
        let target = match self {
            Self::Existing(form) => &form.target,
            Self::First { target, .. } => target,
        }
        .as_ref()
        .ok_or_else(|| stopped(account::Error::Address))?;
        if host.as_str() != target.ip().to_string() {
            return Err(stopped(account::Error::Changed));
        }
        match self {
            Self::Existing(form) => form.authenticate(CLIENT),
            Self::First {
                username,
                password,
                confirm,
                mode,
                ..
            } => account::desktop(CLIENT)
                .create_admin(target, username, password, confirm, *mode, attempt),
        }
        .map(Session::account)
        .map_err(stopped)
    }
}

impl SignIn for Setup {
    fn form(&mut self) -> &mut Form {
        &mut self.login
    }
    fn authenticate(&mut self, choice: Choice, cx: &mut Context<Self>) {
        if self.is_account_busy() || self.step != flows::WORK || !self.show_login() {
            return;
        }
        match self.login.take(choice, cx) {
            Ok(submit) => self.submit_account(EntryPoint::Existing(submit), cx),
            Err(message) => {
                self.account_error(Stop::new("Check your sign-in", message));
                cx.notify();
            }
        }
    }
}

impl Setup {
    fn page(&self) -> Page {
        if self.flow == Some(Flow::Remotes) {
            Page::Remotes
        } else if self.accounts.open() {
            Page::Account
        } else {
            Page::Plugins {
                matter: self.plugins.matter_direct,
            }
        }
    }
    fn is_account_busy(&self) -> bool {
        if self.page() == Page::Remotes {
            self.remotes.busy.is_some()
        } else {
            self.plugins.busy.is_some()
        }
    }
    fn account_error(&mut self, e: Stop) {
        if self.page() == Page::Remotes {
            self.remotes.problem = Some(e)
        } else {
            self.plugins.problem = Some(e)
        }
    }
    pub fn show_login(&self) -> bool {
        match self.flow {
            Some(Flow::Remotes) => {
                self.remotes.auth.as_ref().is_some_and(|a| a.auth_enabled)
                    && self.remotes.session.is_none()
            }
            Some(Flow::Plugins) => {
                self.plugins.auth.as_ref().is_some_and(|a| a.auth_enabled)
                    && self.plugins.session.is_none()
            }
            _ => false,
        }
    }
    pub fn take_journey(&mut self) -> Option<Session> {
        self.accounts.active.take()
    }
    pub fn resume_journey(&mut self, grant: Option<Session>) {
        self.accounts.active = grant
    }
    pub fn leave_form(&mut self, cx: &mut Context<Self>) {
        self.login.reset(cx);
        for field in [&self.plugins.password, &self.plugins.confirm] {
            field.update(cx, |f, cx| f.set_text("", cx));
        }
        self.plugins.username.update(cx, |f, cx| f.set_text("", cx));
        self.accounts.revoke = None;
        self.accounts.forget = None;
    }
    pub fn disconnect_accounts(&mut self, cx: &mut Context<Self>) {
        self.leave_form(cx);
        self.accounts = Default::default();
        self.plugins.session = None;
        self.plugins.busy = None;
        self.plugins.problem = None;
        self.remotes.session = None;
        self.remotes.stop();
        self.remotes.problem = None;
        self._work.clear();
    }
    pub fn account_demo(&mut self, host: &Host, cx: &mut Context<Self>) {
        self.plugins.prepare_login(cx);
        self.login.set(preview(host), cx);
        self.plugins
            .username
            .update(cx, |field, cx| field.set_text(account::DEFAULT_USER, cx));
    }

    pub fn open_account(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        self.begin(Flow::Plugins, window, cx);
        self.accounts.manage = true;
        if self.backend != Backend::Simulated && ui::supports_saved(CLIENT) {
            match account::desktop(CLIENT).profiles() {
                Ok(saved) => self.accounts.saved = saved,
                Err(e) => self.accounts.status = Some(e.message()),
            }
        }
        cx.notify();
    }
    pub fn account_after_install(&mut self, cx: &mut Context<Self>) {
        let Some(address) = self.install.installed.as_ref().map(|i| i.address.clone()) else {
            return;
        };
        self.flow = Some(Flow::Plugins);
        self.step = flows::HUB;
        self.accounts.first = true;
        if self.backend == Backend::Simulated {
            plugins::sim::reset(false);
        }
        self.maintain
            .address
            .update(cx, |f, cx| f.set_text(&address, cx));
        // The install task has finished. Its scripts, owner key and Wi-Fi
        // password have no role in the Hub account or its password manager.
        let setup = cx.weak_entity();
        cx.defer(move |cx| {
            let _ = setup.update(cx, |this, cx| {
                if this.accounts.first {
                    this.look_for_plugins(cx)
                }
            });
        });
    }
    pub fn finish_account(&mut self, cx: &mut Context<Self>) {
        if self.is_account_busy() {
            return;
        }
        if self.accounts.first {
            self.leave_form(cx);
            self.accounts.first = false;
            self.flow = Some(Flow::Install);
            self.step = MATTER_STEP;
            self.plugins.problem = None;
            cx.notify();
        } else {
            self.go_start(cx)
        }
    }
    fn set_wait(&mut self, busy: bool, looking: bool) {
        if self.page() == Page::Remotes {
            self.remotes.busy = busy.then_some(if looking {
                remotes::Busy::Looking
            } else {
                remotes::Busy::SigningIn
            });
            self.remotes.problem = None;
        } else {
            self.plugins.busy = busy.then_some(if looking {
                plugins::Busy::Looking
            } else {
                plugins::Busy::SigningIn
            });
            self.plugins.problem = None;
        }
    }
    pub fn open_windows_hub(&mut self, address: String, cx: &mut Context<Self>) {
        let page = self.page();
        let backend = self.backend;
        let guide_target = self.upgrade.as_ref().map(|g| g.target.clone());
        let expected = if let Some(g) = &guide_target {
            g.unit
        } else if self.accounts.first || self.plugins.after_install || self.remotes.after_install {
            self.install_unit
        } else {
            None
        };
        let known =
            if self.plugins.after_install || self.remotes.after_install || guide_target.is_some() {
                self.accounts.active.take()
            } else {
                None
            };
        self.leave_form(cx);
        self.accounts.active = None;
        self.accounts.others.clear();
        self.accounts.device_error = None;
        self.accounts.status = None;
        self.remotes.stop();
        self.remotes.session = None;
        self.plugins.session = None;
        self.plugins.close_matter();
        self.close_device();
        self.close_connect_app();
        self.plugins.prepare_login(cx);
        self.set_wait(true, true);
        let attempt = self.login.attempt.clone();
        let history = self.ram.clone();
        let found = self
            .maintain
            .nearby
            .as_deref()
            .unwrap_or_default()
            .iter()
            .find(|h| h.address.to_string() == address)
            .cloned();
        let task = cx.spawn(async move |this, cx| {
            let fence = attempt.clone();
            let result = cx
                .background_executor()
                .spawn(async move {
                    if let Some(target) = guide_target.filter(|_| backend != Backend::Simulated) {
                        maintain::verify_fork(&target)?;
                    }
                    open(
                        backend,
                        page,
                        OpenTarget {
                            address: &address,
                            expected,
                            found: found.as_ref(),
                        },
                        &history,
                        known,
                        &fence,
                    )
                })
                .await;
            this.update(cx, |this, cx| {
                if !this.login.attempt.current(&attempt) || this.page() != page {
                    return;
                }
                this.set_wait(false, false);
                match result {
                    Ok(Opened {
                        selection,
                        host,
                        auth,
                        read,
                    }) => {
                        this.login.set(selection, cx);
                        if page == Page::Remotes {
                            this.remotes.host = Some(host);
                            this.remotes.auth = Some(auth);
                        } else {
                            if !auth.auth_enabled {
                                this.plugins
                                    .username
                                    .update(cx, |f, cx| f.set_text(account::DEFAULT_USER, cx));
                            }
                            this.plugins.host = Some(host);
                            this.plugins.auth = Some(auth);
                        }
                        this.step = flows::WORK;
                        if let Some(read) = read {
                            this.accept_account(read, cx)
                        }
                    }
                    Err(e) => this.account_error(e),
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }
    fn may_remember_new(&self) -> bool {
        self.login
            .selection
            .as_ref()
            .is_some_and(Selection::can_remember_new)
    }

    pub fn create_first_account(&mut self, mode: Mode, cx: &mut Context<Self>) {
        if self.flow != Some(Flow::Plugins)
            || self.step != flows::WORK
            || self.is_account_busy()
            || (mode == Mode::Remember && !self.may_remember_new())
            || !self.plugins.auth.as_ref().is_some_and(|a| !a.auth_enabled)
        {
            return;
        }
        let p = &mut self.plugins;
        let username = p.username.read(cx).text().trim().to_owned();
        let password = Zeroizing::new(p.password.read(cx).text().to_owned());
        let confirm = Zeroizing::new(p.confirm.read(cx).text().to_owned());
        if let Err(m) = text::check_account(&username, &password, &confirm, true) {
            p.problem = Some(plugins::stop(m));
            cx.notify();
            return;
        }
        let target = self.login.selection.as_ref().and_then(|s| s.target.clone());
        self.submit_account(
            EntryPoint::First {
                target,
                username,
                password,
                confirm,
                mode,
            },
            cx,
        );
    }
    fn submit_account(&mut self, entry: EntryPoint, cx: &mut Context<Self>) {
        let page = self.page();
        let history = self.ram.clone();
        let nearby = self.maintain.nearby.clone().unwrap_or_default();
        let Some(host) = (if page == Page::Remotes {
            self.remotes.host.clone()
        } else {
            self.plugins.host.clone()
        }) else {
            return;
        };
        let attempt = self.login.attempt.clone();
        let backend = self.backend;
        self.set_wait(true, false);
        let task = cx.spawn(async move |this, cx| {
            let fence = attempt.clone();
            let result = cx
                .background_executor()
                .spawn(async move {
                    let signed = entry.connect(backend, host, &fence);
                    drop(entry);
                    signed.map(|session| content(backend, page, session, &nearby, &history))
                })
                .await;
            this.update(cx, |this, cx| {
                if !this.login.attempt.current(&attempt) || this.page() != page {
                    return;
                }
                this.set_wait(false, false);
                match result {
                    Ok(read) => this.accept_account(read, cx),
                    Err(e) => {
                        if let Some(selection) = &mut this.login.selection {
                            selection.profiles.clear();
                        }
                        this.account_error(e)
                    }
                }
                cx.notify()
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }
    fn accept_account(&mut self, read: Connected, cx: &mut Context<Self>) {
        let Connected { session, view } = read;
        self.login.clear(cx);
        self.plugins.username.update(cx, |f, cx| f.set_text("", cx));
        self.plugins.password.update(cx, |f, cx| f.set_text("", cx));
        self.plugins.confirm.update(cx, |f, cx| f.set_text("", cx));
        if !session.expired() && session.signed_in() {
            if let Some(access) = session.access() {
                self.ram.remember(access);
            }
            self.accounts.active = Some(session.clone());
            if let Some(a) = &mut self.plugins.auth {
                a.auth_enabled = true
            }
        }
        match view {
            Ok(View::Connected(others, issue)) => {
                self.plugins.session = Some(session);
                self.accounts.others = others;
                self.accounts.device_error = issue;
            }
            Ok(View::Plugins(hub, entries, names)) => {
                self.plugins.session = Some(session);
                self.plugins.on_hub = Some(hub);
                self.plugins.entries = entries;
                self.plugins.set_review(names);
            }
            Ok(View::Remotes(list)) => self.remotes_open(session, list, cx),
            Err(e) => self.account_error(e),
        }
    }
    /// A failed portal request or WebSocket may invalidate the same grant
    /// held by another step. Never silently replay the action after login.
    pub fn check_expiry(&mut self, cx: &mut Context<Self>) {
        if self.step != flows::WORK
            || !matches!(self.flow, Some(Flow::Remotes | Flow::Plugins))
            || !self.accounts.active.as_ref().is_some_and(Session::expired)
        {
            return;
        }
        self.end_access(account::Error::Revoked.message(), cx);
    }
    fn end_access(&mut self, message: &'static str, cx: &mut Context<Self>) {
        let (first, manage) = (self.accounts.first, self.accounts.manage);
        self.disconnect_accounts(cx);
        self.accounts.first = first;
        self.accounts.manage = manage;
        self.plugins.close_matter();
        self.close_device();
        self.close_connect_app();
        self.step = flows::HUB;
        self.account_error(Stop::new("Hub access ended", message));
        cx.notify();
    }
    fn sign_out_setup(&mut self, cx: &mut Context<Self>) {
        if self.is_account_busy() {
            return;
        }
        let Some(active) = self.accounts.active.take() else {
            return;
        };
        self.remotes.stop();
        self.plugins.close_matter();
        self.leave_form(cx);
        self.set_wait(true, false);
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    let Some(a) = active.access() else {
                        return Ok(());
                    };
                    account::desktop(CLIENT).sign_out(a)
                })
                .await;
            this.update(cx, |this, cx| {
                this.end_access(
                    result.err().map_or(
                        "Signed out of Setup on this computer.",
                        account::Error::message,
                    ),
                    cx,
                );
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }
    fn forget_setup(&mut self, p: Profile, cx: &mut Context<Self>) {
        if self.backend == Backend::Simulated
            || !self.accounts.manage
            || !self.accounts.saved.contains(&p)
            || self.is_account_busy()
        {
            return;
        }
        if self.accounts.forget.as_ref() != Some(&p) {
            self.accounts.forget = Some(p);
        } else {
            self.accounts.forget = None;
            self.accounts.status = Some(match account::desktop(CLIENT).forget(&p) {
                Ok(()) => {
                    self.accounts.saved.retain(|item| item != &p);
                    "Removed from Setup on this PC. The Hub token was left unchanged."
                }
                Err(e) => e.message(),
            });
        }
        cx.notify()
    }
    fn remove_device_access(&mut self, device: DeviceGrant, cx: &mut Context<Self>) {
        if self.is_account_busy()
            || !self.accounts.open()
            || !self.accounts.others.contains(&device)
        {
            return;
        }
        if self.accounts.revoke.as_ref() != Some(&device) {
            self.accounts.revoke = Some(device);
            cx.notify();
            return;
        }
        self.reload_devices(Some(device), cx);
    }

    fn reload_devices(&mut self, revoke: Option<DeviceGrant>, cx: &mut Context<Self>) {
        if self.is_account_busy() || !self.accounts.open() || self.backend == Backend::Simulated {
            return;
        }
        let Some(access) = self
            .accounts
            .active
            .as_ref()
            .and_then(Session::access)
            .cloned()
        else {
            return;
        };
        if !access.target().identified() || self.accounts.revoke != revoke && revoke.is_some() {
            return;
        }
        let revoking = revoke.is_some();
        self.accounts.revoke = None;
        self.accounts.status = None;
        self.accounts.device_error = None;
        self.set_wait(true, false);
        let attempt = self.login.attempt.clone();
        let task =
            cx.spawn(async move |this, cx| {
                let fence = attempt.clone();
                let result = cx
                    .background_executor()
                    .spawn(async move {
                        let api = account::desktop(CLIENT);
                        if let Some(device) = revoke {
                            api.revoke_device(&access, &device, &fence)?;
                        }
                        if !fence.active() {
                            return Err(account::Error::Cancelled);
                        }
                        api.other_devices(&access)
                    })
                    .await;
                this.update(cx, |this, cx| {
                    if !this.login.attempt.current(&attempt) {
                        return;
                    }
                    this.set_wait(false, false);
                    this.accounts.others.clear();
                    match result {
                        Ok(others) => {
                            this.accounts.others = others;
                            this.accounts.status = Some(if revoking {
                                "Device access removed."
                            } else {
                                "Remembered apps refreshed."
                            });
                        }
                        Err(account::Error::Revoked) => {
                            this.end_access(account::Error::Revoked.message(), cx)
                        }
                        Err(_) => this.accounts.device_error = Some(
                            "Couldn’t confirm device access. Check the Hub and refresh the list.",
                        ),
                    }
                    cx.notify()
                })
                .ok();
            });
        self._work = vec![task];
        cx.notify()
    }

    pub fn saved_hubs(&self, cx: &mut Context<Self>) -> gpui::Div {
        let mut section = div().flex().flex_col().gap_2();
        if let Some(note) = self.accounts.status {
            section = section.child(ui::info(note))
        }
        if self.accounts.saved.is_empty() {
            return section;
        }
        section=section.child(ui::label("Remembered by Setup on this PC"))
            .child(ui::info("Forget works offline. To revoke the token on the Hub too, connect and choose Sign out."));
        for (i, p) in self.accounts.saved.iter().cloned().enumerate() {
            let confirm = self.accounts.forget.as_ref() == Some(&p);
            section = section.child(ui::info(format!(
                "{} · {} · {} · {}",
                p.name,
                p.address,
                p.username,
                account::ram::label(
                    self.ram
                        .saved(&p, self.maintain.nearby.as_deref().unwrap_or_default())
                )
            )));
            if !self.is_account_busy() {
                let mut row = div().flex().gap_2().child(ui::action(
                    ("forget-saved", i),
                    if confirm {
                        "Confirm local removal"
                    } else {
                        "Forget this Hub"
                    },
                    cx,
                    move |this, cx| this.forget_setup(p.clone(), cx),
                ));
                if confirm {
                    row = row.child(ui::action("cancel-forget", "Cancel", cx, |this, cx| {
                        this.accounts.forget = None;
                        cx.notify()
                    }))
                }
                section = section.child(row)
            }
        }
        section
    }
    pub fn account_status(&self, cx: &mut Context<Self>) -> gpui::Div {
        let mut row = div().flex().flex_col().gap_1();
        let Some(a) = self.accounts.active.as_ref().and_then(Session::access) else {
            return row;
        };
        let subtitle = if a.profile().is_some() {
            "Remembered on this PC"
        } else {
            "Signed in once"
        };
        let mut line = div()
            .flex()
            .items_center()
            .justify_between()
            .gap_2()
            .child(ui::info(format!(
                "{} · {} · {}",
                a.username(),
                subtitle,
                account::ram::label(
                    self.ram
                        .connected(a, self.maintain.nearby.as_deref().unwrap_or_default())
                )
            )));
        if !self.is_account_busy() {
            line = line.child(ui::action("sign-out-setup", "Sign out", cx, |this, cx| {
                this.sign_out_setup(cx)
            }))
        }
        row = row.child(line);
        if a.review_existing {
            row=row.child(ui::info("This Hub reported earlier accounts or access keys, or could not list them. Review existing users and tokens before trusting it. Setup has kept them in place.").text_color(theme::warning()));
        }
        if let Some(n) = a.notice {
            row = row.child(ui::info(n).text_color(theme::warning()))
        }
        row
    }
    pub fn create_admin_view(
        &self,
        back: Option<AnyElement>,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let p = &self.plugins;
        let busy = self.is_account_busy();
        let mut body=div().flex().flex_col().gap_2()
            .child(ui::info("Sign-in is off. Anyone on this network can change the Hub. Create its admin account to enable plugins and Matter."))
            .child(ui::info("Apps will need to sign in again. For Home Assistant or scripts, use Connect another app to make a separate key."))
            .child(ui::info(account::HTTP_WARNING).text_color(theme::warning()));
        if self.page() == (Page::Plugins { matter: false }) {
            body = body.child(div().flex().child(self.pebble_offer(cx)));
        }
        if busy {
            body = body.child(ui::info(
                "Checking your new account… This can take a few seconds.",
            ));
        } else {
            if let Some(e) = &p.problem {
                body = body.child(problem_card(e.title.clone(), e.detail.clone()));
            }
            body = body
                .child(ui::label("New admin username"))
                .child(p.username.clone())
                .child(ui::info(
                    "Use admin or an email address (letters, digits, . _ @ + -, up to 63 characters).",
                ))
                .child(ui::label("New Hub password"))
                .child(p.password.clone())
                .child(ui::label("Confirm new Hub password"))
                .child(p.confirm.clone());
            if self.may_remember_new() {
                body=body.child(ui::info("Only remember on a trusted PC. Setup saves a revocable token. Keep the password in your password manager for your other devices."))
                    .child(div().flex().child(ui::action("create-remember","Create account and remember",cx,|this,cx|this.create_first_account(Mode::Remember,cx))));
            } else {
                body=body.child(ui::info("Save this password in your password manager to sign in on other devices. Setup will sign in once."));
            }
        }
        step_layout(
            self.narrow,
            hub_illustration(if busy {
                HubLook::Joining
            } else {
                HubLook::Idle
            }),
            "Secure your Hub",
            self.login.title(),
            body,
            footer(
                back,
                primary_button(
                    "plugins-sign-in",
                    "Create account and sign in once",
                    !busy,
                    cx,
                    |this, _, cx| this.create_first_account(Mode::Once, cx),
                ),
            ),
        )
        .into_any_element()
    }

    pub fn hub_login_view(&self, back: Option<AnyElement>, cx: &mut Context<Self>) -> AnyElement {
        let busy = self.is_account_busy();
        let problem = if self.page() == Page::Remotes {
            self.remotes.problem.as_ref()
        } else {
            self.plugins.problem.as_ref()
        };
        let mut body = div().flex().flex_col().gap_2();
        if let Some(e) = problem {
            body = body.child(problem_card(e.title.clone(), e.detail.clone()))
        }
        if self.accounts.active.is_some() {
            body = body.child(self.account_status(cx));
        }
        if self.page() == (Page::Plugins { matter: false }) {
            body = body.child(div().flex().child(self.pebble_offer(cx)));
        }
        body = body.child(self.login.render(busy, cx));
        #[cfg(target_os = "macos")]
        if !busy && self.backend == Backend::Usb {
            body = body.child(crate::macos::autofill_button(cx));
        }
        step_layout(
            self.narrow,
            hub_illustration(if busy {
                HubLook::Joining
            } else {
                HubLook::Idle
            }),
            "Sign in to your Hub",
            self.login.title(),
            body,
            footer(
                back,
                primary_button("hub-login", "Sign in once", !busy, cx, |this, _, cx| {
                    this.authenticate(Choice::Password(Mode::Once), cx)
                }),
            ),
        )
        .into_any_element()
    }

    pub fn connected_apps(&self, cx: &mut Context<Self>) -> AnyElement {
        let mut choices = div().flex().flex_wrap().gap_2();
        for (id, guide, title) in [
            ("phone-guide", ClientGuide::Phone, "iPhone or iPad"),
            ("watch-guide", ClientGuide::Watch, "Apple Watch"),
            ("tv-guide", ClientGuide::Television, "Apple TV"),
            ("vision-guide", ClientGuide::VisionPro, "Vision Pro"),
        ] {
            let title = if self.accounts.guide == guide {
                format!("✓ {title}")
            } else {
                title.to_owned()
            };
            choices = choices.child(ui::action(id, title, cx, move |this, cx| {
                this.accounts.guide = guide;
                this.accounts.revoke = None;
                cx.notify()
            }));
        }
        let mut body = div()
            .flex()
            .flex_col()
            .gap_3()
            .child(self.account_status(cx))
            .child(ui::label("Connect your other devices"))
            .child(choices)
            .child(ui::info(self.accounts.guide.instructions()))
            .when_some(
                self.accounts.active.as_ref().and_then(Session::access),
                |d, a| {
                    d.child(ui::info(format!(
                        "Signed in as {} on {}",
                        a.username(),
                        a.target().ip()
                    )))
                },
            )
            .child(div().flex().child(self.login.copy_current(cx)))
            .child(ui::label("Save one password-manager login per Hub"))
            .child(self.login.password_links(cx))
            .child(ui::info(account::HTTP_WARNING).text_color(theme::warning()))
            .child(ui::label("Other remembered apps for this account"));
        if let Some(note) = self.accounts.status {
            body = body.child(ui::info(note))
        }
        if let Some(note) = self.accounts.device_error {
            body = body.child(ui::info(note))
        } else if self.accounts.others.is_empty() {
            body = body.child(ui::info("No other Harmony-NG apps found."))
        }
        if self.is_account_busy() {
            body = body.child(ui::info("Checking Hub access…"))
        } else {
            if self
                .accounts
                .active
                .as_ref()
                .and_then(Session::access)
                .is_some_and(|a| a.target().identified())
            {
                body = body.child(div().flex().child(ui::action(
                    "refresh-devices",
                    "Refresh remembered apps",
                    cx,
                    |this, cx| this.reload_devices(None, cx),
                )));
            }
            for (i, d) in self.accounts.others.iter().cloned().enumerate() {
                let confirm = self.accounts.revoke.as_ref() == Some(&d);
                body = body.child(ui::info(describe_grant(&d)));
                let mut row = div().flex().gap_2().child(ui::action(
                    ("revoke-device", i),
                    if confirm {
                        "Confirm revocation"
                    } else {
                        "Revoke access"
                    },
                    cx,
                    move |this, cx| this.remove_device_access(d.clone(), cx),
                ));
                if confirm {
                    body = body.child(ui::info(
                        "Check the device, creation time and reference. Only revoke if you recognize this entry. That device will need to sign in again.",
                    ));
                    row = row.child(ui::action("cancel-device", "Cancel", cx, |this, cx| {
                        this.accounts.revoke = None;
                        cx.notify()
                    }))
                }
                body = body.child(row)
            }
        }
        step_layout(
            self.narrow,
            hub_illustration(HubLook::Live),
            "Your Hub account is ready",
            self.login.title(),
            body,
            footer(
                None,
                primary_button(
                    "finish-access",
                    if self.accounts.first {
                        "Continue to Matter"
                    } else {
                        "Done"
                    },
                    !self.is_account_busy(),
                    cx,
                    |this, _, cx| this.finish_account(cx),
                ),
            ),
        )
        .into_any_element()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use gpui::TestAppContext;

    #[test]
    fn native_guides_match_the_apple_clients() {
        assert!(ClientGuide::Phone.instructions().contains("iPhone"));
        assert!(ClientGuide::Watch.instructions().contains("standalone"));
        assert!(ClientGuide::Television
            .instructions()
            .contains("AutoFill with iPhone"));
        for guide in [
            ClientGuide::Watch,
            ClientGuide::Phone,
            ClientGuide::Television,
            ClientGuide::VisionPro,
        ] {
            assert!(!guide.instructions().contains("token"));
        }
    }

    #[test]
    fn create_first_account_accepts_email_and_keeps_password_on_error() {
        let _serial = plugins::sim::TEST_FLOW
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_plugins_demo("plugins-sign-in-off", w, cx);
            this.plugins
                .username
                .update(cx, |f, cx| f.set_text("bad user", cx));
            this.plugins
                .password
                .update(cx, |f, cx| f.set_text("passphrase123", cx));
            this.plugins
                .confirm
                .update(cx, |f, cx| f.set_text("passphrase123", cx));
            this.create_first_account(Mode::Once, cx);
            assert!(this.plugins.problem.is_some());
            assert_eq!(this.plugins.password.read(cx).text(), "passphrase123");
            assert_eq!(this.plugins.confirm.read(cx).text(), "passphrase123");

            this.plugins
                .username
                .update(cx, |f, cx| f.set_text("user+home@example.com", cx));
            this.create_first_account(Mode::Once, cx);
            assert!(this.plugins.problem.is_none());
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert!(this
                .plugins
                .session
                .as_ref()
                .is_some_and(Session::signed_in));
            assert!(this.plugins.password.read(cx).text().is_empty());
            assert!(this.plugins.confirm.read(cx).text().is_empty());
        })
        .unwrap();
    }

    // Uses only GPUI's in-memory test platform and simulated install data.
    #[test]
    fn fresh_hub_to_apps_matter_plugins_and_remotes_never_uses_a_browser() {
        let _serial = plugins::sim::TEST_FLOW
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        let _radio = remotes::sim::TEST_FLOW
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_on("done-fresh", w, cx);
            this.wifi
                .password
                .update(cx, |f, cx| f.set_text("wifi sentinel", cx));
            this.account_after_install(cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert!(this.accounts.first && this.step == flows::WORK);
            assert!(!this.show_login());
            assert!(this.plugins.username.read(cx).text() == "admin");
            assert!(
                this.plugins.password.read(cx).text().is_empty()
                    && this.plugins.confirm.read(cx).text().is_empty()
            );
            assert!(!this.login.title().is_empty());
            this.plugins
                .password
                .update(cx, |f, cx| f.set_text("sample passphrase", cx));
            this.plugins
                .confirm
                .update(cx, |f, cx| f.set_text("sample passphrase", cx));
            this.create_first_account(Mode::Once, cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert!(
                this.accounts.first
                    && this
                        .plugins
                        .session
                        .as_ref()
                        .is_some_and(Session::signed_in)
            );
            assert!(
                this.plugins.password.read(cx).text().is_empty()
                    && this.plugins.confirm.read(cx).text().is_empty()
            );
            assert!(this.wifi.password.read(cx).text() == "wifi sentinel");
            this.finish_account(cx);
            assert_eq!(this.step, MATTER_STEP);
            this.plugins_for("192.168.1.50", true, cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert!(
                this.plugins.matter_direct
                    && this
                        .plugins
                        .session
                        .as_ref()
                        .is_some_and(Session::signed_in)
            );
            this.leave_optional(true, cx);
            assert_eq!(this.step, DEVICE_STEP);
            this.plugins_for("192.168.1.50", false, cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, w, cx| {
            assert!(!this.plugins.matter_direct && !this.plugins.entries.is_empty());
            this.leave_optional(true, cx);
            assert_eq!(this.step, DONE);
            this.remotes_for("192.168.1.50", w, cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert!(this
                .remotes
                .session
                .as_ref()
                .is_some_and(Session::signed_in));
            this.go_start(cx);
            assert!(
                this.accounts.active.is_none()
                    && this.plugins.session.is_none()
                    && this.remotes.session.is_none()
            );
        })
        .unwrap();
    }

    #[test]
    fn existing_account_flow_switch_never_reuses_a_password_or_pairing_input() {
        let _serial = plugins::sim::TEST_FLOW
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        let _radio = remotes::sim::TEST_FLOW
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_plugins_demo("plugins-sign-in", w, cx);
            assert!(this.show_login());
            let prior = this.login.attempt.clone();
            this.go_start(cx);
            this.open_remotes_demo("remotes-sign-in", w, cx);
            assert!(this.show_login() && !prior.active());
            assert!(
                this.plugins.confirm.read(cx).text().is_empty()
                    && this.wifi.password.read(cx).text().is_empty()
            );
            this.go_start(cx);
            assert!(this.login.selection.is_none() && this.accounts.active.is_none());
        })
        .unwrap()
    }
}
