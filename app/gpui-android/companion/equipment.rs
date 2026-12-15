//! The same GPUI equipment editor used in Setup, with Companion's authenticated client.
use super::{Context, HngApp, HubError};
use gpui::AppContext;
use hng_desktop::equipment::{Area, Event, Link, Panel};
use hng_plugins::api::Method;
use hng_remotes::Kind;

impl HngApp {
    pub(super) fn open_library(&mut self, cx: &mut Context<Self>) {
        self.open_native_sheet(None, cx);
    }

    pub(super) fn open_native_sheet(&mut self, slot: Option<u8>, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let Some(unit) = self
            .login
            .as_ref()
            .filter(|l| l.role == "admin")
            .and_then(|l| l.unit.as_deref())
        else {
            self.show_snack(
                "Sign in as administrator on an identified Hub first.",
                true,
                cx,
            );
            return;
        };
        let remote = slot.and_then(|slot| {
            let kind = if slot == 0 {
                Kind::Ps3
            } else {
                Kind::Rf { slot }
            };
            self.remotes
                .remotes
                .list()
                .into_iter()
                .find(|r| r.kind == kind)
                .cloned()
        });
        if slot.is_some() && remote.is_none() {
            self.show_snack("Refresh the remote list and try again.", true, cx);
            return;
        }
        let link = Link::live(move |call| {
            let result = match call.method {
                Method::Get => hub.get(call.path),
                Method::Post => {
                    let body = serde_json::from_str(call.body.as_deref().unwrap_or("{}"))
                        .map_err(|_| "Invalid request")?;
                    hub.post_waiting(call.path, body, call.timeout)
                }
            };
            match result {
                Err(HubError::Status(404, _)) if call.path == "/api/plugins" => {
                    Ok(serde_json::json!({"plugins":[],"unsupported":true}))
                }
                other => other.map_err(|e| e.to_string()),
            }
        })
        .bound_to(Some(unit));
        let area = if slot.is_some() {
            Area::Remotes
        } else {
            Area::Devices
        };
        let panel =
            cx.new(|cx| Panel::open(link, area, false, self.hub_name.to_string(), remote, cx));
        cx.subscribe(&panel, |this, panel, event: &Event, cx| {
            if matches!(event, Event::Close) {
                this.equipment = None;
                if panel.read(cx).changed() {
                    if this.screen == super::Screen::Remotes {
                        this.open_remotes(cx);
                    } else {
                        this.reload(true, cx);
                    }
                }
                cx.notify();
            }
        })
        .detach();
        self.equipment = Some(panel);
        cx.notify();
    }
}

impl HngApp {
    pub fn android_back(&mut self, cx: &mut Context<Self>) {
        use super::{Mode, Screen, Tab};
        if let Some(panel) = &self.equipment {
            panel.update(cx, |p, cx| p.android_back(cx));
            return;
        }
        if self.signing_in {
            return;
        }
        self.release_held();
        self.armed = None;
        self.coast = None;
        self.swiping = None;
        if self.sheet.take().is_some() {
            cx.notify();
            return;
        }
        match self.screen {
            Screen::Hubs if self.hubs.manual => self.hubs.manual = false,
            Screen::Hubs => hng_android_platform::minimize(),
            Screen::SignIn => self.show_hubs(cx),
            Screen::Loading => return,
            Screen::HubPage | Screen::Remotes | Screen::Plugins => self.hubs_back(cx),
            Screen::Remote if self.home.editor.is_some() => self.dismiss_mobile_editor(cx),
            Screen::Remote if self.home_open => self.show_hubs(cx),
            Screen::Remote if self.device_page.is_some() => self.open_device_page(None, cx),
            Screen::Remote if self.mode != Mode::Buttons => self.mode = Mode::Buttons,
            Screen::Remote if self.tab != Tab::Activity => self.tab = Tab::Activity,
            Screen::Remote => self.open_home(cx),
        }
        cx.notify();
    }

    pub fn android_lifecycle(&mut self, phase: gpui::AppLifecyclePhase, cx: &mut Context<Self>) {
        use gpui::AppLifecyclePhase::*;
        if matches!(phase, Inactive | Background | Disconnected) {
            // Do not let a held key, coast animation or pending tap outlive focus.
            self.release_held();
            self.armed = None;
            self.coast = None;
            self.swiping = None;
            self.confirm = None;
            self.touch = Default::default();
            self.clear_mobile_codes(cx);
            cx.notify();
        }
        if phase == Foreground
            && self.screen == super::Screen::Remote
            && self.equipment.is_none()
            && self.home.editor.is_none()
            && self.pending.is_none()
        {
            self.reload(true, cx);
        }
    }
}
