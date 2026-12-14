//! Which device command each key of the on-screen remote sends in an activity.
//!
//! The same automatic mapping as the Android app's remote (`android-app/src/remote/engine_base.js`,
//! `generateDefaultLayout`): devices are sorted into displays, audio devices and media sources by
//! their type, name and model; each key looks through them in the order that suits it (volume:
//! audio first; arrows and OK: the media source first) and takes the first device that has a command
//! of one of the key's names, compared without case, spaces or punctuation.

use crate::hub::Device;
use crate::setup::{Bound, Setup};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Key {
    Power,
    Input,
    Home,
    Menu,
    Back,
    Exit,
    Info,
    Guide,
    Up,
    Down,
    Left,
    Right,
    Select,
    VolumeUp,
    VolumeDown,
    Mute,
    ChannelUp,
    ChannelDown,
    PreviousChannel,
    Rewind,
    Play,
    Pause,
    Stop,
    FastForward,
    Record,
    Subtitles,
    Audio,
    Options,
    Dvr,
    Red,
    Green,
    Yellow,
    Blue,
    Number(u8),
    NumberEnter,
    NumberDash,
    /// The gesture screen's keys (the Ultimate's, docs/REMOTE.md): bound only by the Hub's setup.
    SwipeUp,
    SwipeDown,
    SwipeLeft,
    SwipeRight,
    Tap,
}

/// Which kind of device a key looks at first.
#[derive(Clone, Copy)]
enum Prefer {
    /// Media sources, then displays, then audio.
    Navigation,
    /// Audio devices, then displays.
    Audio,
    /// Displays, then audio, then media sources.
    Display,
}

impl Key {
    /// The keys of the More keys sheet, in its order.
    pub const MORE: [Key; 17] = [
        Key::Guide,
        Key::Info,
        Key::Dvr,
        Key::Options,
        Key::Input,
        Key::PreviousChannel,
        Key::Subtitles,
        Key::Audio,
        Key::Record,
        Key::Stop,
        Key::Exit,
        Key::Power,
        Key::Menu,
        Key::Red,
        Key::Green,
        Key::Yellow,
        Key::Blue,
    ];

    /// What the key is called on screen and in the status line.
    pub fn label(self) -> String {
        match self {
            Key::Power => "Power".into(),
            Key::Input => "Input".into(),
            Key::Home => "Home".into(),
            Key::Menu => "Menu".into(),
            Key::Back => "Back".into(),
            Key::Exit => "Exit".into(),
            Key::Info => "Info".into(),
            Key::Guide => "Guide".into(),
            Key::Up => "Up".into(),
            Key::Down => "Down".into(),
            Key::Left => "Left".into(),
            Key::Right => "Right".into(),
            Key::Select => "OK".into(),
            Key::VolumeUp => "Vol +".into(),
            Key::VolumeDown => "Vol −".into(),
            Key::Mute => "Mute".into(),
            Key::ChannelUp => "Ch +".into(),
            Key::ChannelDown => "Ch −".into(),
            Key::PreviousChannel => "Last channel".into(),
            Key::Rewind => "Rewind".into(),
            Key::Play => "Play".into(),
            Key::Pause => "Pause".into(),
            Key::Stop => "Stop".into(),
            Key::FastForward => "Forward".into(),
            Key::Record => "Record".into(),
            Key::Subtitles => "Subtitles".into(),
            Key::Audio => "Audio".into(),
            Key::Options => "Options".into(),
            Key::Dvr => "Recordings".into(),
            Key::Red => "Red".into(),
            Key::Green => "Green".into(),
            Key::Yellow => "Yellow".into(),
            Key::Blue => "Blue".into(),
            Key::Number(n) => n.to_string(),
            Key::NumberEnter => "Enter".into(),
            Key::NumberDash => "–".into(),
            Key::SwipeUp => "Swipe up".into(),
            Key::SwipeDown => "Swipe down".into(),
            Key::SwipeLeft => "Swipe left".into(),
            Key::SwipeRight => "Swipe right".into(),
            Key::Tap => "Tap".into(),
        }
    }

    /// Volume, channel and the arrows repeat while held (docs/UI_DESIGN.md 10.1); toggles and the
    /// rest fire once.
    pub fn repeats(self) -> bool {
        matches!(
            self,
            Key::VolumeUp
                | Key::VolumeDown
                | Key::ChannelUp
                | Key::ChannelDown
                | Key::Up
                | Key::Down
                | Key::Left
                | Key::Right
                // A finger that stays after a swipe holds its key, as on the remote.
                | Key::SwipeUp
                | Key::SwipeDown
                | Key::SwipeLeft
                | Key::SwipeRight
        )
    }

    pub const GESTURES: [Key; 5] = [
        Key::SwipeUp,
        Key::SwipeDown,
        Key::SwipeLeft,
        Key::SwipeRight,
        Key::Tap,
    ];

    fn prefer(self) -> Prefer {
        match self {
            Key::VolumeUp | Key::VolumeDown | Key::Mute | Key::Audio => Prefer::Audio,
            Key::Power
            | Key::Input
            | Key::Guide
            | Key::Info
            | Key::ChannelUp
            | Key::ChannelDown
            | Key::PreviousChannel
            | Key::Red
            | Key::Green
            | Key::Yellow
            | Key::Blue
            | Key::Number(_)
            | Key::NumberEnter
            | Key::NumberDash => Prefer::Display,
            _ => Prefer::Navigation,
        }
    }

    /// The key's name in the Hub's remote setup (`rf_keymap.c`), when the Harmony remote has it.
    pub fn hub_name(self) -> Option<String> {
        let name = match self {
            Key::Menu => "Menu",
            Key::Back => "Back",
            Key::Exit => "Exit",
            Key::Info => "Info",
            Key::Guide => "Guide",
            Key::Up => "DirectionUp",
            Key::Down => "DirectionDown",
            Key::Left => "DirectionLeft",
            Key::Right => "DirectionRight",
            Key::Select => "Select",
            Key::VolumeUp => "VolumeUp",
            Key::VolumeDown => "VolumeDown",
            Key::Mute => "VolumeMute",
            Key::ChannelUp => "ChannelUp",
            Key::ChannelDown => "ChannelDown",
            Key::Rewind => "Rewind",
            Key::Play => "Play",
            Key::Pause => "Pause",
            Key::Stop => "Stop",
            Key::FastForward => "FastForward",
            Key::Record => "Record",
            Key::Dvr => "Dvr",
            Key::Red => "Red",
            Key::Green => "Green",
            Key::Yellow => "Yellow",
            Key::Blue => "Blue",
            Key::Number(n) => return Some(format!("Number{n}")),
            Key::NumberEnter => "NumberEnter",
            Key::NumberDash => "NumberPlus",
            Key::SwipeUp => "SwipeUp",
            Key::SwipeDown => "SwipeDown",
            Key::SwipeLeft => "SwipeLeft",
            Key::SwipeRight => "SwipeRight",
            Key::Tap => "Tap",
            _ => return None,
        };
        Some(name.to_string())
    }

    fn is_number(self) -> bool {
        matches!(self, Key::Number(_) | Key::NumberEnter | Key::NumberDash)
    }

    /// The command names the key takes, best first (normalized: lower case, letters and digits).
    fn names(self) -> Vec<String> {
        let list: &[&str] = match self {
            Key::Power => &[
                "powertoggle",
                "power",
                "poweron",
                "pwr",
                "standby",
                "standbytoggle",
            ],
            Key::Input => &["inputnext", "input", "source", "inputsource"],
            Key::Home => &["home", "smart", "hub", "mainmenu", "topmenu", "rootmenu"],
            Key::Menu => &[
                "menu",
                "settings",
                "setup",
                "options",
                "tools",
                "actionmenu",
            ],
            Key::Back => &[
                "back",
                "return",
                "exit",
                "escape",
                "esc",
                "goback",
                "backspace",
            ],
            Key::Exit => &["exit", "clear", "cancel", "close"],
            Key::Info => &[
                "info",
                "display",
                "status",
                "osd",
                "displayinfo",
                "information",
            ],
            Key::Guide => &["guide", "epg", "programguide", "livetv", "tvguide"],
            Key::Up => &[
                "directionup",
                "cursorup",
                "arrowup",
                "navup",
                "up",
                "uparrow",
            ],
            Key::Down => &[
                "directiondown",
                "cursordown",
                "arrowdown",
                "navdown",
                "down",
            ],
            Key::Left => &[
                "directionleft",
                "cursorleft",
                "arrowleft",
                "navleft",
                "left",
            ],
            Key::Right => &[
                "directionright",
                "cursorright",
                "arrowright",
                "navright",
                "right",
            ],
            Key::Select => &["select", "ok", "enter", "confirm", "center", "selectenter"],
            Key::VolumeUp => &["volumeup", "volup", "volumeplus", "volplus"],
            Key::VolumeDown => &["volumedown", "voldown", "volumeminus", "volminus"],
            Key::Mute => &["mute", "volumemute", "mutetoggle", "soundmute"],
            Key::ChannelUp => &["channelup", "chup", "channelplus", "chplus", "pageup"],
            Key::ChannelDown => &[
                "channeldown",
                "chdown",
                "channelminus",
                "chminus",
                "pagedown",
            ],
            Key::PreviousChannel => &["prevchannel", "previouschannel", "lastchannel", "last"],
            Key::Rewind => &["rewind", "rev", "scanrev", "skipback", "previoustrack"],
            Key::Play => &["play", "playpause"],
            Key::Pause => &["pause", "playpause"],
            Key::Stop => &["stop"],
            Key::FastForward => &[
                "fastforward",
                "ff",
                "forward",
                "ffwd",
                "scanfwd",
                "skipforward",
            ],
            Key::Record => &["record", "rec"],
            Key::Subtitles => &["subtitle", "subtitles", "cc", "closedcaption"],
            Key::Audio => &["audio", "soundtrack", "audiotrack", "soundmode"],
            Key::Options => &["popupmenu", "popup", "options", "tools", "quickmenu"],
            Key::Dvr => &["dvr", "list", "recordedtv", "recordings"],
            Key::Red => &["red", "colorred", "buttonred"],
            Key::Green => &["green", "colorgreen", "buttongreen"],
            Key::Yellow => &["yellow", "coloryellow", "buttonyellow"],
            Key::Blue => &["blue", "colorblue", "buttonblue"],
            Key::Number(n) => {
                return vec![
                    n.to_string(),
                    format!("number{n}"),
                    format!("num{n}"),
                    format!("digit{n}"),
                ];
            }
            Key::NumberEnter => &["numberenter", "enter", "ent", "#"],
            Key::NumberDash => &["-", ".", "*", "numberplus", "dash", "minus", "hyphen"],
            // Never guessed: a gesture does what the setup says, or nothing.
            Key::SwipeUp | Key::SwipeDown | Key::SwipeLeft | Key::SwipeRight | Key::Tap => &[],
        };
        list.iter().map(|s| s.to_string()).collect()
    }
}

/// A key's command: the device and the command name as the device has it.
#[derive(Clone, Debug, PartialEq)]
pub struct Binding {
    pub device_id: String,
    pub device_name: String,
    pub command: String,
    /// Whether the Hub's remote setup chose it (otherwise it is this app's guess).
    pub from_setup: bool,
}

/// The keys of one activity.
#[derive(Clone, Default)]
pub struct Keymap {
    devices: Vec<(Device, Vec<String>)>,
    /// Every device, for names of devices the setup binds outside the activity.
    all: Vec<Device>,
    setup: Setup,
    navigation: Vec<usize>,
    audio: Vec<usize>,
    display: Vec<usize>,
}

impl Keymap {
    pub fn new(devices: &[Device], all: &[Device], setup: Setup) -> Self {
        let devices: Vec<(Device, Vec<String>)> = devices
            .iter()
            .map(|d| (d.clone(), d.command_names()))
            .collect();
        let of = |test: fn(&Device) -> bool| -> Vec<usize> {
            devices
                .iter()
                .enumerate()
                .filter(|(_, (d, _))| test(d))
                .map(|(i, _)| i)
                .collect()
        };
        let (display, audio, media) = (of(is_display), of(is_audio), of(is_media));
        let all_devices = all;
        let all: Vec<usize> = (0..devices.len()).collect();
        let order = |lists: &[&Vec<usize>]| -> Vec<usize> {
            let mut out: Vec<usize> = Vec::new();
            for list in lists {
                for &i in *list {
                    if !out.contains(&i) {
                        out.push(i);
                    }
                }
            }
            out
        };
        Keymap {
            navigation: order(&[&media, &display, &audio, &all]),
            audio: order(&[&audio, &display, &all]),
            display: order(&[&display, &audio, &media, &all]),
            devices,
            all: all_devices.to_vec(),
            setup,
        }
    }

    /// The command the key sends, or `None` when it sends nothing. The Hub's remote setup decides
    /// first, as on the Harmony remote; a key it leaves out is guessed from the activity's devices.
    pub fn binding(&self, key: Key) -> Option<Binding> {
        if key.is_number() && self.setup.numpad_disabled {
            return None;
        }
        if let Some(name) = key.hub_name() {
            let own = self.setup.own_key(&name);
            // A number key: the activity's own binding, then the number pad's device.
            if key.is_number()
                && own.is_none()
                && let Some(device) = self.setup.numpad_device.as_deref()
            {
                return self.guess_on(key, device);
            }
            match own.or_else(|| self.setup.fallback_key(&name)) {
                Some(Bound::Send { device_id, command }) => {
                    if let Some(device) = self.all.iter().find(|d| d.id == device_id) {
                        return Some(Binding {
                            device_name: device.name.clone(),
                            device_id,
                            command,
                            from_setup: true,
                        });
                    }
                }
                Some(Bound::Nothing) => return None,
                Some(Bound::Other) | None => {}
            }
        }
        self.guess(key)
    }

    /// The setup's on-screen buttons and favourites of the activity.
    pub fn setup(&self) -> &Setup {
        &self.setup
    }

    /// The name of a device, for buttons of the setup.
    pub fn device_name(&self, id: &str) -> Option<String> {
        self.all.iter().find(|d| d.id == id).map(|d| d.name.clone())
    }

    /// The key's command on one device (the number pad's device), by the key's usual names.
    fn guess_on(&self, key: Key, device_id: &str) -> Option<Binding> {
        let device = self.all.iter().find(|d| d.id == device_id)?;
        let names = device.command_names();
        key.names().into_iter().find_map(|wanted| {
            names
                .iter()
                .find(|n| normalize(n) == wanted)
                .map(|name| Binding {
                    device_id: device.id.clone(),
                    device_name: device.name.clone(),
                    command: name.clone(),
                    from_setup: true,
                })
        })
    }

    fn guess(&self, key: Key) -> Option<Binding> {
        let order = match key.prefer() {
            Prefer::Navigation => &self.navigation,
            Prefer::Audio => &self.audio,
            Prefer::Display => &self.display,
        };
        for &i in order {
            let (device, names) = &self.devices[i];
            for wanted in key.names() {
                if let Some(name) = names.iter().find(|n| normalize(n) == wanted) {
                    return Some(Binding {
                        device_id: device.id.clone(),
                        device_name: device.name.clone(),
                        command: name.clone(),
                        from_setup: false,
                    });
                }
            }
        }
        None
    }

    /// Whether the activity has any number key.
    pub fn has_numbers(&self) -> bool {
        (0..10).any(|n| self.binding(Key::Number(n)).is_some())
    }
}

/// Lower case, letters and digits only; a name of punctuation only ("-", "#") stays as it is.
/// Whether a command is one the keypad already sends (a direction, volume, a transport key, a
/// number…), so a device's layout need not show it again as a button.
pub fn keypad_sends(command: &str) -> bool {
    use Key::*;
    let wanted = normalize(command);
    let mut keys = vec![
        Power,
        Input,
        Home,
        Menu,
        Back,
        Exit,
        Info,
        Guide,
        Up,
        Down,
        Left,
        Right,
        Select,
        VolumeUp,
        VolumeDown,
        Mute,
        ChannelUp,
        ChannelDown,
        PreviousChannel,
        Rewind,
        Play,
        Pause,
        Stop,
        FastForward,
        Record,
        Subtitles,
        Audio,
        Options,
        Dvr,
        Red,
        Green,
        Yellow,
        Blue,
        NumberEnter,
        NumberDash,
    ];
    keys.extend((0..=9).map(Number));
    keys.iter().any(|k| k.names().contains(&wanted))
}

/// A command name as the keypad compares it: lower case, letters and digits only.
pub fn normalized(name: &str) -> String {
    normalize(name)
}

fn normalize(name: &str) -> String {
    let lower = name.trim().to_lowercase();
    let kept: String = lower
        .chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .collect();
    if kept.is_empty() { lower } else { kept }
}

fn words(d: &Device) -> (String, String, String) {
    (
        d.kind.to_lowercase(),
        d.name.to_lowercase(),
        d.model.to_lowercase(),
    )
}

fn is_display(d: &Device) -> bool {
    let (t, n, m) = words(d);
    ["tv", "television", "projector", "display"]
        .iter()
        .any(|w| t.contains(w))
        || ["tv", "television", "projector", "samsung", "lg", "sony"]
            .iter()
            .any(|w| n.contains(w))
        || m.contains("tv")
        || m.contains("oled")
}

fn is_audio(d: &Device) -> bool {
    let (t, n, m) = words(d);
    [
        "receiver",
        "stereo",
        "soundbar",
        "audio",
        "amplifier",
        "avr",
    ]
    .iter()
    .any(|w| t.contains(w))
        || [
            "denon", "receiver", "soundbar", "yamaha", "sonos", "marantz", "onkyo", "bose", "avr",
        ]
        .iter()
        .any(|w| n.contains(w))
        || m.contains("avr")
}

fn is_media(d: &Device) -> bool {
    let (t, n, m) = words(d);
    [
        "streaming",
        "game",
        "cable",
        "satellite",
        "settop",
        "media",
        "dvd",
        "bluray",
        "tuner",
    ]
    .iter()
    .any(|w| t.contains(w))
        || [
            "apple",
            "roku",
            "shield",
            "fire",
            "chromecast",
            "kodi",
            "playstation",
            "xbox",
            "nintendo",
            "tivo",
            "bluray",
        ]
        .iter()
        .any(|w| n.contains(w))
        || m.contains("apple")
        || m.contains("roku")
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn device(id: &str, name: &str, kind: &str, commands: &[&str]) -> Device {
        serde_json::from_value(json!({
            "id": id, "name": name, "type": kind,
            "commands": commands.iter().map(|c| json!({"name": c})).collect::<Vec<_>>()
        }))
        .unwrap()
    }

    #[test]
    fn keys_go_to_the_right_device() {
        let tv = device(
            "1",
            "LG TV",
            "Television",
            &[
                "PowerToggle",
                "VolumeUp",
                "Mute",
                "InputHdmi1",
                "Channel Up",
                "DirectionUp",
            ],
        );
        let avr = device(
            "2",
            "Denon AVR",
            "Receiver",
            &["Volume Up", "Volume-Down", "MUTE"],
        );
        let shield = device(
            "3",
            "Shield",
            "Streaming",
            &["Direction Up", "OK", "Back", "Home", "PlayPause", "4"],
        );
        let devices = [tv, avr, shield];
        let map = Keymap::new(&devices, &devices, Setup::default());
        let b = |k| map.binding(k).map(|b| (b.device_id, b.command));
        assert_eq!(b(Key::VolumeUp), Some(("2".into(), "Volume Up".into())));
        assert_eq!(b(Key::VolumeDown), Some(("2".into(), "Volume-Down".into())));
        assert_eq!(b(Key::Mute), Some(("2".into(), "MUTE".into())));
        assert_eq!(b(Key::Up), Some(("3".into(), "Direction Up".into())));
        assert_eq!(b(Key::Select), Some(("3".into(), "OK".into())));
        assert_eq!(b(Key::Play), Some(("3".into(), "PlayPause".into())));
        assert_eq!(b(Key::Pause), Some(("3".into(), "PlayPause".into())));
        assert_eq!(b(Key::ChannelUp), Some(("1".into(), "Channel Up".into())));
        assert_eq!(b(Key::Power), Some(("1".into(), "PowerToggle".into())));
        assert_eq!(b(Key::Number(4)), Some(("3".into(), "4".into())));
        assert_eq!(b(Key::Rewind), None);
        assert!(map.has_numbers());
    }

    #[test]
    fn the_hubs_setup_comes_first() {
        let tv = device(
            "1",
            "LG TV",
            "Television",
            &["VolumeUp", "DirectionUp", "5"],
        );
        let avr = device("2", "Denon AVR", "Receiver", &["Volume Up"]);
        let tivo = device("5", "TiVo", "Cable Box", &["Num5", "Up"]);
        let setup = Setup::for_activity(
            &serde_json::json!({"activities": {"9": {
                "VolumeUp": {"deviceId": "1", "command": "VolumeUp"},
                "DirectionUp": {"deviceId": "5", "command": "Up"},
                "VolumeMute": {},
                "numpadDevice": "5"
            }}}),
            "9",
        );
        let map = Keymap::new(&[tv.clone(), avr.clone()], &[tv, avr, tivo], setup);
        let b = |k| {
            map.binding(k)
                .map(|b| (b.device_id, b.command, b.from_setup))
        };
        // The setup's choice, not the guess (which would pick the receiver).
        assert_eq!(
            b(Key::VolumeUp),
            Some(("1".into(), "VolumeUp".into(), true))
        );
        // A device outside the activity's list still works.
        assert_eq!(b(Key::Up), Some(("5".into(), "Up".into(), true)));
        assert_eq!(b(Key::Mute), None, "bound to nothing on purpose");
        assert_eq!(b(Key::VolumeDown), None, "nothing has it");
        assert_eq!(b(Key::Number(5)), Some(("5".into(), "Num5".into(), true)));
    }

    #[test]
    fn punctuation_names_stay() {
        assert_eq!(normalize(" Volume-Up "), "volumeup");
        assert_eq!(normalize("-"), "-");
        assert_eq!(normalize("#"), "#");
    }
}
