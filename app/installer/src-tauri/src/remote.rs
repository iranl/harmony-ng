//! Opens the remote tools in a terminal window.
//!
//! The remote tools ask questions on the console (the firmware update, typed confirmations) and
//! have no machine-readable mode, so the app does not drive them: it opens them in a terminal of
//! the system, in the release folder, with the Python it found. The tool and its path are never
//! put into a shell string: each argument is passed on its own, and on macOS AppleScript's
//! `quoted form` quotes them for the shell Terminal runs.

use std::ffi::{OsStr, OsString};
use std::io;
use std::path::{Path, PathBuf};
use std::process::Command;

use serde::{Deserialize, Serialize};

use crate::locate::{bundled_ssh, path_with, Python};

/// The remote tools the window offers, in the order a stock remote needs them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RemoteTool {
    /// `setup_remote.py`: roots the remote and backs it up.
    Root,
    /// `install_remote_kernel6.py`: the Linux 6.18 system the remote UI runs on.
    Kernel6,
    /// `deploy_remote.py`: installs or updates the remote UI.
    Deploy,
}

impl RemoteTool {
    /// Where the tool is in the release folder: the repository's layout first (a git checkout,
    /// and the app's CI builds), then the release's, which holds the remote bundle as it is in
    /// `remote/` (scripts/package_installer.py).
    pub fn candidates(self) -> &'static [&'static str] {
        match self {
            RemoteTool::Root => &["remote/setup_remote.py", "remote/tools/setup_remote.py"],
            RemoteTool::Kernel6 => &[
                "tools/install_remote_kernel6.py",
                "remote/tools/install_remote_kernel6.py",
            ],
            RemoteTool::Deploy => &["remote/deploy_remote.py"],
        }
    }
}

/// The tool in the release folder, or the first place it was looked for.
pub fn find_tool(release: &Path, tool: RemoteTool) -> Result<PathBuf, PathBuf> {
    let names = tool.candidates();
    names
        .iter()
        .map(|name| release.join(name))
        .find(|path| path.is_file())
        .ok_or_else(|| release.join(names[0]))
}

/// A tool to run: `python [python args] script` in `folder`, with `path_end` (the bundle's
/// OpenSSH, [`bundled_ssh`]) at the end of PATH.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ToolCommand {
    pub folder: PathBuf,
    pub python: PathBuf,
    /// The interpreter's own arguments: `-3` for `py`.
    pub python_args: Vec<String>,
    pub script: PathBuf,
    pub path_end: Option<PathBuf>,
}

impl ToolCommand {
    /// The tool `script` of the bundle `folder`.
    pub fn new(python: &Python, script: &Path, folder: &Path) -> Self {
        ToolCommand {
            folder: folder.to_path_buf(),
            python: python.program.clone(),
            python_args: python.args.clone(),
            script: script.to_path_buf(),
            path_end: bundled_ssh(folder),
        }
    }

    /// Python's arguments: its own (`-3`), then `extra`, then the script.
    fn args<'a>(&'a self, extra: &'a [&'a str]) -> impl Iterator<Item = OsString> + 'a {
        self.python_args
            .iter()
            .map(OsStr::new)
            .chain(extra.iter().map(OsStr::new))
            .chain([self.script.as_os_str()])
            .map(OsString::from)
    }
}

/// The systems the app is built for.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Os {
    Windows,
    MacOs,
    Linux,
}

impl Os {
    pub const CURRENT: Os = if cfg!(windows) {
        Os::Windows
    } else if cfg!(target_os = "macos") {
        Os::MacOs
    } else {
        Os::Linux
    };
}

/// A program that opens the terminal window.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TerminalLaunch {
    pub program: PathBuf,
    pub args: Vec<OsString>,
    pub folder: PathBuf,
    /// Windows: the program gets a console window of its own.
    pub new_console: bool,
    /// The program ends once the window is open, and its exit status says whether it opened
    /// (`osascript`). Terminals that run the tool themselves are not waited for.
    pub wait: bool,
}

/// Runs the tool given after the text and keeps the window open once it ends, so its last lines
/// stay readable: Windows consoles and most Linux terminals close when their program exits.
/// macOS does without it: `do script` types the command into Terminal's shell, which stays at
/// its prompt afterwards. `sys.argv[1]` is the text asking to press Enter, `sys.argv[2:]` the
/// script.
const KEEP_OPEN: &str = "import subprocess, sys
try:
    subprocess.call([sys.executable, *sys.argv[2:]])
except KeyboardInterrupt:
    pass
try:
    input(sys.argv[1])
except (EOFError, KeyboardInterrupt):
    pass
";

/// Asks Terminal for a new window running the command given as arguments: the folder first,
/// then the program and its arguments, each quoted by AppleScript for the shell.
const OPEN_IN_TERMINAL: &str = "on run argv
set command to \"cd \" & quoted form of item 1 of argv & \" &&\"
repeat with argument in items 2 thru -1 of argv
set command to command & \" \" & quoted form of argument
end repeat
tell application \"Terminal\"
activate
do script command
end tell
end run";

/// Linux terminals, best first: the program and the arguments that come before the command,
/// which follows as separate arguments. `{folder}` is replaced by the folder to open in (the
/// GNOME and KDE terminals start the command from their own server, not from the app's folder).
const LINUX_TERMINALS: &[(&str, &[&str])] = &[
    ("gnome-terminal", &["--working-directory={folder}", "--"]),
    ("konsole", &["--workdir", "{folder}", "-e"]),
    ("xfce4-terminal", &["--working-directory={folder}", "-x"]),
    ("mate-terminal", &["--working-directory={folder}", "-x"]),
    ("kitty", &["--directory", "{folder}"]),
    ("alacritty", &["--working-directory", "{folder}", "-e"]),
    ("wezterm", &["start", "--cwd", "{folder}", "--"]),
    ("foot", &["--working-directory={folder}"]),
    ("xterm", &["-e"]),
];

/// The terminal window that runs `command`, or None when no terminal is found. `find` looks a
/// program up by name (in PATH); `close_text` asks to press Enter once the tool has ended.
pub fn terminal_launch(
    os: Os,
    command: &ToolCommand,
    close_text: &str,
    find: impl Fn(&str) -> Option<PathBuf>,
) -> Option<TerminalLaunch> {
    // Python's arguments to run the tool through KEEP_OPEN.
    let keep_open = ["-c", KEEP_OPEN, close_text];
    let kept_open = || command.args(&keep_open);
    let launch = |program: PathBuf, args: Vec<OsString>| TerminalLaunch {
        program,
        args,
        folder: command.folder.clone(),
        new_console: os == Os::Windows,
        wait: os == Os::MacOs,
    };
    match os {
        Os::Windows => Some(launch(command.python.clone(), kept_open().collect())),
        Os::MacOs => {
            let mut args: Vec<OsString> = OPEN_IN_TERMINAL
                .lines()
                .flat_map(|line| ["-e", line])
                .map(OsString::from)
                .collect();
            args.push(command.folder.clone().into());
            args.push(command.python.clone().into());
            args.extend(command.args(&[]));
            Some(launch(PathBuf::from("/usr/bin/osascript"), args))
        }
        Os::Linux => LINUX_TERMINALS.iter().find_map(|(name, before)| {
            let program = find(name)?;
            let folder = command.folder.as_os_str();
            let mut args: Vec<OsString> = before
                .iter()
                .map(|arg| replace_folder(arg, folder))
                .collect();
            args.push(command.python.clone().into());
            args.extend(kept_open());
            Some(launch(program, args))
        }),
    }
}

fn replace_folder(arg: &str, folder: &OsStr) -> OsString {
    match arg.split_once("{folder}") {
        Some((before, after)) => {
            let mut out = OsString::from(before);
            out.push(folder);
            out.push(after);
            out
        }
        None => arg.into(),
    }
}

/// The command for the user to run in a terminal of their own, when none could be opened.
pub fn manual_command(os: Os, command: &ToolCommand) -> String {
    let quote = |text: &OsStr| match os {
        Os::Windows => windows_quote(&text.to_string_lossy()),
        Os::MacOs | Os::Linux => posix_quote(&text.to_string_lossy()),
    };
    let python = quote(command.python.as_os_str());
    let args: Vec<String> = command.args(&[]).map(|arg| quote(&arg)).collect();
    let run = [vec![python], args].concat();
    let cd = match os {
        Os::Windows => "cd /d",
        Os::MacOs | Os::Linux => "cd",
    };
    let mut lines = vec![format!("{cd} {}", quote(command.folder.as_os_str()))];
    if let Some(folder) = &command.path_end {
        let folder = folder.to_string_lossy();
        lines.push(match os {
            Os::Windows => format!("set \"PATH=%PATH%;{folder}\""),
            Os::MacOs | Os::Linux => format!("PATH=\"$PATH\":{}", posix_quote(&folder)),
        });
    }
    lines.push(run.join(" "));
    lines.join("\n")
}

/// Quotes for a POSIX shell, when the text needs it.
fn posix_quote(text: &str) -> String {
    let plain = !text.is_empty()
        && text
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || "-_./=:,+@%".contains(c));
    if plain {
        text.to_string()
    } else {
        format!("'{}'", text.replace('\'', r"'\''"))
    }
}

/// Quotes for the Windows command prompt, when the text needs it. Paths cannot hold `"`. A `%`
/// is left as it is: cmd would expand `%NAME%` in a pasted path, a folder name rare enough for
/// commands the user reads before running.
fn windows_quote(text: &str) -> String {
    let plain = !text.is_empty()
        && text
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || r"-_.\/:".contains(c));
    if plain {
        text.to_string()
    } else {
        format!("\"{text}\"")
    }
}

/// Finds `name` in the folders of `path` (a PATH value): an executable file.
pub fn find_in_path(name: &str, path: Option<&OsStr>) -> Option<PathBuf> {
    std::env::split_paths(path?)
        .filter(|folder| folder.is_absolute())
        .map(|folder| folder.join(name))
        .find(|candidate| is_executable(candidate))
}

fn is_executable(path: &Path) -> bool {
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        path.metadata()
            .is_ok_and(|meta| meta.is_file() && meta.permissions().mode() & 0o111 != 0)
    }
    #[cfg(not(unix))]
    {
        path.is_file()
    }
}

/// A change to the environment the terminal starts with.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EnvChange {
    Set(OsString, OsString),
    Remove(OsString),
}

/// Undoes what an AppImage's runtime set to point into its mount (`appdir`): the GTK, GIO,
/// library and Python variables of its `AppRun`, with which a terminal and the Python in it would
/// load the AppImage's libraries instead of the system's. A variable goes back to the value the
/// runtime kept (`APPRUN_ORIGINAL_<name>` or `<name>_ORIG`); without one, a list loses its
/// entries in the mount, and a variable left with none is removed.
pub fn appimage_env(appdir: &Path, vars: &[(OsString, OsString)]) -> Vec<EnvChange> {
    let kept = |name: &OsStr| {
        let name = name.to_string_lossy();
        let keys = [format!("APPRUN_ORIGINAL_{name}"), format!("{name}_ORIG")];
        vars.iter()
            .find(|(key, _)| keys.iter().any(|kept| key == kept.as_str()))
            .map(|(_, value)| value.clone())
    };
    vars.iter()
        .filter(|(_, value)| std::env::split_paths(value).any(|path| path.starts_with(appdir)))
        .map(|(name, value)| {
            let outside: Vec<PathBuf> = std::env::split_paths(value)
                .filter(|path| !path.starts_with(appdir))
                .collect();
            let restored = kept(name).or_else(|| {
                (!outside.is_empty())
                    .then(|| std::env::join_paths(outside).ok())
                    .flatten()
            });
            match restored.filter(|value| !value.is_empty()) {
                Some(value) => EnvChange::Set(name.clone(), value),
                None => EnvChange::Remove(name.clone()),
            }
        })
        .collect()
}

/// `env` with `path_end` at the end of PATH: of the PATH `env` sets already (an AppImage's
/// restored one), else of `path`, the app's. Nothing changes without `path_end`.
pub fn with_path_end(
    mut env: Vec<EnvChange>,
    path: Option<&OsStr>,
    path_end: Option<&Path>,
) -> Vec<EnvChange> {
    let Some(folder) = path_end else {
        return env;
    };
    let is_path = |change: &EnvChange| match change {
        EnvChange::Set(name, _) | EnvChange::Remove(name) => name == "PATH",
    };
    let base = match env.iter().position(is_path).map(|at| env.remove(at)) {
        Some(EnvChange::Set(_, value)) => Some(value),
        Some(EnvChange::Remove(_)) => None,
        None => path.map(OsStr::to_os_string),
    };
    env.push(EnvChange::Set(
        "PATH".into(),
        path_with(base.as_deref(), folder),
    ));
    env
}

/// Opens the terminal window, with `env` applied to what it inherits from the app.
pub fn open(launch: &TerminalLaunch, env: &[EnvChange]) -> io::Result<()> {
    let mut command = Command::new(&launch.program);
    command.args(&launch.args).current_dir(&launch.folder);
    for change in env {
        match change {
            EnvChange::Set(name, value) => command.env(name, value),
            EnvChange::Remove(name) => command.env_remove(name),
        };
    }
    #[cfg(windows)]
    if launch.new_console {
        use std::os::windows::process::CommandExt;
        const CREATE_NEW_CONSOLE: u32 = 0x0000_0010;
        command.creation_flags(CREATE_NEW_CONSOLE);
    }
    if !launch.wait {
        // The terminal runs on, and may outlive the app: reaped on a thread of its own, so no
        // zombie is left when it ends first.
        let mut child = command.spawn()?;
        std::thread::spawn(move || child.wait());
        return Ok(());
    }
    let output = command.output()?;
    if output.status.success() {
        return Ok(());
    }
    let detail = String::from_utf8_lossy(&output.stderr).trim().to_string();
    Err(io::Error::other(if detail.is_empty() {
        output.status.to_string()
    } else {
        detail
    }))
}

/// How the tool was started, for the window.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Opened {
    /// It runs in a terminal window.
    Terminal,
    /// No terminal could be opened: the user runs this command in one.
    Manual {
        command: String,
        /// Why the terminal did not open, when one was found.
        detail: Option<String>,
    },
}

/// Opens `command` in a terminal of `os`, or says what to run when none opens.
pub fn open_tool(
    os: Os,
    command: &ToolCommand,
    close_text: &str,
    find: impl Fn(&str) -> Option<PathBuf>,
    open: impl FnOnce(&TerminalLaunch) -> io::Result<()>,
) -> Opened {
    let manual = |detail: Option<String>| Opened::Manual {
        command: manual_command(os, command),
        detail,
    };
    match terminal_launch(os, command, close_text, find) {
        None => manual(None),
        Some(launch) => match open(&launch) {
            Ok(()) => Opened::Terminal,
            Err(error) => manual(Some(error.to_string())),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn os(args: &[OsString]) -> Vec<&str> {
        args.iter().map(|arg| arg.to_str().unwrap()).collect()
    }

    fn command() -> ToolCommand {
        ToolCommand {
            folder: PathBuf::from("/rel ease"),
            python: PathBuf::from("/py/python3"),
            python_args: Vec::new(),
            script: PathBuf::from(SCRIPT),
            path_end: None,
        }
    }

    const SCRIPT: &str = "/rel ease/remote/setup_remote.py";

    fn none(_: &str) -> Option<PathBuf> {
        None
    }

    #[test]
    fn finds_the_tools_in_either_layout() {
        let write = |root: &Path, names: &[&str]| {
            for name in names {
                let path = root.join(name);
                fs::create_dir_all(path.parent().unwrap()).unwrap();
                fs::write(path, "").unwrap();
            }
        };
        let tools = |root: &Path| {
            [RemoteTool::Root, RemoteTool::Kernel6, RemoteTool::Deploy].map(|tool| {
                find_tool(root, tool).map(|path| path.strip_prefix(root).unwrap().to_owned())
            })
        };
        // Nothing there: the first place looked at is named.
        let empty = tempfile::tempdir().unwrap();
        assert_eq!(
            find_tool(empty.path(), RemoteTool::Root),
            Err(empty.path().join("remote/setup_remote.py"))
        );
        // The release: the remote bundle as it is in remote/.
        let release = tempfile::tempdir().unwrap();
        write(
            release.path(),
            &[
                "remote/tools/setup_remote.py",
                "remote/tools/install_remote_kernel6.py",
                "remote/deploy_remote.py",
            ],
        );
        assert_eq!(
            tools(release.path()),
            [
                Ok("remote/tools/setup_remote.py".into()),
                Ok("remote/tools/install_remote_kernel6.py".into()),
                Ok("remote/deploy_remote.py".into()),
            ]
        );
        // The repository's layout comes first.
        write(
            release.path(),
            &["remote/setup_remote.py", "tools/install_remote_kernel6.py"],
        );
        assert_eq!(
            tools(release.path()),
            [
                Ok("remote/setup_remote.py".into()),
                Ok("tools/install_remote_kernel6.py".into()),
                Ok("remote/deploy_remote.py".into()),
            ]
        );
        // A folder of that name is not the tool.
        let other = tempfile::tempdir().unwrap();
        fs::create_dir_all(other.path().join("tools/install_remote_kernel6.py")).unwrap();
        assert!(find_tool(other.path(), RemoteTool::Kernel6).is_err());
    }

    #[test]
    fn builds_the_tool_command_with_the_interpreter_arguments() {
        let python = Python {
            program: PathBuf::from("py"),
            args: vec!["-3".into()],
            version: (3, 13),
        };
        let built = ToolCommand::new(&python, Path::new(SCRIPT), Path::new("/rel ease"));
        assert_eq!(built.python, PathBuf::from("py"));
        assert_eq!(built.python_args, ["-3"]);
        assert_eq!(built.script, PathBuf::from(SCRIPT));
        assert_eq!(built.folder, PathBuf::from("/rel ease"));
    }

    #[test]
    fn windows_opens_a_console_of_its_own_and_keeps_it_open() {
        let mut tool = command();
        tool.python = PathBuf::from("py");
        tool.python_args = vec!["-3".into()];
        let launch = terminal_launch(Os::Windows, &tool, "Press Enter", none).unwrap();
        assert_eq!(launch.program, PathBuf::from("py"));
        assert_eq!(
            os(&launch.args),
            ["-3", "-c", KEEP_OPEN, "Press Enter", SCRIPT]
        );
        assert!(launch.new_console);
        assert!(!launch.wait);
        assert_eq!(launch.folder, PathBuf::from("/rel ease"));
    }

    #[test]
    fn macos_asks_terminal_with_each_argument_apart() {
        let launch = terminal_launch(Os::MacOs, &command(), "unused", none).unwrap();
        assert_eq!(launch.program, PathBuf::from("/usr/bin/osascript"));
        let args = os(&launch.args);
        let lines = OPEN_IN_TERMINAL.lines().count();
        assert!(args[..2 * lines].chunks(2).all(|pair| pair[0] == "-e"));
        assert!(args[..2 * lines].contains(&"do script command"));
        // The folder, program and script follow as plain arguments, never inside the script.
        assert_eq!(&args[2 * lines..], ["/rel ease", "/py/python3", SCRIPT]);
        assert!(!OPEN_IN_TERMINAL.contains("rel ease"));
        assert!(launch.wait);
        assert!(!launch.new_console);
    }

    #[test]
    fn linux_uses_the_first_terminal_found() {
        let found = |name: &str| {
            ["konsole", "xterm"]
                .contains(&name)
                .then(|| PathBuf::from("/usr/bin").join(name))
        };
        let launch = terminal_launch(Os::Linux, &command(), "Bye", found).unwrap();
        assert_eq!(launch.program, PathBuf::from("/usr/bin/konsole"));
        assert_eq!(
            os(&launch.args),
            [
                "--workdir",
                "/rel ease",
                "-e",
                "/py/python3",
                "-c",
                KEEP_OPEN,
                "Bye",
                SCRIPT
            ]
        );
        assert!(!launch.wait);
        assert!(!launch.new_console);
    }

    #[test]
    fn linux_puts_the_folder_into_joined_options() {
        let found = |name: &str| (name == "gnome-terminal").then(|| PathBuf::from("/bin/gt"));
        let launch = terminal_launch(Os::Linux, &command(), "Bye", found).unwrap();
        assert_eq!(
            os(&launch.args)[..3],
            ["--working-directory=/rel ease", "--", "/py/python3"]
        );
        // xterm has no folder option: it starts in the launch folder.
        let found = |name: &str| (name == "xterm").then(|| PathBuf::from("/bin/xterm"));
        let launch = terminal_launch(Os::Linux, &command(), "Bye", found).unwrap();
        assert_eq!(os(&launch.args)[..2], ["-e", "/py/python3"]);
        assert_eq!(launch.folder, PathBuf::from("/rel ease"));
    }

    #[test]
    fn linux_without_a_terminal_opens_nothing() {
        assert_eq!(terminal_launch(Os::Linux, &command(), "Bye", none), None);
    }

    #[test]
    fn every_linux_terminal_gets_the_whole_command() {
        for (name, _) in LINUX_TERMINALS {
            let found = |n: &str| (n == *name).then(|| PathBuf::from(n));
            let launch = terminal_launch(Os::Linux, &command(), "Bye", found).unwrap();
            assert_eq!(launch.program, PathBuf::from(name));
            assert!(os(&launch.args).ends_with(&["/py/python3", "-c", KEEP_OPEN, "Bye", SCRIPT]));
        }
    }

    #[test]
    fn the_manual_command_quotes_what_the_shell_would_split() {
        let tool = ToolCommand {
            folder: PathBuf::from("/home/me/Harmony NG"),
            python: PathBuf::from("/usr/bin/python3"),
            python_args: Vec::new(),
            script: PathBuf::from("/home/me/Harmony NG/it's/setup_remote.py"),
            path_end: None,
        };
        assert_eq!(
            manual_command(Os::Linux, &tool),
            "cd '/home/me/Harmony NG'\n/usr/bin/python3 '/home/me/Harmony NG/it'\\''s/setup_remote.py'"
        );
        let tool = ToolCommand {
            folder: PathBuf::from(r"C:\Users\me\Harmony NG"),
            python: PathBuf::from("py"),
            python_args: vec!["-3".into()],
            script: PathBuf::from(r"C:\Users\me\Harmony NG\remote\setup_remote.py"),
            path_end: None,
        };
        assert_eq!(
            manual_command(Os::Windows, &tool),
            "cd /d \"C:\\Users\\me\\Harmony NG\"\npy -3 \"C:\\Users\\me\\Harmony NG\\remote\\setup_remote.py\""
        );
        assert_eq!(posix_quote(""), "''");
        assert_eq!(posix_quote("$(rm -rf ~)"), "'$(rm -rf ~)'");
        assert_eq!(windows_quote("a&b"), "\"a&b\"");
    }

    #[test]
    fn a_bundle_with_openssh_gives_it_to_the_tool() {
        let bundle = tempfile::tempdir().unwrap();
        let python = Python {
            program: "py".into(),
            args: Vec::new(),
            version: (3, 13),
        };
        let script = bundle.path().join("remote/deploy_remote.py");
        assert_eq!(
            ToolCommand::new(&python, &script, bundle.path()).path_end,
            None
        );
        fs::create_dir(bundle.path().join(crate::locate::BUNDLED_SSH)).unwrap();
        assert_eq!(
            ToolCommand::new(&python, &script, bundle.path()).path_end,
            Some(bundle.path().join(crate::locate::BUNDLED_SSH))
        );
    }

    #[test]
    fn the_manual_command_puts_the_bundled_ssh_in_path() {
        let tool = ToolCommand {
            folder: PathBuf::from(r"C:\Users\me\hng"),
            python: PathBuf::from(r"C:\Users\me\hng\python\python.exe"),
            python_args: Vec::new(),
            script: PathBuf::from(r"C:\Users\me\hng\remote\deploy_remote.py"),
            path_end: Some(PathBuf::from(r"C:\Users\me\hng\openssh")),
        };
        assert_eq!(
            manual_command(Os::Windows, &tool)
                .lines()
                .collect::<Vec<_>>(),
            [
                r"cd /d C:\Users\me\hng",
                r#"set "PATH=%PATH%;C:\Users\me\hng\openssh""#,
                r"C:\Users\me\hng\python\python.exe C:\Users\me\hng\remote\deploy_remote.py",
            ]
        );
        let tool = ToolCommand {
            path_end: Some(PathBuf::from("/b c/openssh")),
            ..command()
        };
        assert_eq!(
            manual_command(Os::Linux, &tool).lines().nth(1),
            Some(r#"PATH="$PATH":'/b c/openssh'"#)
        );
    }

    #[test]
    fn the_terminal_gets_the_bundled_ssh_last_in_path() {
        let ssh = PathBuf::from("/b/openssh");
        let path = std::env::join_paths([Path::new("/usr/bin")]).unwrap();
        let want = std::env::join_paths([Path::new("/usr/bin"), &ssh]).unwrap();
        // From the app's PATH.
        assert_eq!(
            with_path_end(Vec::new(), Some(&path), Some(&ssh)),
            [EnvChange::Set("PATH".into(), want.clone())]
        );
        // From the PATH an AppImage's restore sets; other changes kept.
        let other = EnvChange::Remove("GTK_PATH".into());
        let restored = vec![other.clone(), EnvChange::Set("PATH".into(), path.clone())];
        assert_eq!(
            with_path_end(restored, Some(OsStr::new("/appimage/usr/bin")), Some(&ssh)),
            [other.clone(), EnvChange::Set("PATH".into(), want)]
        );
        // A PATH the restore removes: the bundle's folder alone.
        assert_eq!(
            with_path_end(
                vec![EnvChange::Remove("PATH".into())],
                Some(&path),
                Some(&ssh)
            ),
            [EnvChange::Set("PATH".into(), ssh.clone().into_os_string())]
        );
        // No bundled OpenSSH: nothing changes.
        assert_eq!(
            with_path_end(vec![other.clone()], Some(&path), None),
            [other]
        );
    }

    #[test]
    fn finds_executables_in_path_only() {
        let folder = tempfile::tempdir().unwrap();
        let program = folder.path().join("konsole");
        fs::write(&program, "").unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let path = std::env::join_paths([folder.path()]).unwrap();
            // Not executable yet.
            assert_eq!(find_in_path("konsole", Some(&path)), None);
            fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
            assert_eq!(find_in_path("konsole", Some(&path)), Some(program.clone()));
            // A relative PATH entry is never searched: it would depend on the app's folder.
            let cwd = std::env::current_dir().unwrap();
            let up = "../".repeat(cwd.components().count());
            let relative = Path::new(&up).join(folder.path().strip_prefix("/").unwrap());
            assert!(relative.join("konsole").is_file());
            let path = std::env::join_paths([relative]).unwrap();
            assert_eq!(find_in_path("konsole", Some(&path)), None);
        }
        assert_eq!(find_in_path("konsole", None), None);
    }

    #[test]
    fn falls_back_to_the_manual_command() {
        let tool = command();
        let opened = open_tool(Os::Linux, &tool, "Bye", none, |_| unreachable!());
        assert_eq!(
            opened,
            Opened::Manual {
                command: manual_command(Os::Linux, &tool),
                detail: None
            }
        );
        let refused = open_tool(Os::MacOs, &tool, "Bye", none, |_| {
            Err(io::Error::other(
                "Not authorized to send Apple events to Terminal.",
            ))
        });
        assert_eq!(
            refused,
            Opened::Manual {
                command: manual_command(Os::MacOs, &tool),
                detail: Some("Not authorized to send Apple events to Terminal.".into())
            }
        );
        let opened = open_tool(Os::Windows, &tool, "Bye", none, |launch| {
            assert!(launch.new_console);
            Ok(())
        });
        assert_eq!(opened, Opened::Terminal);
    }

    #[cfg(unix)]
    #[test]
    fn waits_for_the_opener_and_reports_its_error() {
        let launch = |program: &str, args: &[&str], wait| TerminalLaunch {
            program: PathBuf::from(program),
            args: args.iter().map(OsString::from).collect(),
            folder: std::env::temp_dir(),
            new_console: false,
            wait,
        };
        assert!(open(&launch("/bin/sh", &["-c", "exit 0"], true), &[]).is_ok());
        let error = open(
            &launch("/bin/sh", &["-c", "echo refused >&2; exit 1"], true),
            &[],
        )
        .unwrap_err();
        assert_eq!(error.to_string(), "refused");
        let silent = open(&launch("/bin/sh", &["-c", "exit 3"], true), &[]).unwrap_err();
        assert!(silent.to_string().contains('3'));
        assert!(open(&launch("/nonexistent/terminal", &[], false), &[]).is_err());
    }

    #[cfg(unix)]
    fn vars(list: &[(&str, &str)]) -> Vec<(OsString, OsString)> {
        list.iter()
            .map(|(name, value)| (name.into(), value.into()))
            .collect()
    }

    #[cfg(unix)]
    #[test]
    fn undoes_what_the_appimage_runtime_set() {
        let appdir = Path::new("/tmp/.mount_hngX");
        let env = vars(&[
            ("HOME", "/home/me"),
            ("APPIMAGE", "/home/me/Harmony-NG.AppImage"),
            ("APPDIR", "/tmp/.mount_hngX"),
            (
                "GDK_PIXBUF_MODULE_FILE",
                "/tmp/.mount_hngX/usr/lib/loaders.cache",
            ),
            (
                "XDG_DATA_DIRS",
                "/tmp/.mount_hngX/usr/share:/usr/local/share:/usr/share",
            ),
            ("LD_LIBRARY_PATH", "/tmp/.mount_hngX/usr/lib"),
            ("APPRUN_ORIGINAL_LD_LIBRARY_PATH", "/opt/lib"),
            ("PYTHONHOME", "/tmp/.mount_hngX/usr"),
            ("PYTHONHOME_ORIG", ""),
            ("GTK_PATH", "/tmp/.mount_hngX/usr/lib/gtk-3.0"),
            ("GTK_PATH_ORIG", "/usr/lib/gtk-3.0"),
            ("PATH", "/usr/bin:/bin"),
        ]);
        let set = |name: &str, value: &str| EnvChange::Set(name.into(), value.into());
        let remove = |name: &str| EnvChange::Remove(name.into());
        assert_eq!(
            appimage_env(appdir, &env),
            [
                remove("APPDIR"),
                remove("GDK_PIXBUF_MODULE_FILE"),
                set("XDG_DATA_DIRS", "/usr/local/share:/usr/share"),
                set("LD_LIBRARY_PATH", "/opt/lib"),
                remove("PYTHONHOME"),
                set("GTK_PATH", "/usr/lib/gtk-3.0"),
            ]
        );
        // A path that only starts with the same letters is not in the mount.
        let near = vars(&[("GIO_MODULE_DIR", "/tmp/.mount_hngXY/gio")]);
        assert_eq!(appimage_env(appdir, &near), []);
    }

    #[cfg(unix)]
    #[test]
    fn opens_with_the_environment_changes() {
        std::env::set_var("HNG_TEST_REMOVED", "mount");
        let launch = TerminalLaunch {
            program: PathBuf::from("/bin/sh"),
            args: vec![
                "-c".into(),
                r#"test -z "${HNG_TEST_REMOVED+set}" && test "$HNG_TEST_SET" = system"#.into(),
            ],
            folder: std::env::temp_dir(),
            new_console: false,
            wait: true,
        };
        assert!(open(&launch, &[]).is_err());
        let env = [
            EnvChange::Remove("HNG_TEST_REMOVED".into()),
            EnvChange::Set("HNG_TEST_SET".into(), "system".into()),
        ];
        assert!(open(&launch, &env).is_ok());
    }

    /// The app's children that have ended and were not waited for.
    #[cfg(unix)]
    fn zombie_children() -> usize {
        let ps = Command::new("ps")
            .args(["-A", "-o", "ppid=,stat="])
            .output()
            .unwrap();
        let me = std::process::id().to_string();
        String::from_utf8_lossy(&ps.stdout)
            .lines()
            .filter_map(|line| line.trim().split_once(char::is_whitespace))
            .filter(|(ppid, stat)| ppid.trim() == me && stat.trim().starts_with('Z'))
            .count()
    }

    #[cfg(unix)]
    #[test]
    fn reaps_a_terminal_that_ends_first() {
        let launch = TerminalLaunch {
            program: PathBuf::from("/bin/sh"),
            args: vec!["-c".into(), "exit 0".into()],
            folder: std::env::temp_dir(),
            new_console: false,
            wait: false,
        };
        open(&launch, &[]).unwrap();
        let reaped = (0..50).any(|_| {
            std::thread::sleep(std::time::Duration::from_millis(40));
            zombie_children() == 0
        });
        assert!(reaped, "the ended terminal was left as a zombie");
    }
}
