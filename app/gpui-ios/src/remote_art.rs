//! Product photos for known models, with the shared key names and feedback.
//! Unidentified RF and Bluetooth remotes use the shared schematic.

mod photo;
pub use photo::remote_image;

use gpui::{
    BoxShadow, Div, FontWeight, Hsla, Rgba, div, linear_color_stop, linear_gradient, point,
    prelude::*, px, rgb,
};
use hng_remotes::design::{Decor, DecorKind, Design, KEY_RADIUS, Key, Rect, Tone};

/// The phone's colours, as the setup app names them.
mod theme {
    use gpui::Rgba;

    pub fn primary() -> Rgba {
        crate::theme::accent().to_rgb()
    }
    pub fn on_primary() -> Rgba {
        crate::theme::on_accent().to_rgb()
    }
    pub fn primary_container() -> Rgba {
        crate::theme::accent_container().to_rgb()
    }
    pub fn text() -> Rgba {
        crate::theme::text().to_rgb()
    }
    pub fn text_variant() -> Rgba {
        crate::theme::muted().to_rgb()
    }
}

fn alpha(color: Rgba, a: f32) -> Hsla {
    Rgba { a, ..color }.into()
}

fn glow(color: Rgba, a: f32, blur: f32, spread: f32) -> Vec<BoxShadow> {
    vec![BoxShadow {
        color: alpha(color, a),
        offset: point(px(0.0), px(0.0)),
        blur_radius: px(blur),
        spread_radius: px(spread),
        inset: false,
    }]
}

/// Mixes `a` towards `b` by `t` (0 to 1).
fn mix(a: Rgba, b: Rgba, t: f32) -> Rgba {
    let t = t.clamp(0.0, 1.0);
    Rgba {
        r: a.r + (b.r - a.r) * t,
        g: a.g + (b.g - a.g) * t,
        b: a.b + (b.b - a.b) * t,
        a: a.a + (b.a - a.a) * t,
    }
}

/// A key's colour at rest, and its colour lit.
fn tone_colours(tone: Tone) -> (Rgba, Rgba) {
    match tone {
        Tone::Plain => (rgb(0x2b3a54), theme::primary()),
        Tone::Accent => (rgb(0x1d4e73), theme::primary()),
        Tone::Power => (rgb(0x5b1b2a), rgb(0xfb7185)),
        Tone::Red => (rgb(0x7f2433), rgb(0xf87171)),
        Tone::Green => (rgb(0x1f5b3f), rgb(0x4ade80)),
        Tone::Yellow => (rgb(0x6b5718), rgb(0xfacc15)),
        Tone::Blue => (rgb(0x1e3f7a), rgb(0x60a5fa)),
        Tone::App => (rgb(0x202b3f), theme::primary()),
    }
}

/// A box at `rect` in design units, `s` pixels a unit.
fn placed(rect: Rect, s: f32) -> Div {
    div()
        .absolute()
        .left(px(rect.x * s))
        .top(px(rect.y * s))
        .w(px(rect.w * s))
        .h(px(rect.h * s))
}

fn decor_view(d: &Decor, s: f32) -> impl IntoElement {
    let shape = placed(d.rect, s).rounded(px(d.radius * s));
    let shape = match d.kind {
        DecorKind::Ring => shape
            .bg(linear_gradient(
                180.0,
                linear_color_stop(rgb(0x1a2436), 0.0),
                linear_color_stop(rgb(0x111827), 1.0),
            ))
            .border_1()
            .border_color(alpha(rgb(0x3b4c6b), 0.6)),
        DecorKind::Rocker => shape
            .bg(rgb(0x131b2a))
            .border_1()
            .border_color(alpha(rgb(0x3b4c6b), 0.45)),
        DecorKind::Panel => shape.bg(alpha(rgb(0x2b3a54), 0.35)),
        // printed on the body, never lit: it works the remote's own screen and never reaches the
        // Hub. Sized to fit, as on the phone, and left out when too small to read.
        DecorKind::TouchKey => {
            let chars = d.caption.chars().count().max(1) as f32;
            let size = (d.rect.h * s * 0.7)
                .min(d.rect.w * s * 0.92 / (chars * 0.62))
                .min(11.0);
            return div().child(
                shape
                    .flex()
                    .items_center()
                    .justify_center()
                    .text_size(px(size))
                    .line_height(px(size + 1.0))
                    .font_weight(FontWeight::MEDIUM)
                    .text_color(alpha(theme::text_variant(), 0.8))
                    .when(size >= 5.0, |v| v.child(d.caption)),
            );
        }
    };
    let caption = (!d.caption.is_empty()).then(|| {
        // under the rocker, small
        div()
            .absolute()
            .left(px(d.rect.x * s - 6.0))
            .top(px((d.rect.y + d.rect.h) * s + 2.0))
            .w(px(d.rect.w * s + 12.0))
            .flex()
            .justify_center()
            .text_size(px((4.2 * s).clamp(6.0, 9.0)))
            .text_color(theme::text_variant())
            .child(d.caption)
    });
    div().child(shape).children(caption)
}

fn key_view(key: &Key, s: f32, label_size: f32, lit: bool) -> impl IntoElement {
    let (rest, bright) = tone_colours(key.tone);
    let radius = if key.round {
        key.rect.w.min(key.rect.h) * s / 2.0
    } else {
        KEY_RADIUS * s
    };
    let mut view = placed(key.rect, s)
        .rounded(px(radius))
        .flex()
        .items_center()
        .justify_center()
        .overflow_hidden()
        .text_size(px(label_size))
        .font_weight(FontWeight::MEDIUM)
        .line_height(px(label_size + 1.0));
    view = if lit {
        view.bg(linear_gradient(
            180.0,
            linear_color_stop(mix(bright, rgb(0xffffff), 0.25), 0.0),
            linear_color_stop(bright, 1.0),
        ))
        .text_color(theme::on_primary())
        .shadow(glow(bright, 0.9, 14.0, 2.0))
    } else {
        view.bg(linear_gradient(
            180.0,
            linear_color_stop(mix(rest, rgb(0xffffff), 0.07), 0.0),
            linear_color_stop(rest, 1.0),
        ))
        .text_color(alpha(theme::text(), 0.72))
        .border_t_1()
        .border_color(alpha(rgb(0xffffff), 0.06))
    };
    view.when(label_size >= 5.5, |v| v.child(key.label))
}

/// The touchscreen: dark glass, a hint of its activity list, brightening while heard.
fn screen_view(rect: Rect, s: f32, heard: f32) -> impl IntoElement {
    let glass = mix(
        rgb(0x070b13),
        theme::primary_container(),
        0.15 + 0.55 * heard,
    );
    let row = |w: f32, a: f32| {
        div()
            .h(px(6.0 * s))
            .w(px(w * s))
            .rounded(px(3.0 * s))
            .bg(alpha(theme::primary(), a + 0.35 * heard))
    };
    placed(rect, s)
        .rounded(px(7.0 * s))
        .bg(linear_gradient(
            170.0,
            linear_color_stop(mix(glass, rgb(0xffffff), 0.05), 0.0),
            linear_color_stop(glass, 1.0),
        ))
        .border_1()
        .border_color(alpha(rgb(0x000000), 0.6))
        .shadow(glow(theme::primary(), 0.35 * heard, 18.0, 0.0))
        .flex()
        .flex_col()
        .gap(px(6.0 * s))
        .p(px(9.0 * s))
        .child(row(rect.w * 0.45, 0.10))
        .child(row(rect.w * 0.7, 0.18))
        .child(row(rect.w * 0.6, 0.14))
        .child(row(rect.w * 0.66, 0.14))
}

/// `design` drawn `height` pixels tall. `lit` says which keys the Hub just heard; `heard` (0 to
/// 1) is how strongly the remote glows; a remote being unpaired is drawn faded.
fn remote_drawing(
    design: &Design,
    height: f32,
    lit: impl Fn(&Key) -> bool,
    heard: f32,
    faded: bool,
) -> Div {
    let s = height / design.height;
    let (w, h) = (design.width * s, height);
    let rim = mix(rgb(0x3b4c6b), theme::primary(), heard);
    let body = div()
        .absolute()
        .left(px(0.0))
        .top(px(0.0))
        .w(px(w))
        .h(px(h))
        .rounded(px(design.radius * s))
        .bg(linear_gradient(
            180.0,
            linear_color_stop(rgb(0x2a3850), 0.0),
            linear_color_stop(rgb(0x151d2c), 1.0),
        ))
        .border_1()
        .border_color(alpha(rim, 0.35 + 0.65 * heard))
        .shadow(if heard > 0.0 {
            glow(theme::primary(), 0.55 * heard, 36.0, 3.0)
        } else {
            vec![BoxShadow {
                color: alpha(rgb(0x000000), 0.45),
                offset: point(px(0.0), px(10.0)),
                blur_radius: px(24.0),
                spread_radius: px(0.0),
                inset: false,
            }]
        });
    // a soft sheen down the body's left edge, as light on a curved case
    let sheen = div()
        .absolute()
        .left(px(w * 0.08))
        .top(px(design.radius * s * 0.6))
        .w(px(w * 0.12))
        .h(px(h - design.radius * s * 1.2))
        .rounded_full()
        .bg(linear_gradient(
            90.0,
            linear_color_stop(alpha(rgb(0xffffff), 0.0), 0.0),
            linear_color_stop(alpha(rgb(0xffffff), 0.035), 1.0),
        ));
    let mut drawing = div()
        .relative()
        .flex_none()
        .w(px(w))
        .h(px(h))
        .child(body)
        .child(sheen);
    if let Some(screen) = design.screen {
        drawing = drawing.child(screen_view(screen, s, heard));
    }
    for d in &design.decor {
        drawing = drawing.child(decor_view(d, s));
    }
    for key in &design.keys {
        drawing = drawing.child(key_view(key, s, design.label_size(key, s), lit(key)));
    }
    drawing.opacity(if faded { 0.35 } else { 1.0 })
}

/// A key's name for people: `VolumeUp` → "Volume up", `vol_up` → "Vol up".
pub fn key_words(name: &str) -> String {
    let mut out = String::new();
    let mut prev_lower = false;
    for c in name.chars() {
        if c == '_' {
            out.push(' ');
            prev_lower = false;
            continue;
        }
        if c.is_ascii_uppercase() && prev_lower {
            out.push(' ');
            out.extend(c.to_lowercase());
        } else {
            out.push(c);
        }
        prev_lower = c.is_ascii_lowercase() || c.is_ascii_digit();
    }
    let mut chars = out.chars();
    match chars.next() {
        Some(first) => first.to_uppercase().chain(chars).collect(),
        None => out,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn key_names_read_as_words() {
        assert_eq!(key_words("VolumeUp"), "Volume up");
        assert_eq!(key_words("vol_up"), "Vol up");
        assert_eq!(key_words("PowerOffActivity"), "Power off activity");
        assert_eq!(key_words("Number5"), "Number5");
        assert_eq!(key_words("triangle"), "Triangle");
    }
}
