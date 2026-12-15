//! Native desktop components. The host supplies the current Hub snapshot.

pub mod gallery;
mod library;
pub mod pebble;
pub use library::{Example, PluginLibrary, Report, Target};

use gpui::{
    div, prelude::*, px, rgb, App, Context, Div, FontWeight, KeyDownEvent, ScrollHandle, Window,
};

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
