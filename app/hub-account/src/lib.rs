//! Local Hub account authentication only. The AutoFill identifier is display/copy text.
//! No network client in this crate accepts an arbitrary URL or follows a redirect.
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::net::{IpAddr, ToSocketAddrs};
use zeroize::{Zeroize, Zeroizing};

pub mod mdns;
pub mod ram;
mod vault;
#[cfg(any(target_os = "linux", target_os = "macos", target_os = "android"))]
pub use vault::Entry as VaultEntry;
pub use vault::{Profile, SystemVault, Vault};

pub const AUTOFILL_URL: &str = "https://harmony-ng.downwithmusk.ca/";
pub const AUTOFILL_HOST: &str = "harmony-ng.downwithmusk.ca";
pub const HTTP_WARNING: &str =
    "This Hub uses unencrypted HTTP. Sign in only on a trusted local network.";
pub const DEFAULT_USER: &str = "admin";
pub const PORT: u16 = 8089;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum App {
    Setup,
    Companion,
    Shell,
}

impl App {
    pub fn label(self) -> &'static str {
        match self {
            Self::Setup => "Harmony-NG Setup",
            Self::Companion => "Harmony-NG Companion",
            Self::Shell => "Harmony-NG Desktop",
        }
    }
}

pub const MAX_USERNAME_BYTES: usize = 63;
pub const MIN_PASSWORD_CHARS: usize = 8;
pub const MAX_PASSWORD_BYTES: usize = 128;

pub fn valid_username(user: &str) -> bool {
    let user = user.trim();
    !user.is_empty()
        && user.len() <= MAX_USERNAME_BYTES
        && user
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'.' | b'@' | b'+' | b'-'))
}

pub fn check_new_account(user: &str, password: &str, confirm: &str) -> Result<(), Error> {
    if !valid_username(user) {
        return Err(Error::InvalidUsername);
    }
    if password.chars().count() < MIN_PASSWORD_CHARS
        || password.len() > MAX_PASSWORD_BYTES
        || password.contains(['\0', '\r', '\n'])
        || password != confirm
    {
        return Err(Error::Rejected);
    }
    Ok(())
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    Address,
    Changed,
    Unreachable,
    Rejected,
    InvalidUsername,
    LegacyUsernameLimit,
    Locked,
    Permission,
    AuthOff,
    Invalid,
    Unsupported,
    Storage,
    Revoked,
    Conflict,
    Unconfirmed,
    Cancelled,
    CheckAccount,
}
impl Error {
    pub fn message(self) -> &'static str {
        match self {
            Self::Address => "Choose a local Hub address. The AutoFill website is only a label in your password manager.",
            Self::Changed => "The Hub identity changed or could not be confirmed. Select your Hub again.",
            Self::Unreachable => "Check the Hub and local network, then try again. Saved access was kept.",
            Self::Rejected => "Check the Hub username and password, then try again.",
            Self::InvalidUsername => "Usernames use 1 to 63 letters, digits, '.', '_', '@', '+' or '-'.",
            Self::LegacyUsernameLimit => "This Hub firmware requires a shorter username (at most 31 characters). Upgrade the Hub firmware or use a shorter name such as admin.",
            Self::Locked => "The Hub is limiting sign-in attempts. Wait and try again.",
            Self::Permission => "This action needs a Hub administrator. Sign in with an authorized account.",
            Self::AuthOff => "Sign-in is off on this Hub. Select it again to check its settings.",
            Self::Invalid => "The Hub sent an unexpected reply. Check its address and firmware.",
            Self::Unsupported => "This Hub cannot confirm remembered access. Sign in once instead.",
            #[cfg(target_os = "linux")]
            Self::Storage => "Saved access is unavailable. Unlock your desktop keyring or sign in once.",
            #[cfg(target_os = "macos")]
            Self::Storage => "Saved access is unavailable. Check Keychain access or sign in once.",
            #[cfg(target_os = "android")]
            Self::Storage => "Android Keystore is unavailable. Sign in once or unlock your device and try again.",
            #[cfg(not(any(target_os = "linux", target_os = "macos", target_os = "android")))]
            Self::Storage => "Windows could not update saved access. Check Credential Manager on this PC.",
            Self::Revoked => "Your Hub session expired or was revoked. Sign in again.",
            Self::Conflict => "This account already has saved access. Use it or forget it before remembering again.",
            Self::Unconfirmed => "Access was removed from this computer. The Hub could not confirm revocation. Remove the app’s token on the Hub.",
            Self::CheckAccount => "Account setup was interrupted. Select the Hub again and check whether sign-in is on before retrying.",
            Self::Cancelled => "Sign-in cancelled. Choose the Hub and try again.",
        }
    }
}

pub fn local(address: IpAddr) -> bool {
    match address {
        IpAddr::V4(ip) => ip.is_private() || ip.is_loopback() || ip.is_link_local(),
        IpAddr::V6(ip) => ip.is_loopback() || ip.is_unique_local() || ip.is_unicast_link_local(),
    }
}

pub fn reserved(host: &str) -> bool {
    host.trim()
        .trim_end_matches('.')
        .eq_ignore_ascii_case(AUTOFILL_HOST)
}

/// Resolve once, fail closed on public or ambiguous addresses, then pin the
/// literal peer throughout the challenge. No credentials in URL components.
pub fn local_address(host: &str) -> Result<IpAddr, Error> {
    let name = host.trim().trim_end_matches('.');
    if reserved(name) || name.is_empty() {
        return Err(Error::Address);
    }
    if let Ok(ip) = name.parse() {
        return local(ip).then_some(ip).ok_or(Error::Address);
    }
    if name.len() > 253
        || !name.split('.').all(|part| {
            !part.is_empty()
                && part.len() <= 63
                && part.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
        })
    {
        return Err(Error::Address);
    }
    let mut addresses = (name, PORT)
        .to_socket_addrs()
        .map_err(|_| Error::Unreachable)?
        .map(|a| a.ip());
    let first = addresses.next().ok_or(Error::Unreachable)?;
    if !local(first) || addresses.any(|ip| ip != first) {
        return Err(Error::Address);
    }
    Ok(first)
}
fn valid_id(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 128
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-_.".contains(&b))
        && !["unknown", "undefined", "null", "0"]
            .iter()
            .any(|v| s.eq_ignore_ascii_case(v))
}

// Mirrors the mDNS responder in payload/source/hub_mdns.c. A hostname
// can reveal a factory identifier. Do not put it on the public domain,
// log it or manufacture a second URI from a display name or a bare IP.
const HOST_PREFIX: &str = "harmony-ng-";
fn unit_hostname(unit: &str) -> Option<String> {
    if !valid_id(unit)
        || HOST_PREFIX.len() + unit.len() > 63
        || !unit.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
        || unit.starts_with('-')
        || unit.ends_with('-')
    {
        return None;
    }
    Some(format!("{HOST_PREFIX}{unit}.local"))
}
fn display_name(s: &str) -> String {
    let name: String = s
        .chars()
        .filter(|c| !c.is_control() && !matches!(c,'\u{202a}'..='\u{202e}'|'\u{2066}'..='\u{2069}'))
        .take(80)
        .collect();
    if name.trim().is_empty() {
        "Harmony Hub".into()
    } else {
        name.trim().to_owned()
    }
}

/// A selected local peer. Unit ID comes from a fresh, directed discovery
/// response. Nothing from an IP-only selection qualifies for automatic reuse.
#[derive(Clone, PartialEq, Eq)]
pub struct Target {
    address: IpAddr,
    name: String,
    unit: Option<String>,
}
impl Target {
    pub fn select(host: &str, chosen: Option<&mdns::FoundHub>) -> Result<Self, Error> {
        let ip = local_address(host)?;
        Self::from_probe(ip, chosen, mdns::identity(ip))?.check_hostname(host)
    }
    // Some clients select a discovery entry by ID before resolving its
    // hostname. Resolve once and verify both inputs against the live peer.
    pub fn select_by_id(host: &str, unit: Option<&str>) -> Result<Self, Error> {
        let target = Self::select(host, None)?;
        if unit.is_some() && target.unit.as_deref() != unit {
            return Err(Error::Changed);
        }
        Ok(target)
    }
    fn check_hostname(self, host: &str) -> Result<Self, Error> {
        let normalized = host.trim().trim_end_matches('.').to_ascii_lowercase();
        if normalized.starts_with(HOST_PREFIX)
            && normalized.ends_with(".local")
            && !self
                .unit
                .as_deref()
                .and_then(unit_hostname)
                .is_some_and(|name| name.eq_ignore_ascii_case(&normalized))
        {
            // An obsolete .local record must never select a replacement
            // Hub, even if that Hub has its own valid saved account.
            return Err(Error::Changed);
        }
        Ok(self)
    }
    /// Secondary password-manager URI. Only direct, identified Hubs qualify.
    /// Network requests continue to use the pinned numeric peer in origin().
    pub fn password_manager_uri(&self) -> Option<String> {
        let host = unit_hostname(self.unit.as_deref()?)?;
        Some(format!("http://{host}:{PORT}"))
    }
    fn from_probe(
        address: IpAddr,
        chosen: Option<&mdns::FoundHub>,
        live: Option<mdns::FoundHub>,
    ) -> Result<Self, Error> {
        if !local(address) {
            return Err(Error::Address);
        }
        if chosen.is_some_and(|h| h.address != address) {
            return Err(Error::Changed);
        }
        if let Some(hub) = live {
            if hub.address != address
                || !valid_id(&hub.id)
                || chosen.is_some_and(|c| c.id != hub.id)
            {
                return Err(Error::Changed);
            }
            return Ok(Self {
                address,
                name: display_name(&hub.name),
                unit: Some(hub.id),
            });
        }
        if chosen.is_some() {
            return Err(Error::Changed);
        }
        Ok(Self {
            address,
            name: "Manual Hub".into(),
            unit: None,
        })
    }
    pub fn ip(&self) -> IpAddr {
        self.address
    }
    pub fn name(&self) -> &str {
        &self.name
    }
    pub fn identified(&self) -> bool {
        self.unit.is_some()
    }
    /// Compare discovery with an already verified installer identity without
    /// exposing the raw factory serial to the view or serializing the digest.
    pub fn matches_factory_digest(&self, expected: &[u8; 32]) -> bool {
        use sha2::{Digest, Sha256};
        self.unit
            .as_ref()
            .is_some_and(|id| Sha256::digest(id.as_bytes()).as_slice() == expected)
    }
    pub fn origin(&self) -> String {
        format!("http://{}", std::net::SocketAddr::new(self.address, PORT))
    }
    pub fn verify(&self) -> Result<(), Error> {
        self.verify_with(mdns::identity)
    }
    fn verify_with(
        &self,
        probe: impl FnOnce(IpAddr) -> Option<mdns::FoundHub>,
    ) -> Result<(), Error> {
        self.check_peer(probe, true)
    }
    fn check_peer(
        &self,
        probe: impl FnOnce(IpAddr) -> Option<mdns::FoundHub>,
        require_auth: bool,
    ) -> Result<(), Error> {
        if let Some(id) = &self.unit {
            let found = probe(self.address).ok_or(Error::Changed)?;
            if found.address != self.address || &found.id != id {
                return Err(Error::Changed);
            }
            if found.auth && !require_auth {
                return Err(Error::Changed);
            }
            if !found.auth && require_auth {
                return Err(Error::AuthOff);
            }
        }
        Ok(())
    }
}

/// There is no Debug or Display implementation for any secret-bearing value.
#[derive(Clone, Serialize, Deserialize)]
struct Secret(String);
impl Drop for Secret {
    fn drop(&mut self) {
        self.0.zeroize()
    }
}
fn hex(value: &str, prefix: &str, n: usize) -> bool {
    value
        .strip_prefix(prefix)
        .is_some_and(|rest| rest.len() == n && rest.bytes().all(|b| b.is_ascii_hexdigit()))
}
/// A one-time login must never smuggle in a persistent token or a header.
pub fn temporary_bearer(value: &str) -> bool {
    !value.starts_with("pat_")
        && !value.is_empty()
        && value.len() <= 512
        && value
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"-._~+/=".contains(&c))
}

#[derive(Clone)]
pub struct Access {
    ram: std::sync::Arc<ram::Session>,
    target: Target,
    user: String,
    role: String,
    secret: Secret,
    saved: Option<Profile>,
    pub notice: Option<&'static str>,
    /// Firmware flagged pre-existing accounts or grants on enabling sign-in.
    /// Never retain the raw inventory or assume that it is safe to remove.
    pub review_existing: bool,
}
impl Access {
    pub fn target(&self) -> &Target {
        &self.target
    }
    pub fn username(&self) -> &str {
        &self.user
    }
    pub fn role(&self) -> &str {
        &self.role
    }
    pub fn profile(&self) -> Option<&Profile> {
        self.saved.as_ref()
    }
    /// Only pass to the transport of this access's selected, pinned peer.
    pub fn bearer(&self) -> &str {
        &self.secret.0
    }
}

/// Adapters use the fixed HTTP port on the supplied *numeric* peer, without
/// redirects, proxies, cookies, body diagnostics or implicit retries.
pub trait Wire {
    fn exchange(
        &self,
        address: IpAddr,
        method: &'static str,
        path: &str,
        token: Option<&str>,
        json: Option<&str>,
    ) -> Result<(u16, Vec<u8>), Error>;
    fn identity(&self, ip: IpAddr) -> Option<mdns::FoundHub> {
        mdns::identity(ip)
    }
}

/// Per-view cancellation fence. A cancelled view cannot begin another request,
/// publish a late login to the next form or keep an in-flight persistent grant.
#[derive(Clone, Default)]
pub struct Attempt(std::sync::Arc<std::sync::atomic::AtomicBool>);
impl Attempt {
    pub fn cancel(&self) {
        self.0.store(true, std::sync::atomic::Ordering::Release);
    }
    pub fn active(&self) -> bool {
        !self.0.load(std::sync::atomic::Ordering::Acquire)
    }
    pub fn current(&self, other: &Attempt) -> bool {
        self.active() && std::sync::Arc::ptr_eq(&self.0, &other.0)
    }
    fn check(&self) -> Result<(), Error> {
        self.active().then_some(()).ok_or(Error::Cancelled)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Mode {
    Once,
    Remember,
}

pub const ONCE_ONLY: &str =
    "Signed in once. This Hub could not confirm saved access. You can continue with this session.";
#[cfg(target_os = "linux")]
pub const STORAGE_ONCE: &str =
    "Signed in once. Check your desktop keyring before trying to remember this Hub again.";
#[cfg(target_os = "android")]
pub const STORAGE_ONCE: &str =
    "Signed in once. Android could not protect the saved sign-in on this device.";
#[cfg(target_os = "macos")]
pub const STORAGE_ONCE: &str =
    "Signed in once. Check Keychain access before trying to remember this Hub again.";
#[cfg(not(any(target_os = "linux", target_os = "macos", target_os = "android")))]
pub const STORAGE_ONCE: &str =
    "Signed in once. Windows could not save access. Check Credential Manager before trying again.";
pub const CLEANUP_REQUIRED: &str =
    "Signed in once. Check the Hub’s token list and remove any unused token created for this app.";

/// Public metadata only. The Hub never returns the secret in a listing.
#[derive(Clone, PartialEq, Eq)]
pub struct DeviceGrant {
    target: Target,
    owner: String,
    id: String,
    pub name: String,
    created: Option<i64>,
}
impl DeviceGrant {
    pub fn created_at(&self) -> Option<i64> {
        self.created.filter(|timestamp| *timestamp > 0)
    }
    /// Short public reference to disambiguate duplicate device names.
    pub fn reference(&self) -> &str {
        self.id.trim_start_matches("tok_")
    }
}

/// Use an independent scope per client. Tokens created for automations, other
/// clients and other accounts never participate in this flow.
pub struct Accounts<'a> {
    pub app: App,
    pub wire: &'a dyn Wire,
    pub vault: &'a dyn Vault,
}

impl Accounts<'_> {
    fn send(
        &self,
        hub: &Target,
        method: &'static str,
        path: &str,
        token: Option<&str>,
        body: Option<&str>,
    ) -> Result<Value, Error> {
        hub.verify_with(|ip| self.wire.identity(ip))?;
        let (status, bytes) = self.wire.exchange(hub.ip(), method, path, token, body)?;
        let bytes = Zeroizing::new(bytes);
        match status {
            401 if token.is_some() => return Err(Error::Revoked),
            401 => return Err(Error::Rejected),
            403 => return Err(Error::Permission),
            404 | 405 | 409 => return Err(Error::Unsupported),
            429 => return Err(Error::Locked),
            200..=299 => {}
            _ => return Err(Error::Invalid),
        }
        let v: Value = serde_json::from_slice(&bytes).map_err(|_| Error::Invalid)?;
        if !v.is_object() || v["ok"] == false {
            return Err(Error::Invalid);
        }
        Ok(v)
    }

    pub fn profiles(&self) -> Result<Vec<Profile>, Error> {
        Ok(self
            .vault
            .entries(self.app)?
            .into_iter()
            .map(|item| item.profile)
            .collect())
    }
    /// Offer an automatic return on Companion's initial discovery only. Do
    /// not choose between accounts or rely on a name, an IP or an unsolicited
    /// advertisement alone. Selection and restore still re-probe the peer.
    pub fn startup_hub(&self, found: &[mdns::FoundHub]) -> Option<std::net::Ipv4Addr> {
        if self.app != App::Companion {
            return None;
        }
        let profiles = self.profiles().ok()?;
        let [profile] = profiles.as_slice() else {
            return None;
        };
        let mut candidates = found
            .iter()
            .filter(|h| h.id == profile.unit || profile.address == h.address);
        let peer = candidates.next()?;
        (peer.auth
            && profile.address == peer.address
            && profile.unit == peer.id
            && candidates.next().is_none())
        .then_some(peer.address)
    }

    pub fn for_hub(&self, hub: &Target) -> Result<Vec<Profile>, Error> {
        if !hub.identified() {
            return Ok(vec![]);
        }
        Ok(self
            .profiles()?
            .into_iter()
            .filter(|p| p.matches(hub))
            .collect())
    }

    /// First admin creation is never a password-manager submission. Only Setup
    /// can call it, and only after a fresh check that the Hub is still open.
    /// The default is one temporary session. Remembering is a separate, explicit
    /// choice and uses exactly the same verification as an existing account.
    pub fn create_admin(
        &self,
        hub: &Target,
        user: &str,
        password: &str,
        confirm: &str,
        mode: Mode,
        attempt: &Attempt,
    ) -> Result<Access, Error> {
        let user = user.trim();
        if self.app != App::Setup {
            return Err(Error::Rejected);
        }
        check_new_account(user, password, confirm)?;
        attempt.check()?;
        hub.check_peer(|ip| self.wire.identity(ip), false)?;
        let (code, data) = self
            .wire
            .exchange(hub.ip(), "GET", "/api/auth/me", None, None)?;
        if code != 200
            || !serde_json::from_slice::<Value>(&data)
                .is_ok_and(|me| me["auth_enabled"] == false && me["ok"] != false)
        {
            return Err(Error::Changed);
        }
        #[derive(Serialize)]
        #[serde(rename_all = "camelCase")]
        struct Create<'a> {
            action: &'static str,
            auth_enabled: bool,
            auth_username: &'a str,
            auth_password: &'a str,
        }
        let body = Zeroizing::new(
            serde_json::to_string(&Create {
                action: "auth",
                auth_enabled: true,
                auth_username: user,
                auth_password: password,
            })
            .map_err(|_| Error::Invalid)?,
        );
        hub.check_peer(|ip| self.wire.identity(ip), false)?;
        attempt.check()?;
        let (code, reply) = self
            .wire
            .exchange(hub.ip(), "POST", "/api/system-action", None, Some(&body))
            .map_err(|_| Error::CheckAccount)?;
        drop(body);
        let reply: Value = serde_json::from_slice(&reply).map_err(|_| Error::CheckAccount)?;
        if code == 400
            && ["error", "message"]
                .iter()
                .filter_map(|k| reply[*k].as_str())
                .any(|e| e.contains("32 bytes"))
        {
            return Err(Error::LegacyUsernameLimit);
        }
        if !(200..300).contains(&code) || reply["ok"] != true || reply["auth_enabled"] == false {
            return Err(Error::CheckAccount);
        }
        let review_existing = reply["to_check"]["tokens_unreadable"] == true
            || ["users", "tokens"].iter().any(|key| {
                reply["to_check"][*key]
                    .as_array()
                    .is_some_and(|list| !list.is_empty())
            });
        drop(reply);
        // The 4.0.2 mDNS responder refreshes its TXT auth flag every ten
        // seconds. Only poll the same unit and never repeat the account write.
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(13);
        loop {
            attempt.check()?;
            match hub.verify_with(|ip| self.wire.identity(ip)) {
                Ok(()) => break,
                Err(Error::AuthOff) if std::time::Instant::now() < deadline => {
                    std::thread::sleep(std::time::Duration::from_millis(400));
                }
                Err(_) => return Err(Error::CheckAccount),
            }
        }
        // Do not repeat the write if its reply or the subsequent login was lost.
        let mut access = self
            .sign_in(hub, user, password, mode, attempt)
            .map_err(|_| Error::CheckAccount)?;
        access.review_existing = review_existing;
        Ok(access)
    }

    /// Only for existing accounts. Creating the first account is a different
    /// workflow and must never call this with a password manager selection.
    pub fn sign_in(
        &self,
        hub: &Target,
        user: &str,
        password: &str,
        mode: Mode,
        attempt: &Attempt,
    ) -> Result<Access, Error> {
        let user = user.trim();
        if user.is_empty()
            || user.len() > MAX_USERNAME_BYTES
            || user.chars().any(char::is_control)
            || password.is_empty()
        {
            return Err(Error::Rejected);
        }
        attempt.check()?;
        // An open Hub issues a session to *any* password. Never treat it as an
        // authenticated principal or create a PAT there.
        match self.send(hub, "GET", "/api/auth/me", None, None) {
            Err(Error::Rejected) => {}
            Err(Error::Unsupported) if mode == Mode::Once => {}
            Ok(me) if me["auth_enabled"] == true => {}
            Ok(_) => return Err(Error::AuthOff),
            Err(e) => return Err(e),
        }
        if mode == Mode::Remember
            && hub.identified()
            && self
                .for_hub(hub)
                .is_ok_and(|v| v.iter().any(|p| p.username == user))
        {
            return Err(Error::Conflict);
        }
        attempt.check()?;
        #[derive(Serialize)]
        struct Login<'a> {
            username: &'a str,
            password: &'a str,
        }
        let body = Zeroizing::new(
            serde_json::to_string(&Login {
                username: user,
                password,
            })
            .map_err(|_| Error::Invalid)?,
        );
        let mut response = self.send(hub, "POST", "/api/auth/token", None, Some(&body))?;
        drop(body);
        let Value::String(token) = response["access_token"].take() else {
            return Err(Error::Invalid);
        };
        if !temporary_bearer(&token) {
            return Err(Error::Invalid);
        }
        let role = response["role"].as_str().unwrap_or("");
        let mut session = Access {
            target: hub.clone(),
            user: user.to_owned(),
            role: role.into(),
            secret: Secret(token),
            saved: None,
            ram: Default::default(),
            notice: None,
            review_existing: false,
        };
        if !attempt.active() || response["username"].as_str().is_some_and(|v| v != user) {
            let _ = self.revoke(&session);
            attempt.check()?;
            return Err(Error::Invalid);
        }
        if mode == Mode::Once {
            return Ok(session);
        }
        // Role and unit are checked independently of any form or cached data.
        match self.remember(&session, attempt) {
            Ok(kept) => {
                let _ = self.revoke(&session);
                if !attempt.active() {
                    let _ = self.sign_out(&kept);
                    return Err(Error::Cancelled);
                }
                Ok(kept)
            }
            Err(e @ (Error::Changed | Error::Cancelled | Error::AuthOff | Error::Revoked)) => {
                let _ = self.revoke(&session);
                Err(e)
            }
            Err(e) => {
                session.notice = Some(match e {
                    Error::Storage => STORAGE_ONCE,
                    Error::Unconfirmed => CLEANUP_REQUIRED,
                    _ => ONCE_ONLY,
                });
                Ok(session)
            }
        }
    }

    fn check_unit(&self, session: &Access) -> Result<(), Error> {
        let unit = session.target.unit.as_ref().ok_or(Error::Unsupported)?;
        let status = self.send(
            &session.target,
            "GET",
            "/api/status",
            Some(session.bearer()),
            None,
        )?;
        match status["hub_id"].as_str() {
            Some(id) if id == unit => {
                if self.app == App::Setup {
                    session.ram.observe(&status);
                }
                Ok(())
            }
            None | Some("") => Err(Error::Unsupported),
            _ => Err(Error::Changed),
        }
    }
    fn remember(&self, session: &Access, attempt: &Attempt) -> Result<Access, Error> {
        let hub = &session.target;
        let unit = hub.unit.as_ref().ok_or(Error::Unsupported)?;
        if !matches!(session.role(), "admin" | "user") {
            return Err(Error::Unsupported);
        }
        if self
            .for_hub(hub)?
            .iter()
            .any(|p| p.username == session.user)
        {
            return Err(Error::Conflict);
        }
        let me = self.send(hub, "GET", "/api/auth/me", Some(session.bearer()), None)?;
        if me["auth_enabled"] == false {
            return Err(Error::AuthOff);
        }
        if me["auth_enabled"] != true
            || me["authenticated"] != true
            || me["username"] != session.user
            || me["role"] != session.role
        {
            return Err(Error::Unsupported);
        }
        self.check_unit(session)?;
        attempt.check()?;
        let label = vault::token_label(self.app);
        let body = json!({"name": label, "role": session.role}).to_string();
        let mut reply = self
            .send(
                hub,
                "POST",
                "/api/auth/tokens",
                Some(session.bearer()),
                Some(&body),
            )
            .map_err(|e| match e {
                Error::Unreachable | Error::Invalid => Error::Unconfirmed,
                _ => e,
            })?;
        let id = reply["id"]
            .as_str()
            .filter(|s| hex(s, "tok_", 8))
            .ok_or(Error::Unconfirmed)?
            .to_owned();
        let Value::String(token) = reply["token"].take() else {
            return Err(Error::Unconfirmed);
        };
        let item = vault::Entry {
            profile: Profile {
                unit: unit.clone(),
                address: hub.address,
                name: hub.name.clone(),
                username: session.user.clone(),
                role: session.role.clone(),
                id,
                label,
            },
            secret: Secret(token),
        };
        if !item.valid() {
            return Err(Error::Unconfirmed);
        }
        let mut kept = item.access(hub);
        // Same unit and sign-in. Keep the display measurement in process only.
        kept.ram = session.ram.clone();
        let result = (|| {
            attempt.check()?;
            if reply["role"] != session.role || reply["name"] != item.profile.label {
                return Err(Error::Unsupported);
            }
            self.check_profile(&kept)?;
            attempt.check()?;
            self.vault.put(self.app, &item)?;
            if !attempt.active() {
                self.vault.delete(self.app, &item.profile)?;
                return Err(Error::Cancelled);
            }
            Ok(())
        })();
        if let Err(e) = result {
            let cleaned = self.revoke(&kept);
            return Err(
                if cleaned.is_err()
                    && !matches!(e, Error::Changed | Error::AuthOff | Error::Cancelled)
                {
                    Error::Unconfirmed
                } else {
                    e
                },
            );
        }
        Ok(kept)
    }

    fn check_profile(&self, kept: &Access) -> Result<(), Error> {
        let p = kept.profile().ok_or(Error::Invalid)?;
        let me = self.send(
            &kept.target,
            "GET",
            "/api/auth/me",
            Some(kept.bearer()),
            None,
        )?;
        if me["auth_enabled"] == false {
            return Err(Error::AuthOff);
        }
        // http_auth.c reports pat:<name> in a MAX_USERNAME_LEN C buffer (64 bytes, or 32 bytes on
        // older firmware). The independent inventory confirms the entire name plus ID, owner and role.
        let expected = format!("pat:{}", p.label);
        let me_name = me["username"].as_str().unwrap_or("");
        let expected_63 = expected.get(..MAX_USERNAME_BYTES).unwrap_or(&expected);
        let expected_31 = expected.get(..31).unwrap_or(&expected);
        if me["authenticated"] != true
            || me["auth_enabled"] != true
            || me["role"] != p.role
            || (me_name != expected_63 && me_name != expected_31)
        {
            return Err(Error::Revoked);
        }
        let tokens = self.send(
            &kept.target,
            "GET",
            "/api/auth/tokens",
            Some(kept.bearer()),
            None,
        )?;
        if !tokens["tokens"].as_array().is_some_and(|a| {
            a.iter().any(|t| {
                t["id"] == p.id
                    && t["owner"] == p.username
                    && t["role"] == p.role
                    && t["name"] == p.label
            })
        }) {
            return Err(Error::Revoked);
        }
        Ok(())
    }

    /// Setup's read-only release gate. Never mint, remove, or return an access
    /// token. The caller must first match the target to a verified unit backup.
    pub fn verify_setup_update(
        &self,
        hub: &Target,
        version: &str,
        lifecycle_build: Option<&str>,
    ) -> Result<(), Error> {
        if self.app != App::Setup || !hub.identified() {
            return Err(Error::Permission);
        }
        let mut entries = self
            .vault
            .entries(self.app)?
            .into_iter()
            .filter(|e| e.valid() && e.profile.matches(hub));
        let entry = entries.next().ok_or(Error::Permission)?;
        if entries.next().is_some() || entry.profile.role != "admin" {
            return Err(Error::Permission);
        }
        let access = entry.access(hub);
        self.check_unit(&access)?;
        self.check_profile(&access)?;
        let get = |path| self.send(hub, "GET", path, Some(access.bearer()), None);
        let status = get("/api/status")?;
        if status["role"] != "admin"
            || status["auth_enabled"] != true
            || status["updating"] != false
            || status["version"] != version
        {
            return Err(Error::Changed);
        }
        if let Some(build) = lifecycle_build {
            let me = get("/api/auth/me")?;
            let policy = &me["lifecycle"];
            if status["commit"] != build
                || me["authenticated"] != true
                || me["role"] != "admin"
                || policy["version"] != 1
                || policy["session_ttl_seconds"] != 86400
                || policy["session_sliding"] != false
                || policy["pat_expires"] != false
            {
                return Err(Error::Changed);
            }
        }
        let active = get("/api/activity")?;
        if active["activity"] != "-1"
            || active["state"] != 0
            || active["busy"] != false
            || active["sending"] != false
            || active.get("queued") != Some(&Value::Null)
        {
            return Err(Error::Invalid);
        }
        Ok(())
    }

    /// With no explicit account, only a single matching entry can reconnect.
    /// Never test several credentials against a Hub to see which one works.
    pub fn restore(
        &self,
        hub: &Target,
        chosen: Option<&Profile>,
        attempt: &Attempt,
    ) -> Result<Option<Access>, Error> {
        attempt.check()?;
        if !hub.identified() {
            return Ok(None);
        }
        let mut candidates = self.vault.entries(self.app)?.into_iter().filter(|item| {
            item.valid() && item.profile.matches(hub) && chosen.is_none_or(|p| p == &item.profile)
        });
        let Some(entry) = candidates.next() else {
            return Ok(None);
        };
        if candidates.next().is_some() {
            return Ok(None);
        }
        attempt.check()?;
        let access = entry.access(hub);
        match self
            .check_unit(&access)
            .and_then(|_| self.check_profile(&access))
        {
            Ok(()) => {
                attempt.check()?;
                Ok(Some(access))
            }
            Err(Error::Revoked) => {
                self.forget(&entry.profile)?;
                Err(Error::Revoked)
            }
            Err(e) => Err(e),
        }
    }

    /// Only the signed-in owner's app grants are eligible. Automation/PIN
    /// credentials, arbitrary integrations and this session are never offered.
    pub fn other_devices(&self, access: &Access) -> Result<Vec<DeviceGrant>, Error> {
        self.check_unit(access)?;
        if access.profile().is_some() {
            self.check_profile(access)?;
        } else {
            let me = self.send(
                access.target(),
                "GET",
                "/api/auth/me",
                Some(access.bearer()),
                None,
            )?;
            if me["auth_enabled"] != true
                || me["authenticated"] != true
                || me["username"] != access.user
                || me["role"] != access.role
            {
                return Err(Error::Permission);
            }
        }
        let inventory = self.send(
            access.target(),
            "GET",
            "/api/auth/tokens",
            Some(access.bearer()),
            None,
        )?;
        let tokens = inventory["tokens"].as_array().ok_or(Error::Unsupported)?;
        let mut seen = std::collections::HashSet::new();
        let mut result = vec![];
        for item in tokens {
            let Some(id) = item["id"].as_str() else {
                continue;
            };
            if !seen.insert(id) {
                return Err(Error::Invalid);
            }
            if item["owner"] != access.user
                || access.profile().is_some_and(|p| p.id == id)
                || !hex(id, "tok_", 8)
                || item["role"] != access.role
            {
                continue;
            }
            let Some(label) = item["name"].as_str() else {
                continue;
            };
            // tvOS and watchOS use fixed labels, unlike the dated iPhone
            // labels. The name is a display hint. Never revoke by name.
            let apple = matches!(
                label,
                "Harmony-NG · Apple TV" | "Harmony-NG · Apple Watch" | "Harmony-NG · Vision Pro"
            );
            let named = label.ends_with(')')
                && [
                    "Harmony-NG app (",
                    "Harmony-NG Setup (Windows ",
                    "Harmony-NG Setup (macOS ",
                    "Harmony-NG Setup (Linux ",
                    "Harmony-NG Setup (Android ",
                    "Harmony-NG Companion (Android ",
                    "Harmony-NG Desktop (Windows ",
                    "Harmony-NG Desktop (macOS ",
                    "Harmony-NG Desktop (Linux ",
                    "Harmony-NG Companion (Windows ",
                    "Harmony-NG Companion (macOS ",
                    "Harmony-NG Companion (Linux ",
                ]
                .iter()
                .any(|prefix| label.starts_with(prefix));
            if label.len() > 63 || label != display_name(label) || !(apple || named) {
                continue;
            }
            result.push(DeviceGrant {
                target: access.target.clone(),
                owner: access.user.clone(),
                id: id.into(),
                name: label.into(),
                created: item["created_at"].as_i64(),
            });
        }
        Ok(result)
    }

    /// Re-read the inventory after confirmation. Bind the selection to this
    /// exact Hub, account, grant ID and metadata, never to a displayed name.
    pub fn revoke_device(
        &self,
        access: &Access,
        chosen: &DeviceGrant,
        attempt: &Attempt,
    ) -> Result<(), Error> {
        attempt.check()?;
        if chosen.target != access.target
            || chosen.owner != access.user
            || !self.other_devices(access)?.contains(chosen)
        {
            return Err(Error::Changed);
        }
        attempt.check()?;
        let result = self.send(
            access.target(),
            "DELETE",
            &format!("/api/auth/tokens?id={}", chosen.id),
            Some(access.bearer()),
            None,
        )?;
        if result["ok"] != true {
            return Err(Error::Invalid);
        }
        Ok(())
    }

    fn revoke(&self, access: &Access) -> Result<(), Error> {
        let token = Some(access.bearer());
        let result = if let Some(p) = access.profile() {
            if !hex(&p.id, "tok_", 8) || !p.matches(&access.target) {
                return Err(Error::Invalid);
            }
            self.send(
                &access.target,
                "DELETE",
                &format!("/api/auth/tokens?id={}", p.id),
                token,
                None,
            )
        } else {
            self.send(
                &access.target,
                "POST",
                "/api/auth/logout",
                token,
                Some("{}"),
            )
        };
        match result {
            Ok(value) if value["ok"] == true => Ok(()),
            Ok(_) => Err(Error::Invalid),
            Err(Error::Revoked) => Ok(()),
            Err(e) => Err(e),
        }
    }
    /// Local removal is available offline. Never remove another app's token.
    pub fn forget(&self, profile: &Profile) -> Result<(), Error> {
        self.vault.delete(self.app, profile)
    }
    pub fn sign_out(&self, access: &Access) -> Result<(), Error> {
        let local = match access.profile() {
            Some(p) => self.forget(p),
            None => Ok(()),
        };
        let remote = self.revoke(access);
        local?;
        remote.map_err(|_| Error::Unconfirmed)
    }
}

#[cfg(test)]
mod tests;
