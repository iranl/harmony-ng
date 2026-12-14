//! The Linux 6.18 system over SSH: the switch of a rooted Hub on the stock firmware to the
//! Harmony-NG kernel and root file system, the switch of a 6.18 Hub on the old two-partition flash
//! layout to one data partition, and the update of a Hub on the 6.18 system.
//!
//! Port of the three modes of `tools/install_kernel6.py` (`Installer.from_stock`,
//! `Installer.from_old_layout`, `Installer.update`, and `wait_back` and `push_rescue_busybox`
//! after them), command for command: a test replays the Python tool's transcript of each mode
//! against the same fake Hub (`tests/fixtures/install_kernel6_transcript.py`).
//! [`switch_from_stock`] runs the stock mode only; [`install`] runs the mode the Hub is in.
//!
//! The stock mode's steps:
//!
//! 1. Checks, before anything changes: the Hub runs the stock 2.6.31 kernel, no update or restart
//!    runs, the stock Bluetooth PSKEY files are there, and the data partition can make room for
//!    the root file system image (counting what a deploy puts back).
//! 2. A raw backup of the partitions (kernel, kernel2, root, mfg, data, cache) to
//!    `backups/<hub>-<date>/`, which `tools/rollback_kernel6.py` writes back. A run after a failed
//!    one in the same boot reuses the backup it took (`/tmp/k6_backup_done`).
//! 3. Harmony-NG's services stopped; the stock-era files a deploy puts back removed, and the files
//!    it re-installs when room is short; `/cache` emptied but its BusyBox.
//! 4. The image, the rescue scripts and (room allowing) the rescue BusyBox staged in
//!    `/cache-import/kernel6`, the PSKEY files copied to `/kernel6/firmware`; every file copied is
//!    checked with MD5 on the Hub.
//! 5. The kernel written by the static `hub_util flash-image`, then the restart. Its exit status
//!    says whether the old kernel is whole (nothing written: safe to restart and try again) or the
//!    kernel partition may be incomplete (then the Hub must not restart: run again at once).
//! 6. [`wait_back`]: the Hub back on 6.18 with one data partition, booted from the root file
//!    system; then [`finish`] copies a rescue BusyBox there was no room for.
//!
//! The old flash layout (6.18 with a "cache" partition), [`install`]: the data partition found
//! (the running overlay root's `/overlay`, `/mnt/data`, or mounted at `/tmp/k6data` when data and
//! cache are on a USB stick), the services stopped, what a deploy puts back removed only when room
//! is short (the services start again when the room is not there), the image, the scripts, the
//! boot flags (`usb-storage`, `serial-console`) and missing PSKEY files staged in the data
//! partition, the kernel written, the restart. The kernel's init erases the old cache file system.
//!
//! The update (6.18), [`install`]: the kernel partitions and the root partition are read and
//! compared with the images (SHA-256 on the Hub); what they hold already is not written again,
//! and when both match (and no failed kernel write is marked) nothing is stopped or written and
//! the Hub does not restart. Else the root file system image (when it differs) and the rescue
//! scripts are staged in `/cache/kernel6`, the kernel written when it differs, the restart. A
//! kernel write that wrote nothing removes the staged image again and starts Harmony-NG: never a
//! new root under the old kernel. [`Request::force`] writes both (Python's `--force`). After a
//! restart the caller waits with [`wait_back`], copies a rescue BusyBox there was no room for with
//! [`finish_update`], then deploys.
//!
//! Missing PSKEY files come from [`Request::stock_root`] (Python's `--stock-root`; the Python
//! tool defaults to `background/hub_firmware_extracted/squashfs-root`, here only when given).
//!
//! Not ported: the questions (the caller asks, [`Plan::warning`] has the Python tool's text) and
//! the deploy after the restart. Differences: the backup folder's date is UTC; the old layout and
//! the update report the MakingRoom stage while the services stop (the stock switch does too).

use std::fs;
use std::io::BufWriter;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

use md5::{Digest, Md5};
use serde::Serialize;
use sha2::Sha256;
use thiserror::Error;

use crate::hub::deploy::{hub_images_cmd, parse_hub_images};
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

/// The rescue boot's scripts (`build/kernel6`), staged with the image.
pub const RESCUE_SCRIPTS: [&str; 4] = ["rc.sh", "udhcpc.sh", "modprobe.sh", "usb_gadget.sh"];
/// The CSR8811 Bluetooth PSKEY files the 6.18 system loads from `/kernel6/firmware`.
pub const STOCK_FIRMWARE: [&str; 3] = ["csr8811-a06.psr", "csr8811-a08.psr", "csr8811-a08-pb1.psr"];
/// The partitions of the switch's backup, as `tools/rollback_kernel6.py` reads them.
pub const BACKUP_PARTS: [&str; 6] = ["kernel", "kernel2", "root", "mfg", "data", "cache"];

/// Stock-era Harmony-NG files a deploy puts back (the wrong C library for 6.18): always removed.
const STOCK_ERA: [&str; 4] = [
    "/data/harmony/lib",
    "/data/codex",
    "/data/test_hub_tx",
    "/data/rf_pair_test",
];
/// The stock-era binaries but the SSH server, which the Hub needs until the kernel is written.
const STOCK_ERA_BIN: &str = "for f in /data/harmony/bin/*; do case \"${f##*/}\" in \
     dropbear*|scp|ssh) ;; *) rm -rf \"$f\" ;; esac; done; true";
/// What a deploy re-installs: removed only when the data partition is short of room.
const REDEPLOYABLE: [&str; 3] = [
    "/data/harmony/www",
    "/data/harmony/icons.tar.gz",
    "/data/harmony/remote_ui.ota.gz",
];
/// Stock programs releases up to 3.x made non-executable, each a full copy in the data partition.
const STOCK_COPIES: [&str; 5] = [
    "/usr/bin/hal",
    "/usr/sbin/bluetoothd",
    "/usr/bin/dbus-daemon",
    "/usr/bin/watchdog",
    "/opt/luaworks/luaworks",
];
const STOCK_COPIES_TEST: &str = "[ -f \"$p\" ] && [ ! -x \"$p\" ]";
/// Marks of a failed kernel write: a written kernel clears them.
const KERNEL_MARKS: &str = "/tmp/harmony_kernel_incomplete /data/harmony/kernel_retry";
/// Names this boot's backup (RAM: a restart clears it).
const BACKUP_MARK: &str = "/tmp/k6_backup_done";
/// Where the switch stages, in the data partition's top: the kernel's init moves it to /cache.
const STAGE_DIR: &str = "/cache-import/kernel6";
/// Where the update stages, on a 6.18 Hub.
const CACHE_STAGE: &str = "/cache/kernel6";
/// The root file system image the update stages: the kernel's init writes it at any boot.
const CACHE_ROOTFS: &str = "/cache/kernel6/rootfs.sqfs";
/// Where a 6.18 Hub has the PSKEY files (data partition).
const FIRMWARE_DIR: &str = "/kernel6/firmware";
/// Boot flags that survive the switch to one data partition (`build/kernel6/init.c`, `rc.sh`).
const KEEP_FLAGS: [&str; 2] = ["usb-storage", "serial-console"];
const HUB_UTIL_TMP: &str = "/tmp/k6_hub_util";
const KERNEL_IN_RAM: &str = "/tmp/k6_flash.uImage";
const KERNEL_IN_CACHE: &str = "/cache/k6_flash.uImage";

const RUN: Duration = Duration::from_secs(600);
const COPY: Duration = Duration::from_secs(900);
const READ_IDLE: Duration = Duration::from_secs(60);

/// What a Hub runs, from `uname -r` and `/proc/mtd`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Mode {
    /// The stock 2.6.31 kernel: the switch.
    Stock,
    /// The 6.18 system on the old flash layout (a "cache" partition).
    OldLayout,
    /// The 6.18 system.
    Current,
}

/// What the Hub runs; an error for a kernel neither stock nor Harmony-NG's.
pub fn detect_mode(uname_r: &str, proc_mtd: &str) -> Result<Mode, SystemError> {
    let release = uname_r.trim();
    if release.starts_with("2.6.31") {
        return Ok(Mode::Stock);
    }
    if !release.contains("harmony") {
        return Err(SystemError::UnknownKernel(release.to_owned()));
    }
    Ok(if proc_mtd.contains("\"cache\"") {
        Mode::OldLayout
    } else {
        Mode::Current
    })
}

/// Where the switch's files are on this computer.
#[derive(Debug, Clone)]
pub struct Files {
    /// `harmony-hub-flash.uImage`, the kernel.
    pub flash: PathBuf,
    /// `harmony-hub-rootfs.sqfs`, the root file system image.
    pub rootfs: PathBuf,
    /// `static/hub_util`, which writes the kernel (it runs on the stock kernel).
    pub hub_util: PathBuf,
    /// The folder with [`RESCUE_SCRIPTS`].
    pub scripts: PathBuf,
    /// The static BusyBox of the fallback boot's rescue shell; the switch goes on without it.
    pub rescue_busybox: Option<PathBuf>,
}

impl Files {
    /// The files of the Harmony-NG folder: `kernel6/` of a release, or `build/output/kernel6`
    /// and `build/kernel6` of a checkout, as the Python tool looks.
    pub fn in_folder(folder: &Path) -> Self {
        let built = folder.join("build").join("output").join("kernel6");
        let dir = if built.is_dir() || !folder.join("kernel6").is_dir() {
            built
        } else {
            folder.join("kernel6")
        };
        Self::in_dir(&dir, Some(folder))
    }

    /// The files in `dir` (`--files`); the scripts from `build/kernel6` of `folder` when there.
    pub fn in_dir(dir: &Path, folder: Option<&Path>) -> Self {
        let scripts = folder
            .map(|f| f.join("build").join("kernel6"))
            .filter(|d| d.is_dir())
            .unwrap_or_else(|| dir.to_owned());
        let rescue_busybox = folder.and_then(|f| {
            [
                f.join("tools").join("bin").join("busybox"),
                f.join("payload").join("bin").join("busybox"),
            ]
            .into_iter()
            .find(|p| p.is_file())
        });
        Self {
            flash: dir.join("harmony-hub-flash.uImage"),
            rootfs: dir.join("harmony-hub-rootfs.sqfs"),
            hub_util: dir.join("static").join("hub_util"),
            scripts,
            rescue_busybox,
        }
    }

    /// Reads the files and checks each is what it should be, before the Hub is touched.
    pub fn load(&self) -> Result<Images, SystemError> {
        let scripts: Vec<PathBuf> = RESCUE_SCRIPTS
            .iter()
            .map(|s| self.scripts.join(s))
            .collect();
        let missing: Vec<PathBuf> = [&self.flash, &self.rootfs, &self.hub_util]
            .into_iter()
            .chain(scripts.iter())
            .filter(|p| !p.is_file())
            .cloned()
            .collect();
        if !missing.is_empty() {
            return Err(SystemError::Files { missing });
        }
        let read = |path: &Path| {
            fs::read(path).map_err(|error| SystemError::Local {
                path: path.to_owned(),
                error,
            })
        };
        let flash = read(&self.flash)?;
        let rootfs = read(&self.rootfs)?;
        let hub_util = read(&self.hub_util)?;
        let bad = |path: &Path, reason: &str| SystemError::BadFile {
            path: path.to_owned(),
            reason: reason.to_owned(),
        };
        if !flash.starts_with(&[0x27, 0x05, 0x19, 0x56]) {
            return Err(bad(&self.flash, "not a U-Boot kernel image"));
        }
        if !(rootfs.starts_with(b"hsqs") || rootfs.starts_with(b"sqsh")) {
            return Err(bad(&self.rootfs, "not a SquashFS image"));
        }
        if !is_hub_program(&hub_util) {
            return Err(bad(
                &self.hub_util,
                "not a program for the Hub (MIPS32 big-endian)",
            ));
        }
        let rescue_busybox = match &self.rescue_busybox {
            Some(path) => {
                let bytes = read(path)?;
                if !is_hub_program(&bytes) {
                    return Err(bad(path, "not a program for the Hub (MIPS32 big-endian)"));
                }
                Some(bytes)
            }
            None => None,
        };
        let scripts = RESCUE_SCRIPTS
            .iter()
            .zip(&scripts)
            .map(|(name, path)| Ok((*name, read(path)?)))
            .collect::<Result<Vec<_>, SystemError>>()?;
        Ok(Images {
            flash,
            rootfs,
            hub_util,
            scripts,
            rescue_busybox,
        })
    }
}

pub fn is_hub_program(bytes: &[u8]) -> bool {
    bytes.len() >= 20
        && &bytes[..4] == b"\x7fELF"
        && bytes[4] == 1
        && bytes[5] == 2
        && bytes[18..20] == [0, 8]
}

/// The switch's files, read and checked.
#[derive(Debug, Clone)]
pub struct Images {
    pub flash: Vec<u8>,
    pub rootfs: Vec<u8>,
    pub hub_util: Vec<u8>,
    pub scripts: Vec<(&'static str, Vec<u8>)>,
    pub rescue_busybox: Option<Vec<u8>>,
}

/// Where the switch is, for progress.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    Checking,
    /// Reading a partition into the backup.
    BackingUp {
        part: &'static str,
        bytes: u64,
    },
    MakingRoom,
    /// Copying a file to the Hub.
    Sending {
        what: &'static str,
        sent: u64,
        total: u64,
    },
    WritingKernel,
    Restarting,
    /// Waiting for the Hub's first boot on 6.18 (it writes the root file system: minutes).
    WaitingForHub,
}

/// A switch done up to the restart.
#[derive(Debug, Clone, Serialize)]
pub struct Switched {
    pub host: String,
    /// The backup `tools/rollback_kernel6.py` goes back with.
    pub backup: PathBuf,
    /// A run before this one in the same boot took it.
    pub backup_reused: bool,
    /// The rescue BusyBox had no room: [`finish`] copies it after the first boot.
    pub busybox_later: bool,
    /// What the Python tool prints along the way.
    pub notes: Vec<String>,
}

/// The Hub back on the 6.18 system.
#[derive(Debug, Clone, Serialize)]
pub struct OnSystem {
    pub host: String,
    pub kernel: String,
    pub backup: PathBuf,
    pub notes: Vec<String>,
}

impl Output for OnSystem {
    fn render_text(&self) -> String {
        let mut text = format!(
            "{} runs the Linux 6.18 system ({}), one data partition, booted from the root file \
             system.\nBackup for tools/rollback_kernel6.py: {}",
            self.host,
            self.kernel,
            self.backup.display()
        );
        for note in &self.notes {
            text.push_str(&format!("\nNote: {note}"));
        }
        text.push_str(
            "\nHarmony-NG itself is not installed yet: run build/deploy_hub.py (deploy_hub.py in a \
             release) with --skip-kernel-check.",
        );
        text
    }
}

/// What [`install`] is asked to do besides the images.
#[derive(Debug, Clone, Default)]
pub struct Request {
    /// The Harmony-NG folder's `backups`: the stock switch backs the Hub up there.
    pub backups: PathBuf,
    /// Update: write the kernel and the root file system also when the Hub's partitions hold
    /// them (Python's `--force`).
    pub force: bool,
    /// An extracted stock root file system (Python's `--stock-root`): PSKEY files the Hub lacks
    /// come from its `lib/firmware`. Only the old layout and the update use it.
    pub stock_root: Option<PathBuf>,
}

/// What [`install`] is about to do, for the caller's question. Asked before anything changes; the
/// update asks only when something differs.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(tag = "plan", rename_all = "kebab-case")]
pub enum Plan {
    /// The stock switch.
    Switch,
    /// The switch of the old flash layout to one data partition.
    OneDataPartition,
    /// The update: what differs from the Hub's partitions (written again).
    Update { kernel: bool, root: bool },
}

impl Plan {
    /// The Python tool's warning before it goes on (`confirm_install`).
    pub fn warning(&self) -> String {
        let mut text = "Powering off or disconnecting the Hub during kernel installation or its \
                        first reboot can soft-brick the device and require serial UART recovery \
                        (docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md). Strongly advised: only proceed \
                        when the Hub is powered from a battery-backed device (such as a power bank \
                        or a laptop) until the installation and reboot finish."
            .to_owned();
        match self {
            Self::OneDataPartition => text.push_str(
                " Everything in /cache except the boot flags goes (the deploy afterwards puts \
                 Harmony-NG's files back).",
            ),
            Self::Switch => text.push_str(
                " Everything in /cache goes (the 6.18 system makes a new one; the deploy \
                 afterwards puts Harmony-NG's files back).",
            ),
            Self::Update { .. } => {}
        }
        text
    }
}

/// An update, or a switch to one data partition, done up to the restart.
#[derive(Debug, Clone, Serialize)]
pub struct Updated {
    pub host: String,
    /// [`Mode::Current`]: an update; [`Mode::OldLayout`]: the switch to one data partition.
    pub mode: Mode,
    /// The kernel was written.
    pub kernel_written: bool,
    /// A root file system image is staged: the kernel's init writes it at the restart.
    pub root_staged: bool,
    /// The Hub restarts: wait with [`wait_back`], then deploy. False: nothing was stopped or
    /// written (the Hub held these images already).
    pub restarts: bool,
    /// PSKEY files copied from [`Request::stock_root`].
    pub firmware_added: usize,
    /// The rescue BusyBox had no room: [`finish_update`] copies it after the restart.
    pub busybox_later: bool,
    /// What the Python tool prints along the way.
    pub notes: Vec<String>,
}

impl Output for Updated {
    fn render_text(&self) -> String {
        let mut text = if !self.restarts {
            format!(
                "{}: the kernel and root file system partitions hold these images: nothing to \
                 write (force writes them again).",
                self.host
            )
        } else {
            let what = match (self.kernel_written, self.root_staged) {
                (true, true) => "the kernel was written and the root file system image staged",
                (true, false) => "the kernel was written",
                (false, true) => "the root file system image was staged",
                (false, false) => "the rescue scripts were staged",
            };
            format!(
                "{}: {}{what}; the Hub restarts (the first boot writes the root file system: a \
                 few minutes).",
                self.host,
                if self.mode == Mode::OldLayout {
                    "switched to one data partition: "
                } else {
                    ""
                }
            )
        };
        for note in &self.notes {
            text.push_str(&format!("\nNote: {note}"));
        }
        text
    }
}

/// What [`install`] did, by the Hub's mode.
#[derive(Debug, Clone, Serialize)]
#[serde(tag = "result", rename_all = "kebab-case")]
pub enum Installed {
    /// The stock switch, up to the restart: [`wait_back`], then [`finish`].
    Switched(Switched),
    /// The update or the switch to one data partition: when it restarts, [`wait_back`], then
    /// [`finish_update`].
    Updated(Updated),
    /// The caller's question was answered no: nothing was changed.
    Declined { mode: Mode },
}

impl Output for Installed {
    fn render_text(&self) -> String {
        match self {
            Self::Switched(s) => format!(
                "{}: the 6.18 kernel was written; the Hub restarts.\nBackup for \
                 tools/rollback_kernel6.py: {}",
                s.host,
                s.backup.display()
            ),
            Self::Updated(u) => u.render_text(),
            Self::Declined { .. } => "Nothing changed.".to_owned(),
        }
    }
}

/// Why the switch stopped. Each says what was changed and what to do.
#[derive(Debug, Error)]
pub enum SystemError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error("files of the switch not found: {}", list(missing))]
    Files { missing: Vec<PathBuf> },

    #[error("{} is {reason}", path.display())]
    BadFile { path: PathBuf, reason: String },

    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    #[error("the Hub runs kernel {0}: neither the stock 2.6.31 nor the 6.18 system")]
    UnknownKernel(String),

    #[error(
        "the Hub runs the Linux 6.18 system already{}: nothing to switch. Its web UI updates \
         it (or python tools/install_kernel6.py <hub>). Nothing was changed",
        if *mode == Mode::OldLayout { " (the old flash layout)" } else { "" }
    )]
    NotStock { mode: Mode },

    #[error("an update or a restart runs on the Hub: run this again when it has ended. Nothing was changed")]
    UpdateRunning,

    #[error("the stock PSKEY files are missing from /lib/firmware: Bluetooth would not start on 6.18. Nothing was changed")]
    NoPskey,

    /// Room in the data partition, or its measure: the explanation is the Python tool's.
    #[error("{0}")]
    Room(String),

    #[error("on the Hub, {what}: {detail}")]
    Command { what: String, detail: String },

    #[error("the Hub has no \"{0}\" partition")]
    NoPartition(String),

    #[error("{0} on the Hub does not match the file on this computer")]
    Mismatch(String),

    #[error("{}", not_written(code, backup.as_deref(), *root_removed))]
    KernelNotWritten {
        code: String,
        backup: Option<PathBuf>,
        /// The update: the staged root file system image was removed again (never a new root
        /// under the old kernel) and Harmony-NG started again.
        root_removed: bool,
    },

    #[error(
        "flash-image failed (exit {code}): the kernel partition may be incomplete. Do not \
         restart or unplug the Hub: run this again now. If the Hub will not boot, recover over \
         serial with tools/uboot_mm_load.py and harmony-hub-recovery.uImage (see \
         docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)"
    )]
    KernelIncomplete { code: String },

    #[error(
        "the Hub did not come back within 10 minutes. Check the light; the serial console shows \
         the boot. If the Hub will not boot, recover over serial with tools/uboot_mm_load.py and \
         harmony-hub-recovery.uImage (docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md)"
    )]
    NotBack,

    #[error("the Hub is back but not as expected ({kernel}; root file system boot: no). Over SSH: cat /tmp/rc.log, ls /cache/kernel6")]
    BackWrong { kernel: String },
}

fn not_written(code: &str, backup: Option<&Path>, root_removed: bool) -> String {
    if root_removed {
        return format!(
            "flash-image wrote nothing (exit {code}): the old kernel is whole, the staged root \
             file system image was removed again and Harmony-NG started again. Run this again"
        );
    }
    format!(
        "flash-image wrote nothing (exit {code}): the old kernel is whole.{} The Hub may be \
         restarted (files removed for room come back with a deploy). The staged files stay (the \
         next run uses them). Run this again",
        backup.map_or_else(String::new, |b| format!(
            " The backup for tools/rollback_kernel6.py is {}: keep it (a run after a restart \
             backs up the Hub as it is now).",
            b.display()
        ))
    )
}

fn list(paths: &[PathBuf]) -> String {
    paths
        .iter()
        .map(|p| p.display().to_string())
        .collect::<Vec<_>>()
        .join(", ")
}

impl SystemError {
    /// Whether the Hub was changed: anything from the backup's end on. (A refusal before is not.)
    pub fn hub_changed(&self) -> bool {
        matches!(
            self,
            Self::Room(_)
                | Self::KernelNotWritten { .. }
                | Self::KernelIncomplete { .. }
                | Self::NotBack
                | Self::BackWrong { .. }
        )
    }
}

fn md5_hex(bytes: &[u8]) -> String {
    let digest = Md5::digest(bytes);
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

fn sha256_hex(bytes: &[u8]) -> String {
    let digest = Sha256::digest(bytes);
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

fn quoted(paths: impl IntoIterator<Item = impl AsRef<str>>) -> String {
    paths
        .into_iter()
        .map(|p| format!("'{}'", p.as_ref()))
        .collect::<Vec<_>>()
        .join(" ")
}

fn stock_copies_rm() -> String {
    format!(
        "for p in {}; do {STOCK_COPIES_TEST} && rm -f \"$p\"; done; true",
        STOCK_COPIES.join(" ")
    )
}

/// The KB of the regular files under `paths` by their sizes (`ls -ld`), without the SSH server
/// and without following links; `copies` counted only where they are copies. Shell builtins, ls
/// and awk only: it runs on the stock BusyBox 1.13.4.
fn size_walk_cmd(paths: &[&str], copies: &[&str]) -> String {
    let copies = if copies.is_empty() {
        String::new()
    } else {
        format!(
            "for p in {}; do {STOCK_COPIES_TEST} && ls -ld \"$p\"; done; ",
            quoted(copies)
        )
    };
    format!(
        "walk() {{ for f in \"$1\"/* \"$1\"/.[!.]* \"$1\"/..?*; do \
         if [ -L \"$f\" ]; then :; \
         elif [ -f \"$f\" ]; then case \"${{f##*/}}\" in dropbear*|scp|ssh) ;; *) ls -ld \"$f\" ;; esac; \
         elif [ -d \"$f\" ]; then walk \"$f\"; fi; done; }}; \
         {{ for p in {}; do \
         if [ -L \"$p\" ]; then :; elif [ -f \"$p\" ]; then ls -ld \"$p\"; elif [ -d \"$p\" ]; then walk \"$p\"; fi; \
         done; {copies}}} 2>/dev/null | awk '{{ s += $5 }} END {{ print int(s / 1024) }}'",
        quoted(paths)
    )
}

fn number(text: &str) -> Option<i64> {
    let text = text.trim();
    (!text.is_empty() && text.bytes().all(|b| b.is_ascii_digit()))
        .then(|| text.parse().ok())
        .flatten()
}

/// The Hub over SSH, with the Python tool's `Hub` methods.
struct Hub<'a> {
    remote: &'a mut dyn Remote,
}

impl Hub<'_> {
    /// A command that must succeed (the Python tool's `run`, `check=True`); its output.
    fn run(&mut self, command: &str) -> Result<String, SystemError> {
        let out = self.remote.exec(command, b"", RUN)?;
        if !out.success() {
            let what: String = command
                .lines()
                .next()
                .unwrap_or("")
                .chars()
                .take(80)
                .collect();
            return Err(SystemError::Command {
                what,
                detail: if out.stderr_text().is_empty() {
                    out.status.map_or_else(
                        || "no exit status".to_owned(),
                        |s| format!("exit status {s}"),
                    )
                } else {
                    out.stderr_text()
                },
            });
        }
        Ok(out.stdout_text())
    }

    /// A command whose failure is not one (`check=False`): its output, nothing when it failed.
    fn run_quietly(&mut self, command: &str, timeout: Duration) -> String {
        self.remote
            .exec(command, b"", timeout)
            .map(|out| out.stdout_text())
            .unwrap_or_default()
    }

    /// Copies `data` to `path` on the Hub and checks its MD5 there.
    fn push(
        &mut self,
        data: &[u8],
        path: &str,
        what: &'static str,
        progress: &mut dyn FnMut(Stage),
    ) -> Result<(), SystemError> {
        let total = data.len() as u64;
        let out = self
            .remote
            .exec_input(&format!("cat > '{path}'"), data, COPY, &mut |sent| {
                progress(Stage::Sending { what, sent, total })
            })?;
        if !out.success() {
            return Err(SystemError::Command {
                what: format!("copying to {path}"),
                detail: out.stderr_text(),
            });
        }
        let hub = self.run(&format!("md5sum '{path}'"))?;
        if hub.split_whitespace().next() != Some(md5_hex(data).as_str()) {
            return Err(SystemError::Mismatch(path.to_owned()));
        }
        Ok(())
    }

    /// Reads `path` on the Hub into `local` and checks the copy's MD5 against the Hub's.
    fn pull(
        &mut self,
        path: &str,
        local: &Path,
        part: &'static str,
        progress: &mut dyn FnMut(Stage),
    ) -> Result<(), SystemError> {
        let fail = |error| SystemError::Local {
            path: local.to_owned(),
            error,
        };
        let file = fs::File::create(local).map_err(fail)?;
        let mut out = BufWriter::new(file);
        let (status, stderr) = self.remote.exec_to(
            &format!("cat '{path}'"),
            &mut out,
            READ_IDLE,
            &mut |bytes| progress(Stage::BackingUp { part, bytes }),
        )?;
        out.into_inner()
            .map_err(|e| fail(e.into_error()))?
            .sync_all()
            .map_err(fail)?;
        if status != Some(0) {
            return Err(SystemError::Command {
                what: format!("reading {path}"),
                detail: String::from_utf8_lossy(&stderr).trim().to_owned(),
            });
        }
        let copy = fs::read(local).map_err(fail)?;
        let hub = self.run(&format!("md5sum '{path}'"))?;
        if hub.split_whitespace().next() != Some(md5_hex(&copy).as_str()) {
            return Err(SystemError::Mismatch(format!("the copy of {path}")));
        }
        Ok(())
    }

    fn mtd(&mut self, name: &str) -> Result<String, SystemError> {
        let n = self.run(&format!("grep '\"{name}\"' /proc/mtd | cut -d: -f1"))?;
        let n = n.trim();
        if n.is_empty() {
            return Err(SystemError::NoPartition(name.to_owned()));
        }
        Ok(format!("/dev/{n}"))
    }
}

/// The switch's state, as the Python tool's `Installer`.
struct Switch<'a, 'p> {
    hub: Hub<'a>,
    images: &'a Images,
    backups: PathBuf,
    progress: &'p mut dyn FnMut(Stage),
    rootfs_staged: bool,
    stale: Vec<String>,
    stale_kb: i64,
    backup_dir: Option<PathBuf>,
    kernel_path: &'static str,
    busybox_later: bool,
    notes: Vec<String>,
    force: bool,
    stock_root: Option<PathBuf>,
}

impl<'a, 'p> Switch<'a, 'p> {
    fn new(
        hub: Hub<'a>,
        images: &'a Images,
        backups: &Path,
        progress: &'p mut dyn FnMut(Stage),
    ) -> Self {
        Switch {
            hub,
            images,
            backups: backups.to_owned(),
            progress,
            rootfs_staged: false,
            stale: Vec::new(),
            stale_kb: 0,
            backup_dir: None,
            kernel_path: KERNEL_IN_RAM,
            busybox_later: false,
            notes: Vec::new(),
            force: false,
            stock_root: None,
        }
    }
}

impl Switch<'_, '_> {
    fn push(&mut self, data: &[u8], path: &str, what: &'static str) -> Result<(), SystemError> {
        self.hub.push(data, path, what, self.progress)
    }

    fn stop_services(&mut self) -> Result<(), SystemError> {
        // hub_rf first, gracefully: the CC2544 shares the SPI bus with the flash
        self.hub
            .run(
                "touch /tmp/harmony_stop; for p in $(cat /tmp/harmony_supervisors.pid 2>/dev/null); \
                 do kill -9 $p; done; killall -15 hub_rf 2>/dev/null; sleep 1; \
                 killall -9 hub_rf hub_btstack hub_daemon hal luaworks 2>/dev/null; sleep 2; true",
            )
            .map(drop)
    }

    /// What an earlier run left staged: the same image is kept; anything else is stale.
    fn prepare_staged(&mut self, dir: &str) -> Result<(), SystemError> {
        let have = self
            .hub
            .run(&format!("md5sum '{dir}/rootfs.sqfs' 2>/dev/null; true"))?;
        self.rootfs_staged =
            have.split_whitespace().next() == Some(md5_hex(&self.images.rootfs).as_str());
        let mut names = vec!["rootfs.sqfs.new", "rootfs.sqfs.failed", "busybox.new"];
        if !self.rootfs_staged {
            names.push("rootfs.sqfs");
        }
        self.stale = names.iter().map(|n| format!("{dir}/{n}")).collect();
        let out = self.hub.run(&format!(
            "for f in {}; do [ -f \"$f\" ] && ls -ld \"$f\"; done 2>/dev/null | \
             awk '{{ if ($NF ~ /busybox\\.new$/) s += $5 / 2; else s += $5 }} END {{ print int(s / 1024) }}'; true",
            quoted(&self.stale)
        ))?;
        self.stale_kb = number(&out).unwrap_or(0);
        if self.rootfs_staged {
            self.notes.push(format!(
                "the root file system image is staged already ({dir}): kept"
            ));
        }
        Ok(())
    }

    fn refuse_during_update(&mut self) -> Result<(), SystemError> {
        let out = self
            .hub
            .run("ps | grep -c -e '[u]pdate.sh apply' -e '[s]afe_reboot.sh'; true")?;
        match out.trim() {
            "" | "0" => Ok(()),
            _ => Err(SystemError::UpdateRunning),
        }
    }

    /// Free KB at `path`; -1 when it cannot be measured. The stock BusyBox has no df: Harmony-NG's
    /// own in /cache/bin, else the static hub_util's.
    fn free_kb(&mut self, path: &str) -> Result<i64, SystemError> {
        let mut out = self.hub.run(&format!(
            "(/cache/bin/busybox df -k '{path}' || df -k '{path}') 2>/dev/null | awk 'NR == 2 {{ print $4 }}'"
        ))?;
        if number(&out).is_none() {
            if self
                .hub
                .run(&format!("[ -x {HUB_UTIL_TMP} ] && echo ok; true"))?
                .trim()
                != "ok"
            {
                let util = &self.images.hub_util;
                self.hub
                    .push(util, HUB_UTIL_TMP, "hub_util", self.progress)?;
                self.hub.run(&format!("chmod 755 {HUB_UTIL_TMP}"))?;
            }
            out = self
                .hub
                .run(&format!("{HUB_UTIL_TMP} df '{path}' 2>/dev/null; true"))?;
        }
        Ok(number(&out).unwrap_or(-1))
    }

    fn room_kb(&mut self, path: &str) -> Result<i64, SystemError> {
        let free = self.free_kb(path)?;
        Ok(if free >= 0 { free + self.stale_kb } else { -1 })
    }

    fn size_kb(&mut self, paths: &[&str], copies: &[&str]) -> Result<i64, SystemError> {
        Ok(number(&self.hub.run(&size_walk_cmd(paths, copies))?).unwrap_or(-1))
    }

    fn need_kb(&self) -> i64 {
        if self.rootfs_staged {
            32
        } else {
            self.images.rootfs.len() as i64 / 1024 + 256
        }
    }

    fn busybox_kb(&self) -> i64 {
        self.images
            .rescue_busybox
            .as_ref()
            .map_or(0, |b| b.len() as i64 / 1024 + 64)
    }

    /// The room the switch needs, checked before anything goes (and before the backup): the Python
    /// tool's `from_stock_room`.
    fn room_for_the_switch(&mut self) -> Result<i64, SystemError> {
        let need = self.need_kb();
        let free = self.room_kb("/data")?;
        if free < 0 {
            return Err(SystemError::Room(
                "the free space of the data partition could not be measured: nothing was changed"
                    .to_owned(),
            ));
        }
        let mut paths: Vec<&str> = STOCK_ERA.to_vec();
        paths.push("/data/harmony/bin");
        paths.extend(REDEPLOYABLE);
        let files = self.size_kb(&paths, &STOCK_COPIES)?;
        if files < 0 {
            return Err(SystemError::Room(
                "the files in the data partition could not be counted: nothing was changed"
                    .to_owned(),
            ));
        }
        if free + files / 2 < need {
            return Err(SystemError::Room(format!(
                "the data partition has {free} KB free and not enough files a deploy puts back \
                 to reach the {need} KB the 6.18 system needs. Nothing was changed. Remove \
                 plugins or custom icons (or move them to a USB stick) and run this again"
            )));
        }
        Ok(need)
    }

    /// Runs `first`, removes `always`, then what a deploy puts back (`if_short`) until `top` has
    /// `need` KB free. `prefix`: where /data is seen from here ("" through the running root).
    fn make_room(
        &mut self,
        top: &str,
        need: i64,
        prefix: &str,
        always: &[&str],
        if_short: &[&str],
        first: &str,
    ) -> Result<(), SystemError> {
        if self.free_kb(top)? < 0 {
            return Err(SystemError::Room(
                "the free space of the data partition could not be measured: nothing was removed \
                 or staged"
                    .to_owned(),
            ));
        }
        let mut removed = !first.is_empty() || !always.is_empty();
        if !first.is_empty() {
            self.hub.run(first)?;
        }
        if !always.is_empty() {
            let paths = always.iter().map(|p| format!("{prefix}{p}"));
            self.hub.run(&format!("rm -rf {}; true", quoted(paths)))?;
        }
        for path in if_short {
            if self.room_kb(top)? >= need {
                break;
            }
            self.notes
                .push(format!("removed {path} for room (the deploy puts it back)"));
            self.hub.run(&format!("rm -rf '{prefix}{path}'; true"))?;
            removed = true;
        }
        let free = self.room_kb(top)?;
        // asked whenever files went, as the Python tool does, room or not
        let kernel = if removed
            && self
                .hub
                .run_quietly("[ -e /tmp/harmony_kernel_incomplete ] && echo y; true", RUN)
                .trim()
                == "y"
        {
            "the kernel partition is incomplete from an earlier run: do not restart the Hub"
        } else {
            "the kernel was not touched"
        };
        let how = if removed {
            format!(
                " Harmony-NG is stopped and files a deploy puts back were removed already \
                 ({kernel}): free room over SSH (for example in /data/harmony/plugins or the \
                 custom icons) or deploy the release you had before, then run this again."
            )
        } else {
            " Remove plugins or custom icons (or move them to a USB stick) and run this again."
                .to_owned()
        };
        if free >= need {
            return Ok(());
        }
        Err(SystemError::Room(if free < 0 {
            format!(
                "the free space of the data partition could not be measured: nothing was \
                 staged.{how}"
            )
        } else {
            format!(
                "the data partition has {free} KB free, the root file system image needs {need} \
                 KB.{how}"
            )
        }))
    }

    /// The image and the rescue scripts to `dir`, then the rescue BusyBox when `top` has room.
    fn stage(&mut self, dir: &str, top: &str) -> Result<(), SystemError> {
        self.hub.run(&format!(
            "mkdir -p '{dir}'; rm -f '{dir}/rootfs.sqfs.failed' {}; true",
            quoted(&self.stale)
        ))?;
        let images = self.images;
        for (name, script) in &images.scripts {
            let lf = crlf_to_lf(script);
            self.push(&lf, &format!("{dir}/{name}"), "the rescue scripts")?;
        }
        self.hub.run(&format!("chmod 755 '{dir}'/*.sh"))?;
        if !self.rootfs_staged {
            self.push(
                &images.rootfs,
                &format!("{dir}/rootfs.sqfs.new"),
                "the root file system image",
            )?;
            self.hub.run(&format!(
                "mv -f '{dir}/rootfs.sqfs.new' '{dir}/rootfs.sqfs'"
            ))?;
        }
        let Some(busybox) = &images.rescue_busybox else {
            self.notes.push(
                "no static BusyBox (tools/bin/busybox): the fallback boot will have no rescue \
                 shell"
                    .to_owned(),
            );
            return Ok(());
        };
        let have = self
            .hub
            .run(&format!("md5sum '{dir}/busybox' 2>/dev/null; true"))?;
        if have.split_whitespace().next() == Some(md5_hex(busybox).as_str()) {
            return Ok(());
        }
        if self.free_kb(top)? < self.busybox_kb() {
            self.busybox_later = true;
            self.notes.push(
                "no room for the rescue BusyBox next to the root file system image: it goes to \
                 /cache/kernel6 after the first boot"
                    .to_owned(),
            );
            return Ok(());
        }
        if let Err(e) = push_busybox(&mut self.hub, busybox, dir, self.progress) {
            if matches!(e, SystemError::Ssh(_)) {
                return Err(e);
            }
            self.hub
                .run_quietly(&format!("rm -f '{dir}/busybox.new'; true"), RUN);
            self.busybox_later = true;
            self.notes.push(format!(
                "the rescue BusyBox could not be staged ({e}): it goes to /cache/kernel6 after \
                 the first boot"
            ));
        }
        Ok(())
    }

    /// flash-image: 0 written; 3 nothing written (the old kernel is whole; 2, 126 and 127: it did
    /// not run); anything else, the kernel partition may be incomplete. `staged_root`: the image
    /// the old 6.18 kernel would write at its next boot (the update); it goes when nothing was
    /// written, and Harmony-NG starts again.
    fn write_kernel(&mut self, staged_root: Option<&str>) -> Result<(), SystemError> {
        let images = self.images;
        self.push(&images.hub_util, HUB_UTIL_TMP, "hub_util")?;
        if let Err(e) = self.push(&images.flash, self.kernel_path, "the kernel") {
            if self.kernel_path == KERNEL_IN_RAM || matches!(e, SystemError::Ssh(_)) {
                return Err(e);
            }
            // /cache took no copy: RAM
            self.notes
                .push(format!("{e}: the kernel image went to /tmp instead"));
            self.hub
                .run_quietly(&format!("rm -f '{}'; true", self.kernel_path), RUN);
            self.kernel_path = KERNEL_IN_RAM;
            self.push(&images.flash, self.kernel_path, "the kernel")?;
        }
        let path = self.kernel_path;
        let (k, k2) = (self.hub.mtd("kernel")?, self.hub.mtd("kernel2")?);
        (self.progress)(Stage::WritingKernel);
        let out = self.hub.run_quietly(
            &format!(
                "chmod 755 {HUB_UTIL_TMP}; killall -9 hub_rf hub_btstack 2>/dev/null; sleep 1; \
                 {HUB_UTIL_TMP} flash-image {path} {k} {k2} 2>&1; echo \"rc=$?\""
            ),
            RUN,
        );
        for line in out.lines().filter(|l| !l.starts_with("rc=")) {
            self.notes.push(format!("flash-image: {line}"));
        }
        let code = out
            .lines()
            .rev()
            .find_map(|l| l.strip_prefix("rc="))
            .unwrap_or("")
            .trim()
            .to_owned();
        if code == "0" {
            self.hub
                .run_quietly(&format!("rm -f {KERNEL_MARKS} '{path}'; true"), RUN);
            return Ok(());
        }
        let incomplete = self
            .hub
            .run_quietly("[ -e /tmp/harmony_kernel_incomplete ] && echo y; true", RUN)
            .trim()
            == "y";
        if ["2", "3", "126", "127"].contains(&code.as_str()) && !incomplete {
            if let Some(root) = staged_root {
                // never a new root under the old kernel (its init writes it at any boot)
                self.hub.run_quietly(&format!("rm -f '{root}'; true"), RUN);
                self.start_services();
            }
            return Err(SystemError::KernelNotWritten {
                code,
                backup: self.backup_dir.clone(),
                root_removed: staged_root.is_some(),
            });
        }
        self.hub
            .run_quietly(": > /tmp/harmony_kernel_incomplete; true", RUN);
        Err(SystemError::KernelIncomplete {
            code: if code.is_empty() {
                "unknown".to_owned()
            } else {
                code
            },
        })
    }

    fn restart(&mut self) {
        self.hub.run_quietly(
            "(/data/harmony/bin/hub_sync || /cache/bin/busybox sync || sync) 2>/dev/null || true; sleep 2; \
             for m in $(awk '$3 == \"jffs2\" { print $2 }' /proc/mounts); do mount -o remount,ro $m 2>/dev/null; done; \
             /bin/sh -c true && (sleep 1; echo b > /proc/sysrq-trigger 2>/dev/null; reboot -f) >/dev/null 2>&1 &",
            Duration::from_secs(30),
        );
    }

    /// After a refusal on a 6.18 Hub: Harmony-NG back (best effort).
    fn start_services(&mut self) {
        self.hub.run_quietly(
            "rm -f /tmp/harmony_stop; (/data/harmony/init.sh start >/dev/null 2>&1 &); true",
            RUN,
        );
    }

    /// (The kernel partitions hold this kernel and no failed write is marked, the root partition
    /// holds this root file system), read from the flash; both false with `force`.
    fn same_as_hub(&mut self) -> (bool, bool) {
        if self.force {
            return (false, false);
        }
        let images = self.images;
        let out = self.hub.run_quietly(
            &hub_images_cmd(images.flash.len(), images.rootfs.len()),
            RUN,
        );
        let (marked, kernel, root) = parse_hub_images(&out);
        (
            !marked && kernel == sha256_hex(&images.flash),
            root == sha256_hex(&images.rootfs),
        )
    }

    /// PSKEY files from the stock root folder, for a Hub whose stock root is gone: how many were
    /// added.
    fn firmware_from_stock_root(&mut self, target: &str) -> Result<usize, SystemError> {
        self.hub.run(&format!("mkdir -p '{target}'"))?;
        let have = self.hub.run(&format!("ls '{target}' 2>/dev/null; true"))?;
        let have: Vec<&str> = have.split_whitespace().collect();
        let mut added = 0;
        for name in STOCK_FIRMWARE {
            if have.contains(&name) {
                continue;
            }
            let src = self
                .stock_root
                .as_ref()
                .map(|r| r.join("lib").join("firmware").join(name))
                .filter(|p| p.is_file());
            let Some(src) = src else {
                self.notes.push(format!(
                    "{name} is not on the Hub and no stock root folder has it: Bluetooth will not \
                     start"
                ));
                continue;
            };
            let data = fs::read(&src).map_err(|error| SystemError::Local { path: src, error })?;
            self.push(&data, &format!("{target}/{name}"), "the PSKEY files")?;
            added += 1;
        }
        Ok(added)
    }

    /// The stock switch, after the mode and update checks (`Installer.from_stock`).
    fn switch_stock(mut self, host: String) -> Result<Switched, SystemError> {
        let pskeys = STOCK_FIRMWARE
            .iter()
            .map(|n| format!("/lib/firmware/{n}"))
            .collect::<Vec<_>>()
            .join(" ");
        if self
            .hub
            .run(&format!("ls {pskeys} >/dev/null 2>&1 && echo ok; true"))?
            .trim()
            != "ok"
        {
            return Err(SystemError::NoPskey);
        }
        self.prepare_staged(STAGE_DIR)?;
        let need = self.room_for_the_switch()?;
        let (backup, reused) = self.backup()?;
        self.backup_dir = Some(backup.clone());

        (self.progress)(Stage::MakingRoom);
        self.stop_services()?;
        let first = format!("{STOCK_ERA_BIN}; {}", stock_copies_rm());
        self.make_room("/data", need, "", &STOCK_ERA, &REDEPLOYABLE, &first)?;
        // the 6.18 system makes a new /cache: empty the stock one, so the kernel image is staged
        // there and not in RAM; /cache/bin (BusyBox: sync for the restart) stays until the restart
        self.hub.run_quietly(
            "for p in /cache/* /cache/.[!.]*; do [ \"$p\" = /cache/bin ] || rm -rf \"$p\"; done; true",
            RUN,
        );
        self.stage(STAGE_DIR, "/data")?;
        self.hub.run(&format!(
            "mkdir -p /kernel6/firmware && cp {pskeys} /kernel6/firmware/"
        ))?;
        self.kernel_path = KERNEL_IN_CACHE;
        self.write_kernel(None)?;
        (self.progress)(Stage::Restarting);
        self.restart();
        Ok(Switched {
            host,
            backup,
            backup_reused: reused,
            busybox_later: self.busybox_later,
            notes: self.notes,
        })
    }

    /// The switch of the old flash layout to one data partition (`Installer.from_old_layout`).
    fn switch_old_layout(mut self, host: String) -> Result<Updated, SystemError> {
        let mounts = self.hub.run("cat /proc/mounts")?;
        let (top, prefix) = if mounts.contains(" /overlay jffs2 ") {
            ("/overlay", "") // the running overlay root shows /data
        } else if mounts.contains(" /mnt/data jffs2 ") {
            let no_upper = self
                .hub
                .run("[ -d /mnt/data/upper ] && echo y; true")?
                .trim()
                .is_empty();
            let prefix = if no_upper {
                "/mnt/data"
            } else {
                "/mnt/data/upper"
            };
            ("/mnt/data", prefix)
        } else if mounts.contains(" /tmp/k6data jffs2 ") {
            ("/tmp/k6data", "/tmp/k6data/upper") // mounted by a run before this one
        } else {
            // data and cache on a USB stick: the flash data partition is not mounted
            self.hub
                .run("mkdir -p /tmp/k6data && mount -t jffs2 mtd:data /tmp/k6data")?;
            ("/tmp/k6data", "/tmp/k6data/upper")
        };
        let dir = format!("{top}/cache-import/kernel6");
        self.prepare_staged(&dir)?;
        let need = self.need_kb();
        if self.free_kb(top)? < 0 {
            return Err(SystemError::Room(
                "the free space of the data partition could not be measured: nothing was changed"
                    .to_owned(),
            ));
        }
        (self.progress)(Stage::MakingRoom);
        self.stop_services()?;
        // the 6.18 binaries in /data/harmony/bin work: they go only when room is short
        let mut if_short = REDEPLOYABLE.to_vec();
        if_short.push("/data/harmony/bin");
        if let Err(e) = self.make_room(top, need, prefix, &[], &if_short, "") {
            self.start_services();
            return Err(e);
        }
        self.stage(&dir, top)?;
        for flag in KEEP_FLAGS {
            self.hub.run(&format!(
                "[ -f /cache/kernel6/{flag} ] && cp /cache/kernel6/{flag} '{dir}/'; true"
            ))?;
        }
        let firmware_added = self.firmware_from_stock_root(&format!("{prefix}{FIRMWARE_DIR}"))?;
        self.write_kernel(None)?;
        (self.progress)(Stage::Restarting);
        self.restart();
        Ok(Updated {
            host,
            mode: Mode::OldLayout,
            kernel_written: true,
            root_staged: true,
            restarts: true,
            firmware_added,
            busybox_later: self.busybox_later,
            notes: self.notes,
        })
    }

    /// The update of a 6.18 Hub (`Installer.update`): what differs from its partitions, then the
    /// restart; nothing stopped or written when nothing differs. `None`: `confirm` said no.
    fn update(
        mut self,
        host: String,
        confirm: &mut dyn FnMut(Plan) -> bool,
    ) -> Result<Option<Updated>, SystemError> {
        let (kernel_same, root_same) = self.same_as_hub();
        let mut done = Updated {
            host,
            mode: Mode::Current,
            kernel_written: false,
            root_staged: false,
            restarts: false,
            firmware_added: 0,
            busybox_later: false,
            notes: Vec::new(),
        };
        if kernel_same && root_same {
            self.notes.push(
                "the Hub's kernel and root file system partitions hold these images: nothing to \
                 write (force writes them again)"
                    .to_owned(),
            );
            // the firmware files are no part of the images: a stock root still adds missing ones
            done.firmware_added = self.firmware_from_stock_root(FIRMWARE_DIR)?;
            if done.firmware_added > 0 {
                self.notes.push(
                    "firmware files added from the stock root folder: restart the Hub for \
                     Bluetooth to use them"
                        .to_owned(),
                );
            }
            done.notes = self.notes;
            return Ok(Some(done));
        }
        if !confirm(Plan::Update {
            kernel: !kernel_same,
            root: !root_same,
        }) {
            return Ok(None);
        }
        // measured before the services stop: a refusal leaves the Hub running
        self.prepare_staged(CACHE_STAGE)?;
        if root_same {
            // the root partition holds this image: only the rescue scripts are staged (a
            // different image staged earlier is removed by stage(), counted as stale)
            self.rootfs_staged = true;
        }
        let need = if self.rootfs_staged {
            32
        } else {
            self.images.rootfs.len() as i64 / 1024 + 128
        };
        let free = self.room_kb(CACHE_STAGE)?;
        if free < need {
            return Err(SystemError::Room(if free >= 0 {
                format!(
                    "/cache has {free} KB free, the root file system image needs {need} KB. \
                     Nothing was changed"
                )
            } else {
                "the free space of /cache could not be measured. Nothing was changed".to_owned()
            }));
        }
        (self.progress)(Stage::MakingRoom);
        self.stop_services()?;
        self.stage(CACHE_STAGE, CACHE_STAGE)?;
        done.firmware_added = self.firmware_from_stock_root(FIRMWARE_DIR)?;
        if kernel_same {
            self.notes.push(
                "the Hub's kernel partitions hold this kernel: not written again (force writes it)"
                    .to_owned(),
            );
        } else {
            self.write_kernel(Some(CACHE_ROOTFS))?;
        }
        (self.progress)(Stage::Restarting);
        self.restart();
        done.kernel_written = !kernel_same;
        done.root_staged = !root_same;
        done.restarts = true;
        done.busybox_later = self.busybox_later;
        done.notes = self.notes;
        Ok(Some(done))
    }

    fn backup(&mut self) -> Result<(PathBuf, bool), SystemError> {
        let host = self.hub.remote.host().to_owned();
        // a run before this one in the same boot took the backup and may have removed files since:
        // that backup is the stock one, if it is here and Harmony-NG is not back
        let prev = self.hub.run(&format!(
            "[ -e /data/harmony/bin/hub_daemon ] || cat {BACKUP_MARK} 2>/dev/null; true"
        ))?;
        let prev = prev.trim();
        let earlier = (!prev.is_empty() && !prev.contains('/') && prev != "." && prev != "..")
            .then(|| self.backups.join(prev));
        if let Some(dir) = earlier.filter(|d| complete_backup(d)) {
            self.notes.push(format!(
                "a run before this one backed the Hub up: no new backup ({})",
                dir.display()
            ));
            return Ok((dir, true));
        }
        let prepared = self.rootfs_staged
            || self
                .hub
                .run(
                    "{ [ -d /data/harmony ] && [ ! -e /data/harmony/bin/hub_daemon ]; } || \
                     [ -e /tmp/harmony_kernel_incomplete ] && echo y; true",
                )?
                .trim()
                == "y";
        if prepared {
            let older = older_backups(&self.backups, &host);
            self.notes.push(format!(
                "an earlier run removed Harmony-NG's binaries (or left the kernel incomplete): \
                 this backup is not the Hub as it was. For a rollback keep the backup of the \
                 first run{}",
                if older.is_empty() {
                    " (none found in this folder)".to_owned()
                } else {
                    format!(": {}", list(&older))
                }
            ));
        }
        let date = crate::hub::backup::timestamp(SystemTime::now()).replace('_', "-");
        let dir = self.backups.join(format!("{host}-{date}"));
        fs::create_dir_all(&dir).map_err(|error| SystemError::Local {
            path: dir.clone(),
            error,
        })?;
        for part in BACKUP_PARTS {
            let device = self.hub.mtd(part)?;
            self.hub.pull(
                &device,
                &dir.join(format!("{part}.bin")),
                part,
                self.progress,
            )?;
        }
        let name = dir
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        self.hub.run(&format!("echo '{name}' > {BACKUP_MARK}"))?;
        Ok((dir, false))
    }
}

fn push_busybox(
    hub: &mut Hub<'_>,
    busybox: &[u8],
    dir: &str,
    progress: &mut dyn FnMut(Stage),
) -> Result<(), SystemError> {
    hub.push(
        busybox,
        &format!("{dir}/busybox.new"),
        "the rescue BusyBox",
        progress,
    )?;
    hub.run(&format!(
        "chmod 755 '{dir}/busybox.new' && mv -f '{dir}/busybox.new' '{dir}/busybox'"
    ))
    .map(drop)
}

fn crlf_to_lf(bytes: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'\r' && bytes.get(i + 1) == Some(&b'\n') {
            i += 1;
            continue;
        }
        out.push(bytes[i]);
        i += 1;
    }
    out
}

/// A backup with every partition.
pub fn complete_backup(dir: &Path) -> bool {
    BACKUP_PARTS
        .iter()
        .all(|p| dir.join(format!("{p}.bin")).is_file())
}

fn older_backups(backups: &Path, host: &str) -> Vec<PathBuf> {
    let mut found: Vec<PathBuf> = fs::read_dir(backups)
        .map(|entries| {
            entries
                .filter_map(Result::ok)
                .map(|e| e.path())
                .filter(|p| {
                    p.file_name()
                        .is_some_and(|n| n.to_string_lossy().starts_with(&format!("{host}-")))
                        && complete_backup(p)
                })
                .collect()
        })
        .unwrap_or_default();
    found.sort();
    found
}

/// The switch of a rooted stock Hub, up to the restart into the 6.18 system. `backups` is the
/// Harmony-NG folder's `backups`. Nothing changes on the Hub until the checks passed and the
/// backup is taken.
pub fn switch_from_stock(
    remote: &mut dyn Remote,
    images: &Images,
    backups: &Path,
    progress: &mut dyn FnMut(Stage),
) -> Result<Switched, SystemError> {
    progress(Stage::Checking);
    let host = remote.host().to_owned();
    let mut hub = Hub { remote };
    let mode = hub_mode(&mut hub)?;
    if mode != Mode::Stock {
        return Err(SystemError::NotStock { mode });
    }
    let mut switch = Switch::new(hub, images, backups, progress);
    switch.refuse_during_update()?;
    switch.switch_stock(host)
}

fn hub_mode(hub: &mut Hub<'_>) -> Result<Mode, SystemError> {
    let uname = hub.run("uname -r")?;
    let mtd = hub.run("cat /proc/mtd")?;
    detect_mode(&uname, &mtd)
}

/// What the Python tool does for the mode the Hub is in, up to the restart: the stock switch (as
/// [`switch_from_stock`]), the switch of the old flash layout to one data partition, or the
/// update of a Hub on 6.18. `confirm` is asked before anything changes (the update: only when
/// something differs); no leaves the Hub as it was ([`Installed::Declined`]). Nothing changes
/// when no update or restart runs on the Hub.
pub fn install(
    remote: &mut dyn Remote,
    images: &Images,
    request: &Request,
    confirm: &mut dyn FnMut(Plan) -> bool,
    progress: &mut dyn FnMut(Stage),
) -> Result<Installed, SystemError> {
    progress(Stage::Checking);
    let host = remote.host().to_owned();
    let mut hub = Hub { remote };
    let mode = hub_mode(&mut hub)?;
    let mut switch = Switch::new(hub, images, &request.backups, progress);
    switch.force = request.force;
    switch.stock_root = request.stock_root.clone();
    switch.refuse_during_update()?;
    let plan = match mode {
        Mode::Stock => Plan::Switch,
        Mode::OldLayout => Plan::OneDataPartition,
        Mode::Current => {
            return Ok(match switch.update(host, confirm)? {
                Some(updated) => Installed::Updated(updated),
                None => Installed::Declined { mode },
            });
        }
    };
    if !confirm(plan) {
        return Ok(Installed::Declined { mode });
    }
    Ok(match mode {
        Mode::Stock => Installed::Switched(switch.switch_stock(host)?),
        _ => Installed::Updated(switch.switch_old_layout(host)?),
    })
}

/// Waits for the Hub after the restart (its first boot writes the root file system: minutes) and
/// checks it came back on 6.18, one data partition, booted from the root file system. `connect`
/// makes a new session; `sleep` waits (a no-op in tests).
pub fn wait_back(
    connect: &mut dyn FnMut() -> Result<Box<dyn Remote>, SshError>,
    sleep: &mut dyn FnMut(Duration),
    progress: &mut dyn FnMut(Stage),
) -> Result<(Box<dyn Remote>, String), SystemError> {
    progress(Stage::WaitingForHub);
    sleep(Duration::from_secs(20));
    let deadline = Instant::now() + Duration::from_secs(600);
    for _ in 0..120 {
        if Instant::now() >= deadline {
            break;
        }
        match connect() {
            Ok(mut remote) => {
                let mut hub = Hub {
                    remote: remote.as_mut(),
                };
                let kernel = hub.run("uname -r")?.trim().to_owned();
                let mtd = hub.run("cat /proc/mtd")?;
                let overlay = hub.run("grep -c '^overlay / overlay' /proc/mounts; true")?;
                if detect_mode(&kernel, &mtd).ok() == Some(Mode::Current) && overlay.trim() == "1" {
                    return Ok((remote, kernel));
                }
                return Err(SystemError::BackWrong { kernel });
            }
            // not up yet: its SSH answers once the root file system is written
            Err(SshError::Connect { .. } | SshError::Broken { .. } | SshError::Timeout { .. }) => {
                sleep(Duration::from_secs(10))
            }
            Err(other) => return Err(other.into()),
        }
    }
    Err(SystemError::NotBack)
}

/// After the first boot: the rescue BusyBox the switch had no room for, to `/cache/kernel6`.
/// Optional: a failure is a note (the deploy puts it there too).
pub fn finish(
    remote: &mut dyn Remote,
    images: &Images,
    switched: Switched,
    kernel: String,
    progress: &mut dyn FnMut(Stage),
) -> OnSystem {
    let mut notes = switched.notes;
    if switched.busybox_later {
        rescue_busybox_later(remote, images, &mut notes, progress);
    }
    OnSystem {
        host: switched.host,
        kernel,
        backup: switched.backup,
        notes,
    }
}

/// [`finish`] for [`Installed::Updated`], after [`wait_back`]: the rescue BusyBox there was no
/// room for, to `/cache/kernel6`; a failure is a note.
pub fn finish_update(
    remote: &mut dyn Remote,
    images: &Images,
    mut updated: Updated,
    progress: &mut dyn FnMut(Stage),
) -> Updated {
    if updated.busybox_later {
        rescue_busybox_later(remote, images, &mut updated.notes, progress);
        updated.busybox_later = false;
    }
    updated
}

fn rescue_busybox_later(
    remote: &mut dyn Remote,
    images: &Images,
    notes: &mut Vec<String>,
    progress: &mut dyn FnMut(Stage),
) {
    let Some(busybox) = &images.rescue_busybox else {
        return;
    };
    let mut hub = Hub { remote };
    match push_busybox(&mut hub, busybox, CACHE_STAGE, progress) {
        Ok(()) => notes.push("rescue BusyBox in /cache/kernel6".to_owned()),
        Err(e) => notes.push(format!(
            "the rescue BusyBox could not be copied ({e}): build/deploy_hub.py puts it in \
             /cache/kernel6; until then the fallback boot has no rescue shell"
        )),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::collections::HashMap;
    use std::io::Write;

    const MTD: [(&str, &str); 6] = [
        ("kernel", "mtd1"),
        ("kernel2", "mtd2"),
        ("root", "mtd3"),
        ("mfg", "mtd4"),
        ("data", "mtd5"),
        ("cache", "mtd6"),
    ];

    fn partition(name: &str) -> Vec<u8> {
        name.as_bytes().repeat(1000)
    }

    /// A PSKEY file of the stock root folder (the update case).
    const PSKEY: &[u8] = b"&0001 = 0000\n";
    const HARMONY: &str = "6.18.65-harmony";

    /// The fake Hub of `tests/fixtures/install_kernel6_transcript.py`: the same answers.
    struct FakeHub {
        tight: bool,
        sent: HashMap<String, Vec<u8>>,
        removed: i64,
        log: Vec<serde_json::Value>,
        kernel: &'static str,
        flash_answer: &'static str,
        backup_mark: Option<String>,
        incomplete: bool,
        /// A 6.18 Hub on the old flash layout, its mounts ("overlay", "usb").
        old_layout: bool,
        mounts: &'static str,
        /// The 6.18 Hub's partitions hold these images; a failed kernel write is marked.
        kernel_same: bool,
        root_same: bool,
        marked: bool,
        /// The PSKEY files a 6.18 Hub has.
        firmware: Vec<&'static str>,
    }

    impl FakeHub {
        fn new(tight: bool) -> Self {
            Self {
                tight,
                sent: HashMap::new(),
                removed: 0,
                log: Vec::new(),
                kernel: "2.6.31",
                flash_answer: "flash-image: wrote 2000 bytes\nrc=0\n",
                backup_mark: None,
                incomplete: false,
                old_layout: false,
                mounts: "",
                kernel_same: false,
                root_same: false,
                marked: false,
                firmware: STOCK_FIRMWARE.to_vec(),
            }
        }

        fn free(&self) -> i64 {
            let mut free = if self.tight {
                3000 + 1500 * self.removed
            } else {
                20000
            };
            for (path, data) in &self.sent {
                if path.contains("cache-import/") || path.starts_with("/cache/kernel6/") {
                    free -= data.len() as i64 / 1024;
                }
            }
            free
        }

        fn ran(&self, start: &str) -> bool {
            self.log
                .iter()
                .any(|e| e[1].as_str().is_some_and(|c| c.starts_with(start)))
        }

        fn answer(&mut self, cmd: &str) -> String {
            if cmd == "uname -r" {
                return format!("{}\n", self.kernel);
            }
            if cmd == "cat /proc/mtd" {
                let mut out = "dev:    size   erasesize  name\n".to_owned();
                for (n, m) in MTD {
                    // the 6.18 layout has one data partition
                    if n == "cache" && self.kernel.contains("harmony") && !self.old_layout {
                        continue;
                    }
                    out.push_str(&format!("{m}: 00100000 00010000 \"{n}\"\n"));
                }
                return out;
            }
            if cmd == "cat /proc/mounts" {
                return match self.mounts {
                    "overlay" => {
                        "overlay / overlay rw 0 0\n/dev/mtdblock5 /overlay jffs2 rw 0 0\n\
                         /dev/mtdblock6 /cache jffs2 rw 0 0\n"
                    }
                    "usb" => "overlay / overlay rw 0 0\n/dev/sda1 /cache vfat rw 0 0\n",
                    _ => "",
                }
                .to_owned();
            }
            if cmd.starts_with("for f in /tmp/harmony_kernel_incomplete") {
                // hub_images_cmd: the marks, then what the kernel and root partitions hold
                let i = images();
                let kernel = if self.kernel_same {
                    i.flash
                } else {
                    b"an older kernel".to_vec()
                };
                let root = if self.root_same {
                    i.rootfs
                } else {
                    b"an older root".to_vec()
                };
                let mark = if self.marked { "mark\n" } else { "" };
                return format!(
                    "{mark}{}  -\n{}  -\n",
                    sha256_hex(&kernel),
                    sha256_hex(&root)
                );
            }
            if let Some(rest) = cmd.strip_prefix("ls '") {
                if let Some(dir) = rest.strip_suffix("' 2>/dev/null; true") {
                    if dir.ends_with("/kernel6/firmware") {
                        return self.firmware.iter().map(|n| format!("{n}\n")).collect();
                    }
                }
            }
            if cmd.starts_with("ps | grep -c") {
                return "0\n".to_owned();
            }
            if cmd.starts_with("ls /lib/firmware/csr8811") {
                return "ok\n".to_owned();
            }
            if let Some(rest) = cmd.strip_prefix("grep '\"") {
                if let Some(name) = rest.strip_suffix("\"' /proc/mtd | cut -d: -f1") {
                    let m = MTD.iter().find(|(n, _)| *n == name).unwrap().1;
                    return format!("{m}\n");
                }
            }
            if let Some(rest) = cmd.strip_prefix("md5sum '") {
                let path = &rest[..rest.find('\'').unwrap()];
                if let Some(data) = self.sent.get(path) {
                    return format!("{}  {path}\n", md5_hex(data));
                }
                if let Some((n, _)) = MTD.iter().find(|(_, m)| path == format!("/dev/{m}")) {
                    return format!("{}  {path}\n", md5_hex(&partition(n)));
                }
                return String::new();
            }
            if cmd.starts_with("for f in '") && cmd.contains("/rootfs.sqfs.new'") {
                return "0\n".to_owned();
            }
            if cmd.starts_with("(/cache/bin/busybox df -k") {
                return format!("{}\n", self.free());
            }
            if cmd.starts_with("walk() {") {
                return if self.tight { "3000\n" } else { "500\n" }.to_owned();
            }
            let removes = cmd
                .strip_prefix("rm -rf '")
                .and_then(|r| r.split('\'').next())
                .is_some_and(|path| {
                    REDEPLOYABLE
                        .iter()
                        .chain(&["/data/harmony/bin"])
                        .any(|p| path.ends_with(p))
                });
            if removes {
                self.removed += 1;
                return String::new();
            }
            if cmd.starts_with("chmod 755 /tmp/k6_hub_util; killall") {
                return self.flash_answer.to_owned();
            }
            // what the Python fake does not script: the variants of the tests below
            if cmd.starts_with("[ -e /data/harmony/bin/hub_daemon ] || cat") {
                return self
                    .backup_mark
                    .clone()
                    .map(|m| m + "\n")
                    .unwrap_or_default();
            }
            if cmd.starts_with("[ -e /tmp/harmony_kernel_incomplete ]") && self.incomplete {
                return "y\n".to_owned();
            }
            if cmd.starts_with(": > /tmp/harmony_kernel_incomplete") {
                self.incomplete = true;
            }
            String::new()
        }
    }

    impl Remote for FakeHub {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            let stdout = if let Some(rest) = command.strip_prefix("cat > '") {
                self.log
                    .push(serde_json::json!(["send", command, input.len()]));
                self.sent
                    .insert(rest.trim_end_matches('\'').to_owned(), input.to_vec());
                String::new()
            } else {
                self.log.push(serde_json::json!(["run", command]));
                self.answer(command)
            };
            Ok(Answer {
                status: Some(0),
                stdout: stdout.into_bytes(),
                stderr: Vec::new(),
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            out: &mut dyn Write,
            _: Duration,
            progress: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            self.log.push(serde_json::json!(["read", command]));
            let device = command
                .strip_prefix("cat '")
                .unwrap()
                .trim_end_matches('\'');
            let (name, _) = MTD
                .iter()
                .find(|(_, m)| device == format!("/dev/{m}"))
                .unwrap();
            let data = partition(name);
            out.write_all(&data).map_err(SshError::Local)?;
            progress(data.len() as u64);
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    fn images() -> Images {
        let program = |len: usize| {
            let mut b = b"\x7fELF\x01\x02\x01".to_vec();
            b.extend(vec![0u8; 11]);
            b.extend([0, 8]);
            b.extend(vec![0u8; len]);
            b
        };
        let mut flash = vec![0x27, 0x05, 0x19, 0x56];
        flash.extend(vec![0u8; 1996]);
        let mut rootfs = b"hsqs".to_vec();
        rootfs.extend(vec![0u8; 3_760_124]);
        Images {
            flash,
            rootfs,
            hub_util: program(44),
            scripts: RESCUE_SCRIPTS
                .iter()
                .map(|s| (*s, format!("#!/bin/sh\r\n# {s}\r\nexit 0\r\n").into_bytes()))
                .collect(),
            rescue_busybox: Some(program(1_138_120)),
        }
    }

    struct Dir(PathBuf);

    impl Dir {
        fn new(name: &str) -> Self {
            let d = std::env::temp_dir().join(format!("hng-system-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&d);
            fs::create_dir_all(&d).unwrap();
            Self(d)
        }
    }

    impl Drop for Dir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    /// `10.0.0.9-YYYYmmdd-HHMMSS` written as `10.0.0.9-<date>`, as the Python transcript.
    fn undated(text: &str) -> String {
        let key = "10.0.0.9-";
        let mut out = String::new();
        let mut rest = text;
        while let Some(i) = rest.find(key) {
            out.push_str(&rest[..i + key.len()]);
            let after = &rest[i + key.len()..];
            let dated = after.len() >= 15
                && after.as_bytes()[8] == b'-'
                && after[..8].bytes().all(|b| b.is_ascii_digit())
                && after[9..15].bytes().all(|b| b.is_ascii_digit());
            if dated {
                out.push_str("<date>");
                rest = &after[15..];
            } else {
                rest = after;
            }
        }
        out.push_str(rest);
        out
    }

    fn replay(tight: bool) -> (Vec<serde_json::Value>, Result<Switched, SystemError>) {
        let dir = Dir::new(if tight { "tight" } else { "roomy" });
        let mut hub = FakeHub::new(tight);
        let images = images();
        let result = switch_from_stock(&mut hub, &images, &dir.0.join("backups"), &mut |_| {});
        let mut log: Vec<serde_json::Value> = hub
            .log
            .iter()
            .map(|e| match e[1].as_str() {
                Some(c) => {
                    let mut e = e.clone();
                    e[1] = serde_json::Value::String(undated(c));
                    e
                }
                None => e.clone(),
            })
            .collect();
        if let Ok(s) = &result {
            log.push(serde_json::json!(["busybox_later", s.busybox_later]));
            assert!(complete_backup(&s.backup));
            assert_eq!(
                fs::read(s.backup.join("mfg.bin")).unwrap(),
                partition("mfg")
            );
        }
        (log, result)
    }

    #[test]
    fn the_switch_sends_what_the_python_tool_sends() {
        let fixture: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/install_kernel6_transcript.json"
        ))
        .unwrap();
        for (name, tight) in [("roomy", false), ("tight", true)] {
            let (log, result) = replay(tight);
            assert!(result.is_ok(), "{name}: {:?}", result.err());
            let want = fixture[name].as_array().unwrap();
            for (i, (got, want)) in log.iter().zip(want).enumerate() {
                assert_eq!(got, want, "{name}: entry {i} differs");
            }
            assert_eq!(log.len(), want.len(), "{name}: not as many entries");
        }
    }

    #[test]
    fn the_python_commands_ported_as_they_are() {
        let mut paths: Vec<&str> = STOCK_ERA.to_vec();
        paths.push("/data/harmony/bin");
        paths.extend(REDEPLOYABLE);
        let cmd = size_walk_cmd(&paths, &STOCK_COPIES);
        assert!(cmd.ends_with(
            "do [ -f \"$p\" ] && [ ! -x \"$p\" ] && ls -ld \"$p\"; done; } 2>/dev/null | awk '{ s += $5 } END { print int(s / 1024) }'"
        ));
        assert_eq!(crlf_to_lf(b"a\r\nb\r\n\rc"), b"a\nb\n\rc");
    }

    #[test]
    fn modes() {
        assert_eq!(detect_mode("2.6.31\n", "").unwrap(), Mode::Stock);
        assert_eq!(
            detect_mode("6.18.65-harmony", "mtd6: x y \"cache\"").unwrap(),
            Mode::OldLayout
        );
        assert_eq!(detect_mode("6.18.65-harmony", "").unwrap(), Mode::Current);
        assert!(matches!(
            detect_mode("5.4.0", ""),
            Err(SystemError::UnknownKernel(_))
        ));
    }

    #[test]
    fn a_hub_on_6_18_is_refused_before_anything() {
        let dir = Dir::new("current");
        let mut hub = FakeHub::new(false);
        hub.kernel = "6.18.65-harmony";
        let r = switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {});
        assert!(matches!(
            r,
            Err(SystemError::NotStock {
                mode: Mode::Current
            })
        ));
        assert_eq!(hub.log.len(), 2);
        assert!(!r.unwrap_err().hub_changed());
    }

    #[test]
    fn nothing_written_leaves_the_old_kernel_and_no_restart() {
        let dir = Dir::new("rc3");
        let mut hub = FakeHub::new(false);
        hub.flash_answer = "flash-image: the image does not fit\nrc=3\n";
        match switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}) {
            Err(SystemError::KernelNotWritten { code, backup, .. }) => {
                assert_eq!(code, "3");
                assert!(backup.is_some_and(|b| complete_backup(&b)));
            }
            other => panic!("{other:?}"),
        }
        assert!(!hub.ran("(/data/harmony/bin/hub_sync"), "restarted");
        assert!(!hub.incomplete);
    }

    #[test]
    fn a_failed_write_is_marked_and_never_restarted() {
        let dir = Dir::new("rc1");
        let mut hub = FakeHub::new(false);
        hub.flash_answer = "flash-image: erase failed\nrc=1\n";
        let e = switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}).unwrap_err();
        assert!(matches!(&e, SystemError::KernelIncomplete { code } if code == "1"));
        assert!(e.to_string().contains("Do not restart"));
        assert!(hub.incomplete);
        assert!(!hub.ran("(/data/harmony/bin/hub_sync"));
        // no answer at all (the connection lost): the same
        let mut hub = FakeHub::new(false);
        hub.flash_answer = "";
        assert!(matches!(
            switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}),
            Err(SystemError::KernelIncomplete { code }) if code == "unknown"
        ));
    }

    #[test]
    fn a_backup_from_a_run_before_is_reused() {
        let dir = Dir::new("reuse");
        let earlier = dir.0.join("10.0.0.9-20261211-090000");
        fs::create_dir_all(&earlier).unwrap();
        for p in BACKUP_PARTS {
            fs::write(earlier.join(format!("{p}.bin")), b"x").unwrap();
        }
        let mut hub = FakeHub::new(false);
        hub.backup_mark = Some("10.0.0.9-20261211-090000".to_owned());
        let s = switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}).unwrap();
        assert!(s.backup_reused);
        assert_eq!(s.backup, earlier);
        assert!(!hub.ran("cat '/dev/"));
        // a mark that names a path, not a folder here, is not trusted
        let mut hub = FakeHub::new(false);
        hub.backup_mark = Some("../elsewhere".to_owned());
        let s = switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}).unwrap();
        assert!(!s.backup_reused);
    }

    #[test]
    fn no_room_is_refused_before_the_backup() {
        struct Full(FakeHub);
        impl Remote for Full {
            fn exec(&mut self, c: &str, i: &[u8], t: Duration) -> Result<Answer, SshError> {
                if c.starts_with("(/cache/bin/busybox df -k") {
                    self.0.log.push(serde_json::json!(["run", c]));
                    return Ok(Answer {
                        status: Some(0),
                        stdout: b"100\n".to_vec(),
                        stderr: Vec::new(),
                    });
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
        let dir = Dir::new("full");
        let mut hub = Full(FakeHub::new(false));
        let e = switch_from_stock(&mut hub, &images(), &dir.0, &mut |_| {}).unwrap_err();
        assert!(e.to_string().contains("Nothing was changed"), "{e}");
        assert!(!hub.0.ran("cat '/dev/"));
        assert!(!hub.0.ran("touch /tmp/harmony_stop"));
    }

    #[test]
    fn files_are_checked_before_the_hub_is_touched() {
        let dir = Dir::new("files");
        let files = Files::in_dir(&dir.0, None);
        assert!(matches!(files.load(), Err(SystemError::Files { missing }) if missing.len() == 7));
        let i = images();
        fs::create_dir_all(dir.0.join("static")).unwrap();
        fs::write(&files.flash, &i.flash).unwrap();
        fs::write(&files.rootfs, b"not squashfs").unwrap();
        fs::write(&files.hub_util, &i.hub_util).unwrap();
        for (name, data) in &i.scripts {
            fs::write(dir.0.join(name), data).unwrap();
        }
        assert!(matches!(files.load(), Err(SystemError::BadFile { .. })));
        fs::write(&files.rootfs, &i.rootfs).unwrap();
        let loaded = files.load().unwrap();
        assert!(loaded.rescue_busybox.is_none());
        assert_eq!(loaded.scripts.len(), 4);
    }

    /// The 6.18 Hubs of the transcript's cases (`CASES` in the recorder).
    fn case(name: &str) -> FakeHub {
        let mut hub = FakeHub::new(false);
        hub.kernel = HARMONY;
        match name {
            "update" => hub.firmware.truncate(2),
            "update-root" => hub.kernel_same = true,
            "update-same" => (hub.kernel_same, hub.root_same) = (true, true),
            "update-marked" => (hub.kernel_same, hub.root_same, hub.marked) = (true, true, true),
            "old-layout" => (hub.old_layout, hub.mounts) = (true, "overlay"),
            "old-layout-usb" => (hub.old_layout, hub.mounts, hub.tight) = (true, "usb", true),
            _ => panic!("{name}"),
        }
        hub
    }

    /// [`install`] against a fake Hub, saying yes; the stock root folder has the PSKEY file the
    /// Hub of the update case lacks.
    fn install_on(
        hub: &mut dyn Remote,
        dir: &Dir,
        force: bool,
    ) -> (Result<Installed, SystemError>, Vec<Plan>) {
        let stock_root = dir.0.join("stock");
        fs::create_dir_all(stock_root.join("lib").join("firmware")).unwrap();
        fs::write(
            stock_root
                .join("lib")
                .join("firmware")
                .join(STOCK_FIRMWARE[2]),
            PSKEY,
        )
        .unwrap();
        let request = Request {
            backups: dir.0.join("backups"),
            force,
            stock_root: Some(stock_root),
        };
        let mut asked = Vec::new();
        let r = install(
            hub,
            &images(),
            &request,
            &mut |plan| {
                asked.push(plan);
                true
            },
            &mut |_| {},
        );
        (r, asked)
    }

    #[test]
    fn the_update_and_the_old_layout_send_what_the_python_tool_sends() {
        let fixture: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/install_kernel6_transcript.json"
        ))
        .unwrap();
        let names = [
            "update",
            "update-root",
            "update-same",
            "update-marked",
            "old-layout",
            "old-layout-usb",
        ];
        for name in names {
            let dir = Dir::new(name);
            let mut hub = case(name);
            let (result, _) = install_on(&mut hub, &dir, false);
            let Ok(Installed::Updated(done)) = result else {
                panic!("{name}: {result:?}");
            };
            let mut log = hub.log.clone();
            log.push(serde_json::json!(["changed", done.restarts]));
            log.push(serde_json::json!(["busybox_later", done.busybox_later]));
            let want = fixture[name].as_array().unwrap();
            for (i, (got, want)) in log.iter().zip(want).enumerate() {
                assert_eq!(got, want, "{name}: entry {i} differs");
            }
            assert_eq!(log.len(), want.len(), "{name}: not as many entries");
        }
    }

    #[test]
    fn what_the_update_writes() {
        let dir = Dir::new("update-what");
        let check = |name: &str, kernel: bool, root: bool, restarts: bool, asked: usize| {
            let mut hub = case(name);
            let (r, plans) = install_on(&mut hub, &dir, false);
            let Ok(Installed::Updated(u)) = r else {
                panic!("{name}: {r:?}");
            };
            assert_eq!(u.mode, Mode::Current);
            assert_eq!(
                (u.kernel_written, u.root_staged, u.restarts),
                (kernel, root, restarts),
                "{name}"
            );
            assert_eq!(plans.len(), asked, "{name}");
            assert_eq!(hub.ran("touch /tmp/harmony_stop"), restarts, "{name}");
            assert_eq!(hub.ran("(/data/harmony/bin/hub_sync"), restarts, "{name}");
            assert_eq!(
                hub.ran("cat > '/cache/kernel6/rootfs.sqfs.new'"),
                root,
                "{name}"
            );
            assert_eq!(
                hub.ran("chmod 755 /tmp/k6_hub_util; killall"),
                kernel,
                "{name}"
            );
            (u, plans)
        };
        let (u, plans) = check("update", true, true, true, 1);
        assert_eq!(
            plans,
            [Plan::Update {
                kernel: true,
                root: true
            }]
        );
        assert_eq!(u.firmware_added, 1);
        check("update-root", false, true, true, 1);
        let (u, _) = check("update-same", false, false, false, 0);
        assert!(u.render_text().contains("nothing to write"));
        // a failed kernel write is marked: the kernel goes again, the root does not
        check("update-marked", true, false, true, 1);

        // force writes both, without reading the partitions
        let mut hub = case("update-same");
        let (r, _) = install_on(&mut hub, &dir, true);
        assert!(matches!(r, Ok(Installed::Updated(u)) if u.kernel_written && u.root_staged));
        assert!(!hub.ran("for f in /tmp/harmony_kernel_incomplete"));

        // no to the question: nothing stopped or written
        let mut hub = case("update");
        let r = install(
            &mut hub,
            &images(),
            &Request::default(),
            &mut |_| false,
            &mut |_| {},
        );
        assert!(matches!(
            r,
            Ok(Installed::Declined {
                mode: Mode::Current
            })
        ));
        assert!(!hub.ran("touch /tmp/harmony_stop"));
        assert!(!hub.ran("cat > "));
    }

    #[test]
    fn an_update_that_wrote_no_kernel_removes_the_staged_root() {
        let dir = Dir::new("update-rc3");
        let mut hub = case("update");
        hub.flash_answer = "flash-image: the image does not fit\nrc=3\n";
        let (r, _) = install_on(&mut hub, &dir, false);
        let e = r.unwrap_err();
        assert!(matches!(
            &e,
            SystemError::KernelNotWritten {
                root_removed: true,
                backup: None,
                ..
            }
        ));
        assert!(e.to_string().contains("removed again"), "{e}");
        assert!(hub.ran("rm -f '/cache/kernel6/rootfs.sqfs'; true"));
        assert!(hub.ran("rm -f /tmp/harmony_stop; (/data/harmony/init.sh start"));
        assert!(!hub.ran("(/data/harmony/bin/hub_sync"), "restarted");
    }

    #[test]
    fn an_update_without_room_in_cache_changes_nothing() {
        let dir = Dir::new("update-full");
        let mut hub = case("update");
        hub.tight = true; // 3000 KB, the image needs 3800
        let (r, _) = install_on(&mut hub, &dir, false);
        let e = r.unwrap_err();
        assert!(
            matches!(&e, SystemError::Room(m) if m.contains("/cache has 3000 KB free")),
            "{e}"
        );
        assert!(e.to_string().contains("Nothing was changed"));
        assert!(!hub.ran("touch /tmp/harmony_stop"));
        assert!(!hub.ran("cat > "));
    }

    #[test]
    fn the_old_layout_without_room_starts_the_services_again() {
        struct Full(FakeHub);
        impl Remote for Full {
            fn exec(&mut self, c: &str, i: &[u8], t: Duration) -> Result<Answer, SshError> {
                if c.starts_with("(/cache/bin/busybox df -k") {
                    self.0.log.push(serde_json::json!(["run", c]));
                    return Ok(Answer {
                        status: Some(0),
                        stdout: b"100\n".to_vec(),
                        stderr: Vec::new(),
                    });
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
        let dir = Dir::new("old-full");
        let mut hub = Full(case("old-layout"));
        let (r, plans) = install_on(&mut hub, &dir, false);
        assert_eq!(plans, [Plan::OneDataPartition]);
        let e = r.unwrap_err();
        assert!(
            matches!(&e, SystemError::Room(m) if m.contains("100 KB free")),
            "{e}"
        );
        // the 6.18 binaries went too, then the services were started again
        assert!(hub.0.ran("rm -rf '/data/harmony/bin'"));
        assert!(hub
            .0
            .ran("rm -f /tmp/harmony_stop; (/data/harmony/init.sh start"));
        assert!(!hub.0.ran("cat > "));
        assert!(!hub.0.ran("chmod 755 /tmp/k6_hub_util; killall"));
    }

    #[test]
    fn install_runs_the_stock_switch_on_a_stock_hub() {
        let dir = Dir::new("install-stock");
        let mut hub = FakeHub::new(false);
        let (r, plans) = install_on(&mut hub, &dir, false);
        assert_eq!(plans, [Plan::Switch]);
        let Ok(Installed::Switched(s)) = r else {
            panic!("{r:?}");
        };
        assert!(complete_backup(&s.backup));
        // the same commands as switch_from_stock: the Python tool's transcript
        let fixture: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/install_kernel6_transcript.json"
        ))
        .unwrap();
        let log = fixture["roomy"].as_array().unwrap();
        let undated_log: Vec<serde_json::Value> = hub
            .log
            .iter()
            .map(|e| {
                let mut e = e.clone();
                if let Some(c) = e[1].as_str() {
                    e[1] = serde_json::Value::String(undated(c));
                }
                e
            })
            .collect();
        assert_eq!(undated_log, log[..log.len() - 1]);
    }

    #[test]
    fn after_the_update_the_rescue_busybox() {
        let mut hub = case("update");
        let updated = Updated {
            host: "10.0.0.9".into(),
            mode: Mode::OldLayout,
            kernel_written: true,
            root_staged: true,
            restarts: true,
            firmware_added: 0,
            busybox_later: true,
            notes: Vec::new(),
        };
        let done = finish_update(&mut hub, &images(), updated, &mut |_| {});
        assert!(hub.ran("cat > '/cache/kernel6/busybox.new'"));
        assert!(!done.busybox_later);
        assert_eq!(done.notes, ["rescue BusyBox in /cache/kernel6"]);
        assert!(done.render_text().contains("one data partition"));
        assert!(Plan::OneDataPartition.warning().contains("boot flags"));
    }

    #[test]
    fn waiting_for_the_hub() {
        let mut tries = 0;
        let mut slept = Duration::ZERO;
        let (_, kernel) = wait_back(
            &mut || {
                tries += 1;
                if tries < 3 {
                    return Err(SshError::Connect {
                        host: "10.0.0.9".into(),
                        reason: "refused".into(),
                    });
                }
                let mut hub = FakeHub::new(false);
                hub.kernel = "6.18.65-harmony";
                Ok(Box::new(OnOverlay(hub)) as Box<dyn Remote>)
            },
            &mut |d| slept += d,
            &mut |_| {},
        )
        .unwrap();
        assert_eq!(kernel, "6.18.65-harmony");
        assert_eq!(slept, Duration::from_secs(40));

        // back, but still stock: the kernel did not take
        let e = wait_back(
            &mut || Ok(Box::new(OnOverlay(FakeHub::new(false))) as Box<dyn Remote>),
            &mut |_| {},
            &mut |_| {},
        )
        .err()
        .expect("an error");
        assert!(matches!(e, SystemError::BackWrong { .. }));

        // another host key: stop, do not wait
        let e = wait_back(
            &mut || {
                Err(SshError::HostKeyChanged {
                    host: "10.0.0.9".into(),
                    path: PathBuf::from("kh"),
                    line: 1,
                })
            },
            &mut |_| {},
            &mut |_| {},
        )
        .err()
        .expect("an error");
        assert!(matches!(
            e,
            SystemError::Ssh(SshError::HostKeyChanged { .. })
        ));
    }

    /// The 6.18 system booted from the root file system.
    struct OnOverlay(FakeHub);

    impl Remote for OnOverlay {
        fn exec(&mut self, c: &str, i: &[u8], t: Duration) -> Result<Answer, SshError> {
            if c.starts_with("grep -c '^overlay / overlay'") {
                return Ok(Answer {
                    status: Some(0),
                    stdout: b"1\n".to_vec(),
                    stderr: Vec::new(),
                });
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

    #[test]
    fn the_rescue_busybox_after_the_first_boot() {
        let images = images();
        let switched = Switched {
            host: "10.0.0.9".into(),
            backup: PathBuf::from("b"),
            backup_reused: false,
            busybox_later: true,
            notes: Vec::new(),
        };
        let mut hub = FakeHub::new(false);
        let done = finish(
            &mut hub,
            &images,
            switched,
            "6.18.65-harmony".into(),
            &mut |_| {},
        );
        assert!(hub.ran("cat > '/cache/kernel6/busybox.new'"));
        assert!(hub.ran("chmod 755 '/cache/kernel6/busybox.new' && mv -f"));
        assert_eq!(done.notes, ["rescue BusyBox in /cache/kernel6"]);
        assert!(done.render_text().contains("deploy_hub.py"));
    }
}
