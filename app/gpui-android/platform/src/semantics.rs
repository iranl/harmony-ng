//! Native controls for the active GPUI frame. No accessibility service,
//! screenshot recognition, or input injection outside the current GPUI window.
use crate::with_host;
use gpui::{
    canvas, div, point, px, AnyElement, App, IntoElement, MouseButton, MouseDownEvent,
    MouseMoveEvent, MouseUpEvent, ParentElement, PlatformInput, ScrollDelta, ScrollEvent, Styled,
    Window,
};
use jni::{objects::JObject, JNIEnv};
use std::{
    cell::RefCell,
    sync::{
        atomic::{AtomicI64, Ordering},
        Mutex,
    },
};

type Action = (i64, i32, i32);
type Item = (String, i32, i32, i32, i32, i32);
static ACTIONS: Mutex<Option<async_channel::Sender<Action>>> = Mutex::new(None);
static SERIAL: AtomicI64 = AtomicI64::new(1);
thread_local! {
    static FRAME: RefCell<Frame> = RefCell::new(Frame::default());
}
#[derive(Default)]
struct Frame {
    drawing: Vec<Item>,
    visible: Vec<Item>,
    revision: i64,
}

/// Attach to a GPUI control. Only labels are exposed, never field values.
pub fn node(label: &str, kind: i32) -> AnyElement {
    let label: String = label
        .chars()
        .filter(|c| !c.is_control())
        .take(320)
        .collect();
    canvas(
        |_, _, _| (),
        move |bounds, _, window, _| {
            let clipped = bounds.intersect(&window.content_mask().bounds);
            let size = window.viewport_size();
            let factor = window.scale_factor();
            let coord = |value: gpui::Pixels| (f32::from(value) * factor).round() as i32;
            let x = coord(clipped.left()).max(0);
            let y = coord(clipped.top()).max(0);
            let w = coord(clipped.right().min(size.width)) - x;
            let h = coord(clipped.bottom().min(size.height)) - y;
            if w > 4 && h > 4 && !label.is_empty() {
                FRAME.with(|frame| frame.borrow_mut().drawing.push((label, kind, x, y, w, h)));
            }
        },
    )
    .absolute()
    .top_0()
    .left_0()
    .size_full()
    .into_any_element()
}

pub fn root(body: AnyElement) -> impl IntoElement {
    div()
        .size_full()
        .child(
            canvas(
                |_, _, _| (),
                |_, _, _, _| {
                    FRAME.with(|frame| frame.borrow_mut().drawing.clear());
                },
            )
            .absolute()
            .size_full(),
        )
        .child(body)
        .child(
            canvas(|_, _, _| (), |_, _, _, _| publish())
                .absolute()
                .size_full(),
        )
}

pub fn modal_start() -> AnyElement {
    canvas(
        |_, _, _| (),
        |_, _, _, _| {
            FRAME.with(|frame| frame.borrow_mut().drawing.clear());
        },
    )
    .absolute()
    .size_full()
    .into_any_element()
}

fn publish() {
    FRAME.with(|frame| {
        let mut frame = frame.borrow_mut();
        if frame.drawing == frame.visible && frame.revision != 0 {
            return;
        }
        let Ok(json) = serde_json::to_string(&frame.drawing) else {
            return;
        };
        let serial = SERIAL.fetch_add(1, Ordering::Relaxed);
        if with_host(|env, host| {
            let items = env.new_string(json)?;
            env.call_method(
                host,
                "controls",
                "(JLjava/lang/String;)V",
                &[serial.into(), (&items).into()],
            )?
            .v()
        })
        .is_ok()
        {
            let frame = &mut *frame;
            std::mem::swap(&mut frame.visible, &mut frame.drawing);
            frame.revision = serial;
        }
    });
}

pub(crate) extern "system" fn perform(
    _: JNIEnv,
    _: JObject,
    revision: i64,
    index: i32,
    action: i32,
) {
    if let Some(tx) = ACTIONS.lock().ok().and_then(|tx| tx.clone()) {
        let _ = tx.try_send((revision, index, action));
    }
}

pub(crate) fn close() {
    ACTIONS.lock().unwrap_or_else(|e| e.into_inner()).take();
    FRAME.with(|frame| *frame.borrow_mut() = Frame::default());
}

pub fn install(window: &Window, cx: &mut App) {
    let (tx, rx) = async_channel::bounded::<Action>(1);
    *ACTIONS.lock().unwrap_or_else(|e| e.into_inner()) = Some(tx);
    let handle = window.window_handle();
    cx.spawn(async move |cx| {
        while let Ok((revision, index, action)) = rx.recv().await {
            if handle
                .update(cx, |_, window, cx| {
                    let item = FRAME.with(|frame| {
                        let current = frame.borrow();
                        if revision != current.revision {
                            return None;
                        }
                        current.visible.get(index as usize).cloned()
                    });
                    let Some((_, kind, x, y, w, h)) = item else {
                        return;
                    };
                    let scale = window.scale_factor();
                    let position = point(
                        px((x + w / 2) as f32 / scale),
                        px((y + h / 2) as f32 / scale),
                    );
                    if action == 0 && matches!(kind, 1 | 3 | 5 | 6 | 7) {
                        window.dispatch_event(
                            PlatformInput::MouseMove(MouseMoveEvent {
                                position,
                                ..Default::default()
                            }),
                            cx,
                        );
                        window.dispatch_event(
                            PlatformInput::MouseDown(MouseDownEvent {
                                position,
                                button: MouseButton::Left,
                                click_count: 1,
                                ..Default::default()
                            }),
                            cx,
                        );
                        window.dispatch_event(
                            PlatformInput::MouseUp(MouseUpEvent {
                                position,
                                button: MouseButton::Left,
                                click_count: 1,
                                ..Default::default()
                            }),
                            cx,
                        );
                    } else if matches!(action, -1 | 1) {
                        let delta = ScrollDelta::Pixels(point(
                            px(0.),
                            window.viewport_size().height * (-0.52 * action as f32),
                        ));
                        window.dispatch_event(
                            PlatformInput::Scroll(ScrollEvent {
                                position,
                                delta,
                                ..Default::default()
                            }),
                            cx,
                        );
                    }
                })
                .is_err()
            {
                break;
            }
        }
    })
    .detach();
}
