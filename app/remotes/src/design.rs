//! Each remote's drawing: its body, its screen, its keys, in its own units.
//! Every shape is a rounded rectangle, so any app draws it with what it has. The keys carry
//! the names the Hub reports for them (`payload/source/rf_keymap.c` for RF remotes,
//! `hub_btstack/bt_remote.c` for the Bluetooth LE remote, `bt_classic_input.c` for the PS3 remote).
//!
//! These are drawings of each kind of remote's shape and layout made for Harmony-NG, not
//! pictures of the products.

use std::sync::OnceLock;

mod keyboard;
pub use keyboard::smart_keyboard;

/// A rectangle in the remote's units: its top left corner, width and height.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Rect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl Rect {
    pub const fn new(x: f32, y: f32, w: f32, h: f32) -> Self {
        Self { x, y, w, h }
    }
}

/// A key's colour role; each app picks its colours for them.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tone {
    Plain,
    /// The key the remote is built around (OK, Play).
    Accent,
    /// Power or Off.
    Power,
    Red,
    Green,
    Yellow,
    Blue,
    /// A streaming service's own key.
    App,
}

/// A key: the names the Hub may report for it (the first is its own), what is printed on it,
/// where it is, and whether it is round (else a rounded rectangle with [`KEY_RADIUS`]).
#[derive(Debug, Clone, PartialEq)]
pub struct Key {
    /// Empty for a physical key with no supported Hub event.
    pub names: &'static [&'static str],
    pub label: &'static str,
    pub rect: Rect,
    pub round: bool,
    pub tone: Tone,
}

/// The corner radius of a key that is not round.
pub const KEY_RADIUS: f32 = 3.5;

/// A shape under the keys: the D-pad's ring, a rocker's pill, a panel.
#[derive(Debug, Clone, PartialEq)]
pub struct Decor {
    pub rect: Rect,
    pub radius: f32,
    pub kind: DecorKind,
    /// Printed beside or on it ("VOL").
    pub caption: &'static str,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DecorKind {
    Ring,
    Rocker,
    Panel,
    /// A touch key printed on the body (the Elite's ACTIVITIES and DEVICES, the Ultimate's star
    /// and home): it works the remote's own screen and never reaches the Hub, so it never lights.
    /// Its caption is printed on it.
    TouchKey,
}

/// A remote's drawing.
#[derive(Debug, Clone, PartialEq)]
pub struct Design {
    pub width: f32,
    pub height: f32,
    /// The body's corner radius: its top and bottom ends.
    pub radius: f32,
    /// The touchscreen, lit with the remote's glow.
    pub screen: Option<Rect>,
    pub decor: Vec<Decor>,
    pub keys: Vec<Key>,
}

impl Design {
    /// The key the Hub reports as `name`.
    pub fn key_for(&self, name: &str) -> Option<&Key> {
        self.keys.iter().find(|k| k.names.contains(&name))
    }

    /// Largest (width, height) that fits both limits without stretching the drawing.
    pub fn fit(&self, max_width: f32, max_height: f32) -> (f32, f32) {
        let scale = (max_width / self.width)
            .min(max_height / self.height)
            .max(0.0);
        (self.width * scale, self.height * scale)
    }

    /// Compact keyboard caps leave more room for a single legend. Both
    /// renderers omit labels below 5.5 px while keeping the cap visible.
    pub fn label_size(&self, key: &Key, scale: f32) -> f32 {
        let chars = key.label.chars().count().max(1) as f32;
        let fraction = if self.width > self.height { 0.60 } else { 0.45 };
        (key.rect.h * scale * fraction)
            .min(key.rect.w * scale * 0.88 / (chars * 0.62))
            .min(12.0)
    }

    /// The width over the height, for laying the drawing out.
    pub fn aspect(&self) -> f32 {
        self.width / self.height
    }
}

/// The bodies of remote, each with its drawing.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Family {
    /// Harmony Elite, Harmony 950 and the Harmony Pro 2400 Remote: the screen on top, the smart
    /// home keys at the bottom.
    Elite,
    /// Harmony Ultimate, Ultimate One, Ultimate Home and Touch: the screen in the middle, the
    /// transport keys above it.
    Ultimate,
    /// The Harmony Companion: activity keys, smart home keys, number pad.
    Companion,
    /// The Harmony Smart Control: the Companion's keys, the transport keys where its smart home
    /// keys are.
    SmartControl,
    SmartKeyboard,
    /// A Bluetooth LE remote of the Google TV kind.
    Bluetooth,
    /// The PlayStation 3 Blu-ray remote.
    Ps3,
    /// An RF remote whose model the Hub does not know (yet: a touchscreen remote is unknown until
    /// it reports its skin).
    Generic,
}

impl Family {
    /// Its name, for a remote whose model name the Hub does not give.
    pub fn name(self) -> &'static str {
        match self {
            Self::Elite => "Harmony Elite",
            Self::Ultimate => "Harmony Ultimate",
            Self::Companion => "Harmony Companion",
            Self::SmartControl => "Harmony Smart Control",
            Self::SmartKeyboard => "Harmony Smart Keyboard",
            Self::Bluetooth => "Bluetooth remote",
            Self::Ps3 => "PS3 Blu-ray remote",
            Self::Generic => "Harmony remote",
        }
    }

    pub fn design(self) -> &'static Design {
        match self {
            Self::Elite => elite(),
            Self::Ultimate => ultimate(),
            Self::Companion => companion(),
            Self::SmartControl => smart_control(),
            Self::SmartKeyboard => smart_keyboard(),
            Self::Bluetooth => bluetooth(),
            Self::Ps3 => ps3(),
            Self::Generic => generic(),
        }
    }

    /// Whether it has a touchscreen.
    pub fn has_screen(self) -> bool {
        self.design().screen.is_some()
    }
}

/// The remote models the Hub tells apart (`slots[].model` of `GET /api/rf/status`, from
/// `rf_model_id_for()` in `payload/source/rf_state.c`), and the two Bluetooth remotes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Model {
    Ultimate,
    UltimateOne,
    UltimateHome,
    Elite,
    Harmony950,
    Pro2400,
    /// A touchscreen remote with a skin the stock table does not list.
    Touch,
    Companion,
    SmartControl,
    SmartKeyboard,
    Bluetooth,
    Ps3,
    /// `unknown`, or a model id this crate does not know.
    Unknown,
}

impl Model {
    /// The Companion reports lights first, then plugs. Keep the raw ID visible for mapping.
    pub fn companion_home_label(self, key: &str) -> Option<&'static str> {
        if self != Self::Companion {
            return None;
        }
        match key {
            "Ha1" => Some("Light 1 · HA1"),
            "Ha2" => Some("Light 2 · HA2"),
            "Ha3" => Some("Plug 1 · HA3"),
            "Ha4" => Some("Plug 2 · HA4"),
            _ => None,
        }
    }

    /// Every model, in the order of the Hub's table.
    pub const ALL: [Model; 13] = [
        Self::Ultimate,
        Self::UltimateOne,
        Self::UltimateHome,
        Self::Elite,
        Self::Harmony950,
        Self::Pro2400,
        Self::Touch,
        Self::Companion,
        Self::SmartControl,
        Self::SmartKeyboard,
        Self::Bluetooth,
        Self::Ps3,
        Self::Unknown,
    ];

    /// From an RF slot's `model`.
    pub fn from_rf_id(id: &str) -> Self {
        match id {
            "ultimate" => Self::Ultimate,
            "ultimate_one" => Self::UltimateOne,
            "ultimate_home" => Self::UltimateHome,
            "elite" => Self::Elite,
            "950" => Self::Harmony950,
            "pro_2400" => Self::Pro2400,
            "touch" => Self::Touch,
            "companion" => Self::Companion,
            "smart_control" => Self::SmartControl,
            "smart_keyboard" => Self::SmartKeyboard,
            _ => Self::Unknown,
        }
    }

    /// The product's name, as the Hub's `model_name` gives it.
    pub fn name(self) -> &'static str {
        match self {
            Self::Ultimate => "Harmony Ultimate",
            Self::UltimateOne => "Harmony Ultimate One",
            Self::UltimateHome => "Harmony Ultimate Home",
            Self::Elite => "Harmony Elite",
            Self::Harmony950 => "Harmony 950",
            Self::Pro2400 => "Harmony Pro 2400 Remote",
            Self::Touch => "Harmony Touch",
            Self::Companion => "Harmony Companion",
            Self::SmartControl => "Harmony Smart Control",
            Self::SmartKeyboard => "Harmony Smart Keyboard",
            Self::Bluetooth => Family::Bluetooth.name(),
            Self::Ps3 => Family::Ps3.name(),
            Self::Unknown => Family::Generic.name(),
        }
    }

    /// Its body.
    pub fn family(self) -> Family {
        match self {
            Self::Elite | Self::Harmony950 | Self::Pro2400 => Family::Elite,
            Self::Ultimate | Self::UltimateOne | Self::UltimateHome | Self::Touch => {
                Family::Ultimate
            }
            Self::Companion => Family::Companion,
            Self::SmartControl => Family::SmartControl,
            Self::SmartKeyboard => Family::SmartKeyboard,
            Self::Bluetooth => Family::Bluetooth,
            Self::Ps3 => Family::Ps3,
            Self::Unknown => Family::Generic,
        }
    }

    pub fn design(self) -> &'static Design {
        self.family().design()
    }
}

fn key(
    names: &'static [&'static str],
    label: &'static str,
    (x, y, w, h): (f32, f32, f32, f32),
    round: bool,
    tone: Tone,
) -> Key {
    Key {
        names,
        label,
        rect: Rect::new(x, y, w, h),
        round,
        tone,
    }
}

fn plain(names: &'static [&'static str], label: &'static str, at: (f32, f32, f32, f32)) -> Key {
    key(names, label, at, false, Tone::Plain)
}

fn dot(names: &'static [&'static str], label: &'static str, cx: f32, cy: f32, d: f32) -> Key {
    key(
        names,
        label,
        (cx - d / 2.0, cy - d / 2.0, d, d),
        true,
        Tone::Plain,
    )
}

/// The D-pad: a ring of four arrow keys around OK, centred on (`cx`, `cy`), `r` its radius.
/// `names`: up, down, left, right, OK.
fn dpad(
    decor: &mut Vec<Decor>,
    keys: &mut Vec<Key>,
    (cx, cy, r): (f32, f32, f32),
    names: [&'static [&'static str]; 5],
) {
    decor.push(Decor {
        rect: Rect::new(cx - r, cy - r, 2.0 * r, 2.0 * r),
        radius: r,
        kind: DecorKind::Ring,
        caption: "",
    });
    let arrow = r * 0.46;
    let off = r * 0.68;
    let [up, down, left, right, ok] = names;
    keys.push(dot(up, "▲", cx, cy - off, arrow));
    keys.push(dot(down, "▼", cx, cy + off, arrow));
    keys.push(dot(left, "◀", cx - off, cy, arrow));
    keys.push(dot(right, "▶", cx + off, cy, arrow));
    let d = r * 0.82;
    keys.push(key(
        ok,
        "OK",
        (cx - d / 2.0, cy - d / 2.0, d, d),
        true,
        Tone::Accent,
    ));
}

/// A rocker: one pill with its + and − halves.
fn rocker(
    decor: &mut Vec<Decor>,
    keys: &mut Vec<Key>,
    (x, y, w, h): (f32, f32, f32, f32),
    up: &'static [&'static str],
    down: &'static [&'static str],
    caption: &'static str,
) {
    decor.push(Decor {
        rect: Rect::new(x, y, w, h),
        radius: w / 2.0,
        kind: DecorKind::Rocker,
        caption,
    });
    let inset = 1.5;
    let half = (h - 3.0 * inset) / 2.0;
    keys.push(key(
        up,
        "+",
        (x + inset, y + inset, w - 2.0 * inset, half),
        true,
        Tone::Plain,
    ));
    keys.push(key(
        down,
        "−",
        (x + inset, y + 2.0 * inset + half, w - 2.0 * inset, half),
        true,
        Tone::Plain,
    ));
}

/// Four colour keys in a row from `x0` to `x0 + 4w + 3gap` at `y`.
fn colours(keys: &mut Vec<Key>, names: [&'static [&'static str]; 4], y: f32, x0: f32, w: f32) {
    let tones = if names[2][0] == "blue" {
        [Tone::Red, Tone::Green, Tone::Blue, Tone::Yellow]
    } else {
        [Tone::Red, Tone::Green, Tone::Yellow, Tone::Blue]
    };
    let gap = (100.0 - 2.0 * x0 - 4.0 * w) / 3.0;
    for (i, (names, tone)) in names.into_iter().zip(tones).enumerate() {
        keys.push(key(
            names,
            "",
            (x0 + i as f32 * (w + gap), y, w, 6.0),
            false,
            tone,
        ));
    }
}

/// Three keys in a row at `y`, `w` wide, spread over the remote.
fn row3(
    keys: &mut Vec<Key>,
    y: f32,
    h: f32,
    w: f32,
    three: [(&'static [&'static str], &'static str); 3],
) {
    let x0 = 12.0;
    let gap = (100.0 - 2.0 * x0 - 3.0 * w) / 2.0;
    for (i, (names, label)) in three.into_iter().enumerate() {
        keys.push(plain(names, label, (x0 + i as f32 * (w + gap), y, w, h)));
    }
}

const RF_DPAD: [&[&str]; 5] = [
    &["DirectionUp", "UpArrow"],
    &["DirectionDown", "DownArrow"],
    &["DirectionLeft"],
    &["DirectionRight"],
    &["Select", "Tap"],
];
const RF_COLOURS: [&[&str]; 4] = [&["Red"], &["Green"], &["Yellow"], &["Blue"]];

/// A point of the Elite's front as the web UI's key editor traced it from a photo
/// (`frontend/src/views/setup/remote-buttons.js`: its body is 560 wide with its corner at
/// (40, 10)), in this drawing's units.
fn traced(x: f32, y: f32, w: f32, h: f32) -> (f32, f32, f32, f32) {
    const S: f32 = 5.6;
    ((x - 40.0) / S, (y - 10.0) / S, w / S, h / S)
}

/// The same, moved down by `dy` units.
fn traced_down(dy: f32, x: f32, y: f32, w: f32, h: f32) -> (f32, f32, f32, f32) {
    let (x, y, w, h) = traced(x, y, w, h);
    (x, y + dy, w, h)
}

/// The Elite's front: Off above the screen, ACTIVITIES and DEVICES under it (touch keys that stay
/// on the remote), the transport keys, Exit and Menu, the D-pad between the volume and channel
/// rockers, Mute and Back, DVR, Guide and Info, the colour keys, and the smart home keys at the
/// bottom: two lights, two plugs and the dimmer between them (`Ha1`..`Ha4` left to right, then
/// down, as the web UI's key editor has them).
fn elite_front() -> Design {
    let (mut decor, mut keys) = (Vec::new(), Vec::new());
    keys.push(key(
        &["PowerOffActivity", "PwrOff"],
        "OFF",
        traced(125.0, 88.0, 92.0, 30.0),
        true,
        Tone::Power,
    ));
    let screen = traced(118.0, 192.0, 398.0, 532.0);
    for (label, x) in [("ACTIVITIES", 110.0), ("DEVICES", 378.0)] {
        let (x, y, w, h) = traced(x, 848.0, 142.0, 45.0);
        decor.push(Decor {
            rect: Rect::new(x, y, w, h),
            radius: 1.0,
            kind: DecorKind::TouchKey,
            caption: label,
        });
    }
    keys.push(plain(&["Rewind"], "◀◀", traced(97.0, 950.0, 145.0, 50.0)));
    keys.push(key(
        &["Play"],
        "▶",
        traced(276.0, 948.0, 80.0, 66.0),
        false,
        Tone::Accent,
    ));
    keys.push(plain(
        &["FastForward"],
        "▶▶",
        traced(392.0, 950.0, 143.0, 50.0),
    ));
    keys.push(plain(&["Record"], "●", traced(97.0, 1032.0, 145.0, 50.0)));
    keys.push(plain(&["Pause"], "II", traced(276.0, 1018.0, 80.0, 66.0)));
    keys.push(plain(&["Stop"], "■", traced(392.0, 1032.0, 143.0, 50.0)));
    keys.push(plain(&["Exit"], "EXIT", traced(97.0, 1112.0, 173.0, 53.0)));
    keys.push(plain(&["Menu"], "MENU", traced(362.0, 1112.0, 173.0, 53.0)));
    // the rockers are as tall as the photo's, a little slimmer to keep clear of the D-pad's arrows
    let (_, ry, _, rh) = traced(95.0, 1195.0, 110.0, 215.0);
    rocker(
        &mut decor,
        &mut keys,
        (9.8, ry, 16.0, rh),
        &["VolumeUp", "VolUp"],
        &["VolumeDown", "VolDown"],
        "VOL",
    );
    rocker(
        &mut decor,
        &mut keys,
        (74.2, ry, 16.0, rh),
        &["ChannelUp", "ChUp"],
        &["ChannelDown", "ChDown"],
        "CH",
    );
    let (cx, cy, _, _) = traced(316.0, 1300.0, 0.0, 0.0);
    dpad(&mut decor, &mut keys, (cx, cy, 24.0), RF_DPAD);
    // room under the rockers for their captions
    let dy = 5.0;
    keys.push(plain(
        &["VolumeMute", "Mute"],
        "MUTE",
        traced_down(dy, 97.0, 1438.0, 173.0, 52.0),
    ));
    // the Hub names Back, the Elite's Prev key and 0x0046 all "Back"
    keys.push(plain(
        &["Back", "PrevChannel"],
        "BACK",
        traced_down(dy, 362.0, 1438.0, 173.0, 52.0),
    ));
    keys.push(plain(
        &["Dvr"],
        "DVR",
        traced_down(dy, 97.0, 1532.0, 141.0, 53.0),
    ));
    keys.push(plain(
        &["Guide"],
        "GUIDE",
        traced_down(dy, 247.0, 1532.0, 140.0, 53.0),
    ));
    keys.push(plain(
        &["Info"],
        "INFO",
        traced_down(dy, 396.0, 1532.0, 139.0, 53.0),
    ));
    let tones = [Tone::Red, Tone::Green, Tone::Yellow, Tone::Blue];
    for ((names, tone), x) in RF_COLOURS
        .into_iter()
        .zip(tones)
        .zip([97.0, 215.0, 332.0, 450.0])
    {
        keys.push(key(
            names,
            "",
            traced_down(dy, x, 1618.0, 86.0, 44.0),
            false,
            tone,
        ));
    }
    keys.push(plain(
        &["Ha1"],
        "LIGHT 1",
        traced_down(dy, 97.0, 1690.0, 145.0, 52.0),
    ));
    keys.push(plain(
        &["RockerUp"],
        "+",
        traced_down(dy, 276.0, 1690.0, 80.0, 66.0),
    ));
    keys.push(plain(
        &["Ha2"],
        "PLUG 1",
        traced_down(dy, 392.0, 1690.0, 143.0, 52.0),
    ));
    keys.push(plain(
        &["Ha3"],
        "LIGHT 2",
        traced_down(dy, 97.0, 1772.0, 145.0, 52.0),
    ));
    keys.push(plain(
        &["RockerDown"],
        "−",
        traced_down(dy, 276.0, 1760.0, 80.0, 66.0),
    ));
    keys.push(plain(
        &["Ha4"],
        "PLUG 2",
        traced_down(dy, 392.0, 1772.0, 143.0, 52.0),
    ));
    let height = 1880.0 / 5.6 + dy;
    let (sx, sy, sw, sh) = screen;
    Design {
        width: 100.0,
        height,
        radius: 130.0 / 5.6,
        screen: Some(Rect::new(sx, sy, sw, sh)),
        decor,
        keys,
    }
}

/// Harmony Elite, Harmony 950 and the Harmony Pro 2400 Remote: one body, the screen on top,
/// the smart home keys at the bottom.
pub fn elite() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(elite_front)
}

/// Harmony Ultimate, Ultimate One, Ultimate Home and Touch: one body, measured from a photo of a
/// Harmony Ultimate. The screen sits in the middle: Off, the transport keys and the star and home
/// touch keys (which stay on the remote) above it; Exit and Menu, the D-pad between the volume and
/// channel rockers, Mute and Back, DVR, Guide and Info and the colour keys below it. No smart home
/// keys.
pub fn ultimate() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| {
        let (mut decor, mut keys) = (Vec::new(), Vec::new());
        keys.push(key(
            &["PowerOffActivity", "PwrOff"],
            "OFF",
            (15.0, 23.0, 14.0, 6.0),
            true,
            Tone::Power,
        ));
        keys.push(plain(&["Rewind"], "◀◀", (10.0, 35.0, 25.0, 10.0)));
        keys.push(key(
            &["Play"],
            "▶",
            (41.0, 34.0, 18.0, 12.0),
            false,
            Tone::Accent,
        ));
        keys.push(plain(&["FastForward"], "▶▶", (65.0, 35.0, 25.0, 10.0)));
        keys.push(plain(&["Record"], "●", (10.0, 49.0, 25.0, 10.0)));
        keys.push(plain(&["Pause"], "II", (41.0, 48.0, 18.0, 12.0)));
        keys.push(plain(&["Stop"], "■", (65.0, 49.0, 25.0, 10.0)));
        for (label, x) in [("★", 21.0), ("⌂", 63.0)] {
            decor.push(Decor {
                rect: Rect::new(x, 65.0, 16.0, 8.0),
                radius: 1.0,
                kind: DecorKind::TouchKey,
                caption: label,
            });
        }
        let screen = Rect::new(14.5, 80.0, 71.0, 90.0);
        keys.push(plain(&["Exit"], "EXIT", (12.0, 189.0, 30.0, 10.0)));
        keys.push(plain(&["Menu"], "MENU", (58.0, 189.0, 30.0, 10.0)));
        let cy = 225.0;
        dpad(&mut decor, &mut keys, (50.0, cy, 22.0), RF_DPAD);
        rocker(
            &mut decor,
            &mut keys,
            (9.0, cy - 19.0, 16.0, 38.0),
            &["VolumeUp", "VolUp"],
            &["VolumeDown", "VolDown"],
            "VOL",
        );
        rocker(
            &mut decor,
            &mut keys,
            (75.0, cy - 19.0, 16.0, 38.0),
            &["ChannelUp", "ChUp"],
            &["ChannelDown", "ChDown"],
            "CH",
        );
        // room under the rockers for their captions
        keys.push(plain(
            &["VolumeMute", "Mute"],
            "MUTE",
            (12.0, 254.0, 30.0, 10.0),
        ));
        keys.push(plain(
            &["Back", "PrevChannel"],
            "BACK",
            (58.0, 254.0, 30.0, 10.0),
        ));
        row3(
            &mut keys,
            270.0,
            10.0,
            22.0,
            [
                (&["Dvr"], "DVR"),
                (&["Guide"], "GUIDE"),
                (&["Info"], "INFO"),
            ],
        );
        colours(&mut keys, RF_COLOURS, 286.0, 12.0, 15.0);
        Design {
            width: 100.0,
            height: 318.0,
            radius: 32.0,
            screen: Some(screen),
            decor,
            keys,
        }
    })
}

/// The Companion's and the Smart Control's front, in the order the Android app's remote shells
/// have it: Off, the three activity keys, then the smart home keys (Companion) or the transport
/// keys (Smart Control), the colour keys, DVR, Guide and Info, Exit and Menu, the D-pad between
/// the rockers, Mute and Back, then the Companion's transport keys and the number pad.
fn harmony_keys(smart_home: bool) -> Design {
    let (mut decor, mut keys) = (Vec::new(), Vec::new());
    keys.push(key(
        &["PowerOffActivity", "PwrOff"],
        "OFF",
        (74.0, 10.0, 16.0, 16.0),
        true,
        Tone::Power,
    ));
    row3(
        &mut keys,
        32.0,
        14.0,
        24.0,
        [
            (&["MusicActivity"], "MUSIC"),
            (&["WatchTVActivity"], "TV"),
            (&["MovieActivity"], "MOVIE"),
        ],
    );
    let transport = |keys: &mut Vec<Key>, y: f32| {
        row3(
            keys,
            y,
            11.0,
            22.0,
            [
                (&["Rewind"], "◀◀"),
                (&["Play"], "▶"),
                (&["FastForward"], "▶▶"),
            ],
        );
        row3(
            keys,
            y + 16.0,
            11.0,
            22.0,
            [(&["Record"], "●"), (&["Pause"], "II"), (&["Stop"], "■")],
        );
    };
    let mut y = 54.0;
    if smart_home {
        // The Companion numbers down the lights column, then down the plugs column.
        decor.push(Decor {
            rect: Rect::new(8.0, y - 3.0, 84.0, 34.0),
            radius: 6.0,
            kind: DecorKind::Panel,
            caption: "",
        });
        keys.push(plain(&["Ha1"], "LIGHT 1", (12.0, y, 25.0, 12.0)));
        keys.push(plain(&["Ha3"], "PLUG 1", (63.0, y, 25.0, 12.0)));
        keys.push(plain(&["Ha2"], "LIGHT 2", (12.0, y + 16.0, 25.0, 12.0)));
        keys.push(plain(&["Ha4"], "PLUG 2", (63.0, y + 16.0, 25.0, 12.0)));
        rocker(
            &mut decor,
            &mut keys,
            (42.0, y, 16.0, 28.0),
            &["RockerUp"],
            &["RockerDown"],
            "",
        );
        y += 40.0;
    } else {
        transport(&mut keys, y);
        y += 34.0;
    }
    colours(&mut keys, RF_COLOURS, y, 12.0, 15.0);
    y += 12.0;
    row3(
        &mut keys,
        y,
        11.0,
        22.0,
        [
            (&["Dvr"], "DVR"),
            (&["Guide"], "GUIDE"),
            (&["Info"], "INFO"),
        ],
    );
    y += 16.0;
    keys.push(plain(&["Exit"], "EXIT", (12.0, y, 30.0, 11.0)));
    keys.push(plain(&["Menu"], "MENU", (58.0, y, 30.0, 11.0)));
    let cy = y + 44.0;
    dpad(&mut decor, &mut keys, (50.0, cy, 27.0), RF_DPAD);
    rocker(
        &mut decor,
        &mut keys,
        (8.0, cy - 25.0, 17.0, 50.0),
        &["VolumeUp", "VolUp"],
        &["VolumeDown", "VolDown"],
        "VOL",
    );
    rocker(
        &mut decor,
        &mut keys,
        (75.0, cy - 25.0, 17.0, 50.0),
        &["ChannelUp", "ChUp"],
        &["ChannelDown", "ChDown"],
        "CH",
    );
    y = cy + 38.0; // room under the rockers for their captions
    keys.push(plain(
        &["VolumeMute", "Mute"],
        "MUTE",
        (12.0, y, 30.0, 11.0),
    ));
    keys.push(plain(
        &["Back", "PrevChannel"],
        "BACK",
        (58.0, y, 30.0, 11.0),
    ));
    y += 18.0;
    if smart_home {
        transport(&mut keys, y);
        y += 34.0;
    }
    let pad: [[(&[&str], &str); 3]; 4] = [
        [
            (&["Number1"], "1"),
            (&["Number2"], "2"),
            (&["Number3"], "3"),
        ],
        [
            (&["Number4"], "4"),
            (&["Number5"], "5"),
            (&["Number6"], "6"),
        ],
        [
            (&["Number7"], "7"),
            (&["Number8"], "8"),
            (&["Number9"], "9"),
        ],
        [
            (&["NumberPlus"], "–"),
            (&["Number0"], "0"),
            (&["NumberEnter", "Enter"], "E"),
        ],
    ];
    for (i, row) in pad.into_iter().enumerate() {
        row3(&mut keys, y + i as f32 * 15.0, 11.0, 22.0, row);
    }
    Design {
        width: 100.0,
        height: y + 4.0 * 15.0 + 8.0,
        radius: 20.0,
        screen: None,
        decor,
        keys,
    }
}

pub fn companion() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| harmony_keys(true))
}

pub fn smart_control() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| harmony_keys(false))
}

/// A Google TV style Bluetooth remote: short, round-ended, app keys at the bottom.
pub fn bluetooth() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| {
        let (mut decor, mut keys) = (Vec::new(), Vec::new());
        keys.push(key(
            &["power"],
            "⏻",
            (14.0, 16.0, 16.0, 16.0),
            true,
            Tone::Power,
        ));
        keys.push(dot(&["input"], "INPUT", 78.0, 24.0, 16.0));
        keys.push(dot(&["assistant"], "MIC", 50.0, 44.0, 16.0));
        dpad(
            &mut decor,
            &mut keys,
            (50.0, 96.0, 32.0),
            [&["up"], &["down"], &["left"], &["right"], &["select"]],
        );
        keys.push(dot(&["back"], "BACK", 20.0, 146.0, 17.0));
        keys.push(dot(&["home"], "HOME", 50.0, 146.0, 17.0));
        keys.push(dot(&["settings"], "SET", 80.0, 146.0, 17.0));
        rocker(
            &mut decor,
            &mut keys,
            (12.0, 166.0, 20.0, 56.0),
            &["vol_up"],
            &["vol_down"],
            "VOL",
        );
        rocker(
            &mut decor,
            &mut keys,
            (68.0, 166.0, 20.0, 56.0),
            &["ch_up"],
            &["ch_down"],
            "CH",
        );
        keys.push(dot(&["mute"], "MUTE", 50.0, 178.0, 15.0));
        keys.push(dot(&["guide"], "GUIDE", 50.0, 202.0, 15.0));
        let app =
            |names, label, x: f32, y: f32| key(names, label, (x, y, 34.0, 13.0), false, Tone::App);
        keys.push(app(&["netflix"], "NETFLIX", 13.0, 234.0));
        keys.push(app(&["youtube"], "YOUTUBE", 53.0, 234.0));
        keys.push(app(&["prime_video"], "PRIME", 13.0, 252.0));
        keys.push(app(&["google_play"], "PLAY", 53.0, 252.0));
        colours(
            &mut keys,
            [&["red"], &["green"], &["yellow"], &["blue"]],
            274.0,
            14.0,
            14.0,
        );
        Design {
            width: 100.0,
            height: 296.0,
            radius: 50.0,
            screen: None,
            decor,
            keys,
        }
    })
}

/// The PS3 Blu-ray remote: long and slim, the number pad on top, the controller keys below.
pub fn ps3() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| {
        let (mut decor, mut keys) = (Vec::new(), Vec::new());
        keys.push(key(
            &["home"],
            "PS",
            (40.0, 8.0, 20.0, 14.0),
            true,
            Tone::Accent,
        ));
        keys.push(dot(&["eject"], "⏏", 84.0, 15.0, 13.0));
        let pad: [[(&[&str], &str); 3]; 4] = [
            [(&["1"], "1"), (&["2"], "2"), (&["3"], "3")],
            [(&["4"], "4"), (&["5"], "5"), (&["6"], "6")],
            [(&["7"], "7"), (&["8"], "8"), (&["9"], "9")],
            [(&["clear"], "CLEAR"), (&["0"], "0"), (&["time"], "TIME")],
        ];
        for (i, row) in pad.into_iter().enumerate() {
            row3(&mut keys, 30.0 + i as f32 * 14.0, 10.0, 22.0, row);
        }
        colours(
            &mut keys,
            [&["red"], &["green"], &["blue"], &["yellow"]],
            90.0,
            12.0,
            15.0,
        );
        let tri = |names, label, cx: f32| {
            key(
                names,
                label,
                (cx - 7.0, 102.0, 14.0, 14.0),
                true,
                Tone::Plain,
            )
        };
        keys.push(tri(&["triangle"], "△", 18.0));
        keys.push(tri(&["square"], "□", 39.0));
        keys.push(tri(&["back"], "○", 61.0));
        keys.push(tri(&["cross"], "✕", 82.0));
        let small = |names, label, x: f32, y: f32| plain(names, label, (x, y, 18.0, 9.0));
        keys.push(small(&["l2"], "L2", 10.0, 122.0));
        keys.push(small(&["l1"], "L1", 31.0, 122.0));
        keys.push(small(&["r1"], "R1", 51.0, 122.0));
        keys.push(small(&["r2"], "R2", 72.0, 122.0));
        keys.push(small(&["l3"], "L3", 10.0, 135.0));
        keys.push(small(&["selectbutton"], "SELECT", 31.0, 135.0));
        keys.push(small(&["start"], "START", 51.0, 135.0));
        keys.push(small(&["r3"], "R3", 72.0, 135.0));
        keys.push(plain(&["topmenu"], "TOP MENU", (8.0, 150.0, 30.0, 10.0)));
        keys.push(plain(&["popupmenu"], "POP UP", (62.0, 150.0, 30.0, 10.0)));
        dpad(
            &mut decor,
            &mut keys,
            (50.0, 190.0, 27.0),
            [&["up"], &["down"], &["left"], &["right"], &["select"]],
        );
        keys.push(plain(&["return"], "RETURN", (8.0, 226.0, 30.0, 10.0)));
        keys.push(plain(&["display"], "DISPLAY", (62.0, 226.0, 30.0, 10.0)));
        row3(
            &mut keys,
            242.0,
            10.0,
            22.0,
            [
                (&["subtitle"], "SUB"),
                (&["audio"], "AUDIO"),
                (&["angle"], "ANGLE"),
            ],
        );
        row3(
            &mut keys,
            260.0,
            11.0,
            22.0,
            [
                (&["previoustrack"], "|◀◀"),
                (&["play"], "▶"),
                (&["nexttrack"], "▶▶|"),
            ],
        );
        row3(
            &mut keys,
            276.0,
            11.0,
            22.0,
            [
                (&["rewind"], "◀◀"),
                (&["pause"], "II"),
                (&["fastforward"], "▶▶"),
            ],
        );
        row3(
            &mut keys,
            292.0,
            11.0,
            22.0,
            [
                (&["stepback"], "◀|"),
                (&["stop"], "■"),
                (&["stepforward"], "|▶"),
            ],
        );
        Design {
            width: 100.0,
            height: 314.0,
            radius: 16.0,
            screen: None,
            decor,
            keys,
        }
    })
}

/// Every name `hub_btstack/bt_remote.c` has for a key of the Bluetooth LE remote
/// (`keyboard_key_name` and `k_consumer_btns`), on its drawing or not. A key without a name is
/// sent as `consumer_0x00ab`.
pub const BLUETOOTH_NAMES: &[&str] = &[
    "up",
    "down",
    "left",
    "right",
    "select",
    "back",
    "home",
    "power",
    "input",
    "settings",
    "assistant",
    "vol_up",
    "vol_down",
    "mute",
    "ch_up",
    "ch_down",
    "guide",
    "info",
    "live_tv",
    "watchlist",
    "0",
    "1",
    "2",
    "3",
    "4",
    "5",
    "6",
    "7",
    "8",
    "9",
    "red",
    "green",
    "yellow",
    "blue",
    "netflix",
    "youtube",
    "prime_video",
    "google_play",
    "tv",
    "profile",
    "search",
    "rewind",
    "play_pause",
    "fast_forward",
    "record",
    "stop",
    "faves",
    "category",
    "server",
    "vod",
    "series",
    "pvr",
    "recall",
    "page_up",
    "page_down",
];

/// An RF remote of a model the Hub does not know: the keys every Harmony remote has.
pub fn generic() -> &'static Design {
    static D: OnceLock<Design> = OnceLock::new();
    D.get_or_init(|| {
        let (mut decor, mut keys) = (Vec::new(), Vec::new());
        row3(
            &mut keys,
            16.0,
            11.0,
            22.0,
            [
                (&["Menu"], "MENU"),
                (&["Guide"], "GUIDE"),
                (&["Info"], "INFO"),
            ],
        );
        dpad(&mut decor, &mut keys, (50.0, 62.0, 28.0), RF_DPAD);
        keys.push(dot(&["Back"], "BACK", 15.0, 98.0, 14.0));
        keys.push(dot(&["Exit"], "EXIT", 85.0, 98.0, 14.0));
        rocker(
            &mut decor,
            &mut keys,
            (9.0, 114.0, 18.0, 50.0),
            &["VolumeUp"],
            &["VolumeDown"],
            "VOL",
        );
        rocker(
            &mut decor,
            &mut keys,
            (73.0, 114.0, 18.0, 50.0),
            &["ChannelUp"],
            &["ChannelDown"],
            "CH",
        );
        keys.push(dot(&["VolumeMute"], "MUTE", 50.0, 126.0, 15.0));
        row3(
            &mut keys,
            176.0,
            11.0,
            22.0,
            [
                (&["Rewind"], "◀◀"),
                (&["Play"], "▶"),
                (&["FastForward"], "▶▶"),
            ],
        );
        row3(
            &mut keys,
            192.0,
            11.0,
            22.0,
            [(&["Record"], "●"), (&["Pause"], "II"), (&["Stop"], "■")],
        );
        Design {
            width: 100.0,
            height: 216.0,
            radius: 20.0,
            screen: None,
            decor,
            keys,
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const ALL: [Family; 8] = [
        Family::Elite,
        Family::Ultimate,
        Family::Companion,
        Family::SmartControl,
        Family::SmartKeyboard,
        Family::Bluetooth,
        Family::Ps3,
        Family::Generic,
    ];

    fn inside(r: Rect, d: &Design) -> bool {
        r.x >= 0.0 && r.y >= 0.0 && r.x + r.w <= d.width + 0.01 && r.y + r.h <= d.height + 0.01
    }

    fn overlap(a: Rect, b: Rect) -> bool {
        let e = 0.01;
        a.x + e < b.x + b.w && b.x + e < a.x + a.w && a.y + e < b.y + b.h && b.y + e < a.y + a.h
    }

    #[test]
    fn every_key_is_on_its_remote_and_none_overlap() {
        for f in ALL {
            let d = f.design();
            for k in &d.keys {
                assert!(inside(k.rect, d), "{f:?}: {:?} off the body", k.names);
                assert!(f == Family::SmartKeyboard || !k.names.is_empty(), "{f:?}");
            }
            for (i, a) in d.keys.iter().enumerate() {
                for b in &d.keys[i + 1..] {
                    assert!(
                        !overlap(a.rect, b.rect),
                        "{f:?}: {:?} on {:?}",
                        a.names,
                        b.names
                    );
                }
            }
            if let Some(s) = d.screen {
                assert!(inside(s, d), "{f:?}: screen");
                assert!(
                    d.keys.iter().all(|k| !overlap(k.rect, s)),
                    "{f:?}: a key on the screen"
                );
            }
        }
    }

    #[test]
    fn companion_lights_and_plugs_are_numbered_down_each_column() {
        let design = Family::Companion.design();
        for (name, label, x, y) in [
            ("Ha1", "LIGHT 1", 12.0, 54.0),
            ("Ha2", "LIGHT 2", 12.0, 70.0),
            ("Ha3", "PLUG 1", 63.0, 54.0),
            ("Ha4", "PLUG 2", 63.0, 70.0),
        ] {
            let key = design.key_for(name).unwrap();
            assert_eq!(key.label, label, "{name}");
            assert_eq!(key.rect, Rect::new(x, y, 25.0, 12.0), "{name}");
        }
    }

    #[test]
    fn fits_phone_and_desktop_in_both_orientations() {
        for f in ALL {
            let d = f.design();
            for (w, h) in [(254., 288.), (324., 300.), (710., 170.), (920., 460.)] {
                let (x, y) = d.fit(w, h);
                assert!(x <= w + 0.001 && y <= h + 0.001);
                assert!((x - w).abs() < 0.001 || (y - h).abs() < 0.001);
                assert!((x / y - d.aspect()).abs() < 0.001);
            }
            assert_eq!(d.fit(-1., 200.), (0., 0.));
        }
    }

    #[test]
    fn keyboard_letters_and_digits_remain_visible_on_a_small_phone() {
        let d = smart_keyboard();
        let (w, _) = d.fit(254., 288.);
        for k in &d.keys {
            if k.label.len() == 1 && k.label.as_bytes()[0].is_ascii_alphanumeric() {
                assert!(d.label_size(k, w / d.width) >= 5.5, "{}", k.label);
            }
        }
    }

    #[test]
    fn no_name_is_on_two_keys() {
        for f in ALL {
            let d = f.design();
            let mut names: Vec<&str> = d
                .keys
                .iter()
                .flat_map(|k| k.names.iter().copied())
                .collect();
            let all = names.len();
            names.sort_unstable();
            names.dedup();
            assert_eq!(names.len(), all, "{f:?}");
        }
    }

    #[test]
    fn companion_home_keys_are_numbered_down_each_column() {
        assert_eq!(
            Model::Companion.companion_home_label("Ha2"),
            Some("Light 2 · HA2")
        );
        assert_eq!(
            Model::Companion.companion_home_label("Ha3"),
            Some("Plug 1 · HA3")
        );
        assert_eq!(Model::Elite.companion_home_label("Ha2"), None);
        let key = |name| companion().key_for(name).unwrap();
        for (name, label) in [
            ("Ha1", "LIGHT 1"),
            ("Ha2", "LIGHT 2"),
            ("Ha3", "PLUG 1"),
            ("Ha4", "PLUG 2"),
        ] {
            assert_eq!(key(name).label, label);
        }
        assert_eq!(key("Ha1").rect.x, key("Ha2").rect.x);
        assert_eq!(key("Ha3").rect.x, key("Ha4").rect.x);
        assert!(key("Ha2").rect.x < key("Ha3").rect.x);
        assert!(key("Ha2").rect.y > key("Ha3").rect.y);
    }

    #[test]
    fn the_drawings_carry_the_hubs_key_names() {
        // the names the Hub reports (rf_keymap.c, bt_remote.c, bt_classic_input.c)
        for k in [
            "DirectionUp",
            "Select",
            "VolumeUp",
            "ChannelDown",
            "Play",
            "Menu",
            "Back",
        ] {
            assert!(Family::Elite.design().key_for(k).is_some(), "{k}");
            assert!(Family::Ultimate.design().key_for(k).is_some(), "{k}");
        }
        for k in [
            "PowerOffActivity",
            "Ha1",
            "Ha4",
            "RockerUp",
            "RockerDown",
            "Dvr",
            "Red",
        ] {
            assert!(Family::Elite.design().key_for(k).is_some(), "{k}");
        }
        assert!(Family::Ultimate.design().key_for("Ha1").is_none());
        assert!(Family::Ultimate
            .design()
            .key_for("PowerOffActivity")
            .is_some());
        for k in [
            "PowerOffActivity",
            "WatchTVActivity",
            "Ha1",
            "Ha4",
            "RockerUp",
            "Number0",
        ] {
            assert!(Family::Companion.design().key_for(k).is_some(), "{k}");
        }
        assert!(Family::SmartControl.design().key_for("Ha1").is_none());
        for k in ["Rewind", "Play", "Number0", "MusicActivity", "Guide"] {
            assert!(Family::SmartControl.design().key_for(k).is_some(), "{k}");
        }
        for k in ["up", "select", "vol_up", "netflix", "home", "back"] {
            assert!(Family::Bluetooth.design().key_for(k).is_some(), "{k}");
        }
        for k in [
            "triangle", "cross", "square", "back", "home", "select", "l1", "start", "1", "eject",
        ] {
            assert!(Family::Ps3.design().key_for(k).is_some(), "{k}");
        }
    }

    #[test]
    fn every_model_has_its_body() {
        use Model::*;
        assert_eq!(Model::from_rf_id("elite"), Elite);
        assert_eq!(Model::from_rf_id("950"), Harmony950);
        assert_eq!(Model::from_rf_id("pro_2400"), Pro2400);
        assert_eq!(Model::from_rf_id("ultimate_home"), UltimateHome);
        assert_eq!(Model::from_rf_id("touch"), Touch);
        assert_eq!(Model::from_rf_id("unknown"), Unknown);
        assert_eq!(Model::from_rf_id("something_new"), Unknown);
        for m in [Elite, Harmony950, Pro2400] {
            assert_eq!(m.family(), Family::Elite, "{m:?}");
        }
        for m in [Ultimate, UltimateOne, UltimateHome, Touch] {
            assert_eq!(m.family(), Family::Ultimate, "{m:?}");
        }
        for m in Model::ALL {
            // the touchscreen models have a screen, the others none
            let screen = matches!(m.family(), Family::Elite | Family::Ultimate);
            assert_eq!(m.family().has_screen(), screen, "{m:?}");
            assert!(!m.name().is_empty());
        }
    }

    #[test]
    fn touch_keys_are_on_the_body_and_clear_of_the_keys() {
        for f in [Family::Elite, Family::Ultimate] {
            let d = f.design();
            let touch: Vec<_> = d
                .decor
                .iter()
                .filter(|x| x.kind == DecorKind::TouchKey)
                .collect();
            assert_eq!(touch.len(), 2, "{f:?}");
            for t in touch {
                assert!(inside(t.rect, d), "{f:?}");
                assert!(d.keys.iter().all(|k| !overlap(k.rect, t.rect)), "{f:?}");
                assert!(!overlap(t.rect, d.screen.unwrap()), "{f:?}");
            }
        }
    }
}
