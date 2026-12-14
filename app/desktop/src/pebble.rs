//! Address-only onboarding for a watch app that connects through its paired phone.
//! The host owns Hub selection, freshness and authorization. This view never asks
//! for a password or creates an access grant.

use super::gallery::{control, panel, row, stack, text, ACCENT, CAUTION, DIM, FIELD, INK, SURFACE};
use super::*;
use gpui::{ClipboardItem, FocusHandle, Focusable};
use std::{net::Ipv4Addr, sync::Arc};

/// Non-secret projection of one authorized, independently identified 4.x Hub.
/// Change the generation on every selection, reconnect or access change, even
/// when returning to the same Hub. Never use a session secret as the generation.
#[derive(Clone, PartialEq, Eq)]
pub struct Hub {
    pub generation: u64,
    pub unit_id: String,
    pub name: String,
    pub host: String,
    pub ip: Ipv4Addr,
    pub port: u16,
    pub sign_in_required: bool,
}

impl Hub {
    fn endpoint(&self) -> Option<String> {
        if !self.ip.is_private() || self.port != 8089 || self.unit_id.trim().is_empty() {
            return None;
        }
        let host = self.host.to_ascii_lowercase();
        let local = host.strip_suffix(".local").is_some_and(|label| {
            (1..=63).contains(&label.len())
                && !label.starts_with('-')
                && !label.ends_with('-')
                && label
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || c == b'-')
        });
        (local || host == self.ip.to_string()).then(|| format!("{host}:{}", self.port))
    }
}

/// Return None for missing, ambiguous, incompatible or unauthorized Hubs.
/// Neither operation needs a reusable credential.
pub trait HubCheck: Send + Sync + 'static {
    /// Instant snapshot from the host's current selection, read on the UI thread.
    fn selected(&self) -> Option<Hub>;

    /// On a worker, freshly verify identity, resolved address and sign-in state.
    /// Check identity again after reading status. Never echo a cached selection.
    fn confirm(&self, expected: &Hub) -> Option<Hub>;
}

#[derive(Default)]
enum Page {
    #[default]
    Apps,
    File,
    Checking(Arc<Request>),
    Unavailable,
    Phone {
        copied: bool,
    },
}

struct Request {
    target: Hub,
    copy: bool,
}

#[derive(Default)]
struct Guide {
    page: Page,
    selected: Option<Hub>,
}

impl Guide {
    fn open(&mut self, selected: Option<Hub>) {
        self.page = Page::File;
        self.selected = selected.filter(|h| h.endpoint().is_some());
    }

    fn begin(&mut self, now: Option<Hub>, copy: bool) -> Option<Arc<Request>> {
        let allowed = match self.page {
            Page::Phone { .. } => copy,
            Page::File | Page::Unavailable => !copy,
            _ => false,
        };
        if !allowed {
            return None;
        }
        let Some(target) = now.filter(|h| self.selected.as_ref() == Some(h)) else {
            self.page = Page::Unavailable;
            return None;
        };
        let request = Arc::new(Request { target, copy });
        self.page = Page::Checking(request.clone());
        Some(request)
    }

    // Ignore superseded requests even if the same Hub was selected again.
    fn finish(
        &mut self,
        request: &Arc<Request>,
        observed: Option<Hub>,
        now: Option<Hub>,
    ) -> Option<String> {
        if !matches!(&self.page, Page::Checking(p) if Arc::ptr_eq(p, request)) {
            return None;
        }
        let expected = Some(&request.target);
        if self.selected.as_ref() != expected
            || now.as_ref() != expected
            || observed.as_ref() != expected
        {
            self.page = Page::Unavailable;
            return None;
        }
        self.page = Page::Phone {
            copied: request.copy,
        };
        if request.copy {
            request.target.endpoint()
        } else {
            None
        }
    }
}

pub struct ConnectApp {
    source: Arc<dyn HubCheck>,
    guide: Guide,
    focus: FocusHandle,
    scroll: ScrollHandle,
}

impl ConnectApp {
    pub fn new(source: Arc<dyn HubCheck>, cx: &mut Context<Self>) -> Self {
        Self {
            source,
            guide: Guide::default(),
            focus: cx.focus_handle(),
            scroll: ScrollHandle::new(),
        }
    }

    /// Invalidate outstanding callbacks before navigating away or changing Hubs.
    pub fn reset(&mut self, cx: &mut Context<Self>) {
        self.guide = Guide::default();
        self.scroll.set_offset(Default::default());
        cx.notify();
    }

    fn check(&mut self, copy: bool, cx: &mut Context<Self>) {
        let request = self.guide.begin(self.source.selected(), copy);
        cx.notify();
        let Some(request) = request else { return };
        let source = self.source.clone();
        let target = request.target.clone();
        cx.spawn(async move |this, cx| {
            let observed = cx
                .background_executor()
                .spawn(async move { source.confirm(&target) })
                .await;
            this.update(cx, |this, cx| {
                let now = this.source.selected();
                if let Some(address) = this.guide.finish(&request, observed, now) {
                    cx.write_to_clipboard(ClipboardItem::new_string(address));
                }
                cx.notify();
            })
            .ok();
        })
        .detach();
    }
}

impl Focusable for ConnectApp {
    fn focus_handle(&self, _: &App) -> FocusHandle {
        self.focus.clone()
    }
}

fn note(value: impl Into<gpui::SharedString>) -> Div {
    text(value, 14., DIM)
}

fn button(
    id: &'static str,
    title: &'static str,
    cx: &Context<ConnectApp>,
    action: impl Fn(&mut ConnectApp, &mut Window, &mut Context<ConnectApp>) + 'static,
) -> impl IntoElement {
    let base = row()
        .flex_none()
        .h(px(38.))
        .px_3()
        .rounded_lg()
        .bg(rgb(FIELD))
        .child(text(title, 14., ACCENT).font_weight(FontWeight::MEDIUM));
    control(base, id, title, cx, action)
}

fn step(title: &'static str, text: &'static str) -> Div {
    panel()
        .p_4()
        .child(div().font_weight(FontWeight::SEMIBOLD).child(title))
        .child(note(text))
}

// Use the same palette as the preview. No watch binary or product artwork.
fn introduction(compact: bool) -> Div {
    let band = || {
        div()
            .w(px(80.))
            .h(px(if compact { 12. } else { 34. }))
            .bg(rgb(0x26344d))
    };
    let screen = stack()
        .w(px(138.))
        .h(px(if compact { 108. } else { 148. }))
        .p_3()
        .justify_center()
        .border_8()
        .border_color(rgb(0x35445c))
        .rounded_2xl()
        .bg(rgb(SURFACE))
        .child(div().text_sm().text_color(rgb(ACCENT)).child("Activities"))
        .child(
            div()
                .text_sm()
                .p_2()
                .rounded_md()
                .bg(rgb(0x0c4a6e))
                .child("Watch TV"),
        )
        .when(!compact, |v| v.child(note("Music")));
    let watch = stack()
        .items_center()
        .gap_0()
        .flex_none()
        .child(band())
        .child(screen)
        .child(band());
    stack().flex_none().child(watch).child(step("Pebble smartwatch",
        "Use your paired phone to control a Harmony-NG 4.x Hub over Wi-Fi. Bring your own .pbw file."))
}

fn file_steps() -> Div {
    stack().flex_none()
        .child(step("1   Find your watch app",
            "Use a Harmony-NG .pbw file from a source you trust. Without one, you can still review the connection steps."))
        .child(step("2   Install from your phone",
            "Pair the watch in the Pebble mobile app. Open the .pbw file on your phone, choose Pebble and confirm installation."))
        .child(step("3   Try it offline",
            "Open Harmony-NG on the watch and choose Try demo. Press Back from Activities to leave the demo."))
}

fn phone(hub: &Hub, address: String) -> Div {
    let instructions = if hub.sign_in_required {
        step(
            "This Hub requires sign-in",
            "Keep sign-in on. Use Try demo on the watch until secure sign-in is available.",
        )
    } else {
        step("Sign-in is off on this Hub", concat!(
            "On trusted Wi-Fi, open Harmony-NG settings in the Pebble mobile app. ",
            "If switching Hubs, choose Forget hub and token first. Enter this address, ",
            "leave the token blank and choose Connect hub. Refresh the watch after making changes."))
    };
    let target = panel()
        .p_4()
        .child(note(hub.name.clone()).truncate())
        .child(
            div()
                .font_weight(FontWeight::SEMIBOLD)
                .text_color(rgb(ACCENT))
                .child(address),
        );
    let warning = note("The phone uses unencrypted HTTP. Never enter a password or access token.");
    stack()
        .flex_none()
        .child(target)
        .child(warning.text_color(rgb(CAUTION)))
        .child(instructions)
}

impl Render for ConnectApp {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let mut actions = row().flex_none().flex_wrap();
        let mut content = stack()
            .id("guide")
            .flex_1()
            .min_h_0()
            .overflow_y_scroll()
            .track_scroll(&self.scroll);
        let page = &self.guide.page;
        let home = matches!(page, Page::Apps);
        if !home {
            actions = actions.child(button("exit", "Back to apps", cx, |this, _, cx| {
                this.reset(cx)
            }));
        }
        match page {
            Page::Apps => {
                content = content.child(introduction(window.viewport_size().height < px(560.)));
                actions = actions.child(button("pebble", "Set up Pebble", cx, |this, _, cx| {
                    this.guide.open(this.source.selected());
                    this.scroll.set_offset(Default::default());
                    cx.notify();
                }));
            }
            Page::File => {
                content = content.child(file_steps());
                actions =
                    actions.child(button("phone", "Check selected Hub", cx, |this, _, cx| {
                        this.scroll.set_offset(Default::default());
                        this.check(false, cx);
                    }));
            }
            Page::Checking(_) => content = content.child(note("Checking the selected Hub…")),
            Page::Phone { copied } if self.guide.selected == self.source.selected() => {
                if let Some(hub) = &self.guide.selected {
                    if let Some(address) = hub.endpoint() {
                        content = content.child(phone(hub, address));
                        actions = actions.child(button(
                            "copy",
                            if *copied { "Copied" } else { "Copy address" },
                            cx,
                            |this, _, cx| this.check(true, cx),
                        ));
                    }
                }
            }
            _ => {
                let help =
                    "Check Wi-Fi. Select the Hub again if its address or your account changed.";
                content = content.child(step("Hub address unavailable", help));
                if self.guide.selected.is_some() && self.guide.selected == self.source.selected() {
                    actions = actions.child(button("retry", "Check again", cx, |this, _, cx| {
                        this.check(false, cx)
                    }));
                }
            }
        }
        stack()
            .size_full()
            .p_5()
            .gap_4()
            .bg(rgb(SURFACE))
            .text_color(rgb(INK))
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|this, e, w, cx| navigate(e, &this.scroll, w, cx)))
            .child(
                div()
                    .text_2xl()
                    .font_weight(FontWeight::SEMIBOLD)
                    .child(if home {
                        "Connect another app"
                    } else {
                        "Pebble smartwatch"
                    }),
            )
            .child(content)
            .child(actions)
    }
}

#[cfg(test)]
mod tests;
