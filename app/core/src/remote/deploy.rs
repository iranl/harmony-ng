//! Pure-Rust port of `remote/deploy_remote.py`: the touchscreen runtime onto a remote over the
//! in-process SSH session (no `ssh`/`scp` programs). Files go up with `cat > <file>.new` on an
//! `exec` channel, are moved into place and checked with `md5sum` on the remote.

use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::Duration;

use md5::{Digest as _, Md5};
use sha2::Sha256;

use crate::hub_ssh::Remote;

const RUN: Duration = Duration::from_secs(60);
const COPY: Duration = Duration::from_secs(300);
const PROBE: Duration = Duration::from_secs(30);
const FLASH_SLACK_KB: u64 = 32;
const CHECK_BUSYBOX: &str = "/tmp/busybox";
const ELF_MACHINE_ARM: u16 = 40;
const TEXT_ASSETS: [&str; 2] = ["remote_bidi_v1", "remote_fonts_v1.bin"];
const BIN_FILES: [&str; 8] = [
    "busybox",
    "remote_bidi_v1",
    "remote_fonts_v1.bin",
    "remote_ui",
    "remote_sync",
    "dropbear",
    "dropbearkey",
    "scp",
];
const SCRIPT_FILES: [&str; 4] = [
    "init.sh",
    "remote_watchdog.sh",
    "safe_reboot.sh",
    "factory_reset.sh",
];
const REQUIRED_BIN: [&str; 5] = [
    "remote_bidi_v1",
    "remote_fonts_v1.bin",
    "remote_ui",
    "remote_sync",
    "busybox",
];
const REMOTE_COMMANDS: &str = "md5sum mkdir rm mv cp chmod ln grep touch scp";

const HASHES: &str = "md5sum /data/remote_bidi_v1 /data/remote_fonts_v1.bin /data/remote_ui \
    /data/remote_sync /data/init.sh /data/remote_watchdog.sh /data/safe_reboot.sh \
    /data/factory_reset.sh /data/dropbear /data/dropbearkey /data/scp /data/mknod /data/busybox \
    /etc/init.d/rcS.local 2>/dev/null || true";

const SAVE_RCS: &str = "mkdir -p /data/stock_backup; if [ -f /etc/init.d/rcS.local ] && [ ! -f /data/stock_backup/rcS.local.orig ]; then if ! grep -q 'codex' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'elite' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'remote_' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'usbeth' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'dropbear' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'exit 0' /etc/init.d/rcS.local 2>/dev/null; then cp -f /etc/init.d/rcS.local /data/stock_backup/rcS.local.orig; fi; fi";

const MIGRATE_LEGACY_SH: &str = concat!(
    "for p in elite_ui:remote_ui elite_sync:remote_sync; do o=/data/${p%%:*}; n=/data/${p##*:}; ",
    "[ -f $o ] && [ ! -L $o ] && mv -f $o $n; done; ",
    "for p in elite_watchdog.sh:remote_watchdog.sh elite_settings.conf:remote_settings.conf elite_ui.conf:remote_ui.conf ",
    "elite_rf_config.json:remote_rf_config.json elite_activity_usage.conf:remote_activity_usage.conf elite_ui.bak:remote_ui.bak; do ",
    "o=/data/${p%%:*}; n=/data/${p##*:}; [ -f $o ] && [ ! -L $o ] && [ ! -f $n ] && mv -f $o $n; done; ",
    "[ -d /data/elite_conf_p ] && [ ! -d /data/remote_conf_p ] && mv -f /data/elite_conf_p /data/remote_conf_p; ",
    "for p in elite_ui:remote_ui elite_sync:remote_sync elite_watchdog.sh:remote_watchdog.sh elite_settings.conf:remote_settings.conf ",
    "elite_rf_config.json:remote_rf_config.json elite_activity_usage.conf:remote_activity_usage.conf; do ",
    "o=/data/${p%%:*}; n=${p##*:}; [ -e /data/$n ] && [ ! -e $o ] && ln -s $n $o; done; true",
);

const MIGRATE_CODEX: &str = concat!(
    "if [ -f /data/codex_elite_config.json ] && [ ! -f /data/remote_rf_config.json ]; then mv /data/codex_elite_config.json /data/remote_rf_config.json 2>/dev/null || true; fi; ",
    "if [ -f /data/codex_elite.conf ] && [ ! -f /data/remote_settings.conf ]; then mv /data/codex_elite.conf /data/remote_settings.conf 2>/dev/null || true; fi; ",
    "if [ -f /data/remote_ui.conf ] && [ ! -f /data/remote_settings.conf ]; then mv /data/remote_ui.conf /data/remote_settings.conf 2>/dev/null || true; fi; ",
    "rm -f /data/codex_elite /data/codex_elite.new /data/codex_sync /data/codex_watchdog.sh /data/codex_elite.conf /data/codex_elite_config.json /data/remote_ui.conf /data/resources/ActivityList.json /tmp/codex_elite.log /data/codex_crash.log 2>/dev/null || true",
);

/// Finalize: the sed pattern holds a real carriage return, as the Python tool's string does.
const POST: &str = concat!(
    "sed -i 's/\r$//' /etc/init.d/rcS.local /data/*.sh 2>/dev/null || true; ",
    "chmod 755 /data/remote_* /data/init.sh /data/safe_reboot.sh /data/dropbear* /data/scp /etc/init.d/rcS.local 2>/dev/null || true; ",
    "chmod -x /usr/bin/watchdog /usr/bin/usbhid /usr/bin/hal /opt/luaworks/luaworks /opt/luadraws/luadraws 2>/dev/null || true; ",
    "printf '%s\\n' 'v4' > /data/platform 2>/dev/null || true; ",
    "[ -e /data/sync ] || ln -sf /data/remote_sync /data/sync 2>/dev/null || true; ",
    "[ -e /usr/bin/sync ] || ln -sf /data/remote_sync /usr/bin/sync 2>/dev/null || true; ",
    "[ -L /usr/sbin/dropbear ] || ln -sf /data/dropbear /usr/sbin/dropbear 2>/dev/null || true; ",
    "rm -f /cache/crashlog-*.json 2>/dev/null || true; ",
    "/data/remote_sync 2>/dev/null || sync 2>/dev/null || true",
);

const RESTART: &str = concat!(
    "if [ -x /data/init.sh ]; then /data/init.sh stop 2>/dev/null || true; ",
    "else killall -9 remote_watchdog.sh elite_watchdog.sh codex_watchdog.sh remote_ui elite_ui codex_elite hal luaworks luadraws lua luajit luajit-2.0.0-beta10 watchdog usbhid 2>/dev/null || true; fi; ",
    "sleep 1; ",
    "WDT_HELD=0; for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q watchdog && WDT_HELD=1; done; ",
    "REBOOT=$WDT_HELD; ",
    "if [ $REBOOT = 1 ]; then echo REBOOTING; ",
    "if /bin/sh -c true 2>/dev/null; then (/data/safe_reboot.sh >/dev/null 2>&1 &); else echo '[-] CRITICAL: /bin/sh verification failed. Not rebooting!'; fi; ",
    "else echo RESTARTING; rm -f /tmp/remote_stop /tmp/elite_stop 2>/dev/null || true; (/data/init.sh start >/dev/null 2>&1 &); fi",
);

/// One file of the runtime and where it goes.
#[derive(Debug, Clone)]
pub struct DeployFile {
    pub local: PathBuf,
    pub remote: String,
    pub perm: &'static str,
}

/// A verified touchscreen runtime folder (`Remote files/`).
#[derive(Debug, Clone)]
pub struct Bundle {
    pub dir: PathBuf,
    pub version: String,
    /// Uploaded in this order; busybox first (the theme sync unpacks with its tar).
    pub files: Vec<DeployFile>,
    pub themes: Vec<PathBuf>,
    pub rcs_local: PathBuf,
}

impl Bundle {
    pub fn busybox(&self) -> PathBuf {
        self.dir.join("bin/busybox")
    }
}

/// Checks the runtime folder: pinned inventory (when given), version, platform, ARM binaries.
pub fn check_bundle(
    dir: &Path,
    expected_version: &str,
    pins_json: Option<&str>,
) -> Result<Bundle, &'static str> {
    if let Some(manifest) = pins_json {
        verify_pins(dir, manifest)?;
    }
    let read = |p: &str| fs::read_to_string(dir.join(p)).map(|s| s.trim().to_owned());
    let version = read("VERSION").map_err(|_| "bundle")?;
    if version != expected_version || read("bin/platform").map_err(|_| "bundle")? != "v4" {
        return Err("bundle");
    }
    let skip_text = version == "4.0.2" && !TEXT_ASSETS.iter().any(|n| dir.join("bin").join(n).exists());
    let mut files = Vec::new();
    for name in BIN_FILES {
        if skip_text && TEXT_ASSETS.contains(&name) {
            continue;
        }
        files.push(DeployFile {
            local: dir.join("bin").join(name),
            remote: format!("/data/{name}"),
            perm: if name == "remote_fonts_v1.bin" { "644" } else { "755" },
        });
    }
    for name in SCRIPT_FILES {
        files.push(DeployFile {
            local: dir.join(name),
            remote: format!("/data/{name}"),
            perm: "755",
        });
    }
    let rcs_local = dir.join("rcS.local");
    for path in files.iter().map(|f| &f.local).chain([&rcs_local]) {
        if !fs::metadata(path).is_ok_and(|m| m.is_file() && m.len() > 0) {
            return Err("bundle");
        }
    }
    for name in REQUIRED_BIN {
        if skip_text && TEXT_ASSETS.contains(&name) {
            continue;
        }
        if !dir.join("bin").join(name).is_file() {
            return Err("bundle");
        }
    }
    if files.iter().any(|f| elf_machine(&f.local).is_some_and(|m| m != ELF_MACHINE_ARM)) {
        return Err("bundle");
    }
    let themes = theme_dirs(&dir.join("bin/themes"));
    if themes.is_empty() {
        return Err("bundle");
    }
    Ok(Bundle {
        dir: dir.to_owned(),
        version,
        files,
        themes,
        rcs_local,
    })
}

fn verify_pins(dir: &Path, manifest: &str) -> Result<(), &'static str> {
    let pins: BTreeMap<String, String> = serde_json::from_str(manifest).map_err(|_| "bundle")?;
    if !pins.contains_key("VERSION") || !pins.contains_key("bin/remote_ui") {
        return Err("bundle");
    }
    let mut present = Vec::new();
    list_files(dir, dir, &mut present)?;
    present.sort();
    let expected: Vec<&String> = pins.keys().collect();
    if present.iter().collect::<Vec<_>>() != expected {
        return Err("bundle");
    }
    for (name, digest) in &pins {
        let data = fs::read(dir.join(name)).map_err(|_| "bundle")?;
        if &hex(&Sha256::digest(&data)) != digest {
            return Err("bundle");
        }
    }
    Ok(())
}

fn list_files(root: &Path, dir: &Path, out: &mut Vec<String>) -> Result<(), &'static str> {
    for entry in fs::read_dir(dir).map_err(|_| "bundle")? {
        let entry = entry.map_err(|_| "bundle")?;
        let kind = entry.file_type().map_err(|_| "bundle")?;
        let path = entry.path();
        if kind.is_symlink() {
            return Err("bundle");
        } else if kind.is_dir() {
            list_files(root, &path, out)?;
        } else {
            let rel = path.strip_prefix(root).map_err(|_| "bundle")?;
            out.push(rel.to_string_lossy().replace('\\', "/"));
        }
    }
    Ok(())
}

fn theme_dirs(themes: &Path) -> Vec<PathBuf> {
    let mut out: Vec<PathBuf> = fs::read_dir(themes)
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.path())
        .filter(|p| p.join("theme.json").is_file())
        .collect();
    out.sort();
    out
}

fn elf_machine(path: &Path) -> Option<u16> {
    let head = fs::read(path).ok()?;
    if head.len() < 20 || &head[..4] != b"\x7fELF" {
        return None;
    }
    let raw = [head[18], head[19]];
    Some(if head[5] == 1 {
        u16::from_le_bytes(raw)
    } else {
        u16::from_be_bytes(raw)
    })
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

pub fn md5_hex(data: &[u8]) -> String {
    hex(&Md5::digest(data))
}

fn kb(n: u64) -> u64 {
    n.div_ceil(1024)
}

/// A one-file USTAR archive that a working tar lists as `ready_to_go`.
pub fn probe_archive() -> Vec<u8> {
    let mut builder = tar::Builder::new(Vec::new());
    let mut header = tar::Header::new_ustar();
    header.set_size(0);
    header.set_mode(0o644);
    header.set_mtime(0);
    header.set_uid(0);
    header.set_gid(0);
    header.set_entry_type(tar::EntryType::Regular);
    header.set_cksum();
    builder
        .append_data(&mut header, "ready_to_go", std::io::empty())
        .expect("in-memory tar");
    builder.into_inner().expect("in-memory tar")
}

/// Packages a theme as USTAR for the remote's BusyBox tar: stable owner and permissions,
/// sorted paths, no links or special files.
pub fn create_theme_archive(theme: &Path) -> Result<Vec<u8>, &'static str> {
    fn walk(root: &Path, dir: &Path, out: &mut Vec<(String, Option<PathBuf>)>) -> Result<(), &'static str> {
        let mut entries: Vec<_> = fs::read_dir(dir)
            .map_err(|_| "preflight")?
            .flatten()
            .collect();
        entries.sort_by_key(|e| e.file_name());
        for entry in entries {
            let kind = entry.file_type().map_err(|_| "preflight")?;
            let path = entry.path();
            let rel = path
                .strip_prefix(root)
                .map_err(|_| "preflight")?
                .to_string_lossy()
                .replace('\\', "/");
            if kind.is_dir() {
                out.push((format!("{rel}/"), None));
                walk(root, &path, out)?;
            } else if kind.is_file() {
                out.push((rel, Some(path)));
            } else {
                return Err("preflight");
            }
        }
        Ok(())
    }
    let mut items = Vec::new();
    walk(theme, theme, &mut items)?;
    let mut builder = tar::Builder::new(Vec::new());
    for (name, file) in items {
        let mut header = tar::Header::new_ustar();
        header.set_uid(0);
        header.set_gid(0);
        let _ = header.set_username("root");
        let _ = header.set_groupname("root");
        header.set_mtime(0);
        let data = match &file {
            Some(path) => {
                header.set_entry_type(tar::EntryType::Regular);
                header.set_mode(0o644);
                fs::read(path).map_err(|_| "preflight")?
            }
            None => {
                header.set_entry_type(tar::EntryType::Directory);
                header.set_mode(0o755);
                Vec::new()
            }
        };
        header.set_size(data.len() as u64);
        builder
            .append_data(&mut header, &name, data.as_slice())
            .map_err(|_| "preflight")?;
    }
    builder.into_inner().map_err(|_| "preflight")
}

/// The MD5 of each runtime file on the remote, by path.
pub fn remote_hashes<R: Remote>(ssh: &mut R) -> Result<HashMap<String, String>, &'static str> {
    let out = ssh.exec(HASHES, b"", RUN).map_err(|_| "preflight")?;
    let mut map = HashMap::new();
    for line in out.stdout_text().lines() {
        let mut parts = line.split_whitespace();
        if let (Some(sum), Some(path)) = (parts.next(), parts.next()) {
            map.insert(path.to_owned(), sum.to_ascii_lowercase());
        }
    }
    Ok(map)
}

fn local_md5(path: &Path) -> Result<String, &'static str> {
    Ok(md5_hex(&fs::read(path).map_err(|_| "bundle")?))
}

/// The ready-to-go check: changes nothing on `/data`. Returns the theme archives it built.
pub fn preflight<R: Remote>(
    ssh: &mut R,
    bundle: &Bundle,
    hashes: &HashMap<String, String>,
) -> Result<Vec<(String, Vec<u8>)>, &'static str> {
    let mut archives = Vec::new();
    for theme in &bundle.themes {
        let name = theme
            .file_name()
            .and_then(|n| n.to_str())
            .ok_or("preflight")?
            .to_owned();
        archives.push((name, create_theme_archive(theme)?));
    }

    let local_bb = bundle.busybox();
    let bb_bytes = fs::read(&local_bb).map_err(|_| "bundle")?;
    let staged = hashes.get("/data/busybox") != Some(&md5_hex(&bb_bytes));
    let mut stage_failed = false;
    if staged {
        let cmd = format!("cat > {CHECK_BUSYBOX} && chmod 755 {CHECK_BUSYBOX}");
        stage_failed = !ssh
            .exec(&cmd, &bb_bytes, COPY)
            .is_ok_and(|o| o.success());
    }
    let bb = if staged && !stage_failed {
        CHECK_BUSYBOX
    } else if hashes.contains_key("/data/busybox") || !staged {
        "/data/busybox"
    } else {
        ""
    };
    let mut probe = String::from("export PATH=/data:$PATH; ");
    if staged && !stage_failed {
        probe.push_str(&format!("chmod 755 {bb} 2>/dev/null; "));
    }
    probe.push_str("echo arch=$(uname -m); ");
    probe.push_str(&format!(
        "for c in {REMOTE_COMMANDS}; do type $c >/dev/null 2>&1 || echo missing=$c; done; "
    ));
    if !bb.is_empty() {
        probe.push_str(&format!(
            "[ -x {bb} ] && {bb} tar -t 2>/dev/null | grep -q ready_to_go && echo tar=ok; "
        ));
    }
    probe.push_str("echo df=; ");
    if !bb.is_empty() {
        probe.push_str(&format!("{bb} df -k /data 2>/dev/null || "));
    }
    probe.push_str(&format!("df -k /data 2>/dev/null; rm -f {CHECK_BUSYBOX}"));
    let out = ssh
        .exec(&probe, &probe_archive(), PROBE)
        .map_err(|_| "preflight")?;
    let text = out.stdout_text();
    let lines: Vec<&str> = text.lines().collect();
    let (mut arch, mut missing, mut tar_ok, mut df) = (String::new(), false, false, String::new());
    for (i, line) in lines.iter().enumerate() {
        let (key, value) = line.split_once('=').unwrap_or((line, ""));
        match key.trim() {
            "df" => {
                df = lines[i + 1..].join(" ");
                break;
            }
            "arch" if arch.is_empty() => arch = value.trim().to_owned(),
            "missing" => missing = true,
            "tar" => tar_ok = true,
            _ => {}
        }
    }
    if !arch.starts_with("arm") || missing || stage_failed || !tar_ok {
        return Err("preflight");
    }
    let mut need_kb = 0;
    for f in &bundle.files {
        let size = fs::metadata(&f.local).map_err(|_| "bundle")?.len();
        if hashes.get(&f.remote) != Some(&local_md5(&f.local)?) {
            need_kb += kb(size) + FLASH_SLACK_KB;
        }
    }
    for theme in &bundle.themes {
        let mut sizes = Vec::new();
        sum_sizes(theme, &mut sizes);
        need_kb += sizes.iter().map(|s| kb(*s)).sum::<u64>() + FLASH_SLACK_KB;
    }
    let cols: Vec<&str> = df.split_whitespace().collect();
    let avail = (cols.len() >= 10)
        .then(|| cols[cols.len() - 3].parse::<u64>().ok())
        .flatten()
        .ok_or("preflight")?;
    if avail < need_kb {
        return Err("preflight");
    }
    Ok(archives)
}

fn sum_sizes(dir: &Path, out: &mut Vec<u64>) {
    for entry in fs::read_dir(dir).into_iter().flatten().flatten() {
        let path = entry.path();
        match entry.file_type() {
            Ok(k) if k.is_dir() => sum_sizes(&path, out),
            Ok(k) if k.is_file() => out.push(entry.metadata().map(|m| m.len()).unwrap_or(0)),
            _ => {}
        }
    }
}

/// Uploads `file` beside the old one when its MD5 differs, moves it into place and checks it.
/// `Ok(false)` when unchanged.
fn upload_if_changed<R: Remote>(
    ssh: &mut R,
    file: &DeployFile,
    hashes: &HashMap<String, String>,
) -> Result<bool, &'static str> {
    let data = fs::read(&file.local).map_err(|_| "bundle")?;
    let local = md5_hex(&data);
    if hashes.get(&file.remote) == Some(&local) {
        return Ok(false);
    }
    let tmp = format!("{}.new", file.remote);
    let cmd = format!(
        "cat > {tmp} && chmod {perm} {tmp} && mv -f {tmp} {dst} && md5sum {dst}",
        perm = file.perm,
        dst = file.remote
    );
    let out = ssh.exec(&cmd, &data, COPY).map_err(|_| "deploy")?;
    let installed = out
        .stdout_text()
        .split_whitespace()
        .next()
        .map(str::to_ascii_lowercase)
        .unwrap_or_default();
    if !out.success() || installed != local {
        return Err("deploy");
    }
    Ok(true)
}

/// The full deploy: ready-to-go check, legacy migration, MD5-synced files, themes, rcS.local,
/// finalize, and a watchdog-aware restart. Returns whether the remote is rebooting.
pub fn deploy<R: Remote>(ssh: &mut R, bundle: &Bundle) -> Result<bool, &'static str> {
    let hashes = remote_hashes(ssh)?;
    let archives = preflight(ssh, bundle, &hashes)?;

    let _ = ssh.exec(SAVE_RCS, b"", RUN);
    let _ = ssh.exec(&format!("{MIGRATE_LEGACY_SH}; {MIGRATE_CODEX}"), b"", RUN);

    let mut failed = false;
    for file in &bundle.files {
        let name = file.local.file_name().and_then(|n| n.to_str()).unwrap_or("");
        if upload_if_changed(ssh, file, &hashes).is_err() {
            if TEXT_ASSETS.contains(&name) {
                // USB text support must be complete before remote_ui is replaced.
                return Err("deploy");
            }
            failed = true;
        }
        if name == "busybox" && !bundle.themes.is_empty() {
            let check = "/data/busybox tar -t 2>/dev/null | grep -q ready_to_go && echo ok";
            let ok = ssh
                .exec(check, &probe_archive(), RUN)
                .is_ok_and(|o| o.stdout_text().trim() == "ok");
            if !ok {
                return Err("deploy");
            }
        }
    }

    for (name, archive) in &archives {
        let d = format!("/data/themes/{name}");
        let tmp = format!("/data/themes/.{name}.new");
        let cmd = format!(
            "mkdir -p /data/themes && rm -rf {tmp} && mkdir {tmp} && /data/busybox tar -xf - -C {tmp} && rm -rf {d} && mv {tmp} {d}"
        );
        if !ssh.exec(&cmd, archive, COPY).is_ok_and(|o| o.success()) {
            failed = true;
        }
    }

    let rcs = DeployFile {
        local: bundle.rcs_local.clone(),
        remote: "/etc/init.d/rcS.local".into(),
        perm: "755",
    };
    if upload_if_changed(ssh, &rcs, &hashes).is_err() {
        failed = true;
    }
    // A partial install is not restarted: the running remote_ui keeps feeding the watchdog.
    if failed {
        return Err("deploy");
    }

    let _ = ssh.exec("rm -f /data/remote_ui.static 2>/dev/null || true", b"", RUN);
    if !ssh.exec(POST, b"", RUN).is_ok_and(|o| o.success()) {
        return Err("deploy");
    }
    let _ = ssh.exec("touch /data/force_sync 2>/dev/null || true", b"", RUN);
    if !ssh
        .exec("rm -f /mnt/data/kernel6/ui-upgrade-pending && sync", b"", RUN)
        .is_ok_and(|o| o.success())
    {
        return Err("deploy");
    }
    let out = ssh.exec(RESTART, b"", RUN).map_err(|_| "deploy")?;
    let text = out.stdout_text();
    if text.contains("CRITICAL") {
        return Err("deploy");
    }
    if text.lines().any(|l| l.trim() == "REBOOTING") {
        Ok(true)
    } else if text.lines().any(|l| l.trim() == "RESTARTING") {
        Ok(false)
    } else {
        Err("deploy")
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::hub_ssh::{Output, SshError};
    use std::io::Write;
    use tempfile::TempDir;

    /// A minimal ARM ELF header followed by a marker.
    pub(crate) fn arm_elf(tag: &[u8]) -> Vec<u8> {
        let mut data = vec![0u8; 20];
        data[..4].copy_from_slice(b"\x7fELF");
        data[5] = 1;
        data[18] = 40;
        data.extend_from_slice(tag);
        data
    }

    pub(crate) fn make_bundle(dir: &Path) {
        fs::create_dir_all(dir.join("bin/themes/dark/icons")).unwrap();
        fs::write(dir.join("VERSION"), "4.0.2\n").unwrap();
        fs::write(dir.join("bin/platform"), "v4\n").unwrap();
        for name in ["busybox", "remote_ui", "remote_sync", "dropbear", "dropbearkey", "scp"] {
            fs::write(dir.join("bin").join(name), arm_elf(name.as_bytes())).unwrap();
        }
        for name in SCRIPT_FILES.iter().chain(["rcS.local"].iter()) {
            fs::write(dir.join(name), format!("#!/bin/sh\n# {name}\n")).unwrap();
        }
        fs::write(dir.join("bin/themes/dark/theme.json"), "{}").unwrap();
        fs::write(dir.join("bin/themes/dark/icons/a.png"), "png").unwrap();
    }

    pub(crate) fn pins_for(dir: &Path) -> String {
        let mut files = Vec::new();
        list_files(dir, dir, &mut files).unwrap();
        let map: BTreeMap<String, String> = files
            .into_iter()
            .map(|f| {
                let digest = hex(&Sha256::digest(fs::read(dir.join(&f)).unwrap()));
                (f, digest)
            })
            .collect();
        serde_json::to_string(&map).unwrap()
    }

    #[test]
    fn bundle_checks_pins_version_platform_and_arch() {
        let tmp = TempDir::new().unwrap();
        let dir = tmp.path();
        make_bundle(dir);
        let pins = pins_for(dir);
        let bundle = check_bundle(dir, "4.0.2", Some(&pins)).unwrap();
        // 4.0.2 bundles omit the text assets
        assert!(!bundle.files.iter().any(|f| f.remote.contains("remote_bidi_v1")));
        assert_eq!(bundle.files[0].remote, "/data/busybox");
        assert_eq!(check_bundle(dir, "4.0.3", Some(&pins)).err(), Some("bundle"));

        fs::write(dir.join("bin/extra"), "x").unwrap();
        assert_eq!(check_bundle(dir, "4.0.2", Some(&pins)).err(), Some("bundle"));
        fs::remove_file(dir.join("bin/extra")).unwrap();

        let original = fs::read(dir.join("bin/remote_ui")).unwrap();
        fs::write(dir.join("bin/remote_ui"), b"damaged").unwrap();
        assert_eq!(check_bundle(dir, "4.0.2", Some(&pins)).err(), Some("bundle"));
        fs::write(dir.join("bin/remote_ui"), &original).unwrap();

        let mut mips = arm_elf(b"x");
        mips[18] = 8;
        fs::write(dir.join("bin/remote_sync"), mips).unwrap();
        assert_eq!(check_bundle(dir, "4.0.2", None).err(), Some("bundle"));
    }

    #[test]
    fn theme_archive_is_ustar_with_stable_owner_and_modes() {
        let tmp = TempDir::new().unwrap();
        make_bundle(tmp.path());
        let data = create_theme_archive(&tmp.path().join("bin/themes/dark")).unwrap();
        let mut archive = tar::Archive::new(data.as_slice());
        let mut names = Vec::new();
        for entry in archive.entries().unwrap() {
            let entry = entry.unwrap();
            let h = entry.header();
            assert_eq!(h.uid().unwrap(), 0);
            let mode = h.mode().unwrap();
            if h.entry_type().is_dir() {
                assert_eq!(mode, 0o755);
            } else {
                assert_eq!(mode, 0o644);
            }
            names.push(entry.path().unwrap().to_string_lossy().into_owned());
        }
        assert_eq!(names, ["icons/", "icons/a.png", "theme.json"]);
    }

    /// A fake remote that answers the deploy's commands.
    #[derive(Default)]
    pub(crate) struct FakeRemote {
        pub commands: Vec<String>,
        pub uploads: HashMap<String, Vec<u8>>,
        pub df_free_kb: u64,
        pub restart_reply: &'static str,
    }

    impl Remote for FakeRemote {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Output, SshError> {
            self.commands.push(command.to_owned());
            let ok = |stdout: String| {
                Ok(Output {
                    status: Some(0),
                    stdout: stdout.into_bytes(),
                    stderr: Vec::new(),
                })
            };
            if command.starts_with("md5sum /data/remote_bidi_v1") {
                return ok(String::new());
            }
            if command.contains("echo arch=") {
                return ok(format!(
                    "arch=armv5tejl\ntar=ok\ndf=\nFilesystem 1K-blocks Used Available Use% Mounted on\nubi0 100000 1000 {} 1% /data\n",
                    self.df_free_kb
                ));
            }
            if let Some(rest) = command.strip_prefix("cat > ") {
                let path = rest.split_whitespace().next().unwrap().to_owned();
                let final_md5 = md5_hex(input);
                self.uploads.insert(path, input.to_vec());
                return ok(if command.contains("md5sum") {
                    format!("{final_md5}  x\n")
                } else {
                    String::new()
                });
            }
            if command.contains("tar -t") {
                return ok("ok\n".into());
            }
            if command.contains("WDT_HELD") {
                return ok(format!("{}\n", self.restart_reply));
            }
            ok(String::new())
        }

        fn exec_to(
            &mut self,
            _: &str,
            _: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "192.168.2.1"
        }
    }

    #[test]
    fn deploy_uploads_every_file_then_restarts() {
        let tmp = TempDir::new().unwrap();
        make_bundle(tmp.path());
        let bundle = check_bundle(tmp.path(), "4.0.2", None).unwrap();
        let mut ssh = FakeRemote {
            df_free_kb: 100_000,
            restart_reply: "RESTARTING",
            ..Default::default()
        };
        assert_eq!(deploy(&mut ssh, &bundle), Ok(false));
        assert!(ssh.uploads.contains_key("/data/remote_ui.new"));
        assert!(ssh.uploads.contains_key("/etc/init.d/rcS.local.new"));
        assert!(ssh.commands.iter().any(|c| c.contains("/data/themes/.dark.new")));
        // busybox goes first, after migration
        let first_upload = ssh.commands.iter().position(|c| c.starts_with("cat > /data/")).unwrap();
        assert!(ssh.commands[first_upload].starts_with("cat > /data/busybox.new"));
        assert!(ssh.commands.iter().any(|c| c.contains("ui-upgrade-pending")));

        let mut reboot = FakeRemote {
            df_free_kb: 100_000,
            restart_reply: "REBOOTING",
            ..Default::default()
        };
        assert_eq!(deploy(&mut reboot, &bundle), Ok(true));
    }

    #[test]
    fn deploy_stops_before_changes_without_room() {
        let tmp = TempDir::new().unwrap();
        make_bundle(tmp.path());
        let bundle = check_bundle(tmp.path(), "4.0.2", None).unwrap();
        let mut ssh = FakeRemote {
            df_free_kb: 1,
            restart_reply: "RESTARTING",
            ..Default::default()
        };
        assert_eq!(deploy(&mut ssh, &bundle), Err("preflight"));
        assert!(!ssh.uploads.keys().any(|k| k.starts_with("/data/remote")));
        assert!(!ssh.commands.iter().any(|c| c.contains("elite_ui:remote_ui")));
    }
}
