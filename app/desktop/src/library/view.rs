use super::*;
use crate::gallery::{
    art::{icon, Icon},
    capacity, control, heading, panel, row, stack, tag, text, track, Reveal, ACCENT, ACTIVE,
    CAUTION, DIM, EDGE, FIELD, INK, PANEL, SUBTLE, SURFACE,
};
use gpui::{canvas, ElementInputHandler, Role, Stateful};
const LILAC: u32 = 0xb7a4ff;

fn tuple(v: Option<Capacity>) -> Option<(u64, u64)> {
    v.map(|r| (r.available, r.total))
}

fn bar_color(v: Option<Capacity>) -> u32 {
    if v.is_some_and(|s| s.available <= FLASH_RESERVE) {
        CAUTION
    } else {
        ACCENT
    }
}

impl PluginLibrary {
    fn go(&mut self, page: Page, window: &mut Window, cx: &mut Context<Self>) {
        if self.page == Page::Browse {
            self.saved_scroll = self.scroll.offset();
        }
        self.page = page;
        self.scroll.set_offset(if page == Page::Browse {
            self.saved_scroll
        } else {
            Default::default()
        });
        window.focus(&self.focus, cx);
        cx.notify();
    }

    fn key(&mut self, event: &KeyDownEvent, window: &mut Window, cx: &mut Context<Self>) {
        let keys = &event.keystroke;
        let key = keys.key.as_str();
        let command = keys.modifiers.control || keys.modifiers.platform;
        let searching = self.search_focus.is_focused(window);
        if self.page == Page::Browse
            && self.snapshot.is_some()
            && ((key == "f" && command) || (!searching && (key == "/" || key == "slash")))
        {
            self.search.edit("a", true);
            window.focus(&self.search_focus, cx);
        } else if key == "escape" && self.page != Page::Browse {
            self.go(Page::Browse, window, cx);
        } else if key == "escape" && (!self.search.text.is_empty() || searching) {
            self.search = Default::default();
            window.focus(&self.focus, cx);
            self.query_changed(cx);
        } else if searching && key == "enter" {
            if let Some(index) = self
                .snapshot
                .as_ref()
                .and_then(|s| s.results(self.tab, &self.search.text).first().copied())
            {
                self.go(Page::Profile(index), window, cx);
            }
        } else if searching && command && key == "v" {
            if let Some(contents) = cx.read_from_clipboard().and_then(|i| i.text()) {
                self.search.insert(None, &contents, false);
                self.query_changed(cx);
            }
        } else if searching && self.search.edit(key, command) {
            self.query_changed(cx);
        } else {
            navigate(event, &self.scroll, window, cx);
            return;
        }
        cx.stop_propagation();
        window.prevent_default();
        cx.notify();
    }

    fn search_box(&self, wide: bool, window: &Window, cx: &Context<Self>) -> Stateful<Div> {
        let focus = self.search_focus.clone();
        let active = focus.is_focused(window);
        let entity = cx.entity().clone();
        let input = self.search.text.as_str();
        let selection = self.search.selection.clone();
        let mut content = row().gap_0().flex_1().whitespace_nowrap().overflow_hidden();
        if active {
            let before = &input[..selection.start];
            let skip = before
                .chars()
                .count()
                .saturating_sub(if wide { 21 } else { 25 });
            content = content
                .child(text(before.chars().skip(skip).collect::<String>(), 14., INK).flex_none());
            if selection.is_empty() {
                content = content.child(div().flex_none().w(px(1.)).h(px(18.)).bg(rgb(ACCENT)))
            } else {
                content = content
                    .child(text(input[selection.clone()].to_string(), 14., INK).bg(rgb(0x235374)));
            }
            content = content.child(text(input[selection.end..].to_owned(), 14., INK));
        } else if !input.is_empty() {
            content = content.child(text(input.to_owned(), 14., INK).truncate());
        }
        if input.is_empty() {
            content = content.child(text("Search plugins", 14., DIM).truncate())
        }
        row()
            .h(px(42.))
            .when(wide, |v| v.w(px(270.)).flex_none())
            .when(!wide, |v| v.flex_1())
            .px_3()
            .bg(rgb(PANEL))
            .rounded(px(11.))
            .border_1()
            .border_color(rgb(if active { ACCENT } else { EDGE }))
            .id("filter-plugins")
            .role(Role::TextInput)
            .aria_label("Search plugins")
            .track_focus(&self.search_focus)
            .cursor_text()
            .relative()
            .on_click(cx.listener(|v, _, window, cx| {
                window.focus(&v.search_focus, cx);
                let n = v.search.text.len();
                v.search.selection = n..n;
                cx.notify();
            }))
            .child(icon(Icon::Search, SUBTLE, 18.))
            .child(content)
            .when(input.is_empty() && !active, |v| {
                v.child(text("/", 13., DIM).px_2().rounded_md().bg(rgb(EDGE)))
            })
            .when(!input.is_empty(), |v| {
                v.child(control(
                    row().rounded_md().p_1().child(icon(Icon::Clear, DIM, 16.)),
                    "clear-search",
                    "Clear search",
                    cx,
                    |v, window, cx| {
                        cx.stop_propagation();
                        v.search = Default::default();
                        window.focus(&v.search_focus, cx);
                        v.query_changed(cx);
                    },
                ))
            })
            .child(
                canvas(
                    |_, _, _| (),
                    move |bounds, _, window, cx| {
                        window.handle_input(&focus, ElementInputHandler::new(bounds, entity), cx)
                    },
                )
                .absolute()
                .inset_0(),
            )
    }

    fn header(&self, s: &Snapshot, narrow: bool, window: &Window, cx: &Context<Self>) -> Div {
        let mut top = row().flex_none().gap_3();
        if self.page != Page::Browse {
            top = top.child(control(
                row()
                    .rounded_lg()
                    .px_2()
                    .py_1()
                    .child(icon(Icon::Left, ACCENT, 17.))
                    .child(text("Plugin library", 15., ACCENT)),
                "go-back",
                "Back to plugin library",
                cx,
                |v, w, c| v.go(Page::Browse, w, c),
            ));
        } else {
            top = top.child(heading("Plugin library", if narrow { 25. } else { 32. }));
        }
        top.when(s.demo, |v| {
            v.child(
                text("Offline preview", 12., ACCENT)
                    .px_2()
                    .py_1()
                    .bg(rgb(0x132f46))
                    .rounded(px(7.)),
            )
        })
        .child(div().flex_1())
        .when(self.page == Page::Browse && !narrow, |v| {
            v.child(self.search_box(true, window, cx))
        })
    }

    fn hub(&self, s: &Snapshot, width: f32, cx: &Context<Self>) -> Stateful<Div> {
        let narrow = width < 770.;
        let tablet = width < 954.;
        let total = s.visible(None).count();
        let label = s
            .ram_mb
            .map_or_else(|| "RAM unknown".to_owned(), |n| format!("{n} MB"));
        let mut hub = panel()
            .flex_row()
            .items_center()
            .px_4()
            .py_3()
            .gap(px(if tablet { 8. } else { 14. }))
            .child(Art::Hub.illustration(if tablet { 40. } else { 48. }))
            .child(
                stack()
                    .gap(px(2.))
                    .when(narrow, |v| v.flex_1())
                    .when(!narrow, |v| v.w(px(if tablet { 126. } else { 145. })))
                    .child(heading(s.hub.clone(), 17.).truncate())
                    .child(text(format!("{label}  ·  {total} installed"), 13., DIM).truncate()),
            );
        if !narrow {
            hub = hub
                .child(div().mx_2().w(px(1.)).h(px(38.)).bg(rgb(EDGE)))
                .child(capacity(
                    Icon::Storage,
                    if tablet { "Storage" } else { "Plugin storage" },
                    tuple(s.storage),
                    bar_color(s.storage),
                ))
                .child(div().w_2())
                .child(capacity(
                    Icon::Memory,
                    if tablet { "RAM" } else { "Hub memory" },
                    tuple(s.memory),
                    LILAC,
                ));
        } else {
            hub = hub.child(text("Usage", 13., ACCENT));
        }
        control(
            hub.child(icon(Icon::Right, SUBTLE, 17.)),
            "usage",
            format!(
                "{} · {label} · {total} installed · View storage and memory",
                s.hub
            ),
            cx,
            |v, w, c| v.go(Page::Usage, w, c),
        )
        .border_color(rgb(EDGE))
    }

    fn modes(&self, cx: &Context<Self>) -> Div {
        let mut result = row().gap(px(3.));
        for (list, symbol, title) in [
            (false, Icon::Grid, "Grid view"),
            (true, Icon::Rows, "List view"),
        ] {
            let tint = if self.compact == list { ACCENT } else { SUBTLE };
            result = result.child(control(
                row().p(px(7.)).rounded_md().child(icon(symbol, tint, 18.)),
                title,
                title,
                cx,
                move |v, _, c| {
                    v.compact = list;
                    v.query_changed(c)
                },
            ));
        }
        result
    }

    fn tabs(&self, narrow: bool, cx: &Context<Self>) -> Div {
        let mut tabs = row()
            .flex_none()
            .gap(px(if narrow { 5. } else { 18. }))
            .border_b_1()
            .border_color(rgb(EDGE));
        for (filter, label) in [
            (Tab::All, if narrow { "All" } else { "All plugins" }),
            (Tab::Device, "Devices"),
            (Tab::Remote, "Remotes"),
            (Tab::Installed, "Installed"),
        ] {
            let selected = self.tab == filter;
            let button = row().px(px(5.)).rounded_t(px(7.)).child(
                text(
                    label,
                    if narrow { 13. } else { 15. },
                    if selected { ACCENT } else { DIM },
                )
                .font_weight(FontWeight::MEDIUM)
                .py(px(10.)),
            );
            tabs = tabs.child(
                control(button, label, label, cx, move |v, _, cx| {
                    v.tab = filter;
                    v.query_changed(cx)
                })
                .when(selected, |v| {
                    v.border_0().border_b_2().border_color(rgb(ACCENT))
                }),
            );
        }
        tabs.child(div().flex_1())
            .when(!narrow, |v| v.child(self.modes(cx)))
    }

    fn browse(&self, s: &Snapshot, width: f32, window: &Window, cx: &Context<Self>) -> Div {
        let narrow = width < 770.;
        let mut body = stack()
            .flex_none()
            .w_full()
            .gap(px(if narrow { 12. } else { 17. }))
            .child(self.hub(s, width, cx))
            .when(narrow, |v| {
                v.child(
                    row()
                        .child(self.search_box(false, window, cx))
                        .child(self.modes(cx)),
                )
            })
            .child(self.tabs(narrow, cx));
        let matches = s.results(self.tab, &self.search.text);
        if matches.is_empty() {
            let empty = s.rows.is_empty();
            return body.child(
                panel()
                    .items_center()
                    .p_6()
                    .child(icon(Icon::Layers, SUBTLE, 32.))
                    .child(heading(
                        if empty {
                            "No plugins installed"
                        } else {
                            "No matching plugins"
                        },
                        18.,
                    ))
                    .child(text(
                        if empty {
                            "The Hub reported an empty inventory."
                        } else {
                            "Try a different name or category."
                        },
                        14.,
                        DIM,
                    ))
                    .when(!empty, |p| {
                        p.child(control(
                            row().rounded_md().bg(rgb(FIELD)).px_3().py_2().child(text(
                                "Clear filters",
                                14.,
                                ACCENT,
                            )),
                            "clear-filters",
                            "Clear filters",
                            cx,
                            |v, w, c| {
                                v.tab = Tab::All;
                                v.search = Default::default();
                                w.focus(&v.focus, c);
                                v.query_changed(c)
                            },
                        ))
                    }),
            );
        }
        let cols = if self.compact || width < 662. {
            1
        } else if width < 990. {
            2
        } else {
            3
        };
        for group in matches.chunks(cols) {
            let mut cards = row().items_stretch().w_full().flex_none().gap(px(17.));
            for &index in group {
                let item = &s.rows[index];
                let caption = item.caption();
                let tile = item.tile(&caption);
                let card = if self.compact {
                    tile.compact(width < 600.)
                } else {
                    tile.card(if width < 600. { 122. } else { 132. })
                };
                let open = control(
                    card.w_full(),
                    ("plugin-entry", index),
                    format!(
                        "{} · {} · {} · {caption}",
                        item.name,
                        item.status.0,
                        item.category().label()
                    ),
                    cx,
                    move |v, w, c| v.go(Page::Profile(index), w, c),
                )
                .border_color(rgb(EDGE));
                cards = cards.child(Reveal(("reveal-plugin", index).into(), open));
            }
            for _ in group.len()..cols {
                cards = cards.child(div().flex_1().min_w_0())
            }
            body = body.child(cards);
        }
        body
    }

    fn consumption(&self, s: &Snapshot, narrow: bool, cx: &Context<Self>) -> Div {
        let bars = [
            (
                Icon::Storage,
                "Plugin storage",
                s.storage,
                bar_color(s.storage),
            ),
            (Icon::Memory, "Hub memory", s.memory, LILAC),
        ];
        let mut cards = stack().flex_none().when(!narrow, |v| v.flex_row()).gap_4();
        for (symbol, title, amount, color) in bars {
            let chart = stack()
                .gap_3()
                .child(capacity(symbol, title, tuple(amount), color));
            cards = cards.child(panel().flex_1().p_4().gap_3().child(chart).child(text(
                amount.map_or_else(
                    || "No reading for this connection.".into(),
                    |v| {
                        format!(
                            "{} used of {}",
                            gallery::bytes(v.total - v.available),
                            gallery::bytes(v.total)
                        )
                    },
                ),
                14.,
                DIM,
            )));
        }
        let label = s
            .ram_mb
            .map_or_else(|| "Unknown RAM".into(), |n| format!("{n} MB RAM"));
        let mut view=stack().flex_none().gap_4().child(row().child(Art::Hub.illustration(if narrow{52.}else{74.}))
            .child(stack().gap_1().flex_1().child(heading(s.hub.clone(),if narrow{22.}else{30.}).truncate())
                .child(text(format!("{label}  ·  {} installed",s.visible(None).count()),14.,DIM))))
            .child(cards)
            .child(text(format!("Allow {} of free storage in addition to the unpacked files. Available memory can change while a plugin is running.",gallery::bytes(FLASH_RESERVE)),14.,DIM))
            .child(heading("Installed plugins",19.));
        for index in s.results(Tab::Installed, "") {
            let item = &s.rows[index];
            let note = if item.warning { CAUTION } else { DIM };
            let face = panel()
                .p(px(14.))
                .flex_row()
                .items_center()
                .gap(px(if narrow { 9. } else { 17. }))
                .child(
                    item.tile(&item.caption())
                        .art
                        .illustration(if narrow { 37. } else { 52. }),
                )
                .child(
                    stack()
                        .gap_1()
                        .flex_1()
                        .child(heading(item.name.clone(), 16.).truncate())
                        .child(text(item.summary.clone(), 14., note))
                        .child(text(item.resources.clone(), 13., DIM)),
                )
                .child(icon(Icon::Right, DIM, 18.));
            view = view.child(Reveal(
                ("reveal-usage", index).into(),
                control(
                    face.w_full(),
                    ("installed-entry", index),
                    format!("{} · {}", item.name, item.summary),
                    cx,
                    move |v, w, c| v.go(Page::Profile(index), w, c),
                )
                .border_color(rgb(EDGE)),
            ));
        }
        if s.rows.is_empty() {
            view = view.child(text("No plugins installed.", 14., DIM))
        }
        view
    }

    fn profile(&self, s: &Snapshot, item: &Row, width: f32, cx: &Context<Self>) -> Div {
        let narrow = width < 725.;
        let desc = item.tile(&item.caption()).art;
        let title = heading(item.name.clone(), if narrow { 23. } else { 30. });
        let mut copy = stack()
            .gap(px(10.))
            .p(px(if narrow { 17. } else { 24. }))
            .when(!narrow, |v| v.flex_1())
            .child(row().child(tag(item.status.0, item.status.1)).child(text(
                item.category().label(),
                14.,
                DIM,
            )))
            .child(title)
            .child(text(item.description.clone(), 15., DIM))
            .child(text(
                format!("{}   ·   {}", item.id, item.version),
                13.,
                SUBTLE,
            ));
        if !item.reference {
            copy = copy.child(control(
                row()
                    .self_start()
                    .gap_1()
                    .rounded_lg()
                    .py_1()
                    .px_2()
                    .bg(rgb(FIELD))
                    .child(icon(Icon::Memory, ACCENT, 16.))
                    .child(text("Hub usage", 14., ACCENT))
                    .child(icon(Icon::Right, ACCENT, 14.)),
                "to-usage",
                "View Hub usage",
                cx,
                |v, w, c| v.go(Page::Usage, w, c),
            ));
        }
        let hero = panel()
            .gap_0()
            .overflow_hidden()
            .when(!narrow, |v| v.flex_row().items_center())
            .child(
                div()
                    .flex_none()
                    .when(narrow, |v| v.w_full())
                    .when(!narrow, |v| v.w(gpui::relative(0.39)))
                    .child(desc.hero(if narrow { 149. } else { 226. })),
            )
            .child(copy);
        let mut body = stack().w_full().flex_none().gap_4().child(hero);
        let (tint, mark, label) = if item.reference {
            (ACCENT, Icon::Info, "How it works")
        } else if item.warning {
            (CAUTION, Icon::Warning, "Check before updating")
        } else {
            (ACTIVE, Icon::Check, "Resource check")
        };
        let intro = panel()
            .gap_2()
            .p_4()
            .child(
                row()
                    .child(icon(mark, tint, 19.))
                    .child(heading(label, 17.)),
            )
            .when(item.description != item.summary, |v| {
                v.child(text(item.summary.clone(), 15., tint))
            })
            .child(text(item.resources.clone(), 14., DIM));
        body = body.child(intro);
        if let Some(r) = item.measured.as_deref().filter(|r| r.sample.duration_s > 0) {
            body = body.child(comparison(r, narrow));
        }
        if !item.details.is_empty() {
            body = body.child(
                panel()
                    .p_4()
                    .gap_2()
                    .child(heading("Measurement details", 17.))
                    .children(item.details.iter().map(|d| text(d.clone(), 14., DIM))),
            );
        }
        if !item.labels.is_empty() {
            let mut chips = row().flex_wrap().gap(px(7.));
            for label in &item.labels {
                chips = chips.child(
                    text(label.clone(), 14., INK)
                        .max_w_full()
                        .px_3()
                        .py_1()
                        .bg(rgb(0x21324a))
                        .rounded(px(8.)),
                );
            }
            let label = if item.kind == Kind::Remote {
                "Buttons"
            } else {
                "Commands"
            };
            body = body.child(
                panel()
                    .p_4()
                    .gap_3()
                    .child(
                        row()
                            .child(heading(label, 18.))
                            .child(text(item.labels.len().to_string(), 14., ACCENT))
                            .child(div().flex_1())
                            .child(text("Preview only", 13., DIM)),
                    )
                    .child(chips),
            );
        }
        if s.demo {
            body = body.child(text(
                "Offline preview. No installation, pairing or command will be sent.",
                13.,
                SUBTLE,
            ));
        }
        body
    }
}

fn comparison(r: &Record, narrow: bool) -> Div {
    let mut panel = panel()
        .p_4()
        .gap_4()
        .child(heading("Whole-Hub memory", 18.));
    let mut columns = stack().flex_none().gap_5().when(!narrow, |v| v.flex_row());
    for (title, baseline, enabled) in [
        ("Idle", r.baseline.idle_bytes, r.enabled.idle_bytes),
        (
            "Active peak",
            r.baseline.peak_active_bytes,
            r.enabled.peak_active_bytes,
        ),
    ] {
        let mut block = stack()
            .when(!narrow, |v| v.flex_1())
            .child(heading(title, 15.));
        for (label, value, color) in [
            ("Baseline", baseline, SUBTLE),
            ("With plugin", enabled, LILAC),
        ] {
            block = block.child(
                row()
                    .justify_between()
                    .child(text(label, 14., DIM))
                    .child(text(size(value), 14., INK)),
            );
            if let Some(amount) = value {
                block = block.child(track(amount, r.mem_total_kb.saturating_mul(1024), color))
            }
        }
        columns = columns.child(block);
    }
    panel=panel.child(columns).child(text("Both bars use the same Hub total. The difference includes system activity and shared memory. Process RSS is not added again.",13.,DIM));
    panel
}

impl Render for PluginLibrary {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let width = f32::from(window.viewport_size().width);
        let narrow = width < 770.;
        let mut screen = stack()
            .gap(px(if narrow { 12. } else { 18. }))
            .max_w(px(1240.))
            .w_full()
            .mx_auto()
            .flex_none()
            .p(px(if width < 640. {
                16.
            } else if narrow {
                22.
            } else {
                32.
            }));
        if let Some(s) = &self.snapshot {
            screen = screen.child(self.header(s, narrow, window, cx));
            screen = match self.page {
                Page::Browse => screen.child(self.browse(s, width, window, cx)),
                Page::Usage => screen.child(self.consumption(s, narrow, cx)),
                Page::Profile(index) => screen.child(self.profile(s, &s.rows[index], width, cx)),
            };
        } else {
            screen=screen.child(heading("Plugin library",27.)).child(panel().p_5()
                .child(heading("Plugin information unavailable",18.))
                .child(text("Select a Hub and sign in as an administrator to see its installed plugins.",15.,DIM)));
        }
        let handle = self.scroll.clone();
        stack()
            .size_full()
            .bg(rgb(SURFACE))
            .text_color(rgb(INK))
            .track_focus(&self.focus)
            .on_key_down(cx.listener(Self::key))
            .on_children_prepainted(move |_, window, _| {
                if let Some(bounds) = window.take_autoscroll() {
                    let view = handle.bounds();
                    let delta = if bounds.top() < view.top() + px(6.) {
                        view.top() + px(6.) - bounds.top()
                    } else if bounds.bottom() > view.bottom() - px(6.) {
                        view.bottom() - px(6.) - bounds.bottom()
                    } else {
                        return;
                    };
                    let mut offset = handle.offset();
                    offset.y += delta;
                    handle.set_offset(offset);
                    window.on_next_frame(|window, _| window.refresh());
                }
            })
            .id("library-scroll")
            .overflow_y_scroll()
            .track_scroll(&self.scroll)
            .child(screen)
    }
}
