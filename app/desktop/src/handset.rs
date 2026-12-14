//! Touchscreen software is installed independently of RF pairing and Hub discovery.
use super::*;
use hng_core::hub::remotes::Model;
use hng_core::remote::{Handset, State};

pub enum Page {
    Connect,
    Checking,
    Ready(Handset),
    Converting(String),
    Installing(String),
    Done(Handset),
    Problem(String, String),
}

/// A note about the last check from Start or the current Hub review. Never reuse a handset token
/// when opening a fresh check, or infer readiness for other remotes.
#[derive(Default, Debug, PartialEq, Eq)]
pub enum Review {
    #[default]
    Unchecked,
    Stock(String),
    Pending(String),
    Existing(String),
    Verified(String),
    Unknown,
}

impl Review {
    fn record(&mut self, page: &Page) {
        *self = match page {
            Page::Ready(h) if h.state == State::Stock => Self::Stock(h.model.clone()),
            Page::Ready(h) if h.state == State::Update => Self::Existing(h.model.clone()),
            Page::Ready(h) => Self::Pending(h.model.clone()),
            Page::Done(h) => Self::Verified(h.model.clone()),
            Page::Problem(..) => Self::Unknown,
            _ => return,
        };
    }

    pub fn install_label(&self) -> &'static str {
        match self {
            Self::Stock(_) | Self::Pending(_) | Self::Unknown => "Back up Hub settings",
            _ => "Back up settings",
        }
    }

    pub fn card(&self) -> impl IntoElement {
        let (title, detail) = match self {
            Self::Unchecked if updates_only() => ("Do you rely on a touchscreen remote?".to_owned(),
                "Setup can only update touchscreens already on Harmony-NG. If yours still runs Logitech software, keep both the remote and Hub on Logitech."),
            Self::Unchecked => ("Does your remote have a touchscreen?".to_owned(),
                "Check it first. Touchscreens need a separate install. Conversion from Logitech software is unverified. Companion and Smart Control pair directly."),
            Self::Stock(model) => (format!("Your {model} still runs Logitech software"),
                "It won’t work with the converted Hub. If you rely on it, go back and keep Logitech for now. Only continue if you have another way to control the Hub."),
            Self::Pending(model) => (format!("Your {model} still needs software"),
                "Check the remote again and finish its separate installation before you switch the Hub if you rely on this remote."),
            Self::Existing(model) => (format!("Harmony-NG detected on your {model}"),
                "The update was skipped. Test this remote in Remotes after installing the Hub."),
            Self::Verified(model) => (format!("Harmony {model} installation verified"),
                "After the Hub restarts, open Remotes to test it. Check any other touchscreen remotes separately."),
            Self::Unknown => ("Remote compatibility unconfirmed".to_owned(),
                "Check the remote again before changing the Hub if you depend on it."),
        };
        notice_card(
            if matches!(self, Self::Verified(_)) {
                theme::live()
            } else {
                theme::warning()
            },
            title,
            detail,
        )
    }
}

pub(super) fn drawing(model: &str) -> Model {
    match model {
        "Elite" => Model::Elite,
        "950" => Model::Harmony950,
        "Touch" => Model::Touch,
        "Ultimate One" => Model::UltimateOne,
        "Ultimate Home" => Model::UltimateHome,
        "Pro 2400" => Model::Pro2400,
        "" | "Ultimate" => Model::Ultimate,
        _ => Model::Unknown,
    }
}

fn next_action(state: State) -> Option<&'static str> {
    match state {
        State::Stock => Some("check"),
        State::FirstInstall if updates_only() => Some("check"),
        State::FirstInstall => Some("first-install"),
        State::Update => Some("install"),
        _ => None,
    }
}

fn simulated(state: State) -> Handset {
    Handset {
        model: "Ultimate".to_owned(),
        token: "0".repeat(64),
        stock_version: (state == State::Stock).then(|| "4.15.330".into()),
        state,
    }
}

pub(crate) fn updates_only() -> bool {
    cfg!(any(feature = "owner-setup", feature = "upgrade-only"))
        || option_env!("HNG_EXISTING_REMOTES_ONLY") == Some("1")
}

pub fn run(hub: &std::path::Path, action: &str, token: &str) -> Result<Handset, String> {
    if updates_only() && !matches!(action, "bundle" | "check" | "install") {
        return Err("upgrade_only".to_owned());
    }
    let folder = hub.parent().ok_or("bundle")?;
    hng_core::remote::run(
        folder,
        install::preview_version(),
        option_env!("HNG_REMOTE_SHA256"),
        action,
        token,
    )
}

pub(crate) fn help(code: &str) -> &'static str {
    match code {
        "stock" if updates_only() => "This preview only updates touchscreens already on Harmony-NG. If you rely on this remote, keep it and its Hub on Logitech software.",
        "multiple" => "Disconnect other touchscreen remotes or USB network gadgets. Setup needs one remote at a time.",
        "access" => "Close other Harmony tools. Check that the Harmony-NG USB rule is installed, reconnect the data cable and run Setup as your regular desktop user.",
        "network" => "The remote is already in USB network mode. Use Check remote in Setup to verify the connection and owner key.",
        "stock" => "The remote reconnected in Logitech USB mode. Check the USB connection again.",
        "stock_identity" => "Logitech USB mode detected. Setup couldn’t confirm the remote’s identity and firmware. Wake the remote and check again.",
        #[cfg(target_os = "macos")]
        "driver" => "Check for the remote’s USB Ethernet connection in System Settings → Network. Connect the remote directly with a USB data cable.",
        #[cfg(target_os = "linux")]
        "driver" => "Check the remote’s USB Ethernet connection. Install iproute2 and connect only the remote with a data cable.",
        #[cfg(not(any(target_os = "macos", target_os = "linux")))]
        "driver" => "Windows needs a working USB Ethernet driver for this remote. Check the adapter in Device Manager.",
        "route" => "Another network is using the remote’s address. Disconnect the conflicting network and check again.",
        "owner" => "Use the computer with your remote’s owner key. Make sure the remote’s USB network connection is active.",
        "root" => "Setup couldn’t switch the remote to USB network access. Keep it plugged in, wait for it to restart, then check again.",
        "identity" | "unsupported" => "Setup could not verify a supported touchscreen remote. Check the model and connect just one handset.",
        "changed" => "The handset changed. Connect the original remote and check it again.",
        "upgrade_only" => "This upgrade is for touchscreens already running Harmony-NG. Go back to continue without changing this remote.",
        "preflight" => "The remote did not pass the readiness check. Check its storage and USB connection.",
        "space" => "Free at least 512 MB on this computer for the backup.",
        "backup" => "Setup couldn’t verify the backup. The software installation was stopped.",
        "bundle" => "The remote software is incomplete or doesn’t match this version. Extract a fresh Setup download.",
        #[cfg(target_os = "macos")]
        "tools" => "Setup needs the macOS OpenSSH client. Check that /usr/bin/ssh and /usr/bin/scp are available.",
        #[cfg(target_os = "linux")]
        "tools" => "Install the OpenSSH client (ssh, scp and ssh-keygen) and iproute2, then try again.",
        #[cfg(not(any(target_os = "macos", target_os = "linux")))]
        "tools" => "OpenSSH Client is required. On Windows, enable it under Optional features.",
        "interrupted" => "Setup lost contact with the remote. Keep it powered, wait for it to start and check again.",
        "deploy" | "unconfirmed" => "Installation could not be confirmed. Keep the remote powered, wait for it to start, then check the USB connection again.",
        _ => "Connect one touchscreen remote directly by USB data cable. A charging dock won’t connect it to Setup.",
    }
}

impl Setup {
    pub fn open_handset(&mut self, cx: &mut Context<Self>) {
        if let Some(g) = self.upgrade.as_mut() {
            g.attempted = true;
        }
        self.handset = Some(Page::Connect);
        cx.notify();
    }

    pub fn handset_demo(&mut self, state: &str) {
        if updates_only()
            && matches!(
                state,
                "handset-stock" | "handset-first-install" | "handset-ready"
            )
        {
            self.handset = Some(Page::Problem("stock".to_owned(), String::new()));
            return;
        }
        self.handset = Some(match state {
            "handset-connect" => Page::Connect,
            "handset-checking" => Page::Checking,
            "handset-installing" => Page::Installing(simulated(State::FirstInstall).model),
            "handset-done" => Page::Done(simulated(State::Installed)),
            "handset-owner" => Page::Problem("owner".into(), String::new()),
            "handset-stock" => Page::Ready(simulated(State::Stock)),
            "handset-first-install" | "handset-ready" => {
                Page::Ready(simulated(State::FirstInstall))
            }
            _ => Page::Ready(simulated(State::Update)),
        });
    }

    fn run_handset(&mut self, cx: &mut Context<Self>) {
        let (action, token, next) = match &self.handset {
            Some(Page::Ready(h)) => {
                let Some(action) = next_action(h.state) else {
                    return;
                };
                let next = if action == "check" {
                    Page::Checking
                } else {
                    Page::Installing(h.model.clone())
                };
                (action, h.token.clone(), next)
            }
            Some(Page::Connect) => ("check", String::new(), Page::Checking),
            Some(Page::Problem(_, token)) => ("check", token.clone(), Page::Checking),
            _ => return,
        };
        let upgrading = updates_only() || self.upgrade.is_some();
        if upgrading && !matches!(action, "check" | "install") {
            return;
        }
        let previous = token.clone();
        self.handset = Some(next);
        let preview = self.backend == Backend::Simulated;
        cx.notify();
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if preview {
                        return Ok(simulated(if action != "check" {
                            State::Installed
                        } else if upgrading {
                            State::Update
                        } else if cfg!(target_os = "linux") || !token.is_empty() {
                            State::Stock
                        } else {
                            State::FirstInstall
                        }));
                    }
                    let folder =
                        hng_core::hub::backup::harmony_folder().ok_or("bundle".to_owned())?;
                    run(&folder, action, &token)
                })
                .await;
            this.update(cx, |this, cx| {
                this.handset = Some(match result {
                    Ok(h) if h.state == State::Installed => {
                        if let Some(g) = this.upgrade.as_mut() {
                            if !g.updated.contains(&h.model) {
                                g.updated.push(h.model.clone());
                            }
                        }
                        Page::Done(h)
                    }
                    Ok(h) if upgrading && h.state != State::Update => {
                        Page::Problem("upgrade_only".to_owned(), h.token)
                    }
                    Ok(h) => Page::Ready(h),
                    Err(code) => Page::Problem(code, previous),
                });
                if this.flow.is_none() || this.flow == Some(Flow::Install) {
                    if let Some(page) = &this.handset {
                        this.remote_review.record(page);
                    }
                }
                cx.notify();
            })
            .ok();
        })
        .detach();
    }

    /// Convert a factory-stock remote to owner-authorized USB network access. Runs only from a
    /// Stock page the owner has just confirmed, and never installs or backs up: on success the
    /// remote re-identifies as the same unit in first-install state and the normal install path
    /// (with its mandatory, verified backup) takes over.
    fn root_handset(&mut self, cx: &mut Context<Self>) {
        if updates_only() {
            return;
        }
        let Some(Page::Ready(h)) = &self.handset else {
            return;
        };
        if h.state != State::Stock {
            return;
        }
        let (model, token) = (h.model.clone(), h.token.clone());
        let previous = token.clone();
        self.handset = Some(Page::Converting(model));
        let preview = self.backend == Backend::Simulated;
        cx.notify();
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if preview {
                        return Ok(simulated(State::FirstInstall));
                    }
                    let folder =
                        hng_core::hub::backup::harmony_folder().ok_or("bundle".to_owned())?;
                    run(&folder, "root", &token)
                })
                .await;
            this.update(cx, |this, cx| {
                this.handset = Some(match result {
                    Ok(h) => Page::Ready(h),
                    Err(code) => Page::Problem(code, previous),
                });
                if this.flow.is_none() || this.flow == Some(Flow::Install) {
                    if let Some(page) = &this.handset {
                        this.remote_review.record(page);
                    }
                }
                cx.notify();
            })
            .ok();
        })
        .detach();
    }

    pub fn handset_view(&self, cx: &mut Context<Self>) -> AnyElement {
        let page = self.handset.as_ref().expect("visible handset page");
        let busy = matches!(
            page,
            Page::Checking | Page::Converting(_) | Page::Installing(_)
        );
        let done = matches!(page, Page::Done(_));
        let model = match page {
            Page::Ready(h) | Page::Done(h) => h.model.as_str(),
            Page::Converting(model) | Page::Installing(model) => model.as_str(),
            _ => "",
        };
        let drawing = drawing(model);
        let review = self.flow == Some(Flow::Install);
        let standalone = self.flow.is_none();
        let stock = !updates_only() && matches!(page, Page::Ready(h) if h.state == State::Stock);
        let return_label = if review { "Back to Hub" } else { "Back" };
        let (title, detail, label) = match page {
            Page::Connect if self.upgrade.is_some() || updates_only() => ("Update your touchscreen remote".to_owned(),
                "Connect one charged Harmony-NG remote directly to your computer with a USB data cable. Use its USB network connection and the computer with its owner key. Checking won’t change it.", "Check remote"),
            Page::Connect if review => ("Check your touchscreen remote".to_owned(),
                "Keep the Hub plugged in. Use a second USB data cable to connect one charged remote directly to this computer. Checking won’t install anything.", "Check remote"),
            Page::Connect => ("Set up a touchscreen remote".to_owned(),
                "Connect one charged remote directly with a USB data cable. Setup will check the model and whether it can install Harmony-NG. Leave the charging dock disconnected.", "Check remote"),
            Page::Checking => ("Checking your remote".to_owned(),
                "Setup is checking the model, USB connection and available space.", "Checking…"),
            Page::Ready(h) if updates_only() && h.state != State::Update => ("This remote needs Harmony-NG first".to_owned(),help("upgrade_only"),"Check again"),
            Page::Ready(h) if !updates_only() && h.state == State::Stock => (format!("Convert your Harmony {model}?"),
                "This remote is in Logitech USB mode. To install Harmony-NG, Setup first switches it to owner-authorized USB network access. This changes the remote’s software and restarts it. No backup is taken by this step — the install afterwards saves and verifies one before it replaces the interface.", "Convert and continue"),
            Page::Converting(_) => ("Switching the remote to USB network access".to_owned(),
                "Converting the remote and waiting for it to restart once. Leave Setup open, keep the cable connected and keep your computer awake.", "Converting…"),
            Page::Ready(h) if !updates_only() && h.state == State::FirstInstall => (format!("Install Harmony-NG on your {model}?"),
                "This replaces the Logitech interface on the remote. Setup will save and verify a backup on this computer before installing. Keep the remote plugged in until verification finishes.", "Back up and install"),
            Page::Ready(_) if self.upgrade.is_some() || updates_only() => (format!("Update your Harmony {model}?"),
                "Install the matching avias8 software. Setup saves and verifies a backup first, then restarts the remote and checks both files. Keep the USB cable connected.", "Back up and update"),
            Page::Ready(_) => (format!("Update your Harmony {model}?"),
                "Setup will back up this remote on your computer, install the matching software and restart it. Keep it connected until verification finishes.", "Install on remote"),
            Page::Installing(_) => ("Installing remote software".to_owned(),
                "Backing up, installing and verifying. Leave Setup open, keep the cable connected and keep your computer awake.", "Installing…"),
            Page::Done(_) if self.upgrade.is_some() => (format!("Harmony {model} updated"),
                "Setup verified the avias8 software. Disconnect the remote and press a button on the next screen. If it works, you can keep the existing pairing.", "Test buttons"),
            Page::Done(_) if review => (format!("Harmony {model} installed"),
                "Setup verified the remote software. You can now disconnect the remote. Keep the Hub connected and review its installation.", "Review Hub install"),
            Page::Done(_) => (format!("Harmony {model} is ready"),
                "Setup verified the remote software. Press a button on the Remotes screen to test it. Choose Pair remote only if it isn’t already paired.", if standalone {"Choose a Hub"} else {"Test buttons"}),
            Page::Problem(code, _) if code == "stock" && updates_only() => ("This remote still runs Logitech software".to_owned(),help(code),"Check again"),
            Page::Problem(code, _) => ("Check the remote".to_owned(),help(code),"Check again"),
        };
        let back = (!busy && (!done || standalone)).then(|| {
            let label = if stock {
                "Cancel"
            } else if done {
                "Finish later"
            } else {
                return_label
            };
            secondary_button("remote-usb-back", label, cx, move |this, _, cx| {
                this.handset = None;
                cx.notify();
            })
            .into_any_element()
        });
        let button = primary_button(
            "remote-usb-next",
            label,
            !busy,
            cx,
            move |this, window, cx| {
                if done {
                    this.handset = None;
                    if this.upgrade.is_some() && this.flow == Some(Flow::Update) {
                        this.guide_open_remotes(cx);
                    } else if standalone {
                        this.begin(Flow::Remotes, window, cx);
                    }
                    cx.notify();
                } else if stock {
                    this.root_handset(cx);
                } else {
                    this.run_handset(cx);
                }
            },
        );
        step_layout(
            self.narrow,
            remote_art::remote_image(
                drawing,
                (self.remotes.viewport_h - 170.0).clamp(300.0, 420.0),
                |_| false,
                0.0,
                false,
            ),
            title,
            detail,
            div()
                .flex()
                .flex_col()
                .gap_3()
                .child(status_chip(
                    theme::primary(),
                    &format!("Harmony-NG package  ·  {}", install::preview_version()),
                    busy,
                ))
                .when_some(match page {
                    Page::Ready(h) => h.stock_version.as_deref(),
                    _ => None,
                }, |v, version| v.child(notice_card(
                    theme::warning(), format!("Logitech firmware {version}"),
                    "Conversion from stock firmware is unverified. Setup won’t update older Logitech firmware first. If you depend on this remote, cancel and keep it and the Hub on Logitech software.",
                )))
                .when(stock, |v| v.child(
                    notice_card(theme::warning(), "This change happens before backup",
                        "Keep the cable connected. An interruption can leave the remote unable to start. The next step saves and verifies a backup before replacing the interface.")))
                .when(matches!(page,Page::Ready(h) if h.state == State::FirstInstall), |v| v.child(
                    notice_card(theme::warning(), "Keep the USB cable connected",
                        "An interruption can leave the remote unable to start. This installation changes only the remote.")))
                .when(matches!(page, Page::Connect), |v| {
                    v.child("Ultimate, Ultimate One, Ultimate Home, Touch, Elite, 950 and Pro 2400")
                })
                .when(matches!(page, Page::Connect) && standalone, |v| {
                    v.child(notice_card(theme::primary(), "Companion or Smart Control?",
                        "These remotes pair directly with a Harmony-NG Hub. Skip USB and choose Pair remote on the Remotes screen."))
                    .child(div().flex().child(secondary_button("radio-only","Choose a Hub",cx,|this,window,cx|{
                        this.handset = None;
                        this.begin(Flow::Remotes,window,cx);
                    })))
                })
                .when(done && self.backend != Backend::Simulated, |v| {
                    v.child(notice_card(theme::live(),"Backup saved on this computer",
                        if cfg!(windows) {r"Keep the folder %LOCALAPPDATA%\Harmony-NG\Backups\Remotes private."}
                        else if cfg!(target_os = "linux") {"Keep the remotes folder in your private Harmony-NG backups. The default is ~/.local/state/harmony-ng/backups/remotes."}
                        else {"Keep the folder ~/Library/Application Support/Harmony-NG/Backups/Remotes private."}))
                }),
            footer(back, button),
        )
        .into_any_element()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(any(feature = "owner-setup", feature = "upgrade-only"))]
    #[test]
    fn public_setup_rejects_non_update_actions_before_starting_a_helper() {
        assert!(updates_only());
        assert!(help("stock").contains("Logitech software"));
        for action in [
            "root",
            "first_install",
            "first-install",
            "convert",
            "unknown",
        ] {
            assert!(
                matches!(run(std::path::Path::new(""), action, "x"), Err(e) if e == "upgrade_only")
            );
        }
    }

    #[test]
    fn hub_review_distinguishes_a_check_from_a_verified_install() {
        let mut review = Review::default();
        assert_eq!(review.install_label(), "Back up settings");
        review.record(&Page::Ready(simulated(State::Stock)));
        review.record(&Page::Connect);
        assert!(matches!(review, Review::Stock(_)));
        assert_eq!(review.install_label(), "Back up Hub settings");
        review.record(&Page::Ready(simulated(State::FirstInstall)));
        assert_eq!(review.install_label(), "Back up Hub settings");
        review.record(&Page::Problem("changed".into(), String::new()));
        assert_eq!(review.install_label(), "Back up Hub settings");
        review.record(&Page::Ready(simulated(State::Update)));
        assert!(matches!(review, Review::Existing(_)));
        review.record(&Page::Done(simulated(State::Installed)));
        assert!(matches!(review, Review::Verified(_)));
        assert_eq!(review.install_label(), "Back up settings");
    }

    #[test]
    fn stock_can_only_recheck_and_install_requires_an_authorized_review() {
        assert_eq!(next_action(State::Stock), Some("check"));
        let first = if updates_only() {
            "check"
        } else {
            "first-install"
        };
        assert_eq!(next_action(State::FirstInstall), Some(first));
        assert_eq!(next_action(State::Update), Some("install"));
        assert_eq!(next_action(State::Installed), None);
        assert_eq!(next_action(State::Bundle), None);
    }
}
