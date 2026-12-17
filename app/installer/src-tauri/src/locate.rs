//! Finds `install_hub.py` and a Python able to run it.
//!
//! The release bundle holds the script in `tools/`. The app looks for it only where a bundle puts
//! it: beside the app, one folder up, beside a macOS `.app`, or beside an AppImage. It never climbs
//! further, into folders other users can write to (`/tmp`, `C:\`). The user can also pick it.

use std::path::{Path, PathBuf};
use std::process::Command;

/// The name of the installer script.
pub const SCRIPT_NAME: &str = "install_hub.py";

/// The oldest Python the host tools run on (README, "Host tools").
pub const MIN_PYTHON: (u32, u32) = (3, 13);

/// Development and tests: a script to use instead of looking for one.
pub const SCRIPT_ENV: &str = "HNG_INSTALL_HUB_SCRIPT";

/// The script next to the app: `tools/install_hub.py` or `install_hub.py` in the app's folder,
/// its parent, or the folder that holds the macOS `.app`. When the app runs from an AppImage, the
/// AppImage file's folder counts instead of the mount the binary runs from.
/// An AppImage, from its runtime's `$APPIMAGE` and `$APPDIR`.
#[derive(Debug, Clone, Copy)]
pub struct AppImage<'a> {
    /// The AppImage file.
    pub file: &'a Path,
    /// Where it is mounted.
    pub mount: &'a Path,
}

pub fn find_script(app: &Path, appimage: Option<AppImage>) -> Option<PathBuf> {
    // $APPIMAGE is inherited by whatever an AppImage starts: it only counts for this app's own.
    let own = appimage.filter(|appimage| app.starts_with(appimage.mount));
    let start = own.map_or(app, |appimage| appimage.file);
    let folder = start.parent()?;
    let bundle_holder = start
        .ancestors()
        .find(|path| path.extension().is_some_and(|extension| extension == "app"))
        .and_then(Path::parent);
    [Some(folder), folder.parent(), bundle_holder]
        .into_iter()
        .flatten()
        .flat_map(|folder| {
            [
                folder.join("tools").join(SCRIPT_NAME),
                folder.join(SCRIPT_NAME),
            ]
        })
        .find(|candidate| candidate.is_file())
}

/// A Python interpreter: the program and the arguments that come before the script.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Python {
    pub program: PathBuf,
    pub args: Vec<String>,
    pub version: (u32, u32),
}

/// Why no Python was found.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum PythonError {
    #[error("Python 3 was not found")]
    Missing,
    #[error("Python {}.{} is too old: the installer needs {}.{} or newer", .0.0, .0.1, MIN_PYTHON.0, MIN_PYTHON.1)]
    TooOld((u32, u32)),
}

/// The `major.minor` of a `python --version` output such as `Python 3.13.1`.
pub fn parse_version(output: &str) -> Option<(u32, u32)> {
    let rest = output.trim().strip_prefix("Python ")?;
    let mut parts = rest.split('.');
    let major = parts.next()?.parse().ok()?;
    // The minor version may run into a pre-release tag: 3.15a1.
    let minor = parts.next()?;
    let digits = minor
        .find(|c: char| !c.is_ascii_digit())
        .unwrap_or(minor.len());
    let minor = minor[..digits].parse().ok()?;
    Some((major, minor))
}

/// The interpreters to try, best first. A desktop app does not get the shell's PATH on macOS,
/// so the usual install folders come before the bare names.
pub fn candidates() -> Vec<(PathBuf, Vec<String>)> {
    let names: &[&str] = if cfg!(windows) {
        &["py", "python", "python3"]
    } else {
        &["python3.14", "python3.13", "python3"]
    };
    let mut list: Vec<(PathBuf, Vec<String>)> = Vec::new();
    if cfg!(target_os = "macos") {
        for folder in [
            "/opt/homebrew/bin",
            "/usr/local/bin",
            "/Library/Frameworks/Python.framework/Versions/Current/bin",
        ] {
            list.push((Path::new(folder).join("python3"), Vec::new()));
        }
    }
    if cfg!(unix) {
        // uv python install puts its interpreters here.
        if let Some(home) = std::env::var_os("HOME") {
            for name in ["python3.14", "python3.13"] {
                list.push((Path::new(&home).join(".local/bin").join(name), Vec::new()));
            }
        }
    }
    for name in names {
        if *name == "python3" && !bare_python3_runs() {
            continue;
        }
        let args = if *name == "py" {
            vec!["-3".to_string()]
        } else {
            Vec::new()
        };
        list.push((PathBuf::from(name), args));
    }
    list
}

/// A bare `python3` from a macOS desktop app is `/usr/bin/python3`, which on a Mac without the
/// Command Line Tools opens Apple's install dialog instead of running: ask `xcode-select` first.
fn bare_python3_runs() -> bool {
    !cfg!(target_os = "macos")
        || Command::new("/usr/bin/xcode-select")
            .arg("-p")
            .output()
            .is_ok_and(|output| output.status.success())
}

/// The first candidate new enough, using `version_of` to ask each one its version.
pub fn pick_python(
    candidates: Vec<(PathBuf, Vec<String>)>,
    version_of: impl Fn(&Path, &[String]) -> Option<(u32, u32)>,
) -> Result<Python, PythonError> {
    let mut newest_too_old: Option<(u32, u32)> = None;
    for (program, args) in candidates {
        let Some(version) = version_of(&program, &args) else {
            continue;
        };
        if version.0 == MIN_PYTHON.0 && version >= MIN_PYTHON {
            return Ok(Python {
                program,
                args,
                version,
            });
        }
        if version.0 == MIN_PYTHON.0 && newest_too_old.is_none_or(|newest| version > newest) {
            newest_too_old = Some(version);
        }
    }
    Err(newest_too_old.map_or(PythonError::Missing, PythonError::TooOld))
}

/// Runs `program args --version` and reads its version.
pub fn ask_version(program: &Path, args: &[String]) -> Option<(u32, u32)> {
    let mut command = Command::new(program);
    command.args(args).arg("--version");
    hide_console(&mut command);
    let output = command.output().ok()?;
    if !output.status.success() {
        return None;
    }
    // Python 2 printed its version on stderr.
    let text = String::from_utf8_lossy(&output.stdout).into_owned()
        + &String::from_utf8_lossy(&output.stderr);
    parse_version(&text)
}

/// The installed Python the installer runs on.
pub fn find_python() -> Result<Python, PythonError> {
    pick_python(candidates(), ask_version)
}

/// On Windows, a console program started by a windowed app would open a console window.
pub fn hide_console(command: &mut Command) {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    #[cfg(not(windows))]
    let _ = command;
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn bundle() -> tempfile::TempDir {
        let bundle = tempfile::tempdir().unwrap();
        fs::create_dir_all(bundle.path().join("tools")).unwrap();
        fs::write(bundle.path().join("tools").join(SCRIPT_NAME), "").unwrap();
        bundle
    }

    #[test]
    fn finds_the_script_in_the_bundle_tools() {
        let bundle = bundle();
        let script = bundle.path().join("tools").join(SCRIPT_NAME);
        let app = bundle
            .path()
            .join("Harmony-NG Installer.app/Contents/MacOS/hng-installer");
        assert_eq!(find_script(&app, None), Some(script.clone()));
        assert_eq!(
            find_script(&bundle.path().join("hng-installer"), None),
            Some(script.clone())
        );
        let one_down = bundle.path().join("installer").join("hng-installer");
        assert_eq!(find_script(&one_down, None), Some(script));
    }

    #[test]
    fn finds_the_script_beside_the_app() {
        let folder = tempfile::tempdir().unwrap();
        fs::write(folder.path().join(SCRIPT_NAME), "").unwrap();
        assert_eq!(
            find_script(&folder.path().join("hng-installer"), None),
            Some(folder.path().join(SCRIPT_NAME))
        );
    }

    #[test]
    fn does_not_climb_into_shared_folders() {
        // Scripts above the app's folder and its parent, as /tmp above an AppImage mount.
        let shared = tempfile::tempdir().unwrap();
        fs::write(shared.path().join(SCRIPT_NAME), "").unwrap();
        let app = shared.path().join(".mount_hng12345/usr/bin/hng-installer");
        assert_eq!(find_script(&app, None), None);
        let two_up = shared.path().join("usr/bin/hng-installer");
        assert_eq!(find_script(&two_up, None), None);
    }

    #[test]
    fn looks_beside_the_appimage_not_in_its_mount() {
        let shared = tempfile::tempdir().unwrap();
        fs::write(shared.path().join(SCRIPT_NAME), "").unwrap();
        let app = shared.path().join(".mount_hng12345/usr/bin/hng-installer");
        let bundle = bundle();
        let file = bundle.path().join("Harmony-NG_Installer.AppImage");
        let appimage = AppImage {
            file: &file,
            mount: &shared.path().join(".mount_hng12345"),
        };
        assert_eq!(
            find_script(&app, Some(appimage)),
            Some(bundle.path().join("tools").join(SCRIPT_NAME))
        );
        // Started by another AppImage, which left its own $APPIMAGE: the app's folder counts.
        let installed = shared.path().join("hng-installer");
        assert_eq!(
            find_script(&installed, Some(appimage)),
            Some(shared.path().join(SCRIPT_NAME))
        );
    }

    #[test]
    fn reads_python_versions() {
        assert_eq!(parse_version("Python 3.13.1\n"), Some((3, 13)));
        assert_eq!(parse_version("Python 3.14.0rc2"), Some((3, 14)));
        assert_eq!(parse_version("Python 3.15a1"), Some((3, 15)));
        assert_eq!(parse_version("Python 2.7.18"), Some((2, 7)));
        assert_eq!(parse_version("xcode-select: error"), None);
    }

    fn versions(
        table: &'static [(&'static str, (u32, u32))],
    ) -> impl Fn(&Path, &[String]) -> Option<(u32, u32)> {
        |program, _| {
            table
                .iter()
                .find(|(name, _)| Path::new(name) == program)
                .map(|(_, version)| *version)
        }
    }

    fn names(list: &[&str]) -> Vec<(PathBuf, Vec<String>)> {
        list.iter()
            .map(|n| (PathBuf::from(n), Vec::new()))
            .collect()
    }

    #[test]
    fn picks_the_first_python_new_enough() {
        let found = pick_python(
            names(&["missing", "old", "good", "newer"]),
            versions(&[("old", (3, 12)), ("good", (3, 13)), ("newer", (3, 14))]),
        );
        assert_eq!(found.unwrap().program, PathBuf::from("good"));
    }

    #[test]
    fn says_which_python_is_too_old() {
        let found = pick_python(
            names(&["a", "b", "c"]),
            versions(&[("a", (3, 11)), ("b", (3, 12)), ("c", (2, 7))]),
        );
        assert_eq!(found, Err(PythonError::TooOld((3, 12))));
        assert_eq!(
            pick_python(names(&["two"]), versions(&[("two", (2, 7))])),
            Err(PythonError::Missing)
        );
        assert_eq!(
            pick_python(names(&["x"]), versions(&[])),
            Err(PythonError::Missing)
        );
    }
}
