//! UI shared by the two native desktop executables.
use gpui::{Image, ImageFormat};
use std::sync::Arc;

pub mod account_form;
#[cfg(target_os = "linux")]
mod linux_vault;
pub mod equipment;
#[path = "companion/icons.rs"]
pub mod icons;
pub mod remote_art;
pub mod text_field;
pub mod theme;

// An inactive wizard window may not receive another frame after an async
// image load. Decode the small embedded assets once, before their first paint.
pub fn bundled_image(format: ImageFormat, bytes: &[u8]) -> Arc<gpui::RenderImage> {
    Image::from_bytes(format, bytes.to_vec())
        .to_image_data(gpui::SvgRenderer::new(Arc::new(())))
        .expect("invalid bundled artwork")
}

pub mod input_art {
    include!(concat!(env!("OUT_DIR"), "/input_art.rs"));
    pub fn thumbnail(height: f32) -> gpui::Div {
        use gpui::{div, img, prelude::*, px};
        div()
            .flex_none()
            .w(px(height * f32::from(WIDTH) / f32::from(HEIGHT)))
            .h(px(height))
            .child(img(image()).size_full())
    }
    pub fn image() -> std::sync::Arc<gpui::RenderImage> {
        static PHOTO: std::sync::LazyLock<std::sync::Arc<gpui::RenderImage>> =
            std::sync::LazyLock::new(|| {
                crate::bundled_image(
                    gpui::ImageFormat::Png,
                    include_bytes!(env!("PS3_INPUT_IMAGE")),
                )
            });
        PHOTO.clone()
    }
}
pub mod demo_home;
pub mod map_error;
#[path = "companion/mapper.rs"]
pub mod mapper;
#[path = "companion/model.rs"]
pub mod model;
