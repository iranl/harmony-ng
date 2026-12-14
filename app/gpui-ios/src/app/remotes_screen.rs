//! Handset management for the Hub overview and settings. The shared remotes
//! crate supplies the models, drawings, key feedback and Bluetooth requests.

mod pairing;
mod view;

use std::time::{Duration, Instant};

use gpui::{Context, Div, FontWeight, ParentElement, Styled, Task, div, prelude::*, px};
use hng_remotes::api::{self, Problem};
use hng_remotes::text;
use hng_remotes::{Event as RemoteEvent, KeyPress, Kind, Lights, Model, Remotes};

use super::{HngApp, Screen};
use crate::hub::Hub;
use crate::live::{self, Event, Live};
use crate::remote_art::key_words;
use crate::theme;
use crate::ui;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Busy {
    Looking,
    Radio,
    Unpairing(String),
    Pairing,
}

/// A title and the sentence under it.
#[derive(Debug, Clone)]
pub struct Stop {
    pub title: String,
    pub detail: String,
    /// The Hub wants an admin's sign-in.
    pub sign_in: bool,
}

pub struct RemotesScreen {
    remotes: Remotes,
    lights: Lights,
    /// The list has been read.
    loaded: bool,
    busy: Option<Busy>,
    problem: Option<Stop>,
    notice: Option<String>,
    /// The remote whose unpairing waits for an answer.
    radio_prompt: bool,
    confirm: Option<String>,
    link: Option<bool>,
    bt_issue: Option<Stop>,
    pair_started: Option<u64>,
    pair_task: Option<Task<()>>,
    last_keys: std::collections::HashMap<String, String>,
    started: Instant,
    live: Option<Live>,
    tasks: Vec<Task<()>>,
    /// Redraws while a key is lit or a remote glows.
    ticker: Option<Task<()>>,
}

impl RemotesScreen {
    pub fn new() -> Self {
        RemotesScreen {
            remotes: Remotes::default(),
            lights: Lights::default(),
            loaded: false,
            busy: None,
            problem: None,
            notice: None,
            radio_prompt: false,
            confirm: None,
            link: None,
            bt_issue: None,
            pair_started: None,
            pair_task: None,
            last_keys: Default::default(),
            started: Instant::now(),
            live: None,
            tasks: Vec::new(),
            ticker: None,
        }
    }

    fn now(&self) -> u64 {
        self.started.elapsed().as_millis() as u64
    }

    fn record_key(&mut self, key: &KeyPress, now: u64) -> bool {
        let Some(remote) = self.remotes.who_pressed(key) else {
            return false;
        };
        if remote.display_model() == Model::SmartKeyboard {
            // A key may light briefly. Never keep a typed digit in the last-key label.
            self.last_keys.remove(&remote.id);
        } else if key.press {
            // Only the feedback text is model-specific. Lights match the original RF name.
            let name = match (remote.model, key.button.as_str()) {
                (Model::Companion, "Ha1") => "Light 1 · HA1".into(),
                (Model::Companion, "Ha2") => "Light 2 · HA2".into(),
                (Model::Companion, "Ha3") => "Plug 1 · HA3".into(),
                (Model::Companion, "Ha4") => "Plug 2 · HA4".into(),
                (_, "select") if remote.kind == Kind::Ps3 => "Enter".into(),
                _ => key_words(&key.button),
            };
            self.last_keys.insert(remote.id.clone(), name);
        }
        self.lights.key(remote, key, now);
        true
    }

    /// Leaves the screen: the socket and the work end.
    pub(super) fn stop(&mut self) {
        self.lights = Lights::default();
        self.live = None;
        self.tasks.clear();
        self.ticker = None;
        self.busy = None;
        self.confirm = None;
        self.pair_started = None;
        self.pair_task = None;
    }
}

fn stop_for(problem: &Problem, doing: &str) -> Stop {
    let m = text::problem(problem, doing);
    Stop {
        title: m.title,
        detail: m.detail,
        sign_in: *problem == Problem::SignInNeeded,
    }
}

fn unreachable(e: &str) -> Stop {
    Stop {
        title: "Hub unavailable".into(),
        detail: format!("{e}. Check that it is on and on this Wi-Fi, then try again."),
        sign_in: false,
    }
}

fn require_access(status: u16) -> Result<(), Stop> {
    let (title, detail) = match status {
        401 => ("Sign in again", "Your Hub session ended."),
        403 => (
            "Administrator required",
            "Sign in as a Hub administrator to manage remotes.",
        ),
        _ => return Ok(()),
    };
    Err(Stop {
        title: title.into(),
        detail: detail.into(),
        sign_in: true,
    })
}

/// One of the crate's requests: its JSON, or why not.
fn send(hub: &Hub, call: api::Call, doing: &str) -> Result<serde_json::Value, Stop> {
    let (status, body) = hub.raw(&call).map_err(|e| unreachable(&e))?;
    require_access(status)?;
    api::read(status, &body).map_err(|p| stop_for(&p, doing))
}

/// The remotes the Hub knows: its RF and Bluetooth status.
fn list(hub: &Hub) -> Result<(Remotes, Option<Stop>), Stop> {
    let mut remotes = Remotes::default();
    remotes.apply_rf_status(&send(hub, api::rf_status(), "list its remotes")?);
    let issue = match pairing::status(hub) {
        Ok(bt) => {
            remotes.apply_bt_status(&bt);
            None
        }
        Err(stop) if stop.sign_in => return Err(stop),
        Err(stop) => Some(stop),
    };
    Ok((remotes, issue))
}

impl HngApp {
    pub(super) fn open_remotes(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        self.leave_remote();
        self.screen = Screen::Remotes;
        let r = &mut self.remotes;
        *r = RemotesScreen::new();
        r.busy = Some(Busy::Looking);
        cx.notify();

        let reader = hub.clone();
        r.tasks.push(cx.spawn(async move |this, cx| {
            let found = cx.background_spawn(async move { list(&reader) }).await;
            this.update(cx, |this, cx| {
                let r = &mut this.remotes;
                r.busy = None;
                match found {
                    Ok((list, issue)) => {
                        r.remotes = list;
                        r.bt_issue = issue;
                        r.loaded = true;
                        if r.remotes.ps3_pairing && r.remotes.ps3.is_none() {
                            this.watch_pairing(cx);
                        }
                    }
                    Err(stop) => r.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        }));

        // Keys and changes come on the Hub's socket; any session may follow it.
        let (live, events) = live::follow(&hub);
        r.live = Some(live);
        r.tasks.push(cx.spawn(async move |this, cx| {
            while let Ok(event) = events.recv().await {
                if this
                    .update(cx, |this, cx| this.remotes_event(event, cx))
                    .is_err()
                {
                    return;
                }
            }
        }));
    }

    pub(super) fn close_remotes(&mut self, cx: &mut Context<Self>) {
        self.remotes.stop();
        if std::mem::take(&mut self.home.remotes_from_home) {
            self.show_remote(cx);
        } else {
            self.open_hub_page(cx);
        }
    }

    fn remotes_event(&mut self, event: Event, cx: &mut Context<Self>) {
        let r = &mut self.remotes;
        let now = r.now();
        match event {
            Event::Connected => r.link = Some(true),
            Event::Disconnected => r.link = Some(false),
            Event::Unauthorized => return self.session_rejected(cx),
            Event::Forbidden => {
                r.stop();
                super::announce_status(&crate::hub::HubError::Status(403, String::new()));
                r.problem = require_access(403).err();
                r.loaded = false;
            }
            Event::Remotes(RemoteEvent::Key(key)) => {
                if r.record_key(&key, now) {
                    self.remotes_tick(cx);
                }
            }
            Event::Remotes(event) => {
                // the snapshot of a session that cannot read the remotes holds none
                if r.loaded {
                    let had_ps3 = r.remotes.ps3.is_some();
                    let was_pairing = r.remotes.ps3_pairing;
                    r.remotes.apply(&event);
                    if !had_ps3 && r.remotes.ps3.is_some() {
                        r.bt_issue = None;
                        if r.busy == Some(Busy::Pairing)
                            || r.busy.is_none()
                                && !r.problem.as_ref().is_some_and(|stop| stop.sign_in)
                        {
                            r.finish_pair(Ok(()));
                        }
                    } else if had_ps3 && r.remotes.ps3.is_none() {
                        r.last_keys.remove("ps3");
                        r.notice = None;
                    }
                    if r.confirm
                        .as_ref()
                        .is_some_and(|id| r.remotes.get(id).is_none())
                    {
                        r.confirm = None;
                    }
                    // Another client can start the same discovery. Follow it
                    // without sending a second pairing request.
                    if !was_pairing && r.remotes.ps3_pairing && r.can_pair() {
                        r.problem = None;
                        r.notice = None;
                        self.watch_pairing(cx);
                    }
                }
            }
            _ => return,
        }
        cx.notify();
    }

    /// Redraws every frame while something is lit, then stops.
    fn remotes_tick(&mut self, cx: &mut Context<Self>) {
        if self.remotes.ticker.is_some() {
            return;
        }
        self.remotes.ticker = Some(cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor()
                    .timer(Duration::from_millis(33))
                    .await;
                let going = this.update(cx, |this, cx| {
                    let r = &mut this.remotes;
                    let now = r.now();
                    // one more frame after the last light, to draw it dark
                    let going = r.lights.active(now.saturating_sub(100));
                    r.lights.expire(now);
                    cx.notify();
                    going
                });
                if !matches!(going, Ok(true)) {
                    if let Ok(()) = this.update(cx, |this, _| this.remotes.ticker = None) {}
                    return;
                }
            }
        }));
    }

    fn pair_radio(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let r = &mut self.remotes;
        if !r.radio_prompt || r.busy.is_some() || r.remotes.ps3_pairing || !r.loaded {
            return;
        }
        r.radio_prompt = false;
        r.busy = Some(Busy::Radio);
        r.notice = Some("Hold Menu and Mute together or open RF Pairing on the remote.".into());
        r.problem = None;
        r.tasks.push(cx.spawn(async move |this, cx| {
            let reader = hub.clone();
            let start = cx
                .background_spawn(async move {
                    use hng_remotes::radio::{SlotError, available_slot};
                    let snapshot = send(&reader, api::rf_status(), "check radio slots")?;
                    let slot = available_slot(&snapshot).map_err(|e| Stop {
                        title: "Cannot start pairing".into(),
                        detail: match e {
                            SlotError::Busy => "Another remote operation is in progress.",
                            SlotError::Full => "All six radio slots are occupied.",
                            SlotError::Status => "Could not verify the Hub’s radio slots.",
                        }
                        .into(),
                        sign_in: false,
                    })?;
                    let reply = send(
                        &reader,
                        api::pair_rf(slot).expect("validated slot"),
                        "pair remote",
                    )?;
                    if reply["status"] != "pairing_started" {
                        return Err(unreachable(
                            "Pairing was not confirmed. Refresh before retrying.",
                        ));
                    }
                    Ok(slot)
                })
                .await;
            let mut result = start.clone().map(|_| None);
            if let Ok(slot) = start {
                for _ in 0..34 {
                    cx.background_executor().timer(Duration::from_secs(1)).await;
                    let reader = hub.clone();
                    match cx.background_spawn(async move { list(&reader) }).await {
                        Ok((list, issue))
                            if list
                                .rf
                                .iter()
                                .any(|remote| remote.kind == Kind::Rf { slot }) =>
                        {
                            result = Ok(Some((list, issue)));
                            break;
                        }
                        Err(e) => {
                            result = Err(e);
                            break;
                        }
                        _ => {}
                    }
                }
            }
            this.update(cx, |this, cx| {
                if !this.hub.as_ref().is_some_and(|h| h.same_connection(&hub)) {
                    return;
                }
                let r = &mut this.remotes;
                r.busy = None;
                r.notice = None;
                match result {
                    Ok(Some((list, issue))) => {
                        r.remotes = list;
                        r.bt_issue = issue;
                        r.notice = Some("Harmony remote paired".into());
                    }
                    Ok(None) => {
                        r.notice = Some("No new remote confirmed. Refresh before retrying.".into())
                    }
                    Err(e) => r.problem = Some(e),
                }
                cx.notify();
            })
            .ok();
        }));
        cx.notify();
    }

    fn remote_uncheck(&mut self, id: String, cx: &mut Context<Self>) {
        if self.remotes.busy.is_none() && self.remotes.confirm.is_none() {
            self.remotes.confirm = Some(id);
            self.remotes.notice = None;
            cx.notify();
        }
    }

    fn remote_unpair(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let r = &mut self.remotes;
        if r.busy.is_some() {
            return;
        }
        let Some(id) = r.confirm.take() else { return };
        let Some(remote) = r.remotes.get(&id).cloned() else {
            return;
        };
        r.tasks.retain(|t| !t.is_ready());
        r.busy = Some(Busy::Unpairing(id));
        r.problem = None;
        let gone = remote.clone();
        r.tasks.push(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move {
                    send(&hub, api::unpair(&gone), "unpair it")?;
                    list(&hub)
                })
                .await;
            this.update(cx, |this, cx| {
                let r = &mut this.remotes;
                r.busy = None;
                match result {
                    Ok((list, issue)) => {
                        r.remotes = list;
                        r.bt_issue = issue;
                        r.last_keys.remove(&remote.id);
                        r.notice = Some(text::unpaired(&remote.name));
                    }
                    Err(stop) => r.problem = Some(stop),
                }
                cx.notify();
            })
            .ok();
        }));
        cx.notify();
    }

    fn remote_pair_ps3(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let r = &mut self.remotes;
        if !r.can_pair() {
            return;
        }
        r.busy = Some(Busy::Pairing);
        r.problem = None;
        r.notice = None;
        crate::haptics::tap();
        r.pair_task = Some(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move { pairing::start(&hub) })
                .await;
            this.update(cx, |this, cx| {
                match result {
                    Ok(pairing::Start::Searching) => this.watch_pairing(cx),
                    Ok(pairing::Start::Unavailable(issue)) => {
                        this.remotes.pair_task = None;
                        this.remotes.busy = None;
                        this.remotes.bt_issue = Some(issue);
                    }
                    Err(stop) => this.remotes.finish_pair(Err(stop)),
                }
                cx.notify();
            })
            .ok();
        }));
        cx.notify();
    }

    /// A Hub may send no WebSocket updates while searching. Poll only during
    /// registration. Leaving the page or receiving a successful event drops the task.
    fn watch_pairing(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let r = &mut self.remotes;
        r.busy = Some(Busy::Pairing);
        r.pair_started = Some(r.now());
        r.pair_task = Some(cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor().timer(Duration::from_secs(1)).await;
                let reader = hub.clone();
                let result = cx
                    .background_spawn(async move { pairing::status(&reader) })
                    .await;
                let waiting = this.update(cx, |this, cx| {
                    let r = &mut this.remotes;
                    r.check_pair(r.now(), result);
                    cx.notify();
                    r.busy == Some(Busy::Pairing)
                });
                if !matches!(waiting, Ok(true)) {
                    break;
                }
            }
        }));
    }
}

/// A card with an icon, a title and the sentence under it.
pub(super) fn note_card(
    icon: &'static str,
    title: impl Into<gpui::SharedString>,
    detail: impl Into<gpui::SharedString>,
) -> Div {
    div()
        .flex()
        .gap_3()
        .p_4()
        .rounded(px(20.))
        .bg(theme::card())
        .child(ui::icon(icon, 22., theme::muted()))
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .flex_col()
                .gap_1()
                .child(div().font_weight(FontWeight::MEDIUM).child(title.into()))
                .child(ui::subtitle(detail)),
        )
}

/// A dot and a line.
pub(super) fn status_line(color: gpui::Hsla, line: impl Into<gpui::SharedString>) -> Div {
    div()
        .flex()
        .items_center()
        .gap_2()
        .child(ui::dot(color))
        .child(div().flex_1().min_w_0().child(ui::subtitle(line)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use hng_remotes::{GLOW_MS, KeySource};
    use serde_json::json;

    #[test]
    fn keyboard_feedback_is_transient_even_in_a_manual_layout() {
        let mut screen = RemotesScreen::new();
        screen.remotes.apply_rf_status(&json!({"slots":[
            {"slot": 1, "active": true, "model": "unknown"},
            {"slot": 4, "active": true, "model": "smart_keyboard"}
        ]}));
        let id = screen.remotes.rf[0].id.clone();
        screen.remotes.toggle_keyboard(&id);
        for slot in [1, 4] {
            let key = KeyPress {
                source: KeySource::Rf,
                slot: Some(slot),
                button: "Number1".into(),
                press: true,
            };
            let id = screen.remotes.who_pressed(&key).unwrap().id.clone();
            assert!(screen.record_key(&key, 80));
            assert!(screen.lights.lit(&id, "Number1", 85));
            assert!(!screen.last_keys.contains_key(&id));
            let key = KeyPress {
                button: "DirectionUp".into(),
                ..key
            };
            assert!(screen.record_key(&key, 90));
            assert!(screen.lights.lit(&id, "DirectionUp", 95));
            assert!(!screen.last_keys.contains_key(&id));
        }
        screen.stop();
        assert!(!screen.lights.active(96));
    }

    #[test]
    fn companion_feedback_keeps_the_raw_key_and_last_label_after_release() {
        let mut screen = RemotesScreen::new();
        screen.remotes.apply_rf_status(&json!({
            "running": true,
            "slots": [
                {"slot": 1, "active": true, "model": "companion"},
                {"slot": 2, "active": true, "model": "elite"}
            ]
        }));
        let mut now = 0;
        for (slot, button, label) in [
            (1, "Ha1", "Light 1 · HA1"),
            (1, "Ha2", "Light 2 · HA2"),
            (1, "Ha3", "Plug 1 · HA3"),
            (1, "Ha4", "Plug 2 · HA4"),
            (1, "RockerUp", "Rocker up"),
            (2, "Ha2", "Ha2"),
            (2, "Ha3", "Ha3"),
        ] {
            let mut key = KeyPress {
                source: KeySource::Rf,
                slot: Some(slot),
                button: button.into(),
                press: true,
            };
            let id = screen.remotes.who_pressed(&key).unwrap().id.clone();
            assert!(screen.record_key(&key, now));
            for name in ["Ha1", "Ha2", "Ha3", "Ha4", "RockerUp"] {
                assert_eq!(screen.lights.lit(&id, name, now), name == button);
            }
            assert_eq!(screen.last_keys[&id], label);
            key.press = false;
            assert!(screen.record_key(&key, now + 50));
            now += GLOW_MS;
            assert!(!screen.lights.lit(&id, button, now));
            assert_eq!(screen.lights.glow(&id, now), 0.);
            assert_eq!(screen.last_keys[&id], label);
        }
    }
}
