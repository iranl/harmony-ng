//! The Hub drawn at the left of each screen: a curved shell with a front status light, whose colour, glow and
//! motion say what the Hub is doing.
//!
//! GPUI 0.3 draws no rotation, so whatever circles is placed with sine and cosine every frame;
//! arcs are circles with only their top border; a glow is a box shadow in the light's colour.
//! Each animation's id holds the look's name: a new look starts its animations again, so a
//! one-time effect (the burst of `Live`, the shake of `Stopped`) plays each time it is reached.

use std::f32::consts::TAU;
use std::sync::{Arc, LazyLock};
use std::time::Duration;

use gpui::{
    div, ease_in_out, img, point, prelude::*, px, Animation, AnimationExt, BoxShadow, Div, Hsla,
    ImageFormat, Rgba, SharedString,
};

use crate::install::Phase;
use crate::theme;
use hng_desktop::bundled_image;

/// What the Hub is doing, as drawn.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum HubLook {
    /// Waiting for the person: the light breathes slowly.
    Idle,
    /// Looking for the Hub (on USB, on the network): sonar rings, the light blinks softly.
    Searching,
    /// The Hub tries a Wi-Fi network: signal arcs rise above it, one after the other.
    Joining,
    /// Work on the Hub: a comet circles it.
    Working,
    /// Files go to the Hub: dots fall into it.
    Sending,
    /// The Hub is backed up: dots rise out of it.
    Saving,
    /// Its flash is written: amber, a fast comet and a quick glow. The power must stay on.
    Writing,
    /// The Hub restarts: its light goes out and comes back.
    Restarting,
    /// It answers: green, one burst, then a calm glow.
    Live,
    /// A stop: rose, one shake, then still.
    Stopped,
    /// A stop to act on at once (a kernel that may be half written): amber, blinking.
    Urgent,
    /// No Hub on USB: dark, no glow, a USB plug hanging just short of it.
    Unplugged,
}

impl HubLook {
    /// The look of a running phase, from what it says it is doing (its progress line) when that
    /// tells more than the phase does: a restart, a flash write, a copy either way.
    pub(crate) fn of_phase(phase: Phase, doing: Option<&str>) -> HubLook {
        if let Some(doing) = doing {
            let doing = doing.to_lowercase();
            let has = |word: &str| doing.contains(word);
            if has("restarts") || has("first start") || has("starts its new system") {
                return HubLook::Restarting;
            }
            if has("keep the power on") || has("to the flash") {
                return HubLook::Writing;
            }
            if has("backing up") || has("mb copied") {
                return HubLook::Saving;
            }
            if has("copying") || has("sending") {
                return HubLook::Sending;
            }
        }
        match phase {
            Phase::Network | Phase::Reach | Phase::Check => HubLook::Searching,
            Phase::Key | Phase::Root | Phase::ResetLogin => HubLook::Working,
            Phase::Backup | Phase::SetupBackup => HubLook::Saving,
            Phase::System | Phase::SystemUpdate | Phase::Rollback => HubLook::Writing,
            Phase::Deploy | Phase::Update | Phase::Restore | Phase::StockRestore => {
                HubLook::Sending
            }
        }
    }

    fn light(self) -> Rgba {
        match self {
            HubLook::Writing | HubLook::Urgent => theme::warning(),
            HubLook::Live => theme::live(),
            HubLook::Stopped => theme::error(),
            HubLook::Unplugged => theme::text_variant(),
            _ => theme::primary(),
        }
    }

    fn name(self) -> &'static str {
        match self {
            HubLook::Idle => "idle",
            HubLook::Searching => "searching",
            HubLook::Joining => "joining",
            HubLook::Working => "working",
            HubLook::Sending => "sending",
            HubLook::Saving => "saving",
            HubLook::Writing => "writing",
            HubLook::Restarting => "restarting",
            HubLook::Live => "live",
            HubLook::Stopped => "stopped",
            HubLook::Urgent => "urgent",
            HubLook::Unplugged => "unplugged",
        }
    }

    fn id(self, part: &str) -> SharedString {
        format!("hub-{}-{part}", self.name()).into()
    }
}

// Logical coordinates match the SVG viewBox. The LED and status effects stay live.
const WIDTH: f32 = 264.0;
const HEIGHT: f32 = 180.0;
const CENTER: f32 = WIDTH / 2.0;
const LED_Y: f32 = 146.0;
static SHELL: LazyLock<Arc<gpui::RenderImage>> =
    LazyLock::new(|| bundled_image(ImageFormat::Svg, include_bytes!("../assets/hub.svg")));

/// The Hub, drawn as `look`.
pub(crate) fn hub(look: HubLook) -> impl IntoElement {
    let light = look.light();
    let mut stage = div().relative().flex_none().w(px(WIDTH)).h(px(HEIGHT));

    stage = stage.child(halo(look, light));
    match look {
        HubLook::Searching => {
            stage = stage
                .child(sonar(look, light, 0.0))
                .child(sonar(look, light, 0.5));
        }
        HubLook::Joining => {
            for i in 0..3 {
                stage = stage.child(arc(look, light, i));
            }
        }
        HubLook::Working | HubLook::Writing => {
            let turn = if look == HubLook::Writing { 1100 } else { 1800 };
            for i in 0..10 {
                stage = stage.child(comet_dot(look, light, i, turn));
            }
        }
        HubLook::Live => stage = stage.child(burst(look, light)),
        _ => {}
    }
    stage = stage.child(shell(look, light));
    if look == HubLook::Unplugged {
        stage = stage.child(plug(light));
    }
    // the stream runs over the Hub, down to its light bar or up from it
    if matches!(look, HubLook::Sending | HubLook::Saving) {
        for i in 0..STREAM {
            stage = stage.child(stream_dot(look, light, i, look == HubLook::Sending));
        }
    }
    stage
}

fn with_alpha(color: Rgba, a: f32) -> Hsla {
    Rgba { a, ..color }.into()
}

fn glow(color: Rgba, a: f32, blur: f32, spread: f32) -> Vec<BoxShadow> {
    vec![BoxShadow {
        color: with_alpha(color, a),
        offset: point(px(0.0), px(0.0)),
        blur_radius: px(blur),
        spread_radius: px(spread),
        inset: false,
    }]
}

/// 0 to 1 and back, smoothly, over one turn of `delta`.
fn breath(delta: f32) -> f32 {
    0.5 - 0.5 * (TAU * delta).cos()
}

fn surround(width: f32, height: f32) -> Div {
    div()
        .absolute()
        .left(px((WIDTH - width) / 2.0))
        .top(px((HEIGHT - height) / 2.0))
        .w(px(width))
        .h(px(height))
        .rounded_full()
}

/// The light the Hub casts around it: how strong, and how fast it changes, is the look's.
fn halo(look: HubLook, light: Rgba) -> impl IntoElement {
    let (low, high, millis) = match look {
        HubLook::Idle => (0.10, 0.26, 3600),
        HubLook::Searching => (0.08, 0.22, 1600),
        HubLook::Joining => (0.12, 0.30, 1500),
        HubLook::Working | HubLook::Sending | HubLook::Saving => (0.16, 0.34, 1800),
        HubLook::Writing => (0.22, 0.48, 700),
        HubLook::Restarting => (0.0, 0.0, 2400),
        HubLook::Live => (0.18, 0.32, 4200),
        HubLook::Stopped => (0.16, 0.24, 3000),
        HubLook::Urgent => (0.10, 0.55, 800),
        HubLook::Unplugged => (0.0, 0.0, 3600),
    };
    surround(200.0, 98.0).with_animation(
        look.id("halo"),
        Animation::new(Duration::from_millis(millis)).repeat(),
        move |el, d| {
            let a = if look == HubLook::Restarting {
                restart_level(d) * 0.30
            } else {
                low + (high - low) * breath(d)
            };
            el.shadow(glow(light, a * 0.72, 48.0, 12.0))
        },
    )
}

/// How lit the Hub is while it restarts: on, fading out, dark, coming back.
fn restart_level(d: f32) -> f32 {
    match d {
        d if d < 0.25 => 1.0,
        d if d < 0.40 => 1.0 - (d - 0.25) / 0.15,
        d if d < 0.65 => 0.0,
        d if d < 0.85 => (d - 0.65) / 0.20,
        _ => 1.0,
    }
}

/// A ring that grows from the Hub to the box's edge and fades; `offset` staggers two of them.
fn sonar(look: HubLook, light: Rgba, offset: f32) -> impl IntoElement {
    div()
        .absolute()
        .rounded_full()
        .border_2()
        .border_color(light)
        .with_animation(
            look.id(&format!("sonar-{offset}")),
            Animation::new(Duration::from_millis(2400)).repeat(),
            move |ring, d| {
                let d = (d + offset) % 1.0;
                let eased = 1.0 - (1.0 - d).powi(2);
                let w = 246.0 + 42.0 * eased;
                let h = 142.0 + 56.0 * eased;
                ring.w(px(w))
                    .h(px(h))
                    .left(px((WIDTH - w) / 2.0))
                    .top(px((HEIGHT - h) / 2.0))
                    .opacity(0.65 * (1.0 - d))
            },
        )
}

/// One of three arcs above the Hub, as in a Wi-Fi sign: they light from the inside out.
fn arc(look: HubLook, light: Rgba, i: usize) -> impl IntoElement {
    let size = 156.0 + 26.0 * i as f32;
    surround(size, size)
        .border_t(px(3.0))
        .border_color(light)
        .with_animation(
            look.id(&format!("arc-{i}")),
            Animation::new(Duration::from_millis(1500)).repeat(),
            move |el, d| {
                // each arc lights a third of a turn after the one inside it, then fades
                let local = (d - i as f32 * 0.22).rem_euclid(1.0);
                let lit = if local < 0.3 {
                    local / 0.3
                } else {
                    (1.0 - (local - 0.3) / 0.5).max(0.0)
                };
                el.opacity(0.15 + 0.85 * lit)
            },
        )
}

/// One dot of the comet that circles the Hub: dot 0 leads, the others trail, smaller and fainter.
fn comet_dot(look: HubLook, light: Rgba, i: usize, turn_millis: u64) -> impl IntoElement {
    let size = 9.0 - i as f32 * 0.6;
    let fade = 1.0 - i as f32 / 10.0;
    div()
        .absolute()
        .size(px(size))
        .rounded_full()
        .bg(light)
        .opacity(fade)
        .with_animation(
            look.id(&format!("comet-{i}")),
            Animation::new(Duration::from_millis(turn_millis)).repeat(),
            move |dot, d| {
                // clockwise from the top; each trailing dot a little behind
                let angle = TAU * d - i as f32 * 0.16;
                let x = CENTER + 134.0 * angle.sin() - size / 2.0;
                let y = HEIGHT / 2.0 - 82.0 * angle.cos() - size / 2.0;
                let dot = dot.left(px(x)).top(px(y));
                if i == 0 {
                    dot.shadow(glow(light, 0.7, 10.0, 1.0))
                } else {
                    dot
                }
            },
        )
}

/// How many dots the stream has at a time.
const STREAM: usize = 4;

/// One dot of the stream between the top of the box and the light bar: falling into the Hub
/// (`into`), or rising out of it. It grows where it is far from the Hub and shrinks into the bar.
fn stream_dot(look: HubLook, light: Rgba, i: usize, into: bool) -> impl IntoElement {
    const TOP: f32 = 2.0;
    // just above the light bar
    const BAR: f32 = LED_Y - 6.0;
    div().absolute().rounded_full().bg(light).with_animation(
        look.id(&format!("stream-{i}")),
        Animation::new(Duration::from_millis(1800)).repeat(),
        move |dot, d| {
            let d = (d + i as f32 / STREAM as f32) % 1.0;
            // 0 at the top of the box, 1 at the bar
            let way = if into { d } else { 1.0 - d };
            let y = TOP + (BAR - TOP) * ease_in_out(way);
            let size = 4.0 + 5.0 * (1.0 - way).powf(0.7);
            let a = (d / 0.15).min(1.0) * ((1.0 - d) / 0.15).min(1.0);
            dot.size(px(size))
                .left(px(CENTER - size / 2.0))
                .top(px(y - size / 2.0))
                .opacity(0.9 * a)
                .shadow(glow(light, 0.5 * a, 8.0, 0.0))
        },
    )
}

/// The ring that bursts out of the Hub once when the Hub answers.
fn burst(look: HubLook, light: Rgba) -> impl IntoElement {
    div()
        .absolute()
        .rounded_full()
        .border_2()
        .border_color(light)
        .with_animation(
            look.id("burst"),
            Animation::new(Duration::from_millis(1100)),
            move |ring, d| {
                let eased = 1.0 - (1.0 - d).powi(3);
                let w = 246.0 + 42.0 * eased;
                let h = 142.0 + 56.0 * eased;
                ring.w(px(w))
                    .h(px(h))
                    .left(px((WIDTH - w) / 2.0))
                    .top(px((HEIGHT - h) / 2.0))
                    .opacity(0.8 * (1.0 - d))
            },
        )
}

/// Keep the shell, lettering and LED together when showing an error.
fn shell(look: HubLook, light: Rgba) -> impl IntoElement {
    let body = div()
        .absolute()
        .left(px(0.0))
        .top(px(0.0))
        .size_full()
        .child(img(SHELL.clone()).absolute().size_full())
        .child(
            div()
                .absolute()
                .top(px(62.0))
                .w_full()
                .flex()
                .justify_center()
                .text_size(px(14.0))
                .text_color(gpui::rgb(0xbec7d1))
                .child("Harmony"),
        )
        .child(
            div()
                .absolute()
                .top(px(LED_Y - 4.0))
                .w_full()
                .flex()
                .flex_col()
                .items_center()
                .child(light_pool(look, light))
                .child(light_bar(look, light)),
        );
    // a stop shakes the Hub once, left and right, dying away
    match look {
        HubLook::Stopped | HubLook::Urgent => body
            .with_animation(
                look.id("shake"),
                Animation::new(Duration::from_millis(650)),
                |el, d| {
                    let off = (d * TAU * 3.0).sin() * 9.0 * (1.0 - d);
                    el.left(px(off))
                },
            )
            .into_any_element(),
        _ => body.into_any_element(),
    }
}

/// The port is at the back. Keep the lead clear of the label below the Hub.
fn plug(colour: Rgba) -> impl IntoElement {
    let part = |w: f32, y: f32, h: f32| {
        div()
            .absolute()
            .left(px(CENTER - w / 2.0))
            .top(px(y))
            .w(px(w))
            .h(px(h))
            .rounded(px(1.0))
    };
    div()
        .absolute()
        .size_full()
        .child(part(4.0, -32.0, 22.0).bg(with_alpha(colour, 0.52)))
        .child(
            part(18.0, -12.0, 15.0)
                .rounded(px(3.0))
                .bg(gpui::rgb(0x495669)),
        )
        .child(part(10.0, -8.0, 1.0).bg(theme::key()))
        .child(part(10.0, -5.0, 1.0).bg(theme::key()))
        .child(part(12.0, 3.0, 6.0).bg(colour))
}

/// The soft patch of light the bar casts on the Hub around it: a glow with no fill of its own.
fn light_pool(look: HubLook, light: Rgba) -> impl IntoElement {
    div()
        .w(px(40.0))
        .h(px(10.0))
        .mb(px(-8.0))
        .rounded_full()
        .with_animation(
            look.id("pool"),
            Animation::new(Duration::from_millis(level_millis(look))).repeat(),
            move |el, d| el.shadow(glow(light, 0.30 * level(look, d), 26.0, 4.0)),
        )
}

/// The light bar, and its glow.
fn light_bar(look: HubLook, light: Rgba) -> impl IntoElement {
    div()
        .w(px(16.0))
        .h(px(4.0))
        .rounded_full()
        .bg(light)
        .with_animation(
            look.id("bar"),
            Animation::new(Duration::from_millis(level_millis(look))).repeat(),
            move |el, d| {
                let level = level(look, d);
                el.opacity(0.25 + 0.75 * level)
                    .shadow(glow(light, 0.85 * level, 12.0, 1.0))
            },
        )
}

fn level_millis(look: HubLook) -> u64 {
    match look {
        HubLook::Idle => 3600,
        HubLook::Searching => 1600,
        HubLook::Writing => 700,
        HubLook::Restarting => 2400,
        HubLook::Urgent => 800,
        _ => 1800,
    }
}

/// How bright the light bar is, `d` through its cycle.
fn level(look: HubLook, d: f32) -> f32 {
    match look {
        HubLook::Idle => 0.70 + 0.30 * breath(d),
        HubLook::Searching => 0.30 + 0.70 * breath(d),
        HubLook::Writing => 0.65 + 0.35 * breath(d),
        HubLook::Restarting => restart_level(d),
        // on and off, sharply
        HubLook::Urgent => {
            if d < 0.5 {
                1.0
            } else {
                0.1
            }
        }
        HubLook::Live | HubLook::Stopped => 1.0,
        HubLook::Unplugged => 0.0,
        _ => 0.85 + 0.15 * breath(d),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn phases_look_as_what_they_do() {
        // the progress lines of install.rs and maintain.rs, as they are written
        let cases = [
            (Phase::Root, Some("the Hub restarts"), HubLook::Restarting),
            (
                Phase::System,
                Some("its first start, a few minutes"),
                HubLook::Restarting,
            ),
            (
                Phase::SystemUpdate,
                Some("the Hub starts its new system, a few minutes"),
                HubLook::Restarting,
            ),
            (
                Phase::System,
                Some("writing the kernel: keep the power on"),
                HubLook::Writing,
            ),
            (
                Phase::StockRestore,
                Some("writing it to the flash"),
                HubLook::Writing,
            ),
            (
                Phase::Rollback,
                Some("still writing: keep the power on"),
                HubLook::Writing,
            ),
            (Phase::Backup, Some("12 MB copied"), HubLook::Saving),
            (
                Phase::System,
                Some("backing up its kernel partition"),
                HubLook::Saving,
            ),
            (Phase::Deploy, Some("copying hub_daemon"), HubLook::Sending),
            (
                Phase::Root,
                Some("sending the SSH server, 40%"),
                HubLook::Sending,
            ),
            (Phase::Root, Some("arming it"), HubLook::Working),
            (Phase::Check, None, HubLook::Searching),
            (Phase::Rollback, Some("checking the Hub"), HubLook::Writing),
        ];
        for (phase, doing, look) in cases {
            assert_eq!(HubLook::of_phase(phase, doing), look, "{phase:?} {doing:?}");
        }
    }

    #[test]
    fn a_restart_goes_dark_and_comes_back() {
        assert_eq!(restart_level(0.1), 1.0);
        assert_eq!(restart_level(0.5), 0.0);
        assert_eq!(restart_level(0.95), 1.0);
        assert!((0.0..=1.0).contains(&restart_level(0.3)));
    }
}
