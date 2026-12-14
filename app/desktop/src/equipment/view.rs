use super::*;
#[path = "map_view.rs"]
mod map_view;
use crate::{
    icons::{device_icon, glyph, BLUE, LIGHT},
    remote_art, theme,
};
use gpui::{
    div, linear_color_stop, linear_gradient, px, rgb, AnyElement, Div, ElementId, FontWeight, Role,
    SharedString,
};
fn line() -> Div {
    div().flex().items_center().min_w_0().gap_3()
}
fn row() -> Div {
    line().flex_none().flex_wrap().gap_2()
}
fn col() -> Div {
    div().flex().flex_col().min_w_0().gap_2()
}
fn card() -> Div {
    col()
        .flex_none()
        .rounded(px(16.))
        .p_4()
        .bg(theme::card())
        .border_1()
        .border_color(theme::divider())
}
fn title(s: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(21.))
        .font_weight(FontWeight::SEMIBOLD)
        .child(s.into())
}
fn note(s: impl Into<SharedString>) -> Div {
    div()
        .text_size(px(13.))
        .line_height(px(19.))
        .text_color(theme::text_variant())
        .child(s.into())
}
fn tag(s: impl Into<SharedString>, ready: bool) -> Div {
    div()
        .flex_none()
        .rounded(px(7.))
        .px_2()
        .py_1()
        .text_size(px(11.))
        .font_weight(FontWeight::MEDIUM)
        .bg(if ready {
            theme::running()
        } else {
            theme::primary_container()
        })
        .text_color(if ready {
            theme::live()
        } else {
            theme::on_primary_container()
        })
        .child(s.into())
}
fn icon(name: &'static str) -> Div {
    line()
        .flex_none()
        .justify_center()
        .size(px(42.))
        .rounded(px(12.))
        .bg(theme::key())
        .child(glyph(name, BLUE, 23.))
}
#[derive(Clone, Copy)]
enum Style {
    Main,
    Plain,
    Selected,
    Delete,
}
impl Panel {
    fn button(
        &self,
        key: impl Into<SharedString>,
        label: impl Into<SharedString>,
        style: Style,
        cx: &mut Context<Self>,
        act: impl Fn(&mut Self, &mut Context<Self>) + 'static,
    ) -> AnyElement {
        let label = label.into();
        let (bg, fg) = match style {
            Style::Main => (theme::primary(), theme::on_primary()),
            Style::Selected => (theme::primary_container(), theme::on_primary_container()),
            Style::Delete => (theme::power_container(), theme::error()),
            Style::Plain => (theme::key_raised(), theme::text()),
        };
        line()
            .id(ElementId::Name(key.into()))
            .role(Role::Button)
            .aria_label(label.clone())
            .min_h(px(36.))
            .flex_none()
            .justify_center()
            .rounded(px(10.))
            .px_3()
            .py_1()
            .bg(bg)
            .text_color(fg)
            .font_weight(FontWeight::MEDIUM)
            .text_size(px(13.))
            .border_1()
            .border_color(bg)
            .when(self.busy.is_none(), |v| {
                v.focusable()
                    .tab_stop(true)
                    .cursor_pointer()
                    .focus(|s| s.border_color(rgb(LIGHT)))
                    .hover(|s| s.border_color(theme::primary()).opacity(0.87))
                    .on_click(cx.listener(move |this, _, _, cx| {
                        if this.busy.is_none() {
                            act(this, cx)
                        }
                    }))
            })
            .when(self.busy.is_some(), |v| v.opacity(0.5))
            .child(label)
            .into_any_element()
    }
    fn overview(&self, cx: &mut Context<Self>) -> Div {
        let devices = self.area == Area::Devices;
        let mut body = col().gap_4();
        let mut hero = line()
            .flex_none()
            .gap_5()
            .p_5()
            .rounded(px(19.))
            .border_1()
            .border_color(rgb(0x285371))
            .bg(linear_gradient(
                122.,
                linear_color_stop(rgb(0x153957), 0.),
                linear_color_stop(rgb(0x102035), 1.),
            ));
        if devices {
            let mut intro=col().flex_1().gap_2().child(title("Add a device")).child(note("Search for a TV, receiver or player by brand and model. Infrared works without a plugin.").text_color(rgb(0xc0d6ea)));
            intro = intro.child(
                row()
                    .child(self.button(
                        "add-ir",
                        "Find infrared device",
                        Style::Main,
                        cx,
                        |s, cx| s.browse(None, cx),
                    ))
                    .child(
                        self.button("network", "Network plugins", Style::Plain, cx, |s, cx| {
                            s.go(Screen::Plugins, cx)
                        }),
                    ),
            );
            #[cfg(target_os = "macos")]
            if !self.link.demo {
                intro = intro.child(self.button(
                    "apple-library",
                    "Device Library · READYWARE JSON",
                    Style::Plain,
                    cx,
                    |s, cx| s.apple_sheet(-1, cx),
                ));
            }
            hero = hero.child(intro).when(self.wide, |v| {
                v.child(
                    line()
                        .gap_2()
                        .child(icon("audio"))
                        .child(glyph("tv", BLUE, 84.))
                        .child(icon("games")),
                )
            });
        } else {
            let intro=col().flex_1().child(title("Pair a remote")).child(note("Harmony handsets pair directly. Other inputs, like the PS3 Blu-ray remote, use a remote plugin.").text_color(rgb(0xc0d6ea)))
        .child(row().child(self.button("rf","Pair Harmony",Style::Main,cx,|s,cx|s.confirm(Action::Pair(false),cx)))
        .child(self.button("input","Remote plugins",Style::Plain,cx,|s,cx|s.go(Screen::Plugins,cx))));
            hero = hero.child(intro).when(self.wide, |v| {
                v.child(
                    line()
                        .pr_6()
                        .child(remote_art::remote_image(
                            r::Model::Elite,
                            124.,
                            |_| false,
                            0.,
                            false,
                        ))
                        .child(remote_art::remote_image(
                            r::Model::Companion,
                            111.,
                            |_| false,
                            0.,
                            false,
                        ))
                        .child(remote_art::remote_image(
                            r::Model::Ps3,
                            118.,
                            |_| false,
                            0.,
                            false,
                        )),
                )
            });
        }
        body = body.child(hero);
        if devices {
            if let Some(rows) = &self.devices {
                body = body.child(
                    row()
                        .child(title("Your devices"))
                        .child(tag(rows.len().to_string(), false)),
                );
                if rows.is_empty() {
                    body = body.child(card().child(note(
                        "No devices yet. Start with a model number or choose a network plugin.",
                    )))
                }
                for (i, d) in rows.iter().enumerate() {
                    let name = d["name"].as_str().unwrap_or("Device").to_string();
                    let mut detail = [d["manufacturer"].as_str(), d["model"].as_str()]
                        .into_iter()
                        .flatten()
                        .collect::<Vec<_>>()
                        .join(" ");
                    let count = d["commands"].as_array().map_or(0, Vec::len);
                    if !detail.is_empty() {
                        detail.push_str("   ·   ")
                    }
                    detail.push_str(&format!("{count} commands"));
                    let kind = d["type"].as_str().unwrap_or("");
                    let plugin = d["plugin"]
                        .as_str()
                        .filter(|id| !id.is_empty())
                        .or_else(|| kind.strip_prefix("plugin:"));
                    let mut tags = row();
                    if d["hideOnRemote"] == true || d["hideInDevicesTab"] == true {
                        tags = tags.child(tag("Hidden", false))
                    }
                    let mut needs = false;
                    if let Some(cat) = &self.catalog {
                        for e in cat.entries.iter().filter(|e| io::uses(d, e.id())) {
                            let active = cat.installed.active(e.id());
                            needs |= !active;
                            tags = tags.child(tag(
                                format!(
                                    "{} · {}",
                                    e.name(),
                                    if active {
                                        "Plugin ready"
                                    } else {
                                        "Plugin needed"
                                    }
                                ),
                                active,
                            ));
                        }
                    }
                    if let Some(key) = plugin {
                        if !self
                            .catalog
                            .as_ref()
                            .is_some_and(|c| c.entries.iter().any(|e| e.id() == key))
                        {
                            tags = tags.child(tag(format!("Plugin · {key}"), false));
                            needs = !self.loading_catalog;
                        }
                    } else {
                        let transport = match kind.to_ascii_lowercase().as_str() {
                            "bt" | "bthid" | "bluetooth" => "Bluetooth",
                            "combined" => "Combined",
                            "http" | "tcp" | "mqtt" => "Network",
                            _ if d["controlPort"] == 32
                                || d["commands"].as_array().is_some_and(|cs| {
                                    cs.iter().any(|c| c["transport"] == "bt")
                                }) =>
                            {
                                "Bluetooth"
                            }
                            "ir" => "Infrared",
                            _ if d.get("controlPort").is_some() => "Infrared",
                            _ => "Custom",
                        };
                        tags = tags.child(tag(transport, false));
                    }
                    let device = d.clone();
                    let mut actions = row();
                    if needs {
                        actions = actions.child(self.button(
                            format!("resolve{i}"),
                            "Find plugin",
                            Style::Selected,
                            cx,
                            |s, cx| s.go(Screen::Plugins, cx),
                        ))
                    }
                    actions = actions.child(self.button(
                        format!("remove{i}"),
                        "Remove",
                        Style::Plain,
                        cx,
                        move |s, cx| s.confirm(Action::Delete(device.clone()), cx),
                    ));
                    let leading = line().flex_1().child(icon(device_icon(kind))).child(
                        col()
                            .flex_1()
                            .gap_1()
                            .child(
                                div()
                                    .truncate()
                                    .font_weight(FontWeight::SEMIBOLD)
                                    .child(name),
                            )
                            .child(note(detail).truncate()),
                    );
                    body = body.child(card().child(if self.wide {
                        line().child(leading).child(tags).child(actions)
                    } else {
                        col().child(leading).child(tags).child(actions)
                    }));
                }
            } else if self.busy.is_none() {
                body = body.child(note("Inventory unavailable. Refresh to check this Hub."))
            }
            body = body.child(self.plugin_rows(false, cx))
        } else {
            if let Some(hands) = &self.hands {
                let remotes = hands.list.list();
                body = body.child(
                    row()
                        .child(title("Paired remotes"))
                        .child(tag(remotes.len().to_string(), false)),
                );
                if hands.bt.is_none() || hands.rf.is_none() {
                    body = body.child(note(
                        "One remote service is unavailable. This list may be incomplete.",
                    ))
                }
                for (i, rmt) in remotes.into_iter().enumerate() {
                    let mut text = col()
                        .flex_1()
                        .child(
                            div()
                                .font_weight(FontWeight::SEMIBOLD)
                                .child(rmt.name.clone()),
                        )
                        .child(note(r::text::status_line(rmt)));
                    if rmt.touchscreen.is_some() {
                        text = text.child(note(
                            "Touchscreen remotes need their own Harmony-NG firmware.",
                        ))
                    }
                    if rmt.kind == r::Kind::Ps3 {
                        text = text.child(row().child(tag("PS3 input plugin", true)))
                    }
                    let mut actions = row();
                    if rmt.kind == r::Kind::Ps3
                        || ((!self.setup || (cfg!(target_os = "macos") && !self.link.demo))
                            && can_map(rmt))
                    {
                        let rmt = rmt.clone();
                        actions = actions.child(self.button(
                            format!("map{i}"),
                            "Map buttons",
                            Style::Selected,
                            cx,
                            move |s, cx| {
                                #[cfg(target_os = "macos")]
                                if !s.link.demo {
                                    let slot = match rmt.kind {
                                        r::Kind::Rf { slot } => i32::from(slot),
                                        _ => 0,
                                    };
                                    return s.apple_sheet(slot, cx);
                                }
                                if rmt.kind == r::Kind::Ps3 {
                                    s.map_input(rmt.clone(), cx)
                                } else {
                                    cx.emit(Event::Map(rmt.clone()))
                                }
                            },
                        ));
                    }
                    if let Some(identity) = hands.identity(rmt) {
                        let rmt = rmt.clone();
                        actions = actions.child(self.button(
                            format!("unpair{i}"),
                            "Unpair",
                            Style::Plain,
                            cx,
                            move |s, cx| {
                                s.confirm(Action::Unpair(rmt.clone(), identity.clone()), cx)
                            },
                        ));
                    }
                    let art = if rmt.kind == r::Kind::Ps3 {
                        crate::input_art::thumbnail(116.)
                    } else {
                        remote_art::remote_image(rmt.display_model(), 116., |_| false, 0., false)
                    };
                    body = body.child(
                        card().child(
                            line()
                                .child(div().w(px(60.)).flex().justify_center().child(art))
                                .child(text.child(actions)),
                        ),
                    );
                }
                if hands.list.list().is_empty() {
                    body = body.child(note("No paired remotes reported."))
                }
            } else if self.busy.is_none() {
                body = body.child(note(
                    "Couldn’t load paired remotes. Check the Hub and refresh.",
                ))
            }
            body = body.child(self.plugin_rows(false, cx));
        }
        body
    }
    fn plugin_rows(&self, all: bool, cx: &mut Context<Self>) -> Div {
        let device = self.area == Area::Devices;
        let mut list = col().gap_3().child(title(if device {
            "Device plugins"
        } else {
            "Remote plugins"
        }));
        let Some(cat) = &self.catalog else {
            return list.child(note(if self.loading_catalog {
                "Checking available plugins…"
            } else {
                "Plugin list unavailable. Check administrator access and refresh."
            }));
        };
        list = list.child(row().child(self.button(
            "hub-usage",
            if self.show_usage {
                "Hide details"
            } else {
                "Hub and plugin details"
            },
            Style::Plain,
            cx,
            |s, cx| {
                s.show_usage = !s.show_usage;
                cx.notify();
            },
        )));
        if self.show_usage {
            list = list.child(
                card()
                    .child(note(format!("Storage · {}", cat.installed.storage_usage())))
                    .child(note(format!(
                        "RAM · {}",
                        cat.installed.resources.memory_usage()
                    ))),
            );
        }
        if cat.offline {
            list = list.child(note(
                "The community catalog is offline. Showing built-in and installed plugins.",
            ))
        }
        let kind = if device {
            p::Kind::Device
        } else {
            p::Kind::Remote
        };
        let mut count = 0;
        let sony = p::PS3_BD_REMOTE_ID;
        if !device && cat.installed.bundled_action(sony).is_some() {
            let action = cat.installed.bundled_action(sony).unwrap();
            let label = if action == p::BundledAction::Restore {
                "Restore plugin"
            } else {
                "Enable plugin"
            };
            list = list.child(
                card()
                    .child(
                        row()
                            .child(icon("remote"))
                            .child("PS3 Blu-ray remote")
                            .child(tag("Bundled input", false)),
                    )
                    .child(note(
                        "Enable the Hub’s built-in remote profile before pairing.",
                    ))
                    .child(row().child(self.button(
                        "restore",
                        label,
                        Style::Main,
                        cx,
                        move |s, cx| s.confirm(Action::Activate(action), cx),
                    ))),
            );
            count += 1
        }
        for (i, e) in cat
            .entries
            .iter()
            .enumerate()
            .filter(|(_, e)| e.kind() == Some(kind))
        {
            if !all && count >= 3 {
                break;
            }
            if e.id() == sony && cat.installed.bundled_action(sony).is_some() {
                continue;
            }
            count += 1;
            let mut actions = row();
            let installed = e.installed.as_ref();
            let ready = cat.installed.active(e.id());
            let advice = cat.installed.advice(e);
            let version = installed
                .map(|p| p.version.as_str())
                .or_else(|| e.offer.as_ref().map(|o| o.version.as_str()))
                .unwrap_or("");
            let state = if e.protected_apple_tv() {
                "Protected pairing"
            } else if ready {
                "Installed"
            } else if installed.is_some() {
                "Inactive"
            } else if !e.can_install() {
                "Incompatible with this Hub"
            } else {
                "Plugin required"
            };
            let head = line()
                .child(if e.id() == sony {
                    crate::input_art::thumbnail(82.)
                } else {
                    icon(if !device {
                        "remote"
                    } else if e.id().starts_with("ps") {
                        "games"
                    } else {
                        device_icon(e.name())
                    })
                })
                .child(
                    col()
                        .flex_1()
                        .gap_1()
                        .child(
                            div()
                                .font_weight(FontWeight::SEMIBOLD)
                                .child(e.name().to_owned()),
                        )
                        .child(
                            note(format!("{state}   ·   {version}"))
                                .when(ready, |s| s.text_color(theme::live())),
                        ),
                );
            if !e.protected_apple_tv() {
                if let Some(label) =
                    p::text::install_button(e).filter(|_| e.can_install() && !advice.blocked)
                {
                    let entry = e.clone();
                    actions = actions.child(self.button(
                        format!("install{i}"),
                        label,
                        Style::Main,
                        cx,
                        move |s, cx| s.confirm(Action::Install(entry.clone()), cx),
                    ));
                }
                if ready
                    && e.id() == sony
                    && self.hands.as_ref().is_some_and(|h| h.list.ps3.is_none())
                {
                    actions = actions.child(self.button(
                        "pair-sony",
                        "Pair remote",
                        Style::Main,
                        cx,
                        |s, cx| s.confirm(Action::Pair(true), cx),
                    ));
                }
                if ready && device && e.device_setup().is_some() {
                    let entry = e.clone();
                    actions = actions.child(self.button(
                        format!("configure{i}"),
                        "Set up",
                        Style::Selected,
                        cx,
                        move |s, cx| s.configure(&entry, cx),
                    ));
                }
                if installed.is_some() {
                    let entry = e.clone();
                    actions = actions.child(self.button(
                        format!("uninstall{i}"),
                        "Remove plugin",
                        Style::Plain,
                        cx,
                        move |s, cx| s.confirm(Action::Remove(entry.clone()), cx),
                    ));
                }
            }
            let detail = if e.protected_apple_tv() {
                "Keep this installation to preserve its private pairing."
            } else {
                e.description()
            };
            list = list.child(
                card()
                    .child(if self.wide {
                        line().child(head.flex_1()).child(actions)
                    } else {
                        col().child(head).child(actions)
                    })
                    .when(!advice.label.is_empty(), |v| {
                        v.child(
                            note(advice.label)
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(match advice.label {
                                    "Likely to fit" => theme::live(),
                                    "Not enough space" => theme::error(),
                                    "Memory may be too low" => theme::warning(),
                                    _ => theme::text_variant(),
                                }),
                        )
                    })
                    .when(self.show_usage && !advice.detail.is_empty(), |v| {
                        v.child(note(advice.detail))
                    })
                    .when(!detail.is_empty(), |v| v.child(note(detail.to_owned()))),
            );
        }
        if !device
            && !cat.entries.iter().any(|e| e.id() == sony)
            && cat.installed.bundled_action(sony).is_none()
            && self
                .hands
                .as_ref()
                .is_some_and(|h| h.list.ps3_supported && h.list.ps3.is_none())
        {
            count += 1;
            list = list.child(row().child(self.button(
                "legacy-sony",
                "Pair PS3 remote · built in",
                Style::Selected,
                cx,
                |s, cx| s.confirm(Action::Pair(true), cx),
            )));
        }
        if count == 0 {
            list = list.child(note("No compatible plugins are listed."))
        }
        if !all
            && cat
                .entries
                .iter()
                .filter(|e| e.kind() == Some(kind))
                .count()
                > count
        {
            list = list.child(row().child(self.button(
                "all",
                "See all plugins",
                Style::Selected,
                cx,
                |s, cx| s.go(Screen::Plugins, cx),
            )));
        }
        list
    }
    fn network_view(&self, f: &network::Form, cx: &mut Context<Self>) -> Div {
        use network::Phase;
        use p::pair::{self, apple_tv::Choice};
        let (def, spec) = f.definition();
        let mut out = col().gap_4().child(
            row()
                .child(icon("box"))
                .child(title(format!("Set up {}", f.entry.name())))
                .child(tag("Plugin installed", true)),
        );
        let mut buttons = row();
        let add = self.button("save-net", "Add device", Style::Main, cx, |s, cx| {
            s.save_network(None, cx)
        });
        match &f.state {
            Phase::Fill => {
                if let Some(a) = &f.apple {
                    let mut existing = row();
                    for (i, (name, target)) in a.saved().enumerate() {
                        existing = existing.child(self.button(
                            format!("saved-{i}"),
                            format!("Use {name} · {}", target.address()),
                            Style::Selected,
                            cx,
                            move |s, cx| s.existing_tv(target.clone(), cx),
                        ))
                    }
                    if a.saved().next().is_some() {
                        out = out.child(card().child(title("Already paired")).child(existing))
                    }
                }
                let mut form = card()
                    .child(note("Name on this Hub"))
                    .child(self.name.clone());
                if let Some(help) =
                    spec.and_then(|s| s.instructions.as_ref().or(s.description.as_ref()))
                {
                    form = form.child(note(help.clone()))
                }
                for (field, input) in def.config_fields.iter().zip(&f.fields) {
                    form = form
                        .child(note(if field.label.is_empty() {
                            field.key.clone()
                        } else {
                            field.label.clone()
                        }))
                        .child(input.clone())
                }
                out = out.child(form);
                if let Some(spec) = spec {
                    buttons = buttons.child(
                        self.button(
                            "pair-device",
                            spec.button_label
                                .clone()
                                .unwrap_or_else(|| "Start pairing".into()),
                            Style::Main,
                            cx,
                            |s, cx| s.connect_network(cx),
                        ),
                    )
                }
                if !pair::must_pair(spec) {
                    buttons = buttons.child(add)
                }
            }
            Phase::Code(c) => {
                if let Some(target) = &c.target {
                    out = out.child(note(format!("Apple TV   ·   {}", target.address())))
                }
                out = out
                    .child(note(spec.and_then(|s| s.prompt.clone()).unwrap_or_else(
                        || "Enter the code shown on your device.".into(),
                    )))
                    .child(f.pin.clone());
                buttons = buttons.child(self.button(
                    "send-pin",
                    "Confirm code",
                    Style::Main,
                    cx,
                    |s, cx| s.connect_network(cx),
                ))
            }
            Phase::Ready(c) => {
                out = out
                    .child(note(
                        "Connection ready. Review the name and choose how to save it.",
                    ))
                    .child(self.name.clone());
                if let (Some(inv), Some(target)) = (&f.apple, &c.target) {
                    out=out.child(note(format!("{}   ·   Combining keeps the original infrared device and hides a matching network duplicate after verification.",target.address())));
                    match inv.choices(target) {
                        Err(msg) => out = out.child(note(msg).text_color(theme::error())),
                        Ok(choices) => {
                            for (i, choice) in choices.into_iter().enumerate() {
                                let label = match &choice {
                                    Choice::Use(id) => format!("Keep {}", inv.name(id)),
                                    Choice::Combine(id) => {
                                        format!("Combine with {} · #{id}", inv.name(id))
                                    }
                                    Choice::Finish(id) => {
                                        format!("Finish combining {}", inv.name(id))
                                    }
                                    Choice::New => "Add as separate device".to_owned(),
                                };
                                buttons = buttons.child(self.button(
                                    format!("apple-choice{i}"),
                                    label,
                                    Style::Selected,
                                    cx,
                                    move |s, cx| s.save_network(Some(choice.clone()), cx),
                                ));
                            }
                        }
                    }
                } else {
                    buttons = buttons.child(add)
                }
            }
        }
        out.child(buttons)
    }
    fn results(&self, brand: Option<&Item>, items: &[Item], cx: &mut Context<Self>) -> Div {
        let filter = archive::search_key(self.query.read(cx).text());
        let mut out = col()
            .gap_4()
            .child(title(
                brand
                    .map(|b| format!("Choose a {} model", b.title))
                    .unwrap_or_else(|| "Choose a brand".into()),
            ))
            .child(note(
                "Harmony IR Archive   ·   Infrared only   ·   No plugin required",
            ))
            .child(self.query.clone());
        let mut options = row();
        let mut n = 0;
        for (i, item) in items
            .iter()
            .enumerate()
            .filter(|(_, m)| archive::search_key(&m.title).contains(&filter))
        {
            n += 1;
            if n > 60 {
                break;
            }
            let item = item.clone();
            let label = if brand.is_some() {
                item.title.clone()
            } else {
                format!("{}   ·   {}", item.title, item.number)
            };
            let b = brand.cloned();
            options = options.child(self.button(
                format!("result{i}"),
                label,
                Style::Plain,
                cx,
                move |s, cx| {
                    if let Some(brand) = b.clone() {
                        s.select(brand, item.clone(), cx)
                    } else {
                        s.browse(Some(item.clone()), cx)
                    }
                },
            ));
        }
        if n == 0 {
            out = out.child(note("No matches. Try a shorter brand or model number."))
        }
        if n > 60 {
            out = out.child(note(
                "Showing the first 60 results. Type more to narrow the list.",
            ))
        }
        out.child(options)
    }
    fn review(&self, p: &Profile, selected: &[bool], cx: &mut Context<Self>) -> Div {
        let count = selected.iter().filter(|v| **v).count();
        let mut head = row()
            .child(title(format!("{} {}", p.brand, p.model)))
            .child(tag("Infrared", true));
        if count > 0 {
            head = head.child(self.button("add", "Add to Hub", Style::Main, cx, |s, cx| {
                s.install_ir(cx)
            }))
        }
        let mut out = col()
            .gap_4()
            .child(head)
            .child(note(
                "Creates a new device. Choose which commands to save. No signals will be sent.",
            ))
            .child(self.name.clone());
        if p.skipped != 0 {
            out = out.child(note(format!(
                "{} unsupported or repeated entries skipped.",
                p.skipped
            )))
        }
        let mut bar = row().child(title(format!("{count} of {} commands", selected.len())));
        for (label, value) in [("Select all", true), ("Clear", false)] {
            bar = bar.child(self.button(label, label, Style::Plain, cx, move |s, cx| {
                if let Screen::Review(_, v) = &mut s.screen {
                    v.fill(value);
                    cx.notify()
                }
            }))
        }
        let mut choices = row();
        for (i, (cmd, on)) in p.commands.iter().zip(selected).enumerate() {
            let name = cmd["name"].as_str().unwrap_or("");
            choices = choices.child(self.button(
                format!("cmd{i}"),
                if *on {
                    format!("✓  {name}")
                } else {
                    name.to_owned()
                },
                if *on { Style::Selected } else { Style::Plain },
                cx,
                move |s, cx| {
                    if let Screen::Review(_, v) = &mut s.screen {
                        v[i] = !v[i];
                        cx.notify()
                    }
                },
            ))
        }
        out.child(bar)
            .child(choices)
            .child(note("Source · Harmony IR Archive by pickysysadmin"))
    }
    fn confirmation(&self, action: &Action, cx: &mut Context<Self>) -> Div {
        let (heading,warning,cta,danger)=match action{
 Action::Delete(row)=>(format!("Remove {}?",row["name"].as_str().unwrap_or("device")),"This deletes its commands, including learned infrared. Remove it from any activities first. Plugins stay installed.","Remove device",true),
 Action::Unpair(r,..)=>(format!("Unpair {}?",r.name),"The remote will stop controlling this Hub until you pair it again. Its plugin stays installed.","Unpair remote",true),
 Action::Install(e)=>(format!("Install {} on this Hub?",e.name()),"Plugins run code on your Hub. Only continue if you trust the source. Pairing is a separate step.","Install plugin",false),
 Action::Remove(e)=>(format!("Remove the {} plugin?",e.name()),"This can erase saved settings and pairings. Remove dependent devices or unpair the remote first. Reinstalling may require setup again.","Remove plugin",true),
 Action::Activate(_)=>("Enable the PS3 Blu-ray remote?".into(),"This uses the bundled input plugin on this Hub. You can pair the remote afterwards.","Enable plugin",false),
 Action::Pair(true)=>("Pair a PS3 Blu-ray remote".into(),"Start pairing, then hold START and ENTER together on the Sony remote until the Hub detects it.","Start pairing",false),
 Action::Pair(false)=>("Pair a Harmony remote".into(),"Keep the remote close to this Hub. After starting, hold Menu and Mute together or open RF Pairing in the touchscreen settings. Touchscreen handsets need compatible firmware.","Start pairing",false),
 };
        let mut card = card().gap_4().child(title(heading)).child(note(warning));
        if let Action::Install(e) = action {
            if let Some(o) = &e.offer {
                let source = match o.source {
                    p::Source::Hub => "Community catalog",
                    p::Source::BuiltIn | p::Source::Fork => "Pinned package",
                };
                let host = o
                    .download_url
                    .split('/')
                    .nth(2)
                    .unwrap_or_default()
                    .rsplit('@')
                    .next()
                    .unwrap_or_default();
                card = card.child(note(format!("{source}   ·   {}   ·   {host}", o.version)));
            }
        }
        card.child(
            row()
                .child(self.button(
                    "confirm",
                    cta,
                    if danger { Style::Delete } else { Style::Main },
                    cx,
                    |s, cx| s.apply(cx),
                ))
                .child(self.button("cancel", "Cancel", Style::Plain, cx, |s, cx| {
                    s.go(Screen::Overview, cx)
                })),
        )
    }
    pub(super) fn view(&self, cx: &mut Context<Self>) -> Div {
        let mut top = row().flex_none();
        for (a, label) in [(Area::Devices, "Devices"), (Area::Remotes, "Remotes")] {
            top = top.child(self.button(
                label,
                label,
                if self.area == a {
                    Style::Selected
                } else {
                    Style::Plain
                },
                cx,
                move |s, cx| {
                    s.area = a;
                    s.go(Screen::Overview, cx)
                },
            ))
        }
        if self.link.demo {
            top = top.child(tag("Preview · Simulated Hub", false))
        } else {
            top = top.child(note(self.hub.clone()).truncate())
        }
        top = top.child(div().flex_1());
        if matches!(self.screen, Screen::Overview) {
            top = top.child(
                self.button("refresh", "Refresh", Style::Plain, cx, |s, cx| {
                    s.notice = None;
                    s.reload(cx)
                }),
            )
        } else {
            top =
                top.child(
                    self.button("back", "Back", Style::Plain, cx, |s, cx| match &s.screen {
                        Screen::Models(..) => s.browse(None, cx),
                        Screen::Review(..) => {
                            if let Some((b, rows)) = s.model_list.take() {
                                s.go(Screen::Models(b, rows), cx)
                            }
                        }
                        _ => s.go(Screen::Overview, cx),
                    }),
                )
        }
        top = top.child(self.button("done", "Done", Style::Plain, cx, |_, cx| {
            cx.emit(Event::Close)
        }));
        let (id, content) = match &self.screen {
            Screen::Overview => (
                if self.area == Area::Devices {
                    "devices"
                } else {
                    "remotes"
                },
                self.overview(cx),
            ),
            Screen::Input(e) => return self.input_view(e, cx),
            Screen::Network(f) => ("network", self.network_view(f, cx)),
            Screen::Plugins => ("plugins", self.plugin_rows(true, cx)),
            Screen::Brands(rows) => ("brands", self.results(None, rows, cx)),
            Screen::Models(b, rows) => ("models", self.results(Some(b), rows, cx)),
            Screen::Review(p, v) => ("review", self.review(p, v, cx)),
            Screen::Confirm(action) => ("confirm-action", self.confirmation(action, cx)),
        };
        let mut frame = col()
            .size_full()
            .min_h_0()
            .bg(theme::canvas())
            .text_color(theme::text())
            .p_4()
            .gap_3()
            .child(top);
        if let Some(msg) = self.busy {
            frame = frame.child(note(msg).text_color(theme::primary()))
        } else if let Some(msg) = &self.problem {
            frame = frame.child(note(msg.clone()).text_color(theme::error()))
        } else if let Some(msg) = &self.notice {
            frame = frame.child(note(msg.clone()).text_color(theme::live()))
        }
        frame.child(
            div()
                .id(id)
                .min_h_0()
                .flex_1()
                .overflow_y_scroll()
                .child(content.mx_auto().max_w(px(1024.)).w_full().pb_6()),
        )
    }
}
fn can_map(remote: &Remote) -> bool {
    remote.kind == r::Kind::Ps3
        || matches!(remote.kind, r::Kind::Rf { slot: 1..=6 })
            && matches!(
                remote.family,
                r::Family::Elite
                    | r::Family::Ultimate
                    | r::Family::Companion
                    | r::Family::SmartControl
            )
}
