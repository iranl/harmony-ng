//! Local MCP server for Harmony-NG Hubs, over stdio or Streamable HTTP.
mod api;
mod audit;
mod error;
mod events;
mod http;
mod identity;
mod init;
mod policy;
mod prompts;
mod resources;
mod server;
#[cfg(test)]
mod tests;

use audit::AuditLog;
use policy::Config;
use rmcp::ServiceExt;
use std::{ffi::OsString, net::SocketAddr, path::PathBuf};

const USAGE: &str = "\
Usage: hng-mcp [--config PATH] [--enable-controls] [--enable-admin] [--audit-log PATH]
               [--http [ADDR]] [--allow-lan] [--allowed-host NAME]... [--allowed-origin ORIGIN]...
       hng-mcp init [--output PATH] [--preset read-only|daily|admin] [--hub ALIAS=IP:UNIT_ID]...
                    [--token-env VAR] [--no-discover] [--http] [--force] [--help]
       hng-mcp --discover
       hng-mcp --version

  --config PATH          Owner policy (JSON): Hubs, addresses, unit ids and grants.
  --enable-controls      Enable Tier 2 day-to-day control grants in the config. Off by default.
  --enable-admin         Enable Tier 3 authoring & maintenance tools for hubs with admin:true.
  --audit-log PATH       Append JSONL audit records for every control/admin tool call.
  --http [ADDR]          Serve MCP Streamable HTTP at http://ADDR/mcp instead of stdio
                         (default 127.0.0.1:8790).
  --allow-lan            Allow a non-loopback ADDR. Requires HNG_MCP_HTTP_TOKEN.
  --allowed-host NAME    Extra Host header value clients use (name or address).
  --allowed-origin URL   Browser origin allowed to call the server (scheme://host:port).
  --discover             Print the unit id and address of each Harmony-NG Hub that answers
                         on mDNS, for the config, and exit.
  --version, -V          Print the version and exit.
";

#[derive(Debug, Default)]
struct Args {
    config: Option<OsString>,
    controls: bool,
    admin: bool,
    audit_log: Option<PathBuf>,
    discover: bool,
    version: bool,
    http: Option<http::Options>,
}

fn parse(args: impl IntoIterator<Item = OsString>) -> Result<Args, String> {
    let mut out = Args::default();
    let mut http = http::Options::default();
    let mut want_http = false;
    let mut args = args.into_iter().peekable();
    let text = |v: OsString| {
        v.into_string()
            .map_err(|_| "Arguments must be UTF-8".to_string())
    };
    while let Some(arg) = args.next() {
        match arg.to_str() {
            Some("--config") if out.config.is_none() => {
                out.config = Some(args.next().ok_or("--config needs a path")?);
            }
            Some("--enable-controls") => out.controls = true,
            Some("--enable-admin") => out.admin = true,
            Some("--audit-log") if out.audit_log.is_none() => {
                let p = text(args.next().ok_or("--audit-log needs a path")?)?;
                out.audit_log = Some(PathBuf::from(p));
            }
            Some("--discover") => out.discover = true,
            Some("--version" | "-V") => out.version = true,
            Some("--http") => {
                want_http = true;
                if let Some(next) = args.peek().and_then(|a| a.to_str()) {
                    if !next.starts_with("--") {
                        let addr: SocketAddr = next
                            .parse()
                            .map_err(|_| format!("--http: {next:?} is not IP:PORT"))?;
                        http.bind = Some(addr);
                        args.next();
                    }
                }
            }
            Some("--allow-lan") => http.allow_lan = true,
            Some("--allowed-host") => http
                .allowed_hosts
                .push(text(args.next().ok_or("--allowed-host needs a value")?)?),
            Some("--allowed-origin") => http
                .allowed_origins
                .push(text(args.next().ok_or("--allowed-origin needs a value")?)?),
            Some("--help" | "-h") => return Err(String::new()),
            _ => return Err(format!("Unexpected argument {arg:?}")),
        }
    }
    let http_only =
        http.allow_lan || !http.allowed_hosts.is_empty() || !http.allowed_origins.is_empty();
    if http_only && !want_http {
        return Err("--allow-lan, --allowed-host and --allowed-origin need --http".into());
    }
    if out.discover
        && (want_http
            || out.config.is_some()
            || out.controls
            || out.admin
            || out.audit_log.is_some())
    {
        return Err("--discover takes no other option".into());
    }
    out.http = want_http.then_some(http);
    Ok(out)
}

fn fail(message: &str) -> ! {
    if !message.is_empty() {
        eprintln!("hng-mcp: {message}");
    }
    eprint!("{USAGE}");
    std::process::exit(2)
}

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let raw_args: Vec<OsString> = std::env::args_os().skip(1).collect();
    if raw_args.first().and_then(|a| a.to_str()) == Some("init") {
        let init_args = init::parse_init(raw_args.into_iter().skip(1)).unwrap_or_else(|e| {
            if !e.is_empty() {
                eprintln!("hng-mcp init: {e}");
            }
            eprint!("{}", init::INIT_USAGE);
            std::process::exit(2);
        });
        std::process::exit(init::run(init_args));
    }
    let args = parse(raw_args).unwrap_or_else(|e| fail(&e));
    if args.version {
        println!("hng-mcp {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    if args.discover {
        std::process::exit(discover());
    }
    let audit = match &args.audit_log {
        None => AuditLog::disabled(),
        Some(path) => AuditLog::open(path).unwrap_or_else(|e| {
            eprintln!("hng-mcp: {e}");
            std::process::exit(1)
        }),
    };
    let cfg = match &args.config {
        None => Config::parse(b"{}", args.controls, args.admin).expect("empty config valid"),
        Some(path) => {
            let bytes = std::fs::read(path).unwrap_or_else(|e| {
                eprintln!("hng-mcp: cannot read the config: {e}");
                std::process::exit(1)
            });
            Config::parse(&bytes, args.controls, args.admin).unwrap_or_else(|e| {
                eprintln!("hng-mcp: {e}");
                std::process::exit(1)
            })
        }
    };
    let shared = server::Shared::production(cfg, audit);
    let result = match args.http {
        Some(opts) => {
            let plan = opts
                .plan(std::env::var(http::TOKEN_ENV).ok())
                .unwrap_or_else(|e| fail(&e));
            http::serve(shared, plan).await.map_err(|e| e.to_string())
        }
        None => serve_stdio(shared).await,
    };
    if let Err(e) = result {
        eprintln!("hng-mcp: {e}");
        std::process::exit(1);
    }
}

/// Lists the Hubs that answer on mDNS, one line each, for writing the config.
fn discover() -> i32 {
    use identity::Finder;
    match identity::Mdns.find() {
        Err(e) => {
            eprintln!("hng-mcp: {}", e.message);
            1
        }
        Ok(seen) if seen.is_empty() => {
            eprintln!("hng-mcp: no Harmony-NG Hub answered. Check that mDNS is on in the Hub's settings and that multicast reaches this computer.");
            1
        }
        Ok(seen) => {
            for s in seen {
                let addresses: Vec<String> = s.addresses.iter().map(|a| a.to_string()).collect();
                println!(
                    "unit_id={} address={} auth={} firmware={}",
                    s.unit_id.as_deref().unwrap_or("?"),
                    addresses.join(","),
                    s.auth.map_or("?".into(), |a| a.to_string()),
                    s.firmware.as_deref().unwrap_or("?"),
                );
            }
            0
        }
    }
}

async fn serve_stdio(shared: std::sync::Arc<server::Shared>) -> Result<(), String> {
    let running = server::Harmony::new(shared)
        .serve(rmcp::transport::stdio())
        .await
        .map_err(|e| format!("MCP handshake failed: {e}"))?;
    // The client closing stdin ends the session; that is a normal exit.
    running.waiting().await.map_err(|e| e.to_string())?;
    Ok(())
}

#[cfg(test)]
mod arg_tests {
    use super::*;

    fn p(a: &[&str]) -> Result<Args, String> {
        parse(a.iter().map(OsString::from))
    }

    #[test]
    fn http_and_tier_flags() {
        assert!(p(&[]).unwrap().http.is_none());
        let a = p(&["--http"]).unwrap();
        assert!(a.http.unwrap().bind.is_none());
        let a = p(&[
            "--http",
            "192.168.1.4:9000",
            "--allow-lan",
            "--enable-controls",
            "--enable-admin",
            "--audit-log",
            "audit.jsonl",
        ])
        .unwrap();
        let h = a.http.unwrap();
        assert_eq!(h.bind, Some("192.168.1.4:9000".parse().unwrap()));
        assert!(h.allow_lan && a.controls && a.admin);
        assert_eq!(a.audit_log, Some(PathBuf::from("audit.jsonl")));
        assert!(p(&["--allow-lan"]).is_err());
        assert!(p(&["--http", "nonsense"]).is_err());
        assert!(p(&["--config", "a", "--config", "b"]).is_err());
        assert!(p(&["--fingerprint-usb"]).is_err());
        assert!(p(&["--discover"]).unwrap().discover);
        assert!(p(&["--discover", "--http"]).is_err());
        assert!(p(&["--discover", "--enable-admin"]).is_err());
        assert!(p(&["--version"]).unwrap().version);
    }
}
