//! Small embedded line icons. Decode once per glyph and colour, never per frame.
use gpui::{img, prelude::*, px, ImageFormat, RenderImage};
use crate::bundled_image;
use std::{
    cell::RefCell,
    collections::HashMap,
    sync::{Arc, LazyLock},
};

pub const LIGHT: u32 = 0xe2edf9;
pub const MUTED: u32 = 0x94a8c3;
pub const BLUE: u32 = 0x4dc6ff;
pub const DARK: u32 = 0x05273c;
pub const GREEN: u32 = 0x49d9ab;
pub const RED: u32 = 0xff97ab;

pub fn activity_icon(title: &str) -> &'static str {
    let title = title.to_lowercase();
    if ["music", "listen", "spotify", "radio", "audio"]
        .iter()
        .any(|s| title.contains(s))
    {
        "music"
    } else if ["game", "playstation", "xbox", "switch", "console"]
        .iter()
        .any(|s| title.contains(s))
    {
        "games"
    } else if ["movie", "film", "cinema", "netflix", "theater"]
        .iter()
        .any(|s| title.contains(s))
    {
        "movie"
    } else {
        "tv"
    }
}
pub fn device_icon(kind: &str) -> &'static str {
    let kind = kind.to_lowercase();
    if ["receiver", "audio", "soundbar", "amplifier"]
        .iter()
        .any(|s| kind.contains(s))
    {
        "audio"
    } else if kind.contains("console") || kind.contains("game") {
        "games"
    } else if kind == "tv" || kind.contains("television") {
        "tv"
    } else {
        "box"
    }
}
fn shape(name: &str) -> &'static str {
    match name {
        "tv"=>"M4 4H20Q22 4 22 6V16Q22 18 20 18H4Q2 18 2 16V6Q2 4 4 4ZM8 21H16",
        "movie"=>"M2 9H22V19Q22 21 20 21H4Q2 21 2 19ZM2 9L1.5 5L20 2L21 6ZM6 4.5L9 7.5M13 3.5L16 6.5",
        "audio"=>"M7 2H17Q19 2 19 4V20Q19 22 17 22H7Q5 22 5 20V4Q5 2 7 2ZM13 6A1 1 0 1 1 11 6A1 1 0 1 1 13 6ZM16 14A4 4 0 1 1 8 14A4 4 0 1 1 16 14Z",
        "box"=>"M3 9L6 5H18L21 9V17Q21 19 19 19H5Q3 19 3 17ZM3 10H21M7 15H9M17 15H17.1",
        "music"=>"M9 17V5L20 3V15M9 17A3.5 3 0 1 1 2 17A3.5 3 0 1 1 9 17M20 15A3.5 3 0 1 1 13 15A3.5 3 0 1 1 20 15M9 9L20 7",
        "games"=>"M8 6H16C20 6 22 12 22 17Q22 22 16 16H8Q2 22 2 17C2 12 4 6 8 6ZM7 9V13M5 11H9M15 12H15.2M18 10H18.2",
        "remote"=>"M9 2H15Q18 2 18 5V19Q18 22 15 22H9Q6 22 6 19V5Q6 2 9 2ZM14 9A2 2 0 1 1 10 9A2 2 0 1 1 14 9M10 15H10.1M14 15H14.1M10 18H10.1M14 18H14.1",
        "power"=>"M12 2V11M6.5 5.3A9 9 0 1 0 17.5 5.3",
        "refresh"=>"M21 4V10H15M3 20V14H9M21 10A9 9 0 0 0 4.5 7M3 14A9 9 0 0 0 19.5 17",
        "edit"=>"M4 16L16.5 3.5Q18 2 19.5 3.5L21 5Q22 6 20.5 7.5L8 20L3 21ZM14 6L18 10M13 21H21",
        "switch"=>"M3 7H21M16 2L21 7L16 12M21 17H3M8 12L3 17L8 22",
        "hub"=>"M3 17Q3 15 6 11H18Q21 15 21 17V19Q21 21 19 21H5Q3 21 3 19ZM9 17H15M6 5Q12 0 18 5M9 8Q12 5 15 8",
        "check"=>"M4 12L9 17L20 6","close"=>"M6 6L18 18M18 6L6 18",
        "Home"=>"M3 11L12 3L21 11M5 9V21H10V14H14V21H19V9",
        "Menu"=>"M4 6H20M4 12H20M4 18H20",
        "Back"=>"M9 5L3 11L9 17M4 11H14Q21 11 21 18",
        "Exit"=>"M11 3H4V21H11M9 12H21M16 7L21 12L16 17",
        "VolumeMute"=>"M3 9H7L12 5V19L7 15H3ZM16 9L22 15M22 9L16 15",
        "DirectionUp"=>"M5 15L12 8L19 15","DirectionDown"=>"M5 9L12 16L19 9",
        "DirectionLeft"=>"M15 5L8 12L15 19","DirectionRight"=>"M9 5L16 12L9 19",
        "VolumeUp"|"ChannelUp"|"plus"=>"M5 12H19M12 5V19",
        "VolumeDown"|"ChannelDown"|"minus"=>"M5 12H19",
        "Play"=>"M6 4L20 12L6 20Z","Pause"=>"M8 5V19M16 5V19",
        "PlayPause"=>"M4 5L13 12L4 19ZM16 6V18M20 6V18",
        "Stop"=>"M5 5H19V19H5Z","SkipForward"=>"M4 5L16 12L4 19ZM20 5V19",
        "SkipBack"=>"M20 5L8 12L20 19ZM4 5V19",
        "FastForward"=>"M3 5L12 12L3 19ZM12 5L21 12L12 19Z",
        "Rewind"=>"M21 5L12 12L21 19ZM12 5L3 12L12 19Z",
        "Info"=>"M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12M12 11V17M12 7V7.1",
        "Guide"=>"M4 4H20V20H4ZM8 4V20M4 9H20M4 14H20",
        "clock"=>"M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12M12 7V12L16 14",
        _=>"M12 11V13",
    }
}
type Cache = HashMap<(&'static str, u32), Arc<RenderImage>>;
thread_local! {static CACHE:RefCell<Cache>=RefCell::new(HashMap::new());}
pub fn glyph(name: &'static str, color: u32, size: f32) -> impl IntoElement {
    let handle=CACHE.with(|c|c.borrow_mut().entry((name,color)).or_insert_with(||{
        let fill=if matches!(name,"Play"|"Stop"|"Rewind"|"FastForward"|"SkipBack"|"SkipForward"){format!("#{color:06x}")}else{"none".into()};
        let weight=if name=="Pause"{3.5}else{1.85};
        let svg=format!(r##"<svg xmlns="http://www.w3.org/2000/svg" width="72" height="72" viewBox="0 0 24 24"><path d="{}" fill="{fill}" stroke="#{color:06x}" stroke-width="{weight}" stroke-linecap="round" stroke-linejoin="round"/></svg>"##,shape(name));
        bundled_image(ImageFormat::Svg,svg.as_bytes())
    }).clone());
    img(handle).size(px(size)).flex_none()
}

pub fn hub_art() -> impl IntoElement {
    static HUB: LazyLock<Arc<RenderImage>> =
        LazyLock::new(|| bundled_image(ImageFormat::Svg, include_bytes!("../../assets/hub.svg")));
    img(HUB.clone()).w(px(210.)).h(px(130.)).flex_none()
}
