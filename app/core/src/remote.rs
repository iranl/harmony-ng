//! USB touchscreen deployment through the packaged, pinned runtime helper.
use serde::Deserialize;
use sha2::{Digest, Sha256};
use std::{
    fs,
    path::Path,
    process::{Command, Stdio},
};

#[derive(Deserialize, Default, Copy, Clone, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum State {
    #[default]
    Bundle,
    Stock,
    FirstInstall,
    Update,
    Installed,
}

#[derive(Deserialize, Default)]
pub struct Handset {
    pub state: State,
    pub stock_version: Option<String>,
    pub model: String,
    pub token: String,
}

pub fn run(
    folder: &Path,
    version: &str,
    digest: Option<&str>,
    action: &str,
    target: &str,
) -> Result<Handset, String> {
    // Enforce the public channel at the helper boundary, independently of the UI.
    #[cfg(feature = "remote-update-only")]
    if !matches!(action, "check" | "install" | "bundle") {
        return Err("upgrade_only".into());
    }
    if !matches!(
        action,
        "check" | "usb-check" | "install" | "first-install" | "root" | "bundle" | "bundle-full"
    ) || (matches!(action, "install" | "first-install" | "root") && !valid_token(target))
    {
        return Err("request".into());
    }
    let program = folder.join(if cfg!(windows) {
        "hng-remote.exe"
    } else {
        "hng-remote"
    });
    let expected = digest.ok_or("bundle")?;
    let bytes = fs::read(&program).map_err(|_| "bundle")?;
    let actual: String = Sha256::digest(&bytes)
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    if actual != expected {
        return Err("bundle".into());
    }
    let mut command = Command::new(&program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(0x0800_0000);
    }
    #[cfg(not(feature = "remote-update-only"))]
    if action == "root" {
        // Explicit, per-unit confirmation: the headless helper converts a stock remote only
        // when this matches the target it re-identifies. The GUI sets it on owner confirmation.
        command.env("HNG_ROOT_CONFIRM", target);
    }
    let reply = command
        .arg(if action == "bundle-full" {
            "bundle"
        } else {
            action
        })
        // Keep the local unit fingerprint out of the command line, including on retries.
        .env("HNG_HANDSET_EXPECTED", target)
        .stdin(Stdio::null())
        .output()
        .map_err(|_| "interrupted")?;
    parse(
        &reply.stdout,
        reply.status.success(),
        version,
        action,
        target,
    )
}

fn valid_token(token: &str) -> bool {
    token.len() == 64 && token.bytes().all(|b| b.is_ascii_hexdigit())
}

fn parse(
    bytes: &[u8],
    ok: bool,
    version: &str,
    action: &str,
    target: &str,
) -> Result<Handset, String> {
    let msg: serde_json::Value = serde_json::from_slice(bytes).map_err(|_| "interrupted")?;
    if !ok || msg.get("error").is_some() {
        return Err(msg["error"].as_str().unwrap_or("interrupted").to_owned());
    }
    if msg["version"] != version {
        return Err("bundle".into());
    }
    if action == "bundle-full" && msg["first_install"] != true {
        return Err("upgrade_only".into());
    }
    if matches!(action, "bundle" | "bundle-full") {
        return Ok(Handset::default());
    }
    let handset: Handset = serde_json::from_value(msg).map_err(|_| "identity")?;
    if !valid_token(&handset.token) || handset.model.is_empty() {
        return Err("identity".into());
    }
    match (action, handset.state) {
        ("check" | "usb-check", State::Stock)
            if handset
                .stock_version
                .as_deref()
                .is_some_and(|v| !v.is_empty()) => {}
        ("check", State::FirstInstall | State::Update) => (),
        // A freshly converted stock remote reports first-install, still the same unit.
        ("root", State::FirstInstall) if !target.is_empty() => (),
        ("first-install" | "install", State::Installed) if !target.is_empty() => (),
        _ => return Err("unconfirmed".into()),
    }
    // A reconnect after reading the stock USB serial must match the factory unit ID.
    if !target.is_empty() && handset.token != target {
        return Err("changed".into());
    }
    Ok(handset)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(feature = "remote-update-only")]
    #[test]
    fn restricted_build_stops_before_looking_for_a_helper() {
        let token = "a".repeat(64);
        for action in ["root", "first-install", "anything-else"] {
            let result = run(Path::new(""), "4.0.2", None, action, &token);
            assert!(matches!(result, Err(e) if e == "upgrade_only"));
        }
        for action in ["bundle", "check", "install"] {
            let result = run(Path::new(""), "4.0.2", None, action, &token);
            assert!(matches!(result, Err(e) if e == "bundle"));
        }
        let invalid = run(Path::new(""), "4.0.2", None, "install", "");
        assert!(matches!(invalid, Err(e) if e == "request"));
    }

    #[test]
    fn a_stock_check_never_authorizes_an_install_or_a_different_remote() {
        let id = "1".repeat(64);
        let reply = |state, action, token: &str| {
            let data = serde_json::json!({"version":"4.0.2","model":"Ultimate","token":id,
                "state":state,"stock_version":"4.15.330"})
            .to_string();
            parse(data.as_bytes(), true, "4.0.2", action, token)
        };
        assert!(reply("stock", "check", "").is_ok());
        assert!(reply("first_install", "check", &id).is_ok());
        assert!(reply("first_install", "check", &"2".repeat(64)).is_err());
        assert!(reply("installed", "check", "").is_err());
        for state in ["stock", "first_install", "update"] {
            assert!(reply(state, "first-install", &id).is_err());
        }
        assert!(reply("installed", "first-install", &id).is_ok());
    }

    #[test]
    fn requires_same_unit_version_and_success() {
        let id = "1".repeat(64);
        let data = serde_json::json!({"version":"4.0.2","model":"Ultimate","token":id,"state":"installed"}).to_string();
        let reply = |ok, ver, token| parse(data.as_bytes(), ok, ver, "install", token);
        assert!(reply(true, "4.0.2", &id).is_ok());
        assert!(reply(false, "4.0.2", &id).is_err());
        assert!(reply(true, "4.0.1", &id).is_err());
        assert!(reply(true, "4.0.2", &"2".repeat(64)).is_err());
        assert!(parse(b"{}", true, "4.0.2", "bundle", "").is_err());
    }

    #[test]
    fn root_converts_the_same_unit_and_is_rejected_otherwise() {
        let id = "1".repeat(64);
        let reply = |state, token: &str| {
            let data =
                serde_json::json!({"version":"4.0.2","model":"Ultimate","token":id,"state":state})
                    .to_string();
            parse(data.as_bytes(), true, "4.0.2", "root", token)
        };
        // A converted remote reports first_install, still the same unit.
        assert!(reply("first_install", &id).is_ok());
        // A different unit, no target, or any other state is refused.
        assert!(reply("first_install", &"2".repeat(64)).is_err());
        assert!(reply("first_install", "").is_err());
        for state in ["installed", "update", "stock"] {
            assert!(reply(state, &id).is_err());
        }
        // root must carry a target unit at all.
        assert!(run(
            std::path::Path::new("/none"),
            "4.0.2",
            Some("x"),
            "root",
            ""
        )
        .is_err());
    }
}
