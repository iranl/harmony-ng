use super::{
    backup,
    package::{arm, digest},
    Package, Result, RELEASE,
};
use hng_core::remote::identity::parse_mfg_identity as identity;
use std::{io::Write, path::Path, time::Duration};

/// Every operation stays on the same owner-authenticated stream. The only
/// reconnection is read-only verification after a requested restart.
pub trait Connection {
    fn route(&self) -> Result<()>;
    fn host_key(&self) -> &str;
    fn free_bytes(&self) -> u64;
    fn command(&mut self, command: &str, input: &[u8], timeout: Duration) -> Result<Vec<u8>>;
    fn stream(&mut self, command: &str, output: &mut dyn Write) -> Result<()>;
}

#[derive(Clone, PartialEq, Eq)]
pub struct Checked {
    pub model: String,
    pub(crate) unit: String,
    pub(crate) ui: String,
    pub token: String,
}

impl Checked {
    pub fn unit_digest(&self) -> &str {
        &self.unit
    }
}

const READ: Duration = Duration::from_secs(25);
const TRANSFER: Duration = Duration::from_secs(300);
const MFG: &str = r#"for n in /sys/class/ubi/ubi*_*; do
    if [ "$(cat "$n/name" 2>/dev/null)" = mfg ]; then
        dd if="/dev/$(basename "$n")" bs=4096 count=11 2>/dev/null
        exit $?
    fi
done
d=$(awk '/"mfg"/ {sub(":","",$1); print $1; exit}' /proc/mtd)
[ -n "$d" ] && dd if="/dev/$d" bs=4096 count=11 2>/dev/null"#;
const CURRENT: &str = "test -f /data/remote_ui && test ! -L /data/remote_ui && dd if=/data/remote_ui bs=65536 count=33 2>/dev/null";
const PREFLIGHT: &str = r#"set -e
case "$(uname -m)" in arm*) ;; *) exit 1 ;; esac
[ -d /opt/luadraws ] && [ -x /data/remote_sync ] && [ -x /data/busybox ] || exit 1
[ ! -e /data/platform ] || [ "$(cat /data/platform)" = v4 ] || exit 1
[ ! -e /data/remote_ui.static ] && [ ! -e /mnt/data/kernel6/ui-upgrade-pending ] || exit 1
[ -d /etc/init.d ] && [ ! -L /etc/init.d/rcS.local ] && grep -q 'remote_' /etc/init.d/rcS.local || exit 1
[ ! -e /data/.hng-update ] && [ ! -L /data/.hng-update ] || exit 1
[ ! -L /data/themes ] && [ -d /data/themes ] || exit 1
/data/busybox pidof remote_ui >/dev/null
for cmd in tar sha256sum awk df mv mkdir cp rm sync ln chmod touch sleep true; do
    /data/busybox --list | grep -qx "$cmd" || exit 1
done
/data/busybox df -k /data | /data/busybox awk 'END {print $4}'"#;
const STAGE: &str = r#"umask 077
cd /data && /data/busybox mkdir -m 700 .hng-update || exit 1
trap 'cd /data && test ! -L .hng-update && test ! -e .hng-update/previous && /data/busybox rm -rf .hng-update' EXIT
cd /data/.hng-update && /data/busybox tar -xf - || exit 1
trap - EXIT"#;
const CHECK_STAGE: &str = "cd /data/.hng-update && /data/busybox sha256sum -c - >/dev/null";
const CHECK_INSTALLED: &str = "cd / && /data/busybox sha256sum -c - >/dev/null";
const CANCEL_STAGE: &str = "cd /data && test ! -L .hng-update && test ! -e .hng-update/previous && /data/busybox rm -rf .hng-update";
const ACTIVATE: &str = include_str!("activate.sh");
const RESTART: &str = r#"set -e
cd /data/.hng-update
[ -f committed ] && [ ! -L /data/.hng-update ] || exit 1
cd /data
/data/busybox rm -rf .hng-update
/data/busybox touch /data/force_sync
/data/busybox sync
echo verified
(trap '' HUP; /data/busybox sleep 2; /data/safe_reboot.sh) </dev/null >/dev/null 2>&1 &"#;
const RUNNING: &str = r#"set -e
set -- $(/data/busybox pidof remote_ui)
[ "$#" = 1 ]
/data/busybox sha256sum /proc/"$1"/exe /data/remote_ui /data/remote_sync"#;

pub(crate) fn numbers(s: &str) -> Option<[u32; 3]> {
    let mut values = s.split('.');
    let mut next = || {
        let d = values.next()?;
        if d.len() > 5 || !d.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        d.parse().ok()
    };
    let result = [next()?, next()?, next()?];
    values.next().is_none().then_some(result)
}

/// Remote UI carries HARMONY_REMOTE_VERSION as a NUL-terminated C string.
/// Refuse ambiguous versions, unrecognised images and other platforms.
pub(crate) fn image_version(bytes: &[u8]) -> Result<[u32; 3]> {
    if bytes.len() > 2_000_000 || !arm(bytes) {
        return Err("upgrade_only");
    }
    let mut result = None;
    for raw in bytes.split(|b| *b == 0) {
        if raw.len() < 5 || raw.len() > 40 || !raw[0].is_ascii_digit() {
            continue;
        }
        let Some(text) = std::str::from_utf8(raw).ok() else {
            continue;
        };
        let prefix = text.split(['-', '+']).next().unwrap_or("");
        let Some(number) = numbers(prefix) else {
            continue;
        };
        if number[0] < 4 {
            continue;
        }
        if prefix != text || result.is_some_and(|v| v != number) {
            return Err("version");
        }
        result = Some(number);
    }
    result.ok_or("version")
}

pub(crate) fn version(bytes: &[u8]) -> Result<[u32; 3]> {
    let found = image_version(bytes)?;
    if found > numbers(RELEASE).ok_or("bundle")? {
        return Err("newer");
    }
    Ok(found)
}

fn identify(link: &mut impl Connection) -> Result<(String, String)> {
    link.route()?;
    identity(&link.command(MFG, &[], READ).map_err(|_| "identity")?)
}

fn current(link: &mut impl Connection) -> Result<Checked> {
    let (model, unit) = identify(link)?;
    let image = link
        .command(CURRENT, &[], READ)
        .map_err(|_| "upgrade_only")?;
    version(&image)?;
    let ui = digest(&image);
    let token = digest(format!("{}:{model}:{unit}:{ui}", link.host_key()).as_bytes());
    Ok(Checked {
        model,
        unit,
        ui,
        token,
    })
}

pub fn inspect(link: &mut impl Connection, release: &Package) -> Result<Checked> {
    let checked = current(link)?;
    if link.free_bytes() < 512 * 1024 * 1024 {
        return Err("space");
    }
    let response = link
        .command(PREFLIGHT, &[], READ)
        .map_err(|_| "preflight")?;
    let kb = std::str::from_utf8(&response)
        .ok()
        .and_then(|v| v.trim().parse::<usize>().ok())
        .ok_or("preflight")?;
    if kb < release.archive.len().div_ceil(1024) + 1536 {
        return Err("remote_space");
    }
    Ok(checked)
}

/// This operation is also the recovery path after a restart acknowledgement
/// goes missing. A recheck never stages files, reboots or replays an install.
pub fn already_installed(
    link: &mut impl Connection,
    release: &Package,
    checked: &Checked,
) -> Result<bool> {
    if checked.ui != release.ui {
        return Ok(false);
    }
    match link.command(CHECK_INSTALLED, release.installed.as_bytes(), TRANSFER) {
        Ok(_) => verify(link, release, checked).map(|()| true),
        // A working UI with out-of-date companion files can still be repaired
        // after a separate user confirmation and a fresh verified backup.
        Err("preflight") => Ok(false),
        Err(reason) => Err(reason),
    }
}

/// The caller supplies the token returned by a separate check after explicit
/// confirmation. Re-check after backup and immediately before changing files.
pub fn install(
    link: &mut impl Connection,
    release: &Package,
    expected: &str,
    root: &Path,
) -> Result<Checked> {
    if expected.len() != 64 || !expected.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("request");
    }
    let reviewed = inspect(link, release)?;
    if reviewed.token != expected {
        return Err("changed");
    }
    backup::save(link, &reviewed, root)?;
    if inspect(link, release)? != reviewed {
        return Err("changed");
    }
    // The directory is created exclusively. On a lost acknowledgement never
    // delete a directory whose ownership or commit state is uncertain.
    link.command(STAGE, &release.archive, TRANSFER)
        .map_err(|_| "staging")?;
    let check = link
        .command(CHECK_STAGE, release.staged.as_bytes(), TRANSFER)
        .map_err(|_| "staging")
        .and_then(|_| current(link))
        .and_then(|now| {
            if now == reviewed {
                Ok(())
            } else {
                Err("changed")
            }
        });
    if let Err(error) = check {
        if identify(link).is_ok_and(|(_, id)| id == reviewed.unit) {
            let _ = link.command(CANCEL_STAGE, &[], READ);
        }
        return Err(error);
    }
    link.command(ACTIVATE, release.installed.as_bytes(), TRANSFER)
        .map_err(|_| "deploy")?;
    link.command(CHECK_INSTALLED, release.installed.as_bytes(), TRANSFER)
        .map_err(|_| "deploy")?;
    if identify(link)? != (reviewed.model.clone(), reviewed.unit.clone()) {
        return Err("changed");
    }
    let reply = link
        .command(RESTART, &[], READ)
        .map_err(|_| "unconfirmed")?;
    if reply != b"verified\n" {
        return Err("unconfirmed");
    }
    Ok(reviewed)
}

/// Check the *running* image as well as both files. A cable loss after commit
/// must not cause a second install request.
pub fn verify(link: &mut impl Connection, release: &Package, expected: &Checked) -> Result<()> {
    if identify(link)? != (expected.model.clone(), expected.unit.clone()) {
        return Err("changed");
    }
    let result = link
        .command(RUNNING, &[], READ)
        .map_err(|_| "unconfirmed")?;
    let text = std::str::from_utf8(&result).map_err(|_| "unconfirmed")?;
    let mut rows = text.lines();
    let process = rows.next().and_then(|line| line.split_once("  "));
    if process.is_some_and(|(hash, name)| {
        hash == release.ui
            && name
                .strip_prefix("/proc/")
                .and_then(|s| s.strip_suffix("/exe"))
                .is_some_and(|s| s.parse::<u32>().is_ok_and(|pid| pid > 0))
    }) && rows.next() == Some(format!("{}  /data/remote_ui", release.ui).as_str())
        && rows.next() == Some(format!("{}  /data/remote_sync", release.sync).as_str())
        && rows.next().is_none()
    {
        Ok(())
    } else {
        Err("unconfirmed")
    }
}

#[cfg(test)]
mod tests;
