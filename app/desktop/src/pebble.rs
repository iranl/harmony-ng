//! Phone-mediated Pebble setup. This page can verify a local watchapp and copy
//! a freshly checked LAN address. It has no credential or Hub write operations.
use super::*;
use crate::flows::{FINISHED, WORK};
use crate::plugins::row_button;
use hng_core::hub::{account::Target, plugins as service};
use hng_core::net::{Host, API_PORT};
use hng_desktop::account_form::info;
use sha2::{Digest, Sha256};
use std::{io::Read, net::Ipv4Addr, path::Path};

const PBW_SHA256: &str = "470e52acf9640a5342e3b40bab776f3b274bfa4c797996fe7430e828f9c5655e";
const PBW_BYTES: u64 = 101_827;
const CHANGED: &str =
    "The selected Hub or its sign-in has changed. Go back and select the Hub again.";
const UNVERIFIED: &str =
    "Choose a discovered Hub so Setup can verify its identity before sharing its address.";
const UNSUPPORTED: &str = "Pebble needs a private IPv4 address or a single name ending in .local.";
const UNAVAILABLE: &str = "Couldn’t confirm this Hub. Check Wi-Fi and try again.";
const LOGIN_ON: &str = "Use Try demo for now. Unencrypted HTTP can’t protect a dedicated User token. Keep sign-in on and leave passwords, keys and tokens out of Pebble.";
const LOGIN_OFF: &str = "HTTP is unencrypted. Choose Forget hub and token first to clear saved access. Enter this address, leave the token blank and tap Connect hub.";

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
enum Package {
    #[default]
    Missing,
    Reading,
    Unreadable,
    Mismatch,
    Verified,
}

impl Package {
    fn message(self) -> &'static str {
        match self {
            Self::Missing => {
                "Use your own Harmony-NG-1.0.0.pbw file. If you don’t have it yet, you can still review the phone steps."
            }
            Self::Reading => "Checking the file on this computer…",
            Self::Unreadable => "Can’t read that file. Choose a local .pbw file you can open.",
            Self::Mismatch => {
                "This file doesn’t match Harmony-NG Remote 1.0.0. Don’t install it. Choose the original .pbw file."
            }
            Self::Verified => {
                "Verified Harmony-NG Remote 1.0.0. Open this same file on your paired phone."
            }
        }
    }
}

fn check_package(path: &Path) -> Package {
    // Never open a URL or a device, follow a symbolic link, launch the PBW or extract it.
    if !path
        .extension()
        .is_some_and(|x| x.eq_ignore_ascii_case("pbw"))
        || !path.is_absolute()
        || path.to_string_lossy().starts_with("//")
    {
        return Package::Unreadable;
    }
    #[cfg(windows)]
    {
        use std::path::{Component, Prefix};
        if !matches!(path.components().next(),Some(Component::Prefix(p)) if matches!(p.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_)))
        {
            return Package::Unreadable;
        }
    }
    let Ok(meta) = path.symlink_metadata() else {
        return Package::Unreadable;
    };
    if !meta.is_file() {
        return Package::Unreadable;
    }
    if meta.len() != PBW_BYTES {
        return Package::Mismatch;
    }
    let mut bytes = Vec::new();
    match std::fs::File::open(path).and_then(|f| f.take(PBW_BYTES + 1).read_to_end(&mut bytes)) {
        Err(_) => Package::Unreadable,
        Ok(_)
            if bytes.len() as u64 == PBW_BYTES
                && format!("{:x}", Sha256::digest(&bytes)) == PBW_SHA256 =>
        {
            Package::Verified
        }
        Ok(_) => Package::Mismatch,
    }
}

// Keep the address parser at least as narrow as the phone bridge's. Never copy
// a browser URL, a credential, or a value supplied by the plugin catalog.
fn local_host(value: &str) -> Option<String> {
    if let Ok(ip) = value.parse::<Ipv4Addr>() {
        return ip.is_private().then(|| ip.to_string());
    }
    let value = value.to_ascii_lowercase();
    let label = value.strip_suffix(".local")?;
    (!label.is_empty()
        && label.len() <= 63
        && !label.starts_with('-')
        && !label.ends_with('-')
        && label
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || c == b'-'))
    .then_some(value)
}

#[derive(Clone, PartialEq, Eq)]
enum Identity {
    Account(Target),
    Discovered(String),
    Preview,
}

#[derive(Clone, PartialEq, Eq)]
struct Selection {
    address: String,
    host: Host,
    identity: Identity,
    login: bool,
    signed_in: bool,
}

impl Selection {
    fn verify(&self) -> Result<String, &'static str> {
        // Only anonymous status and directed discovery are needed. Neither
        // operation receives the owner's login, session, or a new grant.
        self.verify_with(
            || self.probe(),
            || {
                if self.identity == Identity::Preview {
                    return Ok(self.login);
                }
                service::auth(&self.host)
                    .map(|auth| auth.auth_enabled)
                    .map_err(|_| UNAVAILABLE)
            },
        )
    }

    fn verify_with(
        &self,
        mut probe: impl FnMut() -> Result<String, &'static str>,
        login: impl FnOnce() -> Result<bool, &'static str>,
    ) -> Result<String, &'static str> {
        let name = probe()?;
        // The IP can change owners even while the sign-in status is in flight.
        if login()? != self.login || probe()? != name {
            return Err(CHANGED);
        }
        Ok(name)
    }

    fn probe(&self) -> Result<String, &'static str> {
        if self.identity == Identity::Preview {
            return Ok("Preview Hub".to_owned());
        }
        let expected = match &self.identity {
            Identity::Discovered(id) => Some(id.as_str()),
            _ => None,
        };
        let fresh = Target::select_by_id(&self.address, expected).map_err(|e| match e {
            hng_core::hub::account::Error::Changed => CHANGED,
            _ => UNAVAILABLE,
        })?;
        if !fresh.identified()
            || !matches!(fresh.ip(), std::net::IpAddr::V4(ip) if ip.is_private())
            || self.host.as_str() != fresh.ip().to_string()
            || matches!(&self.identity, Identity::Account(want) if want != &fresh)
        {
            return Err(CHANGED);
        }
        Ok(fresh.name().to_owned())
    }

    fn endpoint(&self) -> String {
        format!("{}:{API_PORT}", self.address)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Page {
    File,
    Phone,
}

pub(super) struct Guide {
    page: Page,
    package: Package,
    selection: Result<Selection, &'static str>,
    name: Option<Result<String, &'static str>>,
    copied: bool,
    // One lifetime per visit, including returning to the same Hub.
    visit: Arc<()>,
}

impl Guide {
    pub(super) fn step(&self) -> usize {
        usize::from(self.page == Page::Phone)
    }

    fn current(&self, visit: &Arc<()>, selected: &Result<Selection, &'static str>) -> bool {
        self.page == Page::Phone && Arc::ptr_eq(&self.visit, visit) && self.selection == *selected
    }
}

impl Setup {
    fn pebble_selection(&self, cx: &App) -> Result<Selection, &'static str> {
        let p = &self.plugins;
        let host = p.host.clone().ok_or(UNVERIFIED)?;
        let address =
            local_host(self.maintain.address.read(cx).text().trim()).ok_or(UNSUPPORTED)?;
        let login = p.auth.as_ref().ok_or(UNVERIFIED)?.auth_enabled;
        if p.session
            .as_ref()
            .is_some_and(|s| s.expired() || s.host != host || s.signed_in() != login)
        {
            return Err(CHANGED);
        }
        if !address.ends_with(".local") && address != host.as_str() {
            return Err(CHANGED);
        }
        let identity = if self.backend == Backend::Simulated {
            if address != host.as_str() {
                return Err(CHANGED);
            }
            Identity::Preview
        } else if let Some(target) = self
            .login
            .selection
            .as_ref()
            .and_then(|s| s.target.as_ref())
            .or_else(|| p.session.as_ref()?.access().map(|a| a.target()))
        {
            if !target.identified()
                || target.ip().to_string() != host.as_str()
                || p.session
                    .as_ref()
                    .and_then(|s| s.access())
                    .is_some_and(|a| a.target() != target)
            {
                return Err(UNVERIFIED);
            }
            Identity::Account(target.clone())
        } else {
            // Older desktop flows have no saved account. Require a selected
            // discovery record and match its unit again on the directed query.
            let mut found = self
                .maintain
                .nearby
                .as_deref()
                .unwrap_or_default()
                .iter()
                .filter(|h| h.address.to_string() == host.as_str());
            let first = found.next().ok_or(UNVERIFIED)?;
            if found.any(|h| h.id != first.id) {
                return Err(CHANGED);
            }
            Identity::Discovered(first.id.clone())
        };
        Ok(Selection {
            host,
            address,
            login,
            signed_in: p.session.as_ref().is_some_and(service::Session::signed_in),
            identity,
        })
    }

    pub(super) fn open_pebble(&mut self, cx: &mut Context<Self>) {
        if self.flow != Some(Flow::Plugins)
            || self.step != WORK
            || self.plugins.busy.is_some()
            || self.plugins.adding_repository
            || self.plugins.matter_direct
            || self.accounts.open()
        {
            return;
        }
        self.close_connect_app();
        self.close_device();
        self.plugins.close_matter();
        // The guide is also available before sign-in. Never take a typed
        // password into a phone setup flow.
        if let Some(selection) = self.login.selection.take() {
            self.login.set(selection, cx);
        } else {
            self.login.clear(cx);
        }
        for field in [&self.plugins.password, &self.plugins.confirm] {
            field.update(cx, |f, cx| f.set_text("", cx));
        }
        self.plugins.pebble = Some(Guide {
            page: Page::File,
            package: Package::Missing,
            selection: self.pebble_selection(cx),
            name: None,
            copied: false,
            visit: Arc::new(()),
        });
        self.step = FINISHED;
        cx.notify();
    }

    fn in_pebble(&self) -> bool {
        self.flow == Some(Flow::Plugins) && self.step == FINISHED && self.plugins.pebble.is_some()
    }

    fn check_pebble_hub(&mut self, copy: bool, cx: &mut Context<Self>) {
        if !self.in_pebble() {
            return;
        }
        let selected = self.pebble_selection(cx);
        let Some(g) = &mut self.plugins.pebble else {
            return;
        };
        let Ok(expected) = &g.selection else { return };
        if selected != g.selection
            || g.page != Page::Phone
            || (copy && !matches!(g.name, Some(Ok(_))))
        {
            return;
        }
        g.name = None;
        g.copied = false;
        g.visit = Arc::new(());
        let visit = g.visit.clone();
        let expected = expected.clone();
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { expected.verify() })
                .await;
            this.update(cx, |this, cx| {
                if !this.in_pebble() {
                    return;
                }
                let now = this.pebble_selection(cx);
                let Some(g) = &mut this.plugins.pebble else {
                    return;
                };
                if !g.current(&visit, &now) {
                    if Arc::ptr_eq(&g.visit, &visit) {
                        g.name = Some(Err(CHANGED));
                        cx.notify();
                    }
                    return;
                }
                if copy && result.is_ok() {
                    if let Ok(link) = &now {
                        cx.write_to_clipboard(ClipboardItem::new_string(link.endpoint()));
                        g.copied = true;
                    }
                }
                g.name = Some(result);
                cx.notify();
            })
            .ok();
        })
        .detach();
        cx.notify();
    }

    fn choose_pbw(&mut self, cx: &mut Context<Self>) {
        if !self.in_pebble() {
            return;
        }
        let Some(g) = &mut self.plugins.pebble else {
            return;
        };
        if g.page != Page::File || g.package == Package::Reading {
            return;
        }
        let old = g.package;
        g.package = Package::Reading;
        let visit = g.visit.clone();
        let choice = cx.prompt_for_paths(gpui::PathPromptOptions {
            files: true,
            directories: false,
            multiple: false,
            prompt: Some("Check PBW".into()),
        });
        cx.spawn(async move |this, cx| {
            let result = match choice.await {
                Ok(Ok(Some(mut files))) if files.len() == 1 => {
                    let path = files.remove(0);
                    cx.background_executor()
                        .spawn(async move { check_package(&path) })
                        .await
                }
                Ok(Ok(None)) => old,
                Ok(Ok(Some(files))) if files.is_empty() => old,
                _ => Package::Unreadable,
            };
            this.update(cx, |this, cx| {
                if !this.in_pebble() {
                    return;
                }
                let now = this.pebble_selection(cx);
                if let Some(g) = &mut this.plugins.pebble {
                    if Arc::ptr_eq(&g.visit, &visit) && g.page == Page::File {
                        g.package = if g.selection == now {
                            result
                        } else {
                            Package::Missing
                        };
                        cx.notify();
                    }
                }
            })
            .ok();
        })
        .detach();
        cx.notify();
    }

    fn pebble_exit(&mut self, cx: &mut Context<Self>) {
        self.close_connect_app();
        self.step = WORK;
        cx.notify()
    }

    fn pebble_page(&mut self, page: Page, cx: &mut Context<Self>) {
        let Some(g) = &mut self.plugins.pebble else {
            return;
        };
        g.page = page;
        g.visit = Arc::new(());
        g.name = None;
        g.copied = false;
        if page == Page::Phone {
            self.check_pebble_hub(false, cx)
        }
        cx.notify();
    }

    pub(super) fn pebble_offer(&self, cx: &mut Context<Self>) -> impl IntoElement {
        row_button(
            ("pebble-guide", 0),
            "Pebble smartwatch",
            false,
            self.plugins.busy.is_none() && !self.plugins.adding_repository,
            cx,
            |this, cx| this.open_pebble(cx),
        )
    }

    pub(super) fn pebble_view(&self, guide: &Guide, cx: &mut Context<Self>) -> AnyElement {
        let mut body = div().flex().flex_col().gap_3();
        let file = guide.page == Page::File;
        let selected = self.pebble_selection(cx);
        if file {
            let file_tint = match guide.package {
                Package::Mismatch | Package::Unreadable => theme::warning(),
                Package::Verified => theme::live(),
                _ => theme::primary(),
            };
            let pick = row_button(
                ("pebble-file", 0),
                "Check a PBW file",
                false,
                guide.package != Package::Reading,
                cx,
                |this, cx| this.choose_pbw(cx),
            );
            let install = "Pair your watch in the Pebble mobile app. Open or share the .pbw file on your phone, choose Pebble if offered and confirm the install.";
            let demo = "Open Harmony-NG on the watch. Choose Try demo to practice offline. Press Back from Activities to exit the demo.";
            body = body
                .child(notice_card(
                    file_tint,
                    "Your watchapp file",
                    guide.package.message(),
                ))
                .child(div().flex().child(pick))
                .when(
                    !matches!(guide.package, Package::Mismatch | Package::Unreadable),
                    |b| b.child(info(install)),
                )
                .child(info(demo));
        } else {
            let result = if selected != guide.selection {
                Some(Err(CHANGED))
            } else if let Err(e) = &guide.selection {
                Some(Err(*e))
            } else {
                guide.name.clone()
            };
            match result {
                Some(Ok(name)) => {
                    if let Ok(link) = &selected {
                        body = body
                            .child(notice_card(
                                theme::warning(),
                                if link.login {
                                    "This Hub requires sign-in"
                                } else {
                                    "Sign-in is off on this Hub"
                                },
                                if link.login { LOGIN_ON } else { LOGIN_OFF },
                            ))
                            .child(
                                div()
                                    .flex()
                                    .flex_col()
                                    .gap_2()
                                    .p(px(16.))
                                    .rounded(px(theme::RADIUS_SMALL_CARD))
                                    .bg(theme::card())
                                    .child(info(name))
                                    .child(
                                        div()
                                            .flex()
                                            .flex_wrap()
                                            .gap_2()
                                            .items_center()
                                            .justify_between()
                                            .child(
                                                div()
                                                    .text_color(theme::primary())
                                                    .font_weight(FontWeight::MEDIUM)
                                                    .child(link.endpoint()),
                                            )
                                            .child(row_button(
                                                ("pebble-copy", 0),
                                                if guide.copied {
                                                    "Copied"
                                                } else {
                                                    "Copy address"
                                                },
                                                false,
                                                true,
                                                cx,
                                                |this, cx| this.check_pebble_hub(true, cx),
                                            )),
                                    ),
                            );
                    }
                }
                Some(Err(reason)) => {
                    body = body.child(problem_card(
                        "Hub address unavailable".to_owned(),
                        reason.to_owned(),
                    ));
                    if selected.is_ok() && selected == guide.selection {
                        body = body.child(div().flex().child(row_button(
                            ("pebble-recheck", 0),
                            "Check again",
                            false,
                            true,
                            cx,
                            |this, cx| this.check_pebble_hub(false, cx),
                        )));
                    }
                }
                None => {
                    body = body.child(status_chip(theme::primary(), "Checking this Hub…", true))
                }
            }
            let refresh = "Keep your phone near the watch. After changing devices or activities, choose Refresh on the watch.";
            let forget = "To disconnect, choose Forget hub and token on the phone. Revoke any old Pebble token in Users & Auth on the Hub.";
            body = body.child(info(refresh)).child(info(forget));
        }
        let back = secondary_button("pebble-back", text::BACK, cx, move |this, _, cx| {
            if file {
                this.pebble_exit(cx)
            } else {
                this.pebble_page(Page::File, cx)
            }
        });
        let forward = primary_button(
            "pebble-next",
            if file { "Phone settings" } else { "Done" },
            guide.package != Package::Reading,
            cx,
            move |this, _, cx| {
                if file {
                    this.pebble_page(Page::Phone, cx)
                } else {
                    this.pebble_exit(cx)
                }
            },
        );
        let (title, detail) = if file {
            ("Set up your Pebble", "Your watch uses the paired phone to reach one Harmony-NG 4.x Hub. No Hub plugin or remote pairing is needed.")
        } else {
            (
                "Check your Hub",
                "Open Harmony-NG settings in the Pebble app on trusted Wi-Fi.",
            )
        };
        // The shared layout scrolls. Give each page its own scroll state so
        // Back and Next cannot land halfway through the other page's warning.
        div()
            .id(if file { "pebble-watch" } else { "pebble-phone" })
            .flex_1()
            .min_h(px(0.))
            .flex()
            .flex_col()
            .child(step_layout(
                self.narrow,
                watch(),
                title,
                detail,
                body,
                footer(Some(back.into_any_element()), forward),
            ))
            .into_any_element()
    }
}

fn watch() -> impl IntoElement {
    let band = || div().w(px(96.)).h(px(66.)).bg(theme::key_raised());
    div()
        .w(px(224.))
        .flex_none()
        .flex()
        .flex_col()
        .items_center()
        .child(band())
        .child(
            div()
                .p(px(12.))
                .bg(theme::divider())
                .rounded(px(24.))
                .child(
                    div()
                        .w(px(146.))
                        .h(px(172.))
                        .p(px(12.))
                        .flex()
                        .flex_col()
                        .justify_center()
                        .gap_3()
                        .rounded(px(14.))
                        .bg(theme::canvas())
                        .child(
                            div()
                                .text_color(theme::primary())
                                .text_size(px(14.))
                                .child("Activities"),
                        )
                        .child(
                            div()
                                .rounded_md()
                                .bg(theme::primary_container())
                                .px_2()
                                .py_2()
                                .font_weight(FontWeight::MEDIUM)
                                .child("Movie night"),
                        )
                        .child(div().px_2().child("Music"))
                        .child(div().px_2().child("Refresh")),
                ),
        )
        .child(band())
}

#[cfg(test)]
mod tests;
