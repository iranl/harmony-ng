//! Native desktop components. The host supplies the current Hub snapshot.

mod library;
pub use library::{PluginLibrary, Report, Target};

use gpui::{
    div, prelude::*, px, rgb, App, Context, Div, FontWeight, KeyDownEvent, Role, ScrollHandle,
    SharedString, Window,
};

// Dark palette from docs/UI_DESIGN.md.
const CANVAS: u32 = 0x0a0e17;
const CARD: u32 = 0x161f2e;
const TEXT: u32 = 0xf1f5f9;
const MUTED: u32 = 0xb2bfd1;
const BLUE: u32 = 0x38bdf8;
const WARNING: u32 = 0xfbbf24;

fn column() -> Div {
    div().flex().flex_col().min_w_0().gap_2()
}

fn line() -> Div {
    div().flex().items_center().min_w_0().gap_2()
}

fn card() -> Div {
    column().flex_none().p_4().rounded_xl().bg(rgb(CARD))
}

fn note(text: impl Into<SharedString>) -> Div {
    div().text_sm().text_color(rgb(MUTED)).child(text.into())
}

fn button<V: 'static>(
    id: &'static str,
    title: &'static str,
    selected: bool,
    cx: &mut Context<V>,
    action: impl Fn(&mut V, &mut Window, &mut Context<V>) + 'static,
) -> impl IntoElement {
    line()
        .id(id)
        .role(Role::Button)
        .aria_label(if selected {
            format!("{title}, selected")
        } else {
            title.into()
        })
        .flex_none()
        .h(px(38.))
        .px_3()
        .rounded_lg()
        .justify_center()
        .text_sm()
        .font_weight(FontWeight::MEDIUM)
        .bg(rgb(if selected { BLUE } else { 0x23324a }))
        .text_color(rgb(if selected { 0x04263a } else { TEXT }))
        .hover(|s| s.opacity(0.85))
        .border_2()
        .border_color(gpui::transparent_black())
        .focusable()
        .tab_stop(true)
        .focus_visible(|s| s.border_color(rgb(TEXT)))
        .cursor_pointer()
        .child(title)
        .on_click(cx.listener(move |view, _, window, cx| action(view, window, cx)))
}

fn navigate(event: &KeyDownEvent, scroll: &ScrollHandle, window: &mut Window, cx: &mut App) {
    let key = &event.keystroke;
    if key.modifiers.control || key.modifiers.alt || key.modifiers.platform {
        return;
    }
    let mut offset = scroll.offset();
    let page = scroll.bounds().size.height * 0.85;
    let end = -scroll.max_offset().y;
    match key.key.as_str() {
        "tab" if key.modifiers.shift => window.focus_prev(cx),
        "tab" => window.focus_next(cx),
        "up" => offset.y += px(44.),
        "down" => offset.y -= px(44.),
        "pageup" => offset.y += page,
        "pagedown" => offset.y -= page,
        "home" => offset.y = px(0.),
        "end" => offset.y = end,
        _ => return,
    }
    offset.y = offset.y.clamp(end, px(0.));
    scroll.set_offset(offset);
    cx.stop_propagation();
    window.refresh();
}
