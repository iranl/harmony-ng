//! Repairs a Hub in USB recovery: U-Boot-NG in fastboot, on USB (Hub) or on the network (Hub Pro
//! 2400). It writes the kernel and the root file system of the release's Linux 6.18 system
//! (`kernel6/` of the bundle) and starts the Hub. The Hub's settings in its data partition stay.
//! A screen remote in USB recovery (its U-Boot-NG answers the product `harmony-remote`) gets the
//! kernel of the remote bundle's `kernel6/` in its UBI volume `linux`: its root file system and
//! settings are on its data volume, which the repair leaves alone.
//!
//! It speaks the same events as `install_hub.py` ([`crate::contract`]), so the window shows it with
//! its usual screens: `detect` finds the Hub, `kernel6` writes, `verify` starts it and waits for its
//! system. The fastboot client is hng-core's ([`hng_core::fastboot`]).

use std::net::{SocketAddr, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use hng_core::fastboot::{udp, usb, Client, FastbootError, Transport};

use crate::contract::{
    Event, HubAddress, LogEvent, LogLevel, LogSource, RemoteAddress, Reply, ReplyError,
    ResultError, ResultEvent, ResultStatus, StepEvent, StepId, StepStatus,
};
use crate::recovery_texts::{self as texts, Text};
use crate::runner::{Installer, Output, Run, Sink};
use crate::session::Session;

/// The kernel image in the release's `kernel6/`: the `kernel` partition of U-Boot-NG.
pub const KERNEL_IMAGE: &str = "harmony-hub-flash.uImage";
/// The root file system: the `root` partition.
pub const ROOT_IMAGE: &str = "harmony-hub-rootfs.sqfs";
/// U-Boot-NG's partitions (`fastboot_raw_partition_*` of build/uboot_ng).
const KERNEL_SIZE: usize = 0x1e_0000;
const ROOT_SIZE: usize = 0x3a_0000;
/// The Hub's SSH port, which answers once a Hub Pro 2400 on the network runs its system.
const SSH_PORT: u16 = 22;
/// The kernel of a screen remote in the remote bundle's `kernel6/`: its UBI volume `linux`.
pub const REMOTE_KERNEL_IMAGE: &str = "harmony-remote.uImage";
/// The volume `linux` (build/kernel6_remote/layout.sh: 24 LEBs of 126976 bytes).
const REMOTE_KERNEL_SIZE: usize = 24 * 126_976;
/// What the U-Boot-NG of a screen remote answers to `getvar product` (its CONFIG_SYS_BOARD).
pub const REMOTE_PRODUCT: &str = "harmony-remote";
/// A remote on USB always answers at this address.
const REMOTE_ADDRESS: &str = "192.168.2.1";

/// What is in USB recovery: a Hub (or Hub Pro 2400), or a screen remote.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Device {
    Hub,
    Remote,
}

/// How long each part waits.
#[derive(Debug, Clone, Copy)]
pub struct Timing {
    /// For a Hub in USB recovery to show up.
    pub find: Duration,
    /// Between two looks.
    pub poll: Duration,
    /// For the Hub to start its system after the restart.
    pub start: Duration,
}

impl Timing {
    pub const REAL: Timing = Timing {
        find: Duration::from_secs(180),
        poll: Duration::from_secs(1),
        start: Duration::from_secs(180),
    };
}

/// U-Boot-NG on a Hub: its version (`version-bootloader`) and the size of its `kernel` partition
/// (`partition-size:kernel`, hex).
fn hub_bootloader(version: &str, kernel_size: Option<&str>) -> bool {
    version.starts_with("U-Boot")
        && kernel_size
            .and_then(|s| usize::from_str_radix(s.trim().trim_start_matches("0x"), 16).ok())
            == Some(KERNEL_SIZE)
}

/// A Hub in USB recovery that was found.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Found {
    Usb { location: String },
    Udp { peer: SocketAddr },
}

/// Where the Hubs in recovery are, and whether a started Hub runs its system: the USB and the
/// network, or a test's fake.
pub trait Hardware: Send + Sync {
    /// The Hubs in USB recovery now.
    fn look(&self) -> Result<Vec<Found>, FastbootError>;
    /// A fastboot session with `found`.
    fn open(&self, found: &Found) -> Result<Box<dyn Transport + Send>, FastbootError>;
    /// Whether `found`, a `device`, started, runs its system.
    fn started(&self, found: &Found, device: Device) -> bool;
}

/// The USB, then a broadcast query on the local network.
pub struct RealHardware;

impl Hardware for RealHardware {
    fn look(&self) -> Result<Vec<Found>, FastbootError> {
        let mut found: Vec<Found> = usb::list()?
            .into_iter()
            .map(|device| Found::Usb {
                location: device.location,
            })
            .collect();
        if found.is_empty() {
            found.extend(
                udp::discover(&[udp::broadcast()], Duration::from_secs(1))?
                    .into_iter()
                    .map(|peer| Found::Udp { peer }),
            );
        }
        Ok(found)
    }

    fn open(&self, found: &Found) -> Result<Box<dyn Transport + Send>, FastbootError> {
        Ok(match found {
            Found::Usb { .. } => Box::new(usb::Usb::open()?),
            Found::Udp { peer } => Box::new(udp::Udp::connect(*peer)?),
        })
    }

    fn started(&self, found: &Found, device: Device) -> bool {
        match found {
            Found::Usb { location } => match device {
                Device::Hub => usb::hub_system_at(location),
                Device::Remote => usb::remote_system_at(location),
            },
            Found::Udp { peer } => TcpStream::connect_timeout(
                &SocketAddr::new(peer.ip(), SSH_PORT),
                Duration::from_secs(2),
            )
            .is_ok(),
        }
    }
}

/// The folder of the Linux 6.18 images for the install_hub.py `script`: `kernel6/` of a release
/// bundle, or the build output of a checkout.
pub fn images_beside(script: &Path) -> PathBuf {
    let root = crate::locate::bundle_root(script).unwrap_or(Path::new("."));
    let bundle = root.join("kernel6");
    if bundle.join(KERNEL_IMAGE).is_file() {
        return bundle;
    }
    let checkout = root.join("build").join("output").join("kernel6");
    if checkout.join(KERNEL_IMAGE).is_file() {
        return checkout;
    }
    bundle
}

/// The folder of a screen remote's Linux 6.18 kernel for the install_hub.py `script`: `kernel6/`
/// of the remote bundle in `remote/` of the installer bundle, of a remote bundle itself, or the
/// build output of a checkout.
pub fn remote_images_beside(script: &Path) -> PathBuf {
    let root = crate::locate::bundle_root(script).unwrap_or(Path::new("."));
    let candidates = [
        root.join("remote").join("kernel6"),
        root.join("kernel6"),
        root.join("build").join("output").join("kernel6_remote"),
    ];
    candidates
        .iter()
        .find(|folder| folder.join(REMOTE_KERNEL_IMAGE).is_file())
        .unwrap_or(&candidates[0])
        .clone()
}

const UIMAGE_MAGIC: [u8; 4] = [0x27, 0x05, 0x19, 0x56];

/// The file `name` of `folder`, checked: it starts with `magic` and fits `size` bytes.
fn read_image(folder: &Path, name: &str, size: usize, magic: &[u8]) -> Result<Vec<u8>, String> {
    let path = folder.join(name);
    let data = std::fs::read(&path).map_err(|e| format!("{}: {e}", path.display()))?;
    if !data.starts_with(magic) {
        return Err(format!("{} is not the expected image", path.display()));
    }
    if data.len() > size {
        return Err(format!(
            "{} is {} bytes, its partition holds {size}",
            path.display(),
            data.len()
        ));
    }
    Ok(data)
}

/// The kernel and the root file system, checked: a uImage and a squashfs that fit their partitions.
fn read_images(folder: &Path) -> Result<(Vec<u8>, Vec<u8>), String> {
    Ok((
        read_image(folder, KERNEL_IMAGE, KERNEL_SIZE, &UIMAGE_MAGIC)?,
        read_image(folder, ROOT_IMAGE, ROOT_SIZE, b"hsqs")?,
    ))
}

/// Repairs the Hub in USB recovery with the images in `images`, or a screen remote with the kernel
/// in `remote_images`.
pub struct RecoveryInstaller {
    images: PathBuf,
    remote_images: Option<PathBuf>,
    hardware: Arc<dyn Hardware>,
    timing: Timing,
}

impl RecoveryInstaller {
    pub fn new(images: PathBuf, hardware: Arc<dyn Hardware>, timing: Timing) -> Self {
        Self {
            images,
            remote_images: None,
            hardware,
            timing,
        }
    }

    /// Also repairs a screen remote, with the kernel in `folder`.
    pub fn with_remote_images(mut self, folder: PathBuf) -> Self {
        self.remote_images = Some(folder);
        self
    }
}

struct Shared {
    session: Mutex<Session>,
    running: AtomicBool,
    cancel: AtomicBool,
    thread: Mutex<Option<JoinHandle<()>>>,
}

struct RecoveryRun(Arc<Shared>);

impl Installer for RecoveryInstaller {
    fn start(&self, sink: Sink) -> std::io::Result<Box<dyn Run>> {
        let shared = Arc::new(Shared {
            session: Mutex::new(Session::default()),
            running: AtomicBool::new(true),
            cancel: AtomicBool::new(false),
            thread: Mutex::new(None),
        });
        let mut repair = Repair {
            shared: Arc::clone(&shared),
            sink,
            images: self.images.clone(),
            remote_images: self.remote_images.clone(),
            hardware: Arc::clone(&self.hardware),
            timing: self.timing,
        };
        let handle = thread::Builder::new()
            .name("recovery".into())
            .spawn(move || {
                let output = match repair.run() {
                    Ok(result) => Output::Event {
                        event: repair.record(Event::Result(result)),
                    },
                    Err(Stop) => Output::Stopped,
                };
                (repair.sink)(output);
                repair.shared.running.store(false, Ordering::SeqCst);
            })?;
        *lock(&shared.thread) = Some(handle);
        Ok(Box::new(RecoveryRun(shared)))
    }
}

impl Run for RecoveryRun {
    fn answer(&self, reply: &Reply) -> Result<(), ReplyError> {
        // the repair asks nothing
        Err(ReplyError::NoSuchPrompt(reply.id().into()))
    }

    fn cancel(&self) {
        self.0.cancel.store(true, Ordering::SeqCst);
    }

    fn skip_backup(&self) -> std::io::Result<()> {
        // the repair makes no backup
        Ok(())
    }

    fn shutdown(&self) {
        self.cancel();
        let handle = lock(&self.0.thread).take();
        if let Some(handle) = handle {
            let _ = handle.join();
        }
    }

    fn is_running(&self) -> bool {
        self.0.running.load(Ordering::SeqCst)
    }

    fn log(&self) -> Vec<String> {
        lock(&self.0.session).log()
    }
}

fn lock<T>(mutex: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|e| e.into_inner())
}

/// The user stopped the repair at a point where that is safe.
struct Stop;

struct Repair {
    shared: Arc<Shared>,
    sink: Sink,
    images: PathBuf,
    remote_images: Option<PathBuf>,
    hardware: Arc<dyn Hardware>,
    timing: Timing,
}

type Step = Result<ResultEvent, Stop>;

impl Repair {
    fn run(&mut self) -> Step {
        // the images first: nothing is looked for with a release that can repair neither a Hub
        // nor a remote
        let hub_images = read_images(&self.images);
        let remote_kernel = self.remote_images.as_deref().map(|folder| {
            read_image(
                folder,
                REMOTE_KERNEL_IMAGE,
                REMOTE_KERNEL_SIZE,
                &UIMAGE_MAGIC,
            )
        });
        if let (Err(detail), None | Some(Err(_))) = (&hub_images, &remote_kernel) {
            let detail = detail.clone();
            return Ok(self.fail(StepId::Detect, "recovery_images", texts::images(&detail)));
        }

        // detect
        self.step(StepId::Detect, StepStatus::Start, texts::searching());
        let started = Instant::now();
        let mut last_error: Option<String> = None;
        let found = loop {
            if self.cancelled() {
                return Err(Stop);
            }
            match self.hardware.look() {
                Ok(found) if found.len() == 1 => {
                    break found.into_iter().next().unwrap_or_else(|| unreachable!())
                }
                Ok(found) if found.len() > 1 => {
                    return Ok(self.fail(
                        StepId::Detect,
                        "recovery_several",
                        texts::several(found.len()),
                    ));
                }
                Ok(_) => {}
                Err(error) => {
                    // once per kind of failure: the look repeats every second
                    let text = format!("looking for the Hub: {error}");
                    if last_error.as_deref() != Some(text.as_str()) {
                        self.log(LogLevel::Warn, &text);
                        last_error = Some(text);
                    }
                }
            }
            let elapsed = started.elapsed();
            if elapsed >= self.timing.find {
                return Ok(self.fail(
                    StepId::Detect,
                    "recovery_not_found",
                    texts::not_found(self.timing.find.as_secs()),
                ));
            }
            self.wait_progress(
                StepId::Detect,
                texts::searching(),
                elapsed,
                self.timing.find,
            );
            thread::sleep(self.timing.poll);
        };
        let mut fb = match self.hardware.open(&found) {
            Ok(transport) => Client::new(transport),
            Err(error @ (FastbootError::PermissionDenied(_) | FastbootError::Busy(_))) => {
                return Ok(self.fail(
                    StepId::Detect,
                    "recovery_usb_access",
                    texts::usb_access(&error.to_string()),
                ));
            }
            Err(error) => {
                return Ok(self.fail(
                    StepId::Detect,
                    "recovery_device",
                    texts::device(&error.to_string()),
                ))
            }
        };
        let version = match fb.getvar("version-bootloader") {
            Ok(version) => version,
            Err(error) => {
                return Ok(self.fail(
                    StepId::Detect,
                    "recovery_device",
                    texts::device(&error.to_string()),
                ))
            }
        };
        // a screen remote answers its own product; a Hub its own, or nothing (older U-Boot-NG)
        let product = fb.getvar("product").unwrap_or_default();
        let device = if product == REMOTE_PRODUCT {
            Device::Remote
        } else {
            Device::Hub
        };
        // Google's fastboot id (18d1:4ee0) is also a phone's bootloader's, and anything may answer
        // over UDP: only U-Boot-NG is written to, a Hub with its kernel partition
        let ours = match device {
            Device::Remote => version.starts_with("U-Boot"),
            Device::Hub => {
                hub_bootloader(&version, fb.getvar("partition-size:kernel").ok().as_deref())
            }
        };
        if !ours {
            self.log(
                LogLevel::Error,
                &format!("not a {device:?} in USB recovery: version-bootloader {version:?}"),
            );
            return Ok(self.fail(StepId::Detect, "recovery_not_hub", texts::not_hub(&version)));
        }
        let address = match &found {
            Found::Usb { location } => {
                self.log(
                    LogLevel::Info,
                    &format!("U-Boot-NG on USB ({location}): {version}, product \"{product}\""),
                );
                let text = match device {
                    Device::Hub => texts::found_usb(&version),
                    Device::Remote => texts::found_remote(&version),
                };
                self.step(StepId::Detect, StepStatus::Done, text);
                None
            }
            Found::Udp { peer } => {
                self.log(LogLevel::Info, &format!("U-Boot-NG at {peer}: {version}"));
                self.step(
                    StepId::Detect,
                    StepStatus::Done,
                    texts::found_udp(&peer.ip().to_string(), &version),
                );
                Some(peer.ip().to_string())
            }
        };
        if self.cancelled() {
            return Err(Stop);
        }

        // what this device takes, from the images read above
        let parts: Vec<(&str, Vec<u8>, Text)> = match (device, hub_images, remote_kernel) {
            (Device::Hub, Ok((kernel, root)), _) => vec![
                ("kernel", kernel, texts::writing_kernel()),
                ("root", root, texts::writing_root()),
            ],
            (Device::Remote, _, Some(Ok(kernel))) => {
                vec![("linux", kernel, texts::writing_remote_kernel())]
            }
            (Device::Hub, Err(detail), _) | (Device::Remote, _, Some(Err(detail))) => {
                return Ok(self.fail(StepId::Detect, "recovery_images", texts::images(&detail)));
            }
            (Device::Remote, _, None) => {
                let detail = format!("no {REMOTE_KERNEL_IMAGE} for a screen remote");
                return Ok(self.fail(StepId::Detect, "recovery_images", texts::images(&detail)));
            }
        };

        // kernel6: never cut once started
        self.step(StepId::Kernel6, StepStatus::Start, texts::writing());
        let total: u64 = parts.iter().map(|(_, image, _)| image.len() as u64).sum();
        let mut before = 0u64;
        for (part, image, text) in &parts {
            let mut last = None;
            let result = {
                let shared = Arc::clone(&self.shared);
                let sink = &mut self.sink;
                fb.flash(part, image, &mut |done, _| {
                    let done = before + done;
                    // a progress event per 64 KB, enough for the bar and the estimate
                    if last.is_some_and(|l: u64| {
                        done < l + 0x1_0000 && done != before + image.len() as u64
                    }) {
                        return;
                    }
                    last = Some(done);
                    let event = Event::Step(StepEvent {
                        done_bytes: Some(done),
                        total_bytes: Some(total),
                        uncut: true,
                        ..step_event(StepId::Kernel6, StepStatus::Progress, text.clone())
                    });
                    lock(&shared.session).record_event(&event);
                    sink(Output::Event { event });
                })
            };
            if let Err(error) = result {
                let detail = error.to_string();
                self.log(LogLevel::Error, &format!("flash:{part}: {detail}"));
                return Ok(self.fail(
                    StepId::Kernel6,
                    "recovery_write",
                    texts::write_failed(part, &detail),
                ));
            }
            self.log(
                LogLevel::Info,
                &format!("flash:{part}: {} bytes written", image.len()),
            );
            before += image.len() as u64;
        }
        let written = match device {
            Device::Hub => texts::written(),
            Device::Remote => texts::remote_written(),
        };
        self.step(StepId::Kernel6, StepStatus::Done, written);
        if self.cancelled() {
            return Err(Stop);
        }

        // verify
        let starting = match device {
            Device::Hub => texts::starting(),
            Device::Remote => texts::remote_starting(),
        };
        self.step(StepId::Verify, StepStatus::Start, starting.clone());
        // a restart, not continue: the boot decides again (fastboot after "the kernel did not
        // boot", or a remote's "no kernel in linux", would end at U-Boot's prompt; a Hub's stock
        // system's entry left no mtdparts)
        let left = fb.reboot();
        if let Err(error) = left {
            // the Hub can leave before its answer comes: it starts all the same
            self.log(LogLevel::Debug, &format!("reboot: {error}"));
        }
        drop(fb);
        let started = Instant::now();
        loop {
            if self.hardware.started(&found, device) {
                break;
            }
            let elapsed = started.elapsed();
            if elapsed >= self.timing.start {
                let limit = self.timing.start.as_secs();
                return Ok(match device {
                    Device::Hub => {
                        self.fail(StepId::Verify, "recovery_no_start", texts::no_start(limit))
                    }
                    Device::Remote => self.fail(
                        StepId::Verify,
                        "recovery_remote_no_start",
                        texts::remote_no_start(limit),
                    ),
                });
            }
            if self.cancelled() {
                return Err(Stop);
            }
            self.wait_progress(StepId::Verify, starting.clone(), elapsed, self.timing.start);
            thread::sleep(self.timing.poll);
        }
        let started = match device {
            Device::Hub => texts::started(),
            Device::Remote => texts::remote_started(),
        };
        self.step(StepId::Verify, StepStatus::Done, started);
        Ok(ResultEvent {
            status: ResultStatus::Ok,
            hub: address.map(|address| HubAddress {
                address,
                web_ui: None,
            }),
            // the done screen names the remote: its system answers at its usual address
            remote: (device == Device::Remote).then(|| RemoteAddress {
                address: REMOTE_ADDRESS.to_owned(),
                version: None,
                paired: false,
            }),
            backup: None,
            rollback: None,
            speed: None,
            diagnosed: false,
            error: None,
        })
    }

    fn cancelled(&self) -> bool {
        self.shared.cancel.load(Ordering::SeqCst)
    }

    fn record(&self, event: Event) -> Event {
        lock(&self.shared.session).record_event(&event);
        event
    }

    fn send(&mut self, event: Event) {
        let event = self.record(event);
        (self.sink)(Output::Event { event });
    }

    fn step(&mut self, id: StepId, status: StepStatus, text: Text) {
        self.send(Event::Step(step_event(id, status, text)));
    }

    fn wait_progress(&mut self, id: StepId, text: Text, elapsed: Duration, limit: Duration) {
        self.send(Event::Step(StepEvent {
            elapsed_s: Some(elapsed.as_secs()),
            limit_s: Some(limit.as_secs().max(1)),
            ..step_event(id, StepStatus::Progress, text)
        }));
    }

    fn log(&mut self, level: LogLevel, message: &str) {
        self.send(Event::Log(LogEvent {
            level,
            source: Some(LogSource::Tool),
            message: message.to_owned(),
        }));
    }

    /// Ends the step `id` as failed and returns the failed result.
    fn fail(&mut self, id: StepId, code: &str, (message, hint): (Text, Text)) -> ResultEvent {
        self.step(id, StepStatus::Failed, message.clone());
        ResultEvent {
            status: ResultStatus::Failed,
            hub: None,
            remote: None,
            backup: None,
            rollback: None,
            speed: None,
            diagnosed: false,
            error: Some(Box::new(ResultError {
                step: id,
                code: code.to_owned(),
                message: message.message,
                hint: Some(hint.message),
                key: Some(message.key),
                params: Some(message.params),
                hint_key: Some(hint.key),
                hint_params: Some(hint.params),
            })),
        }
    }
}

fn step_event(id: StepId, status: StepStatus, text: Text) -> StepEvent {
    StepEvent {
        id,
        status,
        message: text.message,
        key: Some(text.key),
        params: (!text.params.is_empty()).then_some(text.params),
        percent: None,
        done_bytes: None,
        total_bytes: None,
        elapsed_s: None,
        limit_s: None,
        uncut: false,
        skippable: false,
        speed: None,
    }
}

#[cfg(test)]
mod tests {
    use std::collections::VecDeque;
    use std::sync::mpsc::{channel, Receiver};

    use super::*;

    /// A U-Boot-NG that answers every command, and records what was flashed.
    struct FakeTransport {
        flashed: Arc<Mutex<Vec<(String, usize)>>>,
        pending: VecDeque<Vec<u8>>,
        download: Option<usize>,
        received: usize,
        fail_flash: bool,
        bootloader: &'static str,
        /// What `getvar product` answers; None: the variable is not set.
        product: Option<&'static str>,
    }

    impl Transport for FakeTransport {
        fn write(&mut self, data: &[u8]) -> Result<(), FastbootError> {
            if let Some(size) = self.download {
                self.received += data.len();
                if self.received >= size {
                    self.download = None;
                    self.pending.push_back(b"OKAY".to_vec());
                }
                return Ok(());
            }
            let command = String::from_utf8_lossy(data).into_owned();
            if let Some(size) = command.strip_prefix("download:") {
                let size = usize::from_str_radix(size, 16).unwrap();
                self.download = Some(size);
                self.received = 0;
                self.pending
                    .push_back(format!("DATA{size:08x}").into_bytes());
            } else if let Some(part) = command.strip_prefix("flash:") {
                if self.fail_flash {
                    self.pending.push_back(b"FAILerase failed".to_vec());
                } else {
                    self.flashed
                        .lock()
                        .unwrap()
                        .push((part.to_owned(), self.received));
                    self.pending.push_back(b"OKAY".to_vec());
                }
            } else if command == "getvar:version-bootloader" {
                self.pending
                    .push_back(format!("OKAY{}", self.bootloader).into_bytes());
            } else if command == "reboot" || command == "continue" {
                self.flashed.lock().unwrap().push((command.clone(), 0));
                self.pending.push_back(b"OKAY".to_vec());
            } else if command == "getvar:partition-size:kernel" {
                self.pending.push_back(b"OKAY0x00000000001e0000".to_vec());
            } else if command == "getvar:product" {
                self.pending.push_back(match self.product {
                    Some(product) => format!("OKAY{product}").into_bytes(),
                    None => b"FAILValue not set".to_vec(),
                });
            } else {
                self.pending.push_back(b"OKAY".to_vec());
            }
            Ok(())
        }

        fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError> {
            self.pending.pop_front().ok_or(FastbootError::NoAnswer {
                what: String::new(),
                limit: timeout,
            })
        }

        fn max_write(&self) -> usize {
            0x4_0000
        }
    }

    struct FakeHardware {
        /// What each look finds, the last one again when they run out.
        looks: Mutex<VecDeque<Vec<Found>>>,
        flashed: Arc<Mutex<Vec<(String, usize)>>>,
        fail_flash: bool,
        starts: bool,
        /// Every look fails, as a computer with no network does.
        look_fails: bool,
        /// What `version-bootloader` answers.
        bootloader: &'static str,
        product: Option<&'static str>,
        /// The device each check of a start was asked for.
        started_as: Mutex<Vec<Device>>,
    }

    impl FakeHardware {
        fn new(looks: Vec<Vec<Found>>) -> Self {
            Self {
                looks: Mutex::new(looks.into()),
                flashed: Arc::default(),
                fail_flash: false,
                starts: true,
                look_fails: false,
                bootloader: "U-Boot 2026.10",
                product: Some("harmony-hub"),
                started_as: Mutex::default(),
            }
        }
    }

    impl Hardware for FakeHardware {
        fn look(&self) -> Result<Vec<Found>, FastbootError> {
            if self.look_fails {
                return Err(FastbootError::Protocol("no network".into()));
            }
            let mut looks = self.looks.lock().unwrap();
            Ok(if looks.len() > 1 {
                looks.pop_front().unwrap()
            } else {
                looks.front().cloned().unwrap_or_default()
            })
        }

        fn open(&self, _: &Found) -> Result<Box<dyn Transport + Send>, FastbootError> {
            Ok(Box::new(FakeTransport {
                flashed: Arc::clone(&self.flashed),
                pending: VecDeque::new(),
                download: None,
                received: 0,
                fail_flash: self.fail_flash,
                bootloader: self.bootloader,
                product: self.product,
            }))
        }

        fn started(&self, _: &Found, device: Device) -> bool {
            self.started_as.lock().unwrap().push(device);
            self.starts
        }
    }

    const FAST: Timing = Timing {
        find: Duration::from_millis(300),
        poll: Duration::from_millis(20),
        start: Duration::from_millis(300),
    };

    fn images() -> tempfile::TempDir {
        let dir = tempfile::tempdir().unwrap();
        let mut kernel = vec![0x27, 0x05, 0x19, 0x56];
        kernel.resize(300_000, 1);
        let mut root = b"hsqs".to_vec();
        root.resize(500_000, 2);
        std::fs::write(dir.path().join(KERNEL_IMAGE), kernel).unwrap();
        std::fs::write(dir.path().join(ROOT_IMAGE), root).unwrap();
        dir
    }

    /// A remote bundle's `kernel6/`: the remote's kernel only.
    fn remote_images() -> tempfile::TempDir {
        let dir = tempfile::tempdir().unwrap();
        let mut kernel = vec![0x27, 0x05, 0x19, 0x56];
        kernel.resize(200_000, 3);
        std::fs::write(dir.path().join(REMOTE_KERNEL_IMAGE), kernel).unwrap();
        dir
    }

    fn run(hardware: Arc<FakeHardware>, images: &Path) -> (Box<dyn Run>, Receiver<Output>) {
        run_with(hardware, images, None)
    }

    fn run_with(
        hardware: Arc<FakeHardware>,
        images: &Path,
        remote: Option<&Path>,
    ) -> (Box<dyn Run>, Receiver<Output>) {
        let (tx, rx) = channel();
        let mut installer = RecoveryInstaller::new(images.to_path_buf(), hardware, FAST);
        if let Some(remote) = remote {
            installer = installer.with_remote_images(remote.to_path_buf());
        }
        let run = installer
            .start(Box::new(move |output| {
                let _ = tx.send(output);
            }))
            .unwrap();
        (run, rx)
    }

    /// Every output until the run ends.
    fn outputs(rx: Receiver<Output>) -> Vec<Output> {
        let mut all = Vec::new();
        while let Ok(output) = rx.recv_timeout(Duration::from_secs(10)) {
            let end =
                !matches!(&output, Output::Event { event } if !matches!(event, Event::Result(_)));
            all.push(output);
            if end {
                break;
            }
        }
        all
    }

    fn steps(all: &[Output]) -> Vec<(StepId, StepStatus)> {
        let mut seen: Vec<(StepId, StepStatus)> = Vec::new();
        for output in all {
            if let Output::Event {
                event: Event::Step(step),
            } = output
            {
                if step.status != StepStatus::Progress {
                    seen.push((step.id, step.status));
                }
            }
        }
        seen
    }

    fn result(all: &[Output]) -> &ResultEvent {
        match all.last() {
            Some(Output::Event {
                event: Event::Result(result),
            }) => result,
            other => panic!("no result: {other:?}"),
        }
    }

    #[test]
    fn repairs_a_hub_on_usb() {
        let dir = images();
        let usb = Found::Usb {
            location: "usb:1-2".into(),
        };
        let hardware = Arc::new(FakeHardware::new(vec![vec![], vec![usb]]));
        let (run, rx) = run(Arc::clone(&hardware), dir.path());
        let all = outputs(rx);
        assert_eq!(
            steps(&all),
            [
                (StepId::Detect, StepStatus::Start),
                (StepId::Detect, StepStatus::Done),
                (StepId::Kernel6, StepStatus::Start),
                (StepId::Kernel6, StepStatus::Done),
                (StepId::Verify, StepStatus::Start),
                (StepId::Verify, StepStatus::Done),
            ]
        );
        assert_eq!(result(&all).status, ResultStatus::Ok);
        assert_eq!(result(&all).hub, None);
        assert_eq!(
            *hardware.flashed.lock().unwrap(),
            [
                ("kernel".to_string(), 300_000),
                ("root".to_string(), 500_000),
                // a restart, not continue: the boot decides again
                ("reboot".to_string(), 0)
            ]
        );
        // the writes report bytes, uncut, up to the total
        let last = all
            .iter()
            .filter_map(|o| match o {
                Output::Event {
                    event: Event::Step(s),
                } if s.done_bytes.is_some() => Some(s.clone()),
                _ => None,
            })
            .next_back()
            .unwrap();
        assert!(last.uncut);
        assert_eq!(
            (last.done_bytes, last.total_bytes),
            (Some(800_000), Some(800_000))
        );
        let found = all.iter().find_map(|o| match o {
            Output::Event {
                event: Event::Step(s),
            } if s.status == StepStatus::Done => Some(s.clone()),
            _ => None,
        });
        assert_eq!(found.unwrap().key.as_deref(), Some("detect.recovery_usb"));
        assert!(run.log().iter().any(|line| line.contains("U-Boot 2026.10")));
        // every event serialises as the window reads it
        for output in &all {
            serde_json::to_string(output).unwrap();
        }
    }

    #[test]
    fn repairs_a_remote_with_its_kernel_only() {
        let dir = images();
        let remote = remote_images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "usb:1-3".into(),
        }]]);
        hardware.product = Some(REMOTE_PRODUCT);
        let hardware = Arc::new(hardware);
        let (_run, rx) = run_with(Arc::clone(&hardware), dir.path(), Some(remote.path()));
        let all = outputs(rx);
        assert_eq!(result(&all).status, ResultStatus::Ok);
        // a restart, not continue: with no kernel in linux, continue ends at U-Boot's prompt
        assert_eq!(
            *hardware.flashed.lock().unwrap(),
            [("linux".to_string(), 200_000), ("reboot".to_string(), 0)]
        );
        assert_eq!(*hardware.started_as.lock().unwrap(), [Device::Remote]);
        assert_eq!(result(&all).remote.as_ref().unwrap().address, "192.168.2.1");
        assert_eq!(result(&all).hub, None);
        let keys: Vec<_> = all
            .iter()
            .filter_map(|o| match o {
                Output::Event {
                    event: Event::Step(s),
                } if s.status == StepStatus::Done => s.key.clone(),
                _ => None,
            })
            .collect();
        assert_eq!(
            keys,
            [
                "detect.recovery_remote",
                "kernel6.recovery_remote_done",
                "verify.recovery_remote_done"
            ]
        );
    }

    #[test]
    fn a_remote_repairs_with_a_remote_bundle_alone() {
        // the Hub images missing (a remote bundle): a remote is repaired all the same
        let empty = tempfile::tempdir().unwrap();
        let remote = remote_images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.product = Some(REMOTE_PRODUCT);
        let (_run, rx) = run_with(Arc::new(hardware), empty.path(), Some(remote.path()));
        assert_eq!(result(&outputs(rx)).status, ResultStatus::Ok);
    }

    #[test]
    fn a_remote_with_no_remote_kernel_is_refused_before_writing() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.product = Some(REMOTE_PRODUCT);
        let hardware = Arc::new(hardware);
        let (_run, rx) = run(Arc::clone(&hardware), dir.path());
        let all = outputs(rx);
        assert_eq!(result(&all).error.as_ref().unwrap().code, "recovery_images");
        assert!(
            hardware.flashed.lock().unwrap().is_empty(),
            "nothing written"
        );
    }

    #[test]
    fn a_remote_that_does_not_start_has_its_own_error() {
        let remote = remote_images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.product = Some(REMOTE_PRODUCT);
        hardware.starts = false;
        let dir = images();
        let (_run, rx) = run_with(Arc::new(hardware), dir.path(), Some(remote.path()));
        let all = outputs(rx);
        let error = result(&all).error.as_ref().unwrap();
        assert_eq!(error.code, "recovery_remote_no_start");
        assert_eq!(
            error.hint_key.as_deref(),
            Some("hint.recovery_remote_no_start")
        );
    }

    #[test]
    fn a_hub_with_no_product_is_a_hub() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.product = None;
        let hardware = Arc::new(hardware);
        let (_run, rx) = run(Arc::clone(&hardware), dir.path());
        assert_eq!(result(&outputs(rx)).status, ResultStatus::Ok);
        assert_eq!(*hardware.started_as.lock().unwrap(), [Device::Hub]);
        let flashed: Vec<String> = hardware
            .flashed
            .lock()
            .unwrap()
            .iter()
            .map(|(p, _)| p.clone())
            .collect();
        assert_eq!(flashed, ["kernel", "root", "reboot"]);
    }

    #[test]
    fn a_pro_on_the_network_ends_with_its_address() {
        let dir = images();
        let peer: SocketAddr = "192.0.2.9:5554".parse().unwrap();
        let hardware = Arc::new(FakeHardware::new(vec![vec![Found::Udp { peer }]]));
        let (_run, rx) = run(hardware, dir.path());
        let all = outputs(rx);
        assert_eq!(result(&all).hub.as_ref().unwrap().address, "192.0.2.9");
    }

    #[test]
    fn nothing_found_fails_with_the_hint() {
        let dir = images();
        let (_run, rx) = run(Arc::new(FakeHardware::new(vec![vec![]])), dir.path());
        let all = outputs(rx);
        let error = result(&all).error.as_ref().unwrap();
        assert_eq!(error.code, "recovery_not_found");
        assert_eq!(error.hint_key.as_deref(), Some("hint.recovery_not_found"));
        assert!(steps(&all).contains(&(StepId::Detect, StepStatus::Failed)));
    }

    #[test]
    fn a_failing_look_is_logged_once() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![]]);
        hardware.look_fails = true;
        let (_run, rx) = run(Arc::new(hardware), dir.path());
        let all = outputs(rx);
        let warnings = all
            .iter()
            .filter(|o| {
                matches!(o, Output::Event { event: Event::Log(log) } if log.level == LogLevel::Warn)
            })
            .count();
        assert_eq!(warnings, 1);
        assert_eq!(
            result(&all).error.as_ref().unwrap().code,
            "recovery_not_found"
        );
    }

    #[test]
    fn two_hubs_are_refused() {
        let dir = images();
        let two = vec![
            Found::Usb {
                location: "a".into(),
            },
            Found::Udp {
                peer: "192.0.2.9:5554".parse().unwrap(),
            },
        ];
        let (_run, rx) = run(Arc::new(FakeHardware::new(vec![two])), dir.path());
        assert_eq!(
            result(&outputs(rx)).error.as_ref().unwrap().code,
            "recovery_several"
        );
    }

    #[test]
    fn a_refused_flash_fails_the_write() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.fail_flash = true;
        let (_run, rx) = run(Arc::new(hardware), dir.path());
        let all = outputs(rx);
        let error = result(&all).error.as_ref().unwrap();
        assert_eq!(
            (error.step, error.code.as_str()),
            (StepId::Kernel6, "recovery_write")
        );
        assert!(error.message.contains("erase failed"), "{}", error.message);
    }

    #[test]
    fn another_fastboot_device_is_never_written() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        // a phone's bootloader has the same USB id
        hardware.bootloader = "slider-1.3-123456";
        let hardware = Arc::new(hardware);
        let (_run, rx) = run(Arc::clone(&hardware), dir.path());
        let all = outputs(rx);
        let error = result(&all).error.as_ref().unwrap();
        assert_eq!(
            (error.step, error.code.as_str()),
            (StepId::Detect, "recovery_not_hub")
        );
        assert!(hardware.flashed.lock().unwrap().is_empty());
    }

    #[test]
    fn a_hub_bootloader_is_u_boot_with_the_hub_kernel_partition() {
        assert!(hub_bootloader("U-Boot 2026.10", Some("0x00000000001e0000")));
        assert!(!hub_bootloader(
            "U-Boot 2026.10",
            Some("0x0000000000100000")
        ));
        assert!(!hub_bootloader("U-Boot 2026.10", None));
        assert!(!hub_bootloader("slider-1.3", Some("0x00000000001e0000")));
    }

    #[test]
    fn a_hub_that_does_not_start_fails_the_check() {
        let dir = images();
        let mut hardware = FakeHardware::new(vec![vec![Found::Usb {
            location: "a".into(),
        }]]);
        hardware.starts = false;
        let (_run, rx) = run(Arc::new(hardware), dir.path());
        assert_eq!(
            result(&outputs(rx)).error.as_ref().unwrap().code,
            "recovery_no_start"
        );
    }

    #[test]
    fn bad_images_are_refused_before_looking() {
        let dir = images();
        std::fs::write(dir.path().join(ROOT_IMAGE), b"not a squashfs").unwrap();
        let (_run, rx) = run(Arc::new(FakeHardware::new(vec![vec![]])), dir.path());
        let all = outputs(rx);
        assert_eq!(result(&all).error.as_ref().unwrap().code, "recovery_images");
    }

    #[test]
    fn a_stop_while_looking_ends_stopped() {
        let dir = images();
        let hardware = Arc::new(FakeHardware::new(vec![vec![]]));
        let installer = RecoveryInstaller::new(
            dir.path().to_path_buf(),
            hardware,
            Timing {
                find: Duration::from_secs(30),
                ..FAST
            },
        );
        let (tx, rx) = channel();
        let run = installer
            .start(Box::new(move |output| {
                let _ = tx.send(output);
            }))
            .unwrap();
        thread::sleep(Duration::from_millis(100));
        run.shutdown();
        assert!(!run.is_running());
        assert_eq!(outputs(rx).last(), Some(&Output::Stopped));
    }

    #[test]
    fn the_remote_kernel_of_an_installer_bundle_a_remote_bundle_or_a_checkout() {
        let dir = tempfile::tempdir().unwrap();
        let script = dir.path().join("tools").join("install_hub.py");
        let installer = dir.path().join("remote").join("kernel6");
        assert_eq!(remote_images_beside(&script), installer);
        let checkout = dir
            .path()
            .join("build")
            .join("output")
            .join("kernel6_remote");
        std::fs::create_dir_all(&checkout).unwrap();
        std::fs::write(checkout.join(REMOTE_KERNEL_IMAGE), b"x").unwrap();
        assert_eq!(remote_images_beside(&script), checkout);
        let bundle = dir.path().join("kernel6");
        std::fs::create_dir_all(&bundle).unwrap();
        std::fs::write(bundle.join(REMOTE_KERNEL_IMAGE), b"x").unwrap();
        assert_eq!(remote_images_beside(&script), bundle);
        std::fs::create_dir_all(&installer).unwrap();
        std::fs::write(installer.join(REMOTE_KERNEL_IMAGE), b"x").unwrap();
        assert_eq!(remote_images_beside(&script), installer);
    }

    #[test]
    fn the_images_of_a_bundle_or_a_checkout() {
        let dir = tempfile::tempdir().unwrap();
        let script = dir.path().join("tools").join("install_hub.py");
        let bundle = dir.path().join("kernel6");
        assert_eq!(images_beside(&script), bundle);
        let checkout = dir.path().join("build").join("output").join("kernel6");
        std::fs::create_dir_all(&checkout).unwrap();
        std::fs::write(checkout.join(KERNEL_IMAGE), b"x").unwrap();
        assert_eq!(images_beside(&script), checkout);
    }
}
