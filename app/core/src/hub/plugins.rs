//! Plugins on a Hub that runs Harmony-NG, over its REST API: the calls, checks, catalog and
//! wording of `hng-plugins` (shared with the phone app, `docs/PLUGIN_LIBRARY.md`), sent with this
//! crate's HTTP client.
//!
//! - **Sign-in.** A plugin runs as root, so the Hub refuses installs while its authentication is
//!   off, and with it on they need an admin session. [`auth`] says which; [`sign_in`] gets a
//!   session token; [`turn_on_sign_in`] makes the admin account and turns authentication on
//!   first. Desktop accounts can also supply a verified local, revocable grant.
//! - **The library**, **install, update and remove**: see `hng_plugins`.

pub use hng_plugins::api::Problem;
pub use hng_plugins::{
    api, built_in, compare_versions, devices, fits, library, matter, missing, pair,
    release_library, same_source, shown_size, text, verified_install, Auth, BundledAction, Entry,
    Installed, Kind, Manifest, NoRoom, Offer, OnHub, Pairing, Source, State, Storage,
    PS3_BD_REMOTE_ID, RESERVE,
};

use crate::net::{self, Host, NetError, Request, Response};
use api::Call;
use hng_hub_account::{Access, Target};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};

/// Why a plugin request failed: the Hub could not be reached, or it said no.
#[derive(Debug, thiserror::Error)]
pub enum PluginError {
    #[error(transparent)]
    Net(#[from] NetError),
    #[error(transparent)]
    Hub(#[from] Problem),
}

/// A Hub and the session token used with it.
#[derive(Clone)]
pub struct Session {
    pub host: Host,
    port: u16,
    token: Option<String>,
    access: Option<Access>,
    invalid: Arc<AtomicBool>,
}

impl std::fmt::Debug for Session {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        // never the token itself
        f.debug_struct("Session")
            .field("host", &self.host)
            .field("signed_in", &self.signed_in())
            .finish()
    }
}

impl Session {
    /// A session with no token: for reading a Hub whose authentication is off.
    pub fn open(host: Host) -> Self {
        Self {
            host,
            port: net::API_PORT,
            token: None,
            access: None,
            invalid: Default::default(),
        }
    }

    /// A signed-in session that is never sent anywhere: for an app's simulated Hub, which
    /// answers in memory.
    pub fn simulated(host: Host) -> Self {
        Self {
            host,
            port: net::API_PORT,
            token: Some(String::new()),
            access: None,
            invalid: Default::default(),
        }
    }

    /// Signed in.
    pub fn signed_in(&self) -> bool {
        self.access.is_some() || self.token.is_some()
    }

    /// The session token, for another of the Hub's routes or its WebSocket. Never log it.
    pub fn token(&self) -> Option<&str> {
        self.access
            .as_ref()
            .map(Access::bearer)
            .or_else(|| self.token.as_deref().filter(|t| !t.is_empty()))
    }

    /// The validated grant owns both the bearer and the numeric endpoint.
    pub fn account(access: Access) -> Self {
        let mut session =
            Self::open(Host::parse(&access.target().ip().to_string()).expect("numeric address"));
        session.access = Some(access);
        session
    }

    pub fn access(&self) -> Option<&Access> {
        self.access.as_ref()
    }
    pub fn expired(&self) -> bool {
        self.invalid.load(Ordering::Acquire)
    }
    pub fn invalidate(&self) {
        self.invalid.store(true, Ordering::Release)
    }
    pub fn check_target(&self) -> Result<(), NetError> {
        if self.expired()
            || self.access.as_ref().is_some_and(|a| {
                let target: &Target = a.target();
                self.host.as_str() != target.ip().to_string()
                    || self.port != net::API_PORT
                    || target.verify().is_err()
            })
        {
            self.invalidate();
            return Err(NetError::NotAHub {
                host: self.host.as_str().to_owned(),
                port: self.port,
            });
        }
        Ok(())
    }

    pub(super) fn exchange(
        &self,
        request: Request<'_>,
        timeout: std::time::Duration,
    ) -> Result<Response, NetError> {
        self.check_target()?;
        let response = net::request(
            &self.host,
            self.port,
            &request.with_token(self.token()),
            timeout,
        )?;
        if response.status == 401 && self.signed_in() {
            self.invalidate()
        }
        Ok(response)
    }

    /// Sends a shared call, with the token when there is one.
    fn send(&self, call: &Call) -> Result<Response, NetError> {
        let request = Request {
            method: call.method.as_str(),
            path: call.path,
            token: None,
            json: call.body.as_deref(),
        };
        self.exchange(request, call.timeout)
    }

    fn signed(self, token: String) -> Self {
        Self {
            token: Some(token),
            ..self
        }
    }
}

/// Sends `call` and reads its answer with `reader`.
/// Sends any of the shared crate's calls and reads the answer with its reader: for the calls
/// that need no function of their own here (the pairing, the device save, the repositories).
pub fn request<T>(
    session: &Session,
    call: Call,
    reader: impl FnOnce(u16, &[u8]) -> Result<T, Problem>,
) -> Result<T, PluginError> {
    ask(session, call, reader)
}

fn ask<T>(
    session: &Session,
    call: Call,
    reader: impl FnOnce(u16, &[u8]) -> Result<T, Problem>,
) -> Result<T, PluginError> {
    let response = session.send(&call)?;
    Ok(reader(response.status, &response.body)?)
}

fn done(_: serde_json::Value) {}

/// Whether the Hub's authentication is on, and what an unsigned caller is. Asked without a token:
/// the Hub's `401` then means its sign-in is on ([`api::read_auth`]).
pub fn auth(host: &Host) -> Result<Auth, PluginError> {
    auth_with(&Session::open(host.clone()))
}

fn auth_with(open: &Session) -> Result<Auth, PluginError> {
    ask(open, api::auth_me(), api::read_auth)
}

/// Signs in; the session lasts 24 hours on the Hub.
pub fn sign_in(host: &Host, username: &str, password: &str) -> Result<Session, PluginError> {
    sign_in_with(Session::open(host.clone()), username, password)
}

fn sign_in_with(open: Session, username: &str, password: &str) -> Result<Session, PluginError> {
    let token = ask(&open, api::sign_in(username, password), api::read_token)?;
    Ok(open.signed(token))
}

/// Turns the Hub's authentication on with this admin account, then signs in with it. Only for a
/// Hub whose authentication is off: every LAN client is admin there, so the request needs none.
pub fn turn_on_sign_in(
    host: &Host,
    username: &str,
    password: &str,
) -> Result<Session, PluginError> {
    turn_on_with(Session::open(host.clone()), username, password)
}

fn turn_on_with(open: Session, username: &str, password: &str) -> Result<Session, PluginError> {
    ask(&open, api::turn_on(username, password), api::read).map(done)?;
    sign_in_with(open, username, password)
}

/// What the Hub has, and its free space.
pub fn on_hub(session: &Session) -> Result<OnHub, PluginError> {
    ask(session, api::on_hub(), |status, body| {
        OnHub::inventory(&api::read::<serde_json::Value>(status, body)?)
            .map_err(|e| Problem::BadAnswer(e.to_string()))
    })
}

/// The Hub's marketplace: what its repositories list.
pub fn marketplace(session: &Session) -> Result<Vec<Offer>, PluginError> {
    ask(session, api::marketplace(), api::read_marketplace)
}

/// Installs or updates `offer`: the Hub downloads and checks the archive itself. Check
/// [`OnHub::check_space`] first.
pub fn install(session: &Session, offer: &Offer) -> Result<(), PluginError> {
    ask(session, api::install(offer), api::read_install)
}

pub fn activate_bundled(
    session: &Session,
    id: &str,
    action: BundledAction,
) -> Result<(), PluginError> {
    ask(
        session,
        api::activate_bundled(id, action),
        api::read_install,
    )
}

/// Removes the plugin and its saved data, including pairing keys. The Hub refuses while a device
/// uses it.
pub fn remove(session: &Session, id: &str) -> Result<(), PluginError> {
    ask(session, api::remove(id), api::read).map(done)
}

/// Restarts a plugin (stop, then start). For the Matter bridge it opens the pairing window again.
pub fn restart(session: &Session, id: &str) -> Result<(), PluginError> {
    ask(session, api::restart(id), api::read).map(done)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::net::fake;

    fn local() -> Host {
        Host::parse("127.0.0.1").unwrap()
    }

    /// A session on a fake Hub that answers `answer` once; the thread gives back the request.
    fn fake_hub(answer: &'static [u8]) -> (Session, std::thread::JoinHandle<String>) {
        let (port, server) = fake::serve_once(answer);
        (
            Session {
                host: local(),
                port,
                token: None,
                access: None,
                invalid: Default::default(),
            },
            server,
        )
    }

    #[test]
    fn the_session_never_shows_its_token() {
        let session = Session::open(Host::parse("192.168.1.50").unwrap()).signed("hht_x".into());
        let shown = format!("{session:?}");
        assert!(!shown.contains("hht_x"), "{shown}");
        assert!(shown.contains("signed_in: true"), "{shown}");
    }

    #[test]
    fn sign_in_sends_the_login_and_keeps_the_token() {
        let (open, server) = fake_hub(
            b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"ok\":true,\"access_token\":\"hht_1\",\"token_type\":\"Bearer\"}",
        );
        let session = sign_in_with(open, "admin", "pw").unwrap();
        assert_eq!(session.token.as_deref(), Some("hht_1"));
        let request = server.join().unwrap();
        assert!(request.starts_with("POST /api/auth/token "), "{request}");
        assert!(request.contains(r#""username":"admin""#), "{request}");
        assert!(!request.contains("Authorization"), "{request}");
    }

    #[test]
    fn a_wrong_password_comes_back_as_the_hubs_problem() {
        let (open, _s) = fake_hub(
            b"HTTP/1.1 401 Unauthorized\r\nConnection: close\r\n\r\n{\"ok\":false,\"error\":\"Invalid username or password\"}",
        );
        assert!(matches!(
            sign_in_with(open, "a", "b"),
            Err(PluginError::Hub(Problem::WrongPassword))
        ));
    }

    #[test]
    fn update_preflight_receives_fresh_storage_capabilities() {
        let (open, server) = fake_hub(concat!(
            "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n",
            r#"{"storage":{"total_bytes":4194304,"free_bytes":266240,"reserve_bytes":262144,"reuse_unchanged":true},"plugins":[{"id":"audio","name":"Audio","version":"1.0.0","size_bytes":65536}]}"#
        ).as_bytes());
        let mut offer = built_in().remove(0);
        offer.id = "audio".into();
        offer.version = "2.0.0".into();
        offer.unpacked_bytes = Some(65536);
        let hub = on_hub(&open).unwrap();
        assert!(server.join().unwrap().starts_with("GET /api/plugins "));
        assert!(fits(&offer, hub.storage).is_err());
        assert!(hub.check_space(&offer).is_ok());
    }

    #[test]
    fn an_install_sends_the_url_checksum_and_token() {
        let (open, server) = fake_hub(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"ok\":true}");
        install(&open.signed("hht_1".into()), &built_in()[0]).unwrap();
        let request = server.join().unwrap();
        assert!(
            request.starts_with("POST /api/plugins/install "),
            "{request}"
        );
        assert!(
            request.contains("Authorization: Bearer hht_1\r\n"),
            "{request}"
        );
        assert!(request.contains(&built_in()[0].sha256), "{request}");
    }

    #[test]
    fn turning_sign_in_on_sends_the_account_then_signs_in() {
        let (port, server) = fake::serve(vec![
            b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"ok\":true,\"auth_enabled\":true}",
            b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"ok\":true,\"access_token\":\"hht_2\"}",
        ]);
        let open = Session {
            host: local(),
            port,
            token: None,
            access: None,
            invalid: Default::default(),
        };
        let session = turn_on_with(open, "admin", "a long password").unwrap();
        assert_eq!(session.token.as_deref(), Some("hht_2"));
        let seen = server.join().unwrap();
        assert!(
            seen[0].starts_with("POST /api/system-action "),
            "{}",
            seen[0]
        );
        assert!(seen[1].starts_with("POST /api/auth/token "), "{}", seen[1]);
    }

    #[test]
    fn a_hub_with_sign_in_on_asks_for_it_rather_than_failing() {
        // the Hub's gate answers an anonymous /api/auth/me with 401 when its sign-in is on
        let (open, server) = fake_hub(
            b"HTTP/1.1 401 Unauthorized\r\nConnection: close\r\n\r\n{\"ok\":false,\"error\":\"Authentication required\"}",
        );
        let a = auth_with(&open).unwrap();
        assert!(a.auth_enabled && !a.authenticated);
        let request = server.join().unwrap();
        assert!(request.starts_with("GET /api/auth/me "), "{request}");
        assert!(!request.contains("Authorization"), "{request}");
    }

    #[test]
    fn auth_reads_the_callers_standing() {
        let (open, _s) = fake_hub(
            b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"ok\":true,\"auth_enabled\":false,\"authenticated\":true,\"username\":\"\",\"role\":\"admin\"}",
        );
        assert!(!auth_with(&open).unwrap().auth_enabled);
    }
}
