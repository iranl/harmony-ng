//! Shared read-only validation of a local Hub install bundle.
//! No USB, network or filesystem writes. The installer tests backup writes separately.
use super::{backup, deploy, system};
use std::path::Path;

/// Check the release-pinned files before a packaged install. User-created backups
/// beside them are outside the deployment list.
pub fn verify_pins(folder: &Path, manifest: &str) -> Result<(), String> {
    use sha2::{Digest, Sha256};
    let pins: std::collections::BTreeMap<String, String> =
        serde_json::from_str(manifest).map_err(|e| e.to_string())?;
    if !pins.contains_key("VERSION") || !pins.contains_key("bin/hub_rf") {
        return Err("Incomplete Hub inventory".to_owned());
    }
    for (name, expected) in pins {
        let path = folder.join(&name);
        let data = std::fs::read(&path).map_err(|_| format!("Cannot read {name}"))?;
        let digest: String = Sha256::digest(&data)
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect();
        if path.is_symlink() || digest != expected {
            return Err(format!(
                "Wrong release file: {name}. Extract a fresh Setup download."
            ));
        }
    }
    Ok(())
}

pub fn validate_files(folder: &Path) -> Result<(), String> {
    let files = system::Files::in_folder(folder);
    let images = files.load().map_err(|e| e.to_string())?;
    if images.rescue_busybox.is_none() || images.scripts.iter().any(|(_, s)| s.is_empty()) {
        return Err("A rescue utility or script is missing or empty".to_owned());
    }
    let payload = deploy::Payload::in_folder(folder);
    let mut problems = payload.not_for_the_hub();
    let busybox = backup::find_stock_busybox(Some(folder))
        .ok_or_else(|| "The stock backup tool is missing".to_owned())?;
    for path in deploy::REQUIRED_PROGRAMS
        .iter()
        .map(|p| payload.bin.join(p))
        .chain([busybox])
    {
        if !std::fs::read(&path).is_ok_and(|data| system::is_hub_program(&data)) {
            problems.push(path.display().to_string());
        }
    }
    if payload.version().is_none() || payload.platform().is_empty() {
        problems.push("version or platform".to_owned());
    }
    for name in ["init.sh", "rcS.local"] {
        if !std::fs::read(payload.scripts.join(name)).is_ok_and(|s| !s.is_empty()) {
            problems.push(name.to_owned());
        }
    }
    if !["index.html", "index.html.gz"]
        .iter()
        .any(|name| std::fs::read(payload.www.join(name)).is_ok_and(|data| !data.is_empty()))
    {
        problems.push("web interface".to_owned());
    }
    if !problems.is_empty() {
        return Err(format!("Missing or invalid files: {}", problems.join(", ")));
    }
    Ok(())
}
