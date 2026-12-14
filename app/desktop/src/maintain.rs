//! The update and the recovery of a Hub on the network (`docs/APP_TOOLS_DESIGN.md` 8.2 and
//! 8.3): the Hub is looked at first, then the phases run as the install's do, each with a result
//! in a few words or a reason to stop.
//!
//! - The update: the setup backed up (`hng_core::hub::config_backup`), the Hub's kernel and root
//!   file system compared with this release and written only where they differ, then the restart
//!   (`hng_core::hub::system::install`), Harmony-NG brought to this release
//!   (`hng_core::hub::deploy`, only the files that differ) and the check that it answers.
//! - Put back a setup backup (`hng_core::hub::setup_restore`).
//! - Back to the Logitech firmware, from the partitions the switch saved
//!   (`hng_core::hub::rollback`).
//! - The Logitech setup put back on a Hub on the Logitech firmware that still answers SSH (one
//!   that went back with the above, or was opened for the install): `hng_core::hub::restore_stock`.
//!   A Hub reset to its factory state needs the root over USB first: `hng hub restore-stock`.
//!
//! The simulated Hub (`HNG_SIMULATE=1`) runs every phase, for trying the screens.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use hng_core::hub::backup;
use hng_core::hub::config_backup;
use hng_core::hub::deploy::{self, StockSetup};
use hng_core::hub::reset_auth::{self, ResetAction, ResetAuthError};
use hng_core::hub::restore_stock;
use hng_core::hub::rollback::{self, RollbackError};
use hng_core::hub::setup_restore::{self, RestoreError};
use hng_core::hub::system::{self, Installed, Mode, SystemError};
use hng_core::hub::unit_id::UnitId;
use hng_core::hub_ssh::{self as ssh, Remote};

use crate::detect::Backend;
use crate::install::{self, Phase, Ran, Stop};

/// What to do to the Hub.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Job {
    Update,
    /// Put the setup in this backup back; `network`: its network settings too.
    RestoreSetup {
        backup: PathBuf,
        network: bool,
    },
    /// Write back the partitions the switch saved in this folder.
    Rollback {
        backup: PathBuf,
    },
    /// Put a stock backup back on a Hub on the Logitech firmware that answers SSH.
    RestoreStock {
        backup: PathBuf,
    },
    /// Reset or turn off web UI sign-in over SSH (`hub_user.sh`).
    ResetLogin {
        action: ResetAction,
    },
}

pub const UPDATE: [Phase; 5] = [
    Phase::Reach,
    Phase::SetupBackup,
    Phase::SystemUpdate,
    Phase::Update,
    Phase::Check,
];
pub const RESTORE: [Phase; 3] = [Phase::Reach, Phase::Restore, Phase::Check];
pub const ROLLBACK: [Phase; 2] = [Phase::Reach, Phase::Rollback];
pub const STOCK: [Phase; 2] = [Phase::Reach, Phase::StockRestore];
pub const RESET_LOGIN: [Phase; 2] = [Phase::Reach, Phase::ResetLogin];

impl Job {
    pub fn phases(&self) -> &'static [Phase] {
        match self {
            Self::Update => &UPDATE,
            Self::RestoreSetup { .. } => &RESTORE,
            Self::Rollback { .. } => &ROLLBACK,
            Self::RestoreStock { .. } => &STOCK,
            Self::ResetLogin { .. } => &RESET_LOGIN,
        }
    }
}

/// The Hub and the job.
#[derive(Debug, Clone)]
pub struct Target {
    pub unit: Option<UnitId>,
    pub address: String,
    pub job: Job,
}

/// A Hub on the network, as the app found it before the work.
#[derive(Debug, Clone)]
pub struct HubInfo {
    pub unit: Option<UnitId>,
    pub address: String,
    /// Its Wi-Fi MAC as 12 hex digits (the setup backups' names), else its address.
    pub tag: String,
    pub mode: Mode,
    pub platform: String,
    /// `uname -r`.
    pub kernel: String,
    /// Harmony-NG's version; `None` when it is not installed.
    pub version: Option<String>,
}

impl HubInfo {
    /// Refuse unknown or incompatible installs before a system image can be written.
    /// Equal versions are intentional: upstream and the fork can have the same number.
    pub fn upgrade_issue(&self, backend: Backend, release: Option<&str>) -> Option<&'static str> {
        if self.mode != Mode::Current {
            return Some("Use an existing Harmony-NG Hub with the current partition layout.");
        }
        if backend != Backend::Simulated && self.unit.is_none() {
            return Some(
                "Setup couldn't identify this Hub. Check the owner key and select it again.",
            );
        }
        if release != Some(install::preview_version()) {
            return Some("This download is incomplete or mixed with another release. Extract a fresh copy of Setup.");
        }
        if self.platform != "v4" {
            return Some("This package requires the v4 platform. Setup couldn't confirm a match. Keep your current firmware.");
        }
        let Some(current) = self.version.as_deref() else {
            return Some("Setup couldn't read the installed Harmony-NG version. Check this Hub before upgrading.");
        };
        let base = current
            .trim_start_matches('v')
            .split(['-', '+'])
            .next()
            .unwrap_or_default();
        let parts: Vec<_> = base.split('.').collect();
        if parts.len() != 3
            || parts[0] != "4"
            || parts.iter().any(|part| part.parse::<u32>().is_err())
        {
            return Some(
                "This upgrade supports Harmony-NG 4.x on v4 Hubs. Keep your current installation.",
            );
        }
        if hng_core::hub::plugins::compare_versions(base, install::preview_version()).is_gt() {
            return Some("This Hub is newer than the bundled release. Use a newer Setup download to avoid a downgrade.");
        }
        None
    }

    pub fn runs_harmony_ng(&self) -> bool {
        self.version.is_some()
    }

    /// The kernel as shown: "6.18.65".
    pub fn kernel_shown(&self) -> String {
        self.kernel
            .split('-')
            .next()
            .unwrap_or(&self.kernel)
            .to_owned()
    }
}

/// A backup to choose: its file or folder, and its date as shown.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BackupChoice {
    pub path: PathBuf,
    pub label: String,
}

/// The release this app installs: its Harmony-NG version.
pub fn release_version(backend: Backend) -> Option<String> {
    if backend == Backend::Simulated {
        return Some(install::preview_version().to_owned());
    }
    let folder = backup::harmony_folder()?;
    deploy::Payload::in_folder(&folder).version()
}

fn compatible_markers(markers: &str) -> bool {
    markers.split_whitespace().eq(["v4", "v4"])
}

/// Looks at the Hub over SSH: what it runs. Blocking.
pub fn look(backend: Backend, address: &str) -> Result<HubInfo, Stop> {
    if backend == Backend::Simulated {
        std::thread::sleep(Duration::from_millis(800));
        return Ok(HubInfo {
            unit: None,
            address: address.to_owned(),
            tag: "001122aabbcc".to_owned(),
            mode: Mode::Current,
            platform: "v4".into(),
            kernel: "6.18.65-harmony".to_owned(),
            version: Some("4.0.0".to_owned()),
        });
    }
    let host = install::host_at(address)?;
    let setup = install::ssh_setup()?;
    let mut session = ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
        .map_err(|e| install::ssh_stop(&e))?;
    let run = |session: &mut ssh::Session, command: &str| {
        session
            .exec(command, b"", Duration::from_secs(30))
            .map(|o| o.stdout_text().trim().to_owned())
            .map_err(|e| install::ssh_stop(&e))
    };
    let kernel = run(&mut session, "uname -r")?;
    let mtd = run(&mut session, "cat /proc/mtd")?;
    let mode = system::detect_mode(&kernel, &mtd).map_err(|e| {
        Stop::new(
            "The Hub runs a system this app does not know",
            format!("{e}."),
        )
    })?;
    let version = run(
        &mut session,
        "[ -x /data/harmony/init.sh ] && cat /data/harmony/VERSION 2>/dev/null; true",
    )?;
    let version = (!version.is_empty()).then_some(version);
    let platform = if mode == Mode::Current {
        // init.sh defines *absent* platform markers as legacy v4. Never
        // treat an unreadable or contradictory marker as an absent one.
        let markers=run(&mut session, "for p in /rom/etc/harmony/platform /data/harmony/platform; do if [ -e \"$p\" ]; then cat \"$p\" || exit 1; else echo v4; fi; echo; done")?;
        if compatible_markers(&markers) {
            "v4".into()
        } else {
            "unknown".into()
        }
    } else {
        String::new()
    };
    let tag = config_backup::hub_tag(&mut session)
        .map_err(|e| Stop::new("The Hub did not answer", format!("{e}.")))?;
    Ok(HubInfo {
        unit: UnitId::from_session(&mut session).map_err(|e| install::ssh_stop(&e))?,
        address: address.to_owned(),
        tag,
        mode,
        platform,
        kernel,
        version,
    })
}

fn backup_path(_folder: &Path) -> Option<PathBuf> {
    #[cfg(target_os = "linux")]
    {
        crate::linux::backup_path()
    }
    #[cfg(not(target_os = "linux"))]
    {
        Some(_folder.join(backup::BACKUP_DIR))
    }
}

pub(crate) fn writable_backups(folder: &Path) -> Result<PathBuf, Stop> {
    let dir = backup_path(folder).ok_or_else(|| {
        Stop::new(
            "No private backup folder",
            "Set HOME or XDG_STATE_HOME to an absolute path.",
        )
    })?;
    #[cfg(target_os = "linux")]
    crate::linux::private_directory(&dir).map_err(|error| {
        Stop::new(
            "Cannot save backups",
            format!("{} · {error}", dir.display()),
        )
    })?;
    Ok(dir)
}

/// This Hub's setup backups in the backups folder, newest first.
pub fn setup_backups(backend: Backend, info: &HubInfo) -> Vec<BackupChoice> {
    if backend == Backend::Simulated {
        return ["20261211_085417", "20261210_200831", "20261203_191502"]
            .iter()
            .map(|d| BackupChoice {
                path: PathBuf::from(format!("backups/hub_backup_{}_{d}.tar", info.tag)),
                label: date_label(d),
            })
            .collect();
    }
    let Some(backups) = backup::harmony_folder().and_then(|dir| backup_path(&dir)) else {
        return Vec::new();
    };
    setup_restore::setup_backups(&backups, Some(&info.tag))
        .into_iter()
        .map(|path| {
            let name = file_name(&path);
            let date = name
                .trim_end_matches(".tar")
                .rsplitn(3, '_')
                .take(2)
                .collect::<Vec<_>>();
            let label = match date.as_slice() {
                [time, day] => date_label(&format!("{day}_{time}")),
                _ => name.clone(),
            };
            BackupChoice { path, label }
        })
        .collect()
}

/// The partitions the switch saved for this Hub, newest first: what going back to the
/// Logitech firmware writes.
pub fn switch_backups(backend: Backend, info: &HubInfo) -> Vec<BackupChoice> {
    if backend == Backend::Simulated {
        return vec![BackupChoice {
            path: PathBuf::from(format!("backups/{}-20261210-194844", info.address)),
            label: date_label("20261210_194844"),
        }];
    }
    let Some(backups) = backup::harmony_folder().and_then(|dir| backup_path(&dir)) else {
        return Vec::new();
    };
    let Some(unit) = info.unit else {
        return Vec::new();
    };
    rollback::unit_backups(&backups, unit)
        .into_iter()
        .map(|b| BackupChoice {
            label: date_label(&b.date.replace('-', "_")),
            path: b.dir,
        })
        .collect()
}

/// The stock backups for this Hub (the newest first, then the first one), on a Hub on the
/// Logitech firmware.
pub fn stock_backups(backend: Backend, info: &HubInfo) -> Vec<BackupChoice> {
    if backend == Backend::Simulated {
        return vec![BackupChoice {
            path: PathBuf::from("backups/stock_hub_backup_latest.tar"),
            label: "The newest stock backup, 10 Dec 2026".to_owned(),
        }];
    }
    let Some(backups) = backup::harmony_folder().and_then(|dir| backup_path(&dir)) else {
        return Vec::new();
    };
    // Global latest/golden archives have no proof of ownership on a multi-Hub PC.
    let Some(unit) = info.unit else {
        return Vec::new();
    };
    let dir = unit.backup_dir(&backups);
    restore_stock::find_stock_backups(&dir, Some(&info.tag))
        .into_iter()
        .filter(|b| b.kind != restore_stock::BackupKind::Rolling)
        .map(|b| {
            let day = day_label(b.modified);
            let label = match b.kind {
                restore_stock::BackupKind::Latest => format!("The newest stock backup, {day}"),
                restore_stock::BackupKind::Golden => format!("The first backup, {day}"),
                _ => format!("Stock backup, {day}"),
            };
            BackupChoice {
                path: b.path,
                label,
            }
        })
        .collect()
}

/// Seconds since 1970 (UTC) as "10 Dec 2026".
fn day_label(secs: u64) -> String {
    // the civil date of a day count (Howard Hinnant's days_from_civil, reversed)
    let z = (secs / 86_400) as i64 + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = yoe + era * 400 + i64::from(month <= 2);
    let label = date_label(&format!("{year:04}{month:02}{day:02}_000000"));
    label.split(',').next().unwrap_or(&label).to_owned()
}

/// `YYYYmmdd_HHMMSS` (UTC) as "10 Dec 2026, 19:48 UTC".
pub fn date_label(stamp: &str) -> String {
    const MONTHS: [&str; 12] = [
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    ];
    let digits: String = stamp.chars().filter(char::is_ascii_digit).collect();
    if digits.len() != 14 {
        return stamp.to_owned();
    }
    let month: usize = digits[4..6].parse().unwrap_or(0);
    let Some(name) = month.checked_sub(1).and_then(|m| MONTHS.get(m)) else {
        return stamp.to_owned();
    };
    let day: u32 = digits[6..8].parse().unwrap_or(0);
    format!(
        "{day} {name} {}, {}:{} UTC",
        &digits[..4],
        &digits[8..10],
        &digits[10..12]
    )
}

/// Runs one phase; blocking, so it runs off the UI thread.
pub fn run(
    backend: Backend,
    phase: Phase,
    target: &Target,
    progress: &mut dyn FnMut(String),
) -> Result<Ran, Stop> {
    if backend == Backend::Simulated {
        return simulated(phase, target, progress);
    }
    if target.job == Job::Update
        && matches!(phase, Phase::Reach | Phase::SystemUpdate | Phase::Update)
    {
        install::verify_update_bundle()?;
    }
    match phase {
        Phase::Reach => reach(target),
        Phase::SetupBackup => back_up_setup(target, progress),
        Phase::SystemUpdate => update_system(target, progress),
        Phase::Update => update_harmony(target, progress),
        Phase::Check => {
            let checked = install::check_at(&target.address, target.job == Job::Update)?;
            if target.job == Job::Update {
                verify_fork(target)?;
            }
            Ok(checked)
        }
        Phase::Restore => restore_setup(target, progress),
        Phase::Rollback => roll_back(target, progress),
        Phase::StockRestore => restore_stock(target, progress),
        Phase::ResetLogin => reset_login(target, progress),
        other => Err(Stop::new(
            "This step is not part of the update or the recovery",
            format!("\"{}\" belongs to the install.", other.title()),
        )),
    }
}

pub(crate) fn connect(address: &str) -> Result<(ssh::Session, install::SshSetup), Stop> {
    let host = install::host_at(address)?;
    let setup = install::ssh_setup()?;
    let session = ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
        .map_err(|e| install::ssh_stop(&e))?;
    Ok((session, setup))
}

/// A version string alone cannot distinguish a fork from an upstream release.
fn fork_files_match(report: &str) -> bool {
    let Ok(pins) =
        serde_json::from_str::<serde_json::Value>(include_str!("../assets/hub-files.json"))
    else {
        return false;
    };
    let mut rows = report.lines();
    for name in ["hub_daemon", "hub_rf"] {
        let Some(pin) = pins[format!("bin/{name}")].as_str() else {
            return false;
        };
        let Some(line) = rows.next() else {
            return false;
        };
        let mut fields = line.split_whitespace();
        if fields.next() != Some(pin)
            || fields.next() != Some(format!("/data/harmony/bin/{name}").as_str())
            || fields.next().is_some()
        {
            return false;
        }
    }
    rows.next().is_none()
}

pub(crate) fn verify_fork(target: &Target) -> Result<(), Stop> {
    let (mut session, _) = connect(&target.address)?;
    if Some(recovery_unit(&mut session)?) != target.unit {
        return Err(install::identity_stop());
    }
    let report = session
        .exec(
            "sha256sum /data/harmony/bin/hub_daemon /data/harmony/bin/hub_rf",
            b"",
            Duration::from_secs(30),
        )
        .map_err(|e| install::ssh_stop(&e))?;
    if !report.success() || !fork_files_match(&report.stdout_text()) {
        return Err(Stop::new("Couldn’t verify the avias8 release",
            "The Hub answered, but Setup couldn’t confirm both Hub and radio files. Your local backup is preserved."));
    }
    Ok(())
}

/// The Hub answers SSH and runs what the job needs: the 6.18 system (and Harmony-NG for the
/// setup restore).
fn reach(target: &Target) -> Result<Ran, Stop> {
    let info = look(Backend::Usb, &target.address)?;
    if target.job == Job::Update && (info.unit.is_none() || info.unit != target.unit) {
        return Err(install::identity_stop());
    }
    if target.job == Job::Update {
        if let Some(reason) =
            info.upgrade_issue(Backend::Usb, release_version(Backend::Usb).as_deref())
        {
            return Err(Stop::new("This Hub cannot use this upgrade", reason));
        }
    }
    if matches!(target.job, Job::RestoreStock { .. }) {
        return match info.mode {
            Mode::Stock => Ok(Ran::done(format!(
                "Logitech firmware at {}",
                target.address
            ))),
            _ => Err(Stop::new(
                "The Hub runs Harmony-NG's system",
                "A Logitech setup goes back on the Logitech firmware: go back to it first.",
            )),
        };
    }
    if info.mode != Mode::Current {
        return Err(Stop::new(
            "The Hub does not run Harmony-NG's system",
            match info.mode {
                Mode::Stock => "It runs the Logitech firmware: install Harmony-NG on it instead.",
                _ => {
                    "It runs the 6.18 system on its old flash layout: update it with \
                     `hng hub system` first."
                }
            },
        ));
    }
    if matches!(
        target.job,
        Job::RestoreSetup { .. } | Job::ResetLogin { .. }
    ) && !info.runs_harmony_ng()
    {
        return Err(Stop::new(
            "Harmony-NG is not installed on the Hub",
            "This recovery needs a Hub that runs Harmony-NG.",
        ));
    }
    Ok(Ran::done(match &info.version {
        Some(v) => format!("Harmony-NG {v} at {}", target.address),
        None => format!("Linux {} at {}", info.kernel_shown(), target.address),
    }))
}

fn back_up_setup(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let (mut session, setup) = connect(&target.address)?;
    if target.job == Job::Update && Some(recovery_unit(&mut session)?) != target.unit {
        return Err(install::identity_stop());
    }
    progress("copying to this computer".to_owned());
    let done = config_backup::back_up(
        &mut session,
        &config_backup::Request {
            dir: writable_backups(&setup.folder)?,
            busybox: backup::find_stock_busybox(Some(&setup.folder)),
        },
        &mut |bytes| progress(format!("{} KB copied", bytes / 1024)),
    )
    .map_err(|e| {
        Stop::new(
            "The setup could not be backed up",
            format!("{e}. Nothing on the Hub was changed."),
        )
    })?;
    Ok(Ran::done(format!("{} KB saved", done.bytes.div_ceil(1024))))
}

/// The kernel and root file system: written where they differ from this release's, then the
/// restart and the wait for the Hub.
fn update_system(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let (mut session, setup) = connect(&target.address)?;
    let images = system::Files::in_folder(&setup.folder)
        .load()
        .map_err(|e| install::system_stop(&e))?;
    let request = system::Request {
        backups: writable_backups(&setup.folder)?,
        ..system::Request::default()
    };
    let mut last = None;
    let mut words = |stage: system::Stage| {
        let words = system_words(stage);
        if last.as_ref() != Some(&words) {
            progress(words.clone());
            last = Some(words);
        }
    };
    let icons = hng_core::hub::update_icons::Reserve::new(
        target.unit.ok_or_else(install::identity_stop)?,
        &request.backups,
    );
    let installed = icons
        .update(&mut session, &images, &request, &mut words)
        .map_err(|e| update_stop(&e))?;
    let updated = match installed {
        Installed::Updated(updated) => updated,
        Installed::Switched(_) | Installed::Declined { .. } => {
            return Err(Stop::new(
                "The Hub is not on Harmony-NG's system",
                "Nothing was changed. Install Harmony-NG on it instead.",
            ));
        }
    };
    if !updated.restarts {
        return Ok(Ran::done("up to date, nothing written"));
    }
    drop(session);
    let host = install::host_at(&target.address)?;
    let (mut back, kernel) = system::wait_back(
        &mut || {
            ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
                .map(|s| Box::new(s) as Box<dyn Remote>)
        },
        &mut std::thread::sleep,
        &mut words,
    )
    .map_err(|e| update_stop(&e))?;
    let what = match (updated.kernel_written, updated.root_staged) {
        (true, true) => "kernel and system",
        (true, false) => "kernel",
        _ => "system",
    };
    if UnitId::from_session(back.as_mut()).map_err(|e| install::ssh_stop(&e))? != target.unit {
        return Err(install::identity_stop());
    }
    system::finish_update(back.as_mut(), &images, updated, &mut words);
    progress("checking and restoring saved icons".to_owned());
    icons.restore(back.as_mut()).map_err(|e| {
        Stop::new(
            "The Hub restarted. Check its icons",
            format!("{e}. Keep the backup folder and retry from this computer."),
        )
    })?;
    Ok(Ran::done(format!(
        "{what} written, Linux {}",
        kernel.split('-').next().unwrap_or(&kernel)
    )))
}

fn system_words(stage: system::Stage) -> String {
    match stage {
        system::Stage::Checking => "comparing with this release".to_owned(),
        system::Stage::BackingUp { part, .. } => format!("backing up its {part} partition"),
        system::Stage::MakingRoom => "stopping Harmony-NG".to_owned(),
        system::Stage::Sending { what, sent, total } => {
            format!("copying {what}, {}%", sent * 100 / total.max(1))
        }
        system::Stage::WritingKernel => "writing the kernel: keep the power on".to_owned(),
        system::Stage::Restarting => "the Hub restarts".to_owned(),
        system::Stage::WaitingForHub => "the Hub starts its new system, a few minutes".to_owned(),
    }
}

fn update_stop(error: &SystemError) -> Stop {
    match error {
        SystemError::Command { what, .. } if what == "preserving Hub icons" => Stop::new(
            "Check the saved icons",
            format!("{error}. Keep this Setup folder and try again."),
        ),
        SystemError::KernelNotWritten { .. } => Stop::new(
            "The new kernel was not written",
            format!("{error}. The Hub keeps its system and Harmony-NG runs again. Try again."),
        ),
        SystemError::NotBack | SystemError::BackWrong { .. } => Stop::new(
            "The Hub did not come back after the update",
            format!(
                "{error}. Give it a few minutes more, then press Try again: what was written \
                 is not written again."
            ),
        ),
        other => install::system_stop(other),
    }
}

/// Harmony-NG brought to this release: only the files that differ.
fn update_harmony(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let (mut session, setup) = connect(&target.address)?;
    if Some(recovery_unit(&mut session)?) != target.unit {
        return Err(install::identity_stop());
    }
    let payload = deploy::Payload::in_folder(&setup.folder);
    let request = deploy::Request {
        // backed up by this update's first phase
        backups: None,
        stock_setup: StockSetup::Keep,
        // the Hub's system must be this release's now: the deploy checks it
        kernel_check: true,
        known_hosts: Some(setup.known_hosts.clone()),
    };
    let mut last = None;
    let mut words = |stage: deploy::Stage| {
        let words = match stage {
            deploy::Stage::Checking => "checking the Hub and the files".to_owned(),
            deploy::Stage::BackingUp { .. } => "backing up its setup".to_owned(),
            deploy::Stage::Stopping => "stopping its services".to_owned(),
            deploy::Stage::Sending { file, .. } => format!("copying {file}"),
            deploy::Stage::Restarting => "starting Harmony-NG".to_owned(),
        };
        if last.as_ref() != Some(&words) {
            progress(words.clone());
            last = Some(words);
        }
    };
    let done = deploy::deploy(
        &mut session,
        &payload,
        &request,
        &mut std::thread::sleep,
        &mut words,
    )
    .map_err(|e| install::deploy_stop(&e))?;
    let version = done
        .version
        .as_ref()
        .map_or_else(|| "Harmony-NG".to_owned(), |v| format!("Harmony-NG {v}"));
    Ok(Ran::done(match done.sent {
        0 => format!("{version}, nothing to copy"),
        1 => format!("{version}, 1 file copied"),
        n => format!("{version}, {n} files copied"),
    }))
}

fn restore_setup(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let Job::RestoreSetup {
        backup: path,
        network,
    } = &target.job
    else {
        return Err(Stop::new("No backup was chosen", "Go back and choose one."));
    };
    let (mut session, setup) = connect(&target.address)?;
    let request = setup_restore::Request {
        backup: path.clone(),
        dir: writable_backups(&setup.folder)?,
        busybox: backup::find_stock_busybox(Some(&setup.folder)),
        network: *network,
        other_hub: false,
    };
    let done = setup_restore::restore(
        &mut session,
        &request,
        &mut std::thread::sleep,
        &mut |stage| {
            progress(
                match stage {
                    setup_restore::Stage::Checking => "checking the backup",
                    setup_restore::Stage::BackingUp => "backing up the setup it has now",
                    setup_restore::Stage::Sending => "copying the setup to the Hub",
                    setup_restore::Stage::Restoring => "putting it back",
                    setup_restore::Stage::Starting => "starting Harmony-NG",
                }
                .to_owned(),
            )
        },
    )
    .map_err(|e| restore_stop(&e))?;
    Ok(Ran::done(format!("{} files put back", done.files.len())))
}

fn restore_stop(error: &RestoreError) -> Stop {
    match error {
        RestoreError::Ssh(ssh) => install::ssh_stop(ssh),
        RestoreError::Extract { .. } | RestoreError::NotBack { .. } => {
            Stop::new("The setup was not all put back", format!("{error}."))
        }
        _ => Stop::new("The setup could not be put back", format!("{error}.")),
    }
}

fn reset_login(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let Job::ResetLogin { action } = &target.job else {
        return Err(Stop::new(
            "No reset option was chosen",
            "Go back and choose how to reset sign-in.",
        ));
    };
    reset_auth::validate(action).map_err(|e| Stop::new("Check the new account", e.to_string()))?;
    progress("updating Hub sign-in over SSH".to_owned());
    let (mut session, _) = connect(&target.address)?;
    let report = reset_auth::reset_auth(&mut session, action).map_err(|e| match e {
        ResetAuthError::Ssh(ssh) => install::ssh_stop(&ssh),
        ResetAuthError::InvalidInput(msg) => Stop::new("Check the new account", msg.to_owned()),
        ResetAuthError::RemoteFailed(msg) => Stop::new("The Hub sign-in could not be reset", msg),
    })?;
    let summary = match report.username {
        Some(user) => format!("admin account '{user}' updated"),
        None => "sign-in turned off".to_owned(),
    };
    Ok(Ran::done(summary))
}

/// The partitions the switch saved, written back by the Hub's rescue tool; then the wait for
/// the Logitech firmware (about 15 minutes).
fn roll_back(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let Job::Rollback { backup: dir } = &target.job else {
        return Err(Stop::new("No backup was chosen", "Go back and choose one."));
    };
    let (mut session, setup) = connect(&target.address)?;
    let unit = recovery_unit(&mut session)?;
    if UnitId::from_backup(dir) != Some(unit) {
        return Err(install::identity_stop());
    }
    let request = rollback::RollbackRequest::new(dir, &setup.folder, false);
    let host = install::host_at(&target.address)?;
    let mut last = None;
    let done = rollback::rollback(
        &mut session,
        &mut || {
            ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
                .map(|s| Box::new(s) as Box<dyn Remote>)
        },
        &request,
        &mut std::thread::sleep,
        &Instant::now,
        &mut |stage| {
            let words = match stage {
                rollback::Stage::Checking => "checking the Hub".to_owned(),
                rollback::Stage::Sending { what, sent, total } => {
                    format!("copying {what}, {}%", sent * 100 / total.max(1))
                }
                rollback::Stage::Verifying => "checking the images on the Hub".to_owned(),
                rollback::Stage::Writing => "writing: keep the power on".to_owned(),
                rollback::Stage::WaitingForHub => {
                    "writing, about 15 minutes: keep the power on".to_owned()
                }
                rollback::Stage::StillWriting(_) => "still writing: keep the power on".to_owned(),
                rollback::Stage::Restarting(_) => "written; the Hub restarts".to_owned(),
            };
            if last.as_ref() != Some(&words) {
                progress(words.clone());
                last = Some(words);
            }
        },
    )
    .map_err(|e| rollback_stop(&e))?;
    Ok(Ran::done(match &done.kernel {
        Some(kernel) => format!("Logitech firmware, kernel {kernel}"),
        None => "written; the Hub restarted".to_owned(),
    }))
}

fn rollback_stop(error: &RollbackError) -> Stop {
    match error {
        RollbackError::Ssh(ssh) => install::ssh_stop(ssh),
        RollbackError::Stopped { .. } => Stop {
            urgent: true,
            ..Stop::new("Do not unplug the Hub", format!("{error}."))
        },
        e if e.flash_changed() => Stop::new(
            "Going back did not finish as it should",
            format!("{error}."),
        ),
        _ => Stop::new(
            "The Hub could not go back to the Logitech firmware",
            format!("{error}."),
        ),
    }
}

fn recovery_unit(session: &mut ssh::Session) -> Result<UnitId, Stop> {
    UnitId::from_session(session)
        .map_err(|e| install::ssh_stop(&e))?
        .ok_or_else(install::identity_stop)
}

/// A stock backup put back over SSH; the Hub restarts into the Logitech firmware with it.
fn restore_stock(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let Job::RestoreStock { backup: path } = &target.job else {
        return Err(Stop::new("No backup was chosen", "Go back and choose one."));
    };
    let (mut session, setup) = connect(&target.address)?;
    let backups_dir = recovery_unit(&mut session)?.backup_dir(&writable_backups(&setup.folder)?);
    if path.parent() != Some(backups_dir.as_path()) {
        return Err(install::identity_stop());
    }
    let checked = restore_stock::check(restore_stock::Request {
        backup: path.clone(),
        // Dropbear stays: the app can reach the Hub again, to install Harmony-NG later
        pure_stock: false,
        stock_resources: None,
        backups_dir,
        busybox: backup::find_stock_busybox(Some(&setup.folder)),
    })
    .map_err(|e| Stop::new("The backup cannot be put back", format!("{e}.")))?;
    let mut last = None;
    let done = restore_stock::restore_stock(&mut session, &checked, &mut |stage| {
        let words = match stage {
            restore_stock::Stage::Checking => "checking the Hub".to_owned(),
            restore_stock::Stage::Stopping => "stopping its programs".to_owned(),
            restore_stock::Stage::Busybox => "getting the tool for the copy ready".to_owned(),
            restore_stock::Stage::Extracting { sent, total, .. } => {
                format!("copying the backup, {}%", sent * 100 / total.max(1))
            }
            restore_stock::Stage::Syncing => "writing it to the flash".to_owned(),
            restore_stock::Stage::Restarting => "the Hub restarts".to_owned(),
        };
        if last.as_ref() != Some(&words) {
            progress(words.clone());
            last = Some(words);
        }
    })
    .map_err(|e| Stop::new("The Logitech setup was not put back", format!("{e}.")))?;
    Ok(Ran::done(format!(
        "{:.1} MB put back; the Hub restarts",
        done.bytes as f64 / (1024.0 * 1024.0)
    )))
}

fn file_name(path: &Path) -> String {
    path.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
}

fn simulated(phase: Phase, target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let steps: &[&str] = match phase {
        Phase::SystemUpdate => &[
            "comparing with this release",
            "copying the root file system image, 60%",
            "writing the kernel: keep the power on",
            "the Hub starts its new system, a few minutes",
        ],
        Phase::Update => &[
            "stopping its services",
            "copying hub_daemon",
            "starting Harmony-NG",
        ],
        Phase::Restore => &[
            "backing up the setup it has now",
            "copying the setup to the Hub",
            "putting it back",
            "starting Harmony-NG",
        ],
        Phase::StockRestore => &[
            "stopping its programs",
            "copying the backup, 70%",
            "writing it to the flash",
        ],
        Phase::Rollback => &[
            "copying the kernel, 50%",
            "checking the images on the Hub",
            "writing, about 15 minutes: keep the power on",
            "written; the Hub restarts",
        ],
        Phase::ResetLogin => &["updating Hub sign-in over SSH"],
        _ => &[],
    };
    for words in steps {
        progress((*words).to_owned());
        std::thread::sleep(Duration::from_millis(1200));
    }
    std::thread::sleep(Duration::from_secs(1));
    let summary = match phase {
        Phase::Reach => format!("Harmony-NG 4.0.0 at {}", target.address),
        Phase::SetupBackup => "62 KB saved".to_owned(),
        Phase::SystemUpdate => "kernel and system written, Linux 6.18.65".to_owned(),
        Phase::Update => format!("Harmony-NG {}, 9 files copied", install::preview_version()),
        Phase::Restore => "13 files put back".to_owned(),
        Phase::Rollback => "Logitech firmware, kernel 2.6.31".to_owned(),
        Phase::StockRestore => "2.1 MB put back; the Hub restarts".to_owned(),
        Phase::ResetLogin => match &target.job {
            Job::ResetLogin {
                action: ResetAction::SetAdmin { username, .. },
            } => format!("admin account '{}' updated", username.trim()),
            _ => "sign-in turned off".to_owned(),
        },
        _ => "done".to_owned(),
    };
    let mut ran = Ran::done(summary);
    if phase == Phase::Check {
        ran = install::check_simulated(&target.address);
    }
    Ok(ran)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn both_platforms_must_match() {
        assert!(compatible_markers("v4\n\nv4\n"));
        for markers in ["", "v4", "v4-time64 v4", "v4 v4-time64", "v4 v4 v4"] {
            assert!(!compatible_markers(markers));
        }
    }

    #[test]
    fn equal_version_is_not_proof_of_fork() {
        let pins: serde_json::Value =
            serde_json::from_str(include_str!("../assets/hub-files.json")).unwrap();
        let lines = ["hub_daemon", "hub_rf"].map(|n| {
            format!(
                "{}  /data/harmony/bin/{n}",
                pins[format!("bin/{n}")].as_str().unwrap()
            )
        });
        let report = lines.join("\n");
        assert!(fork_files_match(&report));
        assert!(!fork_files_match(&lines[0]));
        assert!(!fork_files_match(&report.replace("hub_rf", "hub_daemon")));
        assert!(!fork_files_match(&format!("x{report}")));
    }

    #[test]
    fn upgrade_requires_compatible_platform_identity_and_version() {
        let mut hub = HubInfo {
            unit: None,
            address: String::new(),
            tag: String::new(),
            mode: Mode::Current,
            platform: "v4".into(),
            kernel: String::new(),
            version: Some(install::preview_version().into()),
        };
        let release = Some(install::preview_version());
        assert!(hub.upgrade_issue(Backend::Usb, release).is_some());
        assert!(hub.upgrade_issue(Backend::Simulated, None).is_some());
        assert!(hub.upgrade_issue(Backend::Simulated, release).is_none());
        for bad in ["4.99.0", "3.1.0", "unknown", "4.0"] {
            hub.version = Some(bad.into());
            assert!(hub.upgrade_issue(Backend::Simulated, release).is_some());
        }
        hub.version = Some("v4.0.0".into());
        assert!(hub.upgrade_issue(Backend::Simulated, release).is_none());
        for other in ["v4-time64", ""] {
            hub.platform = other.into();
            assert!(hub.upgrade_issue(Backend::Simulated, release).is_some());
        }
    }

    #[test]
    fn days_from_file_times() {
        assert_eq!(day_label(0), "1 Jan 1970");
        // 2026-12-10 19:48:44 UTC
        assert_eq!(day_label(1_796_932_124), "10 Dec 2026");
        assert_eq!(day_label(951_782_400), "29 Feb 2000");
    }

    #[test]
    fn dates_as_shown() {
        assert_eq!(date_label("20261210_194844"), "10 Dec 2026, 19:48 UTC");
        assert_eq!(date_label("20260105-090000"), "5 Jan 2026, 09:00 UTC");
        assert_eq!(date_label("garbage"), "garbage");
        assert_eq!(date_label("20261310_194844"), "20261310_194844");
    }

    #[test]
    fn each_job_has_its_phases() {
        assert_eq!(Job::Update.phases().first(), Some(&Phase::Reach));
        assert_eq!(Job::Update.phases().last(), Some(&Phase::Check));
        let restore = Job::RestoreSetup {
            backup: PathBuf::new(),
            network: false,
        };
        assert!(restore.phases().contains(&Phase::Restore));
        let back = Job::Rollback {
            backup: PathBuf::new(),
        };
        // no check that Harmony-NG answers: the Hub runs the Logitech firmware after it
        assert!(!back.phases().contains(&Phase::Check));
        let reset = Job::ResetLogin {
            action: ResetAction::DisableAuth,
        };
        assert_eq!(reset.phases(), &RESET_LOGIN);
    }
}

#[cfg(all(test, not(feature = "upgrade-only")))]
mod walkthroughs {
    use super::*;

    #[test]
    #[ignore = "runs real-time simulated progress delays"]
    fn simulated_fresh_install() {
        let target = install::Target {
            unit: None,
            address: "192.0.2.1".into(),
            old_setup: install::OldSetup::StartFresh,
            resume: false,
        };
        for phase in install::PHASES {
            let result =
                install::run(Backend::Simulated, None, phase, &target, &mut |_| {}).unwrap();
            assert_eq!(result.installed.is_some(), phase == Phase::Check);
            assert!(result.setup.is_none());
        }
    }

    #[test]
    #[ignore = "runs real-time simulated progress delays"]
    fn simulated_fresh_install_imports_after_backup() {
        let target = install::Target {
            unit: None,
            address: "192.0.2.1".into(),
            old_setup: install::OldSetup::Keep,
            resume: false,
        };
        let mut backed_up = false;
        for phase in install::PHASES {
            if matches!(phase, Phase::System | Phase::Deploy) {
                assert!(backed_up);
            }
            let result =
                install::run(Backend::Simulated, None, phase, &target, &mut |_| {}).unwrap();
            backed_up |= phase == Phase::Backup;
            assert_eq!(result.installed.is_some(), phase == Phase::Check);
            assert_eq!(result.setup.is_some(), phase == Phase::Deploy);
        }
    }

    #[test]
    #[ignore = "runs real-time simulated progress delays"]
    fn simulated_existing_hub_upgrade() {
        let target = Target {
            unit: None,
            address: "192.0.2.2".into(),
            job: Job::Update,
        };
        let mut backed_up = false;
        for &phase in target.job.phases() {
            if matches!(phase, Phase::Update | Phase::SystemUpdate) {
                assert!(backed_up);
            }
            let result = run(Backend::Simulated, phase, &target, &mut |_| {}).unwrap();
            backed_up |= phase == Phase::SetupBackup;
            assert_eq!(result.installed.is_some(), phase == Phase::Check);
        }
    }
}
