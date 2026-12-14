//! Key centres use the coordinate system of each photo. The shared
//! drawings have different proportions and the PS3 key order differs too.
use super::{alpha, glow, remote_drawing, theme};
use gpui::{div, img, prelude::*, px, rgb, Div, ImageFormat, RenderImage};
use hng_core::hub::remotes::{design::Key, Model};
use std::sync::{Arc, LazyLock};

// The iOS artwork and key centres are paired at 69616092. Image IDs stay
// stable between live key events so GPUI can reuse its decoded textures.
macro_rules! product {
    ($name:literal) => {{
        static IMAGE: LazyLock<Arc<RenderImage>> = LazyLock::new(|| {
            let bytes = include_bytes!(concat!(env!("REMOTE_PHOTO_DIR"), "/", $name));
            crate::bundled_image(ImageFormat::Png, bytes)
        });
        &*IMAGE
    }};
}

struct Photo {
    image: &'static Arc<RenderImage>,
    width: u16,
    height: u16,
    keys: &'static [(&'static str, u16, u16)],
}

impl Photo {
    fn for_model(model: Model) -> Option<Self> {
        use Model::*;
        let (image, width, height, keys) = match model {
            Elite | Pro2400 => (product!("harmony-elite.png"), 160, 515, ELITE),
            Harmony950 => (product!("harmony-950.png"), 160, 515, ELITE),
            Ultimate | UltimateOne => (product!("harmony-ultimate.png"), 152, 503, ULTIMATE),
            UltimateHome => (
                product!("harmony-ultimate-home.png"),
                160,
                515,
                ULTIMATE_HOME,
            ),
            Touch => (product!("harmony-touch.png"), 154, 512, TOUCH),
            Companion => (product!("harmony-companion.png"), 160, 508, COMPANION),
            SmartControl => (
                product!("harmony-smart-control.png"),
                250,
                756,
                SMART_CONTROL,
            ),
            Ps3 => (
                product!("ps3-bd.png"),
                crate::input_art::WIDTH,
                crate::input_art::HEIGHT,
                PS3,
            ),
            Bluetooth | Unknown | SmartKeyboard => return None,
        };
        Some(Self {
            image,
            width,
            height,
            keys,
        })
    }
}

pub fn remote_image(
    model: Model,
    height: f32,
    lit: impl Fn(&Key) -> bool,
    heard: f32,
    faded: bool,
) -> Div {
    let design = model.design();
    let Some(photo) = Photo::for_model(model) else {
        return remote_drawing(design, height, lit, heard, faded);
    };
    let scale = height / f32::from(photo.height);
    let width = scale * f32::from(photo.width);
    let accent = theme::primary();
    let mut view = div()
        .relative()
        .flex_none()
        .w(px(width))
        .h(px(height))
        .rounded(px(width * 0.32))
        .shadow(if heard > 0. {
            glow(accent, 0.50 * heard, 26., 1.)
        } else {
            glow(rgb(0x060b12), 0.55, 18., -2.)
        })
        .child(img(photo.image.clone()).size_full());

    // Resolve aliases (for example VolUp and VolumeUp) through the shared design.
    for key in design.keys.iter().filter(|k| lit(k)) {
        let Some(&(_, x, y)) = photo.keys.iter().find(|(name, _, _)| *name == key.names[0]) else {
            continue;
        };
        let diameter = (height * 0.055).clamp(10., 14.);
        view = view.child(
            div()
                .absolute()
                .left(px(f32::from(x) * scale - diameter / 2.))
                .top(px(f32::from(y) * scale - diameter / 2.))
                .size(px(diameter))
                .rounded_full()
                .border_2()
                .border_color(accent)
                .bg(alpha(accent, 0.30))
                .shadow(glow(accent, 0.9, 8., 1.)),
        );
    }
    view.opacity(if faded { 0.35 } else { 1. })
}

#[rustfmt::skip]
const ELITE: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 43, 26),
    ("Rewind", 42, 244), ("Play", 79, 244), ("FastForward", 116, 244),
    ("Record", 42, 264), ("Pause", 79, 264), ("Stop", 116, 264),
    ("Exit", 48, 284), ("Menu", 110, 284),
    ("VolumeUp", 33, 310), ("DirectionUp", 79, 303), ("ChannelUp", 125, 310),
    ("DirectionLeft", 56, 326), ("Select", 79, 326), ("DirectionRight", 102, 326),
    ("VolumeDown", 33, 341), ("DirectionDown", 79, 348), ("ChannelDown", 125, 341),
    ("VolumeMute", 46, 366), ("Back", 112, 366),
    ("Dvr", 42, 389), ("Guide", 79, 389), ("Info", 116, 389),
    ("Red", 35, 411), ("Green", 64, 411), ("Yellow", 94, 411), ("Blue", 123, 411),
    ("Ha1", 43, 429), ("RockerUp", 79, 429), ("Ha2", 116, 429),
    ("Ha3", 43, 450), ("RockerDown", 79, 450), ("Ha4", 116, 450),
];

#[rustfmt::skip]
const ULTIMATE: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 38, 46),
    ("Rewind", 39, 68), ("Play", 76, 68), ("FastForward", 113, 68),
    ("Record", 39, 88), ("Pause", 76, 88), ("Stop", 113, 88),
    ("Exit", 44, 296), ("Menu", 108, 296),
    ("VolumeUp", 29, 322), ("DirectionUp", 76, 314), ("ChannelUp", 123, 322),
    ("DirectionLeft", 53, 338), ("Select", 76, 338), ("DirectionRight", 99, 338),
    ("VolumeDown", 29, 352), ("DirectionDown", 76, 361), ("ChannelDown", 123, 352),
    ("VolumeMute", 44, 378), ("Back", 108, 378),
    ("Dvr", 39, 404), ("Guide", 76, 404), ("Info", 113, 404),
    ("Red", 32, 427), ("Green", 62, 427), ("Yellow", 92, 427), ("Blue", 122, 427),
];

#[rustfmt::skip]
const ULTIMATE_HOME: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 43, 52),
    ("Rewind", 42, 74), ("Play", 80, 74), ("FastForward", 118, 74),
    ("Record", 42, 95), ("Pause", 80, 95), ("Stop", 118, 95),
    ("Exit", 48, 308), ("Menu", 112, 308),
    ("VolumeUp", 32, 333), ("DirectionUp", 80, 326), ("ChannelUp", 128, 333),
    ("DirectionLeft", 56, 350), ("Select", 80, 350), ("DirectionRight", 104, 350),
    ("VolumeDown", 32, 365), ("DirectionDown", 80, 373), ("ChannelDown", 128, 365),
    ("VolumeMute", 46, 391), ("Back", 114, 391),
    ("Dvr", 42, 417), ("Guide", 80, 417), ("Info", 118, 417),
    ("Red", 34, 439), ("Green", 65, 439), ("Yellow", 95, 439), ("Blue", 126, 439),
];

#[rustfmt::skip]
const TOUCH: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 39, 47),
    ("Rewind", 39, 69), ("Play", 77, 69), ("FastForward", 114, 69),
    ("Record", 39, 90), ("Pause", 77, 90), ("Stop", 114, 90),
    ("Exit", 45, 302), ("Menu", 109, 302),
    ("VolumeUp", 30, 329), ("DirectionUp", 77, 320), ("ChannelUp", 124, 329),
    ("DirectionLeft", 53, 344), ("Select", 77, 344), ("DirectionRight", 101, 344),
    ("VolumeDown", 30, 359), ("DirectionDown", 77, 368), ("ChannelDown", 124, 359),
    ("VolumeMute", 43, 386), ("Back", 110, 386),
    ("Dvr", 39, 411), ("Guide", 77, 411), ("Info", 114, 411),
    ("Red", 32, 435), ("Green", 62, 435), ("Yellow", 92, 435), ("Blue", 123, 435),
];

#[rustfmt::skip]
const COMPANION: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 42, 66),
    ("MusicActivity", 42, 88), ("WatchTVActivity", 80, 88), ("MovieActivity", 118, 88),
    ("Ha1", 42, 113), ("RockerUp", 80, 113), ("Ha3", 118, 113),
    ("Ha2", 42, 134), ("RockerDown", 80, 134), ("Ha4", 118, 134),
    ("Red", 34, 158), ("Green", 65, 158), ("Yellow", 95, 158), ("Blue", 126, 158),
    ("Dvr", 42, 181), ("Guide", 80, 181), ("Info", 118, 181),
    ("Exit", 44, 207), ("Menu", 116, 207),
    ("VolumeUp", 31, 233), ("DirectionUp", 80, 225), ("ChannelUp", 129, 233),
    ("DirectionLeft", 55, 249), ("Select", 80, 249), ("DirectionRight", 105, 249),
    ("VolumeDown", 31, 264), ("DirectionDown", 80, 273), ("ChannelDown", 129, 264),
    ("VolumeMute", 46, 291), ("Back", 114, 291),
    ("Rewind", 41, 317), ("Play", 80, 317), ("FastForward", 119, 317),
    ("Record", 41, 339), ("Pause", 80, 339), ("Stop", 119, 339),
    ("Number1", 41, 362), ("Number2", 80, 362), ("Number3", 119, 362),
    ("Number4", 41, 379), ("Number5", 80, 379), ("Number6", 119, 379),
    ("Number7", 41, 395), ("Number8", 80, 395), ("Number9", 119, 395),
    ("NumberPlus", 41, 412), ("Number0", 80, 412), ("NumberEnter", 119, 412),
];

#[rustfmt::skip]
const SMART_CONTROL: &[(&str, u16, u16)] = &[
    ("PowerOffActivity", 57, 113),
    ("MusicActivity", 57, 150), ("WatchTVActivity", 119, 150), ("MovieActivity", 182, 150),
    ("Rewind", 58, 194), ("Play", 120, 194), ("FastForward", 183, 194),
    ("Record", 58, 228), ("Pause", 120, 228), ("Stop", 183, 228),
    ("Red", 47, 264), ("Green", 96, 264), ("Yellow", 146, 264), ("Blue", 195, 264),
    ("Dvr", 58, 304), ("Guide", 120, 304), ("Info", 183, 304),
    ("Exit", 61, 346), ("Menu", 181, 346),
    ("VolumeUp", 40, 384), ("DirectionUp", 123, 373), ("ChannelUp", 207, 384),
    ("DirectionLeft", 83, 414), ("Select", 123, 414), ("DirectionRight", 163, 414),
    ("VolumeDown", 40, 441), ("DirectionDown", 123, 453), ("ChannelDown", 207, 441),
    ("VolumeMute", 70, 481), ("Back", 182, 481),
    ("Number1", 59, 518), ("Number2", 126, 518), ("Number3", 193, 518),
    ("Number4", 59, 544), ("Number5", 126, 544), ("Number6", 193, 544),
    ("Number7", 59, 569), ("Number8", 126, 569), ("Number9", 193, 569),
    ("NumberPlus", 59, 595), ("Number0", 126, 595), ("NumberEnter", 193, 595),
];

use crate::input_art::PS3;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn photo_markers_are_distinct_and_exclude_touch_controls() {
        use hng_core::hub::remotes::design::DecorKind;
        for model in Model::ALL {
            let Some(photo) = Photo::for_model(model) else {
                continue;
            };
            let mut centres = std::collections::HashSet::new();
            for &(name, x, y) in photo.keys {
                assert!(centres.insert((x, y)), "{model:?} {name}");
            }
            let design = model.design();
            for touch in design
                .decor
                .iter()
                .filter(|d| d.kind == DecorKind::TouchKey)
            {
                assert!(
                    design
                        .keys
                        .iter()
                        .flat_map(|k| k.names.iter())
                        .all(|name| !name.eq_ignore_ascii_case(touch.caption)),
                    "{model:?} {}",
                    touch.caption
                );
            }
        }
    }

    #[test]
    fn companion_smart_home_photo_centres_follow_the_columns() {
        let photo = Photo::for_model(Model::Companion).unwrap();
        assert_eq!((photo.width, photo.height), (160, 508));
        let design = Model::Companion.design();
        for (name, x, y) in [
            ("Ha1", 42, 113),
            ("Ha2", 42, 134),
            ("Ha3", 118, 113),
            ("Ha4", 118, 134),
            ("RockerUp", 80, 113),
            ("RockerDown", 80, 134),
        ] {
            let raw = design.key_for(name).unwrap().names[0];
            let centres: Vec<_> = photo
                .keys
                .iter()
                .filter(|k| k.0 == raw)
                .map(|k| (k.1, k.2))
                .collect();
            assert_eq!(centres, [(x, y)], "{name}");
        }
    }

    #[test]
    fn every_identified_handset_has_a_bundled_photo_and_all_its_keys() {
        for model in Model::ALL {
            let Some(photo) = Photo::for_model(model) else {
                assert!(matches!(
                    model,
                    Model::Bluetooth | Model::Unknown | Model::SmartKeyboard
                ));
                continue;
            };
            // Decode the PNG as Setup does and check the hotspot coordinate system.
            let size = photo.image.size(0);
            let width = size.width.0 as u32;
            let height = size.height.0 as u32;
            assert!(width > 0 && height > 0);
            assert_eq!(
                width * u32::from(photo.height),
                height * u32::from(photo.width),
                "{model:?}"
            );
            let design = model.design();
            assert_eq!(photo.keys.len(), design.keys.len(), "{model:?}");
            for key in &design.keys {
                let name = key.names[0];
                assert!(
                    photo
                        .keys
                        .iter()
                        .any(|&(n, x, y)| name == n && x < photo.width && y < photo.height),
                    "{model:?} {name}"
                );
            }
        }
    }
}
