//! `hng-mcp init`: discovers Harmony-NG Hubs on mDNS, generates a validated
//! `hng-mcp.json`, and prints ready-to-paste client snippets for Claude Desktop,
//! Antigravity, Cursor, Codex CLI, and Streamable HTTP.
use crate::{
    identity::{self, Finder},
    policy::{valid_alias, valid_unit_id, Config, TOKEN_ENV_PREFIX},
};
use serde_json::{json, Map};
use std::{collections::BTreeSet, ffi::OsString, net::Ipv4Addr, path::PathBuf};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Preset {
    ReadOnly,
    Daily,
    Admin,
}

impl Preset {
    fn parse(s: &str) -> Result<Self, String> {
        match s {
            "read-only" | "readonly" => Ok(Self::ReadOnly),
            "daily" => Ok(Self::Daily),
            "admin" => Ok(Self::Admin),
            _ => Err("--preset must be read-only, daily, or admin".into()),
        }
    }

    fn cli_flags(self) -> Vec<&'static str> {
        match self {
            Self::ReadOnly => vec![],
            Self::Daily => vec!["--enable-controls"],
            Self::Admin => vec!["--enable-controls", "--enable-admin"],
        }
    }
}

#[derive(Debug)]
struct HubSpec {
    alias: String,
    address: Ipv4Addr,
    unit_id: String,
    auth: bool,
}

pub const INIT_USAGE: &str = "\
Usage: hng-mcp init [--output PATH] [--preset read-only|daily|admin] [--hub ALIAS=IP:UNIT_ID]...
                    [--token-env VAR] [--no-discover] [--http] [--force] [--help]

  --output, -o PATH      Write generated JSON config to PATH (prints to stdout if omitted).
  --preset MODE          Grant tier preset: read-only, daily (default), or admin.
  --hub ALIAS=IP:UNIT_ID Enroll a Hub explicitly without or alongside mDNS discovery.
  --token-env VAR        Environment variable name for Hub Bearer token (HNG_MCP_TOKEN_*).
  --no-discover          Skip mDNS discovery of local Harmony-NG Hubs.
  --http                 Also print a Streamable HTTP launch example.
  --force                Overwrite --output PATH if it already exists.
  --help, -h             Print this help message and exit.
";

#[derive(Debug)]
pub struct InitArgs {
    pub output: Option<PathBuf>,
    pub preset: Preset,
    pub include_http: bool,
    pub no_discover: bool,
    pub force: bool,
    pub help: bool,
    pub token_env: Option<String>,
    explicit_hubs: Vec<HubSpec>,
}

impl Default for InitArgs {
    fn default() -> Self {
        Self {
            output: None,
            preset: Preset::Daily,
            include_http: false,
            no_discover: false,
            force: false,
            help: false,
            token_env: None,
            explicit_hubs: Vec::new(),
        }
    }
}

fn parse_hub_spec(s: &str) -> Result<HubSpec, String> {
    let (alias, rest) = s
        .split_once('=')
        .ok_or_else(|| format!("--hub {s:?}: expected ALIAS=IP:UNIT_ID"))?;
    let (addr_s, unit_id) = rest
        .split_once(':')
        .ok_or_else(|| format!("--hub {s:?}: expected ALIAS=IP:UNIT_ID"))?;
    if !valid_alias(alias) {
        return Err(format!("--hub {s:?}: invalid alias {alias:?}"));
    }
    let address: Ipv4Addr = addr_s
        .parse()
        .map_err(|_| format!("--hub {s:?}: invalid IPv4 address {addr_s:?}"))?;
    if !address.is_private() {
        return Err(format!(
            "--hub {s:?}: {address} must be a private IPv4 address"
        ));
    }
    if !valid_unit_id(unit_id) {
        return Err(format!("--hub {s:?}: invalid unit_id {unit_id:?}"));
    }
    Ok(HubSpec {
        alias: alias.to_string(),
        address,
        unit_id: unit_id.to_string(),
        auth: false,
    })
}

pub fn parse_init(args: impl IntoIterator<Item = OsString>) -> Result<InitArgs, String> {
    let mut out = InitArgs::default();
    let mut iter = args.into_iter();
    let text = |v: OsString| {
        v.into_string()
            .map_err(|_| "Arguments must be UTF-8".to_string())
    };
    while let Some(arg) = iter.next() {
        match arg.to_str() {
            Some("--output" | "-o") => {
                let p = text(iter.next().ok_or("--output needs a path")?)?;
                out.output = Some(PathBuf::from(p));
            }
            Some("--preset") => {
                let p = text(iter.next().ok_or("--preset needs a value")?)?;
                out.preset = Preset::parse(&p)?;
            }
            Some("--http") => out.include_http = true,
            Some("--no-discover") => out.no_discover = true,
            Some("--force") => out.force = true,
            Some("--token-env") => {
                let t = text(iter.next().ok_or("--token-env needs a variable name")?)?;
                if !t.starts_with(TOKEN_ENV_PREFIX) {
                    return Err(format!("--token-env must start with {TOKEN_ENV_PREFIX}"));
                }
                out.token_env = Some(t);
            }
            Some("--hub") => {
                let spec = text(iter.next().ok_or("--hub needs ALIAS=IP:UNIT_ID")?)?;
                out.explicit_hubs.push(parse_hub_spec(&spec)?);
            }
            Some("--help" | "-h") => {
                out.help = true;
                return Ok(out);
            }
            _ => return Err(format!("Unexpected init argument {arg:?}")),
        }
    }
    Ok(out)
}

pub fn run(args: InitArgs) -> i32 {
    if args.help {
        print!("{INIT_USAGE}");
        return 0;
    }
    let mut hubs = args.explicit_hubs;
    let mut seen_units: BTreeSet<String> = hubs
        .iter()
        .map(|h| h.unit_id.to_ascii_lowercase())
        .collect();
    let mut seen_aliases: BTreeSet<String> = hubs.iter().map(|h| h.alias.clone()).collect();

    if !args.no_discover {
        match identity::Mdns.find() {
            Ok(found) => {
                let mut n = 1usize;
                for s in found {
                    let Some(uid) = s.unit_id else { continue };
                    let Some(addr) = s.addresses.into_iter().find(Ipv4Addr::is_private) else {
                        continue;
                    };
                    if !valid_unit_id(&uid) || !seen_units.insert(uid.to_ascii_lowercase()) {
                        continue;
                    }
                    let mut alias = format!("hub{n}");
                    while !seen_aliases.insert(alias.clone()) {
                        n += 1;
                        alias = format!("hub{n}");
                    }
                    n += 1;
                    hubs.push(HubSpec {
                        alias,
                        address: addr,
                        unit_id: uid,
                        auth: s.auth.unwrap_or(false),
                    });
                }
            }
            Err(e) => {
                eprintln!("hng-mcp init: discovery skipped ({})", e.message);
            }
        }
    }

    let mut hubs_map = Map::new();
    for h in &hubs {
        let mut entry = json!({
            "address": h.address.to_string(),
            "unit_id": h.unit_id,
            "confirm_by_mdns": true,
        });
        if let Some(env_name) = &args.token_env {
            entry["token_env"] = json!(env_name);
        } else if h.auth {
            let suffix = h
                .alias
                .chars()
                .map(|c| {
                    if c.is_ascii_alphanumeric() {
                        c.to_ascii_uppercase()
                    } else {
                        '_'
                    }
                })
                .collect::<String>();
            entry["token_env"] = json!(format!("{TOKEN_ENV_PREFIX}{suffix}"));
        }
        match args.preset {
            Preset::ReadOnly => {}
            Preset::Daily => {
                entry["daily_controls"] = json!(true);
            }
            Preset::Admin => {
                entry["daily_controls"] = json!(true);
                entry["admin"] = json!(true);
            }
        }
        hubs_map.insert(h.alias.clone(), entry);
    }

    let config_val = json!({
        "hubs": hubs_map,
        "blocked_addresses": []
    });
    let pretty = match serde_json::to_string_pretty(&config_val) {
        Ok(s) => format!("{s}\n"),
        Err(e) => {
            eprintln!("hng-mcp init: failed to format config: {e}");
            return 1;
        }
    };

    let (controls, admin) = match args.preset {
        Preset::ReadOnly => (false, false),
        Preset::Daily => (true, false),
        Preset::Admin => (true, true),
    };
    if let Err(e) = Config::parse(pretty.as_bytes(), controls, admin) {
        eprintln!("hng-mcp init: generated config failed validation: {e}");
        return 1;
    }

    let config_path_display = match &args.output {
        Some(path) => {
            if path.exists() && !args.force {
                eprintln!(
                    "hng-mcp init: {} already exists (pass --force to overwrite)",
                    path.display()
                );
                return 1;
            }
            if let Some(parent) = path.parent() {
                if !parent.as_os_str().is_empty() {
                    if let Err(e) = std::fs::create_dir_all(parent) {
                        eprintln!("hng-mcp init: cannot create directory: {e}");
                        return 1;
                    }
                }
            }
            if let Err(e) = std::fs::write(path, &pretty) {
                eprintln!("hng-mcp init: cannot write {}: {e}", path.display());
                return 1;
            }
            println!("Wrote validated config to {}", path.display());
            path.display().to_string()
        }
        None => {
            println!("{pretty}");
            "/path/to/hng-mcp.json".to_string()
        }
    };

    if hubs.is_empty() {
        println!(
            "Note: No Hubs were found or specified. Add entries under \"hubs\" or re-run with --hub alias=192.168.1.50:UNIT_ID.\n"
        );
    }

    let mut server_args = vec!["--config".to_string(), config_path_display];
    for flag in args.preset.cli_flags() {
        server_args.push(flag.to_string());
    }
    if !matches!(args.preset, Preset::ReadOnly) {
        server_args.push("--audit-log".to_string());
        server_args.push("hng-mcp-audit.jsonl".to_string());
    }

    let mcp_json = json!({
        "mcpServers": {
            "harmony-ng": {
                "command": "hng-mcp",
                "args": server_args,
            }
        }
    });
    println!("--- Claude Desktop / Antigravity / Cursor (mcp_config.json) ---");
    println!("{}", serde_json::to_string_pretty(&mcp_json).unwrap());

    println!("\n--- Codex CLI (~/.codex/config.toml) ---");
    let toml_args = server_args
        .iter()
        .map(|a| format!("{a:?}"))
        .collect::<Vec<_>>()
        .join(", ");
    println!("[mcp_servers.harmony_ng]\ncommand = \"hng-mcp\"\nargs = [{toml_args}]");

    if args.include_http {
        println!("\n--- Streamable HTTP (local loopback) ---");
        println!("hng-mcp {} --http 127.0.0.1:8790", server_args.join(" "));
        println!("Endpoint: http://127.0.0.1:8790/mcp");
        println!("For LAN access add --allow-lan and set HNG_MCP_HTTP_TOKEN (32+ chars).");
    }

    0
}
