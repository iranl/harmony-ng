//! The remotes screen (`docs/REMOTES_SCREEN.md`): the remotes a Hub knows, each drawn as its kind
//! of remote. A key pressed on a real remote lights up on its drawing and the remote glows; a
//! remote picked up by mistake is unchecked, which unpairs it after a question; a PS3 Blu-ray
//! remote can be paired here.
//!
//! The Hub's WebSocket feeds the screen from a thread of its own (`hng_core::hub::live`), which
//! connects again after a drop; the UI drains it about 30 times a second while the screen is open
//! and redraws while something is lit. The list, the drawings, the lighting and the words are
//! `hng_remotes`, the same in the phone app.

mod radio;

use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, Sender};
use std::sync::Mutex as StdMutex;

use hng_core::hub::live::Live;
use hng_core::hub::plugins::{Auth, Session};
use hng_core::hub::remotes::{
    self, api::Problem, parse_event, text, Event, KeyPress, KeySource, Kind, Lights, Remote,
    Remotes, RemotesError, TouchscreenFirmware,
};
use hng_core::net::{self, Host};

use super::*;
use crate::flows::{HUB, WORK};
use crate::install::Stop;
use crate::remote_art::{key_words, remote_image};

#[derive(Debug, Clone)]
pub(crate) struct FirmwareNotice {
    pub title: String,
    pub detail: &'static str,
}

/// Recompute from the Hub snapshot, including after a sleeping remote wakes.
/// Never infer a missing install from the battery, connection state or activity sync.
pub(crate) fn firmware_notice(remotes: &Remotes) -> Option<FirmwareNotice> {
    use TouchscreenFirmware::{NeedsUsbUpdate, Unconfirmed};
    let mut pending = remotes
        .rf
        .iter()
        .filter(|r| matches!(r.touchscreen, Some(Unconfirmed | NeedsUsbUpdate)));
    let first = pending.next()?;
    let multiple = pending.next().is_some();
    let title = if multiple {
        "Check your touchscreen remotes".to_owned()
    } else if first.model == remotes::Model::Unknown {
        "Check your touchscreen remote".to_owned()
    } else {
        format!("Check your {}", first.model.name())
    };
    let detail = if remotes
        .rf
        .iter()
        .any(|r| r.touchscreen == Some(Unconfirmed))
    {
        "Each touchscreen remote needs its own Harmony-NG firmware to work. Wake it to check again. If it still runs Logitech software, it needs a separate installation."
    } else {
        "The Hub reports older Harmony-NG firmware. Update the remote once by USB before using wireless updates."
    };
    Some(FirmwareNotice { title, detail })
}

/// The steps of the remotes screen.
pub const REMOTE_STEPS: [&str; 2] = ["Hub", "Remotes"];

/// How tall a remote is drawn, for a window `viewport` pixels tall: the cards fill what the
/// title and the footer leave.
fn drawing_height(viewport: f32) -> f32 {
    (viewport - 482.0).clamp(86.0, 460.0)
}
/// How long the Hub looks for a PS3 remote, and a little more.
const PS3_SEARCH_MS: u64 = 20_000;

const DEVICE: text::Device = text::Device::Computer;

/// What runs.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Busy {
    Looking,
    SigningIn,
    Unpairing(String),
    Pairing,
}

/// What the WebSocket's thread sends.
enum Feed {
    Event(Event),
    /// The link dropped; the thread tries again.
    Lost,
    /// The link is up (again).
    Back,
}

struct Link {
    feed: Receiver<Feed>,
    stop: Arc<AtomicBool>,
}

impl Drop for Link {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
    }
}

/// Keep the last Companion smart-home label per handset after its glow fades.
/// The Hub's original button name still drives the photo and fallback lighting.
#[derive(Default)]
struct ButtonFeedback {
    lights: Lights,
    last_home: HashMap<String, &'static str>,
}

impl ButtonFeedback {
    fn key(&mut self, remote: &Remote, key: &KeyPress, now: u64) {
        self.lights.key(remote, key, now);
        if !key.press || remote.model != remotes::Model::Companion {
            return;
        }
        if let Some(label) = remote.model.companion_home_label(&key.button) {
            self.last_home.insert(remote.id.clone(), label);
        } else {
            self.last_home.remove(&remote.id);
        }
    }

    fn retain_paired(&mut self, list: &Remotes) {
        self.last_home.retain(|id, _| {
            list.rf
                .iter()
                .any(|r| r.id == *id && r.model == remotes::Model::Companion)
        });
    }

    fn home_label(&self, remote: &Remote, now: u64) -> Option<String> {
        if remote.model != remotes::Model::Companion {
            return None;
        }
        let label = self.last_home.get(&remote.id)?;
        Some(if self.lights.glow(&remote.id, now) > 0.0 {
            (*label).to_owned()
        } else {
            format!("Last · {label}")
        })
    }
}

pub struct RemotesStep {
    pub host: Option<Host>,
    pub auth: Option<Auth>,
    pub session: Option<Session>,
    pub remotes: Remotes,
    feedback: ButtonFeedback,
    pub busy: Option<Busy>,
    pub problem: Option<Stop>,
    pub notice: Option<String>,
    /// The remote whose unpairing waits for an answer.
    pub confirm: Option<String>,
    pub link_lost: bool,
    /// Opened from the end of the install: "Finish" instead of "Done".
    pub after_install: bool,
    /// When the Hub's search for a PS3 remote is over.
    pub ps3_until: Option<u64>,
    radio: Option<radio::Screen>,
    radio_task: Option<Task<()>>,
    link: Option<Link>,
    /// The window's height, for the drawings' size.
    pub viewport_h: f32,
    started: Instant,
    /// A fixed clock, for screenshots.
    demo_clock: Option<u64>,
}

impl RemotesStep {
    pub fn new(_cx: &mut Context<Setup>) -> Self {
        Self {
            host: None,
            auth: None,
            session: None,
            remotes: Remotes::default(),
            feedback: ButtonFeedback::default(),
            busy: None,
            problem: None,
            notice: None,
            confirm: None,
            link_lost: false,
            after_install: false,
            ps3_until: None,
            radio: None,
            radio_task: None,
            link: None,
            viewport_h: 820.0,
            started: Instant::now(),
            demo_clock: None,
        }
    }

    fn now(&self) -> u64 {
        self.demo_clock
            .unwrap_or_else(|| self.started.elapsed().as_millis() as u64)
    }

    /// Leaves the screen: the WebSocket's thread ends.
    pub fn stop(&mut self) {
        self.feedback = ButtonFeedback::default();
        self.link = None;
        self.radio_task = None;
        self.radio = None;
        self.ps3_until = None;
        self.busy = None;
        self.confirm = None;
    }

    fn needs_sign_in(&self) -> bool {
        self.session.is_none()
    }
}

/// What the screens say about a request that failed.
pub(super) fn stop_for(error: &RemotesError, doing: &str) -> Stop {
    match error {
        RemotesError::Net(e) => Stop::new(
            "The Hub did not answer",
            format!(
                "{}. Check that it is on and on this network, then try again.",
                sentence(&e.to_string()).trim_end_matches('.')
            ),
        ),
        RemotesError::Hub(p) => {
            let m = text::problem(p, doing);
            Stop::new(m.title, m.detail)
        }
    }
}

/// The WebSocket's thread: connects, sends what comes, connects again after a drop.
fn feed(session: Session, out: Sender<Feed>, stop: Arc<AtomicBool>) {
    while !stop.load(Ordering::Relaxed) {
        if session.check_target().is_err() {
            let _ = out.send(Feed::Lost);
            return;
        }
        let connected = Live::connect(&session.host, net::API_PORT, session.token());
        if matches!(
            connected,
            Err(net::NetError::BadResponse {
                detail: "the Hub refused the WebSocket: sign in first",
                ..
            })
        ) {
            session.invalidate();
            let _ = out.send(Feed::Lost);
            return;
        }
        if let Ok(mut live) = connected {
            {
                if out.send(Feed::Back).is_err() {
                    return;
                }
                loop {
                    if stop.load(Ordering::Relaxed) {
                        live.close();
                        return;
                    }
                    match live.next(Duration::from_millis(400)) {
                        Ok(Some(text)) => {
                            let event = parse_event(&text);
                            if event != Event::Other && out.send(Feed::Event(event)).is_err() {
                                return;
                            }
                        }
                        Ok(None) => {}
                        Err(_) => break,
                    }
                }
            }
        }
        if out.send(Feed::Lost).is_err() {
            return;
        }
        for _ in 0..30 {
            if stop.load(Ordering::Relaxed) {
                return;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
    }
}

impl Setup {
    /// The remotes of the Hub at `address`, opened from the end of the install.
    pub fn remotes_for(&mut self, address: &str, window: &mut Window, cx: &mut Context<Self>) {
        let carry = self.take_journey();
        self.begin(Flow::Remotes, window, cx);
        self.resume_journey(carry);
        self.remotes.after_install = true;
        self.maintain
            .address
            .update(cx, |field, cx| field.set_text(address, cx));
        self.look_for_remotes(cx);
    }

    /// Looks at the Hub typed in the Hub step.
    pub fn look_for_remotes(&mut self, cx: &mut Context<Self>) {
        let guide_target = self.upgrade.as_ref().map(|g| g.target.clone());
        let address = guide_target
            .as_ref()
            .map(|t| t.address.clone())
            .unwrap_or_else(|| self.maintain.address.read(cx).text().trim().to_owned());
        if address.is_empty() || self.remotes.busy.is_some() {
            return;
        }
        self.open_windows_hub(address, cx);
    }

    /// Signed in, with the list: the WebSocket starts, and its drain.
    pub(super) fn remotes_open(&mut self, session: Session, list: Remotes, cx: &mut Context<Self>) {
        let r = &mut self.remotes;
        r.remotes = list;
        r.feedback = ButtonFeedback::default();
        r.link_lost = false;
        let (out, feed_rx) = mpsc::channel();
        let stop = Arc::new(AtomicBool::new(false));
        let thread_stop = stop.clone();
        if self.backend == Backend::Simulated {
            if r.demo_clock.is_none() {
                std::thread::spawn(move || sim::feed(out, thread_stop));
            }
            // a screenshot's state stays as it was set: no feed
        } else {
            let grant = session.clone();
            std::thread::spawn(move || feed(grant, out, thread_stop));
        }
        r.session = Some(session);
        r.link = Some(Link {
            feed: feed_rx,
            stop,
        });
        let drain = cx.spawn(async move |this, cx| loop {
            cx.background_executor()
                .timer(Duration::from_millis(33))
                .await;
            let open = this.update(cx, |this, cx| this.remotes_drain(cx));
            if !matches!(open, Ok(true)) {
                return;
            }
        });
        // the drain lives as long as the screen's work
        self._work.push(drain);
    }

    /// Takes in what the WebSocket sent; `false` once the screen is closed.
    fn remotes_drain(&mut self, cx: &mut Context<Self>) -> bool {
        let r = &mut self.remotes;
        let Some(link) = &r.link else {
            return false;
        };
        let mut changed = false;
        let mut events = Vec::new();
        while let Ok(item) = link.feed.try_recv() {
            events.push(item);
        }
        let now = r.now();
        for item in events {
            changed = true;
            match item {
                Feed::Lost => r.link_lost = true,
                Feed::Back => r.link_lost = false,
                Feed::Event(Event::Key(key)) => {
                    if let Some(remote) = r.remotes.who_pressed(&key) {
                        r.feedback.key(remote, &key, now);
                        if key.press {
                            if let Some(g) = self.upgrade.as_mut() {
                                g.heard = true;
                            }
                        }
                    }
                }
                Feed::Event(event) => {
                    if r.remotes.apply(&event) {
                        r.feedback.retain_paired(&r.remotes);
                    }
                }
            }
        }
        // the PS3 search's end
        if let Some(until) = r.ps3_until {
            if r.remotes.ps3.is_some() {
                r.ps3_until = None;
                r.busy = None;
                r.notice = Some(text::PS3_PAIRED.to_owned());
                changed = true;
            } else if now > until && !r.remotes.ps3_pairing {
                r.ps3_until = None;
                r.busy = None;
                r.problem = Some(Stop::new(text::PS3_NOT_FOUND.0, text::PS3_NOT_FOUND.1));
                changed = true;
            }
        }
        if changed
            || r.feedback.lights.active(now)
            || r.feedback.lights.active(now.saturating_sub(100))
        {
            cx.notify();
        }
        r.feedback.lights.expire(now);
        true
    }

    fn remote_uncheck(&mut self, id: String, cx: &mut Context<Self>) {
        if self.remotes.busy.is_none() {
            self.remotes.confirm = Some(id);
            self.remotes.notice = None;
            cx.notify();
        }
    }

    fn remote_unpair(&mut self, cx: &mut Context<Self>) {
        let r = &mut self.remotes;
        let (Some(id), Some(session)) = (r.confirm.take(), r.session.clone()) else {
            return;
        };
        let Some(remote) = r.remotes.get(&id).cloned() else {
            return;
        };
        r.busy = Some(Busy::Unpairing(id));
        r.problem = None;
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let gone = remote.clone();
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        std::thread::sleep(Duration::from_millis(700));
                        sim::unpair(&gone);
                        return Ok(sim::remotes());
                    }
                    remotes::unpair(&session, &gone)?;
                    remotes::list(&session)
                })
                .await;
            this.update(cx, |this, cx| {
                let r = &mut this.remotes;
                r.busy = None;
                match result {
                    Ok(list) => {
                        r.feedback.retain_paired(&list);
                        r.remotes = list;
                        r.notice = Some(text::unpaired(&remote.name));
                    }
                    Err(e) => r.problem = Some(stop_for(&e, "unpair it")),
                }
                cx.notify();
            })
            .ok();
        });
        self._work.push(task);
        cx.notify();
    }

    fn remote_pair_ps3(&mut self, cx: &mut Context<Self>) {
        let r = &mut self.remotes;
        let Some(session) = r.session.clone() else {
            return;
        };
        if r.busy.is_some() {
            return;
        }
        r.busy = Some(Busy::Pairing);
        r.problem = None;
        r.notice = None;
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        sim::pair_ps3();
                        return Ok(());
                    }
                    remotes::pair_ps3(&session)
                })
                .await;
            this.update(cx, |this, cx| {
                let r = &mut this.remotes;
                match result {
                    Ok(()) => r.ps3_until = Some(r.now() + PS3_SEARCH_MS),
                    Err(RemotesError::Hub(Problem::NotSupported)) => {
                        r.busy = None;
                        r.remotes.ps3_supported = false;
                        r.notice = Some(text::PS3_UNSUPPORTED.to_owned());
                    }
                    Err(e) => {
                        r.busy = None;
                        r.problem = Some(stop_for(&e, "look for the remote"));
                    }
                }
                cx.notify();
            })
            .ok();
        });
        self._work.push(task);
        cx.notify();
    }

    fn remotes_back(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        self.remotes.stop();
        self.leave_form(cx);
        self.remotes.session = None;
        self.take_journey();
        self.remotes.problem = None;
        self.step = HUB;
        let field = self.maintain.address.read(cx).focus_handle(cx);
        window.focus(&field, cx);
        cx.notify();
    }

    /// The sign-in, or the remotes.
    pub fn remotes_step(&self, viewport_width: f32, cx: &mut Context<Self>) -> AnyElement {
        let r = &self.remotes;
        let back = secondary_button("back", "Back", cx, |this, window, cx| {
            if this.remotes.busy.is_some() {
                return;
            }
            if this.upgrade.is_some() {
                this.guide_to(upgrade::Stage::Remotes, cx);
            } else {
                this.remotes_back(window, cx)
            }
        })
        .into_any_element();
        if r.needs_sign_in() {
            return self.hub_login_view(Some(back), cx);
        }
        if let Some(screen) = &r.radio {
            return self.radio_view(screen, cx);
        }
        let now = r.now();
        let list = r.remotes.list();
        let mut top = div()
            .flex()
            .flex_col()
            .gap_3()
            .max_w(px(640.0))
            .child(self.account_status(cx));
        if r.busy.is_none() && !r.link_lost {
            top = top.child(secondary_button(
                "remote-gear",
                "Add or manage remotes and devices",
                cx,
                |this, _, cx| this.show_gear(cx),
            ));
        }
        if r.link_lost {
            let m = text::link_lost(DEVICE);
            top = top.child(problem_card(m.title, m.detail));
        }
        if let Some(stop) = &r.problem {
            top = top.child(problem_card(stop.title.clone(), stop.detail.clone()));
        }
        let warning = firmware_notice(&r.remotes);
        let warning_height = if warning.is_some() { 132.0 } else { 0.0 };
        if let Some(warning) = warning {
            top = top.child(notice_card(theme::warning(), warning.title, warning.detail));
        }
        // what the cards above take from the drawings' height
        let above = if r.session.as_ref().is_some_and(|s| s.access().is_some()) { 52. } else { 0. }
            + if r.link_lost { 130.0 } else { 0.0 }
            + if r.problem.is_some() { 130.0 } else { 0.0 }
            + if r.notice.is_some() || matches!(r.busy, Some(Busy::Unpairing(_))) {
                44.0
            } else {
                0.0
            }
            // the question on a card is taller than the lines it takes the place of
            + if r.confirm.is_some() { 48.0 } else { 0.0 };
        let height = drawing_height(r.viewport_h - above - warning_height);
        if let Some(Busy::Unpairing(_)) = &r.busy {
            top = top.child(status_chip(theme::primary(), text::UNPAIRING, true));
        } else if let Some(notice) = &r.notice {
            top = top.child(status_chip(theme::live(), notice, false));
        }
        let compact = r.viewport_h < 600.0;
        let mut row = div()
            .id("remote-row")
            .flex_1()
            .min_h(px(0.0))
            .overflow_scroll()
            .flex()
            .items_start()
            .gap(px(14.0))
            .py(px(if compact { 0.0 } else { 8.0 }));
        if list.is_empty() {
            row = row.child(div().max_w(px(420.0)).child(notice_card(
                theme::text_variant(),
                text::NO_REMOTES.0,
                "Choose Pair remote for a Harmony remote. Touchscreen models need Harmony-NG software first.",
            )));
        }
        // Keep pairing in reach alongside the first remote when the row overflows.
        let mut pair = can_pair_ps3(&r.remotes)
            .then(|| ps3_card(r.busy == Some(Busy::Pairing), r.busy.is_some(), height, cx));
        for (i, remote) in list.iter().enumerate() {
            if i == 1 && (self.narrow || list.len() > 3) {
                if let Some(card) = pair.take() {
                    row = row.child(card);
                }
            }
            let unpairing = matches!(&r.busy, Some(Busy::Unpairing(id)) if *id == remote.id);
            let confirming = r.confirm.as_deref() == Some(remote.id.as_str());
            row = row.child(remote_card(
                i,
                remote,
                &r.feedback,
                now,
                Card {
                    faded: unpairing || confirming,
                    confirming,
                    // The row has 32 px padding per side. Allow 24 px per side on the card.
                    height: remote
                        .family
                        .design()
                        .fit(viewport_width - 64.0 - 48.0, height)
                        .1,
                },
                cx,
            ));
        }
        if let Some(card) = pair {
            row = row.child(card);
        }
        let finish = if self.upgrade.is_some() {
            "Review upgrade"
        } else if r.after_install {
            "Finish"
        } else {
            "Done"
        };
        div()
            .flex_1()
            .min_h(px(0.0))
            .flex()
            .flex_col()
            .gap(px(if compact { 4.0 } else { 8.0 }))
            .px(px(28.0))
            .py(px(if compact { 6.0 } else { 14.0 }))
            .child(
                div()
                    .flex()
                    .flex_col()
                    .gap(px(if compact { 2.0 } else { 8.0 }))
                    .child(
                        div().flex().flex_wrap().items_center().justify_between().gap_2()
                            .child(div().text_size(px(if compact { 22.0 } else { 26.0 })).font_weight(FontWeight::MEDIUM).child(text::TITLE))
                            .when(r.busy.is_none() && r.confirm.is_none(), |row| row.child(
                                secondary_button("pair-radio", "Pair remote", cx, |this, _, cx| {
                                    let r = &mut this.remotes;
                                    if r.busy.is_none() && r.confirm.is_none() && r.session.is_some() {
                                        r.radio = Some(radio::Screen::Review);
                                        cx.notify();
                                    }
                                }))),
                    )
                    .child(
                        div()
                            .text_color(theme::text_variant())
                            .line_height(px(22.0))
                            .child(if list.is_empty() {text::help(0)} else {
                                "Press a button to see it light up. Uncheck Listening to unpair a remote.".to_owned()
                            }),
                    ),
            )
            .child(top)
            .child(row)
            .child(footer(
                Some(div().flex().items_center().gap_3().child(back)
                    .when(r.busy.is_none() && (!self.narrow || self.upgrade.is_none()), |v| v.child(secondary_button(
                        "remote-install", if self.upgrade.is_some() || crate::handset::updates_only() {"Update remote"} else {"Install remote software"}, cx, |this, _, cx| this.open_handset(cx),
                    ))).into_any_element()),
                primary_button(
                    "remotes-done",
                    finish,
                    r.busy.is_none(),
                    cx,
                    |this, _, cx| {
                        if this.upgrade.is_some(){this.guide_to(upgrade::Stage::Summary,cx);}
                        else {this.remotes.stop();this.go_start(cx)}
                    },
                ),
            ))
            .into_any_element()
    }

    /// `HNG_DEMO` states of the remotes screen, with the simulated Hub.
    pub fn open_remotes_demo(&mut self, state: &str, window: &mut Window, cx: &mut Context<Self>) {
        sim::reset(matches!(state, "remotes-empty" | "remotes-keyboard"));
        if state == "remotes-keyboard" {
            sim::keyboard();
        }
        self.begin(Flow::Remotes, window, cx);
        if state == "remotes-hub" {
            return;
        }
        self.maintain
            .address
            .update(cx, |field, cx| field.set_text("192.168.1.50", cx));
        let host = Host::parse("192.168.1.50").expect("an address");
        self.account_demo(&host, cx);
        let r = &mut self.remotes;
        r.host = Some(host.clone());
        r.auth = Some(sim::auth());
        self.step = WORK;
        if state == "remotes-sign-in" {
            return;
        }
        let at = 10_000;
        if state != "remotes-live" {
            self.remotes.demo_clock = Some(at);
        }
        let mut list = sim::remotes();
        // Small groups keep each product visible at the default preview size.
        let models: &[&str] = match state {
            "remotes-elite" => &["elite", "950", "pro_2400"],
            "remotes-ultimate" => &["ultimate", "ultimate_one", "ultimate_home"],
            "remotes-buttons" => &["touch", "companion", "smart_control"],
            "remotes-fallback" => &["unknown"],
            "remotes-ps3-lit" => {
                list.rf.clear();
                list.apply_bt_status(&serde_json::json!({
                    "bd_remote": {"addr":"00:11:22:33:44:55", "connected":true}
                }));
                &[]
            }
            _ => &[],
        };
        if !models.is_empty() {
            list.bluetooth = None;
            list.rf.truncate(models.len());
            for (remote, id) in list.rf.iter_mut().zip(models) {
                let model = remotes::Model::from_rf_id(id);
                remote.model = model;
                remote.family = model.family();
                remote.name = model.name().to_owned();
            }
        }
        self.remotes_open(Session::simulated(host), list, cx);
        let r = &mut self.remotes;
        let press = |slot: Option<u8>, button: &str, source| KeyPress {
            slot,
            button: button.to_owned(),
            press: true,
            source,
        };
        match state {
            "remotes-elite" | "remotes-ultimate" | "remotes-buttons" => {
                for remote in &r.remotes.rf {
                    r.feedback
                        .key(remote, &press(None, "Select", KeySource::Rf), at - 80);
                }
            }
            "remotes-ps3-lit" => {
                if let Some(remote) = &r.remotes.ps3 {
                    r.feedback.key(
                        remote,
                        &press(None, "select", KeySource::Bluetooth),
                        at - 80,
                    );
                }
            }
            "remotes-pair" => r.radio = Some(radio::Screen::Review),
            "remotes-keyboard" => {
                let key = press(Some(4), "DirectionUp", KeySource::Rf);
                if let Some(remote) = r.remotes.who_pressed(&key) {
                    r.feedback.key(remote, &key, at - 80);
                }
            }
            "remotes-lit" => {
                let keys = [
                    (press(Some(1), "VolumeUp", KeySource::Rf), at - 80),
                    (press(None, "select", KeySource::Bluetooth), at - 900),
                ];
                for (key, when) in keys {
                    if let Some(remote) = r.remotes.who_pressed(&key) {
                        r.feedback.key(remote, &key, when);
                    }
                }
            }
            "remotes-unpair" => r.confirm = r.remotes.rf.get(1).map(|x| x.id.clone()),
            "remotes-ps3" => {
                r.busy = Some(Busy::Pairing);
                r.ps3_until = Some(at + PS3_SEARCH_MS);
                r.remotes.ps3_pairing = true;
            }
            "remotes-link-lost" => r.link_lost = true,
            _ => {}
        }
    }
}

/// One remote: its drawing, name, link and battery, the key heard, and its check.
/// How a remote's card is drawn.
struct Card {
    /// Being unpaired, or asked about.
    faded: bool,
    /// The unpair question is on it.
    confirming: bool,
    /// The drawing's height.
    height: f32,
}

fn remote_card(
    index: usize,
    remote: &Remote,
    feedback: &ButtonFeedback,
    now: u64,
    card: Card,
    cx: &mut Context<Setup>,
) -> impl IntoElement {
    let Card {
        faded,
        confirming,
        height,
    } = card;
    let display = remote.display_model();
    let design = display.design();
    let lights = &feedback.lights;
    let heard = lights.glow(&remote.id, now);
    let id = remote.id.clone();
    let drawing = remote_image(
        display,
        height,
        |key| key.names.iter().any(|n| lights.lit(&remote.id, n, now)),
        heard,
        faded,
    );
    let width = (design.aspect() * height).max(146.0) + 48.0;
    // the key heard last, in words: lit on the drawing too, or not on it at all
    let home = feedback.home_label(remote, now);
    let said = if remote.family == remotes::Family::SmartKeyboard {
        // The key itself lights. Do not repeat digits in the caption.
        None
    } else {
        lights
            .unplaced(&remote.id, now)
            .map(text::unplaced_key)
            .or_else(|| {
                design
                    .keys
                    .iter()
                    .flat_map(|k| k.names.iter())
                    .find(|n| lights.lit(&remote.id, n, now))
                    .map(|n| key_words(n))
            })
    };
    let chip_line = div().h(px(26.0)).flex().items_center().justify_center();
    let chip_line = match (home, heard > 0.0) {
        (home, true) => chip_line.child(status_chip(
            theme::primary(),
            home.or(said).as_deref().unwrap_or(text::HEARD),
            false,
        )),
        (Some(words), false) => chip_line.child(
            div()
                .text_size(px(12.0))
                .text_color(theme::text_variant())
                .child(words),
        ),
        _ => chip_line,
    };
    // Reuse the idle feedback line so the switch costs no extra card height.
    let chip_line = match text::layout_switch(remote) {
        Some(label) if !faded && heard == 0.0 => chip_line.child(
            div()
                .id(("remote-layout", index))
                .role(Role::Button)
                .aria_label(label)
                .focusable()
                .tab_stop(true)
                .cursor_pointer()
                .px_2()
                .rounded_full()
                .text_size(px(13.0))
                .text_color(theme::primary())
                .hover(|s| s.bg(theme::key()))
                .child(label)
                .on_click(cx.listener(move |this, _, _, cx| {
                    this.remotes.remotes.toggle_keyboard(&id);
                    cx.notify();
                })),
        ),
        _ => chip_line,
    };
    let unpair_id = remote.id.clone();
    div()
        .flex_none()
        .w(px(width))
        .flex()
        .flex_col()
        .items_center()
        .gap_1()
        .pt(px(14.0))
        .pb(px(10.0))
        .px(px(16.0))
        .rounded(px(theme::RADIUS_CARD))
        .bg(if heard > 0.0 {
            theme::running()
        } else {
            theme::card()
        })
        .border_1()
        .border_color(if heard > 0.0 {
            theme::primary_container()
        } else {
            theme::card()
        })
        .child(drawing)
        .child(
            div()
                .pt(px(4.0))
                .font_weight(FontWeight::MEDIUM)
                .text_center()
                .text_size(px(14.0))
                .line_height(px(18.0))
                .min_h(px(40.0))
                .child(remote.name.clone()),
        )
        .when_some(
            match remote.touchscreen {
                Some(TouchscreenFirmware::Unconfirmed) => Some("Firmware unconfirmed"),
                Some(TouchscreenFirmware::NeedsUsbUpdate) => Some("USB update needed"),
                _ => None,
            },
            |card, label| {
                card.child(
                    div()
                        .text_color(theme::warning())
                        .text_size(px(12.0))
                        .child(label),
                )
            },
        )
        .when(!confirming, |card| {
            card.child(
                div()
                    .min_h(px(36.0))
                    .line_height(px(18.0))
                    .text_size(px(12.0))
                    .text_color(theme::text_variant())
                    .text_center()
                    .child(text::status_line(remote)),
            )
        })
        .when(!confirming, |card| {
            card.child(chip_line).child(
                // at the card's foot, whatever the lines above take
                div().mt_auto().child(check_row(
                    ("remote-check", index),
                    !faded,
                    cx,
                    move |this, cx| this.remote_uncheck(unpair_id.clone(), cx),
                )),
            )
        })
        .when(confirming, |card| {
            card.child(div().mt_auto().child(confirm_box(cx)))
        })
}

/// "Listening" with its check: unchecking asks to unpair.
fn check_row(
    id: (&'static str, usize),
    on: bool,
    cx: &mut Context<Setup>,
    on_uncheck: impl Fn(&mut Setup, &mut Context<Setup>) + 'static,
) -> impl IntoElement {
    div()
        .id(id)
        .role(Role::CheckBox)
        .aria_label("Listening")
        .aria_toggled(if on { Toggled::True } else { Toggled::False })
        .focusable()
        .tab_stop(true)
        .flex()
        .items_center()
        .gap_2()
        .px(px(10.0))
        .py(px(6.0))
        .rounded_full()
        .cursor_pointer()
        .hover(|s| s.bg(theme::key()))
        .on_click(cx.listener(move |this, _, _, cx| {
            if on {
                on_uncheck(this, cx)
            }
        }))
        .child(
            div()
                .size(px(18.0))
                .rounded(px(5.0))
                .flex()
                .items_center()
                .justify_center()
                .text_size(px(12.0))
                .font_weight(FontWeight::BOLD)
                .when(on, |b| {
                    b.bg(theme::primary())
                        .text_color(theme::on_primary())
                        .child("✓")
                })
                .when(!on, |b| b.border_1().border_color(theme::text_variant())),
        )
        .child(div().text_size(px(13.0)).child("Listening"))
}

/// Asks before an unpair.
/// The unpair question, on the remote's card.
fn confirm_box(cx: &mut Context<Setup>) -> impl IntoElement {
    let (title, detail) = text::UNPAIR_SHORT;
    let button = |id: &'static str, label: &'static str, danger: bool| {
        div()
            .id(id)
            .role(Role::Button)
            .aria_label(label)
            .focusable()
            .tab_stop(true)
            .px(px(14.0))
            .py(px(8.0))
            .rounded_full()
            .text_size(px(14.0))
            .font_weight(FontWeight::MEDIUM)
            .cursor_pointer()
            .child(label)
            .when(danger, |b| {
                b.bg(theme::power_container())
                    .text_color(theme::error())
                    .hover(|s| s.opacity(0.9))
            })
            .when(!danger, |b| {
                b.bg(theme::key_raised())
                    .hover(|s| s.bg(theme::primary_container()))
            })
    };
    div()
        .flex()
        .flex_col()
        .items_center()
        .gap_2()
        .pt(px(4.0))
        .child(
            div()
                .font_weight(FontWeight::MEDIUM)
                .text_size(px(14.0))
                .text_color(theme::warning())
                .child(title),
        )
        .child(
            div()
                .text_size(px(12.0))
                .line_height(px(17.0))
                .text_center()
                .text_color(theme::text_variant())
                .child(detail),
        )
        .child(
            div()
                .flex()
                .gap_2()
                .pt(px(2.0))
                .child(
                    button("unpair-yes", text::UNPAIR, true)
                        .on_click(cx.listener(|this, _, _, cx| this.remote_unpair(cx))),
                )
                .child(button("unpair-no", text::KEEP, false).on_click(cx.listener(
                    |this, _, _, cx| {
                        this.remotes.confirm = None;
                        cx.notify();
                    },
                ))),
        )
}

/// Older firmware can pair directly. The Bluetooth status alone tells us
/// whether to offer pairing, even on Hubs without a plugin catalog.
fn can_pair_ps3(remotes: &Remotes) -> bool {
    remotes.ps3_supported && remotes.ps3.is_none()
}

/// The PS3 remote to pair: its outline, how, and Pair.
fn ps3_card(looking: bool, busy: bool, height: f32, cx: &mut Context<Setup>) -> impl IntoElement {
    let design = hng_core::hub::remotes::Family::Ps3.design();
    let width = design.aspect() * height + 48.0;
    let mut action = div().h(px(40.0)).flex().items_center().justify_center();
    action = if looking {
        action.child(status_chip(theme::primary(), "Looking…", true))
    } else {
        let pair = div()
            .id("pair-ps3")
            .role(Role::Button)
            .aria_label(text::PS3_PAIR)
            .px(px(22.0))
            .py(px(9.0))
            .rounded_full()
            .font_weight(FontWeight::MEDIUM)
            .child(text::PS3_PAIR);
        action.child(if busy {
            pair.bg(theme::key_raised())
                .text_color(theme::text_variant())
        } else {
            pair.focusable()
                .tab_stop(true)
                .bg(theme::primary())
                .text_color(theme::on_primary())
                .cursor_pointer()
                .hover(|s| s.opacity(0.9))
                .on_click(cx.listener(|this, _, _, cx| this.remote_pair_ps3(cx)))
        })
    };
    div()
        .flex_none()
        .w(px(width.max(212.0)))
        .flex()
        .flex_col()
        .items_center()
        .gap_1()
        .pt(px(14.0))
        .pb(px(10.0))
        .px(px(16.0))
        .rounded(px(theme::RADIUS_CARD))
        .border_1()
        .border_color(theme::divider())
        .child(remote_image(
            remotes::Model::Ps3,
            height * 0.72,
            |key| matches!(key.names[0], "start" | "select"),
            0.0,
            busy && !looking,
        ))
        .child(
            div()
                .pt(px(8.0))
                .font_weight(FontWeight::MEDIUM)
                .text_center()
                .child(text::PS3_TITLE),
        )
        .child(
            div()
                .text_size(px(12.0))
                .line_height(px(18.0))
                .text_color(theme::text_variant())
                .text_center()
                .child(if looking {
                    text::PS3_LOOKING
                } else {
                    text::PS3_HOW
                }),
        )
        .child(action)
}

/// The simulated Hub's remotes, in memory.
pub(super) mod sim {
    use super::*;
    use serde_json::{json, Value};

    #[cfg(test)]
    pub static TEST_FLOW: StdMutex<()> = StdMutex::new(());

    struct SimHub {
        rf: Vec<Value>,
        bluetooth: bool,
        ps3: bool,
        pairing: bool,
        /// Grows with each change, so the feed sends the new status.
        version: u64,
    }

    static HUB: StdMutex<SimHub> = StdMutex::new(SimHub {
        rf: Vec::new(),
        bluetooth: true,
        ps3: false,
        pairing: false,
        version: 0,
    });

    fn hub() -> std::sync::MutexGuard<'static, SimHub> {
        HUB.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn reset(empty: bool) {
        let mut h = hub();
        h.rf = if empty {
            Vec::new()
        } else {
            vec![
                json!({"slot": 1, "model": "companion", "model_name": "Harmony Companion",
                       "active": true, "remote_id": "sim-companion",
                       "battery": {"percent": 72, "charging": false}, "link": {"last_seen_s": 3}}),
                json!({"slot": 2, "model": "elite", "model_name": "Harmony Elite",
                       "active": true, "remote_id": "sim-elite", "sw_version":"4.0.2",
                       "battery": {"percent": 54, "charging": true}, "link": {"last_seen_s": 40}}),
                json!({"slot": 3, "model": "ultimate", "model_name": "Harmony Ultimate",
                       "active": true, "remote_id": "sim-ultimate",
                       "battery": {"percent": 88, "charging": false}, "link": {"last_seen_s": 12}}),
            ]
        };
        h.bluetooth = !empty;
        h.ps3 = false;
        h.pairing = false;
        h.version += 1;
    }

    pub fn keyboard() {
        let mut h = hub();
        h.rf.insert(
            0,
            json!({"slot":4, "active":true, "model":"smart_keyboard",
            "remote_id":"sim-keyboard", "link":{"last_seen_s":1}}),
        );
        h.version += 1;
    }

    pub fn auth() -> Auth {
        Auth {
            auth_enabled: true,
            authenticated: false,
            username: None,
            role: None,
        }
    }

    fn rf_status(h: &SimHub) -> Value {
        let slots: Vec<_> = (1..=6)
            .map(|slot| {
                h.rf.iter()
                    .find(|row| row["slot"] == slot)
                    .cloned()
                    .unwrap_or_else(|| json!({"slot":slot,"active":false}))
            })
            .collect();
        json!({"type": "rf_status", "running": true, "ok": true,
            "pairing_active": false, "ota":{"in_progress":false}, "slots": slots})
    }

    pub fn radio_status() -> Value {
        rf_status(&hub())
    }

    pub fn add_remote(slot: u8) {
        let mut h = hub();
        if remotes::available_slot(&rf_status(&h)).ok() == Some(slot) {
            h.rf.push(json!({"slot":slot,"model":"ultimate","active":true,
                "model_name":"Harmony Ultimate","remote_id":format!("sim-added-{slot}"),
                "sw_version":"4.0.2","link":{"last_seen_s":0}}));
            h.version += 1;
        }
    }

    fn bt_status(h: &SimHub) -> Value {
        let addr = |on: bool| if on { "00:11:22:33:44:55" } else { "" };
        json!({"type": "bt_status", "running": true, "target": addr(h.bluetooth),
               "remote": {"connected": h.bluetooth, "addr": addr(h.bluetooth)},
               "bd_remote": {"addr": addr(h.ps3), "connected": false, "pairing": h.pairing}})
    }

    pub fn remotes() -> Remotes {
        if hub().version == 0 {
            reset(false);
        }
        let h = hub();
        let mut r = Remotes::default();
        r.apply_rf_status(&rf_status(&h));
        r.apply_bt_status(&bt_status(&h));
        r
    }

    pub fn unpair(remote: &Remote) {
        let mut h = hub();
        match remote.kind {
            Kind::Rf { slot } => {
                h.rf.retain(|s| s.get("slot").and_then(Value::as_u64) != Some(slot.into()))
            }
            Kind::Bluetooth => h.bluetooth = false,
            Kind::Ps3 => h.ps3 = false,
        }
        h.version += 1;
    }

    /// The search finds the remote after a few seconds.
    pub fn pair_ps3() {
        {
            let mut h = hub();
            h.pairing = true;
            h.version += 1;
        }
        std::thread::spawn(|| {
            std::thread::sleep(Duration::from_secs(4));
            let mut h = hub();
            h.pairing = false;
            h.ps3 = true;
            h.version += 1;
        });
    }

    /// The simulated WebSocket: the snapshot, status changes, and a remote's keys pressed now
    /// and then, as someone trying them.
    pub(super) fn feed(out: Sender<Feed>, stop: Arc<AtomicBool>) {
        let script = [
            (Some(1), KeySource::Rf, "DirectionUp"),
            (Some(1), KeySource::Rf, "Select"),
            (Some(1), KeySource::Rf, "VolumeUp"),
            (Some(1), KeySource::Rf, "Ha1"),
            (Some(1), KeySource::Rf, "Ha2"),
            (Some(1), KeySource::Rf, "Ha3"),
            (Some(1), KeySource::Rf, "Ha4"),
            (Some(2), KeySource::Rf, "Play"),
            (Some(2), KeySource::Rf, "ChannelDown"),
            (None, KeySource::Bluetooth, "home"),
            (None, KeySource::Bluetooth, "netflix"),
            (None, KeySource::Bluetooth, "vol_up"),
            (Some(1), KeySource::Rf, "Number5"),
            (None, KeySource::Bluetooth, "triangle"),
            (Some(2), KeySource::Rf, "Live"),
        ];
        let mut seen = u64::MAX;
        let mut step = 0usize;
        let mut tick = 0u64;
        let _ = out.send(Feed::Back);
        while !stop.load(Ordering::Relaxed) {
            let (version, rf, bt) = {
                let h = hub();
                (h.version, rf_status(&h), bt_status(&h))
            };
            if version != seen {
                seen = version;
                let first = Event::Snapshot {
                    rf_status: Some(rf),
                    bt_status: Some(bt),
                };
                if out.send(Feed::Event(first)).is_err() {
                    return;
                }
            }
            if tick.is_multiple_of(9) {
                let (slot, source, button) = script[step % script.len()];
                step += 1;
                let key = |press| KeyPress {
                    slot,
                    button: button.to_owned(),
                    press,
                    source,
                };
                let _ = out.send(Feed::Event(Event::Key(key(true))));
                std::thread::sleep(Duration::from_millis(220));
                let _ = out.send(Feed::Event(Event::Key(key(false))));
            }
            tick += 1;
            std::thread::sleep(Duration::from_millis(100));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_hub_with_builtin_ps3_support_can_pair_without_plugins() {
        use serde_json::json;
        let mut list = Remotes::default();
        assert!(!can_pair_ps3(&list));
        list.apply_bt_status(&json!({"bd_remote":{"pairing":false}}));
        assert!(can_pair_ps3(&list));
        assert_eq!(remotes::api::pair_ps3().path, "/api/bt-bd-remote");
        list.apply_bt_status(&json!({"bd_remote":{"addr":"01:02:03:04:05:06"}}));
        assert!(!can_pair_ps3(&list));
    }

    #[test]
    fn firmware_notice_only_flags_the_affected_remotes() {
        let mut list = Remotes::default();
        let mut status = serde_json::json!({"slots":[
            {"slot":1,"active":true,"model":"companion"},
            {"slot":2,"active":true,"model":"ultimate_one","sw_version":"unknown"},
            {"slot":3,"active":true,"model":"elite","sw_version":"4.0.2"}
        ]});
        list.apply_rf_status(&status);
        let warning = firmware_notice(&list).unwrap();
        assert!(warning.title.contains("Ultimate One"));
        assert!(warning.detail.contains("separate installation"));
        status["slots"][2]["needs_usb"] = serde_json::json!(true);
        list.apply_rf_status(&status);
        assert!(firmware_notice(&list).unwrap().title.contains("remotes"));
        status["slots"][1]["sw_version"] = serde_json::json!("4.0.2");
        list.apply_rf_status(&status);
        assert!(firmware_notice(&list).unwrap().detail.contains("USB"));
        status["slots"][2]["needs_usb"] = serde_json::json!(false);
        list.apply_rf_status(&status);
        assert!(firmware_notice(&list).is_none());
    }

    #[test]
    fn companion_feedback_follows_the_latest_press_and_keeps_raw_rf_keys() {
        let mut list = Remotes::default();
        list.apply_rf_status(&serde_json::json!({
            "running": true, "slots": [
                {"slot": 1, "active": true, "model": "companion"},
                {"slot": 2, "active": true, "model": "elite"}
            ]
        }));
        let mut feedback = ButtonFeedback::default();
        let mut now = 0;
        for (button, label) in [
            ("Ha1", "Light 1 · HA1"),
            ("Ha2", "Light 2 · HA2"),
            ("Ha3", "Plug 1 · HA3"),
            ("Ha4", "Plug 2 · HA4"),
        ] {
            let mut key = KeyPress {
                source: KeySource::Rf,
                slot: Some(1),
                button: button.into(),
                press: true,
            };
            let remote = list.who_pressed(&key).unwrap();
            feedback.key(remote, &key, now);
            for name in ["Ha1", "Ha2", "Ha3", "Ha4"] {
                assert_eq!(feedback.lights.lit(&remote.id, name, now), button == name);
            }
            assert_eq!(feedback.home_label(remote, now).as_deref(), Some(label));
            key.press = false;
            feedback.key(remote, &key, now + 50);
            now += remotes::GLOW_MS;
            assert!(!feedback.lights.lit(&remote.id, button, now));
            assert_eq!(
                feedback.home_label(remote, now),
                Some(format!("Last · {label}"))
            );
            key.slot = Some(2);
            key.press = true;
            let elite = list.who_pressed(&key).unwrap();
            feedback.key(elite, &key, now);
            assert_eq!(feedback.home_label(elite, now), None);
        }
        let key = KeyPress {
            source: KeySource::Rf,
            slot: Some(1),
            button: "RockerUp".into(),
            press: true,
        };
        let remote = list.who_pressed(&key).unwrap();
        feedback.key(remote, &key, now);
        assert_eq!(feedback.home_label(remote, now), None);
    }

    #[test]
    fn companion_presses_keep_their_ids_positions_and_last_label() {
        let mut list = Remotes::default();
        list.apply_rf_status(&serde_json::json!({"slots":[
            {"slot":1,"model":"companion","model_name":"My Smart remote","active":true},
            {"slot":2,"model":"elite","active":true}
        ]}));
        let event = |slot: u8, button: &str, action: &str| {
            let message = serde_json::json!({"type":"button","source":"remote_rf","slot":slot,
                "button":button,"action":action});
            let Event::Key(key) = parse_event(&message.to_string()) else {
                panic!("missing key")
            };
            assert_eq!(key.button, button);
            key
        };
        let mut feedback = ButtonFeedback::default();
        for (i, (id, expected, x, y)) in [
            ("Ha1", "Light 1 · HA1", 12.0, 54.0),
            ("Ha2", "Light 2 · HA2", 12.0, 70.0),
            ("Ha3", "Plug 1 · HA3", 63.0, 54.0),
            ("Ha4", "Plug 2 · HA4", 63.0, 70.0),
        ]
        .into_iter()
        .enumerate()
        {
            let now = i as u64 * 2000;
            let press = event(1, id, "press");
            let remote = list.who_pressed(&press).unwrap();
            assert_eq!(remote.name, "My Smart remote");
            feedback.key(remote, &press, now);
            let design = remote.model.design();
            let lit: Vec<_> = design
                .keys
                .iter()
                .filter(|k| {
                    k.names
                        .iter()
                        .any(|n| feedback.lights.lit(&remote.id, n, now))
                })
                .collect();
            assert_eq!(lit.len(), 1);
            assert_eq!(lit[0].names[0], id);
            assert_eq!((lit[0].rect.x, lit[0].rect.y), (x, y));
            assert_eq!(feedback.home_label(remote, now).as_deref(), Some(expected));
            feedback.key(remote, &event(1, id, "release"), now + 40);
            assert!(!feedback.lights.lit(&remote.id, id, now + 400));
            assert_eq!(
                feedback.home_label(remote, now + 400).as_deref(),
                Some(expected)
            );
            assert_eq!(
                feedback.home_label(remote, now + 1800),
                Some(format!("Last · {expected}"))
            );
        }
        let companion = &list.rf[0];
        let elite = &list.rf[1];
        // Two overlapping highlights must show the most recent press, even after a late release.
        feedback.key(companion, &event(1, "Ha3", "press"), 8100);
        feedback.key(companion, &event(1, "Ha2", "press"), 8120);
        feedback.key(companion, &event(1, "Ha3", "release"), 8140);
        feedback.key(elite, &event(2, "Ha2", "press"), 8150);
        assert_eq!(
            feedback.home_label(companion, 8160).as_deref(),
            Some("Light 2 · HA2")
        );
        assert_eq!(feedback.home_label(elite, 8160), None);
        assert_eq!(feedback.home_label(elite, 10_000), None);
        feedback.retain_paired(&Remotes::default());
        assert_eq!(feedback.home_label(companion, 10_000), None);
    }

    #[test]
    fn the_simulated_hub_unpairs_and_pairs() {
        let _guard = sim::TEST_FLOW.lock().unwrap_or_else(|e| e.into_inner());
        sim::reset(false);
        let r = sim::remotes();
        assert_eq!(r.list().len(), 4, "three RF remotes and the Bluetooth one");
        assert!(r.ps3_supported && r.ps3.is_none());
        sim::unpair(&r.rf[1]);
        assert_eq!(sim::remotes().rf.len(), 2);
        assert_eq!(remotes::available_slot(&sim::radio_status()).unwrap(), 2);
        sim::add_remote(1);
        assert_eq!(sim::remotes().rf.len(), 2, "occupied slot was preserved");
        sim::add_remote(2);
        let after = sim::remotes();
        assert_eq!(after.rf.len(), 3);
        assert_eq!(after.rf[0].id, r.rf[0].id);
        assert_eq!(after.rf[1].id, "sim-added-2");
        assert_eq!(after.rf[2].id, r.rf[2].id);
        assert!(after.bluetooth.is_some());
        sim::keyboard();
        let r = sim::remotes();
        assert_eq!(&r.rf[..after.rf.len()], after.rf.as_slice());
        let keyboard = r.rf.iter().find(|r| r.id == "sim-keyboard").unwrap();
        assert_eq!(keyboard.family, remotes::Family::SmartKeyboard);
        assert_eq!(keyboard.kind, Kind::Rf { slot: 4 });
        sim::reset(true);
        assert!(sim::remotes().list().is_empty());
    }
}
