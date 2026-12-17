//! The graphical Hub installer: a window over `install_hub.py --json`.
//!
//! The app is a thin shell: [`locate`] finds the script and Python, [`runner`] runs it and reads
//! its events ([`contract`]), and the commands below hand them to the UI through a channel.

pub mod contract;
pub mod locate;
pub mod runner;
pub mod session;

use std::path::PathBuf;
use std::sync::Mutex;

use serde::Serialize;
use tauri::ipc::Channel;
use tauri::{Emitter, Manager, RunEvent, State, WindowEvent};

use contract::{Reply, ReplyError};
use locate::{find_python, find_script, AppImage, PythonError, SCRIPT_ENV};
use runner::{Installer, Launch, Output, ProcessInstaller, Run, StartOptions};

/// What the start screen needs to know.
#[derive(Debug, Serialize)]
pub struct Setup {
    /// The script found next to the app, if any.
    script: Option<PathBuf>,
    python: PythonStatus,
}

#[derive(Debug, Serialize)]
#[serde(tag = "status", rename_all = "snake_case")]
enum PythonStatus {
    Found { version: String },
    Missing,
    TooOld { version: String },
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
    run: Mutex<Option<Box<dyn Run>>>,
}

impl AppState {
    fn with_run<T>(&self, action: impl FnOnce(&(dyn Run + 'static)) -> T) -> Option<T> {
        let run = self.run.lock().unwrap_or_else(|e| e.into_inner());
        run.as_deref().map(action)
    }

    fn is_running(&self) -> bool {
        self.with_run(Run::is_running).unwrap_or(false)
    }
}

/// The one place that picks what installs: swap it for hng-core when it can.
fn installer(script: PathBuf, options: &StartOptions) -> Result<Box<dyn Installer>, CommandError> {
    if !script.is_file() {
        return Err(CommandError::ScriptMissing {
            path: script.display().to_string(),
        });
    }
    let python = find_python()?;
    Ok(Box::new(ProcessInstaller::new(Launch::python(
        &python, &script, options,
    ))))
}

// The Python lookup starts processes: off the main thread, as `start` and `quit`.
#[tauri::command(async)]
fn setup() -> Setup {
    let script = std::env::var_os(SCRIPT_ENV).map(PathBuf::from).or_else(|| {
        let file = std::env::var_os("APPIMAGE").map(PathBuf::from);
        let mount = std::env::var_os("APPDIR").map(PathBuf::from);
        let appimage = file
            .as_deref()
            .zip(mount.as_deref())
            .map(|(file, mount)| AppImage { file, mount });
        std::env::current_exe()
            .ok()
            .and_then(|exe| find_script(&exe, appimage))
    });
    let python = match find_python() {
        Ok(python) => PythonStatus::Found {
            version: version_text(python.version),
        },
        Err(PythonError::Missing) => PythonStatus::Missing,
        Err(PythonError::TooOld(version)) => PythonStatus::TooOld {
            version: version_text(version),
        },
    };
    Setup { script, python }
}

/// Starts the installer with what the window chose (see [`StartOptions`]).
#[tauri::command(async)]
fn start(
    state: State<'_, AppState>,
    script: PathBuf,
    options: StartOptions,
    on_output: Channel<Output>,
) -> Result<(), CommandError> {
    let mut current = state.run.lock().unwrap_or_else(|e| e.into_inner());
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
    *current = Some(run);
    Ok(())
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

#[tauri::command]
fn export_log(state: State<'_, AppState>, path: PathBuf) -> Result<(), CommandError> {
    let lines = state.with_run(Run::log).ok_or(CommandError::NoLog)?;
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

pub fn run() {
    let app = tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .manage(AppState::default())
        .invoke_handler(tauri::generate_handler![
            setup, start, answer, cancel, export_log, quit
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
    app.run(|handle, event| {
        if let RunEvent::Exit = event {
            handle.state::<AppState>().with_run(Run::shutdown);
        }
    });
}
