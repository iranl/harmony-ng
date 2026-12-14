//! The restore of a stock backup: a Hub on the stock Logitech firmware (one that was factory
//! reset, for example) gets back the `/data` and `/cache` a stock backup ([`crate::hub::backup`])
//! saved, and restarts into the stock firmware with its setup: Wi-Fi, devices, activities.
//!
//! Port of the SSH part of `tools/restore_stock.py` (`restore_stock_configuration`, its steps 2
//! to 5), command for command: a test replays the Python tool's transcript against the same fake
//! Hub (`tests/fixtures/restore_stock_transcript.py`). The steps:
//!
//! 1. [`check`], on this computer and before the Hub is touched: the backup is a plain tar that
//!    reads through to its end and holds `/data` or `/cache`; a copy of the stock files named
//!    with [`Request::stock_resources`] is a whole tar holding `data/resources`.
//! 2. [`restore_stock`], over SSH: the Hub is a Harmony Hub (MIPS) on the stock kernel, not the
//!    Linux 6.18 system. On a restore whose archive brings no stock files (`data/resources`) while
//!    the Hub has none either (emptied by the v3 stock resources delete), the newest copy
//!    `stock_resources_<mac>*.tar` of the backup folder goes back too ([`stock_copies`]); with
//!    none the restore stops here, nothing changed.
//! 3. Every program but Dropbear stopped (`killall -9`), so nothing holds `/data` and `/cache`.
//! 4. A BusyBox whose `tar` works on the stock kernel: the Hub's own when it passes the check,
//!    else this computer's stock build staged to `/tmp/busybox`; one elsewhere is copied to
//!    `/tmp/busybox` first, since the restore empties `/cache` and overwrites `/data`.
//! 5. `/cache` emptied, then each archive sent to `tar -xf - -C /` on the Hub.
//! 6. Dropbear kept (`/etc/tdeenable`) or, with [`Request::pure_stock`], removed; `sync` twice;
//!    then the restart into the stock firmware.
//!
//! The root over USB (the Python tool's step 1) is not here: the caller does it first with
//! [`crate::hub::root`] (Wi-Fi first with [`crate::hub::wifi`] when the Hub has none,
//! [`crate::hub::status::over_usb`] says), waits for SSH, connects a [`crate::hub_ssh::Session`] and
//! passes it to [`restore_stock`]. [`check`] runs before the root, as the Python tool checks its
//! files before USB. [`find_stock_backups`] lists what can be restored for a Hub, so the app can
//! offer it.
//!
//! Differences from the Python tool: no Python and no `ssh` program on this computer: the
//! commands run in one SSH session, the BusyBox and the archives go to the Hub as command input
//! (`cat > /tmp/busybox`, `tar -xf -`), as the deploy uploads. A `.tar.gz` archive is refused (the
//! Python tool unpacks it here; hng-core has no gzip): unpack it to `.tar` first, and
//! [`find_stock_backups`] lists only `.tar` archives. A backup must also end with tar's end blocks
//! (a backup cut off is refused, not half restored), and both archives are read before anything
//! on the Hub changes. An extraction may take 180 s plus 1 s per 50 kB (the Python tool: the
//! send, then 180 s). The SSH host key is checked when the session connects, not by the first
//! command. The restart's answer is not awaited and its errors are ignored (the Hub drops the
//! connection as it goes). Errors say how far the restore got ([`Changed`]). The Python tool's
//! prompt (`--force`) and `--skip-usb-root` are the caller's business: it decides whether to
//! root first.

use std::fs;
use std::io::BufReader;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, UNIX_EPOCH};

use serde::Serialize;
use thiserror::Error;

use crate::hub::backup::{BUSYBOX_LOOKUP, BUSYBOX_PROBE, GOLDEN, LATEST, STAGED_BUSYBOX};
use crate::hub::config_backup::{tar_is_complete, STOCK_FILES_CMD};
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

/// Stops every program but Dropbear (step 2 of the Python tool).
pub const STOP_ALL: &str = "killall -9 init.sh hub_daemon hub_btstack hub_rf hub_dhcpd hub_portal \
                            hal luaworks luadraws lua watchdog bluetoothd 2>/dev/null || true";
/// Empties `/cache` before the extraction.
pub const CLEAR_CACHE: &str = "rm -rf /cache/* 2>/dev/null || true";
/// Keeps root SSH on the restored stock firmware: the boot trigger that starts Dropbear.
pub const KEEP_DROPBEAR: &str =
    "touch /etc/tdeenable; chmod 644 /etc/tdeenable 2>/dev/null || true";
/// Removes Dropbear and its triggers ([`Request::pure_stock`]).
pub const REMOVE_DROPBEAR: &str = "rm -f /usr/sbin/dropbear /usr/sbin/dropbearkey \
                                   /data/dropbearmulti /etc/tdeenable /etc/nowatchdog 2>/dev/null || true";
/// The restart into the stock firmware.
pub const RESTART: &str = "reboot -f 2>/dev/null &";
/// The Hub's Wi-Fi MAC, its id in the names of the backups.
pub const MAC_CMD: &str = "cat /sys/class/net/ath0/address 2>/dev/null";
/// Stage the BusyBox from this computer.
const STAGE_BUSYBOX: &str = "cat > /tmp/busybox && chmod 755 /tmp/busybox";
const REMOVE_STAGED: &str = "rm -f /tmp/busybox";
/// Where the stock files live on the Hub.
const STOCK_DIR: &str = "data/resources/";
/// Less than this is no backup (the Python tool's limit).
const MIN_BYTES: u64 = 1000;
/// Programs stopped get this long to let go of their files.
const SETTLE: Duration = Duration::from_millis(1500);

const QUICK: Duration = Duration::from_secs(30);
const PROBE: Duration = Duration::from_secs(60);
const STAGING: Duration = Duration::from_secs(120);
const CLEANUP: Duration = Duration::from_secs(15);
const RESTART_WAIT: Duration = Duration::from_secs(5);

/// Where the stock BusyBox's hint points: the same file the stock backup stages.
const BUSYBOX_HINT: &str = "tools/bin/busybox of the Harmony-NG release (in a git checkout, \
     payload/bin/busybox_stock from build/build_busybox.sh with TOOLCHAIN_VER=2017.05)";

/// The extraction of an archive streamed to `busybox` on the Hub.
pub fn extract_command(busybox: &str) -> String {
    format!("{busybox} tar -xf - -C /")
}

/// The flush before the restart: `sync` twice through whichever works, the staged BusyBox
/// removed, and a last command that must run.
pub fn sync_command(busybox: &str) -> String {
    format!(
        "{busybox} sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; \
         {busybox} sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; \
         rm -f /tmp/busybox 2>/dev/null; sleep 2; /bin/sh -c 'true'"
    )
}

/// What a restore needs to know.
#[derive(Debug, Clone)]
pub struct Request {
    /// The stock backup: a plain tar of `/cache` and `/data` (see [`find_stock_backups`]).
    pub backup: PathBuf,
    /// Remove Dropbear at the end: the Hub is left as Logitech made it, with no SSH.
    pub pure_stock: bool,
    /// A copy of the stock files (`stock_resources_<mac>.tar`) to restore as well. Without it, one
    /// is looked for in [`Request::backups_dir`] only when it is needed: the archive brings no
    /// `data/resources` and the Hub has none.
    pub stock_resources: Option<PathBuf>,
    /// The backup folder, where the copies of the stock files are looked for.
    pub backups_dir: PathBuf,
    /// The stock BusyBox on this computer, staged when the Hub has none that works
    /// ([`crate::hub::backup::find_stock_busybox`]).
    pub busybox: Option<PathBuf>,
}

/// A request whose files passed [`check`].
#[derive(Debug, Clone)]
pub struct Checked {
    pub request: Request,
    /// The backup's size and entries.
    pub bytes: u64,
    pub entries: usize,
    /// The backup brings no stock files (`data/resources`) and is no Harmony-NG backup
    /// (`data/harmony`): the Hub must have them, or a copy goes back too.
    pub needs_stock_files: bool,
}

/// Where the restore is, for progress.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    /// Checking the Hub (and whether it has its stock files).
    Checking,
    /// Stopping every program but Dropbear.
    Stopping,
    /// Finding, or staging, the BusyBox for the extraction.
    Busybox,
    /// Sending an archive to `tar` on the Hub: the backup, or the copy of the stock files.
    Extracting {
        stock_files: bool,
        sent: u64,
        total: u64,
    },
    /// Flushing the flash.
    Syncing,
    /// The restart was sent.
    Restarting,
}

/// What the Hub has been through when a restore stopped.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Changed {
    /// Nothing on the Hub.
    Nothing,
    /// Its programs were stopped; no file changed.
    ProgramsStopped,
    /// `/cache` was emptied and `/data` may be partly overwritten.
    CacheEmptied,
    /// The backup was written, the restart not sent.
    Written,
}

impl std::fmt::Display for Changed {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Changed::Nothing => {
                "Nothing on the Hub was changed (a root over USB done before stays)."
            }
            Changed::ProgramsStopped => {
                "The Hub's programs were stopped, but none of its files changed: restart the Hub \
                 (unplug its power for a few seconds) and run the restore again."
            }
            Changed::CacheEmptied => {
                "/cache was emptied and /data may be partly overwritten; the Hub was not \
                 restarted and Dropbear SSH still runs. Fix the cause and run the restore again \
                 over SSH (no root over USB needed) before the Hub restarts."
            }
            Changed::Written => {
                "The backup was written, but the Hub was not restarted: run the restore again \
                 over SSH, or restart the Hub."
            }
        })
    }
}

/// A restore done: the Hub is restarting into the stock firmware.
#[derive(Debug, Clone, Serialize)]
pub struct Restored {
    pub host: String,
    pub backup: PathBuf,
    /// The copy of the stock files restored too, if any.
    pub stock_resources: Option<PathBuf>,
    /// That copy was found in the backup folder by the Hub's MAC (not named in the request).
    pub stock_resources_found: bool,
    /// Dropbear was removed ([`Request::pure_stock`]).
    pub pure_stock: bool,
    /// The Hub's BusyBox the extraction used (copied to `/tmp/busybox`), or `None` when this
    /// computer's was staged.
    pub busybox_from_hub: Option<String>,
    /// The archive bytes sent.
    pub bytes: u64,
    pub seconds: f64,
}

impl Output for Restored {
    fn render_text(&self) -> String {
        let mut text = format!(
            "Restored the stock backup {} on {} ({:.2} MB in {:.1} s).",
            self.backup.display(),
            self.host,
            self.bytes as f64 / (1024.0 * 1024.0),
            self.seconds
        );
        if let Some(copy) = &self.stock_resources {
            text.push_str(&format!(
                "\nThe stock files went back too: {}{}.",
                copy.display(),
                if self.stock_resources_found {
                    " (found by the Hub's MAC)"
                } else {
                    ""
                }
            ));
        }
        text.push_str(
            "\nThe Hub is restarting into the Logitech firmware with its saved setup (Wi-Fi, \
             devices, activities).",
        );
        if self.pure_stock {
            text.push_str("\nDropbear SSH was removed: the Hub is as Logitech made it.");
        } else {
            text.push_str(&format!(
                "\nRoot SSH stays: log in with ssh root@{} and your key.",
                self.host
            ));
        }
        text
    }
}

/// Why a restore stopped; each says what changed on the Hub, if anything.
#[derive(Debug, Error)]
pub enum RestoreError {
    /// The backup is not there.
    #[error("the backup {} is not there. Nothing was changed", path.display())]
    BackupMissing { path: PathBuf },

    /// A gzip-compressed backup: the restore sends a plain tar.
    #[error(
        "{} is compressed (.gz): unpack it to a .tar first (gzip -dk, or 7-Zip) and restore that. \
         Nothing was changed",
        path.display()
    )]
    Compressed { path: PathBuf },

    /// The archive is no stock backup.
    #[error("{} is not a stock backup: {reason}. Nothing was changed", path.display())]
    NotABackup { path: PathBuf, reason: String },

    /// The copy of the stock files named is not one.
    #[error(
        "{} is no complete tar holding data/resources (the Hub's stock files). Nothing was changed",
        path.display()
    )]
    StockCopyUnusable { path: PathBuf },

    /// Reading a file on this computer failed.
    #[error("{}: {error}. Nothing was changed", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    /// SSH failed.
    #[error("{error}. {changed}")]
    Ssh { error: SshError, changed: Changed },

    /// The other end is not a Harmony Hub.
    #[error("{host} is not a Harmony Hub (uname -m: {machine}). Nothing was changed")]
    NotAHub { host: String, machine: String },

    /// The Hub did not say which kernel it runs.
    #[error("{host} did not say which kernel it runs (uname -r). Nothing was changed")]
    NoKernel { host: String },

    /// The Hub runs the Linux 6.18 system.
    #[error(
        "{host} runs the Linux 6.18 system ({kernel}), not the stock firmware. Nothing was \
         changed. Roll it back to the stock firmware first, with the backup the switch to 6.18 made"
    )]
    Kernel6 { host: String, kernel: String },

    /// The Hub's stock files could not be listed.
    #[error(
        "the Hub's stock files (/data/resources) could not be listed: {reason}. {}",
        Changed::Nothing
    )]
    StockFilesUnreadable { reason: String },

    /// The restore would leave the stock firmware without its files.
    #[error(
        "the backup holds no stock files (data/resources) and the Hub has none, so the stock \
         firmware would not start. {}. {}",
        match mac {
            Some(mac) => format!(
                "Put stock_resources_{mac}.tar (saved by the backup before the files were removed) \
                 in {}, name a copy with --stock-resources, or restore a backup that holds \
                 data/resources",
                dir.display()
            ),
            None => "The Hub's MAC cannot be read to find its saved copy: name it with \
                     --stock-resources backups/stock_resources_<hub>.tar".to_owned(),
        },
        Changed::Nothing
    )]
    NoStockFiles { mac: Option<String>, dir: PathBuf },

    /// No BusyBox whose tar works on the Hub.
    #[error(
        "no BusyBox that runs on this Hub ({reason}; it is {BUSYBOX_HINT}). {}",
        Changed::ProgramsStopped
    )]
    NoBusybox { reason: String },

    /// The Hub's BusyBox could not be copied to `/tmp`, and none from here runs.
    #[error(
        "{from} could not be copied to /tmp and no BusyBox from this computer runs on the Hub \
         ({reason}; it is {BUSYBOX_HINT}). {}",
        Changed::ProgramsStopped
    )]
    BusyboxNotCopied { from: String, reason: String },

    /// `tar` on the Hub failed.
    #[error(
        "extracting {} on the Hub failed (tar exit status {}{}). {}",
        archive.display(),
        status.map_or_else(|| "none".to_owned(), |s| s.to_string()),
        if stderr.is_empty() { String::new() } else { format!(": {stderr}") },
        Changed::CacheEmptied
    )]
    Extract {
        archive: PathBuf,
        status: Option<u32>,
        stderr: String,
    },

    /// The flush failed.
    #[error(
        "flushing the flash failed (exit status {}). {}",
        status.map_or_else(|| "none".to_owned(), |s| s.to_string()),
        Changed::Written
    )]
    Sync { status: Option<u32> },
}

impl RestoreError {
    /// What the Hub has been through.
    pub fn changed(&self) -> Changed {
        match self {
            RestoreError::Ssh { changed, .. } => *changed,
            RestoreError::NoBusybox { .. } | RestoreError::BusyboxNotCopied { .. } => {
                Changed::ProgramsStopped
            }
            RestoreError::Extract { .. } => Changed::CacheEmptied,
            RestoreError::Sync { .. } => Changed::Written,
            _ => Changed::Nothing,
        }
    }
}

/// Checks the request's files, before anything on the Hub (and before a root over USB).
pub fn check(request: Request) -> Result<Checked, RestoreError> {
    let path = &request.backup;
    let not_a_backup = |reason: String| RestoreError::NotABackup {
        path: path.clone(),
        reason,
    };
    let meta =
        fs::metadata(path).map_err(|_| RestoreError::BackupMissing { path: path.clone() })?;
    if !meta.is_file() {
        return Err(RestoreError::BackupMissing { path: path.clone() });
    }
    if path
        .extension()
        .is_some_and(|e| e.eq_ignore_ascii_case("gz") || e.eq_ignore_ascii_case("tgz"))
    {
        return Err(RestoreError::Compressed { path: path.clone() });
    }
    if meta.len() < MIN_BYTES {
        return Err(not_a_backup(format!(
            "it is empty or cut off ({} bytes)",
            meta.len()
        )));
    }
    let names = member_names(path).map_err(|e| match e {
        TarRead::Open(error) => RestoreError::Local {
            path: path.clone(),
            error,
        },
        TarRead::Tar(e) => not_a_backup(format!("it does not read as a tar archive ({e})")),
    })?;
    let under = |top: &str| {
        names
            .iter()
            .any(|n| n == top || n.starts_with(&format!("{top}/")))
    };
    if !under("data") && !under("cache") {
        let sample: Vec<&str> = names.iter().take(10).map(String::as_str).collect();
        return Err(not_a_backup(format!(
            "it holds neither /data nor /cache (first entries: {})",
            if sample.is_empty() {
                "none".to_owned()
            } else {
                sample.join(", ")
            }
        )));
    }
    if !tar_is_complete(path) {
        return Err(not_a_backup(
            "it is cut off (the end of the archive is missing)".to_owned(),
        ));
    }
    if let Some(copy) = &request.stock_resources {
        if !usable_stock_copy(copy) {
            return Err(RestoreError::StockCopyUnusable { path: copy.clone() });
        }
    }
    Ok(Checked {
        bytes: meta.len(),
        entries: names.len(),
        needs_stock_files: needs_stock_files(&names),
        request,
    })
}

enum TarRead {
    Open(std::io::Error),
    Tar(std::io::Error),
}

/// The names in a tar, without a leading or trailing `/` (as Python's tarfile gives them for
/// directories), every entry read through.
fn member_names(path: &Path) -> Result<Vec<String>, TarRead> {
    let file = fs::File::open(path).map_err(TarRead::Open)?;
    let mut archive = tar::Archive::new(BufReader::new(file));
    let mut names = Vec::new();
    for entry in archive.entries().map_err(TarRead::Tar)? {
        let mut entry = entry.map_err(TarRead::Tar)?;
        let name = String::from_utf8_lossy(&entry.path_bytes())
            .trim_start_matches('/')
            .trim_end_matches('/')
            .to_owned();
        // an archive cut off inside a file fails here, not at the next header
        std::io::copy(&mut entry, &mut std::io::sink()).map_err(TarRead::Tar)?;
        names.push(name);
    }
    Ok(names)
}

/// True for a backup that brings no stock files: no entry under `data/resources`, and no
/// `data/harmony` (a Harmony-NG backup, which does not need them).
fn needs_stock_files(names: &[String]) -> bool {
    if names.iter().any(|n| n.starts_with("data/harmony/")) {
        return false;
    }
    !names.iter().any(|n| n.starts_with(STOCK_DIR))
}

/// Whether `path` is a whole tar with at least one file (or link) under `data/resources`.
pub fn usable_stock_copy(path: &Path) -> bool {
    if !path.is_file() || !tar_is_complete(path) {
        return false;
    }
    let read = || -> std::io::Result<bool> {
        let mut archive = tar::Archive::new(BufReader::new(fs::File::open(path)?));
        let mut found = false;
        for entry in archive.entries()? {
            let mut entry = entry?;
            let name = String::from_utf8_lossy(&entry.path_bytes())
                .trim_start_matches('/')
                .to_owned();
            if name.starts_with(STOCK_DIR) && !entry.header().entry_type().is_dir() {
                found = true;
            }
            std::io::copy(&mut entry, &mut std::io::sink())?;
        }
        Ok(found)
    };
    read().unwrap_or(false)
}

/// Restores the checked backup on the rooted stock Hub at the other end of `remote`, and
/// restarts it into the stock firmware. The caller roots the Hub first (see the module doc).
pub fn restore_stock(
    remote: &mut dyn Remote,
    checked: &Checked,
    progress: &mut dyn FnMut(Stage),
) -> Result<Restored, RestoreError> {
    let request = &checked.request;
    let host = remote.host().to_owned();
    let ssh = |changed: Changed| move |error: SshError| RestoreError::Ssh { error, changed };

    // 1. The Hub: a MIPS board on the stock kernel (the remote, ARM, answers with the same key)
    progress(Stage::Checking);
    let arch = remote
        .exec("uname -m", b"", QUICK)
        .map_err(ssh(Changed::Nothing))?;
    let machine = arch.stdout_text().trim().to_owned();
    if !arch.success() || !machine.starts_with("mips") {
        return Err(RestoreError::NotAHub {
            host,
            machine: if machine.is_empty() {
                "no answer".to_owned()
            } else {
                machine
            },
        });
    }
    let release = remote
        .exec("uname -r", b"", QUICK)
        .map_err(ssh(Changed::Nothing))?;
    let kernel = if release.success() {
        release.stdout_text().trim().to_owned()
    } else {
        String::new()
    };
    if kernel.is_empty() {
        return Err(RestoreError::NoKernel { host });
    }
    if kernel.contains("harmony") {
        return Err(RestoreError::Kernel6 { host, kernel });
    }
    let stock_extra = stock_resources_to_add(remote, checked)?;

    // both archives read now: nothing on this computer can fail once the Hub is changed
    let read = |path: &Path| {
        fs::read(path).map_err(|error| RestoreError::Local {
            path: path.to_owned(),
            error,
        })
    };
    let mut archives = vec![(request.backup.clone(), read(&request.backup)?, false)];
    if let Some((copy, _)) = &stock_extra {
        archives.push((copy.clone(), read(copy)?, true));
    }

    // 2. Every program but Dropbear stopped, so nothing holds /data and /cache
    progress(Stage::Stopping);
    remote
        .exec(STOP_ALL, b"", QUICK)
        .map_err(ssh(Changed::ProgramsStopped))?;
    if !cfg!(test) {
        std::thread::sleep(SETTLE);
    }

    // 3. A BusyBox whose tar works, in /tmp: /cache is emptied and /data overwritten
    progress(Stage::Busybox);
    let stopped = ssh(Changed::ProgramsStopped);
    let lookup = remote.exec(BUSYBOX_LOOKUP, b"", QUICK).map_err(stopped)?;
    let on_hub = lookup.stdout_text().trim().to_owned();
    let (mut busybox, staged) = stage_busybox(remote, &on_hub, request.busybox.as_deref())?
        .map_err(|reason| RestoreError::NoBusybox { reason })?;
    let mut busybox_from_hub = (!staged).then(|| busybox.clone());
    if busybox != STAGED_BUSYBOX {
        let copied = remote
            .exec(
                &format!(
                    "cp -f {busybox} {STAGED_BUSYBOX} && chmod 755 {STAGED_BUSYBOX} && echo copied"
                ),
                b"",
                QUICK,
            )
            .map_err(ssh(Changed::ProgramsStopped))?;
        if copied.stdout_text().trim() == "copied" {
            busybox = STAGED_BUSYBOX.to_owned();
        } else {
            let (staged_path, _) =
                stage_busybox(remote, "", request.busybox.as_deref())?.map_err(|reason| {
                    RestoreError::BusyboxNotCopied {
                        from: busybox.clone(),
                        reason,
                    }
                })?;
            busybox = staged_path;
            busybox_from_hub = None;
        }
    }

    // 4. /cache emptied, then each archive extracted at /
    let started = Instant::now();
    remote
        .exec(CLEAR_CACHE, b"", QUICK)
        .map_err(ssh(Changed::CacheEmptied))?;
    let mut bytes = 0;
    for (path, data, stock_files) in &archives {
        let total = data.len() as u64;
        progress(Stage::Extracting {
            stock_files: *stock_files,
            sent: 0,
            total,
        });
        let out = remote
            .exec_input(
                &extract_command(&busybox),
                data,
                extract_timeout(total),
                &mut |sent| {
                    progress(Stage::Extracting {
                        stock_files: *stock_files,
                        sent,
                        total,
                    })
                },
            )
            .map_err(ssh(Changed::CacheEmptied))?;
        if !out.success() {
            return Err(RestoreError::Extract {
                archive: path.clone(),
                status: out.status,
                stderr: out.stderr_text(),
            });
        }
        bytes += total;
    }

    // 5. Dropbear kept or removed, the flash flushed, the restart
    let dropbear = if request.pure_stock {
        REMOVE_DROPBEAR
    } else {
        KEEP_DROPBEAR
    };
    remote
        .exec(dropbear, b"", QUICK)
        .map_err(ssh(Changed::Written))?;
    progress(Stage::Syncing);
    let synced = remote
        .exec(&sync_command(&busybox), b"", QUICK)
        .map_err(ssh(Changed::Written))?;
    if !synced.success() {
        return Err(RestoreError::Sync {
            status: synced.status,
        });
    }
    progress(Stage::Restarting);
    // the Hub goes at once and often drops the connection before it answers
    let _ = remote.exec(RESTART, b"", RESTART_WAIT);

    Ok(Restored {
        host,
        backup: request.backup.clone(),
        stock_resources_found: stock_extra.as_ref().is_some_and(|(_, found)| *found),
        stock_resources: stock_extra.map(|(path, _)| path),
        pure_stock: request.pure_stock,
        busybox_from_hub,
        bytes,
        seconds: started.elapsed().as_secs_f64(),
    })
}

/// The whole send, with time for the Hub to write it to flash.
fn extract_timeout(bytes: u64) -> Duration {
    Duration::from_secs(180 + bytes / 50_000)
}

/// The copy of the stock files to restore as well, and whether it was found here (not named):
/// one is needed when the backup brings none and the Hub has none.
fn stock_resources_to_add(
    remote: &mut dyn Remote,
    checked: &Checked,
) -> Result<Option<(PathBuf, bool)>, RestoreError> {
    let request = &checked.request;
    if let Some(copy) = &request.stock_resources {
        return Ok(Some((copy.clone(), false)));
    }
    if !checked.needs_stock_files {
        return Ok(None);
    }
    let ssh = |error| RestoreError::Ssh {
        error,
        changed: Changed::Nothing,
    };
    let listing = remote.exec(STOCK_FILES_CMD, b"", QUICK).map_err(ssh)?;
    if !listing.success() {
        let status = listing.status.map_or_else(
            || "no exit status".to_owned(),
            |s| format!("exit status {s}"),
        );
        let stderr = listing.stderr_text();
        return Err(RestoreError::StockFilesUnreadable {
            reason: if stderr.is_empty() {
                status
            } else {
                format!("{status}, {stderr}")
            },
        });
    }
    let text = listing.stdout_text();
    if text.lines().any(|l| l.trim() == "LINK") {
        return Err(RestoreError::StockFilesUnreadable {
            reason: "/data/resources is a link, not a folder".to_owned(),
        });
    }
    let has_files = text.lines().any(|line| {
        let mut words = line.splitn(3, ' ');
        let (_, _, path) = (words.next(), words.next(), words.next());
        path.is_some_and(|p| p.starts_with("/data/resources/"))
    });
    if has_files {
        return Ok(None);
    }
    let out = remote.exec(MAC_CMD, b"", QUICK).map_err(ssh)?;
    let mac: String = out
        .stdout_text()
        .trim()
        .to_lowercase()
        .chars()
        .filter(char::is_ascii_hexdigit)
        .collect();
    if !out.success() || mac.len() != 12 {
        return Err(RestoreError::NoStockFiles {
            mac: None,
            dir: request.backups_dir.clone(),
        });
    }
    match stock_copies(&request.backups_dir, &mac)
        .into_iter()
        .find(|p| usable_stock_copy(p))
    {
        Some(copy) => Ok(Some((copy, true))),
        None => Err(RestoreError::NoStockFiles {
            mac: Some(mac),
            dir: request.backups_dir.clone(),
        }),
    }
}

/// The BusyBox to use: `on_hub` when it passes the check, else the one from this computer staged
/// to `/tmp/busybox` and checked (a copy on the Hub that fails never blocks a good one from
/// here). `Ok(Err(why))` when there is none; a staged copy that fails is removed.
fn stage_busybox(
    remote: &mut dyn Remote,
    on_hub: &str,
    local: Option<&Path>,
) -> Result<Result<(String, bool), String>, RestoreError> {
    let stopped = |error| RestoreError::Ssh {
        error,
        changed: Changed::ProgramsStopped,
    };
    if !on_hub.is_empty() && runs(remote, on_hub).map_err(stopped)? {
        return Ok(Ok((on_hub.to_owned(), false)));
    }
    let Some(local) = local else {
        return Ok(Err(if on_hub.is_empty() {
            "the Hub has none, and none was found on this computer".to_owned()
        } else {
            format!("{on_hub} on the Hub does not run, and none was found on this computer")
        }));
    };
    let bytes = match fs::read(local) {
        Ok(bytes) => bytes,
        Err(e) => return Ok(Err(format!("{}: {e}", local.display()))),
    };
    let cleanup = |remote: &mut dyn Remote| {
        let _ = remote.exec(REMOVE_STAGED, b"", CLEANUP);
    };
    match remote.exec(STAGE_BUSYBOX, &bytes, STAGING) {
        Ok(out) if out.success() => {}
        Ok(out) => {
            cleanup(remote);
            return Ok(Err(format!(
                "staging {} failed (exit status {})",
                local.display(),
                out.status
                    .map_or_else(|| "none".to_owned(), |s| s.to_string())
            )));
        }
        Err(e) => {
            cleanup(remote);
            return Ok(Err(format!("staging {} failed: {e}", local.display())));
        }
    }
    if !runs(remote, STAGED_BUSYBOX).map_err(stopped)? {
        cleanup(remote);
        return Ok(Err(format!(
            "{} does not run on this Hub (its tar cannot read a file)",
            local.display()
        )));
    }
    Ok(Ok((STAGED_BUSYBOX.to_owned(), true)))
}

/// Whether the BusyBox at `path` on the Hub can read a file with its `tar`.
fn runs(remote: &mut dyn Remote, path: &str) -> Result<bool, SshError> {
    Ok(remote
        .exec(&format!("{path} {BUSYBOX_PROBE}"), b"", PROBE)?
        .success())
}

/// The name part that tells Hubs apart in the backup folder: a MAC as 12 lowercase hex digits
/// (`00:11:22:33:44:55` gives `001122334455`), else the address with only safe characters, as
/// the backups name them.
pub fn hub_tag(mac_or_host: &str) -> String {
    let text = mac_or_host.trim();
    let hex: String = text
        .to_lowercase()
        .chars()
        .filter(char::is_ascii_hexdigit)
        .collect();
    let mac_like = text
        .chars()
        .all(|c| c.is_ascii_hexdigit() || matches!(c, ':' | '-' | '.'));
    if hex.len() == 12 && mac_like {
        return hex;
    }
    let host: String = text
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '.' || c == '-' {
                c
            } else {
                '_'
            }
        })
        .collect();
    if host.is_empty() {
        "hub".to_owned()
    } else {
        host
    }
}

/// The Hub's copies of its stock files in `dir`, `stock_resources_<tag>.tar` and
/// `stock_resources_<tag>_*.tar`, newest first.
pub fn stock_copies(dir: &Path, tag: &str) -> Vec<PathBuf> {
    let exact = format!("stock_resources_{tag}.tar");
    let prefix = format!("stock_resources_{tag}_");
    let mut copies: Vec<(PathBuf, u64)> = files(dir)
        .into_iter()
        .filter(|(name, ..)| {
            *name == exact || (name.starts_with(&prefix) && name.ends_with(".tar"))
        })
        .map(|(_, path, _, modified)| (path, modified))
        .collect();
    copies.sort_by_key(|c| std::cmp::Reverse(c.1));
    copies.into_iter().map(|(path, _)| path).collect()
}

/// What a backup found by [`find_stock_backups`] is.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum BackupKind {
    /// `stock_hub_backup_latest.tar`: the newest stock backup.
    Latest,
    /// `stock_hub_backup_<date>.tar`.
    Dated,
    /// `golden_hub_backup.tar` (the first stock backup) or `golden_hub_backup_<mac>.tar` (the
    /// first backup taken while the stock files were there: `/data/resources` and the system
    /// files, no full `/data`).
    Golden,
    /// `hub_backup_<mac>_<date>.tar`: a backup of a Harmony-NG setup, the last resort.
    Rolling,
}

/// A backup a restore can take.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct FoundBackup {
    pub path: PathBuf,
    pub kind: BackupKind,
    pub bytes: u64,
    /// Its time, in seconds since 1970 (UTC).
    pub modified: u64,
}

/// The backups in `dir` a restore can take for a Hub (by MAC or address, see [`hub_tag`];
/// `None` for every Hub), in the order the Python tool picks them: the latest stock backup, the
/// dated stock backups, the golden backups, then the Harmony-NG backups, each newest first. The
/// stock backups carry no Hub's name and are listed for any Hub; the others only for theirs.
/// Only plain `.tar` archives (see the module doc).
pub fn find_stock_backups(dir: &Path, hub: Option<&str>) -> Vec<FoundBackup> {
    let tag = hub.map(hub_tag);
    let ours = |rest: &str| tag.as_deref().is_none_or(|t| rest == t);
    let mut found: Vec<FoundBackup> = files(dir)
        .into_iter()
        .filter_map(|(name, path, bytes, modified)| {
            let stem = name.strip_suffix(".tar")?;
            let kind = if name == LATEST {
                BackupKind::Latest
            } else if stem.starts_with("stock_hub_backup_") {
                BackupKind::Dated
            } else if name == GOLDEN {
                BackupKind::Golden
            } else if let Some(rest) = stem.strip_prefix("golden_hub_backup_") {
                if !ours(rest) {
                    return None;
                }
                BackupKind::Golden
            } else {
                let rest = stem.strip_prefix("hub_backup_")?;
                // hub_backup_<tag>_<date>_<time>: the date and time are the last two parts
                let mut parts = rest.rsplitn(3, '_');
                let (_, _, rest_tag) = (parts.next(), parts.next(), parts.next());
                if !ours(rest_tag.unwrap_or("")) {
                    return None;
                }
                BackupKind::Rolling
            };
            Some(FoundBackup {
                path,
                kind,
                bytes,
                modified,
            })
        })
        .collect();
    found.sort_by(|a, b| a.kind.cmp(&b.kind).then(b.modified.cmp(&a.modified)));
    found
}

/// The backup the Python tool takes when none is named: the first of [`find_stock_backups`].
pub fn default_backup(dir: &Path, hub: Option<&str>) -> Option<PathBuf> {
    find_stock_backups(dir, hub)
        .into_iter()
        .next()
        .map(|b| b.path)
}

/// The files of `dir`: name, path, size, and time in seconds since 1970.
fn files(dir: &Path) -> Vec<(String, PathBuf, u64, u64)> {
    let Ok(entries) = fs::read_dir(dir) else {
        return Vec::new();
    };
    entries
        .filter_map(Result::ok)
        .filter_map(|entry| {
            let meta = entry.metadata().ok().filter(fs::Metadata::is_file)?;
            let modified = meta
                .modified()
                .ok()
                .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                .map_or(0, |d| d.as_secs());
            Some((
                entry.file_name().to_string_lossy().into_owned(),
                entry.path(),
                meta.len(),
                modified,
            ))
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub::config_backup::tests::archive;
    use crate::hub_ssh::Output as Answer;
    use std::io::Write;

    // the files, the same in the recorder (tests/fixtures/restore_stock_transcript.py)
    fn busybox() -> Vec<u8> {
        let mut b = b"\x7fELF\x01\x02\x01".to_vec();
        b.extend([0u8; 11]);
        b.extend([0, 8]);
        b.extend(vec![0u8; 4000]);
        b
    }
    fn png() -> Vec<u8> {
        let mut b = b"\x89PNG".to_vec();
        b.extend(vec![0u8; 3000]);
        b
    }
    fn stock_backup() -> Vec<u8> {
        let (cache, png, db) = ("cache\n".repeat(50), png(), vec![0u8; 5000]);
        archive(&[
            ("cache/log.txt", cache.as_bytes()),
            ("data/resources/ui/home.png", &png),
            ("data/resources/strings.lua", b"return {}\n"),
            ("data/hub.db", &db),
        ])
    }
    fn emptied_backup() -> Vec<u8> {
        let (cache, db) = ("cache\n".repeat(50), vec![0u8; 5000]);
        archive(&[("cache/log.txt", cache.as_bytes()), ("data/hub.db", &db)])
    }
    fn stock_copy() -> Vec<u8> {
        archive(&[
            ("data/resources/ui/home.png", &png()),
            ("data/resources/strings.lua", b"return {}\n"),
        ])
    }
    fn not_a_copy() -> Vec<u8> {
        archive(&[("data/other.txt", b"other\n")])
    }
    const MAC: &str = "00:11:22:33:44:55";

    /// A rooted stock Hub; answers as the recorder's FakeHub.
    struct FakeHub {
        hub_bb: &'static str,
        hub_bb_runs: bool,
        cp_works: bool,
        hub_resources: bool,
        staged: bool,
        log: Vec<serde_json::Value>,
        // what the recorder does not script: the variants of the tests below
        machine: &'static str,
        kernel: &'static str,
        stock_listing: Option<&'static str>,
        mac: &'static str,
        staged_runs: bool,
        tar_status: u32,
        sync_status: u32,
        /// A command starting with this breaks the connection.
        broken_at: Option<&'static str>,
    }

    impl FakeHub {
        fn new(
            hub_bb: &'static str,
            hub_bb_runs: bool,
            cp_works: bool,
            hub_resources: bool,
        ) -> Self {
            Self {
                hub_bb,
                hub_bb_runs,
                cp_works,
                hub_resources,
                staged: false,
                log: Vec::new(),
                machine: "mips",
                kernel: "2.6.31",
                stock_listing: None,
                mac: MAC,
                staged_runs: true,
                tar_status: 0,
                sync_status: 0,
                broken_at: Some(RESTART),
            }
        }

        fn stock() -> Self {
            Self::new("/cache/bin/busybox", true, true, true)
        }

        fn ran(&self, start: &str) -> bool {
            self.log
                .iter()
                .any(|e| e[1].as_str().is_some_and(|c| c.starts_with(start)))
        }

        /// Whether anything that changes the Hub was sent.
        fn changed_anything(&self) -> bool {
            self.ran("killall")
                || self.ran("rm ")
                || self.ran("cat >")
                || self.log.iter().any(|e| e[0] == "send")
        }

        fn answer(&mut self, cmd: &str) -> (u32, String) {
            if cmd == "uname -m" {
                return (0, format!("{}\n", self.machine));
            }
            if cmd == "uname -r" {
                return (0, format!("{}\n", self.kernel));
            }
            if cmd == BUSYBOX_LOOKUP {
                return (0, format!("{}\n", self.hub_bb));
            }
            if let Some(bb) = cmd.strip_suffix(&format!(" {BUSYBOX_PROBE}")) {
                let works = (self.staged && self.staged_runs && bb == STAGED_BUSYBOX)
                    || (bb == self.hub_bb && self.hub_bb_runs && bb != STAGED_BUSYBOX);
                return (u32::from(!works), String::new());
            }
            if cmd.starts_with("cp -f ") {
                return if self.cp_works {
                    (0, "copied\n".to_owned())
                } else {
                    (1, String::new())
                };
            }
            if cmd == STOCK_FILES_CMD {
                if let Some(listing) = self.stock_listing {
                    return (0, listing.to_owned());
                }
                return (
                    0,
                    if self.hub_resources {
                        "13 0123456789abcdef0123456789abcdef /data/resources/strings.lua\n"
                    } else {
                        ""
                    }
                    .to_owned(),
                );
            }
            if cmd == MAC_CMD {
                return (0, format!("{}\n", self.mac));
            }
            if cmd == REMOVE_STAGED {
                self.staged = false;
            }
            if cmd.ends_with(" tar -xf - -C /") {
                return (self.tar_status, String::new());
            }
            if cmd.contains(" sync 2>/dev/null") {
                return (self.sync_status, String::new());
            }
            (0, String::new())
        }
    }

    impl Remote for FakeHub {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            if input.is_empty() {
                self.log.push(serde_json::json!(["run", command]));
            } else {
                self.log
                    .push(serde_json::json!(["send", command, input.len()]));
                if command == STAGE_BUSYBOX {
                    self.staged = true;
                }
            }
            if self.broken_at.is_some_and(|b| command.starts_with(b)) {
                return Err(SshError::Broken {
                    host: "10.0.0.9".to_owned(),
                    reason: "the connection closed".to_owned(),
                });
            }
            let (status, stdout) = self.answer(command);
            Ok(Answer {
                status: Some(status),
                stdout: stdout.into_bytes(),
                stderr: if status == 0 {
                    Vec::new()
                } else {
                    b"tar: short read".to_vec()
                },
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            _: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            panic!("the restore reads nothing back: {command}")
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    struct Dir(PathBuf);

    impl Dir {
        fn new(name: &str) -> Self {
            let d = std::env::temp_dir()
                .join(format!("hng-restore-stock-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&d);
            fs::create_dir_all(d.join("backups")).unwrap();
            Self(d)
        }
        fn backups(&self) -> PathBuf {
            self.0.join("backups")
        }
        fn write(&self, rel: &str, data: &[u8]) -> PathBuf {
            let path = self.0.join(rel);
            fs::write(&path, data).unwrap();
            path
        }
        fn write_at(&self, rel: &str, data: &[u8], secs: u64) -> PathBuf {
            let path = self.write(rel, data);
            let file = fs::OpenOptions::new().write(true).open(&path).unwrap();
            file.set_modified(UNIX_EPOCH + Duration::from_secs(secs))
                .unwrap();
            path
        }
        fn request(&self, backup: &[u8]) -> Request {
            Request {
                backup: self.write("backups/stock_hub_backup_20261201_100000.tar", backup),
                pure_stock: false,
                stock_resources: None,
                backups_dir: self.backups(),
                busybox: Some(self.write("busybox", &busybox())),
            }
        }
        /// The Hub's copies of its stock files: an older one that is whole, a newer one that
        /// holds none.
        fn copies(&self) {
            self.write_at(
                "backups/stock_resources_001122334455.tar",
                &stock_copy(),
                1_700_000_000,
            );
            self.write_at(
                "backups/stock_resources_001122334455_20261101.tar",
                &not_a_copy(),
                1_800_000_000,
            );
        }
    }

    impl Drop for Dir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn run(hub: &mut FakeHub, request: Request) -> Result<Restored, RestoreError> {
        let checked = check(request)?;
        restore_stock(hub, &checked, &mut |_| {})
    }

    /// The recorder's scenarios.
    fn scenario(name: &str, dir: &Dir) -> (FakeHub, Request) {
        match name {
            "normal" => (FakeHub::stock(), dir.request(&stock_backup())),
            "pure_stock" => (
                FakeHub::new("", false, true, true),
                Request {
                    pure_stock: true,
                    ..dir.request(&stock_backup())
                },
            ),
            "stock_resources" => (
                FakeHub::new("/tmp/busybox", false, true, false),
                Request {
                    stock_resources: Some(dir.write("elsewhere.tar", &stock_copy())),
                    ..dir.request(&emptied_backup())
                },
            ),
            "stock_resources_found" => {
                dir.copies();
                (
                    FakeHub::new("/cache/bin/busybox", true, false, false),
                    dir.request(&emptied_backup()),
                )
            }
            other => panic!("{other}"),
        }
    }

    #[test]
    fn the_restore_sends_what_the_python_tool_sends() {
        let fixture: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/restore_stock_transcript.json"
        ))
        .unwrap();
        let names = [
            "normal",
            "pure_stock",
            "stock_resources",
            "stock_resources_found",
        ];
        assert_eq!(fixture.as_object().unwrap().len(), names.len());
        for name in names {
            let dir = Dir::new(name);
            let (mut hub, request) = scenario(name, &dir);
            let mut stages = Vec::new();
            let checked = check(request).unwrap_or_else(|e| panic!("{name}: {e}"));
            let done = restore_stock(&mut hub, &checked, &mut |s| stages.push(s))
                .unwrap_or_else(|e| panic!("{name}: {e}"));
            let want = fixture[name].as_array().unwrap();
            for (i, (got, want)) in hub.log.iter().zip(want).enumerate() {
                assert_eq!(got, want, "{name}: entry {i} differs");
            }
            assert_eq!(hub.log.len(), want.len(), "{name}: not as many entries");

            assert_eq!(stages.first(), Some(&Stage::Checking));
            assert_eq!(stages.last(), Some(&Stage::Restarting));
            match name {
                "normal" => {
                    assert_eq!(done.busybox_from_hub.as_deref(), Some("/cache/bin/busybox"));
                    assert!(done.stock_resources.is_none());
                    assert!(done.render_text().contains("Root SSH stays"));
                }
                "pure_stock" => {
                    assert!(done.pure_stock && done.busybox_from_hub.is_none());
                    assert!(done.render_text().contains("Dropbear SSH was removed"));
                }
                "stock_resources" => {
                    assert!(!done.stock_resources_found);
                    assert_eq!(done.stock_resources, Some(dir.0.join("elsewhere.tar")));
                    assert!(stages.contains(&Stage::Extracting {
                        stock_files: true,
                        sent: 5632,
                        total: 5632
                    }));
                }
                _ => {
                    // the newer copy holds no stock files: the older, whole one is taken
                    assert!(done.stock_resources_found);
                    assert_eq!(
                        done.stock_resources,
                        Some(dir.backups().join("stock_resources_001122334455.tar"))
                    );
                    assert!(done.busybox_from_hub.is_none());
                    assert!(done.render_text().contains("found by the Hub's MAC"));
                }
            }
            assert_eq!(
                done.bytes,
                want.iter()
                    .filter(|e| e[1].as_str().unwrap().ends_with("tar -xf - -C /"))
                    .map(|e| e[2].as_u64().unwrap())
                    .sum::<u64>()
            );
            serde_json::to_string(&done).unwrap();
        }
    }

    #[test]
    fn a_device_that_is_not_a_stock_hub_is_refused() {
        let dir = Dir::new("not-a-hub");
        let mut hub = FakeHub::stock();
        hub.machine = "armv7l";
        match run(&mut hub, dir.request(&stock_backup())) {
            Err(e @ RestoreError::NotAHub { .. }) => {
                assert_eq!(e.changed(), Changed::Nothing);
                assert!(e.to_string().contains("armv7l"));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(hub.log.len(), 1);

        let mut hub = FakeHub::stock();
        hub.kernel = "6.18.65-harmony";
        match run(&mut hub, dir.request(&stock_backup())) {
            Err(e @ RestoreError::Kernel6 { .. }) => {
                assert!(e.to_string().contains("Nothing was changed"));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.changed_anything());

        let mut hub = FakeHub::stock();
        hub.kernel = "";
        assert!(matches!(
            run(&mut hub, dir.request(&stock_backup())),
            Err(RestoreError::NoKernel { .. })
        ));
        assert!(!hub.changed_anything());
    }

    #[test]
    fn archives_that_are_not_stock_backups_are_refused_before_the_hub() {
        let dir = Dir::new("not-a-backup");
        let refused = |request: Request| match check(request) {
            Err(e) => {
                assert_eq!(e.changed(), Changed::Nothing);
                assert!(e.to_string().contains("Nothing was changed"), "{e}");
                e
            }
            Ok(_) => panic!("accepted"),
        };
        let request = |backup: PathBuf| Request {
            backup,
            ..dir.request(&stock_backup())
        };

        let e = refused(request(dir.0.join("missing.tar")));
        assert!(matches!(e, RestoreError::BackupMissing { .. }));
        let e = refused(request(dir.write("backup.tar.gz", &[0x1f; 2000])));
        assert!(matches!(e, RestoreError::Compressed { .. }));
        let e = refused(request(dir.write("small.tar", &[0; 500])));
        assert!(
            matches!(e, RestoreError::NotABackup { reason, .. } if reason.contains("500 bytes"))
        );
        let e = refused(request(dir.write("junk.tar", &[b'x'; 4000])));
        assert!(matches!(e, RestoreError::NotABackup { reason, .. } if reason.contains("tar")));
        let other = archive(&[("etc/passwd", &[b'r'; 2000])]);
        let e = refused(request(dir.write("other.tar", &other)));
        assert!(
            matches!(e, RestoreError::NotABackup { reason, .. } if reason.contains("etc/passwd"))
        );
        let mut cut = stock_backup();
        cut.truncate(cut.len() - 1024); // the end blocks gone
        let e = refused(request(dir.write("cut.tar", &cut)));
        assert!(matches!(e, RestoreError::NotABackup { reason, .. } if reason.contains("cut off")));
        let mut cut = stock_backup();
        cut.truncate(2048); // inside a file
        let e = refused(request(dir.write("cut2.tar", &cut)));
        assert!(matches!(e, RestoreError::NotABackup { .. }));

        // a copy of the stock files that holds none, or is cut off
        let e = refused(Request {
            stock_resources: Some(dir.write("copy.tar", &not_a_copy())),
            ..dir.request(&stock_backup())
        });
        assert!(matches!(e, RestoreError::StockCopyUnusable { .. }));
        let mut cut = stock_copy();
        cut.truncate(cut.len() - 512);
        let e = refused(Request {
            stock_resources: Some(dir.write("copy2.tar", &cut)),
            ..dir.request(&stock_backup())
        });
        assert!(matches!(e, RestoreError::StockCopyUnusable { .. }));
        assert!(refused(Request {
            stock_resources: Some(dir.0.join("nowhere.tar")),
            ..dir.request(&stock_backup())
        })
        .to_string()
        .contains("nowhere.tar"));
    }

    #[test]
    fn an_emptied_hub_without_a_copy_of_its_stock_files_is_left_alone() {
        let dir = Dir::new("no-copy");
        let mut hub = FakeHub::new("/cache/bin/busybox", true, true, false);
        match run(&mut hub, dir.request(&emptied_backup())) {
            Err(e @ RestoreError::NoStockFiles { .. }) => {
                let text = e.to_string();
                assert!(text.contains("stock_resources_001122334455.tar"), "{text}");
                assert!(text.contains("Nothing on the Hub was changed"));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.changed_anything());

        // only a copy that holds no stock files: the same
        dir.write("backups/stock_resources_001122334455.tar", &not_a_copy());
        let mut hub = FakeHub::new("/cache/bin/busybox", true, true, false);
        assert!(matches!(
            run(&mut hub, dir.request(&emptied_backup())),
            Err(RestoreError::NoStockFiles { mac: Some(_), .. })
        ));
        assert!(!hub.changed_anything());

        let mut hub = FakeHub::new("/cache/bin/busybox", true, true, false);
        hub.mac = "";
        match run(&mut hub, dir.request(&emptied_backup())) {
            Err(e @ RestoreError::NoStockFiles { mac: None, .. }) => {
                assert!(e.to_string().contains("--stock-resources"));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.changed_anything());

        let mut hub = FakeHub::new("/cache/bin/busybox", true, true, false);
        hub.stock_listing = Some("LINK\n");
        assert!(matches!(
            run(&mut hub, dir.request(&emptied_backup())),
            Err(RestoreError::StockFilesUnreadable { .. })
        ));
        assert!(!hub.changed_anything());
    }

    #[test]
    fn a_hub_with_its_stock_files_needs_no_copy() {
        let dir = Dir::new("has-files");
        let mut hub = FakeHub::stock();
        let done = run(&mut hub, dir.request(&emptied_backup())).unwrap();
        assert!(done.stock_resources.is_none());
        assert!(hub.ran("walk() {"));
        assert!(!hub.ran(MAC_CMD));
    }

    #[test]
    fn no_busybox_stops_before_any_file_changes() {
        let dir = Dir::new("no-busybox");
        let mut hub = FakeHub::new("", false, true, true);
        let request = Request {
            busybox: None,
            ..dir.request(&stock_backup())
        };
        match run(&mut hub, request) {
            Err(e @ RestoreError::NoBusybox { .. }) => {
                assert_eq!(e.changed(), Changed::ProgramsStopped);
                assert!(e.to_string().contains("restart the Hub"));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.ran(CLEAR_CACHE));
        assert!(!hub.log.iter().any(|e| e[0] == "send"));

        // one staged that does not run is removed again
        let mut hub = FakeHub::new("", false, true, true);
        hub.staged_runs = false;
        assert!(matches!(
            run(&mut hub, dir.request(&stock_backup())),
            Err(RestoreError::NoBusybox { .. })
        ));
        assert!(!hub.staged);
        assert!(hub.ran(REMOVE_STAGED));
        assert!(!hub.ran(CLEAR_CACHE));

        // the Hub's cannot be copied to /tmp and none from here runs
        let mut hub = FakeHub::new("/cache/bin/busybox", true, false, true);
        hub.staged_runs = false;
        assert!(matches!(
            run(&mut hub, dir.request(&stock_backup())),
            Err(RestoreError::BusyboxNotCopied { from, .. }) if from == "/cache/bin/busybox"
        ));
        assert!(!hub.ran(CLEAR_CACHE));
    }

    #[test]
    fn a_failed_extraction_says_cache_was_emptied_and_does_not_restart() {
        let dir = Dir::new("tar-fails");
        let mut hub = FakeHub::stock();
        hub.tar_status = 1;
        match run(&mut hub, dir.request(&stock_backup())) {
            Err(e @ RestoreError::Extract { .. }) => {
                assert_eq!(e.changed(), Changed::CacheEmptied);
                let text = e.to_string();
                assert!(
                    text.contains("tar exit status 1: tar: short read"),
                    "{text}"
                );
                assert!(text.contains("Dropbear SSH still runs"));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.ran("touch /etc/tdeenable"));
        assert!(!hub.ran(RESTART));
    }

    #[test]
    fn a_failed_flush_does_not_restart() {
        let dir = Dir::new("sync-fails");
        let mut hub = FakeHub::stock();
        hub.sync_status = 1;
        let e = run(&mut hub, dir.request(&stock_backup())).unwrap_err();
        assert!(matches!(e, RestoreError::Sync { status: Some(1) }));
        assert_eq!(e.changed(), Changed::Written);
        assert!(!hub.ran(RESTART));
    }

    #[test]
    fn a_broken_connection_says_how_far_it_got() {
        let dir = Dir::new("broken");
        for (at, changed) in [
            ("uname -r", Changed::Nothing),
            ("killall", Changed::ProgramsStopped),
            (CLEAR_CACHE, Changed::CacheEmptied),
            ("/tmp/busybox tar -xf", Changed::CacheEmptied),
            ("touch /etc/tdeenable", Changed::Written),
        ] {
            let mut hub = FakeHub::stock();
            hub.broken_at = Some(at);
            let e = run(&mut hub, dir.request(&stock_backup())).unwrap_err();
            assert!(matches!(e, RestoreError::Ssh { .. }), "{at}: {e:?}");
            assert_eq!(e.changed(), changed, "{at}");
            assert!(e.to_string().contains("broke off"));
        }
        // the restart dropping the connection is how it should go (FakeHub::stock breaks there)
        let mut hub = FakeHub::stock();
        assert!(run(&mut hub, dir.request(&stock_backup())).is_ok());
    }

    #[test]
    fn tags() {
        assert_eq!(hub_tag("00:11:22:33:44:55"), "001122334455");
        assert_eq!(hub_tag("00-11-22-AA-BB-CC"), "001122aabbcc");
        assert_eq!(hub_tag("001122aabbcc"), "001122aabbcc");
        assert_eq!(hub_tag("10.0.0.9"), "10.0.0.9");
        assert_eq!(hub_tag("hub.local"), "hub.local");
        assert_eq!(hub_tag("fe80::1%eth0"), "fe80__1_eth0");
        assert_eq!(hub_tag(""), "hub");
    }

    #[test]
    fn the_backups_for_a_hub_in_the_python_tools_order() {
        let dir = Dir::new("find");
        let tar = stock_backup();
        let names = [
            ("stock_hub_backup_20261101_100000.tar", 100),
            ("stock_hub_backup_20261201_100000.tar", 300),
            (LATEST, 300),
            (GOLDEN, 50),
            ("golden_hub_backup_001122334455.tar", 60),
            ("golden_hub_backup_66778899aabb.tar", 70),
            ("hub_backup_001122334455_20261205_101010.tar", 400),
            ("hub_backup_10.0.0.9_20261206_101010.tar", 500),
            ("stock_hub_backup_20261202_100000.tar.part", 600),
            ("stock_hub_backup_20261203_100000.tar.gz", 600),
            ("stock_resources_001122334455.tar", 600),
            ("notes.txt", 600),
        ];
        for (name, secs) in names {
            dir.write_at(&format!("backups/{name}"), &tar, 1_700_000_000 + secs);
        }
        let listed = |hub: Option<&str>| -> Vec<(String, BackupKind)> {
            find_stock_backups(&dir.backups(), hub)
                .into_iter()
                .map(|b| {
                    assert_eq!(b.bytes, tar.len() as u64);
                    (
                        b.path.file_name().unwrap().to_string_lossy().into_owned(),
                        b.kind,
                    )
                })
                .collect()
        };
        assert_eq!(
            listed(Some(MAC)),
            vec![
                (LATEST.to_owned(), BackupKind::Latest),
                (
                    "stock_hub_backup_20261201_100000.tar".to_owned(),
                    BackupKind::Dated
                ),
                (
                    "stock_hub_backup_20261101_100000.tar".to_owned(),
                    BackupKind::Dated
                ),
                (
                    "golden_hub_backup_001122334455.tar".to_owned(),
                    BackupKind::Golden
                ),
                (GOLDEN.to_owned(), BackupKind::Golden),
                (
                    "hub_backup_001122334455_20261205_101010.tar".to_owned(),
                    BackupKind::Rolling
                ),
            ]
        );
        // by address: its own backups, not the other Hubs'
        let by_host = listed(Some("10.0.0.9"));
        assert!(by_host
            .iter()
            .any(|(n, _)| n.starts_with("hub_backup_10.0.0.9_")));
        assert!(!by_host.iter().any(|(n, _)| n.contains("001122334455")));
        // every Hub: all of them
        assert_eq!(listed(None).len(), 8);
        assert_eq!(
            default_backup(&dir.backups(), Some(MAC)),
            Some(dir.backups().join(LATEST))
        );
        assert_eq!(default_backup(&dir.0.join("nowhere"), None), None);
        assert_eq!(
            stock_copies(&dir.backups(), "001122334455"),
            vec![dir.backups().join("stock_resources_001122334455.tar")]
        );
    }

    #[test]
    fn the_commands_as_the_python_tool_has_them() {
        assert_eq!(
            extract_command("/tmp/busybox"),
            "/tmp/busybox tar -xf - -C /"
        );
        assert_eq!(
            sync_command("/tmp/busybox"),
            "/tmp/busybox sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; \
             /tmp/busybox sync 2>/dev/null || /data/sync 2>/dev/null || sync 2>/dev/null || true; \
             rm -f /tmp/busybox 2>/dev/null; sleep 2; /bin/sh -c 'true'"
        );
        assert!(needs_stock_files(&[
            "data/hub.db".to_owned(),
            "data/resources".to_owned()
        ]));
        assert!(!needs_stock_files(&["data/resources/a".to_owned()]));
        assert!(!needs_stock_files(&["data/harmony/VERSION".to_owned()]));
    }
}
