//! The plugin library of the Harmony-NG apps: the setup app on a computer and the phone app use
//! this crate, so both offer the same plugins, check them the same way and say the same things.
//! The spec is `docs/PLUGIN_LIBRARY.md`.
//!
//! - [`built_in`]: the catalog built into the apps (`plugins.json`: pinned download URLs and
//!   SHA-256s, the Matter bridge first).
//! - [`api`]: the Hub's REST calls (`docs/PLUGINS.md`) and how to read their answers. Each app
//!   sends them with its own HTTP client; this crate has no network code.
//! - [`library`]: the built-in catalog, then the Hub's marketplace, then what the Hub has that
//!   neither lists, merged by id. [`Entry::state`] says what can be done with each.
//! - [`fits`]: the free-space check before an install.
//! - [`text`]: every sentence the plugin screens show.
//!
//! A plugin runs as root, so the Hub installs none while its sign-in is off, and with it on only
//! for an admin session.

use std::cmp::Ordering;
use std::sync::LazyLock;

use serde::Deserialize;

pub mod api;
pub mod devices;
pub mod matter;
pub mod pair;
pub mod resources;
pub mod text;

/// What the Hub keeps free on `/data` beyond a plugin's files (`PLUGIN_FLASH_RESERVE`).
pub const RESERVE: u64 = 256 * 1024;

/// The caller's standing on the Hub (`GET /api/auth/me`).
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct Auth {
    pub auth_enabled: bool,
    pub authenticated: bool,
    #[serde(default)]
    pub username: Option<String>,
    #[serde(default)]
    pub role: Option<String>,
}

/// A plugin the Hub has (`GET /api/plugins`).
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct Installed {
    pub id: String,
    pub name: String,
    pub version: String,
    #[serde(default)]
    pub description: Option<String>,
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub running: bool,
    /// `false`: built for another platform; the Hub does not start it.
    #[serde(default = "yes")]
    pub compatible: bool,
    /// What a Hub device of this plugin holds (copied from its manifest).
    #[serde(default)]
    pub device_definition: Option<pair::DeviceDefinition>,
    /// The parts of its manifest the apps read.
    #[serde(default)]
    pub manifest: Option<Manifest>,
}

/// Direction of control. Legacy catalogs and manifests describe devices.
/// A device plugin can have "remote" in its name (for example PS5 Remote Play).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    #[default]
    Device,
    Remote,
}

/// The PS3 Blu-ray remote is an input even when a Hub omits its metadata.
pub const PS3_BD_REMOTE_ID: &str = "ps3-bd-remote";

/// The parts of a plugin's manifest the apps read.
#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
pub struct Manifest {
    /// Hub check of the recorded release URL for a fork pin. Older Hubs omit it.
    #[serde(default)]
    pub fork_source: Option<bool>,
    #[serde(default)]
    pub kind: Kind,
    #[serde(default)]
    pub pairing: Option<pair::PairSpec>,
    /// Where the plugin is published, which tells two plugins of one id apart.
    #[serde(default)]
    pub homepage: Option<String>,
    #[serde(default)]
    pub author: Option<String>,
}

impl Installed {
    /// Its pairing, when it has one the apps can run.
    pub fn pairing(&self) -> Option<&pair::PairSpec> {
        self.manifest
            .as_ref()?
            .pairing
            .as_ref()
            .filter(|p| p.supported && p.kind != pair::PairKind::Unknown)
    }
}

pub(crate) fn yes() -> bool {
    true
}

/// The Hub's plugin storage.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
pub struct Storage {
    pub free_bytes: u64,
    pub total_bytes: u64,
}

/// What the Hub has.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct OnHub {
    /// Volatile planning data never participates in plugin identity or write plans.
    #[serde(skip)]
    pub resources: resources::Resources,
    /// Reported by fork firmware. Older Hubs do not advertise these capabilities.
    #[serde(default)]
    pub platform: Option<String>,
    #[serde(default)]
    pub ipv6_available: bool,
    #[serde(deserialize_with = "installed_plugins")]
    pub plugins: Vec<Installed>,
    /// Plugin ids available offline from this firmware, including removed ones.
    #[serde(default)]
    pub bundled: Vec<String>,
    #[serde(default)]
    pub storage: Option<Storage>,
}

// Catalog merging coalesces offers by ID. Reject ambiguous *installed*
// identities before a row, removal or update plan can be produced.
fn installed_plugins<'de, D: serde::Deserializer<'de>>(
    input: D,
) -> Result<Vec<Installed>, D::Error> {
    let plugins = Vec::<Installed>::deserialize(input)?;
    let mut ids = std::collections::HashSet::with_capacity(plugins.len());
    for plugin in &plugins {
        if plugin.id.trim().is_empty() || !ids.insert(plugin.id.as_str()) {
            return Err(serde::de::Error::custom(
                "Missing or duplicate installed plugin ID",
            ));
        }
    }
    Ok(plugins)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BundledAction {
    Restore,
    Enable,
}

impl OnHub {
    pub fn bundled_action(&self, id: &str) -> Option<BundledAction> {
        if !self.bundled.iter().any(|s| s == id) {
            return None;
        }
        match self.plugins.iter().find(|p| p.id == id) {
            None => Some(BundledAction::Restore),
            Some(p) if p.compatible && (!p.enabled || !p.running) => Some(BundledAction::Enable),
            _ => None,
        }
    }

    pub fn active(&self, id: &str) -> bool {
        self.plugins
            .iter()
            .any(|p| p.id == id && p.enabled && p.running && p.compatible)
    }
}

/// How a plugin pairs with something outside the Hub, for the help shown after its install.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Pairing {
    /// A Matter bridge: Apple Home, Google Home ([`matter`]: its codes, the QR code, the homes).
    Matter,
}

/// Where an offer comes from.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Source {
    /// Built into the app.
    #[default]
    BuiltIn,
    /// The Hub's marketplace.
    Hub,
    /// A compatible v4 entry from the fork's preview catalog.
    Fork,
}

/// A plugin that can be installed.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct Offer {
    pub id: String,
    #[serde(default)]
    pub kind: Kind,
    pub name: String,
    pub version: String,
    #[serde(default)]
    pub description: String,
    pub download_url: String,
    pub sha256: String,
    /// The Hub can run it (its platform and version); the marketplace says.
    #[serde(default = "yes")]
    pub compatible: bool,
    #[serde(default)]
    pub incompatible_reason: Option<String>,
    /// The files' size once unpacked, for [`fits`]; built-in entries know it.
    #[serde(default)]
    pub unpacked_bytes: Option<u64>,
    #[serde(default)]
    pub pairing: Option<Pairing>,
    /// Where it is published (the catalog entry's `homepage`), compared with the installed
    /// plugin's manifest by [`same_source`].
    #[serde(default)]
    pub homepage: Option<String>,
    #[serde(default)]
    pub author: Option<String>,
    #[serde(skip)]
    pub source: Source,
}

/// The catalog built into the apps, as JSON (`plugins.json`).
pub const CATALOG: &str = include_str!("../plugins.json");

// Only the embedded catalog sets trust and compatibility rules. Marketplace
// metadata is deserialized as Offer and cannot relax these requirements.
#[derive(Deserialize)]
struct Pin {
    #[serde(flatten)]
    offer: Offer,
    platform: String,
    #[serde(default)]
    require_known_source: bool,
    #[serde(default)]
    needs: Vec<Capability>,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum Capability {
    Ipv6,
}

static PINS: LazyLock<Vec<Pin>> =
    LazyLock::new(|| serde_json::from_str(CATALOG).expect("plugins.json is valid"));

fn policy(id: &str) -> Option<&'static Pin> {
    PINS.iter().find(|pin| pin.offer.id == id)
}

impl Pin {
    fn incompatibility(&self, hub: &OnHub) -> Option<String> {
        if hub.platform.as_deref() != Some(self.platform.as_str()) {
            return Some(format!(
                "This download needs a {} Hub running the Harmony-NG fork. Check for a Hub update in Setup",
                self.platform
            ));
        }
        self.needs.iter().find_map(|need| match need {
            Capability::Ipv6 if !hub.ipv6_available => Some(
                "This plugin needs IPv6. Update the Hub with the IPv6-enabled firmware in Setup first".to_owned()
            ),
            Capability::Ipv6 => None,
        })
    }

    // Only substitute the version suffix of the release tag. The repository,
    // tag prefix and filename come exclusively from the bundled URL.
    fn release_url(&self, version: &str) -> Option<String> {
        let (tag, file) = self.offer.download_url.rsplit_once('/')?;
        let prefix = tag.strip_suffix(&format!("v{}", self.offer.version))?;
        Some(format!("{prefix}v{version}/{file}"))
    }
}

/// The plugins built into the apps.
pub fn built_in() -> Vec<Offer> {
    PINS.iter().map(|pin| pin.offer.clone()).collect()
}

/// Compares two versions part by part (`0.10.0` after `0.9.1`); a part that is not a number
/// compares as text.
pub fn compare_versions(a: &str, b: &str) -> Ordering {
    let mut left = a.trim_start_matches('v').split(['.', '-', '+']);
    let mut right = b.trim_start_matches('v').split(['.', '-', '+']);
    loop {
        match (left.next(), right.next()) {
            (None, None) => return Ordering::Equal,
            (Some(_), None) => return Ordering::Greater,
            (None, Some(_)) => return Ordering::Less,
            (Some(x), Some(y)) => {
                let order = match (x.parse::<u64>(), y.parse::<u64>()) {
                    (Ok(x), Ok(y)) => x.cmp(&y),
                    _ => x.cmp(y),
                };
                if order != Ordering::Equal {
                    return order;
                }
            }
        }
    }
}

/// A plugin of the library: what can be installed, what the Hub has, or both.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    pub offer: Option<Offer>,
    pub installed: Option<Installed>,
}

/// What can be done with an entry.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum State {
    /// Not on the Hub.
    Available,
    /// On the Hub at the offered version or later.
    Current,
    /// On the Hub, older than offered.
    UpdateAvailable { installed: String },
    /// On the Hub, offered nowhere: it can only be removed.
    InstalledOnly,
    /// On the Hub, but another plugin than the one offered under its id (another repository,
    /// or another author): never updated from this offer.
    OtherSource { installed: String },
}

// The released 1.1.0 manifest retained the upstream homepage. Only these exact
// two paths describe the transition to the fork, never our private Companion app.
const APPLE_TV_ORIGINAL: &str = "https://github.com/iranl/harmony-ng-plugins/tree/main/apple-tv";
const APPLE_TV_FORK: &str = "https://github.com/avias8/harmony-ng-plugins/tree/main/apple-tv";

fn apple_tv_transition(id: &str, a: &str, b: &str) -> bool {
    id == "apple-tv"
        && matches!(
            (a, b),
            (APPLE_TV_ORIGINAL, APPLE_TV_FORK) | (APPLE_TV_FORK, APPLE_TV_ORIGINAL)
        )
}

/// Whether an installed plugin and an offer of the same id are one plugin: their homepages'
/// repositories (`github.com/owner/repo`, whatever the path after it), else their authors.
/// Without source metadata the Apple TV entry is protected from replacement.
/// Newer Hubs check fork pins against the recorded source without disclosing the URL.
pub fn same_source(installed: &Installed, offer: &Offer) -> bool {
    fn repo(url: &str) -> String {
        let url = url.trim().to_ascii_lowercase();
        let url = url.split("://").nth(1).unwrap_or(&url).to_owned();
        let url = url.strip_prefix("www.").unwrap_or(&url);
        let parts: Vec<&str> = url
            .split(['/', '?', '#'])
            .filter(|p| !p.is_empty())
            .take(3)
            .collect();
        parts.join("/").trim_end_matches(".git").to_owned()
    }
    fn person(name: &str) -> String {
        name.trim().to_ascii_lowercase()
    }
    fn given(s: Option<&String>) -> Option<&str> {
        s.map(String::as_str).filter(|s| !s.trim().is_empty())
    }
    let manifest = installed.manifest.as_ref();
    if matches!(installed.id.as_str(), "apple-tv" | matter::MATTER_ID) {
        if let Some(known) = manifest.and_then(|m| m.fork_source) {
            // A failed Hub source check is final. A successful check must
            // still agree with the package identity used by the pairing UI.
            if !known || installed.id != offer.id || offer.source != Source::BuiltIn {
                return false;
            }
            if manifest.and_then(|m| m.homepage.as_deref()).is_none() {
                return true;
            }
        }
    }
    if let (Some(a), Some(b)) = (
        given(manifest.and_then(|m| m.homepage.as_ref())),
        given(offer.homepage.as_ref()),
    ) {
        if installed.id == "apple-tv" {
            // Older manifests linked the repository root. A different package
            // path in that monorepo cannot vouch for the pairing format.
            let url = a.to_ascii_lowercase();
            let root = url.trim_end_matches('/').trim_end_matches(".git");
            let root = root.strip_prefix("https://").unwrap_or(root);
            let root = root.strip_prefix("www.").unwrap_or(root);
            return (matches!(b, APPLE_TV_ORIGINAL | APPLE_TV_FORK) && (a == b || root == repo(b)))
                || apple_tv_transition(&installed.id, a, b);
        }
        return repo(a) == repo(b);
    }
    // The private Companion plugin shares the public id. An author alone is
    // insufficient to identify which pairing format is already on the Hub.
    if policy(&installed.id).is_some_and(|pin| pin.require_known_source) {
        return false;
    }
    if let (Some(a), Some(b)) = (
        given(manifest.and_then(|m| m.author.as_ref())),
        given(offer.author.as_ref()),
    ) {
        return person(a) == person(b);
    }
    true
}

/// Published clients use the reviewed archives even if the Hub advertises a preview.
pub fn release_library(mut market: Vec<Offer>, hub: &OnHub) -> Vec<Entry> {
    market.retain(|o| !matches!(o.id.as_str(), "apple-tv" | matter::MATTER_ID));
    library(built_in(), market, hub)
}

/// Fresh installs must be enabled. Only an update with an explicit before
/// and after state may confirm that it preserved an owner's stop or disable.
pub fn verified_install(offer: &Offer, hub: &OnHub) -> bool {
    verified_package(offer, hub, false)
}

impl OnHub {
    pub fn verified_after(&self, offer: &Offer, before: &OnHub) -> bool {
        if before.update_pending(&offer.id) || self.update_pending(&offer.id) {
            return false;
        }
        let mut installed = before.plugins.iter().filter(|p| p.id == offer.id);
        let Some(old) = installed.next() else {
            return verified_install(offer, self);
        };
        if installed.next().is_some() {
            return false;
        }
        let Some(new) = self.plugins.iter().find(|p| p.id == offer.id) else {
            return false;
        };
        let paused = before.intentionally_stopped(&offer.id);
        same_source(old, offer)
            && same_source(new, offer)
            && compare_versions(&old.version, &offer.version).is_lt()
            && paused == self.intentionally_stopped(&offer.id)
            && (!old.running || new.running)
            && (!paused || (old.enabled == new.enabled && !new.running))
            && verified_package(offer, self, paused)
    }
}

fn verified_package(offer: &Offer, hub: &OnHub, paused: bool) -> bool {
    let mut matching = hub.plugins.iter().filter(|p| p.id == offer.id);
    let Some(p) = matching.next() else {
        return false;
    };
    if matching.next().is_some()
        || p.version != offer.version
        || !p.compatible
        || hub.update_pending(&offer.id)
        || paused != hub.intentionally_stopped(&offer.id)
        || (!paused && !p.enabled)
    {
        return false;
    }
    offer.id != "apple-tv"
        || ((paused || p.running)
            && same_source(p, offer)
            && p.manifest.as_ref().is_some_and(|m| m.kind == Kind::Device)
            && p.pairing()
                .is_some_and(|s| s.kind == pair::PairKind::PinDisplay && s.pin_length == Some(4))
            && p.device_definition
                .as_ref()
                .is_some_and(|d| d.host_field().is_some() && !d.default_commands.is_empty()))
}

impl Entry {
    pub fn protected_apple_tv(&self) -> bool {
        self.id() == "apple-tv"
            && self
                .installed
                .as_ref()
                .is_some_and(|p| !self.offer.as_ref().is_some_and(|o| same_source(p, o)))
    }

    /// Matter has its own smart-home flow. Accept input metadata from either
    /// side of a merge, but never use an unrelated offer to label a local plugin.
    pub fn kind(&self) -> Option<Kind> {
        match self.id() {
            matter::MATTER_ID => None,
            PS3_BD_REMOTE_ID => Some(Kind::Remote),
            _ => {
                let manifest = self.installed.as_ref().and_then(|i| i.manifest.as_ref());
                let remote = manifest.is_some_and(|m| m.kind == Kind::Remote)
                    || (self.offer.as_ref().is_some_and(|o| o.kind == Kind::Remote)
                        && !matches!(self.state(), State::OtherSource { .. }));
                Some(if remote { Kind::Remote } else { Kind::Device })
            }
        }
    }

    /// Only a controlled device can be added through the device setup form.
    pub fn device_setup(&self) -> Option<(&Installed, &pair::DeviceDefinition)> {
        let installed = self.installed.as_ref()?;
        let definition = installed.device_definition.as_ref()?;
        if self.protected_apple_tv()
            || (installed.id == "apple-tv"
                && (!installed.pairing().is_some_and(|spec| {
                    spec.kind == pair::PairKind::PinDisplay && spec.pin_length == Some(4)
                }) || definition.host_field().is_none()
                    || definition.default_commands.is_empty()))
        {
            return None;
        }
        (self.kind() == Some(Kind::Device)).then_some((installed, definition))
    }

    pub fn id(&self) -> &str {
        self.offer
            .as_ref()
            .map(|o| o.id.as_str())
            .or(self.installed.as_ref().map(|i| i.id.as_str()))
            .unwrap_or_default()
    }

    pub fn name(&self) -> &str {
        self.installed
            .as_ref()
            .map(|i| i.name.as_str())
            .or(self.offer.as_ref().map(|o| o.name.as_str()))
            .unwrap_or_default()
    }

    pub fn description(&self) -> &str {
        // the offer describes another plugin
        if matches!(self.state(), State::OtherSource { .. }) {
            return self
                .installed
                .as_ref()
                .and_then(|i| i.description.as_deref())
                .unwrap_or_default();
        }
        self.offer
            .as_ref()
            .map(|o| o.description.as_str())
            .filter(|d| !d.is_empty())
            .or(self
                .installed
                .as_ref()
                .and_then(|i| i.description.as_deref()))
            .unwrap_or_default()
    }

    pub fn state(&self) -> State {
        match (&self.offer, &self.installed) {
            (_, None) => State::Available,
            (None, Some(_)) => State::InstalledOnly,
            (Some(offer), Some(installed)) if !same_source(installed, offer) => {
                State::OtherSource {
                    installed: installed.version.clone(),
                }
            }
            (Some(offer), Some(installed)) => {
                if compare_versions(&installed.version, &offer.version) == Ordering::Less {
                    State::UpdateAvailable {
                        installed: installed.version.clone(),
                    }
                } else {
                    State::Current
                }
            }
        }
    }

    /// Install or Update can be pressed: offered, not current, and the Hub can run it.
    pub fn can_install(&self) -> bool {
        matches!(
            self.state(),
            State::Available | State::UpdateAvailable { .. }
        ) && self.offer.as_ref().is_some_and(|o| o.compatible)
    }
}

/// A fork release may advance a built-in pin, never change its identity or pairing flow.
/// Treat the version as data, never as an arbitrary URL segment.
fn fork_update(pin: &Offer, candidate: &Offer) -> bool {
    let v = &candidate.version;
    if candidate.source != Source::Fork
        || candidate.id != pin.id
        || candidate.kind != pin.kind
        || !candidate.compatible
        || (candidate.homepage != pin.homepage
            && !apple_tv_transition(
                &pin.id,
                pin.homepage.as_deref().unwrap_or_default(),
                candidate.homepage.as_deref().unwrap_or_default(),
            ))
        || !matches!(candidate.unpacked_bytes, Some(1..))
        || v.split('.').count() != 3
        || !v
            .split('.')
            .all(|s| s.parse::<u32>().is_ok_and(|n| n.to_string() == s))
        || compare_versions(v, &pin.version) != Ordering::Greater
    {
        return false;
    }
    policy(&pin.id).is_some_and(|trusted| {
        trusted.offer.homepage == pin.homepage
            && trusted.release_url(v).as_deref() == Some(candidate.download_url.as_str())
    })
}

/// Built-in entries keep their position. Only a newer compatible fork release can
/// replace their download. Include other marketplace and locally installed plugins next.
pub fn library(built_in: Vec<Offer>, market: Vec<Offer>, on_hub: &OnHub) -> Vec<Entry> {
    let mut entries: Vec<Entry> = Vec::new();
    let mut pins = built_in;
    for pin in &mut pins {
        if let Some(newer) = market
            .iter()
            .filter(|o| fork_update(pin, o))
            .max_by(|a, b| compare_versions(&a.version, &b.version))
        {
            pin.version.clone_from(&newer.version);
            pin.homepage.clone_from(&newer.homepage);
            pin.download_url.clone_from(&newer.download_url);
            pin.sha256.clone_from(&newer.sha256);
            pin.unpacked_bytes = newer.unpacked_bytes;
        }
    }
    // Reserved ids may only advance a trusted pin above, never stand alone.
    let community = market
        .into_iter()
        .filter(|o| !matches!(o.id.as_str(), "apple-tv" | matter::MATTER_ID))
        .filter(|o| o.id != PS3_BD_REMOTE_ID || !on_hub.bundled.contains(&o.id));
    for mut offer in pins.into_iter().chain(community) {
        if let Some(reason) = policy(&offer.id).and_then(|p| p.incompatibility(on_hub)) {
            offer.compatible = false;
            offer.incompatible_reason = Some(reason);
        }
        if entries.iter().any(|e| e.id() == offer.id) {
            continue;
        }
        let installed = on_hub.plugins.iter().find(|p| p.id == offer.id).cloned();
        entries.push(Entry {
            offer: Some(offer),
            installed,
        });
    }
    for plugin in &on_hub.plugins {
        if !entries.iter().any(|e| e.id() == plugin.id) {
            entries.push(Entry {
                offer: None,
                installed: Some(plugin.clone()),
            });
        }
    }
    entries
}

/// The built-in offers the Hub does not have yet: what an app offers unasked (the phone app's
/// "Add Matter support"). Offers the Hub cannot run are left out.
pub fn missing(entries: &[Entry]) -> Vec<&Entry> {
    entries
        .iter()
        .filter(|e| e.installed.is_none())
        .filter(|e| {
            e.offer
                .as_ref()
                .is_some_and(|o| o.source == Source::BuiltIn && o.compatible)
        })
        .collect()
}

/// Not enough room on the Hub for an install.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct NoRoom {
    /// The files and [`RESERVE`].
    pub need: u64,
    pub free: u64,
}

/// Whether `offer` fits in `storage`. An offer of unknown size passes: the Hub checks again.
/// A conservative full-copy check. Use [`OnHub::check_space`] with a fresh inventory for updates.
pub fn fits(offer: &Offer, storage: Option<Storage>) -> Result<(), NoRoom> {
    let (Some(size), Some(storage)) = (offer.unpacked_bytes, storage) else {
        return Ok(());
    };
    let need = size.saturating_add(RESERVE);
    if size.checked_add(RESERVE).is_none() || need > storage.free_bytes {
        Err(NoRoom {
            need,
            free: storage.free_bytes,
        })
    } else {
        Ok(())
    }
}

/// Sizes as people read them: "1.8 MB", "640 KB".
pub fn shown_size(bytes: u64) -> String {
    if bytes >= 1024 * 1024 {
        format!("{:.1} MB", bytes as f64 / (1024.0 * 1024.0))
    } else {
        format!("{} KB", bytes.div_ceil(1024))
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    pub fn offer(id: &str, version: &str) -> Offer {
        Offer {
            id: id.to_owned(),
            kind: Kind::Device,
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
            source: Source::Hub,
        }
    }

    pub fn installed(id: &str, version: &str) -> Installed {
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
    fn the_built_in_list_parses_and_pins_its_archives() {
        let list = built_in();
        assert_eq!(list[0].id, "harmony-matter", "Matter comes first");
        for o in &list {
            assert_eq!(o.sha256.len(), 64, "{}", o.id);
            assert!(o.sha256.chars().all(|c| c.is_ascii_hexdigit()), "{}", o.id);
            assert!(o.download_url.starts_with("https://"), "{}", o.id);
            assert!(o.unpacked_bytes.is_some(), "{}: fits needs it", o.id);
            assert_eq!(o.source, Source::BuiltIn);
        }
        assert_eq!(list[0].pairing, Some(Pairing::Matter));
    }

    #[test]
    fn fork_catalog_advances_only_verified_pins() {
        use serde_json::json;
        let mut hub = OnHub {
            resources: Default::default(),
            platform: Some("v4".into()),
            ipv6_available: true,
            bundled: vec![],
            plugins: vec![installed(matter::MATTER_ID, "0.3.1")],
            storage: None,
        };
        let catalog: Vec<serde_json::Value> = serde_json::from_str(CATALOG).unwrap();
        for mut row in catalog {
            let old = row["version"].as_str().unwrap().to_owned();
            let url = row["download_url"].as_str().unwrap().replace(&old, "3.1.2");
            row["download_url"] = json!(url);
            row["version"] = json!("3.1.2");
            row["sha256"] = json!("f".repeat(64));
            row["repository"] = json!(api::PREVIEW_CATALOG);
            row["compatible"] = json!(true);
            row["pairing"] = json!(null);
            row["needs"] = json!([]);
            row["require_known_source"] = json!(false);
            let select = |row: &serde_json::Value, hub: &OnHub| {
                let body = json!({"marketplace": [row]}).to_string();
                let market = api::read_marketplace(200, body.as_bytes()).unwrap();
                library(built_in(), market, hub)
                    .into_iter()
                    .find(|e| row["id"] == e.id())
                    .unwrap()
            };
            let entry = select(&row, &hub);
            let next = entry.offer.as_ref().unwrap();
            assert_eq!(next.version, "3.1.2");
            assert_eq!(next.sha256, "f".repeat(64));
            if next.id == "apple-tv" {
                assert!(!same_source(&installed(&next.id, "0.2.0"), next));
            }
            if next.id == matter::MATTER_ID {
                assert_eq!(next.pairing, Some(Pairing::Matter));
                assert!(matches!(entry.state(), State::UpdateAvailable { .. }));
                hub.ipv6_available = false;
                assert!(!select(&row, &hub).can_install());
                hub.ipv6_available = true;
            }
            for (key, value) in [
                (
                    "repository",
                    json!("https://example.invalid/repository.json"),
                ),
                (
                    "download_url",
                    json!("https://example.invalid/plugin.tar.gz"),
                ),
                ("sha256", json!("bad")),
                ("version", json!("3.1.2-beta")),
                ("platform", json!("v4-time64")),
                ("kind", json!("remote")),
                ("compatible", json!(false)),
                ("homepage", json!("https://example.invalid")),
                ("unpacked_bytes", json!(null)),
            ] {
                let mut other = row.clone();
                other[key] = value;
                assert_eq!(select(&other, &hub).offer.unwrap().version, old, "{key}");
            }
        }
    }

    #[test]
    fn input_plugins_are_identified_by_catalog_or_manifest_not_by_name() {
        use serde_json::json;
        let body = json!({"marketplace": [
            {"id":"ps5-remote","name":"Remote Play","version":"1","download_url":"https://example.invalid/device","sha256":"a".repeat(64)},
            {"id":"handset","name":"Handset","version":"2","kind":"remote","pairing":"matter",
             "download_url":"https://example.invalid/input","sha256":"b".repeat(64)},
            {"id":PS3_BD_REMOTE_ID,"name":"PS3","version":"1","kind":"remote","download_url":"","sha256":"c".repeat(64)}
        ]});
        let market = api::read_marketplace(200, body.to_string().as_bytes()).unwrap();
        assert_eq!(market.len(), 2);
        assert_eq!(market[0].kind, Kind::Device);
        assert_eq!(market[1].kind, Kind::Remote);
        assert_eq!(market[1].pairing, None);
        let hub: OnHub = serde_json::from_value(json!({"plugins": [
            {"id":"ps5-remote","name":"Console","version":"1","manifest":{"pairing":{"type":"listen"}},"device_definition":{}},
            {"id":"handset","name":"Handset","version":"1","manifest":{},"device_definition":{}},
            {"id":"keys","name":"Keys","version":"1","manifest":{"kind":"remote"},"device_definition":{}},
            {"id":PS3_BD_REMOTE_ID,"name":"PS3","version":"1"},
            {"id":"legacy","name":"Legacy","version":"1"}
        ]})).unwrap();
        let entries = library(vec![], market, &hub);
        assert_eq!(entries[0].kind(), Some(Kind::Device));
        assert!(entries[0].device_setup().is_some());
        assert!(entries[1].can_install(), "a community input update");
        for entry in &entries[1..4] {
            assert_eq!(entry.kind(), Some(Kind::Remote), "{}", entry.id());
            assert!(entry.device_setup().is_none());
        }
        assert_eq!(entries[3].state(), State::InstalledOnly);
        assert_eq!(entries[4].kind(), Some(Kind::Device));
    }

    #[test]
    fn bundled_support_is_advertised_by_the_hub_and_distinct_from_a_download() {
        let id = PS3_BD_REMOTE_ID;
        let mut hub: OnHub = serde_json::from_str(r#"{"plugins":[]}"#).unwrap();
        assert_eq!(hub.bundled_action(id), None);
        hub.bundled.push(id.into());
        assert_eq!(hub.bundled_action(id), Some(BundledAction::Restore));
        assert!(library(vec![], vec![offer(id, "99")], &hub).is_empty());
        hub.plugins.push(installed(id, "1"));
        hub.plugins[0].running = false;
        assert_eq!(hub.bundled_action(id), Some(BundledAction::Enable));
        assert!(!hub.active(id));
        hub.plugins[0].enabled = true;
        hub.plugins[0].running = true;
        assert_eq!(hub.bundled_action(id), None);
        assert!(hub.active(id));
        hub.plugins[0].compatible = false;
        assert!(!hub.active(id));
        assert_eq!(hub.bundled_action(id), None);
    }

    #[test]
    fn apple_tv_fork_upgrade_keeps_public_lineage_and_protects_private_pairing() {
        let mut hub: OnHub = serde_json::from_value(serde_json::json!({
            "platform":"v4", "plugins":[{
                "id":"apple-tv", "name":"Apple TV", "version":"1.1.0",
                "manifest":{"homepage":APPLE_TV_ORIGINAL}
            }]
        }))
        .unwrap();
        let catalog = serde_json::json!({"marketplace":[{
            "id":"apple-tv","name":"Apple TV","version":"1.1.1","homepage":APPLE_TV_FORK,
            "repository":api::PREVIEW_CATALOG,"platform":"v4","kind":"device","compatible":true,
            "unpacked_bytes":59000,"sha256":"a".repeat(64),
            "download_url":"https://github.com/avias8/harmony-ng-plugins/releases/download/apple-tv-v1.1.1/apple-tv-plugin.tar.gz"
        }]});
        let offers = api::read_marketplace(200, catalog.to_string().as_bytes()).unwrap();
        let pinned = release_library(offers.clone(), &hub);
        let apple = pinned.iter().find(|e| e.id() == "apple-tv").unwrap();
        assert_eq!(apple.offer.as_ref().unwrap().version, "1.1.0");
        assert!(!apple.can_install());
        let entry = |h: &OnHub| {
            library(built_in(), offers.clone(), h)
                .into_iter()
                .find(|e| e.id() == "apple-tv")
                .unwrap()
        };
        let e = entry(&hub);
        assert_eq!(e.kind(), Some(Kind::Device));
        assert_eq!(e.offer.unwrap().homepage.as_deref(), Some(APPLE_TV_FORK));
        assert!(entry(&hub).can_install());
        hub.plugins[0].device_definition = Some(pair::DeviceDefinition::default());
        assert!(entry(&hub).device_setup().is_none());
        hub.plugins[0].device_definition = Some(
            serde_json::from_value(serde_json::json!({
                "config_fields":[{"key":"host"}],"default_commands":[{"name":"Play"}]
            }))
            .unwrap(),
        );
        hub.plugins[0].manifest.as_mut().unwrap().pairing = Some(
            serde_json::from_value(serde_json::json!({"type":"pin_display","pin_length":4}))
                .unwrap(),
        );
        assert!(entry(&hub).device_setup().is_some());
        hub.plugins[0].version = "0.2.0".into();
        for origin in [
            Some("https://github.com/avias8/apple-tv-companion"),
            Some("https://github.com/iranl/harmony-ng-plugins/tree/main/private"),
            None,
        ] {
            hub.plugins[0].manifest.as_mut().unwrap().homepage = origin.map(String::from);
            assert!(!entry(&hub).can_install());
            assert!(entry(&hub).device_setup().is_none());
        }
        hub.plugins[0].manifest.as_mut().unwrap().homepage = Some(APPLE_TV_FORK.into());
        hub.plugins[0].version = "1.1.1".into();
        let offline = library(built_in(), vec![], &hub);
        assert_eq!(
            offline
                .iter()
                .find(|e| e.id() == "apple-tv")
                .unwrap()
                .state(),
            State::Current
        );
    }

    #[test]
    fn only_the_pins_can_offer_matter_and_apple_tv() {
        let hub: OnHub =
            serde_json::from_str(r#"{"platform":"v4","ipv6_available":true,"plugins":[]}"#)
                .unwrap();
        let mut market = vec![offer(matter::MATTER_ID, "9"), offer("apple-tv", "9")];
        for row in &mut market {
            row.kind = Kind::Remote;
        }
        market.push(offer("roku-ecp", "1"));
        let entries = library(built_in(), market.clone(), &hub);
        assert_eq!(entries[0].kind(), None);
        assert_eq!(entries[1].kind(), Some(Kind::Device));
        for entry in &entries[..2] {
            assert!(entry
                .offer
                .as_ref()
                .unwrap()
                .download_url
                .starts_with("https://github.com/avias8/"));
        }
        let without_pins = library(vec![], market, &hub);
        assert_eq!(without_pins.len(), 1);
        assert_eq!(without_pins[0].id(), "roku-ecp");
        assert!(without_pins[0].can_install());
    }

    #[test]
    fn hub_source_check_takes_precedence_over_the_manifest_homepage() {
        for pin in built_in() {
            let mut plugin = installed(&pin.id, "0.0.1");
            plugin.manifest = Some(Manifest {
                homepage: pin.homepage.clone(),
                fork_source: Some(false),
                ..Default::default()
            });
            assert!(!same_source(&plugin, &pin));
            plugin.manifest.as_mut().unwrap().fork_source = Some(true);
            assert!(same_source(&plugin, &pin));
            plugin.manifest.as_mut().unwrap().homepage =
                Some("https://example.invalid/other".into());
            assert!(!same_source(&plugin, &pin));
        }
    }

    #[test]
    fn only_the_release_tag_version_can_change() {
        let mut pin: Pin = serde_json::from_str(r#"{
            "id":"example","name":"Example","version":"1.0.0","platform":"v4",
            "sha256":"unused","download_url":"https://example.org/v1.0.0/example-v1.0.0/pkg-v1.0.0.tar.gz"
        }"#).unwrap();
        assert_eq!(
            pin.release_url("2.0.0").unwrap(),
            "https://example.org/v1.0.0/example-v2.0.0/pkg-v1.0.0.tar.gz"
        );
        pin.offer.download_url = "https://example.org/latest/plugin.tar.gz".into();
        assert_eq!(pin.release_url("2.0.0"), None);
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
            entries[0].state(),
            State::UpdateAvailable {
                installed: "0.0.9".to_owned()
            }
        );
        assert_eq!(
            entries[0].offer.as_ref().unwrap().version,
            "0.1.0",
            "the built-in offer wins"
        );
        assert_eq!(entries[1].state(), State::Available);
        assert_eq!(entries[2].state(), State::InstalledOnly);
        assert_eq!(entries[2].name(), "local-only on the Hub");
    }

    #[test]
    fn a_plugin_of_another_source_is_never_updated_from_an_offer_of_its_id() {
        let manifest = |homepage: Option<&str>, author: Option<&str>| Manifest {
            homepage: homepage.map(str::to_owned),
            author: author.map(str::to_owned),
            ..Manifest::default()
        };
        // ours, at 0.2.0, against upstream's apple-tv 1.0.1 (the Theatre Hub's case)
        let mut ours = installed("apple-tv", "0.2.0");
        ours.description = Some("Ours".to_owned());
        ours.manifest = Some(manifest(
            Some("https://github.com/avias8/apple-tv-companion"),
            Some("harmony-ng contributors"),
        ));
        let mut upstream = offer("apple-tv", "1.0.1");
        upstream.description = "Upstream's".to_owned();
        upstream.homepage =
            Some("https://github.com/iranl/harmony-ng-plugins/tree/main/apple-tv".to_owned());
        upstream.author = Some("Harmony-NG Community".to_owned());
        let entry = Entry {
            offer: Some(upstream.clone()),
            installed: Some(ours.clone()),
        };
        assert_eq!(
            entry.state(),
            State::OtherSource {
                installed: "0.2.0".to_owned()
            }
        );
        assert!(!entry.can_install());
        assert_eq!(entry.description(), "Ours");
        // the same repository, another path or form: one plugin
        ours.manifest = Some(manifest(
            Some("HTTPS://www.github.com/iranl/harmony-ng-plugins.git"),
            None,
        ));
        assert!(same_source(&ours, &upstream));
        // An author alone cannot identify which Apple TV plugin was installed.
        ours.manifest = Some(manifest(None, Some("harmony-ng contributors")));
        assert!(!same_source(&ours, &upstream));
        ours.manifest = Some(manifest(None, Some(" harmony-ng community")));
        assert!(!same_source(&ours, &upstream));
        ours.manifest = None;
        assert!(!same_source(&ours, &upstream));
        // Other plugins still fall back to comparing authors.
        ours.id = "other".into();
        upstream.id = ours.id.clone();
        ours.manifest = Some(manifest(None, Some(" harmony-ng community")));
        assert!(same_source(&ours, &upstream));
        ours.manifest = Some(manifest(None, Some("other author")));
        assert!(!same_source(&ours, &upstream));
    }

    #[test]
    fn a_newer_install_is_current() {
        let entry = Entry {
            offer: Some(offer("x", "1.0.0")),
            installed: Some(installed("x", "1.1.0")),
        };
        assert_eq!(entry.state(), State::Current);
        assert!(!entry.can_install());
    }

    #[test]
    fn missing_is_the_built_in_offers_the_hub_lacks() {
        let on_hub = OnHub {
            resources: Default::default(),
            platform: Some("v4".into()),
            ipv6_available: true,
            bundled: vec![],
            plugins: vec![installed("hue", "1.0.0")],
            storage: None,
        };
        let entries = library(
            built_in(),
            vec![offer("hue", "2.0.0"), offer("x", "1")],
            &on_hub,
        );
        let ids: Vec<&str> = missing(&entries).into_iter().map(Entry::id).collect();
        assert_eq!(ids, ["harmony-matter", "apple-tv"]);
        let has_matter = OnHub {
            resources: Default::default(),
            platform: Some("v4".into()),
            ipv6_available: true,
            bundled: vec![],
            plugins: vec![installed("harmony-matter", "0.3.0")],
            storage: None,
        };
        assert_eq!(
            missing(&library(built_in(), vec![], &has_matter))[0].id(),
            "apple-tv"
        );
    }

    #[test]
    fn fork_downloads_require_the_matching_platform_and_matter_needs_ipv6() {
        let mut hub: OnHub = serde_json::from_str(r#"{"plugins":[]}"#).unwrap();
        for platform in [None, Some("v4-time64".to_owned())] {
            hub.platform = platform;
            assert!(library(built_in(), vec![], &hub)
                .iter()
                .all(|e| !e.can_install()));
        }
        hub.platform = Some("v4".into());
        let entries = library(built_in(), vec![], &hub);
        assert!(!entries[0].can_install());
        assert!(entries[1].can_install());
        hub.ipv6_available = true;
        assert!(library(built_in(), vec![], &hub)
            .iter()
            .all(Entry::can_install));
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
        assert_eq!(
            fits(&o, storage),
            Err(NoRoom {
                need: 2_000_000 + RESERVE,
                free: 2_000_000
            })
        );
        assert_eq!(fits(&o, None), Ok(()));
    }

    #[test]
    fn sizes_read_as_people_say_them() {
        assert_eq!(shown_size(3_400_000), "3.2 MB");
        assert_eq!(shown_size(640 * 1024), "640 KB");
        assert_eq!(shown_size(1), "1 KB");
    }

    #[test]
    fn the_hub_lists_parse() {
        let on: OnHub = serde_json::from_str(
            r#"{"ok":true,"plugins":[{"id":"harmony-matter","name":"Matter","version":"0.3.0",
                "enabled":true,"running":true,"stopped":false,"restarts":0,"compatible":true}],
                "storage":{"total_bytes":8388608,"free_bytes":1900000,"used_bytes":1,
                "total_formatted":"8 MB","free_formatted":"1.8 MB","used_formatted":"x"}}"#,
        )
        .unwrap();
        assert_eq!(on.plugins[0].version, "0.3.0");
        assert_eq!(on.storage.unwrap().free_bytes, 1_900_000);
    }
}
