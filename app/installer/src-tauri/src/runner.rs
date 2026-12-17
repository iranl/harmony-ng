//! Runs the installer and turns what it says into [`Output`]s.
//!
//! [`Installer`] is the boundary the app depends on: today [`ProcessInstaller`] starts
//! `install_hub.py --json`; hng-core can take its place behind the same trait and the same
//! events, with nothing to change in the UI.

use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread;
use std::time::{Duration, Instant};

use serde::Serialize;

use crate::contract::{parse_line, Event, LineError, Reply, ReplyError};
use crate::locate::{hide_console, Python};
use crate::session::Session;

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
    /// Stops the run and waits a moment for it, for when the app closes.
    fn shutdown(&self);
    fn is_running(&self) -> bool;
    /// The last log lines, without the values of secrets.
    fn log(&self) -> Vec<String>;
}

/// How much of a refused line the log keeps.
const REFUSED_LINE_CHARS: usize = 300;

/// How long a stopped installer has to clean up before it is killed.
const GRACE: Duration = Duration::from_secs(5);
/// How long the app waits for it when the app closes.
const SHUTDOWN_GRACE: Duration = Duration::from_secs(2);

/// A program and its arguments.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Launch {
    pub program: PathBuf,
    pub args: Vec<String>,
    pub dir: Option<PathBuf>,
}

impl Launch {
    /// `python -u script --json [--hub-ip address]`, run from the script's folder, unbuffered and
    /// in UTF-8. The address lets a new run inspect a Hub it found before, and resume.
    pub fn python(python: &Python, script: &Path, hub_ip: Option<&str>) -> Self {
        let mut args = python.args.clone();
        args.push("-u".into());
        args.push(script.to_string_lossy().into_owned());
        args.push("--json".into());
        if let Some(address) = hub_ip {
            args.push("--hub-ip".into());
            args.push(address.into());
        }
        Launch {
            program: python.program.clone(),
            args,
            dir: script.parent().map(Path::to_path_buf),
        }
    }
}

/// Runs the installer as a child process.
pub struct ProcessInstaller {
    pub launch: Launch,
}

impl Installer for ProcessInstaller {
    fn start(&self, mut sink: Sink) -> std::io::Result<Box<dyn Run>> {
        let mut command = Command::new(&self.launch.program);
        command
            .args(&self.launch.args)
            .env("PYTHONUNBUFFERED", "1")
            .env("PYTHONIOENCODING", "utf-8")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        if let Some(dir) = &self.launch.dir {
            command.current_dir(dir);
        }
        // Its own process group, so stopping it also stops what it started (ssh...). SIGINT back
        // to its default: a parent that ignores it (CI runners, some launchers) would pass that on,
        // and Python then never turns SIGINT into the KeyboardInterrupt that lets it clean up.
        #[cfg(unix)]
        {
            use std::os::unix::process::CommandExt;
            command.process_group(0);
            // SAFETY: runs in the child between fork and exec; signal(2) is async-signal-safe and
            // touches no memory of the parent.
            unsafe {
                command.pre_exec(|| {
                    libc::signal(libc::SIGINT, libc::SIG_DFL);
                    Ok(())
                });
            }
        }
        hide_console(&mut command);

        let mut child = command.spawn()?;
        let (Some(stdout), Some(stderr)) = (child.stdout.take(), child.stderr.take()) else {
            unreachable!("stdout and stderr are piped")
        };
        let run = Arc::new(ProcessRun {
            pid: child.id(),
            stdin: Mutex::new(child.stdin.take()),
            session: Arc::new(Mutex::new(Session::default())),
            stopped: Arc::new(AtomicBool::new(false)),
            ended: Arc::new(AtomicBool::new(false)),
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
                signal(reader.pid, false);
                let run = Arc::clone(&reader);
                thread::spawn(move || run.kill_after(GRACE));
                for line in stdout {
                    lock(&reader.session).record_text(&String::from_utf8_lossy(&line));
                }
            }
            let status = child.wait();
            reader.ended.store(true, Ordering::SeqCst);
            // The stderr lines that come last explain a crash: keep them before the ending.
            let _ = stderr_reader.join();
            let output = match ending {
                Ending::Result => return,
                Ending::Refused(output) => output,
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
    Refused(Output),
    /// stdout closed before a result.
    Closed,
}

struct ProcessRun {
    pid: u32,
    stdin: Mutex<Option<ChildStdin>>,
    session: Arc<Mutex<Session>>,
    stopped: Arc<AtomicBool>,
    ended: Arc<AtomicBool>,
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
                    return Ending::Refused(Output::Failure {
                        code,
                        detail: error.to_string(),
                    });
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
        signal(self.pid, false);
        true
    }

    /// Kills the installer if it has not ended within `grace`.
    fn kill_after(&self, grace: Duration) {
        let deadline = Instant::now() + grace;
        while Instant::now() < deadline {
            if self.ended.load(Ordering::SeqCst) {
                return;
            }
            thread::sleep(Duration::from_millis(50));
        }
        if !self.ended.load(Ordering::SeqCst) {
            signal(self.pid, true);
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
            thread::spawn(move || run.kill_after(GRACE));
        }
    }

    fn shutdown(&self) {
        self.0.stop();
        self.0.kill_after(SHUTDOWN_GRACE);
    }

    fn is_running(&self) -> bool {
        !self.0.ended.load(Ordering::SeqCst)
    }

    fn log(&self) -> Vec<String> {
        lock(&self.0.session).log()
    }
}

impl Drop for RunHandle {
    fn drop(&mut self) {
        if self.is_running() {
            self.0.stopped.store(true, Ordering::SeqCst);
            signal(self.0.pid, true);
        }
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

/// Stops the installer's process group: SIGINT first, so Python unwinds and cleans up, SIGKILL
/// when `hard`. Windows has no such signal for a windowless child: its tree is ended at once.
fn signal(pid: u32, hard: bool) {
    #[cfg(unix)]
    {
        let Ok(group) = i32::try_from(pid) else {
            return;
        };
        let signal = if hard { libc::SIGKILL } else { libc::SIGINT };
        // SAFETY: kill(2) takes no pointers; a negative pid names the child's own process group.
        unsafe {
            libc::kill(-group, signal);
        }
    }
    #[cfg(windows)]
    {
        let _ = hard;
        let mut command = Command::new("taskkill");
        command.args(["/PID", &pid.to_string(), "/T", "/F"]);
        hide_console(&mut command);
        let _ = command.output();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn python() -> Python {
        Python {
            program: "py".into(),
            args: vec!["-3".into()],
            version: (3, 13),
        }
    }

    #[test]
    fn starts_the_script_in_json_mode_from_its_folder() {
        let launch = Launch::python(&python(), Path::new("/b/tools/install_hub.py"), None);
        assert_eq!(launch.program, PathBuf::from("py"));
        assert_eq!(
            launch.args,
            ["-3", "-u", "/b/tools/install_hub.py", "--json"]
        );
        assert_eq!(launch.dir, Some(PathBuf::from("/b/tools")));
    }

    #[test]
    fn names_the_hub_it_found_before() {
        let launch = Launch::python(&python(), Path::new("install_hub.py"), Some("192.0.2.10"));
        assert_eq!(
            &launch.args[launch.args.len() - 2..],
            ["--hub-ip", "192.0.2.10"]
        );
    }
}
