//! What a chosen device's remote puts first. The device's kind comes from its type, name and
//! model (and, when those say nothing, its commands), and its commands are sorted into the groups
//! that kind leads with: a receiver's sources and sound modes, a disc player's disc menus and
//! chapters, a display's inputs, a streamer's apps. What no group takes, and no key of the keypad
//! sends, is kept for "More commands", so nothing a device can do goes missing.

use crate::hub::Device;
use crate::keypad::{keypad_sends, normalized};

/// The kinds of device whose remote is laid out for them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// An AV receiver, amplifier or soundbar: volume, sources, sound modes.
    Receiver,
    /// A Blu-ray, UHD or DVD player: transport with chapters, disc menus.
    Disc,
    /// Apple TV, Roku, Shield and the like: the D-pad and apps.
    Streamer,
    /// A TV or projector: inputs, picture, volume.
    Display,
    /// A cable or satellite box, or a DVR: channels, guide, recording.
    Tuner,
    /// A games console.
    Game,
    /// Anything else: the general remote.
    Other,
}

/// A button of a group: what it says, and the command it sends.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Choice {
    pub label: String,
    pub command: String,
}

/// A level set with − and +: bass, treble, the subwoofer, the centre channel.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Stepper {
    pub label: String,
    pub down: String,
    pub up: String,
}

/// A device's commands, sorted for its layout.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Panel {
    pub power_on: Option<String>,
    pub power_off: Option<String>,
    pub power_toggle: Option<String>,
    /// Sources (a receiver) or inputs (a display).
    pub inputs: Vec<Choice>,
    /// Sound modes (a receiver) or picture modes (a display).
    pub modes: Vec<Choice>,
    pub steppers: Vec<Stepper>,
    /// Settings switched on and off: Dynamic EQ, night mode, the dimmer, eco.
    pub options: Vec<Choice>,
    /// Disc menus and tracks: top menu, pop-up, subtitles, audio, angle, repeat.
    pub disc: Vec<Choice>,
    /// Previous and next chapter.
    pub chapters: Option<(String, String)>,
    pub eject: Option<String>,
    /// Streaming apps: Netflix, YouTube…
    pub apps: Vec<Choice>,
    /// Second and third zones.
    pub zones: Vec<Choice>,
    /// A tuner's everyday keys, though the keypad could send them: Guide, DVR, Live TV, Last.
    pub quick: Vec<Choice>,
    /// The rest that the keypad does not send.
    pub rest: Vec<Choice>,
}

/// The kind of a device.
pub fn kind(d: &Device) -> Kind {
    let text = format!("{} {} {}", d.kind, d.name, d.model).to_lowercase();
    let words: Vec<&str> = text
        .split(|c: char| !c.is_ascii_alphanumeric())
        .filter(|w| !w.is_empty())
        .collect();
    let word = |list: &[&str]| words.iter().any(|w| list.contains(w));
    let phrase = |list: &[&str]| list.iter().any(|p| text.contains(p));

    if word(&[
        "receiver",
        "reciever",
        "avr",
        "amplifier",
        "amp",
        "soundbar",
        "stereo",
        "preamp",
    ]) || phrase(&["avr-", "av receiver", "sound bar"])
    {
        return Kind::Receiver;
    }
    if word(&["bluray", "blu", "dvd", "disc", "bdp", "uhd"]) || phrase(&["blu-ray", "bd player"]) {
        return Kind::Disc;
    }
    if word(&[
        "cable",
        "satellite",
        "tivo",
        "dvr",
        "settop",
        "iptv",
        "pvr",
        "freeview",
    ]) || phrase(&["set-top", "set top"])
    {
        return Kind::Tuner;
    }
    if word(&["xbox", "playstation", "ps4", "ps5", "nintendo", "console"])
        || phrase(&["game console", "games console"])
    {
        return Kind::Game;
    }
    if word(&[
        "roku",
        "shield",
        "chromecast",
        "firetv",
        "appletv",
        "streaming",
        "streamer",
    ]) || phrase(&[
        "apple tv",
        "fire tv",
        "google tv",
        "media player",
        "android tv box",
    ]) {
        return Kind::Streamer;
    }
    if word(&[
        "tv",
        "television",
        "projector",
        "display",
        "monitor",
        "oled",
    ]) {
        return Kind::Display;
    }

    // Nothing in the name: what the device can do.
    let names: Vec<String> = d.command_names().iter().map(|n| normalized(n)).collect();
    let has = |list: &[&str]| names.iter().any(|n| list.contains(&n.as_str()));
    if has(&["eject", "openclose", "topmenu", "popupmenu", "popup"]) {
        Kind::Disc
    } else if has(&["movie", "music", "puredirect", "stereo", "soundmode"])
        && !has(&["up", "directionup", "cursorup"])
    {
        Kind::Receiver
    } else if has(&["guide"]) && has(&["1", "number1"]) {
        Kind::Tuner
    } else {
        Kind::Other
    }
}

/// A command's name in words, lower case: "InputHdmi1" → input, hdmi, 1; "Bass +" → bass, +.
fn words(raw: &str) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    let mut cur = String::new();
    let mut prev: Option<char> = None;
    for c in raw.chars() {
        let boundary = match prev {
            None => false,
            Some(p) => {
                (p.is_ascii_lowercase() && c.is_ascii_uppercase())
                    || (p.is_ascii_alphabetic() && c.is_ascii_digit())
                    || (p.is_ascii_digit() && c.is_ascii_alphabetic())
            }
        };
        if !c.is_ascii_alphanumeric() {
            if !cur.is_empty() {
                out.push(std::mem::take(&mut cur));
            }
            if c == '+' || c == '-' {
                out.push(c.to_string());
            }
        } else {
            if boundary && !cur.is_empty() {
                out.push(std::mem::take(&mut cur));
            }
            cur.push(c.to_ascii_lowercase());
        }
        prev = Some(c);
    }
    if !cur.is_empty() {
        out.push(cur);
    }
    out
}

const ACRONYMS: &[&str] = &[
    "hdmi", "av", "bd", "dvd", "cd", "tv", "usb", "cbl", "sat", "fm", "am", "aux", "dts", "eq",
    "hd", "uhd", "dsp", "osd", "pip", "ab", "hdr", "arc", "earc", "4k", "8k", "dab", "pc", "vga",
    "lfe", "imax", "dvr", "vod",
];

/// A label from words: "HDMI 1", "Media Player", "Pure Direct".
fn label(words: &[String]) -> String {
    let joined: String = words.concat();
    let special = match joined.as_str() {
        "cblsat" => Some("CBL/SAT"),
        "mediaplayer" => Some("Media Player"),
        "tvaudio" => Some("TV Audio"),
        "puredirect" => Some("Pure Direct"),
        "multich" | "multichannel" | "mchstereo" => Some("Multi Ch Stereo"),
        "neuralx" => Some("Neural:X"),
        "dtsx" => Some("DTS:X"),
        "allzonestereo" => Some("All Zone Stereo"),
        "bluray" => Some("Blu-ray"),
        "youtube" => Some("YouTube"),
        "primevideo" => Some("Prime Video"),
        "disneyplus" => Some("Disney+"),
        "bt" => Some("Bluetooth"),
        "heos" => Some("HEOS"),
        "popup" | "popupmenu" => Some("Pop-up menu"),
        "topmenu" => Some("Top menu"),
        "dynamiceq" | "dyneq" => Some("Dynamic EQ"),
        "dynamicvolume" | "dynvol" => Some("Dynamic Volume"),
        "cinemaeq" => Some("Cinema EQ"),
        "sub" | "subwoofer" | "swlevel" | "subwooferlevel" | "sublevel" => Some("Subwoofer"),
        "center" | "centre" | "centerlevel" | "centrelevel" => Some("Centre"),
        _ => None,
    };
    if let Some(s) = special {
        return s.to_string();
    }
    words
        .iter()
        .filter(|w| *w != "+" && *w != "-")
        .map(|w| {
            if ACRONYMS.contains(&w.as_str()) {
                w.to_uppercase()
            } else {
                let mut c = w.chars();
                match c.next() {
                    Some(f) => f.to_uppercase().collect::<String>() + c.as_str(),
                    None => String::new(),
                }
            }
        })
        .collect::<Vec<_>>()
        .join(" ")
}

/// Words with a leading prefix (one of `prefixes`, a word or two long) taken off.
fn strip<'a>(words: &'a [String], prefixes: &[&[&str]]) -> &'a [String] {
    for p in prefixes {
        if words.len() > p.len() && words.iter().zip(p.iter()).all(|(w, q)| w == q) {
            return &words[p.len()..];
        }
    }
    words
}

const SOURCES: &[&str] = &[
    "cbl",
    "cblsat",
    "sat",
    "cable",
    "bd",
    "bluray",
    "dvd",
    "mediaplayer",
    "tvaudio",
    "bluetooth",
    "bt",
    "tuner",
    "fm",
    "am",
    "dab",
    "phono",
    "cd",
    "aux",
    "aux1",
    "aux2",
    "net",
    "network",
    "heos",
    "usb",
    "optical",
    "coaxial",
    "ipod",
    "spotify",
    "airplay",
    "8k",
    "cdr",
    "vcr",
    "dvr",
    "pc",
    "vga",
    "component",
    "composite",
    "antenna",
    "atv",
    "dtv",
];

const SOUND_MODES: &[&str] = &[
    "movie",
    "music",
    "pure",
    "puredirect",
    "direct",
    "stereo",
    "auto",
    "surround",
    "multich",
    "multichannel",
    "mchstereo",
    "allzonestereo",
    "neural",
    "neuralx",
    "dolby",
    "dolbysurround",
    "dolbyatmos",
    "atmos",
    "dts",
    "dtsx",
    "dtsneuralx",
    "virtual",
    "standard",
    "cinema",
    "straight",
    "imax",
];

const OPTION_WORDS: &[&str] = &[
    "dimmer",
    "night",
    "dynamiceq",
    "dyneq",
    "dynamicvolume",
    "dynvol",
    "audyssey",
    "loudness",
    "dialogenhancer",
    "cinemaeq",
    "restorer",
    "eco",
    "sleep",
    "lamp",
    "blank",
    "freeze",
    "keystone",
    "zoom",
    "focus",
    "ecomode",
    "lampmode",
];

const APPS: &[&str] = &[
    "netflix",
    "youtube",
    "primevideo",
    "amazon",
    "prime",
    "disney",
    "disneyplus",
    "hulu",
    "hbo",
    "max",
    "plex",
    "spotify",
    "crave",
    "tubi",
    "paramount",
    "appletvplus",
    "twitch",
    "kodi",
];

const DISC: &[&str] = &[
    "topmenu",
    "titlemenu",
    "title",
    "popup",
    "popupmenu",
    "discmenu",
    "menudisc",
    "subtitle",
    "subtitles",
    "audio",
    "angle",
    "repeat",
    "abrepeat",
    "resolution",
    "display",
    "osd",
];

const PREVIOUS: &[&str] = &[
    "skipback",
    "skipbackward",
    "skipprev",
    "skipprevious",
    "previous",
    "prev",
    "chapterprev",
    "chapterback",
    "chapterprevious",
    "previoustrack",
    "prevtrack",
    "replay",
];

const NEXT: &[&str] = &[
    "skipforward",
    "skipfwd",
    "skipnext",
    "next",
    "chapternext",
    "nexttrack",
    "advance",
];

const QUICK: &[&str] = &[
    "guide",
    "dvr",
    "mydvr",
    "list",
    "livetv",
    "live",
    "last",
    "prevch",
    "previouschannel",
    "recall",
    "info",
    "record",
    "ondemand",
    "vod",
    "tivo",
    "favorites",
    "favourites",
];

/// Steps that are not levels of their own (the keypad's volume and channel, the arrows).
const NOT_LEVELS: &[&str] = &[
    "volume",
    "vol",
    "channel",
    "ch",
    "chan",
    "direction",
    "cursor",
    "page",
    "",
    "arrow",
    "nav",
    "menu",
    "skip",
];

/// The direction a command steps, and its stem: "Bass Up" → (bass, true), "Treble -" → (treble,
/// false).
fn step(words: &[String]) -> Option<(String, bool)> {
    let (last, stem) = words.split_last()?;
    let up = match last.as_str() {
        "up" | "+" | "plus" | "inc" | "increase" => true,
        "down" | "dn" | "-" | "minus" | "dec" | "decrease" => false,
        _ => return None,
    };
    let stem: String = stem.concat();
    if NOT_LEVELS.contains(&stem.as_str()) || stem.starts_with("zone") {
        return None;
    }
    Some((stem, up))
}

/// A device's commands, sorted for the layout of its kind.
pub fn panel(d: &Device, kind: Kind) -> Panel {
    let names = d.command_names();
    let mut p = Panel::default();
    let normals: Vec<String> = names.iter().map(|n| normalized(n)).collect();
    let has_mode_words = normals
        .iter()
        .any(|n| matches!(n.as_str(), "movie" | "music" | "stereo" | "puredirect"));
    let audio = kind == Kind::Receiver;

    // Levels first: a stepper needs both halves.
    let mut halves: Vec<(String, bool, String)> = Vec::new();
    for name in &names {
        if let Some((stem, up)) = step(&words(name)) {
            halves.push((stem, up, name.clone()));
        }
    }
    let mut stepped: Vec<String> = Vec::new();
    for (stem, up, name) in &halves {
        if !*up {
            continue;
        }
        if let Some((_, _, down)) = halves.iter().find(|(s, u, _)| s == stem && !*u) {
            p.steppers.push(Stepper {
                label: label(&words(stem)),
                down: down.clone(),
                up: name.clone(),
            });
            stepped.push(name.clone());
            stepped.push(down.clone());
        }
    }

    for (name, n) in names.iter().zip(&normals) {
        if stepped.contains(name) {
            continue;
        }
        let w = words(name);
        let choice = |words: &[String]| Choice {
            label: label(words),
            command: name.clone(),
        };

        if n.starts_with("zone") || n.starts_with("z2") || n.starts_with("z3") {
            p.zones.push(choice(&w));
            continue;
        }
        match n.as_str() {
            "poweron" | "on" | "pon" => {
                p.power_on.get_or_insert(name.clone());
                continue;
            }
            "poweroff" | "off" | "standby" | "poff" => {
                p.power_off.get_or_insert(name.clone());
                continue;
            }
            "powertoggle" | "power" | "pwr" | "standbytoggle" => {
                p.power_toggle.get_or_insert(name.clone());
                continue;
            }
            "eject" | "openclose" | "open" | "traytoggle" => {
                p.eject.get_or_insert(name.clone());
                continue;
            }
            _ => {}
        }
        if PREVIOUS.contains(&n.as_str()) || NEXT.contains(&n.as_str()) {
            // Paired below.
            continue;
        }
        if APPS.contains(&n.as_str()) {
            p.apps.push(choice(&w));
            continue;
        }

        // Inputs: "Input HDMI 1", "Source BD", "HDMI2", and a receiver's bare source names.
        let generic_input = matches!(
            n.as_str(),
            "input" | "inputnext" | "inputprev" | "inputprevious" | "inputsource" | "source"
        );
        let stripped = strip(
            &w,
            &[&["input", "select"], &["input"], &["source"], &["src"]],
        );
        let input = !generic_input
            && (stripped.len() < w.len()
                || n.starts_with("hdmi")
                || (n.starts_with("av")
                    && n[2..].chars().all(|c| c.is_ascii_digit())
                    && n.len() > 2)
                || ((audio || kind == Kind::Display) && SOURCES.contains(&n.as_str()))
                || (audio && n == "tv")
                || (audio && n == "game" && !has_mode_words));
        if input {
            p.inputs.push(choice(stripped));
            continue;
        }

        // Modes: a receiver's sound modes, a display's picture modes.
        let mode_words = strip(
            &w,
            &[
                &["sound", "mode"],
                &["sound", "field"],
                &["listening", "mode"],
                &["surround", "mode"],
                &["soundmode"],
                &["dsp"],
                &["mode"],
            ],
        );
        let is_sound_mode = mode_words.len() < w.len()
            || SOUND_MODES.contains(&n.as_str())
            || (n == "game" && has_mode_words);
        if audio && is_sound_mode {
            p.modes.push(choice(mode_words));
            continue;
        }
        let picture = strip(
            &w,
            &[
                &["picture", "mode"],
                &["pic", "mode"],
                &["picture"],
                &["aspect"],
            ],
        );
        if kind == Kind::Display && (picture.len() < w.len() || n == "aspect" || n == "ratio") {
            p.modes.push(Choice {
                label: if picture.len() < w.len() {
                    label(picture)
                } else {
                    label(&w)
                },
                command: name.clone(),
            });
            continue;
        }

        // Short words whole ("eco" is in "record"), longer ones anywhere in the name.
        let option = OPTION_WORDS
            .iter()
            .any(|o| n == o || (o.len() >= 5 && n.contains(o)));
        if option || n.starts_with("dialog") {
            p.options.push(choice(&w));
            continue;
        }
        if kind == Kind::Disc && DISC.contains(&n.as_str()) {
            p.disc.push(choice(&w));
            continue;
        }
        if kind == Kind::Tuner && QUICK.contains(&n.as_str()) {
            p.quick.push(choice(&w));
            continue;
        }
        if keypad_sends(name) {
            continue;
        }
        p.rest.push(choice(&w));
    }

    let previous = names
        .iter()
        .zip(&normals)
        .find(|(_, n)| PREVIOUS.contains(&n.as_str()));
    let next = names
        .iter()
        .zip(&normals)
        .find(|(_, n)| NEXT.contains(&n.as_str()));
    match (previous, next) {
        (Some((a, _)), Some((b, _))) => p.chapters = Some((a.clone(), b.clone())),
        (Some((a, _)), None) | (None, Some((a, _))) => p.rest.push(Choice {
            label: label(&words(a)),
            command: a.clone(),
        }),
        (None, None) => {}
    }
    p
}

/// How a display's picture and setup commands rank, most used first.
const DISPLAY_RANK: &[&str] = &[
    "mode",
    "picturemode",
    "picmode",
    "aspect",
    "ratio",
    "hdr",
    "lightmode",
    "lampmode",
    "ecoblank",
    "blank",
    "game",
    "gamemode",
    "freeze",
    "3d",
    "sleep",
    "keystone",
    "zoom",
];

impl Panel {
    /// The controls a kind's layout puts first after power (and a display's inputs), most
    /// important first; the layout shows as many as fit and keeps the rest for More.
    pub fn primary(&self, kind: Kind) -> Vec<Choice> {
        let mut out: Vec<Choice> = Vec::new();
        let mut add = |list: &[Choice]| out.extend(list.iter().cloned());
        match kind {
            Kind::Display => {
                let mut pool: Vec<Choice> = Vec::new();
                pool.extend(self.modes.iter().cloned());
                pool.extend(self.options.iter().cloned());
                pool.extend(self.rest.iter().cloned());
                let rank = |c: &Choice| {
                    let n = normalized(&c.command);
                    DISPLAY_RANK
                        .iter()
                        .position(|r| *r == n)
                        .unwrap_or(DISPLAY_RANK.len())
                };
                pool.sort_by_key(rank);
                for c in &mut pool {
                    if c.label == "Mode" {
                        c.label = "Picture mode".into();
                    }
                }
                add(&pool);
                add(&self.apps);
            }
            Kind::Disc => {
                add(&self.disc);
                add(&self.apps);
                add(&self.rest);
            }
            Kind::Streamer => {
                add(&self.apps);
                add(&self.rest);
                add(&self.disc);
            }
            Kind::Tuner => {
                add(&self.quick);
                add(&self.apps);
                add(&self.rest);
            }
            Kind::Receiver => {
                add(&self.modes);
                add(&self.inputs);
            }
            Kind::Game | Kind::Other => {
                add(&self.apps);
                add(&self.modes);
                add(&self.options);
                add(&self.rest);
                add(&self.disc);
            }
        }
        out
    }

    /// Every group with something in it, titled for the kind, for the sheet of all commands.
    pub fn groups(&self, kind: Kind) -> Vec<(&'static str, Vec<Choice>)> {
        let receiver = kind == Kind::Receiver;
        let mut out = vec![
            (
                if receiver { "Source" } else { "Input" },
                self.inputs.clone(),
            ),
            (
                if receiver { "Sound mode" } else { "Picture" },
                self.modes.clone(),
            ),
            ("Quick keys", self.quick.clone()),
            ("Disc", self.disc.clone()),
            ("Apps", self.apps.clone()),
            ("Options", self.options.clone()),
            ("Zones", self.zones.clone()),
            (
                if kind == Kind::Display {
                    "Picture & setup"
                } else {
                    "More commands"
                },
                self.rest.clone(),
            ),
        ];
        out.retain(|(_, list)| !list.is_empty());
        out
    }
}

/// What a device is, in a word or two, for the head of its remote.
pub fn kind_label(d: &Device, kind: Kind) -> &'static str {
    let text = format!("{} {}", d.kind, d.name).to_lowercase();
    match kind {
        Kind::Receiver => "Receiver",
        Kind::Disc => "Disc player",
        Kind::Streamer => "Streamer",
        Kind::Display if text.contains("projector") => "Projector",
        Kind::Display => "TV",
        Kind::Tuner => "Cable box",
        Kind::Game => "Console",
        Kind::Other => "Device",
    }
}

/// A device's name for the switcher: without a note in brackets ("Apple TV (network)").
pub fn chip_name(name: &str) -> String {
    let cut = name.split('(').next().unwrap_or(name).trim();
    if cut.is_empty() { name.trim() } else { cut }.to_string()
}

/// Whether a source's choice is the one a state source reports as current.
pub fn is_current(choice: &Choice, reported: Option<&str>) -> bool {
    let Some(r) = reported.map(normalized).filter(|r| !r.is_empty()) else {
        return false;
    };
    let label = normalized(&choice.label);
    let command = normalized(&choice.command);
    label == r || command == r || command.ends_with(&r) || r.ends_with(&label)
}

/// The icon of a sound or picture mode, when it has one.
pub fn mode_icon(choice: &Choice) -> Option<&'static str> {
    let n = normalized(&choice.label);
    if n.contains("movie") || n.contains("cinema") || n.contains("imax") {
        Some("movie")
    } else if n.contains("music") || n.contains("stereo") || n.contains("pure") {
        Some("music")
    } else if n.contains("game") {
        Some("game")
    } else {
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn device(name: &str, kind: &str, model: &str, commands: &[&str]) -> Device {
        serde_json::from_value(json!({
            "id": "9", "name": name, "type": kind, "model": model,
            "commands": commands.iter().map(|c| json!({"name": c})).collect::<Vec<_>>()
        }))
        .unwrap()
    }

    #[test]
    fn kinds_from_names() {
        let k = |n: &str, t: &str, m: &str| kind(&device(n, t, m, &[]));
        assert_eq!(k("Reciever", "", ""), Kind::Receiver);
        assert_eq!(k("Denon AVR", "Receiver", "AVR-X2700H"), Kind::Receiver);
        assert_eq!(k("Living room", "", "AVR-S760H"), Kind::Receiver);
        assert_eq!(k("Apple TV (network)", "", ""), Kind::Streamer);
        assert_eq!(k("Apple TV 4K", "BTHID", ""), Kind::Streamer);
        assert_eq!(k("BenQ Projector", "", ""), Kind::Display);
        assert_eq!(k("LG OLED TV", "Television", "OLED65C2"), Kind::Display);
        assert_eq!(k("Sony UBP-X700", "Blu-ray Player", ""), Kind::Disc);
        assert_eq!(k("TiVo Edge", "Cable Box", ""), Kind::Tuner);
        assert_eq!(k("Xbox", "", ""), Kind::Game);
        assert_eq!(k("Thing", "", ""), Kind::Other);
    }

    #[test]
    fn kinds_from_commands() {
        let d = device("Box", "", "", &["Play", "Eject", "TopMenu"]);
        assert_eq!(kind(&d), Kind::Disc);
        let d = device("Box", "", "", &["Volume Up", "Movie", "Music"]);
        assert_eq!(kind(&d), Kind::Receiver);
    }

    #[test]
    fn a_receiver() {
        let d = device(
            "Denon AVR",
            "Receiver",
            "",
            &[
                "PowerOn",
                "PowerOff",
                "Volume Up",
                "Volume Down",
                "Mute",
                "InputCblSat",
                "Input Media Player",
                "InputBluray",
                "Game",
                "TV",
                "Movie",
                "Music",
                "SoundModePureDirect",
                "DTS:X",
                "Bass Up",
                "Bass Down",
                "Subwoofer +",
                "Subwoofer -",
                "Treble Up",
                "Dynamic EQ",
                "Dimmer",
                "Zone2 On",
                "Setup",
            ],
        );
        let p = panel(&d, Kind::Receiver);
        assert_eq!(p.power_on.as_deref(), Some("PowerOn"));
        assert_eq!(p.power_off.as_deref(), Some("PowerOff"));
        let labels = |c: &[Choice]| c.iter().map(|c| c.label.clone()).collect::<Vec<_>>();
        assert_eq!(
            labels(&p.inputs),
            ["CBL/SAT", "Media Player", "Blu-ray", "TV"]
        );
        // "Game" is a sound mode when the receiver has Movie and Music.
        assert_eq!(
            labels(&p.modes),
            ["Game", "Movie", "Music", "Pure Direct", "DTS:X"]
        );
        let steps: Vec<_> = p
            .steppers
            .iter()
            .map(|s| (s.label.as_str(), s.down.as_str(), s.up.as_str()))
            .collect();
        assert_eq!(
            steps,
            [
                ("Bass", "Bass Down", "Bass Up"),
                ("Subwoofer", "Subwoofer -", "Subwoofer +")
            ]
        );
        assert_eq!(labels(&p.options), ["Dynamic EQ", "Dimmer"]);
        assert_eq!(labels(&p.zones), ["Zone 2 On"]);
        // Treble has no half to pair with; volume, mute and Setup (Menu) are the keypad's.
        assert_eq!(labels(&p.rest), ["Treble Up"]);
    }

    #[test]
    fn a_disc_player() {
        let d = device(
            "Sony",
            "Blu-ray",
            "",
            &[
                "PowerToggle",
                "Eject",
                "Play",
                "Pause",
                "Stop",
                "SkipBack",
                "SkipForward",
                "TopMenu",
                "PopUpMenu",
                "Subtitle",
                "Audio",
                "Netflix",
                "Up",
            ],
        );
        let p = panel(&d, Kind::Disc);
        assert_eq!(p.power_toggle.as_deref(), Some("PowerToggle"));
        assert_eq!(p.eject.as_deref(), Some("Eject"));
        assert_eq!(
            p.chapters,
            Some(("SkipBack".to_string(), "SkipForward".to_string()))
        );
        let labels: Vec<_> = p.disc.iter().map(|c| c.label.as_str()).collect();
        assert_eq!(labels, ["Top menu", "Pop-up menu", "Subtitle", "Audio"]);
        assert_eq!(p.apps[0].label, "Netflix");
        assert!(p.rest.is_empty());
    }

    #[test]
    fn a_display() {
        let d = device(
            "LG OLED TV",
            "Television",
            "",
            &[
                "InputHdmi1",
                "InputHdmi2",
                "Input",
                "PictureModeCinema",
                "Aspect",
                "Settings",
                "VolumeUp",
            ],
        );
        let p = panel(&d, Kind::Display);
        let labels = |c: &[Choice]| c.iter().map(|c| c.label.clone()).collect::<Vec<_>>();
        assert_eq!(labels(&p.inputs), ["HDMI 1", "HDMI 2"]);
        assert_eq!(labels(&p.modes), ["Cinema", "Aspect"]);
        // Settings is the keypad's Menu key.
        assert!(p.rest.is_empty());
    }

    #[test]
    fn a_tuner() {
        let d = device(
            "TiVo Edge",
            "Cable Box",
            "",
            &[
                "Guide",
                "LiveTV",
                "DVR",
                "Last",
                "Record",
                "ChannelUp",
                "1",
                "Up",
            ],
        );
        let p = panel(&d, Kind::Tuner);
        let labels: Vec<_> = p.quick.iter().map(|c| c.label.as_str()).collect();
        assert_eq!(labels, ["Guide", "Live TV", "DVR", "Last", "Record"]);
        assert!(p.rest.is_empty());
    }

    #[test]
    fn a_projector_ranks_its_controls() {
        let d = device(
            "BenQ Projector",
            "",
            "",
            &[
                "PowerOn",
                "PowerOff",
                "InputHdmi1",
                "InputHdmi2",
                "Color Temp",
                "Contrast",
                "Eco Blank",
                "Light Mode",
                "Mode",
                "HDR",
                "Gamma",
            ],
        );
        let k = kind(&d);
        assert_eq!(kind_label(&d, k), "Projector");
        let p = panel(&d, k);
        let top: Vec<String> = p.primary(k).into_iter().take(4).map(|c| c.label).collect();
        assert_eq!(top, ["Picture mode", "HDR", "Light Mode", "Eco Blank"]);
        let titles: Vec<&str> = p.groups(k).iter().map(|(t, _)| *t).collect();
        assert_eq!(titles[0], "Input");
        assert_eq!(chip_name("Apple TV (network)"), "Apple TV");
    }

    #[test]
    fn current_source() {
        let c = Choice {
            label: "HDMI 2".into(),
            command: "InputHdmi2".into(),
        };
        assert!(is_current(&c, Some("HDMI 2")));
        assert!(is_current(&c, Some("hdmi2")));
        assert!(!is_current(&c, Some("HDMI 1")));
        assert!(!is_current(&c, None));
    }
}
