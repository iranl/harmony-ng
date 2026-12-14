//! Colours from the Svelte app's dark theme (`app/ui/src/lib/design/tokens.css`,
//! docs/UI_DESIGN.md 3.1), so the two apps look alike.

use gpui::{Hsla, rgb, rgba};

pub fn canvas() -> Hsla {
    rgb(0x0a0e17).into()
}
pub fn nav() -> Hsla {
    rgb(0x0f1522).into()
}
pub fn card() -> Hsla {
    rgb(0x161f2e).into()
}
pub fn key() -> Hsla {
    rgb(0x1c2739).into()
}
pub fn key_raised() -> Hsla {
    rgb(0x26344d).into()
}
pub fn border() -> Hsla {
    rgb(0x243045).into()
}
pub fn field() -> Hsla {
    rgb(0x0f1522).into()
}
pub fn text() -> Hsla {
    rgb(0xf1f5f9).into()
}
pub fn muted() -> Hsla {
    rgb(0x9ca3af).into()
}
pub fn accent() -> Hsla {
    rgb(0x38bdf8).into()
}
pub fn on_accent() -> Hsla {
    rgb(0x04263a).into()
}
pub fn accent_container() -> Hsla {
    rgb(0x0c4a6e).into()
}
pub fn on_accent_container() -> Hsla {
    rgb(0xcfeafc).into()
}
pub fn live() -> Hsla {
    rgb(0x34d399).into()
}
pub fn error() -> Hsla {
    rgb(0xfda4af).into()
}
pub fn power() -> Hsla {
    rgb(0x4c1420).into()
}
pub fn on_power() -> Hsla {
    rgb(0xfda4af).into()
}
pub fn selection() -> Hsla {
    rgba(0x38bdf855).into()
}
pub fn outline() -> Hsla {
    rgb(0x64748b).into()
}
pub fn warning() -> Hsla {
    rgb(0xfbbf24).into()
}
pub fn inverse() -> Hsla {
    rgb(0xe2e8f0).into()
}
pub fn on_inverse() -> Hsla {
    rgb(0x0f172a).into()
}
/// Actions on the inverse surface (the snackbar's Copy): the accent dark enough to read on it.
pub fn accent_on_inverse() -> Hsla {
    gpui::rgb(0x0369a1).into()
}

pub fn scrim() -> Hsla {
    rgba(0x000000a0).into()
}
/// The colour keys, in remote order: red, green, yellow, blue.
pub fn colour_keys() -> [Hsla; 4] {
    [
        rgb(0xef4444).into(),
        rgb(0x22c55e).into(),
        rgb(0xeab308).into(),
        rgb(0x3b82f6).into(),
    ]
}

/// Type sizes (docs/UI_DESIGN.md 4).
pub mod size {
    pub const SCREEN_TITLE: f32 = 28.;
    pub const REMOTE_TITLE: f32 = 24.;
    pub const SHEET_TITLE: f32 = 20.;
    pub const ROW: f32 = 16.;
    pub const BODY: f32 = 15.;
    pub const SECTION: f32 = 14.;
    pub const SUBTITLE: f32 = 13.;
    pub const CAPTION: f32 = 12.;
    pub const OVERLINE: f32 = 11.;
}
