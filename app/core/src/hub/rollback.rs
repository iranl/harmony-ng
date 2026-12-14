//! Back to the stock firmware: a Hub on the Linux 6.18 system gets the partitions the switch
//! backed up (`backups/<hub>-<date>/`, written by [`crate::hub::system`]) written back, over SSH.
//!
//! Port of `tools/rollback_kernel6.py`, command for command: a test replays the Python tool's
//! transcript against the same fake Hub (`tests/fixtures/rollback_kernel6_transcript.py`). The
//! steps:
//!
//! 1. [`RollbackRequest::load`], before the Hub is touched: `kernel.bin`, `kernel2.bin` and
//!    `root.bin` of the backup (a SquashFS), `data.bin` and `cache.bin` of 5 MiB each, or with
//!    `factory_fresh` erased flash in their place (a backup of the old shell tool has neither),
//!    and the static `hub_util` of the Harmony-NG folder ([`hub_util_in`]).
//! 2. [`check_hub`] checks the Hub runs the 6.18 system (`uname -r` has "harmony"). The caller
//!    asks the user here, as the Python tool does.
//! 3. [`start`] copies the images to the Hub's RAM (`/tmp/rb`, each checked with MD5 there),
//!    has them checked by `hub_util restore --dry-run`, then stops Harmony-NG's services (the
//!    CC2544 shares the SPI bus with the flash) and starts `hub_util restore` in its own session:
//!    it makes every flash file system read-only, writes kernel + kernel2, root, data + cache
//!    and restarts the Hub.
//! 4. [`wait_restored`] polls (a new SSH session each time, as the Python tool's `ssh` runs)
//!    with shell builtins only, since the root partition is rewritten under the shell, until the
//!    Hub runs the stock 2.6.31 kernel; a failed or interrupted write is an error that says not to
//!    restart the Hub.
//!
//! [`rollback`] runs the four in a row; [`switch_backups`] lists the backups the app can offer.
//!
//! Differences: the local checks are stricter (`data.bin` and `cache.bin` each 5 MiB, not only
//! together; `kernel.bin` starts with a U-Boot header and `hub_util` is a MIPS program; the Python
//! tool leaves both to the dry run); a boot id that is not hexadecimal is not trusted (the poll
//! then goes by the pid alone); when the start of the restore gets no answer over SSH the wait
//! goes on (the Python tool stops with a traceback, the restore perhaps running); the Hub's
//! answers are kept in [`Started::log`] and the last SSH error of a Hub that no longer answers in
//! [`RolledBack::notes`]. Not ported: the `--reset-host-key` option (the CLI's business) and the
//! question before the write (the caller asks between [`check_hub`] and [`start`]).

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use md5::{Digest, Md5};
use serde::Serialize;
use thiserror::Error;

use crate::hub::system::complete_backup;
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

/// The stock data and cache partitions, each.
pub const STOCK_PART: usize = 0x50_0000;

/// Where the images go on the Hub (RAM).
const DIR: &str = "/tmp/rb";
const IMAGES: &str = "/tmp/rb/kernels.bin /tmp/rb/root.bin /tmp/rb/datacache.bin";
const LOG: &str = "/tmp/rb/log";

const RUN: Duration = Duration::from_secs(600);
const COPY: Duration = Duration::from_secs(900);
/// The start of the restore and each poll.
const ANSWER: Duration = Duration::from_secs(60);
/// The Python tool's `reachable` (`ssh ... true`).
const REACHABLE: Duration = Duration::from_secs(20);
/// How long the wait goes on without a sign of the write (renewed while it writes).
const LIMIT: Duration = Duration::from_secs(600);

/// The static `hub_util` of the Harmony-NG folder: `build/output/kernel6/static` of a checkout,
/// else `kernel6/static` of a release (the Python tool's `--hub-util` default).
pub fn hub_util_in(folder: &Path) -> PathBuf {
    let built = folder
        .join("build")
        .join("output")
        .join("kernel6")
        .join("static")
        .join("hub_util");
    let bundled = folder.join("kernel6").join("static").join("hub_util");
    if !built.is_file() && bundled.is_file() {
        bundled
    } else {
        built
    }
}

/// A switch backup of `host` in `backups`, as [`switch_backups`] lists them.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct SwitchBackup {
    pub dir: PathBuf,
    /// `YYYYmmdd-HHMMSS`, from the folder's name (UTC for the app's backups).
    pub date: String,
}

/// The complete switch backups of `host` (`<host>-YYYYmmdd-HHMMSS` with every partition) in
/// `backups`, newest first. A folder that cannot be read lists nothing.
pub fn switch_backups(backups: &Path, host: &str) -> Vec<SwitchBackup> {
    let prefix = format!("{host}-");
    matching_backups(backups, |name, _| {
        name.strip_prefix(&prefix).map(str::to_owned)
    })
}

/// Both original flat backups and new per-unit folders can outlive DHCP leases.
pub fn unit_backups(backups: &Path, unit: super::unit_id::UnitId) -> Vec<SwitchBackup> {
    find_for_unit(backups, &unit.backup_dir(backups), |other| other == unit)
}

/// Read-only inventory for clients enrolled with a fingerprint rather than a raw unit ID.
pub fn fingerprint_backups(backups: &Path, fingerprint: &str) -> Vec<SwitchBackup> {
    if fingerprint.len() != 32 || !fingerprint.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Vec::new();
    }
    let key = fingerprint.to_ascii_lowercase();
    find_for_unit(backups, &backups.join(format!("hub-{key}")), |unit| {
        unit.fingerprint() == key
    })
}

fn find_for_unit(
    backups: &Path,
    scoped: &Path,
    matches: impl Fn(super::unit_id::UnitId) -> bool,
) -> Vec<SwitchBackup> {
    let by_unit = |dir: &Path| {
        matching_backups(dir, |name, path| {
            let date = name.get(name.len().checked_sub(15)?..)?;
            if !is_date(date) || !matches(super::unit_id::UnitId::from_backup(path)?) {
                return None;
            }
            Some(date.to_owned())
        })
    };
    let mut found = by_unit(scoped);
    found.extend(by_unit(backups));
    found.sort_by(|a, b| b.date.cmp(&a.date));
    found
}

fn matching_backups(
    backups: &Path,
    date_of: impl Fn(&str, &Path) -> Option<String>,
) -> Vec<SwitchBackup> {
    let mut found: Vec<SwitchBackup> = fs::read_dir(backups)
        .map(|entries| {
            entries
                .filter_map(Result::ok)
                .filter_map(|e| {
                    let name = e.file_name().to_string_lossy().into_owned();
                    let dir = e.path();
                    let date = date_of(&name, &dir)?;
                    (is_date(&date) && complete_backup(&dir)).then_some(SwitchBackup { dir, date })
                })
                .collect()
        })
        .unwrap_or_default();
    found.sort_by(|a, b| b.date.cmp(&a.date));
    found
}

fn is_date(text: &str) -> bool {
    let b = text.as_bytes();
    b.len() == 15
        && b[8] == b'-'
        && b[..8].iter().all(u8::is_ascii_digit)
        && b[9..].iter().all(u8::is_ascii_digit)
}

/// What to write back.
#[derive(Debug, Clone)]
pub struct RollbackRequest {
    /// `backups/<hub>-<date>` of the switch.
    pub backup: PathBuf,
    /// The static `hub_util` ([`hub_util_in`]).
    pub hub_util: PathBuf,
    /// For a backup without `data.bin`/`cache.bin`: the data and cache partitions are erased, and
    /// the stock firmware starts like a new Hub.
    pub factory_fresh: bool,
}

impl RollbackRequest {
    /// `backup`, with the `hub_util` of the Harmony-NG folder `folder`.
    pub fn new(backup: &Path, folder: &Path, factory_fresh: bool) -> Self {
        Self {
            backup: backup.to_owned(),
            hub_util: hub_util_in(folder),
            factory_fresh,
        }
    }

    /// Reads the backup and `hub_util` and checks them, before the Hub is touched.
    pub fn load(&self) -> Result<Images, RollbackError> {
        let bk = &self.backup;
        let (kernel, kernel2, root) = (
            bk.join("kernel.bin"),
            bk.join("kernel2.bin"),
            bk.join("root.bin"),
        );
        let missing: Vec<PathBuf> = [&kernel, &kernel2, &root, &self.hub_util]
            .into_iter()
            .filter(|p| !p.is_file())
            .cloned()
            .collect();
        if !missing.is_empty() {
            return Err(RollbackError::Files { missing });
        }
        let bad = |path: &Path, reason: String| RollbackError::BadImage {
            path: path.to_owned(),
            reason,
        };
        let root_image = read(&root)?;
        if !root_image.starts_with(b"hsqs") {
            return Err(bad(&root, "not a SquashFS image".to_owned()));
        }
        let (data, cache) = (bk.join("data.bin"), bk.join("cache.bin"));
        let (datacache, erased) = if data.is_file() && cache.is_file() {
            let mut image = Vec::with_capacity(2 * STOCK_PART);
            for path in [&data, &cache] {
                let part = read(path)?;
                if part.len() != STOCK_PART {
                    return Err(bad(
                        path,
                        format!(
                            "{} bytes, not the {STOCK_PART} of the stock partition",
                            part.len()
                        ),
                    ));
                }
                image.extend(part);
            }
            (image, false)
        } else if self.factory_fresh {
            (vec![0xff; 2 * STOCK_PART], true)
        } else {
            return Err(RollbackError::NoDataCache { backup: bk.clone() });
        };
        let mut kernels = read(&kernel)?;
        if !kernels.starts_with(&[0x27, 0x05, 0x19, 0x56]) {
            return Err(bad(&kernel, "not a U-Boot kernel image".to_owned()));
        }
        kernels.extend(read(&kernel2)?);
        let hub_util = read(&self.hub_util)?;
        if !is_hub_program(&hub_util) {
            return Err(bad(
                &self.hub_util,
                "not a program for the Hub (MIPS32 big-endian)".to_owned(),
            ));
        }
        Ok(Images {
            backup: bk.clone(),
            hub_util,
            kernels,
            root: root_image,
            datacache,
            erased,
        })
    }
}

fn read(path: &Path) -> Result<Vec<u8>, RollbackError> {
    fs::read(path).map_err(|error| RollbackError::Local {
        path: path.to_owned(),
        error,
    })
}

/// The test of [`crate::hub::system`]'s files (a 32-bit big-endian MIPS ELF).
fn is_hub_program(bytes: &[u8]) -> bool {
    bytes.len() >= 20
        && &bytes[..4] == b"\x7fELF"
        && bytes[4] == 1
        && bytes[5] == 2
        && bytes[18..20] == [0, 8]
}

/// The rollback's images, read and checked.
#[derive(Debug, Clone)]
pub struct Images {
    pub backup: PathBuf,
    pub hub_util: Vec<u8>,
    /// `kernel.bin` then `kernel2.bin`.
    pub kernels: Vec<u8>,
    pub root: Vec<u8>,
    /// `data.bin` then `cache.bin`, or erased flash.
    pub datacache: Vec<u8>,
    /// The data and cache partitions are erased (`factory_fresh`, no `data.bin`/`cache.bin`).
    pub erased: bool,
}

/// Where the rollback is, for progress.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Stage {
    Checking,
    /// Copying an image to the Hub's RAM.
    Sending {
        what: &'static str,
        sent: u64,
        total: u64,
    },
    /// `hub_util restore --dry-run`.
    Verifying,
    /// Services stopped, `hub_util restore` started: from here the flash changes.
    Writing,
    /// Waiting for the write (about 15 minutes) and the restart.
    WaitingForHub,
    /// The write goes on: its last line.
    StillWriting(String),
    /// Written, the Hub restarts: its last line.
    Restarting(String),
}

/// The restore started on the Hub: [`wait_restored`] follows it.
#[derive(Debug, Clone, Serialize)]
pub struct Started {
    pub host: String,
    pub backup: PathBuf,
    /// The data and cache partitions are erased.
    pub erased: bool,
    /// The pid of `hub_util restore` and the boot it runs in (empty when not known).
    pub pid: String,
    pub boot: String,
    /// What the Hub answered: the dry run's line, then the restore's first lines.
    pub log: Vec<String>,
    pub notes: Vec<String>,
}

/// The rollback done, or the Hub no longer answering.
#[derive(Debug, Clone, Serialize)]
pub struct RolledBack {
    pub host: String,
    pub backup: PathBuf,
    pub erased: bool,
    /// The stock kernel the Hub runs; `None` when it no longer answered over SSH.
    pub kernel: Option<String>,
    pub log: Vec<String>,
    pub notes: Vec<String>,
}

impl Output for RolledBack {
    fn render_text(&self) -> String {
        let mut text = match &self.kernel {
            Some(kernel) => format!(
                "{} runs the stock firmware again (kernel {kernel}), from the backup {}{}",
                self.host,
                self.backup.display(),
                if self.erased {
                    ", data and cache erased: it starts like a new Hub."
                } else {
                    ": as it was at the switch (what changed since is gone)."
                }
            ),
            None => "The Hub does not answer over SSH: the write may still be running (do not cut \
                     the power), or the stock firmware of the backup does not run SSH on this \
                     network. Check its light; the serial console shows the boot."
                .to_owned(),
        };
        for note in &self.notes {
            text.push_str(&format!("\nNote: {note}"));
        }
        text
    }
}

/// Why the rollback stopped. Each says what was changed and what to do.
#[derive(Debug, Error)]
pub enum RollbackError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error(
        "files of the rollback not found: {}. Nothing was changed",
        list(missing)
    )]
    Files { missing: Vec<PathBuf> },

    #[error("{} is {reason}. Nothing was changed", path.display())]
    BadImage { path: PathBuf, reason: String },

    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    #[error(
        "{} has no data.bin/cache.bin (a backup of the old shell tool). --factory-fresh erases \
         the data instead: the stock firmware then starts like a new Hub. Nothing was changed",
        backup.display()
    )]
    NoDataCache { backup: PathBuf },

    #[error("the Hub runs kernel {0}, not the Linux 6.18 system: nothing to roll back. Nothing was changed")]
    NotOn618(String),

    #[error("on the Hub, {what}: {detail}. Nothing was written to the flash")]
    Command { what: String, detail: String },

    #[error(
        "{0} on the Hub does not match the file on this computer. Nothing was written to the flash"
    )]
    Mismatch(String),

    #[error(
        "hub_util restore --dry-run refused the images: {0}. Nothing was written to the flash \
         (the copies in /tmp/rb go with the next restart)"
    )]
    DryRun(String),

    #[error(
        "hub_util restore failed or ended during the write ({0}): the flash is incomplete. Do \
         not restart or unplug the Hub: run the rollback again now, while the 6.18 system still \
         answers (else the serial console, docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)"
    )]
    Stopped(String),

    #[error(
        "the Hub still runs the 6.18 system: the restore did not happen ({}). See /tmp/rb/log \
         on the Hub or run it by hand. Harmony-NG's services were stopped for it: a restart of \
         the Hub brings them back",
        if .0.is_empty() { "no log" } else { .0.as_str() }
    )]
    NotStarted(String),

    #[error(
        "the Hub restarted and runs the 6.18 system; the restore's log is gone, so it did not \
         finish. Run the rollback again"
    )]
    NoLog,

    #[error(
        "the stock firmware is written, but the Hub did not restart: unplug it and plug it in \
         again"
    )]
    NotRestarted,
}

fn list(paths: &[PathBuf]) -> String {
    paths
        .iter()
        .map(|p| p.display().to_string())
        .collect::<Vec<_>>()
        .join(", ")
}

impl RollbackError {
    /// Whether the flash may have changed: the write began. (A refusal before it did not.)
    pub fn flash_changed(&self) -> bool {
        matches!(self, Self::Stopped(_) | Self::NoLog | Self::NotRestarted)
    }
}

fn md5_hex(bytes: &[u8]) -> String {
    let digest = Md5::digest(bytes);
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

/// The Hub over SSH, with the Python tool's `Hub` methods.
struct Hub<'a> {
    remote: &'a mut dyn Remote,
}

impl Hub<'_> {
    /// A command that must succeed (`check=True`); its output.
    fn run(&mut self, command: &str) -> Result<String, RollbackError> {
        let out = self.remote.exec(command, b"", RUN)?;
        if !out.success() {
            return Err(RollbackError::Command {
                what: command.chars().take(80).collect(),
                detail: failure(&out),
            });
        }
        Ok(out.stdout_text())
    }

    /// Copies `data` to `path` on the Hub and checks its MD5 there.
    fn push(
        &mut self,
        data: &[u8],
        path: &str,
        what: &'static str,
        progress: &mut dyn FnMut(Stage),
    ) -> Result<(), RollbackError> {
        let total = data.len() as u64;
        let out = self
            .remote
            .exec_input(&format!("cat > '{path}'"), data, COPY, &mut |sent| {
                progress(Stage::Sending { what, sent, total })
            })?;
        if !out.success() {
            return Err(RollbackError::Command {
                what: format!("copying to {path}"),
                detail: failure(&out),
            });
        }
        let hub = self.run(&format!("md5sum '{path}'"))?;
        if hub.split_whitespace().next() != Some(md5_hex(data).as_str()) {
            return Err(RollbackError::Mismatch(path.to_owned()));
        }
        Ok(())
    }
}

fn failure(out: &crate::hub_ssh::Output) -> String {
    if out.stderr_text().is_empty() {
        out.status.map_or_else(
            || "no exit status".to_owned(),
            |s| format!("exit status {s}"),
        )
    } else {
        out.stderr_text()
    }
}

/// `key=value` lines of a command's output (the Python tool's `keyvals`: a later key wins).
fn keyvals(out: &str) -> HashMap<String, String> {
    out.lines()
        .filter_map(|line| line.split_once('='))
        .filter(|(key, _)| is_identifier(key))
        .map(|(k, v)| (k.to_owned(), v.to_owned()))
        .collect()
}

fn is_identifier(text: &str) -> bool {
    let mut chars = text.chars();
    chars.next().is_some_and(|c| c.is_alphabetic() || c == '_')
        && chars.all(|c| c.is_alphanumeric() || c == '_')
}

/// The restore's start: services off, `hub_util restore` in its own session (the SSH server dies
/// once its root file system is overwritten). Its pid (the shell writes its own, then becomes
/// hub_util) and the boot id let the wait ask the kernel whether it still runs.
fn launch_cmd() -> String {
    format!(
        "touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); do kill -9 $p; done; \
         killall -15 hub_rf 2>/dev/null; sleep 1; killall -9 hub_rf hub_btstack hub_daemon 2>/dev/null; sleep 2; \
         setsid sh -c 'echo $$ > {DIR}/pid; exec {DIR}/hub_util restore {IMAGES}' > {LOG} 2>&1 < /dev/null & \
         sleep 5; echo \"pid=$(cat {DIR}/pid 2>/dev/null)\"; \
         echo \"boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)\"; cat {LOG}"
    )
}

/// Whether `hub_util restore` still runs and what its log says, read with shell builtins only
/// (read, [, case, echo, $((...))): while the root partition is rewritten, nothing may be loaded
/// from it. The boot id keeps a pid of another boot from counting; without a pid, ps. `nolog=1`
/// when the log is gone (the Hub restarted). `hub_util restore` goes on after a failed part and
/// still ends "written": its error line is kept as `err=`.
fn poll_cmd(pid: &str, boot: &str) -> String {
    let alive = if !pid.is_empty() && pid.bytes().all(|b| b.is_ascii_digit()) {
        let same_boot = if boot.is_empty() {
            String::new()
        } else {
            format!(
                "b=\"\"; read b < /proc/sys/kernel/random/boot_id 2>/dev/null; [ \"$b\" = \"{boot}\" ] && "
            )
        };
        format!("if {same_boot}[ -d /proc/{pid} ]; then echo state=run; else echo state=gone; fi")
    } else {
        "if [ \"$(ps | grep -c '[r]b/hub_util restore')\" != 0 ]; then echo state=run; \
         else echo state=gone; fi"
            .to_owned()
    };
    let logread = format!(
        "if [ -f {LOG} ]; then w=0; l=\"\"; e=\"\"; while IFS= read -r x; do l=\"$x\"; \
         case \"$x\" in \"restore: writing\"*) w=$((w + 1));; \
         \"restore: kernels:\"*|\"restore: root:\"*|\"restore: data + cache:\"*) e=\"$x\";; esac; \
         done < {LOG}; echo \"wrote=$w\"; echo \"last=$l\"; echo \"err=$e\"; else echo nolog=1; fi"
    );
    format!("{alive}; echo \"rel=$(uname -r 2>/dev/null)\"; {logread}")
}

/// What a poll says (the Python tool's `restore_state`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Restore {
    /// On the stock kernel.
    Done,
    /// Everything written, the Hub restarts (whether or not it is still there).
    Restarting,
    Writing,
    /// Ended during the write on the 6.18 system, or a part failed.
    Stopped,
    /// Ended having written nothing.
    NotStarted,
    /// The Hub runs the 6.18 system without the log: it restarted.
    NoLog,
    /// No answer.
    Unknown,
}

/// From [`poll_cmd`]'s output: the state, and the kernel (done), the error line (a part failed)
/// or the log's last line.
fn restore_state(out: &str) -> (Restore, String) {
    let kv = keyvals(out);
    let get = |k: &str| kv.get(k).map_or("", |v| v.trim());
    let (rel, last) = (get("rel"), get("last"));
    if rel.starts_with("2.6.31") {
        return (Restore::Done, rel.to_owned());
    }
    let Some(state) = kv.get("state") else {
        return (Restore::Unknown, String::new());
    };
    let err = get("err");
    if !err.is_empty() {
        // a part failed: the flash is incomplete whatever the last line says
        let still = state == "run" && !last.starts_with("restore: written");
        return (
            if still {
                Restore::Writing
            } else {
                Restore::Stopped
            },
            err.to_owned(),
        );
    }
    if last.starts_with("restore: written") {
        return (Restore::Restarting, last.to_owned());
    }
    if state == "run" {
        return (Restore::Writing, last.to_owned());
    }
    if kv.contains_key("nolog") {
        return (Restore::NoLog, String::new());
    }
    if !matches!(get("wrote"), "" | "0") {
        return (Restore::Stopped, last.to_owned());
    }
    (Restore::NotStarted, last.to_owned())
}

/// Checks the Hub runs the 6.18 system; its kernel. Nothing changes.
pub fn check_hub(
    remote: &mut dyn Remote,
    progress: &mut dyn FnMut(Stage),
) -> Result<String, RollbackError> {
    progress(Stage::Checking);
    let uname = Hub { remote }.run("uname -r")?;
    if !uname.contains("harmony") {
        return Err(RollbackError::NotOn618(uname.trim().to_owned()));
    }
    Ok(uname.trim().to_owned())
}

/// The images to the Hub's RAM, the dry run, then `hub_util restore` started: from here the
/// flash changes, and the Hub must keep its power until [`wait_restored`] ends. Call
/// [`check_hub`] first (and ask the user).
pub fn start(
    remote: &mut dyn Remote,
    images: &Images,
    progress: &mut dyn FnMut(Stage),
) -> Result<Started, RollbackError> {
    let host = remote.host().to_owned();
    let mut hub = Hub { remote };
    hub.run(&format!("rm -rf {DIR} && mkdir -p {DIR}"))?;
    hub.push(
        &images.hub_util,
        &format!("{DIR}/hub_util"),
        "hub_util",
        progress,
    )?;
    hub.push(
        &images.kernels,
        &format!("{DIR}/kernels.bin"),
        "the kernels",
        progress,
    )?;
    hub.push(
        &images.root,
        &format!("{DIR}/root.bin"),
        "the root file system",
        progress,
    )?;
    hub.push(
        &images.datacache,
        &format!("{DIR}/datacache.bin"),
        if images.erased {
            "the erased data and cache"
        } else {
            "the data and cache"
        },
        progress,
    )?;
    progress(Stage::Verifying);
    let dry = hub.remote.exec(
        &format!("chmod 755 {DIR}/hub_util && {DIR}/hub_util restore --dry-run {IMAGES}"),
        b"",
        RUN,
    )?;
    if !dry.success() {
        return Err(RollbackError::DryRun(failure(&dry)));
    }
    let mut log: Vec<String> = dry.stdout_text().lines().map(str::to_owned).collect();
    let mut notes = Vec::new();

    progress(Stage::Writing);
    let out = match hub.remote.exec(&launch_cmd(), b"", ANSWER) {
        Ok(out) => out.stdout_text(),
        Err(e) => {
            notes.push(format!(
                "the start of the restore got no answer ({e}): it may be writing all the same"
            ));
            String::new()
        }
    };
    let kv = keyvals(&out);
    let pid = kv.get("pid").cloned().unwrap_or_default();
    let boot = kv
        .get("boot")
        .filter(|b| b.bytes().all(|c| c.is_ascii_hexdigit() || c == b'-'))
        .cloned()
        .unwrap_or_default();
    log.extend(
        out.lines()
            .filter(|l| !l.starts_with("pid=") && !l.starts_with("boot="))
            .map(str::to_owned),
    );
    Ok(Started {
        host,
        backup: images.backup.clone(),
        erased: images.erased,
        pid,
        boot,
        log,
        notes,
    })
}

/// Follows the restore to the stock firmware: 16 MB of NOR take about 15 minutes. `connect`
/// makes a new SSH session (the restart cuts each); `sleep` waits and `now` tells the time (both
/// fakes in tests). Ends with the stock kernel, or `kernel: None` when the Hub stopped answering
/// for 10 minutes (as the Python tool, not an error: the stock firmware may run without SSH here).
pub fn wait_restored(
    connect: &mut dyn FnMut() -> Result<Box<dyn Remote>, SshError>,
    started: Started,
    sleep: &mut dyn FnMut(Duration),
    now: &dyn Fn() -> Instant,
    progress: &mut dyn FnMut(Stage),
) -> Result<RolledBack, RollbackError> {
    progress(Stage::WaitingForHub);
    let poll = poll_cmd(&started.pid, &started.boot);
    let mut result = RolledBack {
        host: started.host,
        backup: started.backup,
        erased: started.erased,
        kernel: None,
        log: started.log,
        notes: started.notes,
    };
    sleep(Duration::from_secs(60));
    let mut end = now() + LIMIT;
    let mut state = Restore::Unknown;
    let mut last_error: Option<SshError> = None;
    while now() < end {
        match reachable(connect, &mut last_error) {
            // an earlier "restarting" no longer holds: the Hub may be booting
            None => state = Restore::Unknown,
            Some(mut remote) => {
                let out = match remote.exec(&poll, b"", ANSWER) {
                    Ok(out) => out.stdout_text(),
                    // the restart cut the session: ask again
                    Err(SshError::Timeout { .. }) => {
                        state = Restore::Unknown;
                        continue;
                    }
                    Err(_) => String::new(),
                };
                let (s, info) = restore_state(&out);
                state = s;
                match state {
                    Restore::Done => {
                        result.kernel = Some(info);
                        return Ok(result);
                    }
                    Restore::Writing => {
                        progress(Stage::StillWriting(info));
                        end = now() + LIMIT;
                    }
                    // no new limit: the restart must come
                    Restore::Restarting => progress(Stage::Restarting(info)),
                    Restore::Stopped => return Err(RollbackError::Stopped(info)),
                    Restore::NotStarted => return Err(RollbackError::NotStarted(info)),
                    Restore::NoLog => return Err(RollbackError::NoLog),
                    Restore::Unknown => {}
                }
            }
        }
        sleep(Duration::from_secs(10));
    }
    if state == Restore::Restarting {
        return Err(RollbackError::NotRestarted);
    }
    if let Some(e) = last_error {
        result.notes.push(format!("the last SSH attempt: {e}"));
    }
    Ok(result)
}

/// A session that answers `true` (the Python tool's `reachable`), or `None`.
fn reachable(
    connect: &mut dyn FnMut() -> Result<Box<dyn Remote>, SshError>,
    last_error: &mut Option<SshError>,
) -> Option<Box<dyn Remote>> {
    match connect() {
        Ok(mut remote) => match remote.exec("true", b"", REACHABLE) {
            Ok(out) if out.success() => {
                *last_error = None;
                Some(remote)
            }
            Ok(_) => None,
            Err(e) => {
                *last_error = Some(e);
                None
            }
        },
        Err(e) => {
            *last_error = Some(e);
            None
        }
    }
}

/// The whole rollback, for a caller that asked the user already: [`RollbackRequest::load`],
/// [`check_hub`], [`start`] and [`wait_restored`]. `remote` is a session with the Hub; `connect`
/// makes the new ones of the wait.
pub fn rollback(
    remote: &mut dyn Remote,
    connect: &mut dyn FnMut() -> Result<Box<dyn Remote>, SshError>,
    request: &RollbackRequest,
    sleep: &mut dyn FnMut(Duration),
    now: &dyn Fn() -> Instant,
    progress: &mut dyn FnMut(Stage),
) -> Result<RolledBack, RollbackError> {
    let images = request.load()?;
    check_hub(remote, progress)?;
    let started = start(remote, &images, progress)?;
    wait_restored(connect, started, sleep, now, progress)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::cell::{Cell, RefCell};
    use std::collections::VecDeque;
    use std::io::Write;
    use std::rc::Rc;

    // the backup, the same in tests/fixtures/rollback_kernel6_transcript.py
    fn kernel() -> Vec<u8> {
        let mut k = vec![0x27, 0x05, 0x19, 0x56];
        k.extend(vec![0u8; 1996]);
        k
    }
    fn kernel2() -> Vec<u8> {
        b"kernel2".repeat(100)
    }
    fn root() -> Vec<u8> {
        let mut r = b"hsqs".to_vec();
        r.extend(vec![0u8; 3000]);
        r
    }
    fn hub_util() -> Vec<u8> {
        let mut b = b"\x7fELF\x01\x02\x01".to_vec();
        b.extend(vec![0u8; 11]);
        b.extend([0, 8]);
        b.extend(vec![0u8; 44]);
        b
    }

    const ON_618: &str = "6.18.65-harmony";
    const PID: &str = "1234";
    const BOOT: &str = "6f1c2b9e-0d4a-4c1e-9b7a-3e5f2d8c1a40";
    const DRY_RUN: &str = "restore: kernels 2700, root 3004, data + cache 10485760 bytes: valid\n";
    const STOCK: &str = "state=gone\nrel=2.6.31\nnolog=1\n";

    fn launch() -> String {
        format!("pid={PID}\nboot={BOOT}\n{DRY_RUN}restore: writing the kernels\n")
    }

    fn poll(state: &str, rel: &str, wrote: u32, last: &str, err: &str) -> Step {
        Step::Answer(format!(
            "state={state}\nrel={rel}\nwrote={wrote}\nlast={last}\nerr={err}\n"
        ))
    }

    /// What the Hub answers to each reachability check + poll, in order.
    #[derive(Debug, Clone)]
    enum Step {
        Answer(String),
        /// The check fails.
        Down,
        /// The poll does not answer.
        Timeout,
    }

    /// The scripts of the Python recorder.
    fn script(name: &str) -> Vec<Step> {
        match name {
            "backup" => vec![
                poll("run", ON_618, 1, "restore: writing the kernels", ""),
                poll(
                    "run",
                    ON_618,
                    3,
                    "restore: writing data + cache (the longest part)",
                    "",
                ),
                poll("run", ON_618, 3, "restore: written, restarting", ""),
                Step::Down,
                Step::Answer(STOCK.into()),
            ],
            "factory_fresh" => vec![
                poll("run", ON_618, 2, "restore: writing root", ""),
                Step::Answer(String::new()),
                Step::Timeout,
                poll("gone", ON_618, 3, "restore: written, restarting", ""),
                Step::Down,
                Step::Down,
                Step::Answer(STOCK.into()),
            ],
            _ => unreachable!(),
        }
    }

    /// The fake Hub of `tests/fixtures/rollback_kernel6_transcript.py`: the same answers.
    struct State {
        log: Vec<serde_json::Value>,
        sent: HashMap<String, Vec<u8>>,
        script: VecDeque<Step>,
        kernel: &'static str,
        dry_run: Result<String, String>,
        launch: Option<String>,
    }

    #[derive(Clone)]
    struct Fake(Rc<RefCell<State>>);

    impl Fake {
        fn new(script: Vec<Step>) -> Self {
            Self(Rc::new(RefCell::new(State {
                log: Vec::new(),
                sent: HashMap::new(),
                script: script.into(),
                kernel: ON_618,
                dry_run: Ok(DRY_RUN.to_owned()),
                launch: Some(launch()),
            })))
        }

        fn log(&self) -> Vec<serde_json::Value> {
            self.0.borrow().log.clone()
        }

        fn ran(&self, start: &str) -> bool {
            self.0
                .borrow()
                .log
                .iter()
                .any(|e| e[0] != "sleep" && e[1].as_str().is_some_and(|c| c.starts_with(start)))
        }

        fn connect(&self) -> impl FnMut() -> Result<Box<dyn Remote>, SshError> {
            let fake = self.clone();
            move || Ok(Box::new(fake.clone()) as Box<dyn Remote>)
        }
    }

    fn answer(stdout: impl Into<String>) -> Result<Answer, SshError> {
        Ok(Answer {
            status: Some(0),
            stdout: stdout.into().into_bytes(),
            stderr: Vec::new(),
        })
    }

    impl Remote for Fake {
        fn exec(&mut self, cmd: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            let mut s = self.0.borrow_mut();
            if let Some(rest) = cmd.strip_prefix("cat > '") {
                s.log.push(serde_json::json!(["send", cmd, input.len()]));
                s.sent
                    .insert(rest.trim_end_matches('\'').to_owned(), input.to_vec());
                return answer("");
            }
            s.log.push(serde_json::json!(["run", cmd]));
            if cmd == "uname -r" {
                return answer(format!("{}\n", s.kernel));
            }
            if cmd == "true" {
                if matches!(s.script.front(), Some(Step::Down)) {
                    s.script.pop_front();
                    return Ok(Answer {
                        status: Some(255),
                        stdout: Vec::new(),
                        stderr: b"ssh: connect to host 10.0.0.9 port 22: refused".to_vec(),
                    });
                }
                return answer("");
            }
            if let Some(rest) = cmd.strip_prefix("md5sum '") {
                let path = &rest[..rest.find('\'').unwrap()];
                return answer(
                    s.sent
                        .get(path)
                        .map(|d| format!("{}  {path}\n", md5_hex(d)))
                        .unwrap_or_default(),
                );
            }
            if cmd.starts_with("chmod 755 /tmp/rb/hub_util && /tmp/rb/hub_util restore --dry-run") {
                return match &s.dry_run {
                    Ok(out) => answer(out.clone()),
                    Err(err) => Ok(Answer {
                        status: Some(1),
                        stdout: Vec::new(),
                        stderr: err.clone().into_bytes(),
                    }),
                };
            }
            if cmd.starts_with("touch /tmp/harmony_stop;") {
                return match &s.launch {
                    Some(out) => answer(out.clone()),
                    None => Err(SshError::Broken {
                        host: "10.0.0.9".into(),
                        reason: "closed".into(),
                    }),
                };
            }
            if cmd.starts_with("if ") {
                return match s
                    .script
                    .pop_front()
                    .expect("a poll the script has no step for")
                {
                    Step::Answer(out) => answer(out),
                    Step::Timeout => Err(SshError::Timeout {
                        host: "10.0.0.9".into(),
                        what: "a command".into(),
                        after: ANSWER,
                    }),
                    Step::Down => panic!("a poll where the Hub is down"),
                };
            }
            answer("")
        }

        fn exec_to(
            &mut self,
            _: &str,
            _: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            unreachable!("the rollback reads nothing back")
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    struct Dir(PathBuf);

    impl Dir {
        fn new(name: &str) -> Self {
            let d =
                std::env::temp_dir().join(format!("hng-rollback-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&d);
            fs::create_dir_all(&d).unwrap();
            Self(d)
        }

        /// A switch backup (with data.bin and cache.bin unless `old`), and hub_util.
        fn backup(&self, old: bool) -> RollbackRequest {
            let bk = self.0.join("backups").join("10.0.0.9-20261211-090000");
            fs::create_dir_all(&bk).unwrap();
            let mut files = vec![
                ("kernel.bin", kernel()),
                ("kernel2.bin", kernel2()),
                ("root.bin", root()),
                ("mfg.bin", b"mfg".repeat(100)),
            ];
            if !old {
                files.push(("data.bin", vec![0xd0; STOCK_PART]));
                files.push(("cache.bin", vec![0xca; STOCK_PART]));
            }
            for (name, data) in files {
                fs::write(bk.join(name), data).unwrap();
            }
            let hub_util_path = self.0.join("hub_util");
            fs::write(&hub_util_path, hub_util()).unwrap();
            RollbackRequest {
                backup: bk,
                hub_util: hub_util_path,
                factory_fresh: old,
            }
        }
    }

    impl Drop for Dir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    /// The whole rollback against `hub`, with a fake clock moved by the sleeps (logged).
    fn run(hub: &Fake, request: &RollbackRequest) -> Result<RolledBack, RollbackError> {
        let clock = Cell::new(Instant::now());
        let log = hub.0.clone();
        let mut connect = hub.connect();
        rollback(
            &mut hub.clone(),
            &mut connect,
            request,
            &mut |d| {
                log.borrow_mut()
                    .log
                    .push(serde_json::json!(["sleep", d.as_secs()]));
                clock.set(clock.get() + d);
            },
            &|| clock.get(),
            &mut |_| {},
        )
    }

    #[test]
    fn the_rollback_sends_what_the_python_tool_sends() {
        let fixture: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/rollback_kernel6_transcript.json"
        ))
        .unwrap();
        for name in ["backup", "factory_fresh"] {
            let dir = Dir::new(name);
            let request = dir.backup(name == "factory_fresh");
            let hub = Fake::new(script(name));
            let done = run(&hub, &request).unwrap_or_else(|e| panic!("{name}: {e}"));
            assert_eq!(done.kernel.as_deref(), Some("2.6.31"), "{name}");
            let log = hub.log();
            let want = fixture[name].as_array().unwrap();
            for (i, (got, want)) in log.iter().zip(want).enumerate() {
                assert_eq!(got, want, "{name}: entry {i} differs");
            }
            assert_eq!(log.len(), want.len(), "{name}: not as many entries");
            assert!(hub.0.borrow().script.is_empty(), "{name}: steps left");

            let state = hub.0.borrow();
            let datacache = &state.sent["/tmp/rb/datacache.bin"];
            assert_eq!(datacache.len(), 2 * STOCK_PART);
            if name == "factory_fresh" {
                assert!(done.erased);
                assert!(datacache.iter().all(|&b| b == 0xff));
            } else {
                assert!(!done.erased);
                assert!(datacache[..STOCK_PART].iter().all(|&b| b == 0xd0));
                assert!(datacache[STOCK_PART..].iter().all(|&b| b == 0xca));
            }
            let mut kernels = kernel();
            kernels.extend(kernel2());
            assert_eq!(state.sent["/tmp/rb/kernels.bin"], kernels);
            assert_eq!(state.sent["/tmp/rb/root.bin"], root());
            assert_eq!(state.sent["/tmp/rb/hub_util"], hub_util());
            assert_eq!(
                done.log,
                [
                    DRY_RUN.trim_end(),
                    DRY_RUN.trim_end(),
                    "restore: writing the kernels"
                ]
            );
            assert!(done.render_text().contains("runs the stock firmware again"));
        }
    }

    /// A refusal before the Hub: nothing was sent to it, not even `uname -r`.
    fn refused(request: &RollbackRequest) -> RollbackError {
        let hub = Fake::new(Vec::new());
        let e = run(&hub, request).unwrap_err();
        assert!(hub.log().is_empty(), "{e}: {:?}", hub.log());
        assert!(e.to_string().contains("Nothing was changed"), "{e}");
        assert!(!e.flash_changed());
        e
    }

    #[test]
    fn a_backup_that_is_not_whole_is_refused_before_the_hub() {
        let dir = Dir::new("incomplete");
        let request = dir.backup(false);
        fs::remove_file(request.backup.join("kernel2.bin")).unwrap();
        fs::remove_file(&request.hub_util).unwrap();
        match refused(&request) {
            RollbackError::Files { missing } => assert_eq!(
                missing,
                [request.backup.join("kernel2.bin"), request.hub_util.clone()]
            ),
            other => panic!("{other:?}"),
        }

        // no data.bin/cache.bin (the old shell tool): only with factory_fresh
        let dir = Dir::new("old");
        let mut request = dir.backup(true);
        request.factory_fresh = false;
        let e = refused(&request);
        assert!(matches!(e, RollbackError::NoDataCache { .. }));
        assert!(e.to_string().contains("--factory-fresh"));
        // data.bin without cache.bin is the same
        fs::write(request.backup.join("data.bin"), vec![0; STOCK_PART]).unwrap();
        assert!(matches!(
            refused(&request),
            RollbackError::NoDataCache { .. }
        ));
    }

    #[test]
    fn images_that_are_not_right_are_refused_before_the_hub() {
        let dir = Dir::new("bad");
        let request = dir.backup(false);
        let bad = |request: &RollbackRequest, file: &str| match refused(request) {
            RollbackError::BadImage { path, .. } => assert!(path.ends_with(file), "{path:?}"),
            other => panic!("{file}: {other:?}"),
        };
        // data.bin one byte short, cache.bin one byte long: 10 MiB together, still refused
        fs::write(request.backup.join("data.bin"), vec![0; STOCK_PART - 1]).unwrap();
        fs::write(request.backup.join("cache.bin"), vec![0; STOCK_PART + 1]).unwrap();
        bad(&request, "data.bin");
        fs::write(request.backup.join("data.bin"), vec![0; STOCK_PART]).unwrap();
        bad(&request, "cache.bin");
        fs::write(request.backup.join("cache.bin"), vec![0; STOCK_PART]).unwrap();

        fs::write(request.backup.join("root.bin"), b"not squashfs").unwrap();
        bad(&request, "root.bin");
        fs::write(request.backup.join("root.bin"), root()).unwrap();
        fs::write(request.backup.join("kernel.bin"), b"not a kernel").unwrap();
        bad(&request, "kernel.bin");
        fs::write(request.backup.join("kernel.bin"), kernel()).unwrap();
        fs::write(&request.hub_util, b"#!/bin/sh\n").unwrap();
        bad(&request, "hub_util");
        fs::write(&request.hub_util, hub_util()).unwrap();
        assert!(request.load().is_ok());
    }

    #[test]
    fn a_hub_not_on_6_18_is_refused_before_anything() {
        let dir = Dir::new("stock");
        let hub = Fake::new(Vec::new());
        hub.0.borrow_mut().kernel = "2.6.31";
        let e = run(&hub, &dir.backup(false)).unwrap_err();
        assert!(
            matches!(&e, RollbackError::NotOn618(k) if k == "2.6.31"),
            "{e}"
        );
        assert!(e.to_string().contains("Nothing was changed"));
        assert_eq!(hub.log(), [serde_json::json!(["run", "uname -r"])]);
    }

    #[test]
    fn a_refused_dry_run_writes_nothing() {
        let dir = Dir::new("dry");
        let hub = Fake::new(Vec::new());
        hub.0.borrow_mut().dry_run =
            Err("restore: the images do not match the partitions".to_owned());
        let e = run(&hub, &dir.backup(false)).unwrap_err();
        assert!(
            matches!(&e, RollbackError::DryRun(d) if d.contains("do not match the partitions")),
            "{e}"
        );
        assert!(e.to_string().contains("Nothing was written to the flash"));
        assert!(!e.flash_changed());
        assert!(!hub.ran("touch /tmp/harmony_stop"), "services stopped");
        assert!(!hub.ran("setsid"));

        // an image that does not arrive whole: no dry run either
        struct Corrupt(Fake);
        impl Remote for Corrupt {
            fn exec(&mut self, c: &str, i: &[u8], t: Duration) -> Result<Answer, SshError> {
                if c == "md5sum '/tmp/rb/root.bin'" {
                    self.0
                         .0
                        .borrow_mut()
                        .log
                        .push(serde_json::json!(["run", c]));
                    return answer("00000000000000000000000000000000  /tmp/rb/root.bin\n");
                }
                self.0.exec(c, i, t)
            }
            fn exec_to(
                &mut self,
                c: &str,
                o: &mut dyn Write,
                t: Duration,
                p: &mut dyn FnMut(u64),
            ) -> Result<(Option<u32>, Vec<u8>), SshError> {
                self.0.exec_to(c, o, t, p)
            }
            fn host(&self) -> &str {
                "10.0.0.9"
            }
        }
        let fake = Fake::new(Vec::new());
        let images = dir.backup(false).load().unwrap();
        let e = start(&mut Corrupt(fake.clone()), &images, &mut |_| {}).unwrap_err();
        assert!(matches!(&e, RollbackError::Mismatch(p) if p == "/tmp/rb/root.bin"));
        assert!(!fake.ran("chmod 755 /tmp/rb/hub_util"));
        assert!(!fake.ran("touch /tmp/harmony_stop"));
    }

    fn started() -> Started {
        Started {
            host: "10.0.0.9".into(),
            backup: PathBuf::from("b"),
            erased: false,
            pid: PID.into(),
            boot: BOOT.into(),
            log: Vec::new(),
            notes: Vec::new(),
        }
    }

    /// [`wait_restored`] against a script, with a fake clock; the clock's minutes at the end.
    fn wait(steps: Vec<Step>) -> (Result<RolledBack, RollbackError>, Fake, u64) {
        let hub = Fake::new(steps);
        let start = Instant::now();
        let clock = Cell::new(start);
        let mut connect = hub.connect();
        let r = wait_restored(
            &mut connect,
            started(),
            &mut |d| clock.set(clock.get() + d),
            &|| clock.get(),
            &mut |_| {},
        );
        let minutes = (clock.get() - start).as_secs() / 60;
        (r, hub, minutes)
    }

    #[test]
    fn a_write_that_fails_or_stops_says_not_to_restart() {
        // a part failed: the flash is incomplete, though hub_util went on to the end
        let (r, _, _) = wait(vec![poll(
            "gone",
            ON_618,
            3,
            "restore: written, restarting",
            "restore: root: write failed at 0x40000",
        )]);
        let e = r.unwrap_err();
        assert!(matches!(&e, RollbackError::Stopped(i) if i.contains("root: write failed")));
        assert!(e.to_string().contains("Do not restart or unplug"));
        assert!(e.flash_changed());
        // a failed part while it still runs is still writing
        let (r, _, _) = wait(vec![
            poll(
                "run",
                ON_618,
                1,
                "restore: writing root",
                "restore: kernels: erase failed",
            ),
            Step::Answer(STOCK.into()),
        ]);
        assert_eq!(r.unwrap().kernel.as_deref(), Some("2.6.31"));
        // ended during the write
        let (r, _, _) = wait(vec![poll("gone", ON_618, 2, "restore: writing root", "")]);
        assert!(matches!(r, Err(RollbackError::Stopped(i)) if i == "restore: writing root"));
    }

    #[test]
    fn a_restore_that_did_not_happen_or_did_not_finish() {
        let (r, _, _) = wait(vec![poll(
            "gone",
            ON_618,
            0,
            "restore: cannot make /data read-only: busy",
            "",
        )]);
        let e = r.unwrap_err();
        assert!(matches!(&e, RollbackError::NotStarted(i) if i.contains("read-only")));
        assert!(!e.flash_changed());
        let (r, _, _) = wait(vec![Step::Answer(
            "state=gone\nrel=6.18.65-harmony\nwrote=0\nlast=\nerr=\n".into(),
        )]);
        assert!(r.unwrap_err().to_string().contains("(no log)"));
        // the Hub restarted on 6.18: the log in RAM went with it
        let (r, _, _) = wait(vec![Step::Answer(
            "state=gone\nrel=6.18.65-harmony\nnolog=1\n".into(),
        )]);
        assert!(matches!(r, Err(RollbackError::NoLog)));
    }

    #[test]
    fn written_but_no_restart_and_no_answer() {
        // "restarting" for ten minutes: the restart did not come
        let steps = (0..100)
            .map(|_| poll("gone", ON_618, 3, "restore: written, restarting", ""))
            .collect();
        let (r, _, minutes) = wait(steps);
        let e = r.unwrap_err();
        assert!(matches!(e, RollbackError::NotRestarted));
        assert!(e.flash_changed());
        assert_eq!(minutes, 11);

        // no answer for ten minutes: not an error (the stock firmware may run without SSH here)
        let (r, hub, minutes) = wait((0..100).map(|_| Step::Down).collect());
        let done = r.unwrap();
        assert_eq!(done.kernel, None);
        assert!(done.render_text().contains("do not cut the power"));
        assert_eq!(minutes, 11);
        assert!(!hub.ran("if "));

        // writing renews the limit: 30 minutes of writing, then the stock kernel
        let mut steps: Vec<Step> = (0..180)
            .map(|_| poll("run", ON_618, 3, "restore: writing data + cache", ""))
            .collect();
        steps.push(Step::Answer(STOCK.into()));
        let (r, _, minutes) = wait(steps);
        assert_eq!(r.unwrap().kernel.as_deref(), Some("2.6.31"));
        assert_eq!(minutes, 31);
    }

    #[test]
    fn a_hub_that_refuses_ssh_is_noted() {
        let mut connect = || -> Result<Box<dyn Remote>, SshError> {
            Err(SshError::HostKeyChanged {
                host: "10.0.0.9".into(),
                path: PathBuf::from("known_hosts"),
                line: 3,
            })
        };
        let clock = Cell::new(Instant::now());
        let done = wait_restored(
            &mut connect,
            started(),
            &mut |d| clock.set(clock.get() + d),
            &|| clock.get(),
            &mut |_| {},
        )
        .unwrap();
        assert_eq!(done.kernel, None);
        assert_eq!(done.notes.len(), 1);
        assert!(done.notes[0].starts_with("the last SSH attempt: "));
    }

    #[test]
    fn no_answer_to_the_start_still_waits() {
        let dir = Dir::new("noanswer");
        let hub = Fake::new(vec![Step::Answer(STOCK.into())]);
        hub.0.borrow_mut().launch = None;
        let done = run(&hub, &dir.backup(false)).unwrap();
        assert_eq!(done.kernel.as_deref(), Some("2.6.31"));
        assert!(done.notes[0].contains("got no answer"));
        // no pid: the poll asks ps
        assert!(hub.ran("if [ \"$(ps | grep -c '[r]b/hub_util restore')\" != 0 ]"));
    }

    #[test]
    fn the_python_commands_ported_as_they_are() {
        assert_eq!(
            poll_cmd("", ""),
            "if [ \"$(ps | grep -c '[r]b/hub_util restore')\" != 0 ]; then echo state=run; else echo state=gone; fi; \
             echo \"rel=$(uname -r 2>/dev/null)\"; \
             if [ -f /tmp/rb/log ]; then w=0; l=\"\"; e=\"\"; while IFS= read -r x; do l=\"$x\"; \
             case \"$x\" in \"restore: writing\"*) w=$((w + 1));; \
             \"restore: kernels:\"*|\"restore: root:\"*|\"restore: data + cache:\"*) e=\"$x\";; esac; \
             done < /tmp/rb/log; echo \"wrote=$w\"; echo \"last=$l\"; echo \"err=$e\"; else echo nolog=1; fi"
        );
        assert!(poll_cmd("12", "").starts_with(
            "if [ -d /proc/12 ]; then echo state=run; else echo state=gone; fi; echo \"rel="
        ));
        // keyvals: identifiers only, a later key wins, values as they are
        let kv = keyvals("pid=1\nrestore: a=b\n9x=1\nlast= x \npid=2\n");
        assert_eq!(kv.len(), 2);
        assert_eq!(kv["pid"], "2");
        assert_eq!(kv["last"], " x ");
        assert_eq!(restore_state(""), (Restore::Unknown, String::new()));
        assert_eq!(
            restore_state("rel=2.6.31-stock\n"),
            (Restore::Done, "2.6.31-stock".into())
        );
    }

    #[test]
    fn the_switch_backups_of_a_hub_newest_first() {
        let dir = Dir::new("list");
        let make = |name: &str, whole: bool| {
            let d = dir.0.join(name);
            fs::create_dir_all(&d).unwrap();
            for p in crate::hub::system::BACKUP_PARTS {
                if whole || p != "cache" {
                    fs::write(d.join(format!("{p}.bin")), b"x").unwrap();
                }
            }
        };
        make("10.0.0.9-20261201-080000", true);
        make("10.0.0.9-20261211-090000", true);
        make("10.0.0.9-20261212-090000", false); // no cache.bin
        make("10.0.0.90-20261213-090000", true); // another Hub
        make("10.0.0.9-latest", true); // not a switch backup's name
        let found = switch_backups(&dir.0, "10.0.0.9");
        let dates: Vec<&str> = found.iter().map(|b| b.date.as_str()).collect();
        assert_eq!(dates, ["20261211-090000", "20261201-080000"]);
        assert_eq!(found[0].dir, dir.0.join("10.0.0.9-20261211-090000"));
        assert!(switch_backups(&dir.0.join("none"), "10.0.0.9").is_empty());
    }

    #[test]
    fn hub_util_of_a_checkout_or_a_release() {
        let dir = Dir::new("hubutil");
        let built = dir.0.join("build/output/kernel6/static/hub_util");
        let bundled = dir.0.join("kernel6/static/hub_util");
        assert_eq!(hub_util_in(&dir.0), built);
        fs::create_dir_all(bundled.parent().unwrap()).unwrap();
        fs::write(&bundled, b"x").unwrap();
        assert_eq!(hub_util_in(&dir.0), bundled);
        fs::create_dir_all(built.parent().unwrap()).unwrap();
        fs::write(&built, b"x").unwrap();
        assert_eq!(hub_util_in(&dir.0), built);
        let r = RollbackRequest::new(Path::new("bk"), &dir.0, true);
        assert_eq!(r.hub_util, built);
    }
}
