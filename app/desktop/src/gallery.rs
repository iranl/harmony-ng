//! Read-only, native presentation shared by Setup, Companion and the
//! standalone review example. All policy and all actions belong to the host.
pub mod art;
use art::{icon, Art, Icon};
use gpui::{
    div, prelude::*, px, relative, rgb, App, Context, Div, ElementId, FontWeight, Role,
    SharedString, Stateful, Window,
};

pub const INK: u32 = 0xf4f7ff;
pub const DIM: u32 = 0xacbad0;
pub const SUBTLE: u32 = 0x9babbe;
pub const ACCENT: u32 = 0x5dcaff;
pub const ACTIVE: u32 = 0x60e8bb;
pub const CAUTION: u32 = 0xffc782;
pub const PANEL: u32 = 0x141e2e;
pub const EDGE: u32 = 0x263448;
pub const FIELD: u32 = 0x1c2a3d;
pub const SURFACE: u32 = 0x0b111c;

pub fn row() -> Div {
    div().flex().items_center().min_w_0().gap(px(8.))
}

pub fn stack() -> Div {
    div().flex().flex_col().min_w_0().gap(px(8.))
}

pub fn text(value: impl Into<SharedString>, size: f32, color: u32) -> Div {
    div()
        .min_w_0()
        .text_size(px(size))
        .line_height(px((size * 1.4).round()))
        .text_color(rgb(color))
        .child(value.into())
}

pub fn heading(value: impl Into<SharedString>, size: f32) -> Div {
    text(value, size, INK).font_weight(FontWeight::SEMIBOLD)
}

pub fn panel() -> Div {
    stack()
        .flex_none()
        .bg(rgb(PANEL))
        .rounded(px(16.))
        .border_1()
        .border_color(rgb(EDGE))
}

pub fn dot(color: u32) -> Div {
    div().flex_none().size(px(7.)).rounded_full().bg(rgb(color))
}

pub fn tag(label: impl Into<SharedString>, color: u32) -> Div {
    row()
        .flex_none()
        .py(px(3.))
        .px(px(9.))
        .gap(px(6.))
        .rounded(px(7.))
        .bg(rgb(0x0b1220))
        .child(dot(color))
        .child(text(label, 12., color).font_weight(FontWeight::MEDIUM))
}

pub fn control<V: 'static>(
    base: Div,
    id: impl Into<ElementId>,
    label: impl Into<SharedString>,
    cx: &Context<V>,
    action: impl Fn(&mut V, &mut Window, &mut Context<V>) + 'static,
) -> Stateful<Div> {
    base.id(id)
        .role(Role::Button)
        .aria_label(label.into())
        .cursor_pointer()
        .focusable()
        .tab_stop(true)
        .border_1()
        .border_color(gpui::transparent_black())
        .hover(|s| s.bg(rgb(FIELD)).border_color(rgb(0x416382)))
        .focus_visible(|s| s.border_color(rgb(ACCENT)))
        .on_click(cx.listener(move |view, _, window, cx| action(view, window, cx)))
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Category {
    Device,
    Remote,
    Other,
}

impl Category {
    pub fn label(self) -> &'static str {
        match self {
            Self::Device => "Device",
            Self::Remote => "Remote",
            Self::Other => "Unclassified",
        }
    }

    fn icon(self) -> Icon {
        match self {
            Self::Device => Icon::Device,
            Self::Remote => Icon::Remote,
            Self::Other => Icon::Layers,
        }
    }
}

/// A plugin's source, version and identity must still be checked independently.
pub struct Tile<'a> {
    pub art: Art,
    pub title: &'a str,
    pub description: &'a str,
    pub category: Category,
    pub status: Option<(&'a str, u32)>,
    pub caption: &'a str,
    pub warning: bool,
}

impl Tile<'_> {
    fn title_line(&self) -> Div {
        row()
            .justify_between()
            .child(heading(self.title.to_owned(), 18.).flex_1().truncate())
            .child(icon(Icon::Right, DIM, 17.))
    }

    pub fn caption_line(&self) -> Div {
        let tint = if self.warning { CAUTION } else { DIM };
        row()
            .gap(px(6.))
            .child(icon(self.category.icon(), SUBTLE, 15.))
            .child(text(self.category.label(), 13., DIM).flex_none())
            .child(div().flex_1())
            .when(self.warning, |v| v.child(icon(Icon::Warning, CAUTION, 15.)))
            .child(text(self.caption.to_owned(), 13., tint).truncate())
    }

    pub fn card(&self, height: f32) -> Div {
        let art = self
            .art
            .hero(height)
            .when_some(self.status, |v, (status, tint)| {
                v.child(
                    div()
                        .absolute()
                        .top(px(11.))
                        .left(px(12.))
                        .child(tag(status.to_owned(), tint)),
                )
            });
        panel().overflow_hidden().gap_0().child(art).child(
            stack()
                .p(px(17.))
                .pt(px(13.))
                .gap(px(5.))
                .child(self.title_line())
                .child(
                    text(self.description.to_owned(), 14., DIM)
                        .h(px(40.))
                        .line_clamp(2),
                )
                .child(self.caption_line().mt(px(7.))),
        )
    }

    pub fn compact(&self, narrow: bool) -> Div {
        let height = if narrow { 62. } else { 84. };
        let width = if narrow { 76. } else { 148. };
        let art = div()
            .w(px(width))
            .flex_none()
            .overflow_hidden()
            .rounded(px(10.))
            .child(self.art.hero(height));
        let body = stack()
            .gap(px(3.))
            .flex_1()
            .child(self.title_line())
            .when(!narrow, |v| {
                v.child(text(self.description.to_owned(), 14., DIM).truncate())
            })
            .when_some(self.status, |v, (label, color)| {
                v.child(
                    row()
                        .child(dot(color))
                        .child(text(label.to_owned(), 13., color)),
                )
            })
            .child(self.caption_line());
        panel()
            .flex_row()
            .gap(px(if narrow { 12. } else { 18. }))
            .items_center()
            .p(px(if narrow { 12. } else { 15. }))
            .child(art)
            .child(body)
    }
}

pub fn track(used: u64, total: u64, color: u32) -> Div {
    let fraction = (used.min(total) as f64 / total.max(1) as f64) as f32;
    div()
        .w_full()
        .h(px(6.))
        .bg(rgb(0x314159))
        .rounded_full()
        .when(used > 0 && total > 0, |v| {
            v.child(
                div()
                    .w(relative(fraction))
                    .h_full()
                    .bg(rgb(color))
                    .rounded_full(),
            )
        })
}

/// Always show available bytes in text, used fraction in the bar.
pub fn capacity(symbol: Icon, title: &str, usage: Option<(u64, u64)>, tint: u32) -> Div {
    let value = usage.filter(|(free, total)| *total > 0 && free <= total);
    let mut block = stack().flex_1().gap(px(10.)).child(
        row()
            .child(icon(symbol, tint, 17.))
            .child(text(title.to_owned(), 14., INK).truncate())
            .child(div().flex_1())
            .child(
                text(
                    value.map_or_else(
                        || "Unknown".into(),
                        |(free, _)| format!("{} free", bytes(free)),
                    ),
                    13.,
                    DIM,
                )
                .flex_none(),
            ),
    );
    if let Some((free, total)) = value {
        block = block.child(track(total - free, total, tint));
    }
    block
}

pub fn bytes(n: u64) -> String {
    match n {
        n if n >= 1024 * 1024 => format!("{} MiB", (n as f64 / 1048576. * 100.).round() / 100.),
        n if n >= 1024 => format!("{} KiB", (n as f64 / 1024. * 10.).round() / 10.),
        n => format!("{n} B"),
    }
}

/// Bring the newly keyboard-focused result into the viewport. Do not drag
/// the user's scroll position back to a previously selected card on resize.
#[derive(IntoElement)]
pub struct Reveal(pub ElementId, pub Stateful<Div>);

impl RenderOnce for Reveal {
    fn render(self, window: &mut Window, cx: &mut App) -> impl IntoElement {
        let state = window.use_keyed_state(self.0, cx, |_, cx| {
            (
                cx.focus_handle().tab_stop(true),
                std::cell::Cell::new(false),
            )
        });
        let (focus, was) = state.read(cx);
        let focused = focus.is_focused(window);
        let just_entered = !was.replace(focused) && focused && window.last_input_was_keyboard();
        div()
            .flex_1()
            .min_w_0()
            .when(just_entered, |row| {
                row.on_children_prepainted(|bounds, window, _| {
                    if let Some(button) = bounds.first() {
                        window.request_autoscroll(*button)
                    }
                })
            })
            .child(self.1.track_focus(focus))
    }
}
