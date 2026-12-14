use super::*;
use crate::{
    icons::*,
    model::{number, text, Activity, Device},
};
use gpui::{linear_color_stop, linear_gradient, point, rgb, rgba, BoxShadow, ElementId};

#[derive(PartialEq, Eq, Clone, Copy)]
pub enum Style {
    Normal,
    Accent,
    Danger,
    Selected,
}

pub fn line() -> Div {
    div().flex().items_center().min_w_0()
}
pub fn stack() -> Div {
    div().flex().flex_col().min_w_0()
}
pub fn fill() -> Div {
    div().flex_1().min_w_0()
}
pub fn small(label: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(13.))
        .text_color(rgb(MUTED))
        .child(label.into())
}
pub fn title(label: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(22.))
        .font_weight(FontWeight::SEMIBOLD)
        .child(label.into())
}
pub fn caption(label: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(11.))
        .font_weight(FontWeight::SEMIBOLD)
        .text_color(rgb(MUTED))
        .child(label.into())
}
pub fn card() -> Div {
    stack()
        .flex_none()
        .p(px(18.))
        .rounded(px(17.))
        .bg(theme::card())
        .border_1()
        .border_color(theme::divider())
        .gap_3()
}
pub fn dot(color: u32) -> Div {
    div().flex_none().size(px(7.)).rounded_full().bg(rgb(color))
}
struct Hint(SharedString);

impl Render for Hint {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        div()
            .max_w(px(330.))
            .rounded(px(9.))
            .px_3()
            .py_2()
            .shadow_lg()
            .bg(theme::key_raised())
            .border_1()
            .border_color(theme::divider())
            .text_color(rgb(LIGHT))
            .text_size(px(13.))
            .child(self.0.clone())
    }
}

fn hint(text: impl Into<SharedString>) -> impl Fn(&mut Window, &mut App) -> gpui::AnyView {
    let text = text.into();
    move |_, cx| cx.new(|_| Hint(text.clone())).into()
}

pub fn control(
    layout: Div,
    id: impl Into<SharedString>,
    label: impl Into<SharedString>,
    enabled: bool,
    cx: &mut Context<Companion>,
    action: impl Fn(&mut Companion, &mut Window, &mut Context<Companion>) + 'static,
) -> gpui::Stateful<Div> {
    layout
        .id(ElementId::Name(id.into()))
        .role(Role::Button)
        .aria_label(label.into())
        .border_1()
        .border_color(rgba(0))
        .when(enabled, |v| {
            v.focusable()
                .tab_stop(true)
                .cursor_pointer()
                .focus(|s| s.border_color(rgb(BLUE)))
                .active(|s| s.opacity(0.68))
                .on_click(cx.listener(move |this, _, window, cx| action(this, window, cx)))
        })
        .when(!enabled, |v| v.opacity(0.38))
}
pub fn button(
    id: impl Into<SharedString>,
    label: impl Into<SharedString>,
    style: Style,
    enabled: bool,
    cx: &mut Context<Companion>,
    action: impl Fn(&mut Companion, &mut Window, &mut Context<Companion>) + 'static,
) -> AnyElement {
    let label = label.into();
    let (bg, fg, hover) = match style {
        Style::Normal => (theme::key_raised(), rgb(LIGHT), rgb(0x324665)),
        Style::Selected => (theme::primary_container(), rgb(0xceefff), rgb(0x14557c)),
        Style::Accent => (theme::primary(), rgb(DARK), rgb(0x7dd6fa)),
        Style::Danger => (theme::power_container(), rgb(RED), rgb(0x722032)),
    };
    let layout = line()
        .justify_center()
        .flex_none()
        .h(px(38.))
        .px(px(15.))
        .rounded(px(11.))
        .bg(bg)
        .text_color(fg)
        .font_weight(FontWeight::MEDIUM)
        .text_size(px(13.))
        .child(label.clone())
        .when(enabled, |v| v.hover(|s| s.bg(hover)));
    control(layout, id, label, enabled, cx, action).into_any_element()
}
pub fn icon_button(
    id: impl Into<SharedString>,
    name: &'static str,
    label: &'static str,
    enabled: bool,
    cx: &mut Context<Companion>,
    action: impl Fn(&mut Companion, &mut Window, &mut Context<Companion>) + 'static,
) -> AnyElement {
    control(
        line()
            .size(px(35.))
            .justify_center()
            .rounded(px(10.))
            .flex_none()
            .bg(theme::key())
            .when(enabled, |v| v.hover(|s| s.bg(theme::key_raised())))
            .child(glyph(name, LIGHT, 17.)),
        id,
        label,
        enabled,
        cx,
        action,
    )
    .tooltip(hint(label))
    .into_any_element()
}
pub fn warning(message: &str) -> Div {
    div()
        .flex_none()
        .rounded(px(10.))
        .bg(rgb(0x382528))
        .text_color(rgb(0xffc1a8))
        .px_4()
        .py_3()
        .text_size(px(13.))
        .child(message.to_owned())
}
fn brand() -> Div {
    line()
        .flex_none()
        .gap_2()
        .child(
            line()
                .size(px(30.))
                .justify_center()
                .bg(rgb(0x103953))
                .rounded_full()
                .child(div().size(px(11.)).rounded_full().bg(theme::primary())),
        )
        .child(
            div()
                .text_size(px(17.))
                .font_weight(FontWeight::SEMIBOLD)
                .child("Harmony-NG"),
        )
}
fn label_row(name: &str, icon: &'static str, selected: bool) -> Div {
    line()
        .flex_none()
        .gap_3()
        .rounded(px(11.))
        .px_3()
        .h(px(43.))
        .w_full()
        .text_color(if selected {
            rgb(0xdaf4ff)
        } else {
            rgb(0xc0cee0)
        })
        .bg(if selected { theme::running() } else { rgba(0) })
        .hover(|s| s.bg(theme::key()))
        .child(glyph(icon, if selected { BLUE } else { MUTED }, 18.))
        .child(div().flex_1().truncate().child(name.to_owned()))
}

impl Companion {
    pub fn connect_view(&self, cx: &mut Context<Self>) -> AnyElement {
        let enabled = self.pending.is_none();
        let narrow = self.width < 810.;
        let mut content = stack().w_full().max_w(px(444.)).gap_4().flex_none();
        let mut info = stack().w(px(286.)).flex_none().gap_3();
        if self.login.is_some() {
            content = content
                .child(title("Sign in to your Hub"))
                .child(small(self.form.title()))
                .child(self.form.render(!enabled, cx));
        } else {
            let mut found = stack().gap_2().child(
                line()
                    .justify_between()
                    .child(caption(if self.searching {
                        "SEARCHING THIS NETWORK…"
                    } else {
                        "NEARBY HUBS"
                    }))
                    .child(icon_button(
                        "scan",
                        "refresh",
                        "Search again",
                        !self.searching && enabled,
                        cx,
                        |this, _, cx| this.discover(cx),
                    )),
            );
            if self.nearby.is_empty() && !self.searching {
                found = found.child(small(
                    "No Hubs found yet. Check Wi-Fi or enter the address below.",
                ));
            }
            for (n, hub) in self.nearby.iter().enumerate() {
                let address = hub.address.to_string();
                let ram = hng_core::hub::account::ram::label(
                    self.confirmed.lookup(&hub.id, std::slice::from_ref(hub)),
                );
                let detail = match &hub.version {
                    Some(v) => format!("Online · v{v} · {address}"),
                    None => format!("Online · {address}"),
                };
                let row = line()
                    .p_3()
                    .flex_none()
                    .rounded(px(12.))
                    .bg(theme::key())
                    .hover(|s| s.bg(theme::key_raised()))
                    .gap_3()
                    .child(glyph("hub", BLUE, 24.))
                    .child(
                        stack()
                            .flex_1()
                            .child(div().truncate().child(hub.name.clone()))
                            .min_w_0()
                            .child(small(detail.clone()).truncate()),
                    )
                    .child(small(ram).text_color(rgb(BLUE)).flex_none())
                    .child(glyph("DirectionRight", MUTED, 16.));
                found = found.child(control(
                    row,
                    format!("found-{n}"),
                    format!("{} · {ram} · {detail}", hub.name),
                    enabled,
                    cx,
                    move |this, _, cx| {
                        set(&this.address, &address, cx);
                        this.connect(cx);
                    },
                ));
            }
            content=content.child(title("Connect to a Hub")).child(found)
                .when(enabled,|v|v.child(stack().gap_2().child(caption("HUB ADDRESS")).child(self.address.clone())))
                .when(!enabled,|v|v.child(small("Checking the selected Hub…")))
                .child(small("Enter a local Hub or a trusted HTTPS address. HTTP defaults to 8089 and HTTPS to 443. You can specify a port."));
            if account_form::supports_saved(CLIENT) && enabled {
                content = content.child(line().child(account_form::action(
                    "saved-hubs",
                    if self.saved.is_some() {
                        "Hide saved accounts"
                    } else {
                        "Saved accounts on this PC"
                    },
                    cx,
                    |this, cx| this.saved_accounts(cx),
                )));
                if let Some(saved) = &self.saved {
                    content=content.child(small(if saved.is_empty(){"No accounts remembered by Companion."}
                        else{"Forget removes access from this PC only. Connect and sign out to revoke it on the Hub."}));
                    for (i, p) in saved.iter().cloned().enumerate() {
                        let confirm = self.forget.as_ref() == Some(&p);
                        let mut actions = line().gap_2().child(account_form::action(
                            ("forget-profile", i),
                            if confirm {
                                "Confirm local removal"
                            } else {
                                "Forget this Hub"
                            },
                            cx,
                            {
                                let item = p.clone();
                                move |this, cx| this.forget_account(item.clone(), cx)
                            },
                        ));
                        if confirm {
                            actions = actions.child(account_form::action(
                                "cancel-removal",
                                "Cancel",
                                cx,
                                |this, cx| {
                                    this.forget = None;
                                    cx.notify()
                                },
                            ))
                        }
                        content = content
                            .child(small(format!(
                                "{} · {} · {}",
                                p.name, p.address, p.username
                            )))
                            .child(actions);
                    }
                }
            }
        }
        content = content
            .when_some(self.problem.as_ref(), |v, m| v.child(warning(m)))
            .child(
                line()
                    .justify_between()
                    .gap_2()
                    .child(button(
                        "connect-back",
                        if self.login.is_some() {
                            "Back"
                        } else {
                            "Try demo"
                        },
                        Style::Normal,
                        enabled,
                        cx,
                        |this, w, cx| {
                            if this.login.is_some() {
                                this.disconnect(cx)
                            } else {
                                this.open_demo(w, cx)
                            }
                        },
                    ))
                    .child(button(
                        "connect",
                        self.pending.unwrap_or(if self.login.is_some() {
                            "Sign in once"
                        } else {
                            "Connect"
                        }),
                        Style::Accent,
                        enabled,
                        cx,
                        |this, _, cx| this.connect(cx),
                    )),
            );
        info = info
            .child(brand())
            .child(
                div()
                    .text_size(px(29.))
                    .font_weight(FontWeight::SEMIBOLD)
                    .child("Companion"),
            )
            .child(div().my_3().child(hub_art()))
            .child(small(
                "Control activities, devices and remotes on a Hub running Harmony-NG.",
            ))
            .child(small(
                "For a stock Logitech Hub, use Harmony-NG Setup first.",
            ));
        div()
            .size_full()
            .id("connect-scroll")
            .overflow_y_scroll()
            .child(
                line()
                    .w_full()
                    .min_h_full()
                    .justify_center()
                    .p(px(if narrow { 20. } else { 38. }))
                    .gap(px(60.))
                    .when(!narrow, |v| v.child(info))
                    .child(
                        stack()
                            .w_full()
                            .max_w(px(472.))
                            .gap_5()
                            .when(narrow, |v| v.child(brand()))
                            .child(card().p(px(if narrow { 19. } else { 26. })).child(content)),
                    ),
            )
            .into_any_element()
    }

    fn compact(&self) -> bool {
        self.width < 760.
    }
    fn split(&self) -> bool {
        self.width >= 1000.
    }
    fn header(&self, hub: &Hub, cx: &mut Context<Self>) -> Div {
        let narrow = self.compact();
        let (status, color) = if self.demo() {
            ("Demo", 0xf5c661)
        } else if !self.online {
            ("Offline", RED)
        } else if self.live {
            ("Live", GREEN)
        } else {
            ("Polling", BLUE)
        };
        let can_leave = self.pending.is_none();
        line()
            .h(px(66.))
            .flex_none()
            .px(px(if narrow { 14. } else { 24. }))
            .gap_3()
            .bg(theme::nav())
            .border_b_1()
            .border_color(theme::divider())
            .when(!narrow, |v| v.child(div().w(px(192.)).child(brand())))
            .when(narrow, |v| {
                v.child(icon_button(
                    "drawer",
                    if self.sidebar { "close" } else { "Menu" },
                    "Browse Hub",
                    true,
                    cx,
                    |this, _, cx| {
                        this.sidebar = !this.sidebar;
                        cx.notify();
                    },
                ))
            })
            .child(
                stack()
                    .flex_1()
                    .child(
                        div()
                            .truncate()
                            .font_weight(FontWeight::SEMIBOLD)
                            .child(hub.name.clone()),
                    )
                    .child(small(hub.subtitle(self.width > 880.)).truncate()),
            )
            .child(
                line().gap_2().child(dot(color)).child(
                    div()
                        .text_color(rgb(color))
                        .text_size(px(12.))
                        .child(status),
                ),
            )
            .when(!self.demo(), |v| {
                v.child(icon_button(
                    "refresh",
                    "refresh",
                    "Refresh",
                    can_leave,
                    cx,
                    |this, _, cx| this.refresh(cx),
                ))
            })
            .when(self.client.as_ref().is_some_and(Client::remembered), |v| {
                v.child(button(
                    "choose-another",
                    "Switch Hub",
                    Style::Normal,
                    can_leave,
                    cx,
                    |this, _, cx| this.switch_hub(cx),
                ))
            })
            .when(!self.preview_only, |v| {
                let label = if self.demo() {
                    "Exit demo"
                } else if self.client.as_ref().is_some_and(Client::signed_in) {
                    "Sign out"
                } else {
                    "Switch Hub"
                };
                if narrow {
                    v.child(icon_button(
                        "disconnect",
                        "switch",
                        label,
                        can_leave,
                        cx,
                        |this, _, cx| this.disconnect(cx),
                    ))
                } else {
                    v.child(button(
                        "disconnect",
                        label,
                        Style::Normal,
                        can_leave,
                        cx,
                        |this, _, cx| this.disconnect(cx),
                    ))
                }
            })
    }
    fn navigation(&self, hub: &Hub, cx: &mut Context<Self>) -> AnyElement {
        let mut items = stack().gap_1().px_3().py_4();
        let selected = hub.selected();
        let current = hub
            .activity(&hub.state.activity)
            .map(|a| a.name.as_str())
            .filter(|_| hub.state.phase != 0)
            .unwrap_or("All off");
        let playing = stack()
            .gap_2()
            .p_3()
            .flex_none()
            .rounded(px(13.))
            .bg(theme::card())
            .hover(|s| s.bg(theme::key()))
            .child(
                line()
                    .gap_2()
                    .child(dot(if hub.state.phase == 0 { MUTED } else { GREEN }))
                    .child(caption("CURRENT ACTIVITY")),
            )
            .child(
                div()
                    .text_size(px(16.))
                    .font_weight(FontWeight::MEDIUM)
                    .truncate()
                    .child(current.to_owned()),
            );
        items = items
            .child(control(
                playing,
                "current",
                "Go to current activity",
                true,
                cx,
                move |this, w, cx| this.choose(selected.clone(), w, cx),
            ))
            .child(
                line()
                    .px_2()
                    .mt_4()
                    .h(px(36.))
                    .justify_between()
                    .child(caption("ACTIVITIES"))
                    .when(hub.admin, |v| {
                        v.child(icon_button(
                            "create",
                            "plus",
                            "Create activity",
                            self.may_operate(),
                            cx,
                            |this, w, cx| this.open_editor(true, w, cx),
                        ))
                    }),
            );
        for (i, a) in hub.activities.iter().enumerate() {
            let page = Page::Activity(a.id.clone());
            let row = label_row(&a.name, activity_icon(&a.name), self.page == page)
                .when(hub.state.running(&a.id), |r| r.child(dot(GREEN)));
            items = items.child(control(
                row,
                format!("a{i}"),
                a.name.clone(),
                true,
                cx,
                move |this, w, cx| this.choose(page.clone(), w, cx),
            ));
        }
        if hub.activities.is_empty() {
            items = items.child(small("No activities yet").p_2());
        }
        items = items.child(
            line()
                .px_2()
                .mt_4()
                .h(px(36.))
                .justify_between()
                .child(caption("DEVICES"))
                .when(hub.admin, |v| {
                    v.child(icon_button(
                        "add-device",
                        "plus",
                        "Add or manage devices",
                        self.may_operate(),
                        cx,
                        |this, _, cx| this.open_equipment(Area::Devices, cx),
                    ))
                }),
        );
        for (i, d) in hub.devices.iter().enumerate() {
            let page = Page::Device(d.id.clone());
            let row = label_row(
                &d.name,
                device_icon(text(&d.raw, "type")),
                self.page == page,
            );
            items = items.child(control(
                row,
                format!("d{i}"),
                d.name.clone(),
                true,
                cx,
                move |this, w, cx| this.choose(page.clone(), w, cx),
            ));
        }
        if hub.devices.is_empty() {
            items = items.child(small("No devices yet").p_2());
        }
        items = items
            .child(div().my_3().h(px(1.)).bg(theme::divider()))
            .child(control(
                label_row("Remotes", "remote", self.page == Page::Remotes),
                "remotes",
                "Remotes",
                true,
                cx,
                |this, w, cx| this.choose(Page::Remotes, w, cx),
            ));
        stack()
            .flex_none()
            .h_full()
            .when(self.compact(), |v| v.w_full())
            .when(!self.compact(), |v| v.w(px(231.)))
            .bg(theme::nav())
            .border_r_1()
            .border_color(theme::divider())
            .child(
                div()
                    .id("nav-scroll")
                    .flex_1()
                    .min_h_0()
                    .overflow_y_scroll()
                    .child(items),
            )
            .child(
                div().flex_none().p_4().child(control(
                    line()
                        .gap_2()
                        .h(px(43.))
                        .justify_center()
                        .bg(theme::power_container())
                        .rounded(px(12.))
                        .text_color(rgb(RED))
                        .font_weight(FontWeight::MEDIUM)
                        .child(glyph("power", RED, 17.))
                        .child("All off"),
                    "all-off",
                    "Power off current activity",
                    self.may_operate() && hub.state.phase != 0,
                    cx,
                    |this, w, cx| this.switch(None, w, cx),
                )),
            )
            .into_any_element()
    }
    pub fn console(&self, hub: &Hub, cx: &mut Context<Self>) -> AnyElement {
        let nav = !self.compact() || self.sidebar;
        let show = !self.compact() || !self.sidebar;
        let body = match &self.page {
            Page::Home => self.home(hub, cx),
            Page::Activity(k) => self.control_page(hub, hub.activity(k), None, cx),
            Page::Device(k) => self.control_page(hub, None, hub.device(k), cx),
            Page::Remotes => self.remotes_view(hub, cx),
        };
        stack()
            .size_full()
            .child(self.header(hub, cx))
            .when_some(self.problem.as_ref(), |v, p| v.child(warning(p)))
            .child(
                div()
                    .flex()
                    .flex_1()
                    .min_h_0()
                    .when(nav, |v| v.child(self.navigation(hub, cx)))
                    .when(show, |v| {
                        v.child(
                            div()
                                .id("view-scroll")
                                .min_w_0()
                                .flex_1()
                                .overflow_y_scroll()
                                .child(body),
                        )
                    }),
            )
            .into_any_element()
    }
    fn home(&self, hub: &Hub, cx: &mut Context<Self>) -> AnyElement {
        let mut body=stack().gap_4().w_full().max_w(px(620.)).child(caption("ACTIVITIES"))
            .child(title(if hub.activities.is_empty() {"Create your first activity"} else {"Choose an activity"}))
            .child(small(if hub.activities.is_empty() && hub.devices.is_empty() {"Add devices in Harmony-NG Setup first."}
                else {"Choose an activity to review its devices and steps. Press Start when you’re ready."}));
        for (i, a) in hub.activities.iter().enumerate() {
            let page = Page::Activity(a.id.clone());
            let layout = line()
                .flex_none()
                .rounded(px(14.))
                .gap_4()
                .p_4()
                .bg(theme::card())
                .hover(|s| s.bg(theme::key()))
                .child(glyph(activity_icon(&a.name), BLUE, 25.))
                .child(
                    stack()
                        .flex_1()
                        .gap_1()
                        .child(div().text_size(px(16.)).truncate().child(a.name.clone()))
                        .child(small(members(hub, a)).truncate()),
                )
                .child(glyph("DirectionRight", MUTED, 18.));
            body = body.child(control(
                layout,
                format!("choose{i}"),
                a.name.clone(),
                true,
                cx,
                move |this, w, cx| this.choose(page.clone(), w, cx),
            ));
        }
        if hub.admin && !hub.devices.is_empty() {
            body = body.child(line().child(button(
                "new-activity",
                "New activity",
                Style::Normal,
                self.may_operate(),
                cx,
                |this, w, cx| this.open_editor(true, w, cx),
            )));
        }
        line().justify_center().p_6().child(body).into_any_element()
    }

    fn control_page(
        &self,
        hub: &Hub,
        activity: Option<&Activity>,
        device: Option<&Device>,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let narrow = self.compact();
        let split = self.split();
        let (name, sub) = if let Some(a) = activity {
            (
                &a.name,
                if hub.state.activity == a.id {
                    hub.state.label().to_owned()
                } else {
                    "Activity preview".into()
                },
            )
        } else if let Some(d) = device {
            (&d.name, d.detail())
        } else {
            return self.home(hub, cx);
        };
        let mut head = line().gap_2().w_full().flex_none().child(
            stack()
                .gap_1()
                .flex_1()
                .child(
                    small(sub)
                        .text_color(if activity.is_some_and(|a| hub.state.running(&a.id)) {
                            theme::live()
                        } else {
                            rgb(MUTED)
                        })
                        .truncate(),
                )
                .child(title(name.clone()).truncate()),
        );
        if hub.admin {
            head = head.child(icon_button(
                "edit",
                "edit",
                "Edit configuration",
                self.may_operate(),
                cx,
                |this, w, cx| this.open_editor(false, w, cx),
            ));
        }
        if let Some(a) = activity {
            let key = a.id.clone();
            if hub.state.activity != key || hub.state.phase == 0 {
                head = head.child(button(
                    "start",
                    "Start",
                    Style::Accent,
                    self.may_operate(),
                    cx,
                    move |this, w, cx| this.switch(Some(key.clone()), w, cx),
                ));
            } else if narrow {
                head = head.child(button(
                    "stop-all",
                    "All off",
                    Style::Danger,
                    self.may_operate(),
                    cx,
                    |this, w, cx| this.switch(None, w, cx),
                ));
            }
        }
        let mut body = stack()
            .w_full()
            .gap(px(16.))
            .px(px(if narrow { 16. } else { 26. }))
            .py(px(20.))
            .child(head);
        if !split {
            let aux = if activity.is_some() {
                Tab::Details
            } else {
                Tab::Commands
            };
            let tab = |value| {
                if self.tab == value {
                    Style::Selected
                } else {
                    Style::Normal
                }
            };
            body = body.child(
                line()
                    .gap_2()
                    .child(button(
                        "show-pad",
                        "Remote",
                        tab(Tab::Pad),
                        true,
                        cx,
                        |this, w, cx| {
                            this.tab = Tab::Pad;
                            w.focus(&this.pad, cx);
                            cx.notify()
                        },
                    ))
                    .child(button(
                        "show-side",
                        if activity.is_some() {
                            "Devices & steps"
                        } else {
                            "Commands"
                        },
                        tab(aux),
                        true,
                        cx,
                        move |this, _, cx| {
                            this.tab = aux;
                            cx.notify()
                        },
                    )),
            );
        }
        let mut sections = div().flex().w_full().gap_5().items_start();
        if split || self.tab == Tab::Pad {
            let pad = self.pad_view(hub, cx);
            sections = sections.child(line().flex_1().justify_center().child(pad));
        }
        if split || self.tab != Tab::Pad {
            let w = if self.width > 1100. { 325. } else { 280. };
            let details = if let Some(a) = activity {
                self.details(hub, a, cx)
            } else {
                self.commands(device.unwrap(), cx)
            };
            sections = sections.child(
                stack()
                    .when(split, |v| v.w(px(w)).flex_none())
                    .when(!split, |v| v.flex_1())
                    .child(details),
            );
        }
        body.child(sections).into_any_element()
    }

    fn pad_view(&self, hub: &Hub, cx: &mut Context<Self>) -> AnyElement {
        let enabled = self.pad_enabled();
        let compact =
            self.height < 754. || self.width < 460. || (self.split() && self.width < 1070.);
        let available = if self.compact() {
            self.width - 32.
        } else if !self.split() {
            self.width - 283.
        } else {
            self.width - 303. - if self.width > 1100. { 325. } else { 280. }
        };
        let pad_width = available.min(if compact { 390. } else { 428. });
        let gap = if compact { 10. } else { 16. };
        let pad_x = if compact { 14. } else { 20. };
        let rocker = if compact { 48. } else { 54. };
        let circle =
            (pad_width - 2. * (rocker + pad_x) - 26.).min(if compact { 190. } else { 214. });
        let key = |k: &'static str, layout: Div, size: f32, cx: &mut Context<Companion>| {
            let cmd = hub.resolve(&self.page, k);
            let send = enabled && cmd.is_some();
            let label = cmd
                .and_then(|c| {
                    hub.device(&c.device)
                        .map(|d| format!("{} · {}", remote_art::key_words(&c.name), d.name))
                })
                .unwrap_or_else(|| format!("{} unavailable", remote_art::key_words(k)));
            let shape = layout
                .flex_none()
                .justify_center()
                .items_center()
                .when(send, |v| {
                    v.hover(|s| {
                        s.bg(if k == "Select" {
                            rgb(0x76d5ff)
                        } else {
                            rgb(0x384e6e)
                        })
                    })
                })
                .when(k != "Select", |v| v.child(glyph(k, LIGHT, size)))
                .when(k == "Select", |v| v.child("OK"));
            control(shape, k, label.clone(), send, cx, move |this, w, cx| {
                this.press(k, w, cx)
            })
            .tooltip(hint(label))
            .into_any_element()
        };
        let pill = |width: f32, height: f32| {
            line()
                .w(px(width))
                .h(px(height))
                .rounded_full()
                .bg(rgb(0x243248))
        };
        let mut surface = stack()
            .w(px(pad_width))
            .flex_none()
            .items_center()
            .px(px(pad_x))
            .py(px(if compact { 17. } else { 23. }))
            .gap(px(gap))
            .rounded(px(30.))
            .bg(linear_gradient(
                156.,
                linear_color_stop(rgb(0x1b293e), 0.),
                linear_color_stop(rgb(0x101a2b), 1.),
            ))
            .border_1()
            .border_color(rgb(0x2a3c57));
        let mut header = line().justify_between().w_full();
        for (k, word) in [("Back", "Back"), ("Home", "Home"), ("Menu", "Menu")] {
            header = header.child(
                stack()
                    .items_center()
                    .gap_1()
                    .child(key(k, pill(if compact { 64. } else { 78. }, 42.), 20., cx))
                    .child(small(word).text_size(px(11.))),
            );
        }
        surface = surface.child(header);
        let side = |volume: bool, cx: &mut Context<Companion>| {
            let (up, aux, down, label) = if volume {
                ("VolumeUp", "VolumeMute", "VolumeDown", "VOL")
            } else {
                ("ChannelUp", "Exit", "ChannelDown", "CH")
            };
            stack()
                .items_center()
                .gap_2()
                .flex_none()
                .child(caption(label))
                .child(
                    stack()
                        .items_center()
                        .bg(rgb(0x26364d))
                        .rounded_full()
                        .gap_1()
                        .child(key(up, line().size(px(rocker)).rounded_full(), 21., cx))
                        .child(div().w(px(26.)).h(px(1.)).bg(rgb(0x425674)))
                        .child(key(down, line().size(px(rocker)).rounded_full(), 21., cx)),
                )
                .child(key(aux, pill(rocker, 40.), 18., cx))
        };
        let middle = circle * 0.5;
        let key_size = circle * 0.272;
        let mut ring = div()
            .relative()
            .flex_none()
            .size(px(circle))
            .rounded_full()
            .bg(linear_gradient(
                155.,
                linear_color_stop(rgb(0x334863), 0.),
                linear_color_stop(rgb(0x1d2c42), 1.),
            ))
            .border_1()
            .border_color(rgb(0x425573))
            .shadow(vec![BoxShadow {
                color: rgba(0x00061466).into(),
                offset: point(px(0.), px(6.)),
                blur_radius: px(14.),
                spread_radius: px(1.),
                inset: false,
            }]);
        for (k, x, y) in [
            ("DirectionLeft", -1., 0.),
            ("DirectionRight", 1., 0.),
            ("DirectionUp", 0., -1.),
            ("DirectionDown", 0., 1.),
        ] {
            let layout = line()
                .absolute()
                .left(px(middle - 1. - key_size / 2. + x * circle * 0.354))
                .top(px(middle - 1. - key_size / 2. + y * circle * 0.354))
                .size(px(key_size))
                .rounded_full();
            ring = ring.child(key(k, layout, 25., cx));
        }
        let ok = circle * 0.36;
        ring = ring.child(
            line()
                .absolute()
                .left(px(middle - 1. - ok / 2. - 5.))
                .top(px(middle - 1. - ok / 2. - 5.))
                .size(px(ok + 10.))
                .rounded_full()
                .justify_center()
                .bg(rgb(0x142236))
                .child(key(
                    "Select",
                    line()
                        .size(px(ok))
                        .rounded_full()
                        .bg(theme::primary())
                        .text_color(rgb(DARK))
                        .text_size(px(17.))
                        .font_weight(FontWeight::BOLD),
                    20.,
                    cx,
                )),
        );
        surface = surface.child(
            line()
                .justify_between()
                .w_full()
                .child(side(true, cx))
                .child(ring)
                .child(side(false, cx)),
        );
        let mut transport = line().w_full().justify_between().mt_1();
        let play = if hub.resolve(&self.page, "Play").is_some() {
            "Play"
        } else {
            "PlayPause"
        };
        let dim = if compact { 46. } else { 52. };
        for k in ["Rewind", play, "Pause", "Stop", "FastForward"] {
            transport = transport.child(key(
                k,
                pill(dim, dim),
                if k == "Stop" { 15. } else { 19. },
                cx,
            ));
        }
        let mut extra = line().w_full().justify_between();
        for k in ["SkipBack", "Guide", "Info", "SkipForward"] {
            extra = extra.child(key(k, pill(dim + 10., 38.), 17., cx));
        }
        let footer = if let Some(msg) = self.pending {
            msg.into()
        } else if !self.online {
            "Reconnect to use the controls.".to_owned()
        } else if hub.state.busy {
            "Waiting for the activity to finish switching…".to_owned()
        } else if !enabled {
            "Start this activity to use its remote.".to_owned()
        } else if let Some((s, _)) = &self.feedback {
            s.clone()
        } else if self.demo() {
            "Demo controls stay on this computer.".to_owned()
        } else {
            "Click a key to use the arrow keys and Enter.".to_owned()
        };
        let pad = surface
            .child(transport)
            .child(extra)
            .child(div().mt_1().w_full().h(px(1.)).bg(rgb(0x2b3b52)))
            .child(
                small(footer)
                    .text_center()
                    .text_size(px(12.))
                    .when(self.feedback.is_some(), |v| v.text_color(theme::primary())),
            );
        div()
            .id("pad")
            .track_focus(&self.pad)
            .rounded(px(30.))
            .child(pad)
            .on_click(cx.listener(|this, _, w, cx| w.focus(&this.pad, cx)))
            .into_any_element()
    }
    fn details(&self, hub: &Hub, a: &Activity, cx: &mut Context<Self>) -> AnyElement {
        let mut devices = card().child(caption("DEVICES IN THIS ACTIVITY"));
        for (i, k) in a.members.iter().enumerate() {
            let Some(d) = hub.device(k) else { continue };
            let layout = line()
                .w_full()
                .rounded(px(10.))
                .gap_3()
                .py_2()
                .px_1()
                .hover(|s| s.bg(theme::key()))
                .child(glyph(device_icon(text(&d.raw, "type")), BLUE, 20.))
                .child(
                    stack()
                        .flex_1()
                        .gap_1()
                        .child(
                            div()
                                .truncate()
                                .font_weight(FontWeight::MEDIUM)
                                .child(d.name.clone()),
                        )
                        .child(small(d.detail()).text_size(px(12.)).truncate()),
                )
                .child(glyph("DirectionRight", MUTED, 15.));
            let key = k.clone();
            devices = devices.child(control(
                layout,
                format!("member{i}"),
                d.name.clone(),
                true,
                cx,
                move |this, w, cx| this.choose(Page::Device(key.clone()), w, cx),
            ));
        }
        if a.members.is_empty() {
            devices = devices.child(small("No devices assigned."));
        }
        let mut steps = card();
        for (name, seq) in [
            ("START SEQUENCE", edit::START),
            ("STOP SEQUENCE", edit::STOP),
        ] {
            let Some(rows) = a.raw[seq].as_array() else {
                continue;
            };
            steps = steps.child(caption(name));
            if rows.is_empty() {
                steps = steps.child(small("No steps."));
            }
            for (i, row) in rows.iter().enumerate() {
                steps = steps.child(
                    line()
                        .gap_3()
                        .child(
                            line()
                                .justify_center()
                                .flex_none()
                                .size(px(22.))
                                .rounded_full()
                                .bg(theme::key_raised())
                                .text_size(px(11.))
                                .child((i + 1).to_string()),
                        )
                        .child(
                            div()
                                .flex_1()
                                .truncate()
                                .text_size(px(13.))
                                .child(step_text(row, hub)),
                        ),
                );
            }
        }
        stack()
            .gap_4()
            .child(devices)
            .child(steps)
            .into_any_element()
    }

    fn commands(&self, d: &Device, cx: &mut Context<Self>) -> AnyElement {
        let query = self.filter.read(cx).text().trim().to_lowercase();
        let mut list = stack().gap_2();
        let mut count = 0;
        for (i, cmd) in d.commands.iter().enumerate() {
            let sub = cmd.subtitle();
            if !query.is_empty()
                && !format!("{} {sub}", cmd.name)
                    .to_lowercase()
                    .contains(&query)
            {
                continue;
            }
            let layout = stack()
                .flex_none()
                .gap_1()
                .rounded(px(10.))
                .bg(theme::key())
                .px_3()
                .py_2()
                .hover(|s| s.bg(theme::key_raised()))
                .child(div().truncate().child(cmd.name.clone()))
                .when(!sub.is_empty(), |v| {
                    v.child(small(sub).text_size(px(11.)).truncate())
                });
            let command = cmd.clone();
            count += 1;
            list = list.child(control(
                layout,
                format!("cmd{i}"),
                cmd.name.clone(),
                self.pad_enabled() && d.distinct(cmd),
                cx,
                move |this, _, cx| this.send(command.clone(), cx),
            ));
        }
        if count == 0 {
            list = list.child(small("No matching commands."));
        }
        card()
            .child(caption("DEVICE COMMANDS"))
            .child(self.filter.clone())
            .child(small(if self.demo() {
                "Try any command in the demo."
            } else {
                "Click a command to send it immediately."
            }))
            .child(
                div()
                    .id("command-scroll")
                    .max_h(px((self.height - 376.).max(225.)))
                    .overflow_y_scroll()
                    .child(list),
            )
            .into_any_element()
    }
    fn remotes_view(&self, hub: &Hub, cx: &mut Context<Self>) -> AnyElement {
        let now = self.now();
        let lights = &self.remote_feedback.lights;
        let height = (self.height - 350.).clamp(260., 408.);
        let mut tiles = div().flex().flex_wrap().gap_4();
        for (i, r) in hub.remotes.list().into_iter().enumerate() {
            let battery = r
                .battery
                .map(|b| {
                    format!(
                        "{}%{}",
                        b.percent,
                        if b.charging { " · Charging" } else { "" }
                    )
                })
                .unwrap_or_default();
            let display = r.display_model();
            let image = remote_art::remote_image(
                display,
                display.design().fit(181., height).1,
                |k| k.names.iter().any(|n| lights.lit(&r.id, n, now)),
                lights.glow(&r.id, now),
                false,
            );
            let mut tile = card()
                .w(px(221.))
                .items_center()
                .gap_3()
                .child(
                    div()
                        .truncate()
                        .font_weight(FontWeight::MEDIUM)
                        .child(r.name.clone()),
                )
                .child(
                    line()
                        .gap_2()
                        .child(dot(if r.connected { GREEN } else { MUTED }))
                        .child(small(if r.connected { "Connected" } else { "Paired" }))
                        .child(small(battery)),
                )
                .child(image);
            if hub.admin && crate::mapper::supported(r) {
                let remote = r.clone();
                tile = tile.child(button(
                    format!("map{i}"),
                    "Map buttons",
                    Style::Selected,
                    self.may_operate(),
                    cx,
                    move |this, _, cx| this.open_map(remote.clone(), cx),
                ));
            }
            if self.demo() {
                let remote = r.clone();
                tile = tile.child(button(
                    format!("test{i}"),
                    "Simulate press",
                    Style::Normal,
                    true,
                    cx,
                    move |this, _, cx| {
                        let key = remotes::KeyPress {
                            slot: None,
                            button: if remote.kind == remotes::Kind::Ps3 {
                                "play"
                            } else {
                                "VolumeUp"
                            }
                            .into(),
                            press: true,
                            source: remotes::KeySource::Rf,
                        };
                        this.remote_feedback.key(&remote, &key, this.now());
                        cx.notify()
                    },
                ));
            }
            tiles = tiles.child(tile);
        }
        stack()
            .p_6()
            .gap_4()
            .child(
                line()
                    .flex_wrap()
                    .gap_3()
                    .justify_between()
                    .child(title("Remotes"))
                    .when(hub.admin, |v| {
                        v.child(button(
                            "add-remotes",
                            "Add or manage remotes",
                            Style::Accent,
                            self.may_operate(),
                            cx,
                            |this, _, cx| this.open_equipment(Area::Remotes, cx),
                        ))
                    }),
            )
            .child(small(if self.demo() {
                "Simulate a key to see live feedback."
            } else if !self.live {
                "Live key feedback needs the Hub’s event connection."
            } else {
                "Press any button on a paired remote to test it."
            }))
            .when_some(self.remote_feedback.last.as_ref(), |v, (name, key)| {
                v.child(
                    div()
                        .text_color(theme::live())
                        .child(format!("{name}  ·  {key}")),
                )
            })
            .when(hub.remotes.list().is_empty(), |v| {
                v.child(small(
                    "No remotes reported. Open Setup to pair one or check access.",
                ))
            })
            .child(tiles)
            .into_any_element()
    }
}

fn members(hub: &Hub, a: &Activity) -> String {
    a.members
        .iter()
        .filter_map(|k| hub.device(k).map(|d| d.name.clone()))
        .collect::<Vec<_>>()
        .join("  ·  ")
}
pub fn step_text(row: &Value, hub: &Hub) -> String {
    let delay = number(&row["delay"]).unwrap_or_default();
    let hold = number(&row["hold"]).unwrap_or_default();
    if row["type"] == "Delay" {
        return format!("Wait {delay} ms");
    }
    if row["type"] == "Switched" {
        return "Activity switched".into();
    }
    let name = model::id(&row["deviceId"])
        .and_then(|k| hub.device(&k))
        .map(|d| d.name.as_str())
        .unwrap_or("Device");
    let mut title = format!("{name} · {}", text(row, "command"));
    if hold > 0 {
        title.push_str(&format!(" · hold {hold} ms"));
    }
    if delay > 0 {
        title.push_str(&format!(" · wait {delay} ms"));
    }
    title
}
