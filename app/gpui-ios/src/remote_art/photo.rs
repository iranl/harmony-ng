//! Key centres use the coordinate system of each photo. The shared
//! drawings have different proportions and the PS3 key order differs too.
use super::{alpha, glow, remote_drawing, theme};
use gpui::{Div, div, img, prelude::*, px, rgb};
use hng_remotes::{Model, design::Key};

use hng_input_editor::photos::Photo;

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
        .child(img(photo.path).size_full());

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

#[cfg(test)]
mod tests {
    use super::*;
    use crate::assets::Assets;
    use gpui::AssetSource;

    #[test]
    fn companion_smart_home_photo_centres_follow_the_columns() {
        let photo = Photo::for_model(Model::Companion).unwrap();
        assert_eq!((photo.width, photo.height), (160, 508));
        for centre in [
            ("Ha1", 42, 113),
            ("Ha2", 42, 134),
            ("Ha3", 118, 113),
            ("Ha4", 118, 134),
            ("RockerUp", 80, 113),
            ("RockerDown", 80, 134),
        ] {
            assert!(photo.keys.contains(&centre), "{centre:?}");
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
            let bytes = Assets.load(photo.path).unwrap().unwrap();
            assert!(bytes.starts_with(b"\x89PNG\r\n\x1a\n"));
            // PNG IHDR size. A higher-resolution export must keep the key map's aspect ratio.
            let width = u32::from_be_bytes(bytes[16..20].try_into().unwrap());
            let height = u32::from_be_bytes(bytes[20..24].try_into().unwrap());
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
