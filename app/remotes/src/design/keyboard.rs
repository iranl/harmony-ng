//! US Harmony Smart Keyboard (Y-R0019). Layout from Logitech's Setup Guide,
//! pages 2 and 10. The legends describe the hardware, not a text input API.
use super::{key, plain, Decor, DecorKind, Design, Key, OnceLock, Rect, Tone};

/// Main rows are 14 units wide. Leave a gap around each cap.
fn row(keys: &mut Vec<Key>, y: f32, caps: &[(&'static str, f32)]) {
    let mut x = 15.;
    for &(label, units) in caps {
        let width = units * 30.;
        let (names, tone): (&'static [&'static str], _) = match label {
            "1" => (&["Number1"], Tone::Plain),
            "2" => (&["Number2"], Tone::Plain),
            "3" => (&["Number3"], Tone::Plain),
            "4" => (&["Number4"], Tone::Plain),
            "5" => (&["Number5"], Tone::Plain),
            "6" => (&["Number6"], Tone::Plain),
            "7" => (&["Number7"], Tone::Plain),
            "8" => (&["Number8"], Tone::Plain),
            "9" => (&["Number9"], Tone::Plain),
            "0" => (&["Number0"], Tone::Plain),
            "Tab" => (&["Tab"], Tone::Plain),
            "⌫" => (&["Backspace"], Tone::Plain),
            "Enter" => (&["NumberEnter", "Select"], Tone::Accent),
            "▲" => (&["DirectionUp", "UpArrow", "ChannelUp"], Tone::Accent),
            "▼" => (&["DirectionDown", "DownArrow", "ChannelDown"], Tone::Accent),
            "◀" => (&["DirectionLeft", "Home"], Tone::Accent),
            "▶" => (&["DirectionRight", "End"], Tone::Accent),
            // The coloured and Info legends use Fn. A letter never lights these.
            "C" => (&["Info"], Tone::Plain),
            "V" => (&["Green"], Tone::Green),
            "B" => (&["Red"], Tone::Red),
            "N" => (&["Yellow"], Tone::Yellow),
            "M" => (&["Blue"], Tone::Blue),
            _ => (&[], Tone::Plain),
        };
        keys.push(key(names, label, (x, y, width - 2., 28.), false, tone));
        x += width;
    }
    debug_assert_eq!(x, 435.);
}

pub fn smart_keyboard() -> &'static Design {
    static DESIGN: OnceLock<Design> = OnceLock::new();
    DESIGN.get_or_init(|| {
        let mut keys = vec![
            key(&[], "", (20., 17., 16., 16.), true, Tone::Plain),
            key(&[], "PC", (50., 17., 28., 16.), false, Tone::Accent),
            key(
                &["WatchTVActivity"],
                "TV",
                (80., 17., 28., 16.),
                false,
                Tone::Accent,
            ),
            key(
                &["MovieActivity"],
                "Film",
                (110., 17., 28., 16.),
                false,
                Tone::Accent,
            ),
            key(
                &["PowerOffActivity"],
                "Off",
                (155., 17., 29., 16.),
                true,
                Tone::Power,
            ),
        ];
        const MEDIA: &[(&[&str], &str)] = &[
            (&["Exit", "Escape"], "Esc"),
            (&["Guide"], "Guide"),
            (&["Dvr"], "DVR"),
            (&["Menu"], "Menu"),
            (&["Record"], "●"),
            (&["Stop"], "■"),
            (&["Pause"], "II"),
            (&["Rewind"], "◀◀"),
            (&["Play"], "▶"),
            (&["FastForward"], "▶▶"),
            (&["VolumeMute"], "Mute"),
            (&["VolumeDown"], "V−"),
            (&["VolumeUp"], "V+"),
            (&["Insert"], "Ins"),
            (&["Back", "Delete"], "Del"),
        ];
        for (i, (names, label)) in MEDIA.iter().enumerate() {
            keys.push(plain(names, label, (15. + i as f32 * 28., 50., 26., 18.)));
        }
        // The printed sizes of Tab and backslash balance the short backtick and Backspace.
        row(
            &mut keys,
            70.,
            &[
                ("~", 0.75),
                ("1", 1.),
                ("2", 1.),
                ("3", 1.),
                ("4", 1.),
                ("5", 1.),
                ("6", 1.),
                ("7", 1.),
                ("8", 1.),
                ("9", 1.),
                ("0", 1.),
                ("-", 1.),
                ("=", 1.),
                ("⌫", 1.25),
            ],
        );
        row(
            &mut keys,
            100.,
            &[
                ("Tab", 1.25),
                ("Q", 1.),
                ("W", 1.),
                ("E", 1.),
                ("R", 1.),
                ("T", 1.),
                ("Y", 1.),
                ("U", 1.),
                ("I", 1.),
                ("O", 1.),
                ("P", 1.),
                ("[", 1.),
                ("]", 1.),
                ("\\", 0.75),
            ],
        );
        row(
            &mut keys,
            130.,
            &[
                ("Caps", 1.5),
                ("A", 1.),
                ("S", 1.),
                ("D", 1.),
                ("F", 1.),
                ("G", 1.),
                ("H", 1.),
                ("J", 1.),
                ("K", 1.),
                ("L", 1.),
                (";", 1.),
                ("'", 1.),
                ("Enter", 1.5),
            ],
        );
        row(
            &mut keys,
            160.,
            &[
                ("Shift", 2.),
                ("Z", 1.),
                ("X", 1.),
                ("C", 1.),
                ("V", 1.),
                ("B", 1.),
                ("N", 1.),
                ("M", 1.),
                (",", 1.),
                (".", 1.),
                ("/", 1.),
                ("▲", 1.),
                ("Shift", 1.),
            ],
        );
        row(
            &mut keys,
            190.,
            &[
                ("Ctrl", 1.),
                ("Fn", 1.),
                ("Win", 1.),
                ("Alt", 1.),
                ("", 5.),
                ("Alt", 1.),
                ("Ctrl", 1.),
                ("◀", 1.),
                ("▼", 1.),
                ("▶", 1.),
            ],
        );

        // Touch surface and separate click buttons. No pointer reports are mapped.
        keys.push(plain(&[], "", (451., 133., 68., 33.)));
        keys.push(plain(&[], "", (521., 133., 58., 33.)));
        Design {
            width: 600.,
            height: 600. * 136. / 354.,
            radius: 29.,
            screen: None,
            decor: vec![Decor {
                rect: Rect::new(451., 50., 128., 81.),
                radius: 10.,
                kind: DecorKind::Rocker,
                caption: "",
            }],
            keys,
        }
    })
}
