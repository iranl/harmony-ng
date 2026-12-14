//! Install in seven phases. Before opening the Hub, validate the local release, the
//! backup destination, and the identity captured when the user chose the USB Hub.
//! Every subsequent connection must match that unit, including on retries.

use std::time::Duration;

use std::path::{Path, PathBuf};

use hng_core::hub::backup;
use hng_core::hub::deploy::{self, DeployError, StockOutcome, StockSetup};
use hng_core::hub::root;
#[cfg(not(feature = "owner-setup"))]
use hng_core::hub::root::{RootError, SshWait, Stage};
use hng_core::hub::status::{self, System};
use hng_core::hub::system::{self, Mode, SystemError};
use hng_core::hub::unit_id::UnitId;
use hng_core::hub_ssh::{self as ssh, SshError};
use hng_core::net::{self, Host};
use hng_core::owner_key;
use hng_core::usb::UsbError;

use crate::detect::Backend;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Phase {
    Network,
    Key,
    Root,
    Backup,
    System,
    Deploy,
    Check,
    // the update and the recovery (`maintain.rs`)
    Reach,
    SetupBackup,
    SystemUpdate,
    Update,
    Restore,
    Rollback,
    StockRestore,
    ResetLogin,
}

pub const PHASES: [Phase; 7] = [
    Phase::Network,
    Phase::Key,
    Phase::Root,
    Phase::Backup,
    Phase::System,
    Phase::Deploy,
    Phase::Check,
];

impl Phase {
    pub fn title(self) -> &'static str {
        match self {
            Self::Network => "Check the installation files and Hub",
            Self::Key if cfg!(feature = "owner-setup") => "Check this PC’s owner key",
            Self::Root if cfg!(feature = "owner-setup") => "Verify access to the selected Hub",
            Self::Key => "Make this computer's key for the Hub",
            Self::Root => "Open the Hub for the install",
            Self::Backup => "Confirm the saved Logitech settings",
            Self::System => "Switch the Hub to its new system",
            Self::Deploy => "Install Harmony-NG",
            Self::Check => "Check that Harmony-NG answers",
            Self::Reach => "Reach the Hub over your network",
            Self::SetupBackup => "Back up the Hub's setup",
            Self::SystemUpdate => "Update the Hub's system",
            Self::Update => "Update Harmony-NG",
            Self::Restore => "Put the setup back",
            Self::Rollback => "Put back the Logitech firmware",
            Self::StockRestore => "Put back the Logitech setup",
            Self::ResetLogin => "Reset Hub web UI sign-in",
        }
    }

    /// What it is doing, shown while it runs.
    pub fn doing(self) -> &'static str {
        match self {
            Self::Network => "asking the Hub",
            Self::Key if cfg!(feature = "owner-setup") => "checking the existing key",
            Self::Root if cfg!(feature = "owner-setup") => "checking the Hub’s identity",
            Self::Key => "making the key",
            Self::Root => "the Hub restarts",
            Self::Backup => "checking the saved file",
            Self::System => "writing; the Hub restarts",
            Self::Deploy => "copying files",
            Self::Check => "asking Harmony-NG",
            Self::Reach => "connecting over SSH",
            Self::SetupBackup => "copying to this computer",
            Self::SystemUpdate => "comparing with this release",
            Self::Update => "copying what changed",
            Self::Restore => "copying; Harmony-NG restarts",
            Self::Rollback => "writing: keep the power on",
            Self::StockRestore => "copying; the Hub restarts",
            Self::ResetLogin => "updating sign-in over SSH",
        }
    }
}

/// What the install does with the setup made in Logitech's app (its devices and activities):
/// a Hub bought second-hand carries its last owner's. Asked before the install starts.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OldSetup {
    /// Bring it into Harmony-NG: the Hub's owner made it.
    Keep,
    /// Leave it out (`--start-fresh` of the deploy): it stays on the Hub, unused.
    StartFresh,
}

/// What the install needs to know about the Hub.
#[derive(Debug, Clone)]
pub struct Target {
    pub unit: Option<UnitId>,
    /// The Hub's address on the network.
    pub address: String,
    pub old_setup: OldSetup,
    /// Try again after phases went through: a Hub that runs Harmony-NG is this install's.
    pub resume: bool,
}

/// What a finished install found.
#[derive(Debug, Clone)]
pub struct Installed {
    pub address: String,
    pub version: Option<String>,
    pub web_ui: Option<String>,
    pub remote_notice: Option<crate::remotes::FirmwareNotice>,
}

/// A phase that went through: its result in a few words, and at the end what was installed.
#[derive(Debug, Clone)]
pub struct Ran {
    pub summary: String,
    pub installed: Option<Installed>,
    /// What became of the Logitech setup on the Hub, from the deploy.
    pub setup: Option<SetupDone>,
}

impl Ran {
    pub(crate) fn done(summary: impl Into<String>) -> Self {
        Self {
            summary: summary.into(),
            installed: None,
            setup: None,
        }
    }
}

/// The Logitech setup on the Hub, after the deploy.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SetupDone {
    /// Brought in; `left_out` buttons and steps could not be, listed in the file `list`.
    BroughtIn {
        devices: usize,
        activities: usize,
        left_out: usize,
        list: Option<PathBuf>,
    },
    /// Its files could not be read.
    NotBroughtIn { reason: String },
}

/// Why the install stopped, and what to do: commands to run, when there are.
#[derive(Debug, Clone)]
pub struct Stop {
    pub title: String,
    pub detail: String,
    pub commands: Vec<String>,
    /// The Hub must stay powered and the install be run again at once: a kernel half written.
    pub urgent: bool,
}

impl Stop {
    pub(crate) fn new(title: impl Into<String>, detail: impl Into<String>) -> Self {
        Self {
            title: title.into(),
            detail: detail.into(),
            commands: Vec::new(),
            urgent: false,
        }
    }
}

/// Runs one phase; blocking, so it runs off the UI thread. `progress` gets a few words on
/// where a long phase is, in place of its `doing` line.
pub fn run(
    backend: Backend,
    approval: Option<&crate::stock_backup::Approval>,
    phase: Phase,
    target: &Target,
    progress: &mut dyn FnMut(String),
) -> Result<Ran, Stop> {
    if cfg!(feature = "upgrade-only") {
        return Err(Stop::new(
            "Existing Hubs only",
            "Choose Upgrade Harmony-NG.",
        ));
    }
    if backend == Backend::Usb && !approval.is_some_and(|a| a.matches(target, backend)) {
        return Err(identity_stop());
    }
    match backend {
        Backend::Simulated => simulated(phase, target, progress),
        Backend::Usb => match phase {
            Phase::Network => {
                progress("checking files and backup location".to_owned());
                preflight(target)?;
                progress("checking the Hub".to_owned());
                find_on_network(target)
            }
            Phase::Key => owner_key(),
            #[cfg(feature = "owner-setup")]
            Phase::Root => verify_owner_access(target),
            #[cfg(not(feature = "owner-setup"))]
            Phase::Root => open_hub(target, progress),
            Phase::Backup => verify_copy(target, approval.ok_or_else(identity_stop)?),
            Phase::System => switch_system(target, progress),
            Phase::Deploy => deploy_harmony(target, progress),
            Phase::Check => check_installed(target),
            other => Err(not_an_install_phase(other)),
        },
    }
}

/// A phase of the update or the recovery given to the install: never, the lists are fixed.
fn not_an_install_phase(phase: Phase) -> Stop {
    Stop::new(
        "This step is not part of the install",
        format!(
            "\"{}\" belongs to the update or the recovery.",
            phase.title()
        ),
    )
}

/// What the SSH phases need: this computer's key, the host key file and the Harmony-NG folder.
pub(crate) struct SshSetup {
    pub key: PathBuf,
    pub known_hosts: PathBuf,
    pub folder: PathBuf,
}

pub(crate) fn ssh_setup() -> Result<SshSetup, Stop> {
    let key = owner_key::ssh_dir()
        .and_then(|dir| owner_key::find(&dir))
        .map_err(|e| Stop::new("This computer's key cannot be read", format!("{e}.")))?
        .ok_or_else(|| {
            Stop::new(
                "This computer's key is gone",
                "The Hub was opened for this computer's harmony_owner key in .ssh of your home \
                 folder, and it is not there any more. Put it back and try again.",
            )
        })?;
    let known_hosts = ssh::known_hosts_file().ok_or_else(|| {
        Stop::new(
            "This computer has no home folder for SSH",
            "The Hub's SSH key is recorded in .ssh of your home folder, and there is none.",
        )
    })?;
    let folder = backup::harmony_folder().ok_or_else(|| {
        Stop::new(
            "The Harmony-NG folder was not found",
            "Setup needs the bundled Hub files. Reinstall the package or extract the entire archive and try again.",
        )
    })?;
    Ok(SshSetup {
        key: key.private_path,
        known_hosts,
        folder,
    })
}

/// Local availability only. Access and session identity still need to be verified on the Hub.
pub(crate) fn has_owner_key() -> bool {
    owner_key::ssh_dir()
        .and_then(|dir| owner_key::find(&dir))
        .is_ok_and(|key| key.is_some())
}

/// The Windows release only reads an existing key. Never create or install a key here.
#[cfg(feature = "owner-setup")]
fn owner_key() -> Result<Ran, Stop> {
    let dir = owner_key::ssh_dir().map_err(|_| missing_key())?;
    require_owner_key(&dir)
}

#[cfg(feature = "owner-setup")]
fn missing_key() -> Stop {
    Stop::new(
        "Use the PC with your Hub’s owner key",
        "This Hub must already accept this PC’s Harmony owner key. Setup cannot unlock a factory Hub or create access. Your firmware is unchanged.",
    )
}

#[cfg(feature = "owner-setup")]
fn require_owner_key(dir: &Path) -> Result<Ran, Stop> {
    owner_key::find(dir)
        .ok()
        .flatten()
        .ok_or_else(missing_key)?;
    Ok(Ran::done("existing key found"))
}

/// Authenticate before taking a backup. Recheck the same identity at every later connection.
#[cfg(feature = "owner-setup")]
fn verify_owner_access(target: &Target) -> Result<Ran, Stop> {
    target.unit()?;
    let host = host(target)?;
    let setup = ssh_setup()?;
    let mut session = ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
        .map_err(|error| {
            let mut stop = ssh_stop(&error);
            stop.detail.push_str(" This preview requires existing owner access. It cannot enable SSH on a factory Hub.");
            stop
        })?;
    target.verify_session(&mut session)?;
    Ok(Ran::done("owner access and Hub identity verified"))
}

/// This computer's key for its Hubs, the one the Python tools use too; made when there is none.
#[cfg(not(feature = "owner-setup"))]
fn owner_key() -> Result<Ran, Stop> {
    let key = owner_key::ssh_dir()
        .and_then(|dir| owner_key::find_or_create(&dir))
        .map_err(|e| {
            Stop::new(
                "This computer's key for the Hub could not be made",
                format!("{e}."),
            )
        })?;
    let name = key
        .public_path
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default();
    Ok(Ran::done(if key.created {
        format!("made {name}")
    } else {
        format!("using {name}")
    }))
}

pub(crate) fn identity_stop() -> Stop {
    Stop::new(
        "Could not verify this Hub",
        "The factory ID or address is missing or does not match the selected Hub. Check the USB cable and Wi-Fi, then select the Hub again. Keep it powered during a retry.",
    )
}

impl Target {
    fn unit(&self) -> Result<UnitId, Stop> {
        self.unit.ok_or_else(identity_stop)
    }

    pub(crate) fn verify_usb(&self, current: &status::HubStatus) -> Result<(), Stop> {
        let wifi = current.wifi.as_ref().filter(|w| w.is_connected());
        if current.unit != Some(self.unit()?)
            || !matches!(current.system, System::Stock { .. })
            || (cfg!(target_os = "linux") && !current.standard_stock_hub())
            || wifi.and_then(|w| w.address.as_ref()) != Some(&self.address)
        {
            return Err(identity_stop());
        }
        Ok(())
    }

    fn backups(&self, folder: &Path) -> Result<PathBuf, Stop> {
        let dir = self
            .unit()?
            .backup_dir(&crate::maintain::writable_backups(folder)?);
        #[cfg(target_os = "linux")]
        crate::linux::private_directory(&dir).map_err(|error| {
            Stop::new(
                "Cannot save backups",
                format!("{} · {error}", dir.display()),
            )
        })?;
        Ok(dir)
    }

    fn verify_session(&self, remote: &mut dyn ssh::Remote) -> Result<(), Stop> {
        let expected = self.unit()?;
        if UnitId::from_session(remote).map_err(|e| ssh_stop(&e))? != Some(expected) {
            return Err(identity_stop());
        }
        Ok(())
    }
}

fn files_stop(reason: impl Into<String>) -> Stop {
    Stop::new(
        "Check the Harmony-NG release",
        format!(
            "{}. Start Setup from the complete, unpacked Hub release.",
            reason.into()
        ),
    )
}

fn validate_files(folder: &Path) -> Result<(), Stop> {
    hng_core::hub::preflight::validate_files(folder).map_err(files_stop)
}

fn check_backup_dir(dir: &Path) -> std::io::Result<()> {
    use std::fs;
    fs::create_dir_all(dir)?;
    let probe = dir.join(format!(".write-test-{}", std::process::id()));
    let file = fs::File::create_new(&probe)?;
    drop(file);
    fs::remove_file(probe)
}

pub(crate) fn verify_bundle(folder: &Path) -> Result<(), String> {
    let manifest = include_str!("../assets/hub-files.json");
    if cfg!(any(
        feature = "upgrade-only",
        feature = "owner-setup",
        target_os = "linux"
    )) {
        let mut pins: std::collections::BTreeMap<String, String> =
            serde_json::from_str(manifest).map_err(|e| e.to_string())?;
        // Windows and Linux downloads omit the host Python tools. All deployed files stay pinned.
        pins.retain(|path, _| !path.ends_with(".py"));
        #[cfg(target_os = "linux")]
        crate::linux::check_inventory(folder, &pins)?;
        let filtered = serde_json::to_string(&pins).map_err(|e| e.to_string())?;
        return hng_core::hub::preflight::verify_pins(folder, &filtered);
    }
    hng_core::hub::preflight::verify_pins(folder, manifest)
}

pub(crate) fn verify_update_bundle() -> Result<(), Stop> {
    let folder = backup::harmony_folder().ok_or_else(|| files_stop("Release folder not found"))?;
    validate_files(&folder)?;
    verify_bundle(&folder).map_err(files_stop)
}

fn preflight(target: &Target) -> Result<(), Stop> {
    let folder = backup::harmony_folder().ok_or_else(|| files_stop("Release folder not found"))?;
    validate_files(&folder)?;
    verify_bundle(&folder).map_err(files_stop)?;
    let dir = target.backups(&folder)?;
    check_backup_dir(&dir).map_err(|e| {
        Stop::new(
            "Cannot save the Hub backup",
            format!(
                "Check permissions and available space in {}. {e}",
                dir.display()
            ),
        )
    })?;
    if !target.resume {
        target.verify_usb(&status::over_usb().map_err(|e| usb_stop(&e))?)?;
    }
    Ok(())
}

/// Check the device again on the same USB handle used for the operation. After a
/// system switch USB may be unavailable, so a retry needs a verified SSH session.
#[cfg(not(feature = "owner-setup"))]
fn open_hub(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let host = host(target)?;
    if net::port_open(&host, root::SSH_PORT, Duration::from_secs(2)).unwrap_or(false) {
        let setup = ssh_setup()?;
        let mut session = ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
            .map_err(|e| ssh_stop(&e))?;
        target.verify_session(&mut session)?;
        return Ok(Ran::done("verified this Hub over SSH"));
    }
    let opened = hng_core::usb::device::open_hub().map_err(|e| usb_stop(&e))?;
    let mut client = hng_core::usb::client::Client::new(opened.transport);
    target.verify_usb(&status::read(opened.model, &mut client).map_err(|e| usb_stop(&e))?)?;
    let key = owner_key::ssh_dir()
        .and_then(|dir| owner_key::find_or_create(&dir))
        .map_err(|e| Stop::new("This computer's key is gone", format!("{e}.")))?;

    let mut last = None;
    root::root(opened.model, &mut client, &key.public, true, &mut |stage| {
        let words = match stage {
            Stage::Staging { sent, total } => {
                format!("sending the SSH server, {}%", sent * 100 / total.max(1))
            }
            Stage::Arming => "arming it".to_owned(),
            Stage::Restarting => "the Hub restarts".to_owned(),
        };
        if last.as_ref() != Some(&words) {
            progress(words.clone());
            last = Some(words);
        }
    })
    .map_err(|e| match e {
        RootError::HarmonyNg => Stop::new(
            "This Hub runs Harmony-NG already",
            "There is nothing to install. Its web UI updates it.",
        ),
        RootError::Unknown => Stop::new(
            "The Hub's answer is not the stock firmware's",
            "Unplug it, plug it in again and start over.",
        ),
        RootError::Refused { .. } => Stop::new(
            "The Hub did not take the SSH server",
            format!(
                "{e}. Nothing was armed, so the Hub restarts as it was. Unplug it, plug it in \
                 again and try again."
            ),
        ),
        RootError::Usb(usb) => usb_stop(&usb),
    })?;

    progress("waiting for SSH, up to two minutes".to_owned());
    let wait = root::wait_for_ssh(&host).map_err(|e| {
        Stop::new(
            "This computer lost the Hub after its restart",
            format!("{e}. Check that this computer is still on the Hub's network."),
        )
    })?;
    match wait {
        SshWait::Up => Ok(Ran::done(format!("SSH open at {}", target.address))),
        SshWait::NeverWentDown => Err(Stop::new(
            "The Hub did not restart",
            format!(
                "Port 22 at {} stayed open. Unplug the Hub, plug it in again and try again.",
                target.address
            ),
        )),
        SshWait::NotUp => Err(Stop::new(
            "The Hub restarted, but SSH did not open",
            "Give it a minute more and press Try again. If it stays closed, the stock \
             firmware did not run the SSH server: unplug the Hub, plug it in again and try \
             again.",
        )),
    }
}

/// Read-only stock checkpoint. The caller supplies an in-memory receipt, never
/// an arbitrary file chosen from disk. The original resumed-recovery guard is
/// retained for Hubs which already switched systems.
fn verify_copy(target: &Target, receipt: &crate::stock_backup::Approval) -> Result<Ran, Stop> {
    receipt.verify_file(target)?;
    if target.resume {
        let setup = ssh_setup()?;
        let dir = target.backups(&setup.folder)?;
        if !has_backup(&dir, target.unit()?) {
            target.verify_usb(&status::over_usb().map_err(|e| usb_stop(&e))?)?;
        }
    }
    Ok(Ran::done("Settings archive and checksum verified"))
}

fn has_backup(dir: &Path, unit: UnitId) -> bool {
    std::fs::read_dir(dir).is_ok_and(|entries| {
        entries.filter_map(Result::ok).any(|e| {
            system::complete_backup(&e.path()) && UnitId::from_backup(&e.path()) == Some(unit)
        })
    })
}

/// The switch to the Linux 6.18 system, then the wait for its first boot.
fn switch_system(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let host = host(target)?;
    let setup = ssh_setup()?;
    let images = system::Files::in_folder(&setup.folder)
        .load()
        .map_err(|e| system_stop(&e))?;
    let backups = target.backups(&setup.folder)?;

    progress("connecting over SSH".to_owned());
    let mut session =
        ssh::Session::connect(&host, &setup.key, &setup.known_hosts).map_err(|e| ssh_stop(&e))?;
    target.verify_session(&mut session)?;
    let mut last = None;
    let mut words = |stage: system::Stage| {
        let words = match stage {
            system::Stage::Checking => "checking the Hub".to_owned(),
            system::Stage::BackingUp { part, .. } => format!("backing up its {part} partition"),
            system::Stage::MakingRoom => "making room".to_owned(),
            system::Stage::Sending { what, sent, total } => {
                format!("copying {what}, {}%", sent * 100 / total.max(1))
            }
            system::Stage::WritingKernel => "writing the kernel: keep the power on".to_owned(),
            system::Stage::Restarting => "the Hub restarts".to_owned(),
            system::Stage::WaitingForHub => "its first start, a few minutes".to_owned(),
        };
        if last.as_ref() != Some(&words) {
            progress(words.clone());
            last = Some(words);
        }
    };
    let switched = match system::switch_from_stock(&mut session, &images, &backups, &mut words) {
        // Try again after the switch: done already
        Err(SystemError::NotStock {
            mode: Mode::Current,
        }) => return Ok(Ran::done("on Linux 6.18 already")),
        other => other.map_err(|e| system_stop(&e))?,
    };
    drop(session);
    let (mut back, kernel) = system::wait_back(
        &mut || {
            ssh::Session::connect(&host, &setup.key, &setup.known_hosts)
                .map(|s| Box::new(s) as Box<dyn ssh::Remote>)
        },
        &mut std::thread::sleep,
        &mut words,
    )
    .map_err(|e| system_stop(&e))?;
    target.verify_session(back.as_mut())?;
    let done = system::finish(back.as_mut(), &images, switched, kernel, &mut words);
    Ok(Ran::done(format!(
        "Linux {}",
        done.kernel.split('-').next().unwrap_or(&done.kernel)
    )))
}

pub fn system_stop(error: &SystemError) -> Stop {
    match error {
        SystemError::Ssh(ssh) => ssh_stop(ssh),
        SystemError::Files { .. } | SystemError::BadFile { .. } | SystemError::Local { .. } => {
            Stop::new(
                "The new system's files are missing or damaged",
                format!(
                    "{error}. Download the Harmony-NG release again and start this app from its \
                     folder."
                ),
            )
        }
        SystemError::UnknownKernel(_) | SystemError::NotStock { .. } => Stop::new(
            "The Hub does not run the stock firmware",
            format!("{error}."),
        ),
        SystemError::UpdateRunning => Stop::new("The Hub is busy", format!("{error}.")),
        SystemError::NoPskey => Stop::new(
            "The Hub is missing its Bluetooth files",
            format!("{error}."),
        ),
        SystemError::Room(_) => Stop::new(
            "The Hub has no room for the new system",
            format!("{error}."),
        ),
        SystemError::Command { .. } | SystemError::NoPartition(_) | SystemError::Mismatch(_) => {
            Stop::new(
                "The switch did not finish",
                format!(
                    "{error}. The kernel was not written: the Hub still has its old system. Try \
                     again."
                ),
            )
        }
        SystemError::KernelNotWritten { .. } => {
            Stop::new("The new kernel was not written", format!("{error}."))
        }
        SystemError::KernelIncomplete { .. } => Stop {
            urgent: true,
            ..Stop::new(
                "Do not unplug the Hub",
                format!("{error}. In this app, press Try again now."),
            )
        },
        SystemError::NotBack | SystemError::BackWrong { .. } => Stop::new(
            "The Hub did not come back on its new system",
            format!("{error}."),
        ),
    }
}

/// Harmony-NG itself: the programs, the web UI, the icons, and its services started.
fn deploy_harmony(target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let host = host(target)?;
    let setup = ssh_setup()?;
    let payload = deploy::Payload::in_folder(&setup.folder);
    let request = deploy::Request {
        backups: Some(crate::maintain::writable_backups(&setup.folder)?),
        stock_setup: match target.old_setup {
            OldSetup::Keep => StockSetup::Keep,
            OldSetup::StartFresh => StockSetup::StartFresh,
        },
        // the switch wrote these images: nothing to compare
        kernel_check: false,
        known_hosts: Some(setup.known_hosts.clone()),
    };

    progress("connecting over SSH".to_owned());
    let mut session =
        ssh::Session::connect(&host, &setup.key, &setup.known_hosts).map_err(|e| ssh_stop(&e))?;
    target.verify_session(&mut session)?;
    let mut last = None;
    let mut words = |stage: deploy::Stage| {
        let words = match stage {
            deploy::Stage::Checking => "checking the Hub and the files".to_owned(),
            deploy::Stage::BackingUp { bytes } => {
                format!("backing up its setup, {:.1} MB", bytes as f64 / 1_000_000.0)
            }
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
    .map_err(|e| deploy_stop(&e))?;
    let version = done
        .version
        .as_ref()
        .map_or_else(|| "Harmony-NG".to_owned(), |v| format!("Harmony-NG {v}"));
    let mut ran = Ran::done(match &done.stock_setup {
        StockOutcome::LeftOut { .. } | StockOutcome::LeftOutBefore => {
            format!("{version}, started fresh")
        }
        StockOutcome::HasSetup => format!("{version}, with the Hub's setup"),
        StockOutcome::BroughtIn { .. } => format!("{version}, your setup brought in"),
        StockOutcome::NotBroughtIn { .. } => format!("{version}, your setup not brought in"),
        StockOutcome::None => version,
    });
    ran.setup = match &done.stock_setup {
        StockOutcome::BroughtIn {
            devices,
            imported_activities,
            warnings,
            ..
        } => Some(SetupDone::BroughtIn {
            devices: *devices,
            activities: *imported_activities,
            left_out: warnings.len(),
            list: request
                .backups
                .as_deref()
                .and_then(|dir| left_out_list(dir, &target.address, warnings)),
        }),
        StockOutcome::NotBroughtIn { reason, .. } => Some(SetupDone::NotBroughtIn {
            reason: reason.clone(),
        }),
        _ => None,
    };
    Ok(ran)
}

/// What the setup's import left out, in `backups/setup-import-<address>.txt` of the Harmony-NG
/// folder; `None` when nothing was left out or the file cannot be written.
fn left_out_list(dir: &Path, address: &str, warnings: &[String]) -> Option<PathBuf> {
    if warnings.is_empty() {
        return None;
    }
    let path = dir.join(format!("setup-import-{address}.txt"));
    let text = format!(
        "Not brought in as it was, from the Logitech setup of the Hub at {address}:\n{}\n",
        warnings.join("\n")
    );
    std::fs::create_dir_all(dir)
        .and_then(|()| std::fs::write(&path, text))
        .ok()
        .map(|()| path)
}

pub(crate) fn deploy_stop(error: &DeployError) -> Stop {
    let unchanged = " This deployment step made no changes.";
    match error {
        DeployError::Ssh(ssh) => ssh_stop(ssh),
        DeployError::NotAHub { .. } | DeployError::NotSwitched { .. } => {
            Stop::new("The Hub is not ready for Harmony-NG", format!("{error}."))
        }
        DeployError::Files { .. }
        | DeployError::NotForTheHub { .. }
        | DeployError::NoPlatform { .. }
        | DeployError::Local { .. } => Stop::new(
            "Harmony-NG's files are missing or damaged",
            format!(
                "{error}. Download the Harmony-NG release again and start this app from its \
                 folder.{}",
                if error.hub_changed() { "" } else { unchanged }
            ),
        ),
        DeployError::PlatformUnread => Stop::new("The Hub did not answer", format!("{error}.")),
        DeployError::PlatformDiffers { .. } | DeployError::SystemDiffers { .. } => Stop::new(
            "The Hub's system does not match this release",
            format!("{error}."),
        ),
        DeployError::Backup(_) => Stop::new(
            "The backup before the install failed",
            format!("{error}.{unchanged}"),
        ),
        DeployError::ServicesNotBack { .. } => {
            Stop::new("Harmony-NG did not start", format!("{error}."))
        }
        DeployError::NotAllDeployed { .. } => Stop::new(
            "Some files were not installed",
            format!("{error}. Try again."),
        ),
        DeployError::EndedEarly { .. } => Stop::new(
            "The install stopped part way",
            format!("{error}. Try again."),
        ),
    }
}

pub(crate) fn ssh_stop(error: &SshError) -> Stop {
    match error {
        SshError::Connect { .. } => Stop::new(
            "The Hub does not let this computer in",
            format!(
                "{error}. If the Hub just started, give it a minute. Check its network connection and existing owner access, then try again."
            ),
        ),
        SshError::HostKeyChanged { .. } => Stop::new(
            "The Hub is not the one this computer knows",
            format!("{error}."),
        ),
        SshError::NotAuthorized { .. } => Stop::new(
            "The Hub does not know this computer's key",
            format!(
                "{error}. Use the computer and owner key already authorized for this Hub."
            ),
        ),
        SshError::KnownHostsFile { .. } | SshError::Key { .. } | SshError::Local(_) => Stop::new(
            "This computer's SSH files cannot be used",
            format!("{error}."),
        ),
        SshError::Broken { .. } | SshError::Timeout { .. } => Stop::new(
            "The connection to the Hub broke off",
            format!(
                "{error}. Check that the Hub is plugged in and on the network, then try again."
            ),
        ),
    }
}

pub(crate) fn usb_stop(error: &UsbError) -> Stop {
    match error {
        UsbError::NotFound | UsbError::Gone => Stop::new(
            "No Hub detected over USB",
            "Check the USB data cable and port, then try again.",
        ),
        UsbError::Busy { .. } => Stop::new(
            "The Hub is in use by another program",
            "Close the Logitech Harmony software, or any other Harmony tool, and try again.",
        ),
        other => Stop::new(
            "The Hub did not answer as expected",
            format!("{other}. Unplug it, wait a few seconds, plug it in again and try again."),
        ),
    }
}

fn host(target: &Target) -> Result<Host, Stop> {
    host_at(&target.address)
}

pub(crate) fn host_at(address: &str) -> Result<Host, Stop> {
    Host::parse(address).map_err(|e| {
        Stop::new(
            "The Hub's address is not usable",
            format!("{e}. Go back to the Wi-Fi step and check that the Hub has an address."),
        )
    })
}

/// The install talks to the Hub over the network from here on: check that this computer
/// reaches it, and that it runs the stock firmware.
fn find_on_network(target: &Target) -> Result<Ran, Stop> {
    let host = host(target)?;
    let found = status::over_network(&host).map_err(|e| {
        // Try again mid-install: on its new system, before Harmony-NG, the Hub answers SSH only
        if target.resume
            && net::port_open(&host, root::SSH_PORT, Duration::from_secs(2)).unwrap_or(false)
        {
            return None;
        }
        Some(e)
    });
    let found = match found {
        Ok(found) => found,
        Err(None) => return Ok(Ran::done(format!("at {}, mid-install", target.address))),
        Err(Some(e)) => return Err(network_stop(target, &e)),
    };
    match found.system {
        System::Stock { .. } => Ok(Ran::done(format!("at {}", target.address))),
        // Try again after the deploy: Harmony-NG runs, and the install goes on to its end
        System::HarmonyNg if target.resume => Ok(Ran::done(format!(
            "at {}, Harmony-NG running",
            target.address
        ))),
        System::HarmonyNg => Err(Stop::new(
            "This Hub runs Harmony-NG already",
            "There is nothing to install. Its web UI updates it.",
        )),
        System::Unknown => Err(Stop::new(
            "The Hub's answer is not the stock firmware's",
            "Unplug it, plug it in again and start over.",
        )),
    }
}

fn network_stop(target: &Target, e: &net::NetError) -> Stop {
    Stop::new(
        format!("This computer cannot reach the Hub at {}", target.address),
        format!(
            "{e}. This computer and the Hub must be on the same network. Some routers keep \
             Wi-Fi devices apart (a guest network, or \"AP isolation\"): join this computer \
             to the Hub's network and try again."
        ),
    )
}

/// The end: Harmony-NG answers at the address, with its version and web UI.
fn check_installed(target: &Target) -> Result<Ran, Stop> {
    let mut ran = check_at(&target.address, true)?;
    // A protected or still-starting RF service must never fail a completed Hub install.
    if let Some(hub) = &mut ran.installed {
        hub.remote_notice = check_touchscreens(&target.address);
    }
    Ok(ran)
}

fn check_touchscreens(address: &str) -> Option<crate::remotes::FirmwareNotice> {
    let response = net::get(
        &Host::parse(address).ok()?,
        net::API_PORT,
        hng_core::hub::remotes::api::rf_status().path,
        Duration::from_secs(2),
    )
    .ok()?;
    touchscreen_notice(response.status, &response.body)
}

fn touchscreen_notice(status: u16, body: &[u8]) -> Option<crate::remotes::FirmwareNotice> {
    use hng_core::hub::remotes::{api, Remotes};
    let status = api::read(status, body).ok()?;
    let mut list = Remotes::default();
    list.apply_rf_status(&status);
    crate::remotes::firmware_notice(&list)
}

/// Harmony-NG answers at `address`: its version and web UI.
pub(crate) fn check_at(address: &str, deployed: bool) -> Result<Ran, Stop> {
    let found = status::over_network(&host_at(address)?).map_err(|e| {
        Stop::new(
            "Harmony-NG does not answer yet",
            format!("{e}. Give the Hub a minute after its restart, then try again."),
        )
    })?;
    if found.system != System::HarmonyNg {
        return Err(Stop::new(
            "The Hub still runs the stock firmware",
            "The install did not take. Try again; the backup on this computer is kept.",
        ));
    }
    if deployed {
        let folder =
            backup::harmony_folder().ok_or_else(|| files_stop("Release folder not found"))?;
        let expected = deploy::Payload::in_folder(&folder)
            .version()
            .ok_or_else(|| files_stop("The release has no version"))?;
        verify_version(found.version.as_deref(), &expected)?;
    }
    Ok(Ran {
        summary: found
            .version
            .as_ref()
            .map_or_else(|| "answers".to_owned(), |v| format!("version {v}")),
        installed: Some(Installed {
            address: address.to_owned(),
            version: found.version,
            web_ui: found.web_ui,
            remote_notice: None,
        }),
        setup: None,
    })
}

fn verify_version(actual: Option<&str>, expected: &str) -> Result<(), Stop> {
    if actual.map(|v| v.strip_prefix('v').unwrap_or(v)) != Some(expected) {
        return Err(Stop::new(
            "The new Hub version could not be confirmed",
            format!(
                "Setup expected {expected}. The Hub reported {}. Wait a minute and check again.",
                actual.unwrap_or("no version")
            ),
        ));
    }
    Ok(())
}

pub(crate) fn preview_version() -> &'static str {
    include_str!("../assets/hub-version.txt").trim()
}

fn simulated(phase: Phase, target: &Target, progress: &mut dyn FnMut(String)) -> Result<Ran, Stop> {
    let (seconds, summary) = match phase {
        Phase::Network => (2, format!("at {}", target.address)),
        Phase::Key if cfg!(feature = "owner-setup") => (1, "existing key found".to_owned()),
        Phase::Root if cfg!(feature = "owner-setup") => (1, "owner access verified".to_owned()),
        Phase::Key => (1, "made".to_owned()),
        Phase::Root => (5, "SSH open".to_owned()),
        Phase::Backup => (4, "2.1 MB saved".to_owned()),
        Phase::System => (2, "Linux 6.18.65".to_owned()),
        Phase::Deploy => (
            5,
            match target.old_setup {
                OldSetup::Keep => {
                    format!("Harmony-NG {}, your setup brought in", preview_version())
                }
                OldSetup::StartFresh => format!("Harmony-NG {}, started fresh", preview_version()),
            },
        ),
        Phase::Check => (2, format!("version {}", preview_version())),
        other => return Err(not_an_install_phase(other)),
    };
    if phase == Phase::Root && !cfg!(feature = "owner-setup") {
        for percent in (0..=100).step_by(25) {
            progress(format!("sending the SSH server, {percent}%"));
            std::thread::sleep(Duration::from_millis(500));
        }
        progress("waiting for SSH, up to two minutes".to_owned());
    }
    if phase == Phase::Deploy {
        for words in [
            "backing up its setup, 0.4 MB",
            "stopping its services",
            "copying hub_daemon",
            "copying index.html.gz",
            "starting Harmony-NG",
        ] {
            progress(words.to_owned());
            std::thread::sleep(Duration::from_millis(1000));
        }
    }
    if phase == Phase::System {
        for words in [
            "backing up its kernel partition",
            "copying the root file system image, 60%",
            "writing the kernel: keep the power on",
            "its first start, a few minutes",
        ] {
            progress(words.to_owned());
            std::thread::sleep(Duration::from_millis(1500));
        }
    }
    std::thread::sleep(Duration::from_secs(seconds));
    let installed = (phase == Phase::Check)
        .then(|| check_simulated(&target.address).installed)
        .flatten();
    let setup = (phase == Phase::Deploy && target.old_setup == OldSetup::Keep).then(|| {
        SetupDone::BroughtIn {
            devices: 4,
            activities: 3,
            left_out: 2,
            list: Some(
                PathBuf::from("backups").join(format!("setup-import-{}.txt", target.address)),
            ),
        }
    });
    Ok(Ran {
        summary,
        installed,
        setup,
    })
}

/// The simulated Hub's answer to the check at the end.
pub(crate) fn check_simulated(address: &str) -> Ran {
    let version = preview_version();
    Ran {
        summary: format!("version {version}"),
        installed: Some(Installed {
            address: address.to_owned(),
            version: Some(version.to_owned()),
            web_ui: Some(format!("http://{address}:8089/")),
            remote_notice: None,
        }),
        setup: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn remote_check_accepts_only_a_readable_active_rf_slot() {
        let body = br#"{"slots":[{"slot":1,"active":true,"model":"ultimate_home"}]}"#;
        assert!(touchscreen_notice(200, body)
            .unwrap()
            .title
            .contains("Ultimate Home"));
        assert!(touchscreen_notice(401, body).is_none());
        assert!(touchscreen_notice(503, b"").is_none());
        assert!(touchscreen_notice(200, b"invalid").is_none());
        assert!(touchscreen_notice(200, br#"{"slots":[]}"#).is_none());
    }

    #[cfg(feature = "owner-setup")]
    #[test]
    fn missing_owner_key_stops_without_creating_files() {
        let dir = std::env::temp_dir().join(format!("hng-owner-empty-{}", std::process::id()));
        std::fs::create_dir(&dir).unwrap();
        let result = require_owner_key(&dir);
        assert!(std::fs::read_dir(&dir).unwrap().next().is_none());
        std::fs::remove_dir(&dir).unwrap();
        assert!(matches!(result, Err(stop) if stop.detail.contains("already accept")));
        assert_eq!(Phase::Key.title(), "Check this PC’s owner key");
        assert_eq!(Phase::Root.title(), "Verify access to the selected Hub");
    }

    #[test]
    fn check_requires_the_deployed_fork_version() {
        let version = preview_version();
        assert!(verify_version(Some(version), version).is_ok());
        assert!(verify_version(Some(&format!("v{version}")), version).is_ok());
        assert!(verify_version(Some("4.0.0"), version).is_err());
        assert!(verify_version(Some("4.0.1"), version).is_err());
        assert!(verify_version(None, version).is_err());
    }

    #[test]
    fn what_was_left_out_is_listed_beside_the_backups() {
        let folder = std::env::temp_dir().join(format!("hng-setup-{}", std::process::id()));
        assert_eq!(
            left_out_list(&folder.join(backup::BACKUP_DIR), "192.168.1.50", &[]),
            None
        );
        let list = left_out_list(
            &folder.join(backup::BACKUP_DIR),
            "192.168.1.50",
            &["one".into(), "two".into()],
        )
        .unwrap();
        let text = std::fs::read_to_string(&list).unwrap();
        let _ = std::fs::remove_dir_all(&folder);
        assert!(list.ends_with("backups/setup-import-192.168.1.50.txt"));
        assert!(text.ends_with("one\ntwo\n"), "{text}");
    }

    #[test]
    fn a_backup_from_before_the_switch_is_found() {
        let dir = std::env::temp_dir().join(format!("hng-has-backup-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let unit = UnitId::from_serial("12345678901234-123456").unwrap();
        std::fs::write(dir.join(backup::LATEST), b"unrelated").unwrap();
        assert!(!has_backup(&dir, unit));
        let parts = dir.join("10.0.0.9-20261211-090000");
        std::fs::create_dir_all(&parts).unwrap();
        for p in system::BACKUP_PARTS {
            std::fs::write(parts.join(format!("{p}.bin")), b"x").unwrap();
        }
        assert!(!has_backup(&dir, unit));
        let mut record = vec![0; 0x9000];
        record.extend_from_slice(b"harmony!\0\0\0\x06unitid\0\0\0\x1512345678901234-123456");
        std::fs::write(parts.join("mfg.bin"), record).unwrap();
        assert!(has_backup(&dir, unit));
        let matches = hng_core::hub::rollback::unit_backups(&dir, unit);
        assert_eq!(matches.len(), 1);
        assert_eq!(matches[0].dir, parts);
        assert!(!has_backup(
            &dir,
            UnitId::from_serial("12345678901234-123457").unwrap()
        ));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_reused_address_or_changed_address_is_not_the_selected_usb_hub() {
        let mut hub = crate::detect::simulated_hub(Some("Home".into()));
        let target = Target {
            unit: UnitId::from_serial("12345678901234-123456"),
            address: "192.168.1.50".into(),
            old_setup: OldSetup::Keep,
            resume: false,
        };
        assert!(target.verify_usb(&hub).is_err());
        hub.unit = UnitId::from_serial("12345678901234-123457");
        assert!(target.verify_usb(&hub).is_err());
        hub.unit = target.unit;
        target.verify_usb(&hub).unwrap();
        hub.wifi.as_mut().unwrap().address = Some("192.168.1.51".into());
        assert!(target.verify_usb(&hub).is_err());
    }

    #[test]
    fn ssh_alone_cannot_identify_a_hub_even_on_retry() {
        struct Answer(Vec<u8>);
        impl ssh::Remote for Answer {
            fn exec(
                &mut self,
                _: &str,
                input: &[u8],
                _: Duration,
            ) -> Result<ssh::Output, SshError> {
                assert!(input.is_empty());
                Ok(ssh::Output {
                    status: Some(0),
                    stdout: self.0.clone(),
                    ..Default::default()
                })
            }
            fn exec_to(
                &mut self,
                _: &str,
                _: &mut dyn std::io::Write,
                _: Duration,
                _: &mut dyn FnMut(u64),
            ) -> Result<(Option<u32>, Vec<u8>), SshError> {
                unreachable!()
            }
            fn host(&self) -> &str {
                "192.168.1.50"
            }
        }
        let mut session = Answer(Vec::new());
        let target = Target {
            unit: UnitId::from_serial("12345678901234-123456"),
            address: "192.168.1.50".into(),
            old_setup: OldSetup::Keep,
            resume: true,
        };
        assert!(target.verify_session(&mut session).is_err());
        session.0 = b"harmony!\0\0\0\x06unitid\0\0\0\x1512345678901234-123457".to_vec();
        assert!(target.verify_session(&mut session).is_err());
        *session.0.last_mut().unwrap() = b'6';
        target.verify_session(&mut session).unwrap();
    }

    #[test]
    fn incomplete_release_stops_before_the_hub_is_opened() {
        let dir = std::env::temp_dir().join(format!("hng-files-{}", std::process::id()));
        let write = |name: &str, data: &[u8]| {
            let path = dir.join(name);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(path, data).unwrap();
        };
        let mut elf = [0; 52];
        elf[..6].copy_from_slice(b"\x7fELF\x01\x02");
        elf[19] = 8;
        write(
            "kernel6/harmony-hub-flash.uImage",
            &[0x27, 0x05, 0x19, 0x56],
        );
        write("kernel6/harmony-hub-rootfs.sqfs", b"hsqs");
        write("kernel6/static/hub_util", &elf);
        for file in system::RESCUE_SCRIPTS {
            write(&format!("kernel6/{file}"), b"#!/bin/sh");
        }
        write("VERSION", b"4.0.0");
        write("www/index.html", b"<html>");
        write("scripts/init.sh", b"#!/bin/sh");
        write("scripts/rcS.local", b"#!/bin/sh");
        for name in deploy::REQUIRED_PROGRAMS {
            write(&format!("bin/{name}"), &elf);
        }
        assert!(validate_files(&dir).is_err());
        write("tools/bin/busybox", &elf);
        assert!(validate_files(&dir).is_err()); // no marker, unknown bundle
        write("bin/platform", b"v4");
        validate_files(&dir).unwrap();
        write("bin/hub_daemon", b"corrupt");
        assert!(validate_files(&dir).is_err());
        write("bin/hub_daemon", &elf);
        write("tools/bin/busybox", b"corrupt");
        assert!(validate_files(&dir).is_err());
        write("tools/bin/busybox", &elf);
        std::fs::remove_file(dir.join("kernel6/harmony-hub-rootfs.sqfs")).unwrap();
        assert!(validate_files(&dir).is_err());
        assert!(check_backup_dir(&dir.join("VERSION")).is_err());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    #[ignore = "Opt-in USB and network status check with an unpacked release, no install"]
    fn check_selected_stock_hub_without_installing() {
        let address = std::env::var("HNG_TEST_ADDRESS").unwrap();
        let hub = status::over_usb().unwrap();
        let target = Target {
            unit: hub.unit,
            address,
            old_setup: OldSetup::Keep,
            resume: false,
        };
        target.verify_usb(&hub).unwrap();
        preflight(&target).unwrap();
        let host = host(&target).unwrap();
        if net::port_open(&host, root::SSH_PORT, Duration::from_secs(2)).unwrap() {
            let setup = ssh_setup().unwrap();
            let mut session = ssh::Session::connect(&host, &setup.key, &setup.known_hosts).unwrap();
            target.verify_session(&mut session).unwrap();
            eprintln!("Existing SSH session matches the selected USB Hub");
        }
        let folder = backup::harmony_folder().unwrap();
        let payload = deploy::Payload::in_folder(&folder);
        let matches = hng_core::hub::rollback::unit_backups(
            &folder.join(backup::BACKUP_DIR),
            target.unit().unwrap(),
        );
        for entry in &matches {
            hng_core::hub::rollback::RollbackRequest::new(&entry.dir, &folder, false)
                .load()
                .expect("Saved partitions must pass the offline rollback checks");
        }
        eprintln!(
            "Release {:?}, platform {}, {} verified partition backups",
            payload.version(),
            payload.platform(),
            matches.len()
        );
        eprintln!("{}", find_on_network(&target).unwrap().summary);
    }
}
