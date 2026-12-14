//! Plugins on the Hub: what it has, what it can get, install, update and remove (docs/PLUGINS.md),
//! in step with the desktop setup app's plugin library (`app/desktop/src/plugins.rs` and
//! `hng_core::hub::plugins` on `app/desktop-gpui`). Both apps read the same catalog,
//! `app/plugins/plugins.json`, and use the shared library model and source checks in
//! `hng-plugins`. The phone supplies its own HTTP transport.
//!
//! - **Sign-in.** A plugin runs as root, so the Hub refuses installs while its authentication is
//!   off (`403`). The phone already holds an admin token for a Hub with sign-in on; a Hub with it
//!   off is offered to turn it on with an admin account made here.
//! - **The library.** The plugins built into the app ([`built_in`]: pinned download URLs and
//!   SHA-256s), then the Hub's marketplace, then what the Hub has that neither lists, merged by id,
//!   the first list winning ([`library`]).
//! - **Install and update** are the same request: the Hub downloads the archive itself and checks
//!   its SHA-256, so the phone needs no TLS client. It needs the unpacked size plus [`RESERVE`]
//!   free; [`fits`] checks that first.
//! - **Remove**: the Hub deletes the plugin and its saved data.

use std::time::Duration;

use crate::hub::{Hub, HubError, HubResult};
use serde_json::{Value, json};

pub use hng_plugins::text::sentence;
pub use hng_plugins::{Entry, Offer, OnHub, State, fits};
#[cfg(test)]
use hng_plugins::shown_size;
#[cfg(test)]
use hng_plugins::{Installed, RESERVE, Storage, compare_versions};
use hng_plugins::{PS3_BD_REMOTE_ID, api, pair};
#[cfg(test)]
use hng_plugins::{Pairing, built_in, library};
use pair::apple_tv::{self, Inventory};

/// The Hub may spend two minutes fetching an archive before unpacking it.
pub const INSTALL_WAIT: Duration = hng_plugins::api::INSTALL_TIMEOUT;

fn market_offers(answer: &Value) -> Vec<Offer> {
    hng_plugins::api::read_marketplace(200, &serde_json::to_vec(answer).unwrap_or_default())
        .unwrap_or_default()
}

// ---- The Hub ------------------------------------------------------------------------------------

/// Why a plugin request failed, in the desktop app's terms.
#[derive(Debug, Clone, PartialEq)]
pub enum PluginError {
    Hub(HubError),
    /// The Hub installs no plugin while its authentication is off.
    SignInOff,
    /// The Hub's Harmony-NG predates plugins (`/api/auth/me` or `/api/plugins` is not there).
    NoPlugins,
}

impl From<HubError> for PluginError {
    fn from(e: HubError) -> Self {
        PluginError::Hub(e)
    }
}

/// A title and a sentence or two, as the screens show a problem.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Stop {
    pub title: String,
    pub detail: String,
}

impl Stop {
    pub fn new(title: impl Into<String>, detail: impl Into<String>) -> Self {
        Stop {
            title: title.into(),
            detail: detail.into(),
        }
    }
}

/// What the screens say about a request that failed; `doing` finishes "The Hub did not …".
/// The words are the desktop app's (`stop_for`), with "this computer" read as "this phone".
pub fn stop_for(error: &PluginError, doing: &str) -> Stop {
    match error {
        PluginError::Hub(HubError::Unreachable(_) | HubError::Status(502..=504, _)) => {
            Stop::new("Hub unavailable", "Check your connection and try again.")
        }
        PluginError::Hub(HubError::Status(403, _)) => Stop::new(
            "Administrator required",
            "Sign in as a Hub administrator to manage plugins.",
        ),
        PluginError::SignInOff => Stop::new(
            "The Hub's sign-in is off",
            "It installs plugins only with sign-in on, because a plugin runs with full rights \
             on the Hub. Go back and look at the Hub again to turn it on.",
        ),
        PluginError::Hub(HubError::Unauthorized) => {
            Stop::new("Sign in again", "Your Hub session ended.")
        }
        PluginError::Hub(HubError::Locked(seconds)) => Stop::new(
            "Too many wrong passwords",
            format!(
                "The Hub waits {} seconds before it takes another try from this phone.",
                seconds.unwrap_or(2)
            ),
        ),
        PluginError::Hub(HubError::Status(400, message)) if message.contains("32 bytes") => {
            Stop::new(
                "Hub firmware requires a shorter user name",
                "This Hub firmware accepts user names of at most 31 characters. Upgrade the Hub \
                 firmware or use a shorter name such as admin.",
            )
        }
        PluginError::Hub(HubError::Status(status, message)) => Stop::new(
            format!("The Hub did not {doing}"),
            if message.is_empty() {
                format!("HTTP {status}.")
            } else {
                sentence(message)
            },
        ),
        PluginError::Hub(HubError::Bad(detail)) => Stop::new(
            "The Hub's answer was not understood",
            format!(
                "{} Its Harmony-NG may be older than this app: update it first.",
                sentence(detail)
            ),
        ),
        PluginError::NoPlugins => Stop::new(
            "This Hub's Harmony-NG has no plugins",
            "It is older than the plugin support: update it first, with the Harmony-NG setup app.",
        ),
    }
}

/// The wrong-password stop of a sign-in.
pub fn wrong_password() -> Stop {
    Stop::new(
        "Wrong user name or password",
        "Use the account of the Hub's web UI, an admin. Letters are case-sensitive.",
    )
}

/// The turn-on form checked before anything is sent.
pub fn check_turn_on(username: &str, password: &str, confirm: &str) -> Option<Stop> {
    hng_plugins::text::check_account(username, password, confirm, true)
        .err()
        .map(|m| Stop::new(m.title, m.detail))
}

/// The shared free-space message, before anything is sent.
pub fn no_room(name: &str, no_room: hng_plugins::NoRoom) -> Stop {
    let message = hng_plugins::text::no_room(name, no_room);
    Stop::new(message.title, message.detail)
}

/// Whether the Hub's sign-in is on (`GET /api/auth/me`, with no token). With its sign-in on, the
/// Hub answers `401` to every `/api/` request without a credential, `/api/auth/me` included: that
/// means "on", not "signed out" (as `hng_plugins::api::read_auth` reads it). The phone's own token
/// then lists the plugins.
pub fn sign_in_on(hub: &Hub) -> Result<bool, PluginError> {
    match hub.with_token(None).get("/api/auth/me") {
        Ok(me) => Ok(me
            .get("auth_enabled")
            .and_then(Value::as_bool)
            .unwrap_or(true)),
        Err(HubError::Unauthorized) => Ok(true),
        Err(HubError::Status(404, _)) => Err(PluginError::NoPlugins),
        Err(e) => Err(e.into()),
    }
}

/// What the Hub has and can get. The marketplace is optional: a Hub that cannot reach its
/// repositories still has the plugins built into the app.
pub fn lists(hub: &Hub) -> Result<(OnHub, Vec<Entry>), PluginError> {
    let mut on_hub = match hub.get("/api/plugins") {
        Ok(v) => OnHub::inventory(&v).map_err(|e| HubError::Bad(e.to_string()))?,
        Err(HubError::Status(404, _)) => return Err(PluginError::NoPlugins),
        Err(e) => return Err(e.into()),
    };
    let market = match hub.get("/api/plugins/marketplace") {
        Ok(v) => {
            on_hub.resources.market(&v);
            market_offers(&v)
        }
        Err(HubError::Unauthorized) => return Err(HubError::Unauthorized.into()),
        Err(_) => Vec::new(),
    };
    if hub.token().is_some() && on_hub.resources.needs_memory() {
        match hub.get("/api/system-info") {
            Ok(info) => on_hub.resources.system(&info),
            Err(HubError::Unauthorized) => return Err(HubError::Unauthorized.into()),
            Err(_) => {} // Optional on older or restricted Hubs.
        }
    }
    let entries = hng_plugins::release_library(market, &on_hub);
    Ok((on_hub, entries))
}

/// Installs or updates `offer`: the Hub downloads and checks the archive itself.
pub fn install(hub: &Hub, offer: &Offer) -> Result<(), PluginError> {
    let current = on_hub(hub)?;
    if hng_plugins::fits(offer,current.storage).is_err() {
        return Err(HubError::Bad("Not enough space. Refresh the plugin list.".into()).into());
    }
    if !hng_plugins::library(vec![offer.clone()], vec![], &current)
        .iter()
        .any(|e| e.id() == offer.id && e.can_install())
    {
        return Err(PluginError::Hub(HubError::Bad(
            "Plugin changed. Refresh the library.".into(),
        )));
    }
    let body = json!({ "url": offer.download_url, "sha256": offer.sha256 });
    match hub.post_waiting("/api/plugins/install", body, INSTALL_WAIT) {
        Ok(_) => {
            for _ in 0..8 {
                if hng_plugins::verified_install(offer, &on_hub(hub)?) {
                    return Ok(());
                }
                std::thread::sleep(Duration::from_millis(500));
            }
            Err(HubError::Bad("The Hub did not confirm the installation.".into()).into())
        }
        Err(HubError::Status(403, message)) if message.starts_with("Enable authentication") => {
            Err(PluginError::SignInOff)
        }
        Err(e) => Err(e.into()),
    }
}

/// Removes a plugin and its saved data. The Hub refuses while a device uses it.
pub fn remove(hub: &Hub, entry: &Entry) -> Result<(), PluginError> {
    let id = entry.id();
    if !unchanged(hub, entry) {
        return Err(HubError::Bad("Check the installed plugin again.".into()).into());
    }
    hub.post("/api/plugins/uninstall", json!({ "id": id }))?;
    if on_hub(hub)?.plugins.iter().any(|p| p.id == id) {
        return Err(HubError::Bad("Removal could not be confirmed.".into()).into());
    }
    Ok(())
}

/// What the Hub page says about Matter, from the library ([`lists`]): the phone's unasked offer
/// (docs/PLUGIN_LIBRARY.md, "Open": `missing` and `missing_offer`).
#[derive(Debug, Clone, PartialEq)]
pub enum MatterOnHub {
    /// The bridge is on the Hub: offer to add it to a home app.
    Installed,
    /// The Hub lacks it and can run it: "Add Matter support".
    Missing(Box<Offer>),
    /// The Hub lacks it and cannot run it yet (not a v4 fork Hub, no IPv6): why.
    CannotRun(String),
}

/// Whether the Hub has the Matter bridge, lacks it, or cannot run it.
pub fn matter_on_hub(entries: &[Entry]) -> Option<MatterOnHub> {
    let entry = entries
        .iter()
        .find(|e| e.id() == hng_plugins::matter::MATTER_ID)?;
    if entry.installed.is_some() {
        return Some(MatterOnHub::Installed);
    }
    if let Some(offer) = hng_plugins::missing(entries)
        .into_iter()
        .find(|e| e.id() == hng_plugins::matter::MATTER_ID)
        .and_then(|e| e.offer.clone())
    {
        return Some(MatterOnHub::Missing(Box::new(offer)));
    }
    hng_plugins::text::incompatible(entry).map(MatterOnHub::CannotRun)
}

/// Turns the Hub's authentication on with this admin account. Only for a Hub whose
/// authentication is off: every LAN client is admin there, so the request needs no token.
pub fn turn_on_sign_in(hub: &Hub, username: &str, password: &str) -> HubResult<()> {
    hub.with_token(None).post(
        "/api/system-action",
        json!({
            "action": "auth",
            "authEnabled": true,
            "authUsername": username.trim(),
            "authPassword": password,
        }),
    )?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cmp::Ordering;

    fn offer(id: &str, version: &str) -> Offer {
        Offer {
            id: id.to_owned(),
            name: id.to_owned(),
            version: version.to_owned(),
            description: String::new(),
            download_url: format!("https://example.invalid/{id}.tar.gz"),
            sha256: "0".repeat(64),
            compatible: true,
            incompatible_reason: None,
            unpacked_bytes: None,
            pairing: None,
            homepage: None,
            author: None,
            source: hng_plugins::Source::default(),
            kind: Default::default(),
        }
    }

    fn installed(id: &str, version: &str) -> Installed {
        Installed {
            id: id.to_owned(),
            name: format!("{id} on the Hub"),
            version: version.to_owned(),
            description: None,
            enabled: true,
            running: true,
            compatible: true,
            device_definition: None,
            manifest: None,
        }
    }

    #[test]
    fn hub_page_offers_matter_only_when_missing_and_runnable() {
        let hub = |platform: Option<&str>, ipv6: bool, plugins: Vec<Installed>| OnHub {
            resources: Default::default(),
            platform: platform.map(str::to_owned),
            ipv6_available: ipv6,
            bundled: vec![],
            plugins,
            storage: None,
        };
        let check = |on_hub: &OnHub| matter_on_hub(&hng_plugins::release_library(vec![], on_hub));
        match check(&hub(Some("v4"), true, vec![])) {
            Some(MatterOnHub::Missing(offer)) => {
                assert_eq!(offer.id, hng_plugins::matter::MATTER_ID);
                assert_eq!(
                    hng_plugins::text::missing_offer(&offer).title,
                    "Add Matter support"
                );
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(
            check(&hub(
                Some("v4"),
                true,
                vec![installed(hng_plugins::matter::MATTER_ID, "0.3.1")]
            )),
            Some(MatterOnHub::Installed)
        );
        assert!(matches!(
            check(&hub(Some("v4"), false, vec![])),
            Some(MatterOnHub::CannotRun(why)) if why.contains("IPv6")
        ));
        assert!(matches!(
            check(&hub(None, true, vec![])),
            Some(MatterOnHub::CannotRun(_))
        ));
    }

    #[test]
    fn phone_never_offers_update_from_another_repository() {
        let mut offered = offer("example", "2.0.0");
        offered.homepage = Some("https://github.com/new-owner/example".into());
        let mut on_hub = installed("example", "1.0.0");
        on_hub.manifest = Some(hng_plugins::Manifest {
            homepage: Some("https://github.com/original-owner/example".into()),
            ..Default::default()
        });
        let entries = library(
            vec![offered],
            vec![],
            &OnHub {
                resources: Default::default(),
                platform: Some("v4".into()),
                ipv6_available: true,
                bundled: vec![],
                plugins: vec![on_hub],
                storage: None,
            },
        );
        assert!(matches!(entries[0].state(), State::OtherSource { .. }));
        assert_eq!(hng_plugins::text::install_button(&entries[0]), None);
    }

    #[test]
    fn phone_marketplace_uses_shared_checksum_validation() {
        let invalid = json!({"marketplace": [{
            "id": "example", "name": "Example", "version": "1.0",
            "download_url": "https://example.invalid/plugin.tar.gz",
            "sha256": "z".repeat(64)
        }]});
        assert!(market_offers(&invalid).is_empty());
    }

    #[test]
    fn the_catalog_is_the_desktop_apps() {
        let list = built_in();
        assert_eq!(list[0].id, "harmony-matter", "Matter comes first");
        assert_eq!(list[0].version, "0.3.1");
        assert_eq!(
            list[0].sha256,
            "e7d99a938537f8f4fb61ca4b8f3adf66d35e93ca1c0c06fbc035d161c4971e9d"
        );
        assert_eq!(list[0].pairing, Some(Pairing::Matter));
        let apple = list.iter().find(|o| o.id == "apple-tv").unwrap();
        assert_eq!(apple.version, "1.1.0");
        assert_eq!(
            apple.sha256,
            "53684a8873d3c7eb674917b2eac8a4f5877c87bf8fc52eb856483435b7f73df8"
        );
        assert!(apple.download_url.starts_with(
            "https://github.com/avias8/harmony-ng-plugins/releases/download/apple-tv-v"
        ));
        for o in &list {
            assert_eq!(o.sha256.len(), 64, "{}", o.id);
            assert!(o.sha256.chars().all(|c| c.is_ascii_hexdigit()), "{}", o.id);
            assert!(o.download_url.starts_with("https://"), "{}", o.id);
            assert!(o.unpacked_bytes.is_some(), "{}: fits needs it", o.id);
        }
    }

    #[test]
    fn versions_compare_by_number() {
        assert_eq!(compare_versions("0.10.0", "0.9.1"), Ordering::Greater);
        assert_eq!(compare_versions("v1.2", "1.2.0"), Ordering::Less);
        assert_eq!(compare_versions("1.2.0", "1.2.0"), Ordering::Equal);
        assert_eq!(compare_versions("0.3.0", "0.3.1"), Ordering::Less);
    }

    #[test]
    fn the_library_merges_by_id_built_in_first() {
        let on_hub = OnHub {
            resources: Default::default(),
            platform: Some("v4".into()),
            ipv6_available: true,
            bundled: vec![],
            plugins: vec![
                installed("harmony-matter", "0.0.9"),
                installed("local-only", "1.0.0"),
            ],
            storage: None,
        };
        let entries = library(
            vec![offer("harmony-matter", "0.1.0")],
            vec![offer("hue", "2.0.0"), offer("harmony-matter", "9.9.9")],
            &on_hub,
        );
        let ids: Vec<&str> = entries.iter().map(Entry::id).collect();
        assert_eq!(ids, ["harmony-matter", "hue", "local-only"]);
        assert_eq!(
            hng_plugins::text::row_line(&entries[0]),
            "Installed, version 0.0.9 · 0.1.0 is available"
        );
        assert_eq!(
            hng_plugins::text::install_button(&entries[0]),
            Some("Update")
        );
        assert_eq!(
            hng_plugins::text::row_line(&entries[1]),
            "Version 2.0.0 · not installed"
        );
        assert_eq!(
            hng_plugins::text::install_button(&entries[1]),
            Some("Install")
        );
        assert_eq!(
            hng_plugins::text::row_line(&entries[2]),
            "Installed, version 1.0.0 · not offered by any catalog"
        );
        assert_eq!(hng_plugins::text::install_button(&entries[2]), None);
        assert_eq!(entries[2].name(), "local-only on the Hub");
    }

    #[test]
    fn a_newer_install_is_current() {
        let entry = Entry {
            offer: Some(offer("x", "1.0.0")),
            installed: Some(installed("x", "1.1.0")),
        };
        assert_eq!(entry.state(), State::Current);
        assert_eq!(
            hng_plugins::text::row_line(&entry),
            "Installed, version 1.1.0"
        );
    }

    #[test]
    fn room_counts_the_reserve() {
        let mut o = offer("x", "1");
        let storage = Some(Storage {
            free_bytes: 2_000_000,
            total_bytes: 8_000_000,
        });
        assert_eq!(fits(&o, storage), Ok(()), "unknown size: the Hub decides");
        o.unpacked_bytes = Some(2_000_000 - RESERVE);
        assert_eq!(fits(&o, storage), Ok(()));
        o.unpacked_bytes = Some(2_000_000);
        let err = fits(&o, storage).unwrap_err();
        assert_eq!(err.need, 2_000_000 + RESERVE);
        assert_eq!(
            no_room("Matter", err).detail,
            "It needs 2.2 MB free and the Hub has 1.9 MB. Remove a plugin you do not use, or the \
             custom icons you uploaded, then try again. Nothing was changed."
        );
    }

    #[test]
    fn sizes_read_as_people_say_them() {
        assert_eq!(shown_size(1_900_000), "1.8 MB");
        assert_eq!(shown_size(640 * 1024), "640 KB");
        assert_eq!(shown_size(1), "1 KB");
    }

    #[test]
    fn marketplace_entries_without_a_checksum_are_left_out() {
        let answer = json!({"marketplace": [
            {"id": "a", "name": "A", "version": "1", "download_url": "https://x/a", "sha256": "1".repeat(64)},
            {"id": "b", "name": "B", "version": "1", "download_url": "https://x/b", "sha256": "short"},
            {"id": "c", "name": "C", "version": "1"},
        ]});
        let ids: Vec<String> = market_offers(&answer).into_iter().map(|o| o.id).collect();
        assert_eq!(ids, ["a"]);
    }

    #[test]
    fn the_turn_on_form_is_checked_first() {
        assert_eq!(
            check_turn_on("", "x", "x").unwrap().title,
            "Type a user name"
        );
        assert_eq!(
            check_turn_on("admin", "", "").unwrap().title,
            "Type the password"
        );
        assert_eq!(
            check_turn_on("admin", "short", "short").unwrap().title,
            "Use a longer password"
        );
        assert_eq!(
            check_turn_on("admin", "a long password", "a long passw0rd")
                .unwrap()
                .title,
            "The two passwords differ"
        );
        assert_eq!(
            check_turn_on("admin", "a long password", "a long password"),
            None
        );
        assert_eq!(
            check_turn_on("user+home@example.com", "a long password", "a long password"),
            None
        );
        assert!(check_turn_on("bad space", "a long password", "a long password").is_some());
        let legacy = PluginError::Hub(HubError::Status(
            400,
            "Username must be shorter than 32 bytes".into(),
        ));
        assert_eq!(
            stop_for(&legacy, "turn its sign-in on").title,
            "Hub firmware requires a shorter user name"
        );
    }

    #[test]
    fn hub_answers_read_as_the_desktop_words_them() {
        let refused = PluginError::Hub(HubError::Status(
            400,
            "Cannot delete plugin 'x': currently in use by device 'Lamp'".into(),
        ));
        let stop = stop_for(&refused, "remove it");
        assert_eq!(stop.title, "The Hub did not remove it");
        assert_eq!(
            stop.detail,
            "Cannot delete plugin 'x': currently in use by device 'Lamp'."
        );
        assert_eq!(
            stop_for(&PluginError::Hub(HubError::Unauthorized), "x").title,
            "Sign in again"
        );
        for (status, title) in [(403, "Administrator required"), (503, "Hub unavailable")] {
            assert_eq!(
                stop_for(
                    &PluginError::Hub(HubError::Status(status, String::new())),
                    "x"
                )
                .title,
                title
            );
        }
        assert_eq!(
            stop_for(&PluginError::SignInOff, "x").title,
            "The Hub's sign-in is off"
        );
        assert_eq!(
            hng_plugins::text::removed("Hello plugin"),
            "Hello plugin was removed. Reinstalling may require pairing again."
        );
    }

    #[test]
    fn the_hub_lists_parse() {
        let on: OnHub = serde_json::from_str(
            r#"{"ok":true,"plugins":[{"id":"harmony-matter","name":"Matter","version":"0.3.0",
                "enabled":true,"running":true,"stopped":false,"restarts":0,"compatible":true}],
                "storage":{"total_bytes":8388608,"free_bytes":1900000,"used_bytes":1}}"#,
        )
        .unwrap();
        assert_eq!(on.plugins[0].version, "0.3.0");
        assert_eq!(on.storage.unwrap().free_bytes, 1_900_000);
    }
}

fn on_hub(hub: &Hub) -> Result<OnHub, PluginError> {
    serde_json::from_value(hub.get("/api/plugins")?)
        .map_err(|_| HubError::Bad("Invalid plugin list.".into()).into())
}

fn unchanged(hub: &Hub, entry: &Entry) -> bool {
    !entry.protected_apple_tv()
        && entry.installed.is_some()
        && on_hub(hub).is_ok_and(|h| {
            h.plugins.iter().find(|p| p.id == entry.id()) == entry.installed.as_ref()
        })
}

pub type Checked<T> = Result<T, &'static str>;

// Never forward device responses (which can contain credentials) into diagnostics.
fn request<T>(
    hub: &Hub,
    call: api::Call,
    read: impl FnOnce(u16, &[u8]) -> Result<T, api::Problem>,
) -> Checked<T> {
    let (status, body) = hub
        .plugin_raw(&call)
        .map_err(|_| "The Hub did not reply. Refresh before trying again.")?;
    read(status, &body)
        .map_err(|_| "The Hub could not confirm the request. Refresh and check the device.")
}

pub fn activate(hub: &Hub, action: hng_plugins::BundledAction) -> Checked<()> {
    let id = PS3_BD_REMOTE_ID;
    if on_hub(hub).ok().and_then(|h| h.bundled_action(id)) != Some(action) {
        return Err("The Hub’s remote plugins changed. Refresh the list.");
    }
    request(hub, api::activate_bundled(id, action), api::read_install)?;
    for _ in 0..10 {
        if on_hub(hub).is_ok_and(|h| h.active(id)) {
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(500));
    }
    Err("The PS3 plugin did not start. Check Bluetooth on the Hub.")
}

/// Restarts the Matter bridge, which opens its 15 minutes for a first home again
/// (`text::PAIR_AGAIN`). The setup code stays the same.
pub fn restart_matter(hub: &Hub) -> Checked<()> {
    request(
        hub,
        api::restart(hng_plugins::matter::MATTER_ID),
        api::read::<Value>,
    )
    .map(|_| ())
}

pub fn inventory(hub: &Hub) -> Checked<Inventory> {
    request(hub, apple_tv::devices(), apple_tv::read)
}

pub fn pair_device(
    hub: &Hub,
    entry: &Entry,
    call: api::Call,
    submitted: bool,
) -> Checked<pair::Next> {
    if !unchanged(hub, entry) {
        return Err("The plugin changed. Refresh and start again.");
    }
    let spec = entry
        .device_setup()
        .and_then(|(p, _)| p.pairing())
        .ok_or("Pairing unavailable.")?;
    let mut answer = request(hub, call, pair::read)?;
    let timeout = spec.wait_s(answer.timeout_s).min(180);
    for _ in 0..timeout {
        match pair::next(spec.kind, &answer, submitted) {
            pair::Next::Wait => {
                std::thread::sleep(Duration::from_secs(1));
                answer = request(hub, pair::status(entry.id()), pair::read)?;
            }
            pair::Next::Failed(_) => {
                return Err("Pairing failed. Check the address and request a new code.");
            }
            next => return Ok(next),
        }
    }
    Err("Pairing timed out. Start again.")
}

pub fn save_apple(
    hub: &Hub,
    entry: &Entry,
    before: Inventory,
    plan: apple_tv::Plan,
) -> Checked<String> {
    if !unchanged(hub, entry) {
        return Err("The plugin changed. Refresh and check the installation.");
    }
    plan.execute(
        &before,
        || inventory(hub),
        |call| request(hub, call, pair::read_saved),
        |e| e,
    )
}

pub fn save_device(hub: &Hub, entry: &Entry, call: api::Call) -> Checked<String> {
    if !unchanged(hub, entry) {
        return Err("Check the plugin and try again.");
    }
    request(hub, call, pair::read_saved)
}

#[cfg(test)]
mod transport_tests {
    use super::*;
    use std::io::{BufRead, BufReader, Read, Write};
    use std::net::TcpListener;

    // Loopback only. Reject any unexpected route, including marketplace downloads.
    fn fixture(steps: Vec<(&'static str, Value, Value)>) -> (Hub, std::thread::JoinHandle<()>) {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let hub = Hub::new(&format!("http://{}", listener.local_addr().unwrap()), None);
        let worker = std::thread::spawn(move || {
            for (route, body, reply) in steps {
                let (mut stream, _) = listener.accept().unwrap();
                stream
                    .set_read_timeout(Some(Duration::from_secs(3)))
                    .unwrap();
                let mut input = BufReader::new(&stream);
                let mut headers = (&mut input)
                    .lines()
                    .map(Result::unwrap)
                    .take_while(|s| !s.is_empty());
                assert_eq!(headers.next().unwrap(), format!("{route} HTTP/1.1"));
                let mut length = 0;
                for header in headers {
                    if let Some(n) = header.to_ascii_lowercase().strip_prefix("content-length: ") {
                        length = n.parse().unwrap();
                    }
                }
                if !body.is_null() {
                    let mut actual = vec![0; length];
                    input.read_exact(&mut actual).unwrap();
                    assert_eq!(serde_json::from_slice::<Value>(&actual).unwrap(), body);
                }
                let bytes = reply.to_string();
                write!(stream,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: {}\r\n\r\n{bytes}",bytes.len()).unwrap();
            }
        });
        (hub, worker)
    }

    #[test]
    fn offline_restore_requires_advertisement_and_running_confirmation() {
        let old = json!({"plugins":[]});
        let (hub, worker) = fixture(vec![("GET /api/plugins", Value::Null, old)]);
        assert!(activate(&hub, hng_plugins::BundledAction::Restore).is_err());
        worker.join().unwrap();

        let advertised = json!({"plugins":[],"bundled":[PS3_BD_REMOTE_ID]});
        let running = json!({"plugins":[{"id":PS3_BD_REMOTE_ID,"name":"PS3","version":"1","enabled":true,"running":true}]});
        let (hub, worker) = fixture(vec![
            ("GET /api/plugins", Value::Null, advertised),
            (
                "POST /api/plugins/install",
                json!({"bundled":PS3_BD_REMOTE_ID}),
                json!({"ok":true}),
            ),
            ("GET /api/plugins", Value::Null, running),
        ]);
        activate(&hub, hng_plugins::BundledAction::Restore).unwrap();
        worker.join().unwrap();
    }

    #[test]
    fn apple_pairing_keeps_the_endpoint_and_rechecks_plugin_identity() {
        let mut installed = json!({"platform":"v4","plugins":[{"id":"apple-tv","name":"TV","version":"1.1.0","enabled":true,"running":true,
            "manifest":{"homepage":"https://github.com/iranl/harmony-ng-plugins/tree/main/apple-tv","pairing":{"type":"pin_display","pin_length":4}},
            "device_definition":{"config_fields":[{"key":"host"}],"default_commands":[{"name":"Play"}]}}]});
        let entries = hng_plugins::release_library(
            vec![],
            &serde_json::from_value(installed.clone()).unwrap(),
        );
        let entry = entries.iter().find(|e| e.id() == "apple-tv").unwrap();
        let spec = entry.device_setup().unwrap().0.pairing().unwrap();
        let target = pair::AppleTvTarget::parse("tv.local", "49155").unwrap();
        let mut steps = vec![
            ("GET /api/plugins", Value::Null, installed.clone()),
            (
                "POST /api/plugins/pair",
                json!({"id":"apple-tv","host":"tv.local","port":49155,"action":"start"}),
                json!({"ok":true,"stage":"pin"}),
            ),
            ("GET /api/plugins", Value::Null, installed.clone()),
            (
                "POST /api/plugins/pair",
                json!({"id":"apple-tv","host":"tv.local","port":49155,"action":"pin","pin":"0012"}),
                json!({"ok":true,"stage":"done"}),
            ),
        ];
        installed["plugins"][0]["manifest"]["homepage"] = json!("https://example.invalid/private");
        steps.push(("GET /api/plugins", Value::Null, installed));
        let (hub, worker) = fixture(steps);
        assert_eq!(
            pair_device(&hub, entry, target.request(spec, None), false).unwrap(),
            pair::Next::EnterCode
        );
        assert!(matches!(
            pair_device(&hub, entry, target.request(spec, Some("0012")), true),
            Ok(pair::Next::Done(_))
        ));
        assert!(pair_device(&hub, entry, target.request(spec, None), false).is_err());
        worker.join().unwrap();
    }
}
