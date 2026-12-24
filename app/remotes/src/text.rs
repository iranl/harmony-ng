//! Every sentence of the remotes screen, so the setup app and the phone app say the same.

use crate::api::Problem;
use crate::{Battery, Kind, Remote};

/// Which app speaks, where the words differ.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Device {
    Computer,
    Phone,
}

impl Device {
    pub fn this(self) -> &'static str {
        match self {
            Self::Computer => "this computer",
            Self::Phone => "this phone",
        }
    }
}

/// A title and the sentence under it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Message {
    pub title: String,
    pub detail: String,
}

fn message(title: impl Into<String>, detail: impl Into<String>) -> Message {
    Message {
        title: title.into(),
        detail: detail.into(),
    }
}

/// This changes only the drawing for an unidentified RF slot.
pub fn layout_switch(remote: &Remote) -> Option<&'static str> {
    (remote.model == crate::Model::Unknown).then_some(
        if remote.family == crate::Family::SmartKeyboard {
            "Show remote"
        } else {
            "Show keyboard"
        },
    )
}

/// The start screen's choice and the line at the end of the install.
pub const START_CHOICE: (&str, &str) = (
    "Remote management",
    "See its remotes and each key you press. Pair or unpair one.",
);
pub const AFTER_INSTALL: (&str, &str) = (
    "Check your remotes",
    "Press a key on each remote: it lights up here when the Hub hears it.",
);

pub const HUB_QUESTION: &str = "Which Hub's remotes?";
pub const TITLE: &str = "Your remotes";

/// Under the title.
pub fn help(count: usize) -> String {
    match count {
        0 => "The Hub knows no remote yet.".to_owned(),
        _ => "Press a key on a remote: it lights up here, and the remote glows, when the Hub \
              hears it. Uncheck a remote the Hub should not listen to."
            .to_owned(),
    }
}

/// The empty list.
pub const NO_REMOTES: (&str, &str) = (
    "No remotes yet",
    "Pair a Harmony remote from the web UI's Remotes page, or a PS3 remote below.",
);

/// The line under a remote's name.
pub fn status_line(remote: &Remote) -> String {
    let link = match remote.kind {
        Kind::Rf { slot } => format!("Radio, slot {slot}"),
        Kind::Bluetooth | Kind::Ps3 => {
            if remote.connected {
                "Bluetooth, connected".to_owned()
            } else {
                "Bluetooth, asleep".to_owned()
            }
        }
    };
    match remote.battery {
        Some(Battery {
            percent,
            charging: true,
        }) => format!("{link} · battery {percent}%, charging"),
        Some(Battery { percent, .. }) => format!("{link} · battery {percent}%"),
        None => link,
    }
}

/// While a key of the remote is lit, or a while after.
pub const HEARD: &str = "Heard";

/// A key the drawing has no place for.
pub fn unplaced_key(name: &str) -> String {
    format!("Pressed: {name}")
}

/// The question before unchecking unpairs.
pub fn unpair_question(remote: &Remote, device: Device) -> Message {
    let again = match remote.kind {
        Kind::Rf { .. } => "pair it again from the web UI's Remotes page",
        Kind::Bluetooth => "pair it again from the web UI's Bluetooth page",
        Kind::Ps3 => "pair it again here",
    };
    message(
        format!("Unpair the {}?", remote.name),
        format!(
            "The Hub stops listening to it. To use it again, {again}. Nothing else changes on \
             the Hub or on {}.",
            device.this()
        ),
    )
}

/// The same question, short, for an app that asks on the remote's own card.
pub const UNPAIR_SHORT: (&str, &str) = (
    "Unpair this remote?",
    "The Hub stops listening to it until it is paired again.",
);

pub const UNPAIR: &str = "Unpair";
pub const KEEP: &str = "Keep it";
pub const UNPAIRING: &str = "Unpairing…";

pub fn unpaired(name: &str) -> String {
    format!("The {name} is unpaired.")
}

/// The PS3 remote's card.
pub const PS3_TITLE: &str = "Pair a PS3 Blu-ray remote";
pub const PS3_HOW: &str = "Hold START and ENTER on the remote together until its light blinks, \
                           then press Pair. The Hub looks for it for about ten seconds.";
pub const PS3_PAIR: &str = "Pair";
pub const PS3_LOOKING: &str = "The Hub is looking for the remote… keep holding START and ENTER.";
pub const PS3_PAIRED: &str = "The PS3 remote is paired. Press a key on it to see it here.";
pub const PS3_NOT_FOUND: (&str, &str) = (
    "The Hub did not find the remote",
    "Hold START and ENTER until its light blinks, keep it close to the Hub, then try again.",
);
pub const PS3_UNSUPPORTED: &str =
    "This Hub's Harmony-NG cannot pair a PS3 remote yet: update it first.";

/// A request that failed.
pub fn problem(problem: &Problem, doing: &str) -> Message {
    match problem {
        Problem::SignInNeeded => message(
            "Sign in as an admin",
            "The Hub shows its remotes only to an admin account. Sign in again.",
        ),
        Problem::NotSupported => message(
            "This Hub's Harmony-NG is too old for this",
            "Update it first, then try again.",
        ),
        Problem::BluetoothOff => message(
            "Bluetooth is off on the Hub",
            "Turn it on from the web UI's Bluetooth page, then try again.",
        ),
        Problem::Refused { message: m, .. } => {
            message(format!("The Hub did not {doing}"), m.clone())
        }
        Problem::BadAnswer(e) => message(
            "The Hub's answer was not understood",
            format!("{e}. Its Harmony-NG may be older than this app: update it first."),
        ),
    }
}

/// The live link to the Hub dropped.
pub fn link_lost(device: Device) -> Message {
    message(
        "Lost the link to the Hub",
        format!(
            "Keys pressed now do not show. {} tries again every few seconds.",
            match device {
                Device::Computer => "This app",
                Device::Phone => "The app",
            }
        ),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Family;

    #[test]
    fn the_status_line_says_link_and_battery_never_an_address() {
        let r = Remote {
            id: "x".into(),
            kind: Kind::Rf { slot: 2 },
            model: crate::Model::Companion,
            family: Family::Companion,
            name: "Harmony Companion".into(),
            touchscreen: None,
            battery: Some(Battery {
                percent: 60,
                charging: false,
            }),
            connected: true,
        };
        assert_eq!(status_line(&r), "Radio, slot 2 · battery 60%");
        let q = unpair_question(&r, Device::Phone);
        assert_eq!(q.title, "Unpair the Harmony Companion?");
        assert!(q.detail.contains("this phone"), "{}", q.detail);
    }
}
