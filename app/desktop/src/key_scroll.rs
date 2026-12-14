//! Reveal newly tabbed controls in the wizard's scrollable column. The footer
//! remains fixed and manually scrolling away from the current focus is allowed.
use gpui::{div, prelude::*, px, App, Div, ElementId, Pixels, ScrollHandle, Stateful, Window};
use std::cell::Cell;

#[derive(IntoElement)]
pub(super) struct StepBody(pub Div);

impl RenderOnce for StepBody {
    fn render(self, window: &mut Window, cx: &mut App) -> impl IntoElement {
        let state = window.use_state(cx, |_, _| ScrollHandle::new());
        let scroll = state.read(cx).clone();
        let handle = scroll.clone();
        self.0
            .on_children_prepainted(move |_, window, _| {
                let Some(button) = window.take_autoscroll() else {
                    return;
                };
                let view = handle.bounds();
                let delta = reveal(view.top(), view.bottom(), button.top(), button.bottom());
                if delta != px(0.) {
                    let mut offset = handle.offset();
                    offset.y += delta;
                    handle.set_offset(offset);
                    window.on_next_frame(|window, _| window.refresh());
                }
            })
            .id("step-content")
            .overflow_y_scroll()
            .track_scroll(&scroll)
    }
}

fn reveal(top: Pixels, bottom: Pixels, start: Pixels, end: Pixels) -> Pixels {
    let margin = px(8.);
    if start < top + margin {
        top + margin - start
    } else if end > bottom - margin {
        bottom - margin - end
    } else {
        px(0.)
    }
}

#[derive(IntoElement)]
pub(super) struct Action(pub ElementId, pub Stateful<Div>);

impl RenderOnce for Action {
    fn render(self, window: &mut Window, cx: &mut App) -> impl IntoElement {
        let state = window.use_keyed_state(self.0, cx, |_, cx| {
            (cx.focus_handle().tab_stop(true), Cell::new(false))
        });
        let (focus, was_focused) = state.read(cx);
        let focused = focus.is_focused(window);
        let entered = !was_focused.replace(focused) && focused && window.last_input_was_keyboard();
        div()
            .when(entered, |row| {
                row.on_children_prepainted(|bounds, window, _| {
                    if let Some(button) = bounds.first() {
                        window.request_autoscroll(*button)
                    }
                })
            })
            .child(self.1.track_focus(focus))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bring_only_clipped_actions_into_view() {
        let shift = |y, end| reveal(px(100.), px(438.), px(y), px(end));
        assert_eq!(shift(108., 430.), px(0.));
        assert_eq!(shift(131., 174.), px(0.));
        assert_eq!(shift(585., 625.), px(-195.));
        assert_eq!(shift(66., 109.), px(42.));
    }
}
