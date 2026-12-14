//! Original offline illustrations. Only these fixed, built-in vectors ever reach
//! the SVG parser. No catalog image URLs, files or markup are accepted here.
use gpui::{
    div, img, prelude::*, px, Div, Image, ImageFormat, ObjectFit, RenderImage, StyledImage,
    SvgRenderer,
};
use std::{cell::RefCell, collections::HashMap, sync::Arc};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Art {
    Hub,
    Streamer,
    Remote,
    Television,
    Stick,
    Gamepad,
    Lamp,
    Keypad,
    Projector,
    Wake,
    Generic,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Icon {
    Grid,
    Rows,
    Search,
    Clear,
    Device,
    Remote,
    Right,
    Left,
    Storage,
    Memory,
    Check,
    Info,
    Warning,
    Down,
    Up,
    Layers,
    Power,
    Clock,
    Download,
    Endpoints,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
enum Key {
    Object(Art),
    Stage(Art),
    Mark(Icon, u32),
}

thread_local! {
    static CACHE: RefCell<HashMap<Key, Arc<RenderImage>>> = RefCell::new(HashMap::new());
}

fn cached(key: Key, make: impl FnOnce() -> Vec<u8>) -> Arc<RenderImage> {
    CACHE.with(|images| {
        images
            .borrow_mut()
            .entry(key)
            .or_insert_with(|| {
                Image::from_bytes(ImageFormat::Svg, make())
                    .to_image_data(SvgRenderer::new(Arc::new(())))
                    .expect("embedded library illustration")
            })
            .clone()
    })
}

impl Art {
    /// Artwork is cosmetic. A familiar ID is never a statement about trust,
    /// compatibility, kind, support, priority or the package to install.
    pub fn for_id(id: &str) -> Self {
        match id {
            "apple-tv" => Self::Streamer,
            "ps3-bd-remote" => Self::Remote,
            "lg-webos" | "android-tv" | "samsung-tv" | "sony-bravia" => Self::Television,
            "roku-ecp" => Self::Stick,
            "ps5-remote" | "ps5-wake" | "switch2-wake" => Self::Gamepad,
            "desk-lamp" => Self::Lamp,
            "studio-keypad" => Self::Keypad,
            "screen" => Self::Projector,
            "wol" => Self::Wake,
            _ => Self::Generic,
        }
    }

    fn palette(self) -> (&'static str, &'static str, &'static str) {
        match self {
            Self::Streamer | Self::Hub => ("101f38", "1d456d", "72d4ff"),
            Self::Remote => ("211a3b", "493377", "ba98ff"),
            Self::Television => ("082733", "0f4e56", "4cd8c4"),
            Self::Stick => ("2a1636", "643669", "e695ef"),
            Self::Gamepad => ("17224d", "304b91", "87baff"),
            Self::Lamp => ("361e22", "80412c", "ffb652"),
            Self::Keypad => ("1d204a", "4a498f", "b8bbff"),
            Self::Projector => ("361b34", "673349", "ff8a93"),
            Self::Generic | Self::Wake => ("152839", "295369", "73d3ef"),
        }
    }

    fn backdrop(self) -> Arc<RenderImage> {
        cached(Key::Stage(self), || {
            let (edge, mid, light) = self.palette();
            format!(r##"<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 360 140">
<defs>
<linearGradient id="field" x1="0" y1=".9" x2="1" y2=".12"><stop stop-color="#{edge}"/><stop offset=".64" stop-color="#{mid}"/><stop offset="1" stop-color="#{edge}"/></linearGradient>
<radialGradient id="spot"><stop stop-color="#{light}" stop-opacity=".72"/><stop offset="1" stop-color="#{light}" stop-opacity="0"/></radialGradient>
<linearGradient id="floor" x2="0" y2="1"><stop stop-color="#0b0e1c" stop-opacity="0"/><stop offset="1" stop-color="#080d19" stop-opacity=".63"/></linearGradient>
</defs>
<rect width="360" height="140" fill="url(#field)"/>
<ellipse cx="189" cy="87" rx="142" ry="108" fill="url(#spot)"/>
<g fill="none" stroke="#{light}" stroke-opacity=".14" stroke-width=".75" transform="rotate(-18 180 92)">
<ellipse cx="175" cy="102" rx="160" ry="56"/><ellipse cx="175" cy="102" rx="182" ry="66"/><ellipse cx="175" cy="102" rx="208" ry="78"/>
</g>
<rect width="360" height="64" y="76" fill="url(#floor)"/>
<ellipse cx="182" cy="118" rx="108" ry="17" fill="url(#spot)" opacity=".6"/>
</svg>"##).into_bytes()
        })
    }

    fn object(self) -> Arc<RenderImage> {
        cached(Key::Object(self), || {
            let source = match self {
                Self::Hub => include_str!("art/hub.svg"),
                Self::Streamer => include_str!("art/streamer.svg"),
                Self::Remote => include_str!("art/remote.svg"),
                Self::Television => include_str!("art/television.svg"),
                Self::Stick => include_str!("art/stick.svg"),
                Self::Gamepad => include_str!("art/gamepad.svg"),
                Self::Lamp => include_str!("art/lamp.svg"),
                Self::Keypad => include_str!("art/keypad.svg"),
                Self::Projector => include_str!("art/projector.svg"),
                Self::Wake => include_str!("art/wake.svg"),
                Self::Generic => include_str!("art/package.svg"),
            };
            source.as_bytes().to_vec()
        })
    }

    pub fn illustration(self, height: f32) -> impl IntoElement {
        img(self.object())
            .object_fit(ObjectFit::Contain)
            .flex_none()
            .w(px(height * 240. / 132.))
            .h(px(height))
    }

    pub fn hero(self, height: f32) -> Div {
        div()
            .relative()
            .w_full()
            .h(px(height))
            .flex_none()
            .overflow_hidden()
            .child(
                img(self.backdrop())
                    .rounded_t(px(14.))
                    .absolute()
                    .inset_0()
                    .size_full()
                    .object_fit(ObjectFit::Fill),
            )
            .child(
                img(self.object())
                    .absolute()
                    .inset_0()
                    .size_full()
                    .object_fit(ObjectFit::Contain),
            )
    }
}

pub fn icon(symbol: Icon, color: u32, size: f32) -> impl IntoElement {
    let svg = cached(Key::Mark(symbol, color), || {
        use Icon::*;
        let path = match symbol {
            Grid => "M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z",
            Rows => "M3 5h2m4 0h12M3 12h2m4 0h12M3 19h2m4 0h12",
            Search => "M17.5 10.25a7.25 7.25 0 1 1-14.5 0a7.25 7.25 0 1 1 14.5 0ZM16 16l5 5",
            Clear => "M6 6l12 12M6 18 18 6",
            Device => "M4 4h16q2 0 2 2v10q0 2-2 2H4q-2 0-2-2V6q0-2 2-2ZM8 21h8",
            Remote => "M11 2h2q4 0 4 4v12q0 4-4 4h-2q-4 0-4-4V6q0-4 4-4ZM14 8a2 2 0 1 1-4 0 2 2 0 1 1 4 0Zm-4 6h.1m3.8 0h.1M10 17h.1m3.8 0h.1",
            Right => "M9 5l7 7-7 7",
            Left => "M20 12H4m7-7-7 7 7 7",
            Storage => "M3 14l3-9h12l3 9v5H3Zm0 0h18m-15 2.5h1",
            Memory => "M5 5h14v14H5zM9 9h6v6H9zM9 2v3m6-3v3M2 9h3m-3 6h3M9 19v3m6-3v3m4-7h3m-3-6h3",
            Check => "M4 12l5 5L20 6",
            Info => "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0Zm-10-4v.25M12 11v5",
            Warning => "M12 3 1.5 21h21L12 3Zm0 7v4m0 3v.2",
            Down => "M5 9l7 7 7-7",
            Up => "M5 15l7-7 7 7",
            Layers => "M2 7l10-5 10 5-10 5ZM2 12l10 5 10-5M2 17l10 5 10-5",
            Power => "M12 2v10M6 5a9 9 0 1 0 12 0",
            Clock => "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0ZM12 6v6l4 2",
            Download => "M12 3v12m-5-5 5 5 5-5M3 16v5h18v-5",
            Endpoints => "M10 3h4v4h-4zM3 17h5v4H3zM16 17h5v4h-5zM12 7v5H5.5v5m6.5-5h6.5v5",
        };
        format!(r##"<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40" viewBox="0 0 24 24"><path d="{path}" fill="none" stroke="#{color:06x}" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"/></svg>"##).into_bytes()
    });
    img(svg).size(px(size)).flex_none()
}
