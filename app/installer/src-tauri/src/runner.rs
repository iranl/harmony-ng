//! Runs the installer and turns what it says into [`Output`]s.
//!
//! [`Installer`] is the boundary the app depends on: today [`ProcessInstaller`] starts
//! `install_hub.py --json` or `install_remote.py --json`; hng-core can take its place behind the
//! same trait and the same events, with nothing to change in the UI.

use std::fs::OpenOptions;
use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{mpsc, Arc, Mutex, MutexGuard};
use std::thread;
use std::time::{Duration, Instant, SystemTime};

use serde::{Deserialize, Serialize};

use crate::contract::{parse_line, Event, HubEvent, LineError, Reply, ReplyError, UsbEvent};
use crate::locate::{bundle_root, bundled_ssh, hide_console, path_with, Python};
use crate::session::Session;
use crate::tree::{self, Tree};

/// What a run tells the UI. A run ends with exactly one of: a `result` event, a [`Output::Failure`]
/// or [`Output::Stopped`].
#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Output {
    Event {
        event: Event,
    },
    /// The run ended without a result the app can trust.
    Failure {
        code: FailureCode,
        detail: String,
    },
    /// The user stopped the run.
    Stopped,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum FailureCode {
    /// A line of stdout was not a valid event: the run is stopped.
    InvalidLine,
    /// The installer speaks another contract version: the run is stopped.
    UnsupportedVersion,
    /// The installer exited without a `result`.
    NoResult,
}

/// Receives the outputs of a run, in order, on a background thread.
pub type Sink = Box<dyn FnMut(Output) + Send>;

/// Something that installs Harmony-NG and reports with the events of the contract.
pub trait Installer: Send + Sync {
    fn start(&self, sink: Sink) -> std::io::Result<Box<dyn Run>>;
}

/// A started run.
pub trait Run: Send + Sync {
    /// Answers or cancels a prompt the run is waiting on.
    fn answer(&self, reply: &Reply) -> Result<(), ReplyError>;
    /// Stops the run; it ends with [`Output::Stopped`] unless it sends its own result first.
    fn cancel(&self);
    /// Skips the backup under way (a step event said `skippable`): its tool stops the transfer,
    /// deletes what it read and goes on, once the user agreed when there is no other backup.
    fn skip_backup(&self) -> std::io::Result<()>;
    /// Stops the run as [`Run::cancel`] does and waits for it to end, for when the app closes.
    fn shutdown(&self);
    fn is_running(&self) -> bool;
    /// The last log lines, without the values of secrets.
    fn log(&self) -> Vec<String>;
}

/// How much of a refused line the log keeps.
const REFUSED_LINE_CHARS: usize = 300;

/// How long a stopped installer has to end before it is killed: install_hub.py gives the tool
/// running at that moment 60 s for its own cleanup, then writes its result.
pub const GRACE: Duration = Duration::from_secs(70);

/// How long `install_hub.py --discover` may take before it is killed: it waits about 2 s for the
/// answers, then up to 3 s for the stock Hubs' local API.
pub const DISCOVER_TIMEOUT: Duration = Duration::from_secs(15);

/// How long `install_remote.py --usb-state` may take before it is killed: it opens the Hub's USB HID
/// device and asks the Hub's USB network for 0.5 s.
pub const USB_STATE_TIMEOUT: Duration = Duration::from_secs(10);

/// How long the events a killed read-only run wrote before it ended are still read.
const DISCOVER_DRAIN: Duration = Duration::from_secs(1);

/// A program and its arguments.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Launch {
    pub program: PathBuf,
    pub args: Vec<String>,
    pub dir: Option<PathBuf>,
    /// A folder put at the end of PATH: the bundle's OpenSSH ([`bundled_ssh`]).
    pub path_end: Option<PathBuf>,
    /// The file whose creation skips the running backup (`--skip-file`), for a run that takes one.
    pub skip_file: Option<PathBuf>,
}

impl Launch {
    /// `python -u script --json` with its options: `--hub-ip address`, `--start-fresh`,
    /// `--no-backup` and `--uboot-ng` for the Hub, `--skip-file path` and `--no-backup` for a
    /// remote. Run from the script's folder, unbuffered and in UTF-8, with the OpenSSH of `bundle`
    /// (the bundle of install_hub.py, which holds the remote's in `remote/`).
    pub fn python(
        python: &Python,
        script: &Path,
        bundle: Option<&Path>,
        options: &StartOptions,
    ) -> Self {
        let mut launch = Self::script(python, script, bundle, &["--json"]);
        let (hub_ip, start_fresh, skip_backup, uboot_ng) = match options {
            StartOptions::Hub {
                hub_ip,
                start_fresh,
                skip_backup,
                uboot_ng,
            } => (hub_ip.as_ref(), *start_fresh, *skip_backup, *uboot_ng),
            StartOptions::Remote { skip_backup } => {
                let path = skip_file();
                launch.args.push("--skip-file".into());
                launch.args.push(path.to_string_lossy().into_owned());
                launch.skip_file = Some(path);
                (None, false, *skip_backup, false)
            }
            StartOptions::Diagnose { hub_ip } => (hub_ip.as_ref(), false, false, false),
        };
        if let Some(address) = hub_ip {
            launch.args.push("--hub-ip".into());
            launch.args.push(address.clone());
        }
        if start_fresh {
            launch.args.push("--start-fresh".into());
        }
        if skip_backup {
            launch.args.push("--no-backup".into());
        }
        if uboot_ng {
            launch.args.push("--uboot-ng".into());
        }
        launch
    }

    /// `python -u script --discover --json`: the Hubs on the network, nothing changed.
    pub fn discover(python: &Python, script: &Path) -> Self {
        Self::script(
            python,
            script,
            bundle_root(script),
            &["--discover", "--json"],
        )
    }

    /// `python -u install_remote.py --usb-state --json`: whether a Hub is on USB, nothing changed.
    pub fn usb_state(python: &Python, script: &Path, bundle: Option<&Path>) -> Self {
        Self::script(python, script, bundle, &["--usb-state", "--json"])
    }

    fn script(python: &Python, script: &Path, bundle: Option<&Path>, args: &[&str]) -> Self {
        let mut all = python.args.clone();
        all.push("-u".into());
        all.push(script.to_string_lossy().into_owned());
        all.extend(args.iter().map(|arg| (*arg).to_owned()));
        Launch {
            program: python.program.clone(),
            args: all,
            dir: script.parent().map(Path::to_path_buf),
            path_end: bundle.and_then(bundled_ssh),
            skip_file: None,
        }
    }

    /// The command, unbuffered and in UTF-8, from its folder, with no console window.
    fn command(&self) -> Command {
        let mut command = Command::new(&self.program);
        command
            .args(&self.args)
            .env("PYTHONUNBUFFERED", "1")
            .env("PYTHONIOENCODING", "utf-8")
            // AppImage sets these to its own mount, which breaks the bundled Python (#890).
            .env_remove("PYTHONHOME")
            .env_remove("PYTHONPATH");
        if let Some(dir) = &self.dir {
            command.current_dir(dir);
        }
        if let Some(folder) = &self.path_end {
            command.env(
                "PATH",
                path_with(std::env::var_os("PATH").as_deref(), folder),
            );
        }
        hide_console(&mut command);
        command
    }
}

/// A path of this run's own in the temporary folder, where nothing is until the user skips a backup.
fn skip_file() -> PathBuf {
    static RUNS: AtomicU64 = AtomicU64::new(0);
    let run = RUNS.fetch_add(1, Ordering::Relaxed);
    let started = SystemTime::now()
        .duration_since(SystemTime::UNIX_EPOCH)
        .map_or(0, |since| since.as_nanos());
    std::env::temp_dir().join(format!(
        "harmony-ng-skip-{}-{run}-{started}",
        std::process::id()
    ))
}

/// The Hubs `launch` (`install_hub.py --discover --json`) names, in its order. A line that is not a
/// `hub` event is passed over: nothing waits on it. A search still going after `timeout` is killed
/// and the Hubs named until then are returned.
pub fn discover(launch: &Launch, timeout: Duration) -> std::io::Result<Vec<HubEvent>> {
    read_only(launch, timeout, |event| match event {
        Event::Hub(hub) => Some(hub),
        _ => None,
    })
}

/// What `launch` (`install_remote.py --usb-state --json`) says of USB, or None when it said
/// nothing within `timeout`.
pub fn usb_state(launch: &Launch, timeout: Duration) -> std::io::Result<Option<UsbEvent>> {
    let found = read_only(launch, timeout, |event| match event {
        Event::Usb(usb) => Some(usb),
        _ => None,
    })?;
    Ok(found.into_iter().next())
}

/// The events of a run that changes nothing that `pick` keeps, in order; other lines are passed
/// over. A run still going after `timeout` is killed, and what it wrote until then is returned.
fn read_only<T: Send + 'static>(
    launch: &Launch,
    timeout: Duration,
    pick: fn(Event) -> Option<T>,
) -> std::io::Result<Vec<T>> {
    let mut child = launch
        .command()
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()?;
    let Some(stdout) = child.stdout.take() else {
        unreachable!("stdout is piped")
    };
    let (send, found) = mpsc::channel();
    thread::spawn(move || {
        for line in lines(stdout) {
            let event = std::str::from_utf8(&line).ok().map(parse_line);
            if let Some(kept) = event.and_then(Result::ok).and_then(pick) {
                if send.send(kept).is_err() {
                    break;
                }
            }
        }
    });
    let deadline = Instant::now() + timeout;
    let mut kept = Vec::new();
    loop {
        match found.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
            Ok(event) => kept.push(event),
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                let _ = child.kill();
                // What it wrote before the kill is still in the pipe: read it to the end (the pipe
                // closes with the process), for at most DISCOVER_DRAIN should something else hold it.
                let drained = Instant::now() + DISCOVER_DRAIN;
                while let Ok(event) =
                    found.recv_timeout(drained.saturating_duration_since(Instant::now()))
                {
                    kept.push(event);
                }
                break;
            }
        }
    }
    let _ = child.wait();
    Ok(kept)
}

/// What the window starts a run with: the device it installs, and the Hub's options.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(tag = "device", rename_all = "snake_case")]
pub enum StartOptions {
    /// `install_hub.py`.
    Hub {
        /// The address an earlier result named, so the new run inspects that Hub and resumes.
        #[serde(rename = "hubIp")]
        hub_ip: Option<String>,
        /// A second-hand Hub: the deploy leaves the previous owner's devices and activities out.
        #[serde(rename = "startFresh")]
        start_fresh: bool,
        /// No stock backup: the root tool asks before it goes without one.
        #[serde(rename = "skipBackup")]
        skip_backup: bool,
        /// Opt-in: also install U-Boot-NG, the USB recovery bootloader (Harmony Hub only). A window
        /// that does not send it installs none.
        #[serde(rename = "ubootNg", default)]
        uboot_ng: bool,
    },
    /// `install_remote.py`, from the bundle of install_hub.py: every remote answers at the same
    /// address.
    Remote {
        /// No new backup: the tools ask when none of this remote is on the computer.
        #[serde(rename = "skipBackup")]
        skip_backup: bool,
    },
    /// `diagnose.py`, beside install_hub.py: checks the way to the Hub and the remote, installs
    /// nothing.
    Diagnose {
        /// The Hub to check; else the one on USB, or one found on the network.
        #[serde(rename = "hubIp")]
        hub_ip: Option<String>,
    },
}

impl Default for StartOptions {
    fn default() -> Self {
        StartOptions::Hub {
            hub_ip: None,
            start_fresh: false,
            skip_backup: false,
            uboot_ng: false,
        }
    }
}

/// Runs the installer as a child process.
pub struct ProcessInstaller {
    pub launch: Launch,
    /// How long a stopped run has before it is killed: [`GRACE`], shorter in tests.
    pub grace: Duration,
}

impl ProcessInstaller {
    pub fn new(launch: Launch) -> Self {
        Self {
            launch,
            grace: GRACE,
        }
    }
}

impl Installer for ProcessInstaller {
    fn start(&self, mut sink: Sink) -> std::io::Result<Box<dyn Run>> {
        let mut command = self.launch.command();
        command
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        // With --json the script starts the tools in a session of their own and forwards one
        // SIGINT to the running one.
        tree::prepare(&mut command);

        let mut child = command.spawn()?;
        let (tree, no_job) = Tree::new(&child);
        let (Some(stdout), Some(stderr)) = (child.stdout.take(), child.stderr.take()) else {
            unreachable!("stdout and stderr are piped")
        };
        let mut session = Session::default();
        if let Some(error) = no_job {
            session.record_text(&format!("no job object, Cancel uses taskkill: {error}"));
        }
        let run = Arc::new(ProcessRun {
            tree,
            stdin: Mutex::new(child.stdin.take()),
            session: Arc::new(Mutex::new(session)),
            stopped: Arc::new(AtomicBool::new(false)),
            ended: Arc::new(AtomicBool::new(false)),
            uncut: AtomicBool::new(false),
            prompt_cancelled: AtomicBool::new(false),
            grace: self.grace,
            skip_file: self.launch.skip_file.clone(),
        });

        let session = Arc::clone(&run.session);
        let stderr_reader = thread::spawn(move || {
            for line in lines(stderr) {
                let text = String::from_utf8_lossy(&line);
                lock(&session).record_text(&text);
            }
        });

        let reader = Arc::clone(&run);
        thread::spawn(move || {
            let mut stdout = lines(stdout);
            let ending = reader.read_events(&mut stdout, &mut sink);
            if matches!(ending, Ending::Refused(_)) {
                // Stopped as Cancel stops it. stdout stays open, so the script can still say how
                // it stopped: those lines go to the log only, as the run has already failed.
                reader.tree.interrupt();
                let run = Arc::clone(&reader);
                thread::spawn(move || run.kill_after(run.grace()));
                for line in stdout {
                    lock(&reader.session).record_text(&String::from_utf8_lossy(&line));
                }
            }
            let status = child.wait();
            reader.ended.store(true, Ordering::SeqCst);
            // A skip asked too late for the tool to see it leaves its file.
            if let Some(path) = &reader.skip_file {
                let _ = std::fs::remove_file(path);
            }
            // The stderr lines that come last explain a crash: keep them before the ending.
            let _ = stderr_reader.join();
            let output = match ending {
                Ending::Result => return,
                Ending::Refused(output) => *output,
                Ending::Closed if reader.stopped.load(Ordering::SeqCst) => Output::Stopped,
                Ending::Closed => Output::Failure {
                    code: FailureCode::NoResult,
                    detail: match status {
                        Ok(status) => format!("the installer exited ({status}) without a result"),
                        Err(error) => format!("the installer could not be waited for: {error}"),
                    },
                },
            };
            if let Output::Failure { detail, .. } = &output {
                lock(&reader.session).record_text(detail);
            }
            sink(output);
        });
        Ok(Box::new(RunHandle(run)))
    }
}

enum Ending {
    /// The installer sent its result.
    Result,
    /// A line was refused and the installer stopped.
    Refused(Box<Output>),
    /// stdout closed before a result.
    Closed,
}

struct ProcessRun {
    tree: Tree,
    stdin: Mutex<Option<ChildStdin>>,
    session: Arc<Mutex<Session>>,
    stopped: Arc<AtomicBool>,
    ended: Arc<AtomicBool>,
    /// A tool runs a part a stop must not cut (the last step event said `uncut`: a kernel write):
    /// nothing kills the run meanwhile.
    uncut: AtomicBool,
    /// The stop cancelled an open prompt: the script then ends by itself, Windows included.
    prompt_cancelled: AtomicBool,
    grace: Duration,
    /// See [`Launch::skip_file`].
    skip_file: Option<PathBuf>,
}

impl ProcessRun {
    fn read_events(&self, stdout: &mut impl Iterator<Item = Vec<u8>>, sink: &mut Sink) -> Ending {
        for line in stdout {
            let parsed = std::str::from_utf8(&line)
                .map_err(|_| LineError::Invalid("not UTF-8".into()))
                .and_then(parse_line);
            match parsed {
                Ok(event) => {
                    lock(&self.session).record_event(&event);
                    if let Event::Step(step) = &event {
                        self.uncut.store(step.uncut, Ordering::SeqCst);
                    }
                    let is_result = matches!(event, Event::Result(_));
                    sink(Output::Event { event });
                    if is_result {
                        return Ending::Result;
                    }
                }
                Err(error) => {
                    // Past a line it cannot read, the app could miss a prompt or a failure, so
                    // the run stops. The log keeps what was sent, cut.
                    let text = String::from_utf8_lossy(&line);
                    let shown: String = text.chars().take(REFUSED_LINE_CHARS).collect();
                    let cut = if shown.len() < text.len() { " …" } else { "" };
                    lock(&self.session).record_text(&format!("refused line: {shown}{cut}"));
                    let code = match error {
                        LineError::UnsupportedVersion(_) => FailureCode::UnsupportedVersion,
                        LineError::Invalid(_) => FailureCode::InvalidLine,
                    };
                    return Ending::Refused(Box::new(Output::Failure {
                        code,
                        detail: error.to_string(),
                    }));
                }
            }
        }
        Ending::Closed
    }

    fn stop(&self) -> bool {
        if self.ended.load(Ordering::SeqCst) || self.stopped.swap(true, Ordering::SeqCst) {
            return false;
        }
        lock(&self.session).record_text("stopped by the user");
        self.tree.interrupt();
        self.end_input();
        true
    }

    /// A SIGINT that lands just before install_hub.py reads an answer is only handled once a line
    /// comes. So a stop also cancels the open prompts, with the contract's cancel line, then ends
    /// the script's input, which cancels a prompt not read yet: either way the script ends with
    /// its own `cancelled` result.
    fn end_input(&self) {
        let cancels = lock(&self.session).cancel_pending();
        self.prompt_cancelled
            .store(!cancels.is_empty(), Ordering::SeqCst);
        if let Some(mut pipe) = lock(&self.stdin).take() {
            for line in &cancels {
                let _ = writeln!(pipe, "{}", line.as_str());
            }
            let _ = pipe.flush();
        }
    }

    /// How long a stopped run has before it is killed (see [`grace_for`]).
    fn grace(&self) -> Duration {
        grace_for(
            StopMode::CURRENT,
            self.prompt_cancelled.load(Ordering::SeqCst),
            self.grace,
        )
    }

    /// Kills the installer's whole tree if it has not ended within `grace`, but never while a tool
    /// runs a part a stop must not cut: the script lets it end that part, then the kill comes.
    fn kill_after(&self, grace: Duration) {
        let deadline = Instant::now() + grace;
        while !self.ended.load(Ordering::SeqCst) {
            if Instant::now() >= deadline && !self.uncut.load(Ordering::SeqCst) {
                self.tree.kill();
                return;
            }
            thread::sleep(Duration::from_millis(50));
        }
    }
}

struct RunHandle(Arc<ProcessRun>);

impl Run for RunHandle {
    fn answer(&self, reply: &Reply) -> Result<(), ReplyError> {
        if !self.is_running() {
            return Err(ReplyError::NotRunning);
        }
        let wire = lock(&self.0.session).take_reply(reply)?;
        let mut stdin = lock(&self.0.stdin);
        let pipe = stdin.as_mut().ok_or(ReplyError::NotRunning)?;
        writeln!(pipe, "{}", wire.as_str())
            .and_then(|()| pipe.flush())
            .map_err(|_| ReplyError::NotRunning)
    }

    fn cancel(&self) {
        if self.0.stop() {
            let run = Arc::clone(&self.0);
            thread::spawn(move || run.kill_after(run.grace()));
        }
    }

    fn skip_backup(&self) -> std::io::Result<()> {
        let Some(path) = self.0.skip_file.as_ref().filter(|_| self.is_running()) else {
            return Ok(());
        };
        // Never through a file or a link another program put there.
        match OpenOptions::new().write(true).create_new(true).open(path) {
            Err(error) if error.kind() != std::io::ErrorKind::AlreadyExists => Err(error),
            _ => {
                lock(&self.0.session).record_text("skipping the backup asked by the user");
                Ok(())
            }
        }
    }

    fn shutdown(&self) {
        self.0.stop();
        self.0.kill_after(self.0.grace());
    }

    fn is_running(&self) -> bool {
        !self.0.ended.load(Ordering::SeqCst)
    }

    fn log(&self) -> Vec<String> {
        lock(&self.0.session).log()
    }
}

/// A run dropped without [`Run::shutdown`] (a panic, an app ending some other way) is killed, but
/// not inside a part a stop must not cut: there it is only stopped, as by Cancel, and its tool ends
/// that part on its own (on Unix the script then stops; on Windows it goes on, as it would after a
/// crash of the app).
impl Drop for RunHandle {
    fn drop(&mut self) {
        if !self.is_running() {
            return;
        }
        if self.0.uncut.load(Ordering::SeqCst) {
            self.0.stop();
        } else {
            self.0.stopped.store(true, Ordering::SeqCst);
            self.0.tree.kill();
        }
    }
}

/// How a stop ends the step that is running; the window says so before a stop.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum StopMode {
    /// A SIGINT: install_hub.py stops its tool, gives it [`GRACE`] to clean up, and writes its
    /// result (Unix).
    Graceful,
    /// Only a kill stops a running tool, so the run is killed at once, unless the stop cancels an
    /// open prompt or a tool runs a part a stop must not cut (Windows).
    Kill,
}

impl StopMode {
    /// This system's.
    pub const CURRENT: Self = if cfg!(unix) {
        Self::Graceful
    } else {
        Self::Kill
    };
}

/// How long a stopped run has before it is killed: `grace` when the stop is graceful or cancelled
/// an open prompt, as the cancel line lets install_hub.py end with its own result. On a question
/// it relays from a tool, that tool is waiting for the answer and install_hub.py stops it once
/// cancelled, within the same grace.
fn grace_for(mode: StopMode, prompt_cancelled: bool, grace: Duration) -> Duration {
    if mode == StopMode::Graceful || prompt_cancelled {
        grace
    } else {
        Duration::ZERO
    }
}

/// The lines of `input`, without their end of line, as bytes.
fn lines(input: impl Read) -> impl Iterator<Item = Vec<u8>> {
    let mut reader = BufReader::new(input);
    std::iter::from_fn(move || {
        let mut line = Vec::new();
        match reader.read_until(b'\n', &mut line) {
            Ok(0) | Err(_) => None,
            Ok(_) => {
                while matches!(line.last(), Some(b'\n' | b'\r')) {
                    line.pop();
                }
                Some(line)
            }
        }
    })
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    // A thread that panicked while holding the lock left whole lines behind: keep going.
    mutex
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn kills_on_stop_only_where_no_signal_reaches_the_tool() {
        assert_eq!(StopMode::CURRENT == StopMode::Graceful, cfg!(unix));
        assert_eq!(serde_json::to_value(StopMode::Kill).unwrap(), "kill");
        assert_eq!(
            serde_json::to_value(StopMode::Graceful).unwrap(),
            "graceful"
        );
    }

    #[test]
    fn waits_on_windows_only_for_a_script_stopped_at_a_prompt() {
        let grace = Duration::from_secs(7);
        assert_eq!(grace_for(StopMode::Graceful, false, grace), grace);
        assert_eq!(grace_for(StopMode::Graceful, true, grace), grace);
        assert_eq!(grace_for(StopMode::Kill, true, grace), grace);
        assert_eq!(grace_for(StopMode::Kill, false, grace), Duration::ZERO);
    }

    #[test]
    fn gives_install_hub_py_time_to_stop_its_tool() {
        // install_hub.py waits 60 s for the tool it stopped, then writes its result.
        assert!(GRACE > Duration::from_secs(60));
        assert_eq!(
            ProcessInstaller::new(Launch::python(
                &python(),
                Path::new("/i.py"),
                None,
                &StartOptions::default()
            ))
            .grace,
            GRACE
        );
    }

    fn python() -> Python {
        Python {
            program: "py".into(),
            args: vec!["-3".into()],
            version: (3, 13),
        }
    }

    #[test]
    fn starts_the_script_in_json_mode_from_its_folder() {
        let launch = Launch::python(
            &python(),
            Path::new("/b/tools/install_hub.py"),
            Some(Path::new("/b")),
            &StartOptions::default(),
        );
        assert_eq!(launch.program, PathBuf::from("py"));
        assert_eq!(
            launch.args,
            ["-3", "-u", "/b/tools/install_hub.py", "--json"]
        );
        assert_eq!(launch.dir, Some(PathBuf::from("/b/tools")));
        assert_eq!(launch.path_end, None);
    }

    #[test]
    fn puts_the_bundled_ssh_at_the_end_of_path() {
        let bundle = tempfile::tempdir().unwrap();
        std::fs::create_dir_all(bundle.path().join("tools")).unwrap();
        std::fs::create_dir(bundle.path().join(crate::locate::BUNDLED_SSH)).unwrap();
        let script = bundle.path().join("tools/install_hub.py");
        let launch = Launch::python(
            &python(),
            &script,
            Some(bundle.path()),
            &StartOptions::default(),
        );
        assert_eq!(
            launch.path_end,
            Some(bundle.path().join(crate::locate::BUNDLED_SSH))
        );
        // The remote's script, in the bundle's remote/: the bundle's OpenSSH all the same.
        let remote = bundle.path().join("remote/tools/install_remote.py");
        let launch = Launch::python(
            &python(),
            &remote,
            Some(bundle.path()),
            &StartOptions::Remote { skip_backup: false },
        );
        assert_eq!(
            launch.path_end,
            Some(bundle.path().join(crate::locate::BUNDLED_SSH))
        );
        assert_eq!(launch.dir, Some(bundle.path().join("remote/tools")));
    }

    #[test]
    fn discovers_from_the_scripts_folder_in_json_mode() {
        let launch = Launch::discover(&python(), Path::new("/b/tools/install_hub.py"));
        assert_eq!(
            launch.args,
            [
                "-3",
                "-u",
                "/b/tools/install_hub.py",
                "--discover",
                "--json"
            ]
        );
        assert_eq!(launch.dir, Some(PathBuf::from("/b/tools")));
    }

    #[test]
    fn names_the_hub_it_found_before_and_a_fresh_start() {
        let options = StartOptions::Hub {
            hub_ip: Some("192.0.2.10".into()),
            start_fresh: true,
            skip_backup: true,
            uboot_ng: false,
        };
        let launch = Launch::python(&python(), Path::new("install_hub.py"), None, &options);
        assert_eq!(
            &launch.args[launch.args.len() - 4..],
            ["--hub-ip", "192.0.2.10", "--start-fresh", "--no-backup"]
        );
        assert_eq!(launch.skip_file, None);
    }

    #[test]
    fn asks_for_usb_recovery_only_when_chosen() {
        let options = StartOptions::Hub {
            hub_ip: None,
            start_fresh: false,
            skip_backup: false,
            uboot_ng: true,
        };
        let launch = Launch::python(&python(), Path::new("install_hub.py"), None, &options);
        assert_eq!(launch.args.last().map(String::as_str), Some("--uboot-ng"));
        let launch = Launch::python(
            &python(),
            Path::new("install_hub.py"),
            None,
            &StartOptions::default(),
        );
        assert!(!launch.args.iter().any(|a| a == "--uboot-ng"));
    }

    #[test]
    fn gives_each_remote_run_a_skip_file_of_its_own() {
        let script = Path::new("/b/remote/tools/install_remote.py");
        let start = |skip_backup| {
            Launch::python(
                &python(),
                script,
                None,
                &StartOptions::Remote { skip_backup },
            )
        };
        let launch = start(false);
        let skip_file = launch.skip_file.clone().unwrap();
        assert_eq!(
            launch.args,
            [
                "-3",
                "-u",
                "/b/remote/tools/install_remote.py",
                "--json",
                "--skip-file",
                &skip_file.to_string_lossy()
            ]
        );
        assert!(!skip_file.exists());
        assert_ne!(start(false).skip_file, Some(skip_file));
        assert_eq!(start(true).args.last().unwrap(), "--no-backup");
    }

    #[test]
    fn checks_the_hub_it_is_given() {
        let hub_ip = Some("192.0.2.10".into());
        let launch = Launch::python(
            &python(),
            Path::new("/b/tools/diagnose.py"),
            None,
            &StartOptions::Diagnose { hub_ip },
        );
        assert_eq!(&launch.args[3..], ["--json", "--hub-ip", "192.0.2.10"]);
    }

    #[test]
    fn reads_the_options_the_window_sends() {
        let options: StartOptions = serde_json::from_str(
            r#"{"device":"hub","hubIp":null,"startFresh":true,"skipBackup":false}"#,
        )
        .unwrap();
        assert_eq!(
            options,
            StartOptions::Hub {
                hub_ip: None,
                start_fresh: true,
                skip_backup: false,
                uboot_ng: false
            }
        );
        let options: StartOptions = serde_json::from_str(
            r#"{"device":"hub","hubIp":null,"startFresh":false,"skipBackup":false,"ubootNg":true}"#,
        )
        .unwrap();
        assert_eq!(
            options,
            StartOptions::Hub {
                hub_ip: None,
                start_fresh: false,
                skip_backup: false,
                uboot_ng: true
            }
        );
        let options: StartOptions =
            serde_json::from_str(r#"{"device":"remote","skipBackup":true}"#).unwrap();
        assert_eq!(options, StartOptions::Remote { skip_backup: true });
        let options: StartOptions =
            serde_json::from_str(r#"{"device":"diagnose","hubIp":null}"#).unwrap();
        assert_eq!(options, StartOptions::Diagnose { hub_ip: None });
        assert!(
            serde_json::from_str::<StartOptions>(r#"{"hubIp":null,"startFresh":true}"#).is_err()
        );
    }

    #[test]
    fn strips_pythonhome_and_pythonpath_for_bundled_python() {
        let launch = Launch::python(
            &python(),
            Path::new("install_hub.py"),
            None,
            &StartOptions::default(),
        );
        let cmd = launch.command();
        let envs: Vec<_> = cmd.get_envs().collect();
        assert_eq!(
            envs.iter()
                .find(|(k, _)| *k == "PYTHONHOME")
                .map(|(_, v)| *v),
            Some(None)
        );
        assert_eq!(
            envs.iter()
                .find(|(k, _)| *k == "PYTHONPATH")
                .map(|(_, v)| *v),
            Some(None)
        );
    }
}
