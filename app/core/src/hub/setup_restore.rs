//! Puts a Hub's setup back from one of its rolling setup backups (`hub_backup_<mac>_<date>.tar`,
//! [`crate::hub::config_backup`]), over SSH, on a Hub that runs Harmony-NG.
//!
//! No Python tool does this (the Hub's web UI imports its own JSON bundle instead): it is new in
//! the app. The archive holds all of `/data/harmony`, Harmony-NG's programs too; only the setup is
//! put back, the files the Hub's own bundle export covers (`payload/source/http_api_backup.c`)
//! and what goes with them:
//!
//! - `config/` (devices, activities, settings, the web UI's users) and `config_version` (an older
//!   setup is migrated at hub_daemon's start only when its version says so);
//! - the remote maps and slot table, the Bluetooth keys, host profiles and remote map, MQTT, the
//!   web UI's sign-in and remote layouts, the Hub's id, custom icons and the plugins' data;
//! - with [`Request::network`] only: the Ethernet settings and `/etc/wpa_supplicant.conf` (a Wi-Fi
//!   that is not there any more would take the Hub off the network).
//!
//! Never put back: the programs, scripts and web UI (the deploy's), the plugins themselves (a
//! backup's older version would replace a newer one), and `/etc/passwd` and `/etc/dropbear` (who
//! can log in over SSH). Files the backup does not have are left as they are: nothing is deleted.
//!
//! The steps: the archive is checked here (whole, a setup backup, of this Hub unless
//! [`Request::other_hub`]); the Hub's current setup is backed up first (that backup undoes the
//! restore); the setup files go to `/tmp` as one archive, checked with MD5; Harmony-NG stops, the
//! files are extracted over `/data/harmony`, and Harmony-NG starts again (also when the extraction
//! failed: a stopped Hub is never left behind).

use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use md5::{Digest, Md5};
use serde::Serialize;
use thiserror::Error;

use crate::hub::config_backup::{self, ConfigBackup, ConfigBackupError};
use crate::hub::deploy::{RESTART, STOP};
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

const QUICK: Duration = Duration::from_secs(30);
const RUN: Duration = Duration::from_secs(300);
const SERVICES_WAIT: Duration = Duration::from_secs(60);
const STAGED: &str = "/tmp/hng-setup-restore.tar";

/// The setup under `data/harmony/`: a name ending in `/` is a folder and all under it.
pub const SETUP: [&str; 22] = [
    "config/",
    "config_version",
    "mqtt.json",
    "bt-devices.json",
    "bt_remote_map.json",
    "btstack_keys.tlv",
    "btstack_keys.bin",
    "remote_slot1_map.json",
    "remote_slot2_map.json",
    "remote_slot3_map.json",
    "remote_slot4_map.json",
    "remote_slot5_map.json",
    "remote_slot6_map.json",
    "remote_slot1_version.json",
    "remote_slot2_version.json",
    "rf_slot_map.txt",
    "web_remote_layouts.json",
    "webui_auth.conf",
    "hub_id",
    "custom_icons/",
    "plugin-data/",
    "bt_host_profiles/",
];
/// Put back with [`Request::network`] only (paths in the archive).
pub const NETWORK: [&str; 2] = ["data/harmony/ethernet.conf", "etc/wpa_supplicant.conf"];

/// What to restore.
#[derive(Debug, Clone)]
pub struct Request {
    /// The rolling backup to put back.
    pub backup: PathBuf,
    /// Where the backup of the current setup goes first (the backups folder).
    pub dir: PathBuf,
    /// The stock BusyBox to stage for that backup when the Hub's tar does not work.
    pub busybox: Option<PathBuf>,
    /// Also the Ethernet and Wi-Fi settings.
    pub network: bool,
    /// Allow a backup of another Hub (its id, remotes and Bluetooth keys come too).
    pub other_hub: bool,
}

/// Where the restore is, for a progress display.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    Checking,
    BackingUp,
    Sending,
    Restoring,
    Starting,
}

/// The setup put back.
#[derive(Debug, Clone, Serialize)]
pub struct Restored {
    pub host: String,
    pub backup: PathBuf,
    /// The files put back (paths on the Hub).
    pub files: Vec<String>,
    /// The backup of the setup the Hub had before: restore it to undo this.
    pub before: PathBuf,
    /// The services' PIDs once running again.
    pub pids: String,
}

impl Output for Restored {
    fn render_text(&self) -> String {
        format!(
            "{} files of the setup in {} put back on {}; Harmony-NG runs again (PIDs {}).\n\
             The setup the Hub had before is in {}: restore that one to undo this.\n",
            self.files.len(),
            name(&self.backup),
            self.host,
            self.pids,
            self.before.display()
        )
    }
}

/// Why the restore stopped. Each says what was changed.
#[derive(Debug, Error)]
pub enum RestoreError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    #[error("{} is {reason}. Nothing was changed", path.display())]
    NotASetupBackup { path: PathBuf, reason: String },

    #[error(
        "{} is a backup of the Hub {backup_tag}, this one is {hub_tag}: its id, remotes and \
         Bluetooth keys would come along. Nothing was changed (allow it with --other-hub)",
        path.display()
    )]
    OtherHub {
        path: PathBuf,
        backup_tag: String,
        hub_tag: String,
    },

    #[error("{host} does not run Harmony-NG (no /data/harmony/init.sh): install it first. Nothing was changed")]
    NoHarmonyNg { host: String },

    #[error("the backup of the current setup failed, so nothing was changed: {0}")]
    BackupFirst(#[from] ConfigBackupError),

    #[error("/data has {free} KB free, the setup needs {need} KB. Nothing was changed")]
    Room { free: i64, need: i64 },

    #[error("the setup archive did not arrive whole on the Hub. Nothing was changed")]
    NotSent,

    #[error(
        "the extraction failed ({detail}): some setup files may be the backup's and others the \
         Hub's. Harmony-NG was started again{}. Restore {} to go back to the setup before",
        if *running { "" } else { ", but it did not come back within a minute" },
        before.display()
    )]
    Extract {
        detail: String,
        before: PathBuf,
        running: bool,
    },

    #[error(
        "the setup was put back, but Harmony-NG did not run again within a minute{}. Restart the \
         Hub; the setup before is in {}",
        if *unreachable { " (the Hub no longer answers SSH)" } else { "" },
        before.display()
    )]
    NotBack { before: PathBuf, unreachable: bool },
}

impl RestoreError {
    /// Whether the Hub was changed before the stop.
    pub fn hub_changed(&self) -> bool {
        matches!(self, Self::Extract { .. } | Self::NotBack { .. })
    }
}

/// The Hub id part of a rolling backup's name (`hub_backup_<tag>_<date>_<time>.tar`).
pub fn backup_tag(path: &Path) -> Option<String> {
    let stem = path.file_name()?.to_str()?.strip_suffix(".tar")?;
    let rest = stem.strip_prefix("hub_backup_")?;
    // the date and time are the last two parts; the tag (a MAC or an address) has no '_'
    let mut parts = rest.rsplitn(3, '_');
    let (time, date, tag) = (parts.next()?, parts.next()?, parts.next()?);
    let digits = |s: &str, n: usize| s.len() == n && s.bytes().all(|b| b.is_ascii_digit());
    (digits(date, 8) && digits(time, 6) && !tag.is_empty()).then(|| tag.to_owned())
}

/// The rolling backups in `dir`, newest first; only those of `tag` when given. Only whole
/// archives (a `.part` is never named `.tar`).
pub fn setup_backups(dir: &Path, tag: Option<&str>) -> Vec<PathBuf> {
    let Ok(entries) = fs::read_dir(dir) else {
        return Vec::new();
    };
    let mut found: Vec<(String, PathBuf)> = entries
        .filter_map(Result::ok)
        .map(|e| e.path())
        .filter_map(|p| {
            let t = backup_tag(&p)?;
            if tag.is_some_and(|want| want != t) {
                return None;
            }
            // the UTC date and time of the name, `<date><time>`, sort as the time
            let stem = name(&p);
            let mut parts = stem.trim_end_matches(".tar").rsplitn(3, '_');
            let (time, date) = (parts.next()?, parts.next()?);
            Some((format!("{date}{time}"), p))
        })
        .collect();
    found.sort_by(|a, b| b.0.cmp(&a.0));
    found.into_iter().map(|(_, p)| p).collect()
}

/// Whether an archive path is part of the setup to put back.
fn is_setup(path: &str, network: bool) -> bool {
    let path = path.trim_start_matches("./").trim_start_matches('/');
    if network && NETWORK.contains(&path.trim_end_matches('/')) {
        return true;
    }
    let Some(rest) = path.strip_prefix("data/harmony/") else {
        return false;
    };
    SETUP.iter().any(|s| match s.strip_suffix('/') {
        Some(dir) => rest == dir || rest == *s || rest.starts_with(s),
        None => rest == *s,
    })
}

/// The setup entries of the backup as a new archive, and their paths on the Hub; an error when it
/// is not a whole setup backup.
pub fn setup_archive(path: &Path, network: bool) -> Result<(Vec<u8>, Vec<String>), RestoreError> {
    let not = |reason: &str| RestoreError::NotASetupBackup {
        path: path.to_owned(),
        reason: reason.to_owned(),
    };
    if !config_backup::tar_is_complete(path) {
        return Err(not("not a whole tar archive (cut short, or not a tar)"));
    }
    let file = fs::File::open(path).map_err(|error| RestoreError::Local {
        path: path.to_owned(),
        error,
    })?;
    let read = |error: std::io::Error| RestoreError::Local {
        path: path.to_owned(),
        error,
    };
    let mut archive = tar::Archive::new(file);
    let mut builder = tar::Builder::new(Vec::new());
    let mut files = Vec::new();
    let mut has_config = false;
    for entry in archive.entries().map_err(read)? {
        let mut entry = entry.map_err(read)?;
        let name = entry.path().map_err(read)?.to_string_lossy().into_owned();
        let clean = name.trim_start_matches("./").trim_start_matches('/');
        has_config |= clean.starts_with("data/harmony/config/");
        if !is_setup(clean, network) {
            continue;
        }
        let mut header = entry.header().clone();
        let mut data = Vec::new();
        entry.read_to_end(&mut data).map_err(read)?;
        let kind = header.entry_type();
        if kind.is_file() || kind.is_dir() || kind.is_symlink() {
            if kind.is_file() {
                files.push(format!("/{clean}"));
            }
            if kind.is_symlink() {
                let target = entry.link_name().map_err(read)?.unwrap_or_default();
                builder
                    .append_link(&mut header, clean, target)
                    .map_err(read)?;
            } else {
                builder
                    .append_data(&mut header, clean, data.as_slice())
                    .map_err(read)?;
            }
        }
    }
    if !has_config {
        return Err(not(
            "no setup backup (it holds no /data/harmony/config: a stock backup is put back with \
             restore-stock)",
        ));
    }
    let bytes = builder.into_inner().map_err(read)?;
    Ok((bytes, files))
}

/// Puts the setup in `request.backup` back on the Hub; `progress` gets each stage.
pub fn restore(
    remote: &mut dyn Remote,
    request: &Request,
    sleep: &mut dyn FnMut(Duration),
    progress: &mut dyn FnMut(Stage),
) -> Result<Restored, RestoreError> {
    progress(Stage::Checking);
    let (archive, files) = setup_archive(&request.backup, request.network)?;
    let host = remote.host().to_owned();
    if !remote
        .exec("test -x /data/harmony/init.sh", b"", QUICK)?
        .success()
    {
        return Err(RestoreError::NoHarmonyNg { host });
    }
    let hub_tag = config_backup::hub_tag(remote).map_err(|e| match e {
        ConfigBackupError::Ssh(e) => RestoreError::Ssh(e),
        other => RestoreError::BackupFirst(other),
    })?;
    let backup_tag = backup_tag(&request.backup).unwrap_or_else(|| "unknown".to_owned());
    if backup_tag != hub_tag && !request.other_hub {
        return Err(RestoreError::OtherHub {
            path: request.backup.clone(),
            backup_tag,
            hub_tag,
        });
    }
    let need = (archive.len() as u64).div_ceil(1024) as i64;
    let free = remote.exec(
        "df -k /data 2>/dev/null | awk 'NR == 2 { print $4 }'",
        b"",
        QUICK,
    )?;
    let free = free.stdout_text().trim().parse::<i64>().unwrap_or(-1);
    // the files replaced free their room as they go; most of a setup is replaced, not added
    if free >= 0 && free < need / 2 {
        return Err(RestoreError::Room { free, need });
    }

    progress(Stage::BackingUp);
    let before = config_backup::back_up(
        remote,
        &config_backup::Request {
            dir: request.dir.clone(),
            busybox: request.busybox.clone(),
        },
        &mut |_| {},
    )?;
    let ConfigBackup {
        rolling: before, ..
    } = before;

    progress(Stage::Sending);
    let md5 = hex(&Md5::digest(&archive));
    let sent = remote.exec(&format!("cat > {STAGED} && md5sum {STAGED}"), &archive, RUN)?;
    if !sent.success() || sent.stdout_text().split_whitespace().next() != Some(md5.as_str()) {
        let _ = remote.exec(&format!("rm -f {STAGED}"), b"", QUICK);
        return Err(RestoreError::NotSent);
    }

    progress(Stage::Restoring);
    let old = pids(remote);
    remote.exec(STOP, b"", RUN)?;
    let tar = "if [ -x /cache/bin/busybox ]; then t='/cache/bin/busybox tar'; else t=tar; fi";
    let extracted = remote.exec(
        &format!("{tar}; cd / && $t -xf {STAGED}; s=$?; rm -f {STAGED}; sync; exit $s"),
        b"",
        RUN,
    );

    progress(Stage::Starting);
    let _ = remote.exec(RESTART, b"", RUN);
    let (running, unreachable) = wait_for_services(remote, &old, sleep);
    let failed = match &extracted {
        Ok(out) if out.success() => None,
        Ok(out) => Some(match out.stderr_text() {
            e if e.is_empty() => format!("tar exit status {:?}", out.status),
            e => e,
        }),
        Err(e) => Some(e.to_string()),
    };
    if let Some(detail) = failed {
        return Err(RestoreError::Extract {
            detail,
            before,
            running: running.is_some(),
        });
    }
    let Some(pids) = running else {
        return Err(RestoreError::NotBack {
            before,
            unreachable,
        });
    };
    Ok(Restored {
        host,
        backup: request.backup.clone(),
        files,
        before,
        pids,
    })
}

fn pids(remote: &mut dyn Remote) -> Vec<String> {
    remote
        .exec("pidof hub_daemon 2>/dev/null || true", b"", QUICK)
        .map(|o| {
            o.stdout_text()
                .split_whitespace()
                .map(str::to_owned)
                .collect()
        })
        .unwrap_or_default()
}

/// The services' PIDs once hub_daemon runs as a new process, or `None` after a minute, with
/// whether the last checks found no SSH connection (as the deploy waits).
fn wait_for_services(
    remote: &mut dyn Remote,
    old: &[String],
    sleep: &mut dyn FnMut(Duration),
) -> (Option<String>, bool) {
    let mut elapsed = Duration::from_secs(3);
    sleep(elapsed);
    let mut failed = 0;
    loop {
        let started = Instant::now();
        match remote.exec("pidof hub_daemon 2>/dev/null || true", b"", RUN) {
            Ok(out) if out.success() => {
                failed = 0;
                if out
                    .stdout_text()
                    .split_whitespace()
                    .any(|p| !old.iter().any(|o| o == p))
                {
                    let all = remote
                        .exec(
                            "pidof hub_daemon hub_rf hub_btstack 2>/dev/null || true",
                            b"",
                            QUICK,
                        )
                        .map(|o| o.stdout_text())
                        .unwrap_or_default();
                    let mut pids: Vec<&str> = all.split_whitespace().collect();
                    pids.sort_by_key(|p| p.parse::<u64>().unwrap_or(u64::MAX));
                    return (Some(pids.join(" ")), false);
                }
            }
            Ok(_) => failed = 0,
            Err(_) => failed += 1,
        }
        elapsed += started.elapsed();
        if elapsed + Duration::from_secs(2) >= SERVICES_WAIT {
            return (None, failed >= 2);
        }
        sleep(Duration::from_secs(2));
        elapsed += Duration::from_secs(2);
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn name(path: &Path) -> String {
    path.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::io::Write;

    fn archive(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut builder = tar::Builder::new(Vec::new());
        for (name, data) in files {
            let mut header = tar::Header::new_gnu();
            header.set_size(data.len() as u64);
            header.set_mode(0o644);
            header.set_cksum();
            builder.append_data(&mut header, name, *data).unwrap();
        }
        builder.into_inner().unwrap()
    }

    fn ok(out: &str) -> Answer {
        Answer {
            status: Some(0),
            stdout: out.as_bytes().to_vec(),
            stderr: Vec::new(),
        }
    }

    /// A Harmony-NG Hub: its answers by command, and what it was sent.
    struct Hub {
        harmony_ng: bool,
        free_kb: &'static str,
        tar_fails: bool,
        daemon: Vec<&'static str>,
        sent: Vec<u8>,
        corrupt: bool,
        log: Vec<String>,
    }

    impl Remote for Hub {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            self.log.push(command.to_owned());
            Ok(match command {
                "test -x /data/harmony/init.sh" => Answer {
                    status: Some(u32::from(!self.harmony_ng)),
                    ..Answer::default()
                },
                "uname -m" => ok("mips\n"),
                c if c.starts_with("cat /sys/class/net/ath0") => ok("00:11:22:aa:bb:cc\n"),
                c if c.starts_with("df -k /data") => ok(self.free_kb),
                c if c.starts_with("cat > /tmp/hng-setup-restore.tar") => {
                    self.sent = input.to_vec();
                    let mut sum = hex(&Md5::digest(input));
                    if self.corrupt {
                        sum = "0".repeat(32);
                    }
                    ok(&format!("{sum}  {STAGED}\n"))
                }
                c if c.contains("-xf /tmp/hng-setup-restore.tar") => Answer {
                    status: Some(u32::from(self.tar_fails)),
                    stdout: Vec::new(),
                    stderr: if self.tar_fails {
                        b"tar: write error: No space left on device".to_vec()
                    } else {
                        Vec::new()
                    },
                },
                "pidof hub_daemon 2>/dev/null || true" => {
                    let pid = if self.daemon.len() > 1 {
                        self.daemon.remove(0)
                    } else {
                        self.daemon[0]
                    };
                    ok(&format!("{pid}\n"))
                }
                c if c.starts_with("pidof hub_daemon hub_rf") => ok("812 790 801\n"),
                _ => ok(""),
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            out: &mut dyn Write,
            _: Duration,
            progress: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            self.log.push(command.to_owned());
            let tar = archive(&[("data/harmony/config/devices.json", b"[]")]);
            out.write_all(&tar).unwrap();
            progress(tar.len() as u64);
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    fn hub() -> Hub {
        Hub {
            harmony_ng: true,
            free_kb: "1600\n",
            tar_fails: false,
            daemon: vec!["700", "700", "812"],
            sent: Vec::new(),
            corrupt: false,
            log: Vec::new(),
        }
    }

    fn folder(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("hng-setuprs-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    /// A rolling backup of the Hub 001122aabbcc in `dir`, with programs and setup.
    fn backup(dir: &Path, tag: &str) -> PathBuf {
        let path = dir.join(format!("hub_backup_{tag}_20261210_200831.tar"));
        let tar = archive(&[
            ("data/harmony/VERSION", b"4.0.0\n"),
            ("data/harmony/bin/hub_daemon", b"\x7fELF"),
            ("data/harmony/init.sh", b"#!/bin/sh\n"),
            ("data/harmony/config/devices.json", b"[{\"name\":\"TV\"}]"),
            ("data/harmony/config/activities.json", b"[]"),
            ("data/harmony/config_version", b"7\n"),
            ("data/harmony/remote_slot1_map.json", b"{}"),
            ("data/harmony/btstack_keys.tlv", b"keys"),
            ("data/harmony/plugin-data/harmony-matter/state", b"s"),
            (
                "data/harmony/plugins/harmony-matter/bin/run",
                b"#!/bin/sh\n",
            ),
            ("data/harmony/ethernet.conf", b"dhcp\n"),
            ("data/harmony/configx.json", b"not setup"),
            ("etc/wpa_supplicant.conf", b"network={}\n"),
            ("etc/passwd", b"root:x:0:0::/root:/bin/sh\n"),
        ]);
        fs::write(&path, tar).unwrap();
        path
    }

    fn request(dir: &Path, backup: PathBuf) -> Request {
        Request {
            backup,
            dir: dir.join("backups"),
            busybox: None,
            network: false,
            other_hub: false,
        }
    }

    fn names(tar: &[u8]) -> Vec<String> {
        tar::Archive::new(tar)
            .entries()
            .unwrap()
            .map(|e| e.unwrap().path().unwrap().to_string_lossy().into_owned())
            .collect()
    }

    #[test]
    fn only_the_setup_is_put_back() {
        let dir = folder("setup");
        let mut hub = hub();
        let req = request(&dir, backup(&dir, "001122aabbcc"));
        let mut stages = Vec::new();
        let done = restore(&mut hub, &req, &mut |_| {}, &mut |s| stages.push(s)).unwrap();
        assert_eq!(
            names(&hub.sent),
            [
                "data/harmony/config/devices.json",
                "data/harmony/config/activities.json",
                "data/harmony/config_version",
                "data/harmony/remote_slot1_map.json",
                "data/harmony/btstack_keys.tlv",
                "data/harmony/plugin-data/harmony-matter/state",
            ]
        );
        assert_eq!(done.files.len(), 6);
        assert_eq!(done.pids, "790 801 812");
        assert!(done.before.is_file(), "the setup before was backed up");
        assert_eq!(
            stages,
            [
                Stage::Checking,
                Stage::BackingUp,
                Stage::Sending,
                Stage::Restoring,
                Stage::Starting
            ]
        );
        // stopped, extracted, started: in that order, after the backup
        let at = |p: &str| hub.log.iter().position(|c| c.starts_with(p)).unwrap();
        assert!(at("cat > /tmp/hng-setup-restore") < at("touch /tmp/harmony_stop"));
        assert!(at("touch /tmp/harmony_stop") < at("if [ -x /cache/bin/busybox ]; then t="));
        assert!(at("if [ -x /cache/bin/busybox ]; then t=") < at("for f in /data/harmony/bin/*"));
    }

    #[test]
    fn the_network_only_when_asked() {
        let dir = folder("network");
        let mut hub = hub();
        let mut req = request(&dir, backup(&dir, "001122aabbcc"));
        req.network = true;
        restore(&mut hub, &req, &mut |_| {}, &mut |_| {}).unwrap();
        let sent = names(&hub.sent);
        assert!(sent.contains(&"data/harmony/ethernet.conf".to_owned()));
        assert!(sent.contains(&"etc/wpa_supplicant.conf".to_owned()));
        assert!(!sent.contains(&"etc/passwd".to_owned()));
    }

    #[test]
    fn another_hubs_backup_is_refused_before_anything() {
        let dir = folder("other");
        let mut hub = hub();
        let req = request(&dir, backup(&dir, "665544332211"));
        let err = restore(&mut hub, &req, &mut |_| {}, &mut |_| {}).unwrap_err();
        assert!(matches!(err, RestoreError::OtherHub { .. }), "{err}");
        assert!(!err.hub_changed());
        assert!(hub.sent.is_empty());
        assert!(!hub.log.iter().any(|c| c.contains("harmony_stop")));
        let mut req = req;
        req.other_hub = true;
        restore(&mut hub, &req, &mut |_| {}, &mut |_| {}).unwrap();
    }

    #[test]
    fn refusals_change_nothing() {
        let dir = folder("refuse");
        // a stock backup
        let golden = dir.join("hub_backup_001122aabbcc_20261210_200831.tar");
        fs::write(
            &golden,
            archive(&[("data/resources/DeviceList.json", b"{}")]),
        )
        .unwrap();
        let mut hub = hub();
        let err = restore(&mut hub, &request(&dir, golden), &mut |_| {}, &mut |_| {});
        assert!(matches!(err, Err(RestoreError::NotASetupBackup { .. })));
        assert!(hub.log.is_empty(), "the Hub was not even asked");
        // cut short
        let cut = dir.join("hub_backup_001122aabbcc_20261210_200832.tar");
        let whole = fs::read(backup(&dir, "001122aabbcc")).unwrap();
        fs::write(&cut, &whole[..whole.len() - 1024]).unwrap();
        let err = restore(&mut hub, &request(&dir, cut), &mut |_| {}, &mut |_| {});
        assert!(matches!(err, Err(RestoreError::NotASetupBackup { .. })));
        // no Harmony-NG
        let mut stock = hub;
        stock.harmony_ng = false;
        let req = request(&dir, backup(&dir, "001122aabbcc"));
        let err = restore(&mut stock, &req, &mut |_| {}, &mut |_| {});
        assert!(matches!(err, Err(RestoreError::NoHarmonyNg { .. })));
        // no room
        let mut full = super::tests::hub();
        full.free_kb = "1\n";
        let err = restore(&mut full, &req, &mut |_| {}, &mut |_| {});
        assert!(matches!(err, Err(RestoreError::Room { .. })));
        // a copy that did not arrive whole: nothing stopped
        let mut bad = super::tests::hub();
        bad.corrupt = true;
        let err = restore(&mut bad, &req, &mut |_| {}, &mut |_| {});
        assert!(matches!(err, Err(RestoreError::NotSent)));
        assert!(!bad.log.iter().any(|c| c.contains("harmony_stop")));
    }

    #[test]
    fn a_failed_extraction_still_starts_harmony_ng() {
        let dir = folder("extract");
        let mut hub = hub();
        hub.tar_fails = true;
        let req = request(&dir, backup(&dir, "001122aabbcc"));
        let err = restore(&mut hub, &req, &mut |_| {}, &mut |_| {}).unwrap_err();
        let RestoreError::Extract {
            ref detail,
            running,
            ..
        } = err
        else {
            panic!("{err}");
        };
        assert!(detail.contains("No space left"));
        assert!(running);
        assert!(err.hub_changed());
        assert!(hub
            .log
            .iter()
            .any(|c| c.starts_with("for f in /data/harmony/bin/*")));
    }

    #[test]
    fn services_that_do_not_come_back() {
        let dir = folder("notback");
        let mut hub = hub();
        hub.daemon = vec!["700"];
        let req = request(&dir, backup(&dir, "001122aabbcc"));
        let err = restore(&mut hub, &req, &mut |_| {}, &mut |_| {}).unwrap_err();
        assert!(
            matches!(
                err,
                RestoreError::NotBack {
                    unreachable: false,
                    ..
                }
            ),
            "{err}"
        );
    }

    #[test]
    fn backups_by_hub_newest_first() {
        let dir = folder("list");
        for n in [
            "hub_backup_001122aabbcc_20261210_200831.tar",
            "hub_backup_001122aabbcc_20261211_085417.tar",
            "hub_backup_665544332211_20261212_000000.tar",
            "hub_backup_001122aabbcc_20261211_085418.tar.part",
            "golden_hub_backup_001122aabbcc.tar",
            "hub_backup_10.0.0.9_20261201_101010.tar",
        ] {
            fs::write(dir.join(n), b"").unwrap();
        }
        let mine: Vec<String> = setup_backups(&dir, Some("001122aabbcc"))
            .iter()
            .map(|p| name(p))
            .collect();
        assert_eq!(
            mine,
            [
                "hub_backup_001122aabbcc_20261211_085417.tar",
                "hub_backup_001122aabbcc_20261210_200831.tar"
            ]
        );
        assert_eq!(setup_backups(&dir, None).len(), 4);
        assert_eq!(
            backup_tag(Path::new("hub_backup_10.0.0.9_20261201_101010.tar")).as_deref(),
            Some("10.0.0.9")
        );
        assert_eq!(backup_tag(Path::new("hub_backup_x.tar")), None);
    }
}
