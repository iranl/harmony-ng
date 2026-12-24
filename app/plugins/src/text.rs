//! Every sentence the plugin screens show, so the setup app and the phone app say the same
//! things. Where they differ (what "this" device is, whether it can read the Matter bridge's
//! log) a [`Device`] says which. Change the wording here, never in an app.

use crate::api::Problem;
use crate::{shown_size, Entry, Kind, NoRoom, Offer, Pairing, State};

/// Which app is speaking.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Device {
    /// The setup app on a computer, which may hold the Hub's SSH key.
    Computer,
    /// The phone app, which has no SSH.
    Phone,
}

impl Device {
    /// "this computer", "this phone".
    pub fn this(self) -> &'static str {
        match self {
            Self::Computer => "this computer",
            Self::Phone => "this phone",
        }
    }
}

/// A title and the sentence under it: a problem card, a notice, a screen's heading.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Message {
    pub title: String,
    pub detail: String,
}

impl Message {
    pub fn new(title: impl Into<String>, detail: impl Into<String>) -> Self {
        Self {
            title: title.into(),
            detail: detail.into(),
        }
    }
}

/// What was being done when the Hub said no: "The Hub did not <doing>".
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Doing {
    Answer,
    ListPlugins,
    SignIn,
    TurnOnSignIn,
    Install,
    Remove,
    Restart,
}

impl Doing {
    fn words(self) -> &'static str {
        match self {
            Self::Answer => "answer",
            Self::ListPlugins => "list its plugins",
            Self::SignIn => "sign you in",
            Self::TurnOnSignIn => "turn its sign-in on",
            Self::Install => "install it",
            Self::Remove => "remove it",
            Self::Restart => "restart it",
        }
    }
}

/// A sentence from a fragment: a capital first letter and a full stop.
pub fn sentence(text: &str) -> String {
    let mut chars = text.chars();
    let mut out: String = match chars.next() {
        Some(first) => first.to_uppercase().chain(chars).collect(),
        None => return String::new(),
    };
    if !out.ends_with('.') {
        out.push('.');
    }
    out
}

// The flow.

/// The flow's title, over its steps.
pub const FLOW_TITLE: &str = "Plugins for your Hub";
/// The flow's steps.
pub const STEPS: [&str; 3] = ["Hub", "Plugins", "Done"];

/// The choice that opens the library: the setup app's start screen.
pub fn start_choice() -> Message {
    Message::new(
        "Add plugins to a Hub",
        "Such as the Matter bridge for smart home apps. Install, update or remove \
         them; none is needed.",
    )
}

/// The optional step at the end of a Hub's setup.
pub fn after_setup(device: Device) -> Message {
    Message::new(
        "Add plugins? (optional)",
        match device {
            Device::Computer => {
                "Such as the Matter bridge for smart home apps. You can also add \
                 them later from this app's start screen."
            }
            Device::Phone => {
                "Such as the Matter bridge for smart home apps. You can also add \
                 them later from this app."
            }
        },
    )
}

/// The offer an app makes unasked for a built-in plugin the Hub lacks ([`crate::missing`]).
pub fn missing_offer(offer: &Offer) -> Message {
    match offer.pairing {
        Some(Pairing::Matter) => Message::new(
            "Add Matter support",
            "Add the Matter bridge to show your activities as switches and supported remote \
             keys as buttons in your home app.",
        ),
        None => Message::new(format!("Add {}", offer.name), offer.description.clone()),
    }
}

/// The Hub step: which Hub.
pub fn which_hub(device: Device) -> Message {
    Message::new(
        "Which Hub gets plugins?",
        format!(
            "A Hub that runs Harmony-NG, on the same network as {}.",
            device.this()
        ),
    )
}

// Sign-in.

pub const USER_NAME: &str = "User name";
pub const USER_NAME_HINT: &str = "admin, or an email address (letters, digits, . _ @ + -)";
pub const PASSWORD: &str = "Password";
pub const PASSWORD_HINT: &str = "Its password";
pub const PASSWORD_AGAIN: &str = "Password again";
pub const PASSWORD_AGAIN_HINT: &str = "The same";

/// The sign-in screen's heading, for a Hub with its sign-in off (`turn_on`) or on.
pub fn sign_in_heading(address: &str, turn_on: bool) -> Message {
    if turn_on {
        Message::new(
            "Turn on the Hub's sign-in",
            format!(
                "The Hub at {address} has no admin account yet. Keep the password somewhere safe."
            ),
        )
    } else {
        Message::new(
            "Sign in to your Hub",
            format!("The Hub at {address} asks for an admin account: the one of its web UI."),
        )
    }
}

/// The warning above the form when the Hub's sign-in is off.
pub fn sign_in_off() -> Message {
    Message::new(
        "Sign-in is off on this Hub",
        "Anyone on your network can change it, and a plugin runs with full rights on it, so the \
         Hub installs plugins only with sign-in on. Make its admin account here.",
    )
}

/// Under [`sign_in_off`]: what turning sign-in on changes for everything else that talks to the
/// Hub (each one without a credential gets `401` from then on).
pub fn sign_in_effects() -> Message {
    Message::new(
        "Everything else will need this account too",
        "Once sign-in is on, the Hub answers only what signs in. The web UI asks you to log in, \
         and the phone apps ask you to sign in once. Anything set up earlier, such as Home \
         Assistant or a script, stops working until you give it a key: make one with Connect \
         another app, after this. Keep the password somewhere safe, such as a password manager: \
         you will type it on each of them.",
    )
}

// Connect another app: an admin access token for a client that cannot sign in itself.

/// The card that opens it, at the end of the library.
pub fn connect_app_offer() -> Message {
    Message::new(
        "Home Assistant or a script?",
        "With sign-in on, an app on another computer needs a key to control the Hub. The Matter \
         bridge and the other plugins need none: they run on the Hub itself.",
    )
}
pub const CONNECT_APP: &str = "Connect another app";

/// The step's heading.
pub fn connect_app_heading() -> Message {
    Message::new(
        "Connect another app",
        "Make a key for one app, such as Home Assistant. It can do everything the admin account \
         can, so give each app its own key: you can then take one away without the others.",
    )
}
pub const APP_NAME: &str = "Which app is it for?";
pub const APP_NAME_HINT: &str = "For example Home Assistant";
pub const MAKE_KEY: &str = "Make the key";
pub const MAKING_KEY: &str = "Making the key…";
pub const COPY: &str = "Copy";
pub const COPIED: &str = "Copied";
pub const ANOTHER_KEY: &str = "Make another key";

/// The form, checked before anything is sent.
pub fn check_app_name(name: &str) -> Result<(), Message> {
    if name.trim().is_empty() {
        Err(Message::new(
            "Name the app",
            "The name tells the keys apart in the web UI, when you take one away.",
        ))
    } else if name.trim().chars().count() > 63 {
        Err(Message::new(
            "Use a shorter name",
            "The Hub keeps up to 63 characters.",
        ))
    } else {
        Ok(())
    }
}

/// Above the key, once made.
pub fn key_made(name: &str) -> Message {
    Message::new(
        "Copy the key now: it is shown only once",
        format!(
            "Paste it into {name}. The Hub keeps only a fingerprint of it, so neither the Hub nor \
             this app can show it again, and this app does not save it. Lost it? Make a new one, \
             and delete the old one in the web UI."
        ),
    )
}

/// Where the keys are listed, to take one away.
pub fn keys_in_web_ui() -> Message {
    Message::new(
        "To take a key away",
        "In the web UI: Settings › System & Services › Open System › User Accounts & Access \
         Control › Personal Access Tokens.",
    )
}

/// The form's button.
pub fn sign_in_button(turn_on: bool) -> &'static str {
    if turn_on {
        "Turn on sign-in"
    } else {
        "Sign in"
    }
}

/// While the sign-in runs.
pub fn signing_in(turn_on: bool) -> &'static str {
    if turn_on {
        "Turning sign-in on…"
    } else {
        "Signing in…"
    }
}

pub fn valid_username(username: &str) -> bool {
    let u = username.trim();
    !u.is_empty()
        && u.len() <= 63
        && u.bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'.' | b'@' | b'+' | b'-'))
}

/// The form, checked before anything is sent. A new account (`turn_on`) needs a valid username
/// (1–63 ASCII bytes from `[A-Za-z0-9_.@+-]`) and a password of 8 characters up to 128 bytes,
/// typed twice.
pub fn check_account(
    username: &str,
    password: &str,
    confirm: &str,
    turn_on: bool,
) -> Result<(), Message> {
    let trimmed = username.trim();
    let problem = if trimmed.is_empty() {
        Some(("Type a user name", "The account's name, such as admin."))
    } else if turn_on && !valid_username(trimmed) {
        Some((
            "Use a valid user name",
            "Use 1 to 63 letters, digits, '.', '_', '@', '+' or '-' (for example admin or an email address).",
        ))
    } else if !turn_on && (trimmed.len() > 63 || trimmed.chars().any(char::is_control)) {
        Some((
            "Use a valid user name",
            "User names have at most 63 characters.",
        ))
    } else if password.is_empty() {
        Some((
            "Type the password",
            "The sign-in needs the account's password.",
        ))
    } else if turn_on && password.chars().count() < 8 {
        Some((
            "Use a longer password",
            "At least 8 characters: the account can install software on the Hub.",
        ))
    } else if turn_on && (password.len() > 128 || password.contains(['\0', '\r', '\n'])) {
        Some((
            "Use a valid password",
            "Passwords can be up to 128 bytes without line breaks.",
        ))
    } else if turn_on && password != confirm {
        Some((
            "The two passwords differ",
            "Type the same password in both fields.",
        ))
    } else {
        None
    };
    match problem {
        Some((title, detail)) => Err(Message::new(title, detail)),
        None => Ok(()),
    }
}

// Problems.

/// The Hub could not be reached; `detail` is the app's own error.
pub fn no_answer(detail: &str) -> Message {
    Message::new(
        "The Hub did not answer",
        format!(
            "{}. Check that it is on and on this network, then try again.",
            sentence(detail).trim_end_matches('.')
        ),
    )
}

/// `/api/auth/me` answered 404: a Harmony-NG older than plugins.
pub fn no_plugin_support() -> Message {
    Message::new(
        "This Hub's Harmony-NG has no plugins",
        "It is older than the plugin support: update it first, from the start screen.",
    )
}

/// What the screens say about a [`Problem`].
pub fn problem(problem: &Problem, doing: Doing, device: Device) -> Message {
    match problem {
        Problem::SignInOff => Message::new(
            "The Hub's sign-in is off",
            "It installs plugins only with sign-in on, because a plugin runs with full rights on \
             the Hub. Go back and look at the Hub again to turn it on.",
        ),
        Problem::SignInNeeded => Message::new(
            "Signed out",
            "The Hub ended the session (after 24 hours, or a change of accounts). Sign in again.",
        ),
        Problem::WrongPassword => Message::new(
            "Wrong user name or password",
            "Use the account of the Hub's web UI, an admin. Letters are case-sensitive.",
        ),
        Problem::Locked { seconds } => Message::new(
            "Too many wrong passwords",
            format!(
                "The Hub waits {seconds} seconds before it takes another try from {}.",
                device.this()
            ),
        ),
        Problem::Refused { message, .. } => Message::new(
            format!("The Hub did not {}", doing.words()),
            sentence(message),
        ),
        Problem::BadAnswer(detail) => Message::new(
            "The Hub's answer was not understood",
            format!(
                "{} Its Harmony-NG may be older than this app: update it first.",
                sentence(detail)
            ),
        ),
    }
}

/// An install stopped by [`crate::fits`]: nothing was sent.
pub fn no_room(name: &str, no_room: NoRoom) -> Message {
    Message::new(
        format!("Not enough room on the Hub for {name}"),
        format!(
            "It needs {} free and the Hub has {}. Remove a plugin you do not use, or the custom \
             icons you uploaded, then try again. Nothing was changed.",
            shown_size(no_room.need),
            shown_size(no_room.free)
        ),
    )
}

// The library.

/// The library's heading.
pub fn library_heading() -> Message {
    Message::new(
        "Add plugins to your Hub?",
        "Plugins add to what the Hub does; none is needed. The Hub downloads each one itself and \
         checks it against its published checksum before it installs it.",
    )
}

pub const HUB: &str = "Hub";
pub const FREE_FOR_PLUGINS: &str = "Free for plugins";

pub fn kind_label(kind: Kind) -> &'static str {
    match kind {
        Kind::Device => "Device plugins",
        Kind::Remote => "Remote plugins",
    }
}

pub const PLUGIN_CHOICES: &str =
    "Choose the devices your Hub controls or the remotes you use to control it.";
pub const ALL_DEVICE_PLUGINS: &str = "All device plugins";
pub const OPEN_REMOTES: &str = "Open Remotes";
pub const REMOTE_INSTALLED: &str = "Open Remotes to pair a supported remote and test its buttons.";
pub const REMOTE_AFTER_SETUP: &str =
    "After setup, choose Remotes to pair a supported remote and test its buttons.";

pub const PS3_READY: &str = "PS3 Blu-ray remote support is ready.";
pub const PS3_NAME: &str = "PS3 Blu-ray remote";
const PS3_PRESERVED: &str =
    "Your Hub includes this plugin. Existing pairings and button assignments are kept.";
const PS3_STOPPED: &str =
    "This plugin is on your Hub but turned off. Existing pairings and button assignments are kept.";
pub const PS3_REMOVED: &str =
    "PS3 remote support removed. Add it again from Remote plugins to use your saved pairing and buttons again.";
const PS3_RESTORE: &str = "Restore PS3 remote support";
const PS3_ENABLE: &str = "Enable PS3 remote support";

/// The button and the line above it for a PS3 remote plugin that is not running.
pub fn ps3_activate(action: crate::BundledAction) -> (&'static str, &'static str) {
    match action {
        crate::BundledAction::Restore => (PS3_RESTORE, PS3_PRESERVED),
        crate::BundledAction::Enable => (PS3_ENABLE, PS3_STOPPED),
    }
}

pub fn remote_plugins(empty: bool) -> Message {
    Message::new(
        if empty {
            "No remote plugins listed for this Hub"
        } else {
            "Remotes that control your Hub"
        },
        "Install a remote’s plugin here, then open Remotes to pair it and test its buttons. \
         Older Hub firmware can pair a PS3 Blu-ray remote without a plugin.",
    )
}

/// An empty library.
pub fn nothing_to_show() -> Message {
    Message::new(
        "No plugins to show",
        "The Hub lists none, and its repositories did not answer.",
    )
}

/// The line under a plugin's name: its version and state.
pub fn row_line(entry: &Entry) -> String {
    let offered = entry.offer.as_ref().map(|o| o.version.as_str());
    let installed = entry
        .installed
        .as_ref()
        .map(|i| i.version.as_str())
        .unwrap_or_default();
    if entry.kind() == Some(Kind::Remote) {
        if let Some(p) = entry.installed.as_ref().filter(|_| entry.offer.is_none()) {
            let state = if !p.compatible {
                "Incompatible"
            } else if !p.enabled {
                "Disabled"
            } else if !p.running {
                "Stopped"
            } else {
                "Active"
            };
            return format!("{state} · version {installed}");
        }
    }
    match (entry.state(), offered) {
        (State::Available, Some(v)) => format!("Version {v} · not installed"),
        (State::Current, _) => format!("Installed, version {installed}"),
        (State::UpdateAvailable { installed }, Some(v)) => {
            format!("Installed, version {installed} · {v} is available")
        }
        (State::InstalledOnly, _) => {
            format!("Installed, version {installed} · not offered by any catalog")
        }
        (State::OtherSource { installed }, Some(v)) => format!(
            "Installed from another source, version {installed} · the catalog's {} {v} is a \
             different plugin with the same id",
            entry
                .offer
                .as_ref()
                .map(|o| o.name.as_str())
                .unwrap_or_default()
        ),
        _ => String::new(),
    }
}

/// Why the Hub cannot run an offer, when it cannot.
pub fn incompatible(entry: &Entry) -> Option<String> {
    entry.offer.as_ref().filter(|o| !o.compatible).map(|o| {
        sentence(
            o.incompatible_reason
                .as_deref()
                .unwrap_or("This Hub cannot run it."),
        )
    })
}

pub const INSTALL: &str = "Install";
pub const UPDATE: &str = "Update";
pub const REMOVE: &str = "Remove";
pub const BACK: &str = "Back";
pub const DONE: &str = "Done";
/// The last button when the library was opened from the end of a Hub's setup.
pub const FINISH: &str = "Finish";
pub const MORE_PLUGINS: &str = "More plugins";

/// The install button of an entry, if it has one.
pub fn install_button(entry: &Entry) -> Option<&'static str> {
    match entry.state() {
        State::Available => Some(INSTALL),
        State::UpdateAvailable { .. } => Some(UPDATE),
        _ => None,
    }
}

pub const INSTALLING: &str = "The Hub downloads and installs it (up to two minutes)…";
pub const REMOVING: &str = "Removing…";

/// Warn before confirmation and distinguish deleting a profile from unpairing a remote.
pub fn removal_warning(id: &str) -> &'static str {
    match id {
        crate::matter::MATTER_ID => "Removing Matter deletes saved home connections. You’ll need to pair your home again.",
        crate::PS3_BD_REMOTE_ID => "Removing this profile stops PS3 remote control and deletes the plugin’s saved data. The Hub keeps its Bluetooth pairings and button assignments.",
        _ => "Removing this plugin deletes its saved settings and pairing data. You may need to pair again after reinstalling.",
    }
}

/// After a removal.
pub fn removed(name: &str) -> String {
    format!("{name} was removed. Reinstalling may require pairing again.")
}

// After an install.

pub const PLUGIN: &str = "Plugin";
pub const VERSION: &str = "Version";

/// The last step's heading.
pub fn done(pairing: Option<Pairing>, updated: bool) -> Message {
    match (pairing, updated) {
        (Some(Pairing::Matter), true) => Message::new(
            "The Matter bridge is updated",
            "Your saved pairings are intact. Check your home app again within a minute.",
        ),
        (Some(Pairing::Matter), false) => matter_heading(),
        (None, updated) => Message::new(
            if updated {
                "The plugin is updated"
            } else {
                "The plugin is installed"
            },
            "It runs on the Hub now. Its settings are on the web UI's Plugins page.",
        ),
    }
}

// --- What do you have? -----------------------------------------------------------------------

/// Above the choice of things, in the library.
pub fn what_do_you_have() -> Message {
    Message::new(
        "What should the Hub control?",
        "Pick your devices to see matching plugins first. Infrared devices need no plugin.",
    )
}

/// A thing's name on its choice.
pub fn thing_name(thing: crate::devices::Thing) -> &'static str {
    use crate::devices::Thing::*;
    match thing {
        Ps5 => "PlayStation 5",
        Ps4 => "PlayStation 4",
        Switch2 => "Nintendo Switch 2",
        AppleTv => "Apple TV",
        Roku => "Roku",
        AndroidTv => "Android TV / Google TV",
        FireTv => "Fire TV",
        LgTv => "LG TV",
        SamsungTv => "Samsung TV",
        SonyTv => "Sony TV",
        WakeComputer => "A PC or NAS to wake",
        SmartHome => "Smart home",
    }
}

/// A line under a thing's plugins, when it needs one.
pub fn thing_note(thing: crate::devices::Thing) -> Option<Message> {
    use crate::devices::Thing::*;
    match thing {
        FireTv => Some(Message::new(
            "Fire TV works without a plugin",
            "The Hub controls a Fire TV itself, over Bluetooth or IR: add it as a device on \
             the web UI's Devices page.",
        )),
        Ps5 => Some(Message::new(
            "Three plugins, for different things",
            "PS5 Remote Play controls the console over your network. PS5 BT Wake wakes it from \
             rest over Bluetooth. AVA1 is only for a jailbroken console; most people do not \
             need it.",
        )),
        _ => None,
    }
}

/// A suggested plugin's role.
pub fn role_name(role: crate::devices::Role) -> &'static str {
    use crate::devices::Role::*;
    match role {
        Recommended => "Recommended",
        Optional => "Optional",
        Advanced => "Advanced",
    }
}

/// A suggested row's line: its role and what it does, unless the plugin on the Hub under its id
/// is another one (then its own description shows, and nothing is recommended about it).
pub fn suggested_line(entry: &Entry, s: &crate::devices::Suggestion) -> Option<String> {
    if matches!(entry.state(), State::OtherSource { .. }) {
        return None;
    }
    Some(format!("{} · {}", role_name(s.role), suggestion_line(s)))
}

/// What a suggested plugin does for its thing.
pub fn suggestion_line(s: &crate::devices::Suggestion) -> &'static str {
    use crate::devices::Thing;
    match (s.id, s.thing) {
        ("ps5-remote", _) => "Controls it over your network: menus, apps and power (Remote Play).",
        ("ps5-wake", _) => {
            "Wakes it from rest over Bluetooth. You type its and a controller's \
             Bluetooth addresses, read once on a PC with the controller plugged in by USB."
        }
        ("ps5-ava", _) => {
            "Only for a jailbroken PS5 running ps5upload. A normal console does \
             not need it."
        }
        ("switch2-wake", _) => "Wakes it from sleep over Bluetooth, as its controller does.",
        ("apple-tv", _) => "Controls it over your network, paired with a PIN it shows.",
        ("roku-ecp", _) => "Controls it over your network; no pairing.",
        ("android-tv", Thing::SonyTv) => {
            "For a Sony Google TV: controls it as an Android TV, \
             paired with a code it shows."
        }
        ("android-tv", _) => "Controls it over your network, paired with a code the TV shows.",
        ("lg-webos", _) => "Controls it over your network; you accept the Hub on the TV once.",
        ("samsung-tv", _) => "Controls it over your network; you allow the Hub on the TV once.",
        ("sony-bravia", _) => "Controls it over your network, with a key you set on the TV.",
        ("wol", _) => "Wakes it with a Wake-on-LAN packet; the Hub finds its MAC address.",
        (crate::matter::MATTER_ID, _) => "Control activities from your Matter home apps.",
        _ => "",
    }
}

/// Above the full list, once things are picked.
pub const ALL_PLUGINS: &str = "All plugins";

/// A suggested plugin's name, for a row the Hub's marketplace does not offer.
pub fn plugin_name(id: &str) -> &str {
    match id {
        "ps5-remote" => "PS5 Remote Play",
        "ps5-wake" => "PS5 BT Wake",
        "ps5-ava" => "PS5 (AVA1 / ps5upload)",
        "switch2-wake" => "Nintendo Switch 2 BT Wake",
        "apple-tv" => "Apple TV (network)",
        "roku-ecp" => "Roku ECP",
        "android-tv" => "Android TV / Google TV Remote",
        "lg-webos" => "LG webOS",
        "samsung-tv" => "Samsung Tizen",
        "sony-bravia" => "Sony Bravia",
        "wol" => "Wake-on-LAN",
        crate::matter::MATTER_ID => "Matter bridge",
        other => other,
    }
}

/// A suggested plugin the Hub does not offer.
pub fn not_offered(official_listed: bool) -> &'static str {
    if official_listed {
        "The Hub could not get it from the official plugin repository just now: check that it \
         reaches the internet, then look again."
    } else {
        "It comes from the official plugin repository, which is not in the Hub's list of \
         plugin sources."
    }
}

/// The offer to add the official repository, when the Hub's list lacks it.
pub fn add_repository_offer() -> Message {
    Message::new(
        "Add the official plugin repository?",
        "These plugins come from Harmony-NG/harmony-ng-plugins, the Hub's usual plugin source, but \
         its list does not have it. Adding it changes only that list; nothing is installed.",
    )
}
pub const ADD_REPOSITORY: &str = "Add it";
pub const ADDING_REPOSITORY: &str = "Adding the repository…";

// --- A device's setup --------------------------------------------------------------------

/// On an installed plugin's row: set up a device it controls.
pub const SET_UP_DEVICE: &str = "Set up a device";

/// The device setup's heading.
pub fn device_heading(display_name: &str) -> Message {
    Message::new(
        format!("Add your {display_name} to the Hub"),
        "Fill in what the plugin needs, pair it if it asks to, then add it: it becomes a \
         device on the Hub, ready for your activities.",
    )
}

pub const DEVICE_NAME: &str = "Name on the Hub";
pub const DEVICE_NAME_HINT: &str = "As the Hub and its remote will show it";
pub const MORE_SETTINGS: &str = "More settings";
pub const FEWER_SETTINGS: &str = "Fewer settings";

/// Help for a plugin's settings, where the web UI's labels are not enough.
pub fn device_help(id: &str) -> Option<&'static str> {
    match id {
        "sony-bravia" => Some(
            "On the TV, open Settings › Network › Home network › IP control. Set Authentication \
             to Normal and Pre-Shared Key, choose a key, and type the same key here.",
        ),
        "roku-ecp" => Some(
            "If the Roku ignores the Hub: on the Roku, Settings › System › Advanced system \
             settings › Control by mobile apps, set Network access to Default.",
        ),
        "ps5-remote" => Some(
            "The PSN account ID is your account's number (the plugin's guide says how to find \
             it). The PIN comes from the PS5: Settings › System › Remote Play › Link Device.",
        ),
        "ps5-wake" => Some(
            "Read both Bluetooth addresses once on a PC, with the controller plugged in by USB \
             (the plugin's get_ps_mac.py). The controller must be one paired with the console.",
        ),
        "switch2-wake" => Some("Find Switch 2 fills in these addresses from its controller."),
        "wol" => Some(
            "Type the device's IP address and press Find MAC while it is on, or type its MAC \
             address yourself. Wake-on-LAN must be on in its settings.",
        ),
        "apple-tv" | "android-tv" | "lg-webos" | "samsung-tv" => {
            Some("Give the TV a fixed address in your router, so the Hub always finds it.")
        }
        _ => None,
    }
}

/// The pairing's button, from the manifest.
pub fn pair_button(spec: &crate::pair::PairSpec) -> String {
    spec.button_label
        .clone()
        .unwrap_or_else(|| "Pair".to_owned())
}

/// Above the code field.
pub fn code_prompt(spec: &crate::pair::PairSpec) -> String {
    spec.prompt
        .clone()
        .unwrap_or_else(|| "Type the code the device shows:".to_owned())
}

pub const CODE: &str = "Code";
pub const SEND_CODE: &str = "Send the code";
pub const PAIRING: &str = "Pairing…";

/// While a `confirm` or `listen` pairing waits.
pub fn pairing_wait(spec: &crate::pair::PairSpec) -> Message {
    Message::new(
        match spec.kind {
            crate::pair::PairKind::Confirm => {
                "Waiting for the device: accept the Hub on its screen"
            }
            _ => "Listening…",
        },
        spec.instructions.clone().unwrap_or_default(),
    )
}

/// The pairing worked. A `listen` one found settings rather than pairing.
pub fn paired(kind: crate::pair::PairKind) -> Message {
    match kind {
        crate::pair::PairKind::Listen => Message::new(
            "Found",
            "What it found is filled in above. Add it to the Hub to use it in your activities.",
        ),
        _ => Message::new(
            "Paired",
            "The plugin can control it now. Add it to the Hub to use it in your activities.",
        ),
    }
}

/// The pairing did not work.
pub fn pair_failed(said: Option<&str>) -> Message {
    Message::new(
        "The pairing did not work",
        match said {
            Some(s) => sentence(s),
            None => "The device did not answer in time. Check that it is on and on the same \
                     network as the Hub, then try again."
                .to_owned(),
        },
    )
}

/// Before the device can be added.
pub fn device_missing(label: &str) -> Message {
    Message::new(
        "One thing is missing",
        format!("Fill in \u{201c}{label}\u{201d} first."),
    )
}

pub const ADD_DEVICE: &str = "Add to the Hub";
pub const ADDING_DEVICE: &str = "Adding…";

/// The device was added.
pub fn device_added(name: &str) -> Message {
    Message::new(
        format!("{name} is on the Hub"),
        "Add it to your activities on the web UI's Activities page, or set up another device.",
    )
}
pub const ANOTHER_DEVICE: &str = "Set up another";

/// The Matter pairing screen's heading.
pub fn matter_heading() -> Message {
    Message::new(
        "Add your Hub to your home app",
        "Choose your home app to pair the bridge. Each Harmony activity appears as a switch.",
    )
}

/// Apps with Matter setup guidance. Compatibility varies by controller.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HomeApp {
    Apple,
    Google,
    Alexa,
    HomeAssistant,
}

impl HomeApp {
    pub const ALL: [Self; 4] = [Self::Apple, Self::Google, Self::Alexa, Self::HomeAssistant];

    pub fn name(self) -> &'static str {
        match self {
            Self::Apple => "Apple Home",
            Self::Google => "Google Home",
            Self::Alexa => "Amazon Alexa",
            Self::HomeAssistant => "Home Assistant",
        }
    }
}

/// Above the choice of home app.
pub const WHICH_HOME_APP: &str = "Which home app do you use?";
/// The label of the code under the QR code.
pub const SETUP_CODE: &str = "Setup code";
/// While the codes are read from the bridge.
pub const READING_CODE: &str = "Reading the bridge's code…";
/// Under the QR code, on a computer.
pub const SCAN_HINT: &str = "Scan it with your phone's home app.";

/// How to add the bridge in `app`, numbered steps. On a phone the QR code cannot be scanned (it
/// is on the same screen), so the steps say to type the code.
pub fn home_steps(app: HomeApp, device: Device) -> Vec<String> {
    let code = if device == Device::Computer {
        "Scan the QR code. If a manual code is shown, you can type it instead."
    } else {
        "Choose manual entry and type the setup code shown here."
    };
    let steps = match app {
        HomeApp::Apple => [
            "On your iPhone or iPad, open Home and choose + → Add Accessory.",
            code,
            "If Apple flags an uncertified accessory, check that it’s your Harmony bridge before continuing.",
            "Assign a room, then look for your Harmony activities as switches.",
        ],
        HomeApp::Google => [
            "In Google Home Developer Console, add a Matter integration. Choose Control Bridge, vendor 0xFFF1 and product 0x8001.",
            "With your Google Matter hub online, use the same account in Google Home. Choose Devices → Add → Matter-enabled device.",
            code,
            "Choose your home and room. Check for the activity switches in Devices.",
        ],
        HomeApp::Alexa => [
            "Alexa support is experimental. Use a compatible Matter-enabled Echo or eero on your home network.",
            "In Alexa, choose Devices → + → Add Device → Matter and confirm.",
            code,
            "Complete setup and check Devices for your Harmony activities.",
        ],
        HomeApp::HomeAssistant => [
            "In Home Assistant, add the Matter integration under Settings → Devices & services. Check that Matter Server is running.",
            "On your phone, open Home Assistant Companion → Settings → Connectivity → Matter → Add device.",
            "Choose “No, it’s new” for this first pairing.",
            code,
        ],
    };
    steps.into_iter().map(String::from).collect()
}

impl HomeApp {
    /// Only the existing controller can authorize an additional Matter fabric.
    pub fn share_from(self) -> &'static str {
        match self {
            Self::Apple => "In Apple Home, open the bridge settings and choose Turn On Pairing Mode. Copy the temporary code.",
            Self::Google => "In Google Home, open the device settings → Linked Matter apps & services. Choose Use pairing code.",
            Self::Alexa => "In Alexa, open the device settings → Other Assistants and Apps. If offered, generate a new pairing code.",
            Self::HomeAssistant => "In Home Assistant, go to Settings → Connectivity → Matter → Devices. Select the bridge and choose Share device twice.",
        }
    }

    /// Do this before asking the existing app for a time-limited sharing code.
    pub fn prepare_sharing(self) -> Option<&'static str> {
        match self {
            Self::HomeAssistant => Some("In Home Assistant, check Settings → Devices & services. Add Matter if needed and check that Matter Server is running."),
            Self::Google => Some("In Google Home Developer Console, add a Matter integration for Control Bridge, vendor 0xFFF1 and product 0x8001. Keep your Google Matter hub online."),
            Self::Alexa => Some("Alexa support is experimental. Check that your Echo or eero supports Matter."),
            Self::Apple => None,
        }
    }

    pub fn share_to(self) -> &'static str {
        match self {
            Self::Apple => "In Apple Home, choose + → Add Accessory → More Options. Select the bridge and enter the temporary code.",
            Self::Google => "In Google Home, choose Devices → Add → Matter-enabled device. Enter the temporary code using the same account as your project.",
            Self::Alexa => "In Alexa, choose Devices → + → Add Device → Matter → Yes. Choose Try Numeric Code Instead and enter the temporary code.",
            Self::HomeAssistant => "Open Home Assistant Companion → Settings → Connectivity → Matter → Add device. Choose “Yes, it’s already in use”, select the existing app and use its temporary code.",
        }
    }

    pub fn pairing_help(self) -> &'static str {
        match self {
            Self::Apple => "Allow Home to use the local network. If you already added this bridge to another app, use that app’s sharing option.",
            Self::Google => "Check that your Google Matter hub is online. Use an account on the bridge’s developer project. An uncertified device may be rejected.",
            Self::Alexa => "Check that your Echo or eero supports Matter. Alexa may reject an uncertified bridge. You can try another controller without resetting the Hub.",
            Self::HomeAssistant => "Check Settings → Devices & services → Matter. On Home Assistant OS, the default setup installs Matter Server. If you run it separately, check the server connection.",
        }
    }
}

/// How the pairing stands, under the steps.
pub fn pairing_status(status: crate::matter::Status, minutes_left: Option<u64>) -> Message {
    use crate::matter::Status;
    match status {
        Status::Unknown => Message::new(
            "Checking the bridge…",
            "This screen asks the Hub every few seconds whether the bridge has joined a home.",
        ),
        Status::Waiting => match minutes_left {
            Some(0) => Message::new(
                "The 15 minutes have passed",
                "The bridge accepts a home only for 15 minutes after it starts. Start pairing \
                 again, then add it in your home app.",
            ),
            Some(n) => Message::new(
                "Waiting for your home app",
                format!(
                    "The bridge accepts a home for {n} more minute{}. This screen notices when \
                     it joins.",
                    if n == 1 { "" } else { "s" }
                ),
            ),
            None => Message::new(
                "Waiting for your home app",
                "The bridge accepts a home for 15 minutes after it starts. If your home app \
                 cannot find it, start pairing again. This screen notices when it joins.",
            ),
        },
        Status::JustPaired => Message::new(
            "New Matter pairing detected",
            "Check your home app for the activity switches. It can take a minute for them to appear.",
        ),
        Status::AlreadyPaired => Message::new(
            "Matter is already paired",
            "Keep your current connection. To add another app, get a temporary sharing code from one that already controls this bridge.",
        ),
    }
}

/// Restarts the bridge, which opens the 15 minutes again.
pub const PAIR_AGAIN: &str = "Start pairing again";
pub const PAIRING_AGAIN: &str = "Restarting the bridge…";
/// Under that button.
pub const PAIR_AGAIN_DETAIL: &str =
    "Restarts the bridge on the Hub: it accepts a home for 15 more minutes. The code stays the same.";
/// On the library's row of an installed Matter bridge.
pub const PAIR: &str = "Add to home app";

/// When the codes cannot be read.
pub fn no_codes(device: Device) -> Message {
    match device {
        Device::Computer => Message::new(
            "This computer cannot read the bridge's code",
            "It needs the Hub's SSH key, which the install leaves on the computer that set up \
             the Hub. Open this screen in the setup app on that computer.",
        ),
        Device::Phone => Message::new(
            "This phone cannot read the bridge's code",
            "Only the computer that set up the Hub holds its SSH key. Open Plugins in the \
             Harmony-NG setup app on that computer: it shows the QR code and the setup code.",
        ),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::built_in;
    use crate::tests::{installed, offer};

    #[test]
    fn the_account_is_checked_before_anything_is_sent() {
        assert_eq!(check_account("admin", "pw", "", false), Ok(()));
        assert_eq!(
            check_account(" ", "pw", "", false).unwrap_err().title,
            "Type a user name"
        );
        assert_eq!(
            check_account("admin", "short", "short", true)
                .unwrap_err()
                .title,
            "Use a longer password"
        );
        assert_eq!(
            check_account("admin", "long enough", "long enougj", true)
                .unwrap_err()
                .title,
            "The two passwords differ"
        );
        assert_eq!(
            check_account("admin", "long enough", "long enough", true),
            Ok(())
        );
    }

    #[test]
    fn rows_say_version_and_state() {
        let available = Entry {
            offer: Some(offer("x", "1.1.0")),
            installed: None,
        };
        assert_eq!(row_line(&available), "Version 1.1.0 · not installed");
        assert_eq!(install_button(&available), Some("Install"));
        let update = Entry {
            offer: Some(offer("x", "1.1.0")),
            installed: Some(installed("x", "1.0.0")),
        };
        assert_eq!(
            row_line(&update),
            "Installed, version 1.0.0 · 1.1.0 is available"
        );
        assert_eq!(install_button(&update), Some("Update"));
        let only = Entry {
            offer: None,
            installed: Some(installed("x", "1.0.0")),
        };
        assert_eq!(
            row_line(&only),
            "Installed, version 1.0.0 · not offered by any catalog"
        );
        assert_eq!(install_button(&only), None);
    }

    #[test]
    fn the_devices_differ_only_where_they_must() {
        let locked = Problem::Locked { seconds: 2 };
        assert!(problem(&locked, Doing::SignIn, Device::Phone)
            .detail
            .ends_with("from this phone."));
        let refused = Problem::Refused {
            status: 400,
            message: "currently in use by device 'Lamp'".into(),
        };
        let m = problem(&refused, Doing::Remove, Device::Computer);
        assert_eq!(m.title, "The Hub did not remove it");
        assert_eq!(m.detail, "Currently in use by device 'Lamp'.");
        assert!(no_codes(Device::Computer).detail.contains("SSH key"));
        assert!(no_codes(Device::Phone).title.contains("phone"));
    }

    #[test]
    fn every_suggestion_says_what_it_does() {
        use crate::devices::{suggestions, Thing};
        for s in suggestions(&Thing::ALL) {
            assert!(!suggestion_line(&s).is_empty(), "{s:?}");
        }
        assert!(thing_note(Thing::FireTv)
            .unwrap()
            .title
            .contains("without a plugin"));
        {
            // a plugin of another source under a suggested id: no Update, no recommendation
            let mut ours = crate::tests::installed("apple-tv", "0.2.0");
            ours.manifest = Some(crate::Manifest {
                homepage: Some("https://github.com/avias8/apple-tv-companion".to_owned()),
                ..crate::Manifest::default()
            });
            let mut upstream = crate::tests::offer("apple-tv", "1.0.1");
            upstream.name = "Apple TV (Companion Link)".to_owned();
            upstream.homepage =
                Some("https://github.com/iranl/harmony-ng-plugins/tree/main/apple-tv".to_owned());
            let entry = Entry {
                offer: Some(upstream),
                installed: Some(ours),
            };
            assert!(row_line(&entry).starts_with("Installed from another source, version 0.2.0"));
            assert_eq!(install_button(&entry), None);
            let s = suggestions(&[Thing::AppleTv])[0];
            assert_eq!(suggested_line(&entry, &s), None);
        }
        assert!(check_app_name(" ").is_err());
        assert!(check_app_name(&"x".repeat(64)).is_err());
        assert!(check_app_name("Home Assistant").is_ok());
        assert!(key_made("Home Assistant").title.contains("only once"));
        assert!(sign_in_effects().detail.contains("Home Assistant"));
        assert!(device_heading("PlayStation 5")
            .title
            .contains("PlayStation 5"));
    }

    #[test]
    fn the_home_app_steps_fit_the_device() {
        for app in HomeApp::ALL {
            let computer = home_steps(app, Device::Computer);
            let phone = home_steps(app, Device::Phone);
            assert_eq!(computer.len(), 4);
            assert!(computer.iter().any(|s| s.contains("QR code")), "{app:?}");
            assert!(!phone
                .iter()
                .any(|s| s.contains("Scan") || s.contains("Point the camera")));
        }
        assert!(home_steps(HomeApp::Google, Device::Computer)[0].contains("0xFFF1"));
        assert!(home_steps(HomeApp::HomeAssistant, Device::Computer)[2].contains("it’s new"));
        assert!(HomeApp::HomeAssistant.share_to().contains("already in use"));
        assert!(HomeApp::Google
            .prepare_sharing()
            .unwrap()
            .contains("Control Bridge"));
        assert!(HomeApp::HomeAssistant
            .prepare_sharing()
            .unwrap()
            .contains("Matter Server"));
        assert!(HomeApp::HomeAssistant.share_from().contains("Share device"));
        for app in HomeApp::ALL {
            assert!(app.share_from().contains(app.name()) || app == HomeApp::Alexa);
            assert!(!app.share_to().contains("QR code"));
            assert!(!app.pairing_help().is_empty());
        }
        use crate::matter::Status;
        assert!(pairing_status(Status::Waiting, Some(1))
            .detail
            .contains("1 more minute."));
        assert!(pairing_status(Status::Waiting, Some(0))
            .title
            .contains("passed"));
        assert_eq!(matter_heading(), done(Some(Pairing::Matter), false));
    }

    #[test]
    fn no_room_gives_both_sizes() {
        let m = no_room(
            "Matter bridge",
            NoRoom {
                need: 2_500_000,
                free: 1_900_000,
            },
        );
        assert_eq!(m.title, "Not enough room on the Hub for Matter bridge");
        assert!(m
            .detail
            .starts_with("It needs 2.4 MB free and the Hub has 1.8 MB."));
    }

    #[test]
    fn matter_is_offered_as_matter_support() {
        assert_eq!(missing_offer(&built_in()[0]).title, "Add Matter support");
    }

    #[test]
    fn check_account_matches_hub_username_and_password_rules() {
        assert!(check_account("admin", "secret123", "secret123", true).is_ok());
        assert!(check_account("user+home@example.com", "secret123", "secret123", true).is_ok());
        assert!(check_account(&"a".repeat(63), "secret123", "secret123", true).is_ok());
        assert!(check_account(&"a".repeat(64), "secret123", "secret123", true).is_err());
        assert!(check_account("bad space", "secret123", "secret123", true).is_err());
        assert!(check_account("bad:name", "secret123", "secret123", true).is_err());
        assert!(check_account("admin", "secret\n123", "secret\n123", true).is_err());
        assert!(check_account("admin", &"p".repeat(129), &"p".repeat(129), true).is_err());
    }
}
