//! Android landing page. Setup jobs continue through the shared desktop state machine.
use super::*;
use hng_android_platform::{interact, owner, usb, Switch};

#[derive(Default)]
pub(super) struct State {
    runtime: Option<Result<usize, &'static str>>,
    local: Option<owner::LocalCopy>,
    forget_review: bool,
    awake: bool,
    touchscreen: Option<bool>,
    pub(super) busy: bool,
    notice: Option<String>,
    pub(super) recovery_message: Option<&'static str>,
    pub(super) review_recovery: bool,
}

impl Drop for State {
    fn drop(&mut self) {
        if self.awake {
            hng_android_platform::keep_awake(false);
        }
    }
}

impl State {
    fn has_key(&self) -> bool {
        self.local.as_ref().is_some_and(|key| key.usable)
    }

    fn has_copy(&self) -> bool {
        self.local.as_ref().is_some_and(owner::LocalCopy::present)
    }

    fn refresh_key(&mut self, result: Result<owner::LocalCopy, &'static str>) {
        self.local = match result {
            Ok(key) => Some(key),
            Err(problem) => {
                self.notice = Some(problem.to_owned());
                None
            }
        };
    }

    pub(super) fn load(cx: &mut Context<Setup>) -> Self {
        cx.spawn(async move |view, cx| {
            let (runtime, key, touchscreen) = cx
                .background_spawn(async {
                    let runtime = owner::stage_runtime().and_then(|count| {
                        install::verify_update_bundle()
                            .map_err(|_| "Hub files failed verification. Reinstall Harmony-NG.")?;
                        let folder = hng_core::hub::backup::harmony_folder()
                            .ok_or("The Hub runtime folder is missing.")?;
                        hng_core::hub::stock_export::temporary::verify_bundle(
                            &folder.join("tools/bin/busybox"),
                        )
                        .map_err(|_| "Backup tools failed verification. Reinstall Harmony-NG.")?;
                        Ok(count)
                    });
                    (
                        runtime,
                        owner::local_copy(),
                        hng_android_platform::handset::run("bundle", "").is_ok(),
                    )
                })
                .await;
            let _ = view.update(cx, |this, cx| {
                this.mobile.runtime = Some(runtime);
                this.mobile.refresh_key(key);
                #[cfg(desktop_owner)]
                if this.backend == Backend::Usb
                    && matches!(
                        this.flow,
                        Some(Flow::Install | Flow::Update | Flow::Recover)
                    )
                    && this.step == CONNECT
                {
                    this.reset_mobile_owner();
                }
                this.mobile.touchscreen = Some(touchscreen);
                cx.notify();
            });
        })
        .detach();
        Self::default()
    }
}

impl Setup {
    pub(super) fn refresh_awake(&mut self) {
        let awake = self.mobile.busy
            || self.install.running
            || self.maintain.run.running
            || matches!(self.wifi.attempt, Attempt::Running { .. })
            || self.copying_stock()
            || matches!(
                self.handset,
                Some(handset::Page::Checking | handset::Page::Installing(_))
            );
        if awake != self.mobile.awake {
            self.mobile.awake = awake;
            hng_android_platform::keep_awake(awake);
        }
    }

    pub(super) fn mobile_home(&self, cx: &mut Context<Self>) -> impl IntoElement {
        let lab = self.backend == Backend::Simulated;
        let state = &self.mobile;
        if state.forget_review {
            return step_layout(
                true, div(), "Forget this owner key?",
                "You’ll need your original key to back up or update again. This removes only the app’s protected copy. Your Hub, other sign-ins, backups and trusted hosts stay unchanged.",
                div().flex().child(secondary_button("forget-confirm", "Forget on this device", cx, |view, _, cx| view.forget_owner(cx))),
                primary_button("forget-cancel", "Keep key", !state.busy, cx, |view, _, cx| {
                    if !view.mobile.busy { view.mobile.forget_review = false; cx.notify(); }
                }),
            ).into_any_element();
        }
        let mut content = div()
            .flex()
            .flex_col()
            .gap_3()
            .child(flows::action_row(
                "manage",
                "Manage a Hub",
                "Connect over Wi-Fi for accounts, Matter, plugins and remotes.",
                cx,
                |this, _, cx| {
                    this.managing = true;
                    cx.notify();
                },
            ))
            .child(self.usb_card(cx));
        if matches!(
            self.detection,
            Detection::Problem {
                title: "USB permission needed",
                ..
            }
        ) {
            content = content.child(primary_button(
                "usb-request",
                "Allow USB",
                true,
                cx,
                |_, _, cx| {
                    cx.background_spawn(async { usb::request_permission() })
                        .detach();
                },
            ));
        }
        if !lab || Self::owner_example() {
            if state.has_copy() {
                let title = if state.has_key() {
                    "Owner key saved"
                } else {
                    "Owner key unavailable"
                };
                content = content.child(flows::action_row(
                    "owner-review",
                    title,
                    "Review removing the local copy before choosing a different key.",
                    cx,
                    |view, _, cx| {
                        if !view.mobile.busy && view.mobile.has_copy() && view.flow.is_none() {
                            view.mobile.forget_review = true;
                            cx.notify();
                        }
                    },
                ));
            } else if state.local.is_some() {
                content = content.child(flows::action_row("owner", "Use an existing owner key",
                    if lab { "Use a fictional key in the Lab. No document is opened." }
                    else { "Choose the Ed25519 key already authorized on your Hub or touchscreen. Android Keystore protects it on this device." }, cx,
                    |this, _, cx| this.import_key(cx)));
            }
        }
        content = content.child(flows::action_row(
            "home-handset",
            "Update touchscreen",
            match state.touchscreen {
                Some(true) => "Connect a Harmony-NG remote by USB. Touchscreen files verified.",
                Some(false) => "Touchscreen files failed verification. Reinstall Harmony-NG.",
                None => "Checking touchscreen files…",
            },
            cx,
            |this, _, cx| this.open_handset(cx),
        ));
        if let Some(notice) = &state.notice {
            content = content.child(
                div()
                    .text_color(theme::text_variant())
                    .child(notice.clone()),
            );
        }
        let runtime = match &state.runtime {
            Some(Ok(count)) => {
                let bundled = install::preview_version();
                let source = include_str!("../../../VERSION").trim();
                let mut label = format!("Bundled firmware {bundled} · {count} files verified");
                if hng_android_platform::handset::REVIEW_BUILD {
                    label.push_str("\nTest build. Firmware boot and touchscreen updates still need hardware validation.");
                } else if hng_core::hub::plugins::compare_versions(source, bundled).is_gt() {
                    label.push_str(&format!(
                        "\nFirmware {source} isn’t included. Setup leaves newer Hubs on their current version."
                    ));
                }
                label
            }
            Some(Err(error)) => error.to_string(),
            None => "Checking bundled Hub files…".into(),
        };
        content = content.child(
            div()
                .flex()
                .flex_col()
                .gap_2()
                .child(primary_button(
                    "upgrade",
                    "Upgrade Harmony-NG",
                    !state.busy && (lab || state.has_key()) && matches!(state.runtime, Some(Ok(_))),
                    cx,
                    |this, window, cx| this.begin(Flow::Update, window, cx),
                ))
                .child(
                    div()
                        .text_size(px(13.))
                        .text_color(theme::text_variant())
                        .children(android_node(&runtime, AndroidRole::Text))
                        .child(runtime),
                ),
        );
        if lab || state.has_key() {
            content = content.child(flows::action_row(
                "recover",
                "Recover Hub settings",
                "Check a backup for this Hub. On Logitech firmware you can import a settings ZIP.",
                cx,
                |this, window, cx| this.recover_settings(window, cx),
            ));
        }
        step_layout(
            true,
            div(),
            if lab {
                "Setup rehearsal"
            } else {
                "Set up your Hub"
            },
            if lab {
                "Simulated Hubs only. No physical settings will change."
            } else {
                "Manage an existing Hub over Wi-Fi or connect a Logitech Hub to copy its settings."
            },
            content,
            secondary_button("companion", "Back to Companion", cx, |this, _, cx| {
                if !this.mobile.busy {
                    cx.emit(Switch);
                }
            }),
        )
        .into_any_element()
    }

    #[cfg(desktop_owner)]
    pub(super) fn reset_mobile_owner(&mut self) {
        self.owner = owner_files::Choices::default();
        if self.backend == Backend::Usb
            && self.mobile.has_key()
            && (matches!(self.flow, Some(Flow::Update | Flow::Recover))
                || (self.flow == Some(Flow::Install)
                    && self.found().is_some_and(owner_files::supported)))
        {
            self.owner.key = owner::marker();
        }
        // A trusted-hosts file must be selected again after a reconnect.
        self.missing_stock_key = self.backend == Backend::Usb;
    }

    #[cfg(desktop_owner)]
    pub(super) fn owner_controls(&self, cx: &mut Context<Self>) -> AnyElement {
        if self.backend != Backend::Usb {
            return div().into_any_element();
        }
        if self.flow == Some(Flow::Install) {
            let Some(hub) = self
                .found()
                .filter(|h| matches!(h.system, System::Stock { .. }))
            else {
                return div().into_any_element();
            };
            if let Some(reason) = owner_files::issue(hub) {
                return notice_card(theme::warning(), "Installation unavailable", reason)
                    .into_any_element();
            }
        }
        let mut rows = div().flex().flex_col().gap_2();
        if self.mobile.has_copy() && !self.mobile.has_key() {
            rows = rows.child(
                "The saved key cannot be opened. Go back to Setup to review the local copy.",
            );
        } else if !self.mobile.has_key() {
            rows = rows.child(primary_button(
                "owner",
                "Choose existing key",
                !self.mobile.busy,
                cx,
                |this, _, cx| this.import_key(cx),
            ));
        } else {
            rows = rows.child(primary_button(
                "hosts",
                "Choose trusted hosts",
                !self.mobile.busy,
                cx,
                |this, _, cx| this.choose_mobile_hosts(cx),
            ));
            if self.owner.hosts.is_none() {
                rows = rows.child("Select the known_hosts file that already identifies this Hub.");
            }
        }
        if let Some(notice) = &self.mobile.notice {
            rows = rows.child(
                div()
                    .text_color(theme::text_variant())
                    .child(notice.clone()),
            );
        }
        rows.into_any_element()
    }

    #[cfg(desktop_owner)]
    fn allows_owner_files(&self) -> bool {
        self.backend == Backend::Usb
            && self.step == CONNECT
            && ((self.flow == Some(Flow::Install)
                && self.found().is_some_and(owner_files::supported))
                || (matches!(self.flow, Some(Flow::Update | Flow::Recover))
                    && !self.maintain.looking))
    }

    #[cfg(desktop_owner)]
    fn choose_mobile_hosts(&mut self, cx: &mut Context<Self>) {
        let flow = self.flow;
        if !self.allows_owner_files() || self.owner.key.is_none() || self.mobile.busy {
            return;
        }
        self.invalidate_check();
        self.owner.hosts = None;
        self.missing_stock_key = true;
        let id = self.owner.generation.clone();
        self.mobile.busy = true;
        self.mobile.notice = None;
        cx.notify();
        cx.spawn(async move |view, cx| {
            let result = match interact("file:1048576", "Trusted hosts", &[]).await {
                Some(bytes) => Some(
                    cx.background_spawn(async move { owner::trust_file(&bytes) })
                        .await,
                ),
                None => None,
            };
            let _ = view.update(cx, |this, cx| {
                this.mobile.busy = false;
                cx.notify();
                if !Arc::ptr_eq(&id, &this.owner.generation)
                    || this.flow != flow
                    || !this.allows_owner_files()
                {
                    return;
                }
                this.invalidate_check();
                this.mobile.notice = result.map(|result| match result {
                    Ok(path) => {
                        this.owner.hosts = Some(path);
                        this.missing_stock_key = this.owner.key.is_none();
                        "Trusted hosts selected. Setup will verify the existing host record.".into()
                    }
                    Err(message) => message.to_owned(),
                });
            });
        })
        .detach();
    }

    fn owner_example() -> bool {
        cfg!(feature = "lab") && example().as_deref() == Some("start-owner")
    }

    fn forget_owner(&mut self, cx: &mut Context<Self>) {
        if !self.mobile.forget_review
            || self.mobile.busy
            || self.flow.is_some()
            || (self.backend != Backend::Usb && !Self::owner_example())
        {
            return;
        }
        let Some(reviewed) = self.mobile.local.clone().filter(owner::LocalCopy::present) else {
            return;
        };
        self.mobile.busy = true;
        cx.notify();
        cx.spawn(async move |view, cx| {
            let (message, key) = cx
                .background_spawn(async move { (owner::forget(&reviewed), owner::local_copy()) })
                .await;
            let _ = view.update(cx, |this, cx| {
                this.mobile.busy = false;
                this.mobile.forget_review = false;
                this.mobile.notice = Some(message.unwrap_or_else(String::from));
                this.mobile.refresh_key(key);
                cx.notify();
            });
        })
        .detach();
    }

    fn import_key(&mut self, cx: &mut Context<Self>) {
        if self.mobile.busy
            || self.mobile.local.is_none()
            || self.mobile.has_copy()
            || (self.backend != Backend::Usb && !Self::owner_example())
        {
            return;
        }
        let lab = self.backend == Backend::Simulated;
        self.mobile.busy = true;
        self.mobile.notice = (!lab).then(|| {
            "Choose your private key in Android Files. The original stays in place.".into()
        });
        cx.notify();
        cx.spawn(async move |view, cx| {
            let input = if lab {
                #[cfg(feature = "lab")]
                let key = Some(
                    cx.background_spawn(async { hng_core::owner_key::lab_fixture() })
                        .await,
                );
                #[cfg(not(feature = "lab"))]
                let key = None;
                key
            } else {
                interact("file:16384", "Owner key", &[]).await
            };
            let (message, key) = cx
                .background_spawn(async move {
                    let result = input.map(|bytes| owner::import_key(&bytes));
                    (result, owner::local_copy())
                })
                .await;
            let _ = view.update(cx, |this, cx| {
                this.mobile.busy = false;
                this.mobile.notice = message.map(|r| r.unwrap_or_else(String::from));
                this.mobile.refresh_key(key);
                #[cfg(desktop_owner)]
                if matches!(
                    this.flow,
                    Some(Flow::Install | Flow::Update | Flow::Recover)
                ) && this.step == CONNECT
                {
                    this.reset_mobile_owner();
                }
                cx.notify();
            });
        })
        .detach();
    }

    fn recover_settings(&mut self, window: &mut Window, cx: &mut Context<Self>) {
        if self.mobile.busy {
            return;
        }
        self.begin(Flow::Recover, window, cx);
        // The lab package uses the existing synthetic stock exporter and a
        // second fictional serial to exercise the identity failure path.
        #[cfg(feature = "lab")]
        if self.backend == Backend::Simulated {
            let other = example().as_deref() == Some("install-backup-other");
            let info = maintain::HubInfo {
                #[cfg(desktop_owner)]
                access: None,
                unit: if other {
                    UnitId::from_serial("00000000000000-000002")
                } else {
                    Some(stock_export::fixture::unit())
                },
                address: if other {
                    "192.168.1.51"
                } else {
                    "192.168.1.50"
                }
                .into(),
                tag: "001122aabbcc".into(),
                mode: hng_core::hub::system::Mode::Stock,
                platform: String::new(),
                kernel: String::new(),
                version: None,
            };
            self.hub_found(Ok((info, (vec![], vec![], vec![], None))), cx);
        }
    }
}

impl Setup {
    pub fn android_back(&mut self, cx: &mut Context<Self>) {
        if self.mobile.forget_review {
            if !self.mobile.busy {
                self.mobile.forget_review = false;
                cx.notify();
            }
            return;
        }
        if self.mobile.review_recovery {
            self.mobile.review_recovery = false;
            cx.notify();
            return;
        }
        if self.handset.is_some() {
            if !matches!(
                self.handset,
                Some(
                    handset::Page::Checking
                        | handset::Page::Converting(_)
                        | handset::Page::Installing(_)
                )
            ) {
                self.handset = None;
                cx.notify();
            }
            return;
        }
        if self.copying_stock() {
            self.cancel_backup(cx);
            return;
        }
        if let Some(panel) = &self.gear {
            panel.update(cx, |p, cx| p.android_back(cx));
            return;
        }
        if self.mobile.busy
            || self.install.running
            || self.maintain.run.running
            || self.maintain.looking
            || matches!(self.wifi.attempt, Attempt::Running { .. })
        {
            return;
        }
        if self.flow.is_none() {
            if self.managing {
                self.managing = false;
                cx.notify();
            } else {
                cx.emit(Switch);
            }
        } else if self.stock_backup.is_none() && self.step == 0 {
            self.go_start(cx);
        } else {
            // Later steps have context-specific Cancel, Stop here or Back
            // controls. Back must never imply installation consent.
            hng_android_platform::hint("Use the controls on this step to go back or stop.");
        }
    }
}

use hng_core::hub::{stock_export, unit_id::UnitId};

impl Setup {
    pub(super) fn export_settings(
        &mut self,
        receipt: stock_export::Receipt,
        unit: UnitId,
        cx: &mut Context<Self>,
    ) {
        if self.mobile.busy {
            return;
        }
        self.mobile.busy = true;
        cx.spawn(async move |view, cx| {
            let checked = cx.background_spawn(async move {
                receipt.verify(unit).ok()?;
                receipt.path().to_str().map(str::to_owned)
            }).await;
            let message = if let Some(path) = checked {
                interact("backup-save", "Save settings", path.as_bytes()).await.map(|v| {
                    if v.as_slice() == [1] { "ZIP copy verified. Keep it in a private location." }
                    else { "Couldn’t verify this copy. Discard it and try again. The original is safe." }
                })
            } else { Some("The backup changed. Retry the backup before exporting.") };
            let _ = view.update(cx, |this, cx| {
                this.mobile.busy = false;
                if let Some(message) = message { hng_android_platform::hint(message); }
                cx.notify();
            });
        }).detach();
    }

    pub(super) fn import_settings(&mut self, cx: &mut Context<Self>) {
        use hng_core::hub::system::Mode;
        if self.mobile.busy
            || self.maintain.run.running
            || self.flow != Some(Flow::Recover)
            || self.step != flows::WORK
            || !(self.backend == Backend::Usb || cfg!(feature = "lab"))
        {
            return;
        }
        let Some(info) = self.maintain.info.clone().filter(|h| h.mode == Mode::Stock) else {
            return;
        };
        let Some(unit) = info.unit else { return };
        self.mobile.busy = true;
        self.mobile.recovery_message = Some("Checking settings…");
        self.maintain.recovery = None;
        let address = info.address.clone();
        cx.notify();
        cx.spawn(async move |view, cx| {
            let result = if let Some(bytes) = interact("backup-open", "Check settings", &[]).await {
                Some(
                    cx.background_spawn(async move {
                        let saved = stage_settings(&bytes, unit)?;
                        // Read the local recovery inventory, never the canned
                        // Lab entry. Only a re-verified file can be offered.
                        let list = maintain::stock_backups(Backend::Usb, &info);
                        let pos = list.iter().position(|item| item.path == saved)
                            .ok_or("Could not reopen the saved settings. Check app storage.")?;
                        Ok::<_, &'static str>((list, pos))
                    })
                    .await,
                )
            } else {
                None
            };
            let _ = view.update(cx, |this, cx| {
                this.mobile.busy = false;
                if this.flow == Some(Flow::Recover)
                    && this.step == flows::WORK
                    && this.maintain.info.as_ref().is_some_and(|h|
                        h.unit == Some(unit) && h.address == address && h.mode == Mode::Stock)
                {
                    this.maintain.recovery = None;
                    this.mobile.recovery_message = match result {
                        Some(Ok((list, pos))) => {
                            this.maintain.stock_backups = list;
                            this.maintain.picked = pos;
                            Some("Verified settings added. Choose the Logitech setup and review the backup before restoring.")
                        }
                        Some(Err(error)) => Some(error),
                        None => None,
                    };
                }
                cx.notify();
            });
        })
        .detach();
    }
}

fn stage_settings(bytes: &[u8], unit: UnitId) -> Result<std::path::PathBuf, &'static str> {
    use std::{fs, path::Path};
    const INVALID: &str = "Choose an intact Harmony-NG settings ZIP from this Hub.";
    let path = Path::new(std::str::from_utf8(bytes).map_err(|_| INVALID)?);
    let dir = path.parent().ok_or(INVALID)?;
    let files = hng_android_platform::files().ok_or(INVALID)?;
    let expected = fs::canonicalize(files).map_err(|_| INVALID)?;
    if fs::canonicalize(dir.parent().ok_or(INVALID)?).map_err(|_| INVALID)? != expected
        || !dir
            .file_name()
            .and_then(|s| s.to_str())
            .is_some_and(|s| s.starts_with("settings-import-"))
        || !fs::symlink_metadata(dir).is_ok_and(|m| m.is_dir())
    {
        return Err(INVALID);
    }
    let result = stock_backup::private_root()
        .map_err(|_| INVALID)
        .and_then(|root| stock_export::import_export(path, unit, &root).map_err(|_| INVALID));
    let _ = fs::remove_file(path.with_extension("tar.sha256"));
    let _ = fs::remove_file(path);
    let _ = fs::remove_dir(dir);
    result
}

pub(super) fn example() -> Option<String> {
    if cfg!(feature = "lab") {
        hng_android_platform::example()
    } else {
        None
    }
}
