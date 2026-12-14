//! The backup of a Hub's setup before a deploy: port of `tools/backup_hub.py`, command for
//! command (its transcript is part of the deploy's, `tests/fixtures/deploy_hub_transcript.py`).
//!
//! Two kinds of tar archive in the backup folder, named after the Hub's Wi-Fi MAC (its id; the
//! address when it cannot be read), so several Hubs can share one folder:
//!
//! - `golden_hub_backup_<mac>.tar`: the first backup taken while the stock Logitech files are in
//!   `/data/resources`, never replaced. A `golden_hub_backup.tar` from before backups were named
//!   per Hub (the stock backup's, [`crate::hub::backup::GOLDEN`]) is kept and stands for it.
//! - `hub_backup_<mac>_<date>.tar`: one per run, of Harmony-NG's setup and the system files it
//!   changes. The newest [`KEEP_RECENT`] are kept, and the newest of each of the [`KEEP_WEEKS`]
//!   calendar weeks before them.
//!
//! Each archive is written as `.part` and named only when the tar is whole: every entry reads, and
//! the end-of-archive blocks are there (a stream cut on a block boundary reads as a shorter valid
//! archive otherwise). Differences from the Python tool: the date in the names is UTC, and so are
//! the weeks of the rotation.

use std::fs;
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::Serialize;
use thiserror::Error;

use crate::hub::backup::timestamp;
use crate::hub_ssh::{Remote, SshError};

/// What the golden backup holds: the stock state's files.
pub const GOLDEN_PATHS: &str =
    "/data/resources /etc/passwd /etc/network /etc/TZ /etc/wpa_supplicant.conf /etc/dropbear";
/// What each rolling backup holds.
pub const ROLLING_PATHS: &str = "/data/harmony /data/resources /data/stock_backup /etc/passwd \
                                 /etc/network /etc/TZ /etc/wpa_supplicant.conf /etc/dropbear";
/// Every entry under `/data/resources` but directories, as `<size> <md5> <path>` (`0 link <path>`
/// for a link), `LINK` when the folder itself is one. The stock BusyBox 1.13.4 has no find, du,
/// wc or `ls -R`: the shell walks the tree.
pub const STOCK_FILES_CMD: &str = r#"walk() { for f in "$1"/* "$1"/.[!.]* "$1"/..?*; do if [ -L "$f" ]; then echo "0 link $f"; elif [ -f "$f" ]; then echo "$(ls -ld "$f" | awk '{print $5}') $(md5sum "$f" | awk '{print $1}') $f"; elif [ -d "$f" ]; then walk "$f"; fi; done; }; if [ -L /data/resources ]; then echo LINK; elif [ -d /data/resources ]; then walk /data/resources; fi"#;
/// The rolling backups kept whatever their age.
pub const KEEP_RECENT: usize = 5;
/// The weeks before them that keep their newest backup.
pub const KEEP_WEEKS: usize = 8;
/// The golden backup from before backups were named per Hub.
pub const LEGACY_GOLDEN: &str = "golden_hub_backup.tar";

/// A tar that must read a file: a BusyBox built for the 6.18 system answers `--help` on the
/// stock kernel but cannot stat a file there.
const TAR_PROBE: &str = "-cf - /etc/passwd >/dev/null 2>&1";
const STAGED: &str = "/tmp/busybox";
const QUICK: Duration = Duration::from_secs(30);
const STAGING: Duration = Duration::from_secs(120);
const COPY_IDLE: Duration = Duration::from_secs(60);

/// Where the backup goes, and the stock BusyBox to stage when the Hub's has no working tar.
#[derive(Debug, Clone)]
pub struct Request {
    pub dir: PathBuf,
    pub busybox: Option<PathBuf>,
}

/// What became of the golden backup.
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "golden", rename_all = "snake_case")]
pub enum Golden {
    /// Made now.
    Made { path: PathBuf, bytes: u64 },
    /// There already.
    Kept { path: PathBuf },
    /// None made: the backup from before backups were named per Hub stands for it.
    Legacy { path: PathBuf },
    /// None made: `/data/resources` holds no stock files (not the stock state).
    NotStock,
    /// The copy failed; the next run tries again.
    Failed { reason: String },
}

/// A backup taken.
#[derive(Debug, Clone, Serialize)]
pub struct ConfigBackup {
    /// The Hub's name part in the file names: its Wi-Fi MAC, or its address.
    pub tag: String,
    pub golden: Golden,
    pub rolling: PathBuf,
    pub bytes: u64,
    /// Older rolling backups the rotation removed.
    pub removed: Vec<PathBuf>,
}

#[derive(Debug, Error)]
pub enum ConfigBackupError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error("{host} is not a Harmony Hub (uname -m: {machine}); nothing was saved")]
    NotAHub { host: String, machine: String },

    #[error(
        "no backup made: the Hub's BusyBox has no working tar and no MIPS BusyBox that runs there \
         could be staged (tools/bin/busybox of the release)"
    )]
    NoTar,

    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    #[error("the backup to {name} failed ({reason}); nothing was saved, older backups were kept")]
    Rolling { name: String, reason: String },
}

/// Takes the golden backup when due and a rolling one, then rotates the rolling ones;
/// `progress` gets the bytes copied of the archive being saved.
pub fn back_up(
    remote: &mut dyn Remote,
    request: &Request,
    progress: &mut dyn FnMut(u64),
) -> Result<ConfigBackup, ConfigBackupError> {
    let dir = &request.dir;
    fs::create_dir_all(dir).map_err(|error| ConfigBackupError::Local {
        path: dir.clone(),
        error,
    })?;
    let arch = remote.exec("uname -m", b"", QUICK)?;
    let machine = arch.stdout_text().trim().to_owned();
    if !arch.success() || !machine.starts_with("mips") {
        return Err(ConfigBackupError::NotAHub {
            host: remote.host().to_owned(),
            machine: if machine.is_empty() {
                "no answer".to_owned()
            } else {
                machine
            },
        });
    }
    let tag = hub_tag(remote)?;
    let golden = dir.join(format!("golden_hub_backup_{tag}.tar"));
    let rolling = dir.join(format!(
        "hub_backup_{tag}_{}.tar",
        timestamp(SystemTime::now())
    ));

    let mut tar = "tar";
    if remote
        .exec("test -x /cache/bin/busybox", b"", QUICK)?
        .success()
    {
        tar = "/cache/bin/busybox tar";
    } else if remote
        .exec("test -x /data/harmony/bin/busybox", b"", QUICK)?
        .success()
    {
        tar = "/data/harmony/bin/busybox tar";
    }
    let mut staged = false;
    if !remote
        .exec(&format!("{tar} {TAR_PROBE}"), b"", QUICK)?
        .success()
    {
        staged = stage_busybox(remote, request.busybox.as_deref())?;
        if !staged {
            return Err(ConfigBackupError::NoTar);
        }
        tar = "/tmp/busybox tar";
    }
    let result = take(remote, dir, tar, &tag, golden, rolling, progress);
    if staged {
        let _ = remote.exec("rm -f /tmp/busybox 2>/dev/null || true", b"", QUICK);
    }
    result
}

fn take(
    remote: &mut dyn Remote,
    dir: &Path,
    tar: &str,
    tag: &str,
    golden: PathBuf,
    rolling: PathBuf,
    progress: &mut dyn FnMut(u64),
) -> Result<ConfigBackup, ConfigBackupError> {
    let legacy = dir.join(LEGACY_GOLDEN);
    let stock = has_stock_files(remote)?;
    let golden = if !golden.is_file() && legacy.is_file() {
        Golden::Legacy { path: legacy }
    } else if !golden.is_file() && !stock {
        Golden::NotStock
    } else if !golden.is_file() {
        let command = format!("{tar} -cf - {GOLDEN_PATHS} 2>/dev/null || true");
        match save_archive(remote, &command, &golden, progress)? {
            Ok(bytes) => Golden::Made {
                path: golden,
                bytes,
            },
            Err(reason) => Golden::Failed { reason },
        }
    } else {
        Golden::Kept { path: golden }
    };

    let command = format!("{tar} -cf - {ROLLING_PATHS} 2>/dev/null || true");
    let bytes = save_archive(remote, &command, &rolling, progress)?.map_err(|reason| {
        ConfigBackupError::Rolling {
            name: file_name(&rolling),
            reason,
        }
    })?;

    let prefix = format!("hub_backup_{tag}_");
    let mine: Vec<(PathBuf, SystemTime)> = fs::read_dir(dir)
        .map_err(|error| ConfigBackupError::Local {
            path: dir.to_owned(),
            error,
        })?
        .filter_map(Result::ok)
        .filter(|e| {
            let name = e.file_name().to_string_lossy().into_owned();
            name.starts_with(&prefix) && name.ends_with(".tar")
        })
        .filter_map(|e| Some((e.path(), e.metadata().ok()?.modified().ok()?)))
        .collect();
    let mut removed = Vec::new();
    for old in backups_to_remove(&mine) {
        if fs::remove_file(&old).is_ok() || !old.exists() {
            removed.push(old);
        }
    }
    Ok(ConfigBackup {
        tag: tag.to_owned(),
        golden,
        rolling,
        bytes,
        removed,
    })
}

/// The Hub's Wi-Fi MAC as 12 hex digits, else its address with only safe characters.
pub fn hub_tag(remote: &mut dyn Remote) -> Result<String, ConfigBackupError> {
    let out = remote.exec("cat /sys/class/net/ath0/address 2>/dev/null", b"", QUICK)?;
    let mac: String = out
        .stdout_text()
        .trim()
        .to_lowercase()
        .chars()
        .filter(char::is_ascii_hexdigit)
        .collect();
    if out.success() && mac.len() == 12 {
        return Ok(mac);
    }
    let host: String = remote
        .host()
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '.' || c == '-' {
                c
            } else {
                '_'
            }
        })
        .collect();
    Ok(if host.is_empty() {
        "hub".to_owned()
    } else {
        host
    })
}

/// Whether `/data/resources` holds stock files (a folder, not a link, with at least one file).
fn has_stock_files(remote: &mut dyn Remote) -> Result<bool, ConfigBackupError> {
    let out = remote.exec(STOCK_FILES_CMD, b"", QUICK)?;
    if !out.success() {
        return Ok(false);
    }
    let text = out.stdout_text();
    if text.lines().any(|l| l.trim() == "LINK") {
        return Ok(false);
    }
    Ok(text.lines().any(|line| {
        let mut words = line.splitn(3, ' ');
        let (_, _, path) = (words.next(), words.next(), words.next());
        path.is_some_and(|p| p.starts_with("/data/resources/"))
    }))
}

/// Stages this computer's stock BusyBox as `/tmp/busybox` and checks its tar; a copy that does
/// not run is removed (the root tools would find it there until the Hub restarts).
fn stage_busybox(remote: &mut dyn Remote, local: Option<&Path>) -> Result<bool, SshError> {
    let Some(bytes) = local.and_then(|p| fs::read(p).ok()) else {
        return Ok(false);
    };
    let remove = |remote: &mut dyn Remote| {
        let _ = remote.exec("rm -f /tmp/busybox 2>/dev/null || true", b"", QUICK);
    };
    let sent = remote.exec(
        &format!("cat > {STAGED} && chmod 755 {STAGED}"),
        &bytes,
        STAGING,
    )?;
    if !sent.success() {
        remove(remote);
        return Ok(false);
    }
    if remote
        .exec(&format!("/tmp/busybox tar {TAR_PROBE}"), b"", QUICK)?
        .success()
    {
        return Ok(true);
    }
    remove(remote);
    Ok(false)
}

/// Streams `command`'s tar into `dest`: written as `.part`, named only once the command
/// succeeded and the archive is whole. The size, or why nothing was saved.
fn save_archive(
    remote: &mut dyn Remote,
    command: &str,
    dest: &Path,
    progress: &mut dyn FnMut(u64),
) -> Result<Result<u64, String>, ConfigBackupError> {
    let part = dest.with_file_name(format!("{}.part", file_name(dest)));
    let local = |error| ConfigBackupError::Local {
        path: part.clone(),
        error,
    };
    let file = fs::File::create(&part).map_err(local)?;
    let mut out = BufWriter::with_capacity(256 * 1024, file);
    let streamed = remote.exec_to(command, &mut out, COPY_IDLE, progress);
    let flushed = out
        .into_inner()
        .map_err(|e| e.into_error())
        .and_then(|f| f.sync_all());
    let status = match streamed {
        Ok((status, _)) => status,
        Err(e) => {
            let _ = fs::remove_file(&part);
            return Err(e.into());
        }
    };
    if let Err(error) = flushed {
        let _ = fs::remove_file(&part);
        return Err(local(error));
    }
    let reason = if status != Some(0) {
        Some(status.map_or_else(
            || "no exit status".to_owned(),
            |s| format!("exit status {s}"),
        ))
    } else if !tar_is_complete(&part) {
        Some("archive incomplete or unreadable".to_owned())
    } else {
        None
    };
    if let Some(reason) = reason {
        let _ = fs::remove_file(&part);
        return Ok(Err(reason));
    }
    let bytes = fs::metadata(&part).map_err(local)?.len();
    fs::rename(&part, dest).map_err(|error| ConfigBackupError::Local {
        path: dest.to_owned(),
        error,
    })?;
    Ok(Ok(bytes))
}

/// Every entry reads, and the archive ends with tar's two zero blocks after its last entry.
pub fn tar_is_complete(path: &Path) -> bool {
    let read = || -> std::io::Result<bool> {
        let mut archive = tar::Archive::new(BufReader::new(fs::File::open(path)?));
        let mut end = 0;
        for entry in archive.entries()? {
            let mut entry = entry?;
            let start = entry.raw_file_position();
            let size = entry.header().entry_size()?;
            std::io::copy(&mut entry, &mut std::io::sink())?;
            end = start + size.div_ceil(512) * 512;
        }
        let mut file = fs::File::open(path)?;
        file.seek(SeekFrom::Start(end))?;
        let mut trailer = Vec::with_capacity(1024);
        file.take(1024).read_to_end(&mut trailer)?;
        Ok(trailer.len() == 1024 && trailer.iter().all(|&b| b == 0))
    };
    read().unwrap_or(false)
}

/// The rolling backups the rotation removes: all but the newest [`KEEP_RECENT`] and the newest
/// of each of the [`KEEP_WEEKS`] calendar weeks before them (a week that has one of the newest
/// gets no extra one). Weeks are ISO weeks of the UTC date.
pub fn backups_to_remove(backups: &[(PathBuf, SystemTime)]) -> Vec<PathBuf> {
    let mut newest_first: Vec<&(PathBuf, SystemTime)> = backups.iter().collect();
    newest_first.sort_by_key(|b| std::cmp::Reverse(b.1));
    let week = |t: SystemTime| {
        let secs = t.duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs()) as i64;
        iso_week(secs.div_euclid(86_400))
    };
    let mut keep: Vec<&PathBuf> = newest_first
        .iter()
        .take(KEEP_RECENT)
        .map(|(p, _)| p)
        .collect();
    let recent: Vec<(i64, u32)> = newest_first
        .iter()
        .take(KEEP_RECENT)
        .map(|(_, t)| week(*t))
        .collect();
    let mut weeks_kept: Vec<(i64, u32)> = Vec::new();
    for (path, time) in newest_first.iter().skip(KEEP_RECENT) {
        let w = week(*time);
        if !recent.contains(&w) && !weeks_kept.contains(&w) && weeks_kept.len() < KEEP_WEEKS {
            weeks_kept.push(w);
            keep.push(path);
        }
    }
    newest_first
        .iter()
        .filter(|(p, _)| !keep.contains(&p))
        .map(|(p, _)| p.clone())
        .collect()
}

/// The ISO year and week of the day `days` after 1970-01-01.
fn iso_week(days: i64) -> (i64, u32) {
    // 1970-01-01 was a Thursday; the week's Thursday decides its year
    let weekday = (days + 3).rem_euclid(7); // 0 = Monday
    let thursday = days - weekday + 3;
    let (year, _, _) = civil(thursday);
    let day_of_year = thursday - days_from_civil(year, 1, 1);
    (year, (day_of_year / 7 + 1) as u32)
}

/// The date `days` after 1970-01-01 (Howard Hinnant's algorithm).
fn civil(days: i64) -> (i64, u32, u32) {
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let month = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (yoe + era * 400 + i64::from(month <= 2), month, day)
}

fn days_from_civil(year: i64, month: u32, day: u32) -> i64 {
    let y = if month <= 2 { year - 1 } else { year };
    let era = y.div_euclid(400);
    let yoe = y.rem_euclid(400);
    let m = i64::from(month);
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + i64::from(day) - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146_097 + doe - 719_468
}

fn file_name(path: &Path) -> String {
    path.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::io::Write;

    /// A tar holding `files`, whole (with its end blocks).
    pub(crate) fn archive(files: &[(&str, &[u8])]) -> Vec<u8> {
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

    /// A Hub on 6.18 for the backup: its answers by command.
    struct Hub {
        stock: bool,
        busybox_works: bool,
        tar_out: Vec<u8>,
        log: Vec<String>,
    }

    fn ok(out: &str) -> Answer {
        Answer {
            status: Some(0),
            stdout: out.as_bytes().to_vec(),
            stderr: Vec::new(),
        }
    }

    impl Remote for Hub {
        fn exec(&mut self, command: &str, _: &[u8], _: Duration) -> Result<Answer, SshError> {
            self.log.push(command.to_owned());
            Ok(match command {
                "uname -m" => ok("mips\n"),
                c if c.starts_with("cat /sys/class/net/ath0") => ok("00:11:22:aa:bb:cc\n"),
                "test -x /cache/bin/busybox" => ok(""),
                c if c.starts_with("/cache/bin/busybox tar -cf - /etc/passwd") => Answer {
                    status: Some(u32::from(!self.busybox_works)),
                    ..Answer::default()
                },
                c if c.starts_with("walk()") && self.stock => {
                    ok("120 0123 /data/resources/DeviceList.json\n")
                }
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
            out.write_all(&self.tar_out).unwrap();
            progress(self.tar_out.len() as u64);
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    fn folder(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("hng-cfgbk-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        dir
    }

    fn hub(stock: bool) -> Hub {
        Hub {
            stock,
            busybox_works: true,
            tar_out: archive(&[("data/harmony/VERSION", b"4.0.0\n")]),
            log: Vec::new(),
        }
    }

    #[test]
    fn a_stock_hub_gets_its_golden_and_a_rolling_backup() {
        let dir = folder("golden");
        let mut hub = hub(true);
        let request = Request {
            dir: dir.clone(),
            busybox: None,
        };
        let done = back_up(&mut hub, &request, &mut |_| {}).unwrap();
        assert_eq!(done.tag, "001122aabbcc");
        assert!(matches!(done.golden, Golden::Made { .. }));
        assert!(done.rolling.is_file());
        assert!(dir.join("golden_hub_backup_001122aabbcc.tar").is_file());
        assert!(hub.log.iter().any(|c| c.contains(GOLDEN_PATHS)));
        // the second run keeps the golden backup
        let again = back_up(&mut hub, &request, &mut |_| {}).unwrap();
        assert!(matches!(again.golden, Golden::Kept { .. }));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_stock_backups_golden_stands_for_it() {
        let dir = folder("legacy");
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join(LEGACY_GOLDEN), b"x").unwrap();
        let mut hub = hub(true);
        let request = Request {
            dir: dir.clone(),
            busybox: None,
        };
        let done = back_up(&mut hub, &request, &mut |_| {}).unwrap();
        assert!(matches!(done.golden, Golden::Legacy { .. }));
        assert!(!hub.log.iter().any(|c| c.contains(GOLDEN_PATHS)));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn no_stock_files_no_golden_backup() {
        let dir = folder("notstock");
        let mut hub = hub(false);
        let request = Request {
            dir: dir.clone(),
            busybox: None,
        };
        let done = back_up(&mut hub, &request, &mut |_| {}).unwrap();
        assert_eq!(done.golden, Golden::NotStock);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_cut_archive_is_no_backup() {
        let dir = folder("cut");
        let mut hub = hub(false);
        let whole = hub.tar_out.clone();
        hub.tar_out = whole[..whole.len() - 1024].to_vec();
        let request = Request {
            dir: dir.clone(),
            busybox: None,
        };
        let error = back_up(&mut hub, &request, &mut |_| {}).unwrap_err();
        assert!(
            matches!(error, ConfigBackupError::Rolling { .. }),
            "{error}"
        );
        assert_eq!(fs::read_dir(&dir).unwrap().count(), 0);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn no_working_tar_and_nothing_to_stage_stops() {
        let dir = folder("notar");
        let mut hub = hub(false);
        hub.busybox_works = false;
        let request = Request {
            dir: dir.clone(),
            busybox: None,
        };
        assert!(matches!(
            back_up(&mut hub, &request, &mut |_| {}),
            Err(ConfigBackupError::NoTar)
        ));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_rotation_keeps_five_and_one_a_week() {
        let day = Duration::from_secs(86_400);
        // 2026-12-11 is a Friday; one backup a day for 80 days back, and two today
        let today = UNIX_EPOCH + Duration::from_secs(1_796_947_200);
        let mut backups: Vec<(PathBuf, SystemTime)> = (0..80)
            .map(|d| (PathBuf::from(format!("b{d:02}")), today - day * d))
            .collect();
        backups.push((PathBuf::from("today2"), today + Duration::from_secs(60)));
        let removed = backups_to_remove(&backups);
        let kept: Vec<&PathBuf> = backups
            .iter()
            .map(|(p, _)| p)
            .filter(|p| !removed.contains(p))
            .collect();
        assert_eq!(kept.len(), KEEP_RECENT + KEEP_WEEKS, "{kept:?}");
        assert!(kept.contains(&&PathBuf::from("today2")));
        assert!(!kept.contains(&&PathBuf::from("b79")));
    }

    #[test]
    fn iso_weeks() {
        // 2026-12-11 (Friday): week 50 of 2026; 2027-01-01 (Friday): week 53 of 2026
        assert_eq!(iso_week(days_from_civil(2026, 12, 11)), (2026, 50));
        assert_eq!(iso_week(days_from_civil(2027, 1, 1)), (2026, 53));
        assert_eq!(iso_week(days_from_civil(2025, 12, 29)), (2026, 1));
        assert_eq!(civil(days_from_civil(2024, 2, 29)), (2024, 2, 29));
    }
}
