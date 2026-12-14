//! Explicit Hub listening window for a Harmony remote. The Hub closes it itself.
use super::*;
use remotes::RadioError;
use serde_json::Value;

const WINDOW: u64 = 30;

pub(super) enum Screen {
    Review,
    Starting,
    Listening(u64),
}

fn search_error(error: RadioError) -> Stop {
    let detail = match error {
        RadioError::Request(RemotesError::Hub(Problem::SignInNeeded)) => {
            "Go back and sign in to the Hub as an administrator.".to_owned()
        }
        RadioError::Request(RemotesError::Hub(Problem::Refused { status: 409, .. })) => {
            "The slot is occupied or an update is running. Check the list before trying again."
                .to_owned()
        }
        RadioError::Request(_) => {
            "Check the Hub connection and remote list. Wait 30 seconds before trying again."
                .to_owned()
        }
        other => other.to_string(),
    };
    Stop::new("Couldn’t confirm the search", detail)
}

#[derive(Debug, PartialEq)]
enum Progress {
    Waiting,
    Confirmed,
    TimedOut,
}

/// Use a fresh snapshot, never a stale card or the acknowledgement of a POST.
fn progress(slot: u8, status: Option<&Value>, elapsed: u64) -> Progress {
    if let Some(status) = status {
        if status["running"] == true
            && status["ok"] == true
            && status["slots"].as_array().is_some_and(|rows| {
                rows.iter()
                    .any(|row| row["slot"] == slot && row["active"] == true)
            })
        {
            return Progress::Confirmed;
        }
    }
    if elapsed >= WINDOW {
        Progress::TimedOut
    } else {
        Progress::Waiting
    }
}

impl Setup {
    fn start_radio_search(&mut self, cx: &mut Context<Self>) {
        let r = &mut self.remotes;
        let Some(session) = r.session.clone() else {
            return;
        };
        if !matches!(r.radio, Some(Screen::Review)) || r.busy.is_some() {
            return;
        }
        r.problem = None;
        r.notice = None;
        r.radio = Some(Screen::Starting);
        let simulated = self.backend == Backend::Simulated;
        // Own this separately from the live feed. Leaving the Hub cancels pending UI updates.
        r.radio_task = Some(cx.spawn(async move |this,cx| {
            let target = session.clone();
            let result = cx.background_executor().spawn(async move {
                if simulated { remotes::available_slot(&sim::radio_status()) }
                else { remotes::pair_rf(&target) }
            }).await;
            let slot = match result {
                Ok(slot) => slot,
                Err(e) => {
                    let _ = this.update(cx, |this,cx| {
                        this.remotes.radio = None;
                        this.remotes.problem = Some(search_error(e));
                        cx.notify();
                    });
                    return;
                }
            };
            let started = Instant::now();
            let mut last_poll = 0;
            loop {
                let elapsed = started.elapsed().as_secs();
                if this.update(cx, |this,cx| {
                    this.remotes.radio = Some(Screen::Listening(WINDOW.saturating_sub(elapsed)));
                    cx.notify();
                }).is_err() { return; }
                if elapsed >= last_poll + 2 || elapsed >= WINDOW {
                    last_poll = elapsed;
                    let target = session.clone();
                    let snapshot = cx.background_executor().spawn(async move {
                        if simulated {
                            if elapsed >= 4 { sim::add_remote(slot); }
                            Some(sim::radio_status())
                        } else {
                            remotes::radio_status(&target).ok()
                        }
                    }).await;
                    let outcome = progress(slot,snapshot.as_ref(),elapsed);
                    if outcome != Progress::Waiting {
                        let _ = this.update(cx, |this,cx| {
                            let r = &mut this.remotes;
                            r.radio = None;
                            if let (Progress::Confirmed,Some(status)) = (outcome, snapshot) {
                                r.remotes.apply_rf_status(&status);
                                r.feedback.retain_paired(&r.remotes);
                                r.notice = Some(format!("Remote added in slot {slot}. Press a button to check it."));
                            } else {
                                r.problem = Some(Stop::new("Pairing wasn’t confirmed",
                                    "Check the remote list and your Wi-Fi connection. If the remote is missing, wake it and choose Pair remote again."));
                            }
                            cx.notify();
                        });
                        return;
                    }
                }
                cx.background_executor().timer(Duration::from_secs(1)).await;
            }
        }));
        cx.notify();
    }

    pub(super) fn radio_view(&self, screen: &Screen, cx: &mut Context<Self>) -> AnyElement {
        let host = self
            .remotes
            .session
            .as_ref()
            .map(|s| s.host.as_str())
            .unwrap_or_default();
        let review = matches!(screen, Screen::Review);
        let title = match screen {
            Screen::Review => format!("Pair a remote with {host}?"),
            Screen::Starting => "Checking for a free slot…".to_owned(),
            Screen::Listening(0) => "Checking the remote list…".to_owned(),
            Screen::Listening(left) => format!("Listening for a remote · {left}s"),
        };
        let back = review.then(|| {
            secondary_button("radio-back", "Back", cx, |this, _, cx| {
                this.remotes.radio = None;
                cx.notify();
            })
            .into_any_element()
        });
        step_layout(self.narrow, hub_illustration(HubLook::Live), title,
            if review {"If the remote already works, go back and test a button. Otherwise, put only the intended remote in pairing mode. The Hub listens for 30 seconds."}
            else {"Keep the remote close to the Hub. Setup will check the remote list for you."},
            div().flex().flex_col().gap_3()
                .child(notice_card(theme::primary(), "Touchscreen with Harmony-NG",
                    "Open Settings → System → RF Pairing & Link. Select Start Pairing to Hub, then start the search here."))
                .child(notice_card(theme::primary(), "Companion or Smart Control",
                    "Start the search here, then hold Menu and Mute together until the light flashes rapidly.")),
            footer(back,primary_button("radio-search", if review {"Start search"} else {"Searching…"},review,cx,
                |this,_,cx| this.start_radio_search(cx))))
            .into_any_element()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn pairing_requires_the_selected_slot_to_become_active() {
        let wrong = json!({"running":true,"ok":true,"slots":[{"slot":1,"active":true},{"slot":2,"active":false}]});
        let paired = json!({"running":true,"ok":true,"slots":[{"slot":2,"active":true}]});
        assert_eq!(
            progress(2, Some(&json!({"status":"pairing_started"})), 0),
            Progress::Waiting
        );
        assert_eq!(progress(2, Some(&wrong), 4), Progress::Waiting);
        assert_eq!(progress(2, None, 29), Progress::Waiting);
        assert_eq!(progress(2, None, 30), Progress::TimedOut);
        assert_eq!(progress(2, Some(&wrong), 31), Progress::TimedOut);
        assert_eq!(progress(2, Some(&paired), 30), Progress::Confirmed);
    }
}
