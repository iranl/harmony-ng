//! The graphical Hub installer: a window over `install_hub.py --json`.
//!
//! The app is a thin shell: [`locate`] finds the script and Python, [`runner`] runs it and reads
//! its events ([`contract`]), and the commands below hand them to the UI through a channel.
//! [`remote`] opens the remote tools in a terminal window once the Hub is done.

pub mod contract;
pub mod locate;
pub mod remote;
pub mod runner;
pub mod session;

use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use serde::Serialize;
use tauri::ipc::Channel;
use tauri::{Emitter, Manager, RunEvent, State, WindowEvent};

use contract::{Reply, ReplyError};
use locate::{find_python, find_script, AppImage, PythonError, SCRIPT_ENV};
use remote::{
    appimage_env, find_in_path, find_tool, release_folder, Opened, Os, RemoteTool, ToolCommand,
};
use runner::{Installer, Launch, Output, ProcessInstaller, Run, StartOptions, StopMode};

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
    run: Mutex<Option<Arc<dyn Run>>>,
}

impl AppState {
    /// Calls `action` on the run with the lock released: [`Run::shutdown`] can wait minutes, and
    /// the close handler and the other commands run on the main thread meanwhile.
    fn with_run<T>(&self, action: impl FnOnce(&(dyn Run + 'static)) -> T) -> Option<T> {
        let run = self.run.lock().unwrap_or_else(|e| e.into_inner()).clone();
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
    *current = Some(Arc::from(run));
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

/// Opens a remote tool in a terminal window, from the release folder of `hub_script` (the
/// install_hub.py the window runs). `close_text` asks to press Enter once the tool has ended.
#[tauri::command(async)]
fn open_remote_tool(
    tool: RemoteTool,
    hub_script: PathBuf,
    close_text: String,
) -> Result<Opened, CommandError> {
    let script_missing = |path: PathBuf| CommandError::ScriptMissing {
        path: path.display().to_string(),
    };
    let release = release_folder(&hub_script).ok_or_else(|| script_missing(hub_script.clone()))?;
    let script = find_tool(release, tool).map_err(script_missing)?;
    let command = ToolCommand::new(&find_python()?, &script, release);
    let path = std::env::var_os("PATH");
    // Started from an AppImage: the terminal gets the system's libraries back.
    let appdir = std::env::var_os("APPIMAGE").and(std::env::var_os("APPDIR"));
    let env = appdir.map_or_else(Vec::new, |appdir| {
        appimage_env(Path::new(&appdir), &std::env::vars_os().collect::<Vec<_>>())
    });
    Ok(remote::open_tool(
        Os::CURRENT,
        &command,
        &close_text,
        |name| find_in_path(name, path.as_deref()),
        |launch| remote::open(launch, &env),
    ))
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
            answer,
            cancel,
            export_log,
            open_remote_tool,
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
