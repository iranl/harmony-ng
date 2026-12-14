//! The colour and shape tokens of `docs/UI_DESIGN.md` (sections 3 to 5), dark theme.
//!
//! Surfaces are told apart by tone, not shadow; one radius per kind of surface.
//! The whole table is here, whether or not a screen uses each token yet.
#![allow(dead_code)]

use gpui::{rgb, Rgba};

pub fn canvas() -> Rgba {
    rgb(0x0a0e17)
}
pub fn nav() -> Rgba {
    rgb(0x0f1522)
}
pub fn card() -> Rgba {
    rgb(0x161f2e)
}
pub fn key() -> Rgba {
    rgb(0x1c2739)
}
pub fn key_raised() -> Rgba {
    rgb(0x26344d)
}
pub fn divider() -> Rgba {
    rgb(0x243045)
}
pub fn text() -> Rgba {
    rgb(0xf1f5f9)
}
pub fn text_variant() -> Rgba {
    rgb(0x9ca3af)
}
pub fn primary() -> Rgba {
    rgb(0x38bdf8)
}
pub fn on_primary() -> Rgba {
    rgb(0x04263a)
}
pub fn primary_container() -> Rgba {
    rgb(0x0c4a6e)
}
pub fn on_primary_container() -> Rgba {
    rgb(0xcfeafc)
}
pub fn running() -> Rgba {
    rgb(0x10283d)
}
pub fn live() -> Rgba {
    rgb(0x34d399)
}
pub fn warning() -> Rgba {
    rgb(0xfbbf24)
}
pub fn error() -> Rgba {
    rgb(0xfda4af)
}
pub fn power_container() -> Rgba {
    rgb(0x4c1420)
}

/// Radii (section 5).
pub const RADIUS_FIELD: f32 = 8.0;
pub const RADIUS_SMALL_CARD: f32 = 14.0;
pub const RADIUS_CARD: f32 = 20.0;
