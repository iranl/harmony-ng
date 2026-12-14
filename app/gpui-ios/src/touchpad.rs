//! The Touchpad tab: a surface that turns swipes into arrow presses and a tap into OK, the way a
//! Siri Remote's touch surface moves the focus on an Apple TV. Every `STEP` points of travel is
//! one arrow; a quick flick keeps going a few more (coasting); a short touch that barely moves is
//! OK. It sends the activity's own arrow and OK keys, so it works with an infrared Apple TV as
//! well as one the Hub reaches over Bluetooth.
//!
//! The same surface is the gesture pad (`once`): as on the Ultimate's gesture screen, one touch is
//! one key. A swipe's key goes down once the finger has gone `STEP` along one axis, is held while
//! the finger stays, and lets go when it lifts; a tap is the Tap key.

use std::cell::RefCell;
use std::rc::Rc;
use std::time::Instant;

use gpui::{
    AnyElement, App, Bounds, DispatchPhase, Element, ElementId, GlobalElementId, Hitbox,
    HitboxBehavior, InspectorElementId, IntoElement, LayoutId, MouseButton, MouseDownEvent,
    MouseMoveEvent, MouseUpEvent, Pixels, Point, TouchDragEvent, TouchPhase, Window,
};

/// Points of travel per arrow press.
const STEP: f32 = 64.;
/// The gesture pad's swipe distance: the Ultimate's 60 px, in points.
const SWIPE: f32 = 44.;
/// Travel before a drag settles on left-right or up-down; wobble across it is ignored after.
const AXIS_SLOP: f32 = 16.;
/// Moving across the settled axis this far (from where the last arrow was) turns the drag.
const TURN: f32 = STEP * 1.5;
/// A touch that moves less than this and lifts within `TAP_SECS` is a tap.
const TAP_SLOP: f32 = 12.;
const TAP_SECS: f64 = 0.35;
/// Only a flick coasts: a touch this short, lifted this fast (points a second), at most this many
/// more presses. A drag, however fast at the end, stops where the finger did.
const FLICK_SECS: f64 = 0.4;
const COAST_SPEED: f32 = 1500.;
const COAST_PER: f32 = 800.;
const MAX_COAST: u32 = 3;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Dir {
    Up,
    Down,
    Left,
    Right,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Gesture {
    /// One arrow press while the finger moves.
    Step(Dir),
    /// The finger lifted fast: `n` more presses, a little apart.
    Coast(Dir, u32),
    Tap,
    /// A finger came down: whatever is still coasting stops.
    Touch,
    /// Gesture pad: the swipe recognised; its key goes down.
    Swipe(Dir),
    /// Gesture pad: the finger lifted (or the touch was taken) after a swipe; its key goes up.
    Lift,
}

/// One touch on the pad, in points and seconds.
#[derive(Debug, Clone)]
pub struct Tracker {
    start: (f32, f32),
    started: f64,
    anchor: (f32, f32),
    last: (f32, f32, f64),
    velocity: (f32, f32),
    steps: u32,
    travelled: f32,
    /// The settled axis: `Some(true)` left-right, `Some(false)` up-down.
    axis: Option<bool>,
    /// One key per touch (the gesture pad), and the swipe it became.
    once: bool,
    swiped: Option<Dir>,
}

impl Tracker {
    /// A touch of the gesture pad: one key per touch.
    pub fn gesture(x: f32, y: f32, t: f64) -> Self {
        Tracker {
            once: true,
            ..Tracker::new(x, y, t)
        }
    }

    pub fn new(x: f32, y: f32, t: f64) -> Self {
        Tracker {
            once: false,
            swiped: None,
            axis: None,
            start: (x, y),
            started: t,
            anchor: (x, y),
            last: (x, y, t),
            velocity: (0., 0.),
            steps: 0,
            travelled: 0.,
        }
    }

    /// The finger moved: the arrows it has travelled far enough for.
    pub fn moved(&mut self, x: f32, y: f32, t: f64) -> Vec<Dir> {
        let (lx, ly, lt) = self.last;
        let dt = (t - lt) as f32;
        if dt > 0. {
            // Smoothed, so one jittery sample does not decide the coast.
            let v = ((x - lx) / dt, (y - ly) / dt);
            self.velocity = (
                self.velocity.0 * 0.4 + v.0 * 0.6,
                self.velocity.1 * 0.4 + v.1 * 0.6,
            );
        }
        self.travelled = self
            .travelled
            .max(((x - self.start.0).powi(2) + (y - self.start.1).powi(2)).sqrt());
        self.last = (x, y, t);

        if self.once {
            if self.swiped.is_some() {
                return Vec::new();
            }
            let (dx, dy) = (x - self.start.0, y - self.start.1);
            if dx.abs().max(dy.abs()) < SWIPE {
                return Vec::new();
            }
            let dir = if dx.abs() >= dy.abs() {
                if dx > 0. { Dir::Right } else { Dir::Left }
            } else if dy > 0. {
                Dir::Down
            } else {
                Dir::Up
            };
            self.swiped = Some(dir);
            self.steps = 1;
            return vec![dir];
        }

        // Settle on an axis once the finger has gone a little way; turn only on a clear move
        // across it, starting the count again from here.
        let (sx, sy) = (x - self.start.0, y - self.start.1);
        match self.axis {
            None if sx.abs().max(sy.abs()) >= AXIS_SLOP => {
                self.axis = Some(sx.abs() >= sy.abs());
            }
            Some(true) if (y - self.anchor.1).abs() >= TURN => {
                self.axis = Some(false);
                self.anchor = (x, y);
            }
            Some(false) if (x - self.anchor.0).abs() >= TURN => {
                self.axis = Some(true);
                self.anchor = (x, y);
            }
            _ => {}
        }

        let mut out = Vec::new();
        match self.axis {
            Some(true) => {
                while (x - self.anchor.0).abs() >= STEP {
                    let d = (x - self.anchor.0).signum();
                    self.anchor.0 += STEP * d;
                    out.push(if d > 0. { Dir::Right } else { Dir::Left });
                    // Wobble across is measured from where the last arrow went.
                    self.anchor.1 = y;
                }
            }
            Some(false) => {
                while (y - self.anchor.1).abs() >= STEP {
                    let d = (y - self.anchor.1).signum();
                    self.anchor.1 += STEP * d;
                    out.push(if d > 0. { Dir::Down } else { Dir::Up });
                    self.anchor.0 = x;
                }
            }
            None => {}
        }
        self.steps += out.len() as u32;
        out
    }

    /// The finger lifted: a tap, a coast, or nothing more.
    pub fn ended(&mut self, x: f32, y: f32, t: f64) -> (Vec<Dir>, Option<Gesture>) {
        let steps = self.moved(x, y, t);
        if self.once {
            let end = if self.swiped.is_some() {
                Some(Gesture::Lift)
            } else if self.travelled < TAP_SLOP && t - self.started <= TAP_SECS {
                Some(Gesture::Tap)
            } else {
                None
            };
            return (steps, end);
        }
        if self.steps == 0 && self.travelled < TAP_SLOP && t - self.started <= TAP_SECS {
            return (steps, Some(Gesture::Tap));
        }
        // A drag, or a finger that stopped before lifting, does not coast.
        if t - self.started > FLICK_SECS || t - self.last_motion_time() > 0.08 {
            return (steps, None);
        }
        let (vx, vy) = self.velocity;
        let (speed, dir) = if vx.abs() >= vy.abs() {
            (vx.abs(), if vx > 0. { Dir::Right } else { Dir::Left })
        } else {
            (vy.abs(), if vy > 0. { Dir::Down } else { Dir::Up })
        };
        if speed < COAST_SPEED {
            return (steps, None);
        }
        let n = (((speed - COAST_SPEED) / COAST_PER).floor() as u32 + 1).min(MAX_COAST);
        (steps, Some(Gesture::Coast(dir, n)))
    }

    fn last_motion_time(&self) -> f64 {
        self.last.2
    }
}

/// The pad's touch, kept by the view between frames.
pub type Touch = Rc<RefCell<Option<Tracker>>>;

type OnGesture = Rc<dyn Fn(Gesture, &mut Window, &mut App)>;

pub struct Pad {
    once: bool,
    child: AnyElement,
    touch: Touch,
    epoch: Instant,
    on_gesture: OnGesture,
}

/// Makes `child` a touchpad. `touch` must live in the view (elements are made again each frame).
pub fn pad(
    child: impl IntoElement,
    touch: Touch,
    epoch: Instant,
    on_gesture: impl Fn(Gesture, &mut Window, &mut App) + 'static,
) -> Pad {
    Pad {
        once: false,
        child: child.into_any_element(),
        touch,
        epoch,
        on_gesture: Rc::new(on_gesture),
    }
}

impl Pad {
    /// One key per touch: the gesture pad.
    pub fn gestures(mut self) -> Self {
        self.once = true;
        self
    }
}

fn xy(p: Point<Pixels>) -> (f32, f32) {
    (f32::from(p.x), f32::from(p.y))
}

/// Feeds one touch or mouse event to the tracker and hands out what it recognised.
#[allow(clippy::too_many_arguments)]
fn feed(
    once: bool,
    touch: &Touch,
    phase: TouchPhase,
    p: Point<Pixels>,
    t: f64,
    on: &OnGesture,
    window: &mut Window,
    cx: &mut App,
) {
    let (x, y) = xy(p);
    let step = |d: Dir| {
        if once {
            Gesture::Swipe(d)
        } else {
            Gesture::Step(d)
        }
    };
    let mut gestures = Vec::new();
    {
        let mut slot = touch.borrow_mut();
        match phase {
            TouchPhase::Started => {
                gestures.push(Gesture::Touch);
                *slot = Some(if once {
                    Tracker::gesture(x, y, t)
                } else {
                    Tracker::new(x, y, t)
                })
            }
            TouchPhase::Moved => {
                if let Some(tr) = slot.as_mut() {
                    gestures.extend(tr.moved(x, y, t).into_iter().map(step));
                }
            }
            TouchPhase::Ended => {
                if let Some(mut tr) = slot.take() {
                    let (steps, end) = tr.ended(x, y, t);
                    gestures.extend(steps.into_iter().map(step));
                    gestures.extend(end);
                }
            }
            // A held swipe's key must still go up.
            TouchPhase::Cancelled => {
                if slot.take().is_some_and(|tr| tr.swiped.is_some()) {
                    gestures.push(Gesture::Lift);
                }
            }
        }
    }
    for g in gestures {
        on(g, window, cx);
    }
}

impl Element for Pad {
    type RequestLayoutState = ();
    type PrepaintState = Hitbox;

    fn id(&self) -> Option<ElementId> {
        None
    }

    fn source_location(&self) -> Option<&'static core::panic::Location<'static>> {
        None
    }

    fn request_layout(
        &mut self,
        _id: Option<&GlobalElementId>,
        _inspector_id: Option<&InspectorElementId>,
        window: &mut Window,
        cx: &mut App,
    ) -> (LayoutId, Self::RequestLayoutState) {
        (self.child.request_layout(window, cx), ())
    }

    fn prepaint(
        &mut self,
        _id: Option<&GlobalElementId>,
        _inspector_id: Option<&InspectorElementId>,
        bounds: Bounds<Pixels>,
        _: &mut Self::RequestLayoutState,
        window: &mut Window,
        cx: &mut App,
    ) -> Self::PrepaintState {
        self.child.prepaint(window, cx);
        window.insert_hitbox(bounds, HitboxBehavior::Normal)
    }

    fn paint(
        &mut self,
        _id: Option<&GlobalElementId>,
        _inspector_id: Option<&InspectorElementId>,
        _bounds: Bounds<Pixels>,
        _: &mut Self::RequestLayoutState,
        hitbox: &mut Self::PrepaintState,
        window: &mut Window,
        cx: &mut App,
    ) {
        self.child.paint(window, cx);
        let epoch = self.epoch;
        let now = move || epoch.elapsed().as_secs_f64();
        let once = self.once;

        // Touch: claim the drag when it starts on the pad, then follow it wherever it goes.
        let (touch, on, hit) = (self.touch.clone(), self.on_gesture.clone(), hitbox.clone());
        window.on_mouse_event(move |event: &TouchDragEvent, phase, window, cx| {
            if phase != DispatchPhase::Bubble {
                return;
            }
            match event.phase {
                TouchPhase::Started => {
                    if hit.is_hovered(window) && !window.default_prevented() {
                        window.prevent_default();
                        feed(
                            once,
                            &touch,
                            TouchPhase::Started,
                            event.position,
                            now(),
                            &on,
                            window,
                            cx,
                        );
                    }
                }
                p if touch.borrow().is_some() => {
                    feed(once, &touch, p, event.position, now(), &on, window, cx)
                }
                _ => {}
            }
        });

        // Mouse (macOS): press, drag and release on the pad.
        let (touch, on, hit) = (self.touch.clone(), self.on_gesture.clone(), hitbox.clone());
        window.on_mouse_event(move |event: &MouseDownEvent, phase, window, cx| {
            if phase == DispatchPhase::Bubble
                && event.button == MouseButton::Left
                && hit.is_hovered(window)
            {
                feed(
                    once,
                    &touch,
                    TouchPhase::Started,
                    event.position,
                    now(),
                    &on,
                    window,
                    cx,
                );
            }
        });
        let (touch, on) = (self.touch.clone(), self.on_gesture.clone());
        window.on_mouse_event(move |event: &MouseMoveEvent, phase, window, cx| {
            if phase == DispatchPhase::Bubble
                && event.pressed_button == Some(MouseButton::Left)
                && touch.borrow().is_some()
            {
                feed(
                    once,
                    &touch,
                    TouchPhase::Moved,
                    event.position,
                    now(),
                    &on,
                    window,
                    cx,
                );
            }
        });
        let (touch, on) = (self.touch.clone(), self.on_gesture.clone());
        window.on_mouse_event(move |event: &MouseUpEvent, phase, window, cx| {
            if phase == DispatchPhase::Bubble
                && event.button == MouseButton::Left
                && touch.borrow().is_some()
            {
                feed(
                    once,
                    &touch,
                    TouchPhase::Ended,
                    event.position,
                    now(),
                    &on,
                    window,
                    cx,
                );
            }
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_touch_is_one_gesture() {
        let mut t = Tracker::gesture(100., 100., 0.);
        assert!(t.moved(100., 80., 0.05).is_empty());
        assert_eq!(t.moved(105., 50., 0.1), vec![Dir::Up]);
        // However far it goes on, and whichever way: still the one swipe.
        assert!(t.moved(300., 50., 0.3).is_empty());
        assert_eq!(t.ended(300., 50., 2.0), (vec![], Some(Gesture::Lift)));
        let mut t = Tracker::gesture(100., 100., 0.);
        assert_eq!(t.ended(103., 101., 0.1), (vec![], Some(Gesture::Tap)));
        let mut t = Tracker::gesture(100., 100., 0.);
        assert_eq!(t.ended(120., 101., 0.6), (vec![], None));
    }

    #[test]
    fn a_short_touch_is_ok() {
        let mut t = Tracker::new(100., 100., 0.);
        assert!(t.moved(104., 102., 0.05).is_empty());
        assert_eq!(t.ended(104., 102., 0.12), (vec![], Some(Gesture::Tap)));
        // Held too long: nothing.
        let mut t = Tracker::new(100., 100., 0.);
        assert_eq!(t.ended(101., 100., 0.8), (vec![], None));
    }

    #[test]
    fn travel_is_arrows() {
        let mut t = Tracker::new(0., 0., 0.);
        assert_eq!(t.moved(30., 2., 0.1), vec![]);
        assert_eq!(t.moved(140., 5., 0.2), vec![Dir::Right, Dir::Right]);
        // Wobble across the axis does nothing...
        assert_eq!(t.moved(150., -60., 0.3), vec![]);
        // ...a clear turn does, counted from where it turned.
        assert_eq!(t.moved(150., -100., 0.4), vec![]);
        assert_eq!(t.moved(150., -170., 0.5), vec![Dir::Up]);
        // Slowly to a stop, then lifted: no coast, no tap.
        assert_eq!(t.ended(150., -170., 0.8), (vec![], None));
    }

    #[test]
    fn a_short_nudge_is_one_arrow() {
        // About 70 points left, fairly quick, lifted while moving: one Left, nothing after.
        let mut t = Tracker::new(200., 100., 0.);
        let mut steps = Vec::new();
        for i in 1..=7 {
            steps.extend(t.moved(200. - 10. * i as f32, 100., 0.016 * i as f64));
        }
        let (more, end) = t.ended(130., 100., 0.12);
        steps.extend(more);
        assert_eq!(steps, vec![Dir::Left]);
        assert_eq!(end, None);
        // A long drag ending fast does not coast either.
        let mut t = Tracker::new(0., 0., 0.);
        t.moved(50., 0., 0.3);
        t.moved(200., 0., 0.5);
        assert_eq!(t.ended(260., 0., 0.52).1, None);
    }

    #[test]
    fn a_flick_coasts() {
        let mut t = Tracker::new(0., 200., 0.);
        let mut steps = Vec::new();
        for i in 1..=6 {
            steps.extend(t.moved(0., 200. - 50. * i as f32, 0.02 * i as f64));
        }
        assert_eq!(steps, vec![Dir::Up; 4]);
        let (_, end) = t.ended(0., -150., 0.14);
        match end {
            Some(Gesture::Coast(Dir::Up, n)) => assert!((1..=MAX_COAST).contains(&n), "{n}"),
            other => panic!("{other:?}"),
        }
    }
}
