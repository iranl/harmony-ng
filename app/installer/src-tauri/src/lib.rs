//! The graphical installer: a window over `install_hub.py --json`, and `install_remote.py --json`
//! for the screen remotes.
//!
//! The app is a thin shell: [`locate`] finds the scripts and Python, [`runner`] runs them and reads
//! their events ([`contract`]), and the commands below hand them to the UI through a channel.

pub mod bundle_copy;
pub mod contract;
pub mod locate;
pub mod recovery;
mod recovery_texts;
pub mod runner;
pub mod session;
mod tree;

use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard};

use serde::Serialize;
use tauri::ipc::Channel;
use tauri::{Emitter, Manager, RunEvent, State, WindowEvent};

use contract::{HubEvent, Reply, ReplyError};
use locate::{
    bundle_root, bundled_python, diagnose_script, find_python, remote_script, script_beside_app,
    PythonError,
};
use runner::{
    Installer, Launch, Output, ProcessInstaller, Run, StartOptions, StopMode, DISCOVER_TIMEOUT,
    USB_STATE_TIMEOUT,
};

/// What the start screen needs to know.
#[derive(Debug, Serialize)]
pub struct Setup {
    /// The script found next to the app, if any.
    script: Option<PathBuf>,
    python: PythonStatus,
    stop_mode: StopMode,
}

#[derive(Debug, Serialize)]
#[serde(tag = "status", rename_all = "snake_case")]
enum PythonStatus {
    /// `bundled`: the archive's own, which the start screen does not list as something to have.
    Found {
        version: String,
        bundled: bool,
    },
    Missing,
    TooOld {
        version: String,
    },
}

impl PythonStatus {
    /// What [`find_python`] found for `bundle`.
    fn of(found: Result<locate::Python, PythonError>, bundle: Option<&Path>) -> Self {
        match found {
            Ok(python) => PythonStatus::Found {
                version: version_text(python.version),
                bundled: bundle.is_some_and(|bundle| python.program == bundled_python(bundle)),
            },
            Err(PythonError::Missing) => PythonStatus::Missing,
            Err(PythonError::TooOld(version)) => PythonStatus::TooOld {
                version: version_text(version),
            },
        }
    }
}

/// A command's failure, with a code the UI translates.
#[derive(Debug, Serialize, thiserror::Error)]
#[serde(tag = "code", rename_all = "snake_case")]
pub enum CommandError {
    #[error("Python 3 was not found")]
    PythonMissing,
    #[error("Python {version} is too old")]
    PythonTooOld { version: String },
    #[error("{path} is not a file")]
    ScriptMissing { path: String },
    #[error("an install is already running")]
    Busy,
    #[error("the installer could not start: {detail}")]
    Spawn { detail: String },
    #[error("{detail}")]
    Reply { detail: String },
    #[error("there is no log to export")]
    NoLog,
    #[error("the log could not be written: {detail}")]
    Write { detail: String },
}

fn version_text((major, minor): (u32, u32)) -> String {
    format!("{major}.{minor}")
}

impl From<PythonError> for CommandError {
    fn from(error: PythonError) -> Self {
        match error {
            PythonError::Missing => CommandError::PythonMissing,
            PythonError::TooOld(version) => CommandError::PythonTooOld {
                version: version_text(version),
            },
        }
    }
}

impl From<ReplyError> for CommandError {
    fn from(error: ReplyError) -> Self {
        CommandError::Reply {
            detail: error.to_string(),
        }
    }
}

/// The current run, or the last one until the next starts (its log can still be exported).
#[derive(Default)]
struct AppState {
    run: Mutex<Option<Arc<dyn Run>>>,
    /// The last install, whose log goes into the report of the diagnostics run after it.
    install: Mutex<Option<Arc<dyn Run>>>,
}

impl AppState {
    /// Calls `action` on the run with the lock released: [`Run::shutdown`] can wait minutes, and
    /// the close handler and the other commands run on the main thread meanwhile.
    fn with_run<T>(&self, action: impl FnOnce(&(dyn Run + 'static)) -> T) -> Option<T> {
        let run = lock(&self.run).clone();
        run.as_deref().map(action)
    }

    /// The last run's log, under `summary`. A summary makes it the report of the diagnostics: the log
    /// of the install before them comes last. None before any run.
    fn report(&self, summary: Vec<String>) -> Option<Vec<String>> {
        let run = lock(&self.run).clone()?;
        let install = lock(&self.install)
            .clone()
            .filter(|install| !summary.is_empty() && !Arc::ptr_eq(install, &run));
        let mut lines = summary;
        lines.extend(run.log());
        if let Some(install) = install {
            lines.extend([String::new(), "Log of the last install".into()]);
            lines.extend(install.log());
        }
        Some(lines)
    }

    fn is_running(&self) -> bool {
        self.with_run(Run::is_running).unwrap_or(false)
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|e| e.into_inner())
}

/// The Python that runs `script`, which must be a file.
fn python_for(script: &Path) -> Result<locate::Python, CommandError> {
    if !script.is_file() {
        return Err(CommandError::ScriptMissing {
            path: script.display().to_string(),
        });
    }
    Ok(find_python(bundle_root(script))?)
}

/// The one place that picks what installs: swap it for hng-core when it can. `script` is the
/// install_hub.py the window runs; a remote is installed by the install_remote.py of its bundle,
/// with the same Python.
fn installer(script: PathBuf, options: &StartOptions) -> Result<Box<dyn Installer>, CommandError> {
    let python = python_for(&script)?;
    let bundle = bundle_root(&script).map(Path::to_path_buf);
    let script = match options {
        StartOptions::Hub { .. } => script,
        StartOptions::Remote { .. } => remote_beside(&script, bundle.as_deref())?,
        StartOptions::Diagnose { .. } => {
            diagnose_script(&script).map_err(|path| CommandError::ScriptMissing {
                path: path.display().to_string(),
            })?
        }
    };
    Ok(Box::new(ProcessInstaller::new(Launch::python(
        &python,
        &script,
        bundle.as_deref(),
        options,
    ))))
}

/// The install_remote.py of `bundle`, the bundle of the install_hub.py `script`.
fn remote_beside(script: &Path, bundle: Option<&Path>) -> Result<PathBuf, CommandError> {
    bundle
        .ok_or_else(|| script.to_path_buf())
        .and_then(remote_script)
        .map_err(|path| CommandError::ScriptMissing {
            path: path.display().to_string(),
        })
}

// The Python lookup starts processes: off the main thread, as `start` and `quit`.
#[tauri::command(async)]
fn setup() -> Setup {
    let script = script_beside_app();
    let bundle = script.as_deref().and_then(bundle_root);
    let python = PythonStatus::of(find_python(bundle), bundle);
    Setup {
        script,
        python,
        stop_mode: StopMode::CURRENT,
    }
}

/// Starts the installer with what the window chose (see [`StartOptions`]).
#[tauri::command(async)]
fn start(
    state: State<'_, AppState>,
    script: PathBuf,
    options: StartOptions,
    on_output: Channel<Output>,
) -> Result<(), CommandError> {
    let mut current = lock(&state.run);
    if current.as_deref().is_some_and(Run::is_running) {
        return Err(CommandError::Busy);
    }
    let run = installer(script, &options)?
        .start(Box::new(move |output| {
            // The window may be gone while the run ends: nothing is left to tell.
            let _ = on_output.send(output);
        }))
        .map_err(|error| CommandError::Spawn {
            detail: error.to_string(),
        })?;
    let run: Arc<dyn Run> = Arc::from(run);
    if !matches!(options, StartOptions::Diagnose { .. }) {
        *lock(&state.install) = Some(Arc::clone(&run));
    }
    *current = Some(run);
    Ok(())
}

/// Repairs a Hub in USB recovery (U-Boot-NG in fastboot) with the Linux 6.18 system of the release
/// of the install_hub.py `script`; its outputs are those of [`start`].
#[tauri::command(async)]
fn start_recovery(
    state: State<'_, AppState>,
    script: PathBuf,
    on_output: Channel<Output>,
) -> Result<(), CommandError> {
    let mut current = state.run.lock().unwrap_or_else(|e| e.into_inner());
    if current.as_deref().is_some_and(Run::is_running) {
        return Err(CommandError::Busy);
    }
    let installer = recovery::RecoveryInstaller::new(
        recovery::images_beside(&script),
        Arc::new(recovery::RealHardware),
        recovery::Timing::REAL,
    )
    .with_remote_images(recovery::remote_images_beside(&script));
    let run = installer
        .start(Box::new(move |output| {
            let _ = on_output.send(output);
        }))
        .map_err(|error| CommandError::Spawn {
            detail: error.to_string(),
        })?;
    *current = Some(Arc::from(run));
    Ok(())
}

/// The Hubs on the network (`install_hub.py --discover`): read-only, and apart from the run, so it
/// never makes a start busy.
#[tauri::command(async)]
fn discover(script: PathBuf) -> Result<Vec<HubEvent>, CommandError> {
    let launch = Launch::discover(&python_for(&script)?, &script);
    runner::discover(&launch, DISCOVER_TIMEOUT).map_err(|error| CommandError::Spawn {
        detail: error.to_string(),
    })
}

/// Whether a Harmony Hub is on USB (`install_remote.py --usb-state` of the bundle of `script`): the
/// cable screen then says to unplug it. Read-only, apart from the run.
#[tauri::command(async)]
fn usb_state(script: PathBuf) -> Result<bool, CommandError> {
    let python = python_for(&script)?;
    let bundle = bundle_root(&script);
    let launch = Launch::usb_state(&python, &remote_beside(&script, bundle)?, bundle);
    runner::usb_state(&launch, USB_STATE_TIMEOUT)
        .map(|usb| usb.is_some_and(|usb| usb.hub))
        .map_err(|error| CommandError::Spawn {
            detail: error.to_string(),
        })
}

#[tauri::command]
fn answer(state: State<'_, AppState>, reply: Reply) -> Result<(), CommandError> {
    state
        .with_run(|run| run.answer(&reply))
        .unwrap_or(Err(ReplyError::NotRunning))
        .map_err(CommandError::from)
}

#[tauri::command]
fn cancel(state: State<'_, AppState>) {
    state.with_run(Run::cancel);
}

/// Skips the backup the run is taking: its tool asks first when no other is on the computer.
#[tauri::command]
fn skip_backup(state: State<'_, AppState>) -> Result<(), CommandError> {
    state
        .with_run(Run::skip_backup)
        .unwrap_or(Ok(()))
        .map_err(|error| CommandError::Write {
            detail: error.to_string(),
        })
}

/// Writes the last run's log to `path` (see [`AppState::report`]).
#[tauri::command]
fn export_log(
    state: State<'_, AppState>,
    path: PathBuf,
    summary: Vec<String>,
) -> Result<(), CommandError> {
    let lines = state.report(summary).ok_or(CommandError::NoLog)?;
    let mut text = lines.join("\n");
    text.push('\n');
    std::fs::write(&path, text).map_err(|error| CommandError::Write {
        detail: error.to_string(),
    })
}

/// Closes the app once the UI has confirmed it. A run is stopped first and waited for (up to
/// [`runner::GRACE`], longer while the Linux 6.18 system is written): killed at once,
/// install_hub.py could not stop the running tool cleanly nor write its result.
#[tauri::command(async)]
fn quit(app: tauri::AppHandle) {
    app.state::<AppState>().with_run(Run::shutdown);
    app.exit(0);
}

/// Event the UI gets when the window is closed during a run: it asks before stopping it.
pub const CLOSE_REQUESTED: &str = "close-requested";

/// The menu item that replaces the standard Quit of the macOS app menu, which ends the app
/// without closing its window, so without the "Stop the install?" question.
#[cfg(target_os = "macos")]
const QUIT_MENU_ITEM: &str = "quit";

/// Tauri's standard menu, with a Quit that closes the window instead.
#[cfg(target_os = "macos")]
fn macos_menu(app: &tauri::AppHandle) -> tauri::Result<tauri::menu::Menu<tauri::Wry>> {
    use tauri::menu::{Menu, MenuItem, MenuItemKind};
    let menu = Menu::default(app)?;
    let app_menu = match menu.items()?.into_iter().next() {
        Some(MenuItemKind::Submenu(app_menu)) => Some(app_menu),
        _ => None,
    };
    // Found by its text: muda tells no other way which predefined item it is.
    let quit = match &app_menu {
        Some(app_menu) => app_menu.items()?.iter().position(|item| {
            matches!(item, MenuItemKind::Predefined(item) if item.text().is_ok_and(|text| text.contains("Quit")))
        }),
        None => None,
    };
    match app_menu.zip(quit) {
        Some((app_menu, position)) => {
            app_menu.remove_at(position)?;
            let text = format!("Quit {}", app.package_info().name);
            let item = MenuItem::with_id(app, QUIT_MENU_ITEM, text, true, Some("CmdOrCtrl+Q"))?;
            app_menu.insert(&item, position)?;
        }
        None => eprintln!("the app menu has no Quit item: Cmd+Q ends the app without asking"),
    }
    Ok(menu)
}

pub fn run() {
    let builder = tauri::Builder::default();
    #[cfg(target_os = "macos")]
    let builder = builder.menu(macos_menu).on_menu_event(|app, event| {
        if event.id() == QUIT_MENU_ITEM {
            for window in app.webview_windows().into_values() {
                let _ = window.close();
            }
        }
    });
    let app = builder
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .manage(AppState::default())
        .invoke_handler(tauri::generate_handler![
            setup,
            start,
            start_recovery,
            discover,
            usb_state,
            answer,
            cancel,
            skip_backup,
            export_log,
            quit
        ])
        .on_window_event(|window, event| {
            if let WindowEvent::CloseRequested { api, .. } = event {
                if window.state::<AppState>().is_running() {
                    api.prevent_close();
                    let _ = window.emit(CLOSE_REQUESTED, ());
                }
            }
        })
        .build(tauri::generate_context!())
        .expect("the installer window can be created");
    // The Dock's Quit and a log-out still end the app without asking: the run is stopped then.
    app.run(|handle, event| {
        if let RunEvent::Exit = event {
            handle.state::<AppState>().with_run(Run::shutdown);
        }
    });
}

#[cfg(test)]
mod tests {
    use std::sync::mpsc::{channel, Receiver, Sender};
    use std::thread;
    use std::time::Duration;

    use super::*;

    /// A run whose shutdown lasts until the test ends it.
    struct SlowShutdown {
        started: Sender<()>,
        end: Mutex<Receiver<()>>,
    }

    impl Run for SlowShutdown {
        fn answer(&self, _: &Reply) -> Result<(), ReplyError> {
            Ok(())
        }
        fn cancel(&self) {}
        fn skip_backup(&self) -> std::io::Result<()> {
            Ok(())
        }
        fn shutdown(&self) {
            self.started.send(()).unwrap();
            let _ = self.end.lock().unwrap().recv();
        }
        fn is_running(&self) -> bool {
            true
        }
        fn log(&self) -> Vec<String> {
            vec!["line".into()]
        }
    }

    #[test]
    fn says_whether_the_python_is_the_bundles() {
        let bundle = Path::new("/b");
        let python = |program: PathBuf| {
            Ok(locate::Python {
                program,
                args: Vec::new(),
                version: (3, 13),
            })
        };
        let status = |found| serde_json::to_value(PythonStatus::of(found, Some(bundle))).unwrap();
        assert_eq!(
            status(python(bundled_python(bundle))),
            serde_json::json!({ "status": "found", "version": "3.13", "bundled": true })
        );
        assert_eq!(
            status(python(PathBuf::from("/usr/bin/python3")))["bundled"],
            false
        );
        let unbundled = PythonStatus::of(python(bundled_python(bundle)), None);
        assert_eq!(serde_json::to_value(unbundled).unwrap()["bundled"], false);
        assert_eq!(
            status(Err(PythonError::TooOld((3, 12)))),
            serde_json::json!({ "status": "too_old", "version": "3.12" })
        );
    }

    /// An ended run with one log line.
    struct Ended(&'static str);

    impl Run for Ended {
        fn answer(&self, _: &Reply) -> Result<(), ReplyError> {
            Err(ReplyError::NotRunning)
        }
        fn cancel(&self) {}
        fn skip_backup(&self) -> std::io::Result<()> {
            Ok(())
        }
        fn shutdown(&self) {}
        fn is_running(&self) -> bool {
            false
        }
        fn log(&self) -> Vec<String> {
            vec![self.0.into()]
        }
    }

    #[test]
    fn a_report_keeps_the_log_of_the_install_before_it() {
        let state = AppState::default();
        assert_eq!(state.report(Vec::new()), None);
        let install: Arc<dyn Run> = Arc::new(Ended("install"));
        *lock(&state.install) = Some(Arc::clone(&install));
        *lock(&state.run) = Some(install);
        assert_eq!(state.report(Vec::new()).unwrap(), ["install"]);

        *lock(&state.run) = Some(Arc::new(Ended("diagnostics")));
        assert_eq!(
            state.report(vec!["[ok] hub.ssh".into()]).unwrap(),
            [
                "[ok] hub.ssh",
                "diagnostics",
                "",
                "Log of the last install",
                "install"
            ]
        );
    }

    #[test]
    fn answers_the_window_while_a_run_is_shut_down() {
        let (started, shutting_down) = channel();
        let (end, ended) = channel();
        let state = Arc::new(AppState::default());
        *state.run.lock().unwrap() = Some(Arc::new(SlowShutdown {
            started,
            end: Mutex::new(ended),
        }));
        let quit = {
            let state = Arc::clone(&state);
            thread::spawn(move || state.with_run(Run::shutdown))
        };
        shutting_down.recv().unwrap();

        // The close handler and the main-thread commands, from another thread: a lock held by
        // the shutdown would block them until it ends.
        let (answer, answered) = channel();
        {
            let state = Arc::clone(&state);
            thread::spawn(move || answer.send((state.is_running(), state.with_run(Run::log))));
        }
        let reply = answered.recv_timeout(Duration::from_secs(5));
        end.send(()).unwrap();
        quit.join().unwrap();
        assert_eq!(reply, Ok((true, Some(vec!["line".to_string()]))));
    }
}
