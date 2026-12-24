//! The Hub's plugin REST calls (`docs/PLUGINS.md`, `payload/source/http_api_plugins.c`), as data:
//! each app sends a [`Call`] with its own HTTP client, with `Authorization: Bearer <token>` when
//! it has a session, then reads the answer with the reader named on the call's constructor.

use std::fmt;
use std::time::Duration;

use serde::de::DeserializeOwned;
use serde::Deserialize;
use serde_json::json;

use crate::{Auth, Offer, Source};

/// An ordinary request.
pub const TIMEOUT: Duration = Duration::from_secs(10);
/// An install: the Hub downloads for up to two minutes (`FETCH_ARCHIVE_MAX_MS`), then unpacks.
pub const INSTALL_TIMEOUT: Duration = Duration::from_secs(180);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Method {
    Get,
    Post,
}

impl Method {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Get => "GET",
            Self::Post => "POST",
        }
    }
}

/// One request to the Hub's API port. The body is JSON (`Content-Type: application/json`).
#[derive(Clone, PartialEq, Eq)]
pub struct Call {
    pub method: Method,
    pub path: &'static str,
    pub body: Option<String>,
    pub timeout: Duration,
}

impl fmt::Debug for Call {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        // the body may hold a password
        f.debug_struct("Call")
            .field("method", &self.method)
            .field("path", &self.path)
            .field("body", &self.body.as_ref().map(|_| "…"))
            .finish()
    }
}

fn get(path: &'static str) -> Call {
    Call {
        method: Method::Get,
        path,
        body: None,
        timeout: TIMEOUT,
    }
}

fn post(path: &'static str, body: serde_json::Value) -> Call {
    Call {
        method: Method::Post,
        path,
        body: Some(body.to_string()),
        timeout: TIMEOUT,
    }
}

/// Whether the Hub's sign-in is on, and what the caller is. Sent without a token, read it with
/// [`read_auth`]; with a token, with [`read::<Auth>`](read) (a `401` is then a session that
/// ended). A `404` (`Problem::Refused { status: 404 }`) is a Harmony-NG too old for plugins.
pub fn auth_me() -> Call {
    get("/api/auth/me")
}

/// A session token for 24 hours. Read with [`read_token`].
pub fn sign_in(username: &str, password: &str) -> Call {
    post(
        "/api/auth/token",
        json!({ "username": username.trim(), "password": password }),
    )
}

/// Turns the Hub's sign-in on with this admin account; only for a Hub whose sign-in is off
/// (every LAN client is admin there, so the call needs no token). Read with
/// [`read::<serde_json::Value>`](read), then [`sign_in`] with the same account.
pub fn turn_on(username: &str, password: &str) -> Call {
    post(
        "/api/system-action",
        json!({
            "action": "auth",
            "authEnabled": true,
            "authUsername": username.trim(),
            "authPassword": password,
        }),
    )
}

/// A personal access token, for a client that cannot sign in itself (Home Assistant, a script).
/// It asks for role admin; an operator gets one of role user, and [`NewToken::role`] says which.
/// The Hub makes one only with its sign-in on (`409` otherwise) and shows the key only in this
/// answer: it keeps its SHA-256. Read with [`read_new_token`].
pub fn create_token(name: &str) -> Call {
    post(
        "/api/auth/tokens",
        json!({ "name": name.trim(), "role": "admin" }),
    )
}

/// A token just made. `Debug` leaves the key out: it is shown once, on screen, never logged.
#[derive(Clone, PartialEq, Eq, Deserialize)]
pub struct NewToken {
    pub id: String,
    pub name: String,
    pub role: String,
    pub token: String,
}

impl fmt::Debug for NewToken {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("NewToken")
            .field("id", &self.id)
            .field("name", &self.name)
            .field("role", &self.role)
            .field("token", &"<hidden>")
            .finish()
    }
}

/// The answer to [`create_token`]. A `409` says why in its text (sign-in off, too many tokens).
pub fn read_new_token(status: u16, body: &[u8]) -> Result<NewToken, Problem> {
    let token: NewToken = read(status, body)?;
    if token.token.starts_with("pat_") {
        Ok(token)
    } else {
        Err(Problem::BadAnswer(
            "no access token in the answer".to_owned(),
        ))
    }
}

/// Read-only preview of the activities a home will see when the bridge is paired.
pub fn activities() -> Call {
    get("/api/activities")
}

pub fn read_activity_names(status: u16, body: &[u8]) -> Result<Vec<String>, Problem> {
    #[derive(Deserialize)]
    struct List {
        activities: Vec<Activity>,
    }
    #[derive(Deserialize)]
    struct Activity {
        name: String,
    }
    let list = read::<List>(status, body)?;
    Ok(list.activities.into_iter().map(|a| a.name).collect())
}

/// What the Hub has, and its free space. Read with [`read::<serde_json::Value>`](read), then
/// [`OnHub::inventory`](crate::OnHub::inventory): `read::<OnHub>` would leave out what the space
/// checks and the updates need.
pub fn on_hub() -> Call {
    get("/api/plugins")
}

/// What the Hub's repositories list. Read with [`read_marketplace`]; it is optional: an app
/// shows the built-in catalog when this fails.
pub fn marketplace() -> Call {
    get("/api/plugins/marketplace")
}

/// The Hub's plugin repositories. Read with [`read_repositories`].
pub fn repositories() -> Call {
    get("/api/plugins/repositories")
}

/// Adds a repository to the Hub's list (needs its sign-in on). Read with [`read_repositories`].
pub fn add_repository(url: &str) -> Call {
    post(
        "/api/plugins/repositories",
        json!({ "action": "add", "url": url }),
    )
}

/// The repositories' addresses.
pub fn read_repositories(status: u16, body: &[u8]) -> Result<Vec<String>, Problem> {
    #[derive(Deserialize)]
    struct List {
        #[serde(default)]
        repositories: Vec<String>,
    }
    read::<List>(status, body).map(|l| l.repositories)
}

/// Installs or updates: the Hub downloads the archive itself and checks its SHA-256. Run
/// [`OnHub::check_space`](crate::OnHub::check_space) first. Read with [`read_install`].
pub fn install(offer: &Offer) -> Call {
    Call {
        timeout: INSTALL_TIMEOUT,
        ..post(
            "/api/plugins/install",
            json!({ "url": offer.download_url, "sha256": offer.sha256 }),
        )
    }
}

/// The firmware supplies this profile locally, with no download URL or dev mode. For a plugin the
/// Hub lists in `bundled`: a Hub without that list refuses the restore (`400`).
pub fn activate_bundled(id: &str, action: crate::BundledAction) -> Call {
    match action {
        crate::BundledAction::Restore => post("/api/plugins/install", json!({ "bundled": id })),
        crate::BundledAction::Enable => post(
            "/api/plugins/action",
            json!({ "id": id, "action": "enable" }),
        ),
    }
}

/// Removes a plugin and potentially its saved data. The Hub refuses while a device
/// uses it (`Problem::Refused` with its sentence). Read with [`read::<serde_json::Value>`](read).
pub fn remove(id: &str) -> Call {
    post("/api/plugins/uninstall", json!({ "id": id }))
}

/// Restarts a plugin: a Matter bridge takes new pairings for 15 minutes after it starts. Read
/// with [`read::<serde_json::Value>`](read).
pub fn restart(id: &str) -> Call {
    post(
        "/api/plugins/action",
        json!({ "id": id, "action": "restart" }),
    )
}

/// Why the Hub did not do what was asked. A failure to reach it is the app's own error.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Problem {
    /// The Hub installs no plugin while its sign-in is off.
    SignInOff,
    /// The call needs a session, or the session ended.
    SignInNeeded,
    WrongPassword,
    /// Too many wrong passwords from this address.
    Locked {
        seconds: u64,
    },
    /// The Hub answered with an error of its own (its `error` text, or `HTTP <status>`).
    Refused {
        status: u16,
        message: String,
    },
    /// The answer is not what the Hub sends.
    BadAnswer(String),
}

impl fmt::Display for Problem {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::SignInOff => f.write_str(
                "the Hub's sign-in is off: turn it on to install plugins (a plugin runs as root)",
            ),
            Self::SignInNeeded => f.write_str("sign in to the Hub first"),
            Self::WrongPassword => f.write_str("wrong user name or password"),
            Self::Locked { seconds } => {
                write!(f, "too many wrong passwords: wait {seconds} seconds")
            }
            Self::Refused { message, .. } => write!(f, "the Hub refused: {message}"),
            Self::BadAnswer(detail) => write!(f, "the Hub's answer was not understood: {detail}"),
        }
    }
}

impl std::error::Error for Problem {}

/// The Hub's `{"ok": false, "error": "..."}`, or the status alone.
pub fn hub_error(status: u16, body: &[u8]) -> String {
    serde_json::from_slice::<serde_json::Value>(body)
        .ok()
        .and_then(|v| v.get("error")?.as_str().map(str::to_owned))
        .unwrap_or_else(|| format!("HTTP {status}"))
}

/// The answer's JSON, or why not: `401` means a session is needed.
pub fn read<T: DeserializeOwned>(status: u16, body: &[u8]) -> Result<T, Problem> {
    match status {
        200 | 201 => serde_json::from_slice(body).map_err(|e| Problem::BadAnswer(e.to_string())),
        401 => Err(Problem::SignInNeeded),
        status => Err(Problem::Refused {
            status,
            message: hub_error(status, body),
        }),
    }
}

/// The answer to an [`auth_me`] sent WITHOUT a token. With its sign-in on, the Hub answers `401`
/// to every `/api/` request that has no credential but the sign-in itself
/// (`payload/source/http_server.c`), `/api/auth/me` included: that `401` means "sign-in on, not
/// signed in". With its sign-in off every LAN client is admin, and the answer is `200`.
pub fn read_auth(status: u16, body: &[u8]) -> Result<Auth, Problem> {
    match status {
        401 => Ok(Auth {
            auth_enabled: true,
            authenticated: false,
            username: None,
            role: None,
        }),
        _ => read(status, body),
    }
}

/// The token of a [`sign_in`]. Keep it in memory (or the system's keychain), never in a log.
pub fn read_token(status: u16, body: &[u8]) -> Result<String, Problem> {
    match status {
        401 => Err(Problem::WrongPassword),
        429 => Err(Problem::Locked {
            seconds: serde_json::from_slice::<serde_json::Value>(body)
                .ok()
                .and_then(|v| v.get("retry_after")?.as_u64())
                .unwrap_or(2),
        }),
        _ => {
            #[derive(Deserialize)]
            struct Token {
                access_token: String,
            }
            read::<Token>(status, body).map(|t| t.access_token)
        }
    }
}

/// Catalog served by the fork. The Hub supplies the URL it actually fetched.
pub const PREVIEW_CATALOG: &str =
    "https://raw.githubusercontent.com/avias8/harmony-ng-plugins/preview/repository.json";

/// The official catalog. The Hub marks its entries `verified` once it has checked the signature.
pub const OFFICIAL_CATALOG: &str =
    "https://raw.githubusercontent.com/Harmony-NG/harmony-ng-plugins/main/repository.json";

/// The marketplace's offers. An entry an app cannot install (no URL, no 64-hex SHA-256) is left
/// out rather than failing them all.
pub fn read_marketplace(status: u16, body: &[u8]) -> Result<Vec<Offer>, Problem> {
    #[derive(Deserialize)]
    struct Catalog {
        #[serde(default)]
        marketplace: Vec<serde_json::Value>,
    }
    let catalog: Catalog = read(status, body)?;
    Ok(catalog
        .marketplace
        .into_iter()
        .filter_map(|v| {
            let source = if v["repository"] == OFFICIAL_CATALOG && v["verified"] == true {
                Source::Official
            } else if v["repository"] == PREVIEW_CATALOG
                && v["platform"] == "v4"
                && v["compatible"] == true
            {
                Source::Fork
            } else {
                Source::Hub
            };
            let mut offer = serde_json::from_value::<Offer>(v).ok()?;
            // The bridge's pairing flow comes exclusively from its built-in pin.
            offer.pairing = None;
            Some(Offer { source, ..offer })
        })
        .filter(|o| !o.download_url.trim().is_empty())
        .filter(|o| o.sha256.len() == 64 && o.sha256.chars().all(|c| c.is_ascii_hexdigit()))
        .collect())
}

/// The answer to an [`install`]: a `403` with sign-in off says so.
pub fn read_install(status: u16, body: &[u8]) -> Result<(), Problem> {
    if status == 403 && hub_error(status, body).starts_with("Enable authentication") {
        return Err(Problem::SignInOff);
    }
    check_install_ack(&read::<serde_json::Value>(status, body)?)
}

/// A successful transport alone does not confirm that a release was installed.
pub fn check_install_ack(reply: &serde_json::Value) -> Result<(), Problem> {
    if reply["ok"] == true && reply["error"].is_null() && reply["success"] != false {
        Ok(())
    } else {
        Err(Problem::BadAnswer(
            "Installation unconfirmed. Refresh the plugin list before trying again.".into(),
        ))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn activity_preview_preserves_names_and_distinguishes_empty_from_unavailable() {
        assert_eq!(activities().path, "/api/activities");
        let body = br#"{"activities":[{"id":2,"name":"Watch TV"},{"id":1,"name":"Play"}]}"#;
        assert_eq!(
            read_activity_names(200, body).unwrap(),
            ["Watch TV", "Play"]
        );
        assert!(read_activity_names(200, br#"{"activities":[]}"#)
            .unwrap()
            .is_empty());
        assert!(read_activity_names(401, body).is_err());
        assert!(read_activity_names(200, b"{}").is_err());
    }

    #[test]
    fn a_new_token_is_read_and_never_printed() {
        let call = create_token("  Home Assistant ");
        assert_eq!(call.path, "/api/auth/tokens");
        assert!(call
            .body
            .as_deref()
            .unwrap()
            .contains(r#""name":"Home Assistant""#));
        assert!(call.body.as_deref().unwrap().contains(r#""role":"admin""#));
        let body = br#"{"ok":true,"id":"tok_1","name":"Home Assistant","role":"admin","token":"pat_made-up"}"#;
        let token = read_new_token(201, body).unwrap();
        assert_eq!(token.token, "pat_made-up");
        assert!(!format!("{token:?}").contains("pat_"));
        let off = read_new_token(
            409,
            br#"{"ok":false,"error":"Turn on authentication before creating access tokens"}"#,
        );
        assert!(
            matches!(off, Err(Problem::Refused { status: 409, ref message }) if message.contains("Turn on"))
        );
        assert!(read_new_token(
            200,
            br#"{"ok":true,"id":"x","name":"x","role":"admin","token":""}"#
        )
        .is_err());
    }
    use crate::built_in;

    #[test]
    fn sign_in_sends_the_login() {
        let call = sign_in("admin", "pw");
        assert_eq!((call.method, call.path), (Method::Post, "/api/auth/token"));
        let body = call.body.as_deref().unwrap();
        assert!(body.contains(r#""username":"admin""#), "{body}");
        assert!(body.contains(r#""password":"pw""#), "{body}");
        assert!(!format!("{call:?}").contains("pw"), "Debug hides the body");
    }

    #[test]
    fn the_token_is_read_and_failures_told_apart() {
        assert_eq!(
            read_token(
                200,
                br#"{"ok":true,"access_token":"hht_1","token_type":"Bearer"}"#
            ),
            Ok("hht_1".to_owned())
        );
        assert_eq!(
            read_token(
                401,
                br#"{"ok":false,"error":"Invalid username or password"}"#
            ),
            Err(Problem::WrongPassword)
        );
        assert_eq!(
            read_token(429, br#"{"ok":false,"retry_after":2}"#),
            Err(Problem::Locked { seconds: 2 })
        );
    }

    #[test]
    fn turning_sign_in_on_sends_the_account() {
        let call = turn_on("admin", "a long password");
        assert_eq!(call.path, "/api/system-action");
        let body = call.body.unwrap();
        assert!(body.contains(r#""authEnabled":true"#), "{body}");
        assert!(body.contains(r#""action":"auth""#), "{body}");
    }

    #[test]
    fn an_install_sends_the_url_and_checksum_and_waits_long() {
        let offer = &built_in()[0];
        let call = install(offer);
        assert_eq!(call.path, "/api/plugins/install");
        assert_eq!(call.timeout, INSTALL_TIMEOUT);
        let body = call.body.unwrap();
        assert!(body.contains(&offer.sha256), "{body}");
        assert!(body.contains("releases/download/"), "{body}");
    }

    #[test]
    fn offline_restore_and_enable_are_distinct_actions() {
        let id = crate::PS3_BD_REMOTE_ID;
        let restore = activate_bundled(id, crate::BundledAction::Restore);
        assert_eq!(restore.path, "/api/plugins/install");
        assert_eq!(restore.body, Some(json!({"bundled":id}).to_string()));
        let enable = activate_bundled(id, crate::BundledAction::Enable);
        assert_eq!(enable.path, "/api/plugins/action");
        assert_eq!(
            enable.body,
            Some(json!({"id":id,"action":"enable"}).to_string())
        );
    }

    #[test]
    fn an_install_with_sign_in_off_says_so() {
        assert_eq!(
            read_install(
                403,
                br#"{"ok":false,"error":"Enable authentication before installing plugins or changing repositories: a plugin runs as root on the Hub"}"#
            ),
            Err(Problem::SignInOff)
        );
        assert_eq!(read_install(200, br#"{"ok":true}"#), Ok(()));
    }

    #[test]
    fn install_requires_unambiguous_boolean_success() {
        for response in [
            r#"{}"#,
            r#"{"ok":"true"}"#,
            r#"{"ok":1}"#,
            r#"{"ok":false}"#,
            r#"{"ok":true,"error":"refused"}"#,
            r#"{"ok":true,"success":false}"#,
        ] {
            assert!(matches!(
                read_install(200, response.as_bytes()),
                Err(Problem::BadAnswer(_))
            ));
        }
    }

    #[test]
    fn an_anonymous_401_is_sign_in_on() {
        // the Hub's gate, with sign-in on and no credential
        let a = read_auth(401, br#"{"ok":false,"error":"Authentication required"}"#).unwrap();
        assert!(a.auth_enabled && !a.authenticated);
        let off = read_auth(
            200,
            br#"{"ok":true,"auth_enabled":false,"authenticated":true,"role":"admin"}"#,
        )
        .unwrap();
        assert!(!off.auth_enabled && off.authenticated);
        assert!(matches!(
            read_auth(404, b""),
            Err(Problem::Refused { status: 404, .. })
        ));
        // with a token, a 401 is a session that ended
        assert_eq!(read::<Auth>(401, b"{}"), Err(Problem::SignInNeeded));
    }

    #[test]
    fn auth_reads_the_callers_standing() {
        let a: Auth = read(
            200,
            br#"{"ok":true,"auth_enabled":false,"authenticated":true,"username":"","role":"admin"}"#,
        )
        .unwrap();
        assert!(!a.auth_enabled);
    }

    #[test]
    fn answers_map_to_problems() {
        assert_eq!(
            read::<serde_json::Value>(401, b"{}"),
            Err(Problem::SignInNeeded)
        );
        match read::<serde_json::Value>(
            400,
            br#"{"ok":false,"error":"Cannot delete plugin 'x': currently in use by device 'Lamp'"}"#,
        ) {
            Err(Problem::Refused { status, message }) => {
                assert_eq!(status, 400);
                assert!(message.contains("in use by device"), "{message}");
            }
            other => panic!("{other:?}"),
        }
        assert!(matches!(
            read::<serde_json::Value>(502, b""),
            Err(Problem::Refused { status: 502, .. })
        ));
        assert!(matches!(
            read::<Auth>(200, b"not json"),
            Err(Problem::BadAnswer(_))
        ));
    }

    #[test]
    fn the_marketplace_keeps_what_can_be_installed() {
        let sha = "a".repeat(64);
        let body = format!(
            r#"{{"ok":true,"marketplace":[
                {{"id":"hue","name":"Hue","version":"2.0.0","download_url":"https://x/h.tgz","sha256":"{sha}"}},
                {{"id":"bad","name":"Bad","version":"1","download_url":"https://x/b.tgz","sha256":"short"}},
                {{"id":"nourl","name":"No URL","version":"1","sha256":"{sha}"}}]}}"#
        );
        let offers = read_marketplace(200, body.as_bytes()).unwrap();
        assert_eq!(offers.len(), 1);
        assert_eq!(offers[0].id, "hue");
        assert_eq!(offers[0].source, Source::Hub);
    }

    #[test]
    fn remove_and_restart_name_the_plugin() {
        assert!(remove("x").body.unwrap().contains(r#""id":"x""#));
        let restart = restart("harmony-matter").body.unwrap();
        assert!(restart.contains(r#""action":"restart""#), "{restart}");
    }
}
