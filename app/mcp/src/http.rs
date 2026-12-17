//! MCP Streamable HTTP transport (`/mcp`), so one running server can serve
//! several clients, also from another computer in the house.
//!
//! Following the transport's security rules: loopback by default, the LAN
//! only with `--allow-lan`; the `Host` header is checked against DNS
//! rebinding and every request with an `Origin` header must name an
//! allowed origin; off loopback a bearer token is required.
use crate::server::{Harmony, Shared};
use axum::{
    extract::{Request, State},
    http::{header, StatusCode},
    middleware::{self, Next},
    response::{IntoResponse, Response},
};
use rmcp::transport::streamable_http_server::{
    session::local::LocalSessionManager, StreamableHttpServerConfig, StreamableHttpService,
};
use std::{
    net::{IpAddr, SocketAddr},
    sync::Arc,
    time::Duration,
};
use tokio_util::sync::CancellationToken;

pub const DEFAULT_BIND: &str = "127.0.0.1:8790";
pub const TOKEN_ENV: &str = "HNG_MCP_HTTP_TOKEN";
const MIN_TOKEN_LEN: usize = 32;
const MAX_BODY: usize = 256 * 1024;
/// An idle session is closed after this long; the client then starts a new one.
const SESSION_IDLE: Duration = Duration::from_secs(30 * 60);

#[derive(Debug, Clone, Default)]
pub struct Options {
    pub bind: Option<SocketAddr>,
    pub allow_lan: bool,
    pub allowed_hosts: Vec<String>,
    pub allowed_origins: Vec<String>,
}

/// The checked plan for the listener.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Plan {
    pub bind: SocketAddr,
    pub hosts: Vec<String>,
    pub origins: Vec<String>,
    pub token: Option<String>,
}

impl Options {
    pub fn plan(&self, token: Option<String>) -> Result<Plan, String> {
        let bind = self
            .bind
            .unwrap_or_else(|| DEFAULT_BIND.parse().expect("valid default"));
        let ip = bind.ip();
        let token = token.filter(|t| !t.is_empty());
        if let Some(t) = &token {
            if t.len() < MIN_TOKEN_LEN || t.len() > 512 || !t.bytes().all(|b| b.is_ascii_graphic())
            {
                return Err(format!(
                    "{TOKEN_ENV} must be {MIN_TOKEN_LEN} to 512 printable characters without spaces (for example the output of `openssl rand -hex 32`)."
                ));
            }
        }
        let mut hosts: Vec<String> = vec!["localhost".into(), "127.0.0.1".into(), "::1".into()];
        if !ip.is_loopback() {
            if !self.allow_lan {
                return Err(format!(
                    "{bind} is not a loopback address. Pass --allow-lan to listen on the local network."
                ));
            }
            if !lan_ip(ip) {
                return Err(format!(
                    "{bind} is not a private or link-local address. hng-mcp must not be exposed to the Internet."
                ));
            }
            if token.is_none() {
                return Err(format!(
                    "Listening on the local network requires a bearer token in {TOKEN_ENV}."
                ));
            }
            if ip.is_unspecified() {
                if self.allowed_hosts.is_empty() {
                    return Err("Listening on all interfaces needs at least one --allowed-host (the name or address clients use to reach this computer).".into());
                }
            } else {
                hosts.push(ip.to_string());
            }
        }
        for h in &self.allowed_hosts {
            if h.is_empty() || h.contains(['/', ' ', '@']) {
                return Err(format!("Invalid --allowed-host {h:?}"));
            }
            hosts.push(h.clone());
        }
        for o in &self.allowed_origins {
            if !(o.starts_with("http://") || o.starts_with("https://")) || o.contains(' ') {
                return Err(format!(
                    "Invalid --allowed-origin {o:?}: give scheme, host and port, as http://homeassistant.local:8123"
                ));
            }
        }
        Ok(Plan {
            bind,
            hosts,
            origins: self.allowed_origins.clone(),
            token,
        })
    }
}

/// Private IPv4 (RFC 1918), link-local, or an IPv6 unique-local or
/// link-local address; the unspecified address binds them all.
fn lan_ip(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v4) => v4.is_private() || v4.is_link_local() || v4.is_unspecified(),
        IpAddr::V6(v6) => {
            let first = v6.segments()[0];
            v6.is_unspecified() || (first & 0xfe00) == 0xfc00 || (first & 0xffc0) == 0xfe80
        }
    }
}

/// Compares in time independent of where the first difference is.
fn same(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    a.iter().zip(b).fold(0u8, |acc, (x, y)| acc | (x ^ y)) == 0
}

async fn bearer(State(token): State<Arc<Option<String>>>, req: Request, next: Next) -> Response {
    if let Some(expected) = token.as_ref() {
        let given = req
            .headers()
            .get(header::AUTHORIZATION)
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.strip_prefix("Bearer "))
            .map(str::as_bytes);
        if !given.is_some_and(|g| same(g, expected.as_bytes())) {
            return (
                StatusCode::UNAUTHORIZED,
                [(header::WWW_AUTHENTICATE, "Bearer")],
                "Missing or invalid bearer token\n",
            )
                .into_response();
        }
    }
    next.run(req).await
}

pub fn router(shared: Arc<Shared>, plan: &Plan, cancel: CancellationToken) -> axum::Router {
    let mut sessions = LocalSessionManager::default();
    sessions.session_config.keep_alive = Some(SESSION_IDLE);
    let config = StreamableHttpServerConfig::default()
        .with_allowed_hosts(plan.hosts.clone())
        .with_allowed_origins(plan.origins.clone())
        .enforce_origin_validation()
        .with_max_request_body_bytes(MAX_BODY)
        .with_sse_keep_alive(Some(Duration::from_secs(15)))
        .with_cancellation_token(cancel);
    let service = StreamableHttpService::new(
        move || Ok(Harmony::new(shared.clone())),
        Arc::new(sessions),
        config,
    );
    axum::Router::new()
        .nest_service("/mcp", service)
        .layer(middleware::from_fn_with_state(
            Arc::new(plan.token.clone()),
            bearer,
        ))
}

pub async fn serve(shared: Arc<Shared>, plan: Plan) -> std::io::Result<()> {
    let cancel = CancellationToken::new();
    let app = router(shared, &plan, cancel.child_token());
    // Listen for the stop signals before announcing the address, so a
    // supervisor that stops the server right after start is honoured.
    let stop = shutdown_signal()?;
    let listener = tokio::net::TcpListener::bind(plan.bind).await?;
    // Clients and tests read the address from here; stdout stays unused.
    eprintln!(
        "hng-mcp: Streamable HTTP on http://{}/mcp{}",
        listener.local_addr()?,
        if plan.token.is_some() {
            " (bearer token required)"
        } else {
            ""
        }
    );
    axum::serve(listener, app)
        .with_graceful_shutdown(async move {
            stop.await;
            cancel.cancel();
        })
        .await
}

/// Ctrl+C, and SIGTERM on Unix. The handlers are installed when this returns.
fn shutdown_signal() -> std::io::Result<impl std::future::Future<Output = ()>> {
    #[cfg(unix)]
    let mut term = tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())?;
    let ctrl_c = tokio::signal::ctrl_c();
    Ok(async move {
        #[cfg(unix)]
        tokio::select! {
            _ = ctrl_c => {},
            _ = term.recv() => {},
        }
        #[cfg(not(unix))]
        let _ = ctrl_c.await;
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const TOKEN: &str = "0123456789abcdef0123456789abcdef";

    fn opts(bind: &str) -> Options {
        Options {
            bind: Some(bind.parse().unwrap()),
            ..Default::default()
        }
    }

    #[test]
    fn loopback_is_the_default_and_needs_no_token() {
        let plan = Options::default().plan(None).unwrap();
        assert_eq!(plan.bind, DEFAULT_BIND.parse().unwrap());
        assert!(plan.token.is_none());
        assert!(!plan.hosts.iter().any(|h| h == "0.0.0.0"));
    }

    #[test]
    fn lan_needs_the_flag_a_token_and_a_private_address() {
        assert!(opts("192.168.1.10:8790").plan(Some(TOKEN.into())).is_err());
        let mut lan = opts("192.168.1.10:8790");
        lan.allow_lan = true;
        assert!(lan.plan(None).is_err());
        assert!(lan.plan(Some("short".into())).is_err());
        assert!(lan.plan(Some(format!("{TOKEN} x"))).is_err());
        let plan = lan.plan(Some(TOKEN.into())).unwrap();
        assert!(plan.hosts.contains(&"192.168.1.10".to_string()));
        let mut public = opts("8.8.8.8:8790");
        public.allow_lan = true;
        assert!(public.plan(Some(TOKEN.into())).is_err());
        let mut all = opts("0.0.0.0:8790");
        all.allow_lan = true;
        assert!(all.plan(Some(TOKEN.into())).is_err());
        all.allowed_hosts = vec!["htpc.local".into()];
        assert!(all.plan(Some(TOKEN.into())).is_ok());
    }

    #[test]
    fn origins_need_a_scheme() {
        let mut o = Options {
            allowed_origins: vec!["homeassistant.local".into()],
            ..Default::default()
        };
        assert!(o.plan(None).is_err());
        o.allowed_origins = vec!["http://homeassistant.local:8123".into()];
        assert!(o.plan(None).is_ok());
    }

    #[test]
    fn token_comparison() {
        assert!(same(b"abc", b"abc"));
        assert!(!same(b"abc", b"abd"));
        assert!(!same(b"abc", b"abcd"));
    }
}
