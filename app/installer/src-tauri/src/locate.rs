//! Finds `install_hub.py`, `install_remote.py` beside it, and a Python able to run them.
//!
//! The release bundle holds the script in `tools/`. The app looks for it only where a bundle puts
//! it: in the macOS app's `Contents/Resources/harmony-ng`, beside the app, one folder up, beside a
//! macOS `.app`, or beside an AppImage. It never climbs further, into folders other users can write
//! to (`/tmp`, `C:\`). The user can also pick it.
//!
//! The folder that holds `tools/` is the bundle ([`bundle_root`]). The installer archives carry a
//! Python in its `python/` folder, which comes before an installed one ([`find_python`]).

use std::ffi::{OsStr, OsString};
use std::path::{Path, PathBuf};
use std::process::Command;

use crate::bundle_copy::{writable_copy, MACOS_DATA};

/// The name of the installer script.
pub const SCRIPT_NAME: &str = "install_hub.py";

/// Where the remote installer is in a bundle: the repository's layout first (a git checkout, and the
/// app's CI builds), then the installer archive's, which holds the remote bundle as it is in
/// `remote/` (scripts/package_installer.py).
pub const REMOTE_SCRIPTS: [&str; 2] = ["tools/install_remote.py", "remote/tools/install_remote.py"];

/// The diagnostics script, beside install_hub.py (`script`), or where it was looked for.
pub fn diagnose_script(script: &Path) -> Result<PathBuf, PathBuf> {
    let path = script.with_file_name("diagnose.py");
    if path.is_file() {
        Ok(path)
    } else {
        Err(path)
    }
}

/// The remote installer of `bundle` (the folder of install_hub.py's `tools/`), or the first place
/// it was looked for.
pub fn remote_script(bundle: &Path) -> Result<PathBuf, PathBuf> {
    REMOTE_SCRIPTS
        .iter()
        .map(|name| bundle.join(name))
        .find(|path| path.is_file())
        .ok_or_else(|| bundle.join(REMOTE_SCRIPTS[0]))
}

/// The oldest Python the host tools run on (README, "Host tools").
pub const MIN_PYTHON: (u32, u32) = (3, 13);

/// Development and tests: a script to use instead of looking for one.
pub const SCRIPT_ENV: &str = "HNG_INSTALL_HUB_SCRIPT";

/// The bundle inside the macOS app, in `Contents/Resources`: an app started from a download is
/// moved to a random read-only folder by Gatekeeper (App Translocation), without what lay beside it.
pub const MACOS_BUNDLE: &str = "harmony-ng";

/// An AppImage, from its runtime's `$APPIMAGE` and `$APPDIR`.
#[derive(Debug, Clone, Copy)]
pub struct AppImage<'a> {
    /// The AppImage file.
    pub file: &'a Path,
    /// Where it is mounted.
    pub mount: &'a Path,
}

/// The script next to the app: `tools/install_hub.py` or `install_hub.py` in the macOS app's
/// [`MACOS_BUNDLE`], the app's folder, its parent, or the folder that holds the macOS `.app`. When
/// the app runs from an AppImage, the AppImage file's folder counts instead of the mount the binary
/// runs from.
pub fn find_script(app: &Path, appimage: Option<AppImage>) -> Option<PathBuf> {
    // $APPIMAGE is inherited by whatever an AppImage starts: it only counts for this app's own.
    let own = appimage.filter(|appimage| app.starts_with(appimage.mount));
    let start = own.map_or(app, |appimage| appimage.file);
    let folder = start.parent()?;
    let macos_app = start
        .ancestors()
        .find(|path| path.extension().is_some_and(|extension| extension == "app"));
    let inside_app = macos_app.map(|app| app.join("Contents").join("Resources").join(MACOS_BUNDLE));
    let beside = [
        Some(folder),
        folder.parent(),
        macos_app.and_then(Path::parent),
    ];
    inside_app
        .into_iter()
        .chain(beside.into_iter().flatten().map(Path::to_path_buf))
        .flat_map(|folder| {
            [
                folder.join("tools").join(SCRIPT_NAME),
                folder.join(SCRIPT_NAME),
            ]
        })
        .find(|candidate| candidate.is_file())
}

/// The script of [`SCRIPT_ENV`], or the one next to this app ([`find_script`]); inside the
/// macOS app, the one of its writable copy ([`from_copy`]).
pub fn script_beside_app() -> Option<PathBuf> {
    if let Some(script) = std::env::var_os(SCRIPT_ENV) {
        return Some(PathBuf::from(script));
    }
    let file = std::env::var_os("APPIMAGE").map(PathBuf::from);
    let mount = std::env::var_os("APPDIR").map(PathBuf::from);
    let appimage = file
        .as_deref()
        .zip(mount.as_deref())
        .map(|(file, mount)| AppImage { file, mount });
    let script = find_script(&std::env::current_exe().ok()?, appimage)?;
    let data = std::env::var_os("HOME").map(|home| Path::new(&home).join(MACOS_DATA));
    Some(from_copy(script, data.as_deref()))
}

/// A script of the bundle inside the macOS app is run from the bundle's copy in `data`
/// ([`writable_copy`]); when that copy cannot be made, from the app, where what the tools write
/// fails but the install itself runs.
pub fn from_copy(script: PathBuf, data: Option<&Path>) -> PathBuf {
    let inside_app = Path::new("Contents").join("Resources").join(MACOS_BUNDLE);
    let Some(bundle) = bundle_root(&script).filter(|bundle| bundle.ends_with(&inside_app)) else {
        return script;
    };
    let Some(data) = data else {
        return script;
    };
    match writable_copy(bundle, data) {
        Ok(copy) => copy.join("tools").join(SCRIPT_NAME),
        Err(error) => {
            eprintln!(
                "the bundle could not be copied to {}: {error}",
                data.display()
            );
            script
        }
    }
}

/// The bundle a script belongs to: the folder that holds its `tools/` folder, or its own folder
/// when it is not in one. The Hub files and `remote/` are there. None for a bare file name, which
/// names no folder.
pub fn bundle_root(script: &Path) -> Option<&Path> {
    let folder = script
        .parent()
        .filter(|folder| !folder.as_os_str().is_empty())?;
    if folder.file_name().is_some_and(|name| name == "tools") {
        folder.parent()
    } else {
        Some(folder)
    }
}

/// The Python of a bundle: python-build-standalone's layout in its `python/` folder.
pub fn bundled_python(bundle: &Path) -> PathBuf {
    let python = bundle.join("python");
    if cfg!(windows) {
        python.join("python.exe")
    } else {
        python.join("bin").join("python3")
    }
}

/// The Windows archive's OpenSSH client, in the bundle: the tools run `ssh`, `scp` and
/// `ssh-keygen` by name.
pub const BUNDLED_SSH: &str = "openssh";

/// The bundle's OpenSSH folder, when it has one (only the Windows archive does).
pub fn bundled_ssh(bundle: &Path) -> Option<PathBuf> {
    Some(bundle.join(BUNDLED_SSH)).filter(|folder| folder.is_dir())
}

/// `path` with `folder` at its end: a program the system has comes first.
pub fn path_with(path: Option<&OsStr>, folder: &Path) -> OsString {
    let mut folders: Vec<PathBuf> = path
        .map(std::env::split_paths)
        .into_iter()
        .flatten()
        .collect();
    folders.push(folder.to_path_buf());
    // A folder PATH cannot hold (the separator in its name, a '"' on Windows): PATH stays as it is.
    std::env::join_paths(folders)
        .unwrap_or_else(|_| path.map(OsStr::to_os_string).unwrap_or_default())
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

/// The interpreters to try, best first: the bundle's own Python, then the installed ones
/// ([`installed`]).
pub fn candidates(bundle: Option<&Path>) -> Vec<(PathBuf, Vec<String>)> {
    bundle
        .map(|bundle| (bundled_python(bundle), Vec::new()))
        .into_iter()
        .chain(installed())
        .collect()
}

/// The installed interpreters, best first. A desktop app does not get the shell's PATH on macOS,
/// so the usual install folders come before the bare names.
pub fn installed() -> Vec<(PathBuf, Vec<String>)> {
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

/// The Python the installer runs on: the bundle's own when it runs and is new enough, otherwise
/// an installed one.
pub fn find_python(bundle: Option<&Path>) -> Result<Python, PythonError> {
    pick_python(candidates(bundle), ask_version)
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
    fn finds_the_remote_installer_in_either_layout() {
        let write = |root: &Path, name: &str| {
            let path = root.join(name);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            fs::write(path, "").unwrap();
        };
        // Nothing there: the first place looked at is named.
        let empty = tempfile::tempdir().unwrap();
        assert_eq!(
            remote_script(empty.path()),
            Err(empty.path().join("tools/install_remote.py"))
        );
        // The installer archive: the remote bundle as it is in remote/.
        let release = tempfile::tempdir().unwrap();
        write(release.path(), "remote/tools/install_remote.py");
        assert_eq!(
            remote_script(release.path()),
            Ok(release.path().join("remote/tools/install_remote.py"))
        );
        // The repository's layout comes first.
        write(release.path(), "tools/install_remote.py");
        assert_eq!(
            remote_script(release.path()),
            Ok(release.path().join("tools/install_remote.py"))
        );
        // A folder of that name is not the script.
        let other = tempfile::tempdir().unwrap();
        fs::create_dir_all(other.path().join("tools/install_remote.py")).unwrap();
        assert!(remote_script(other.path()).is_err());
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
    fn finds_the_script_inside_the_macos_app_first() {
        let holder = bundle();
        let app = holder.path().join("Harmony-NG Installer.app");
        let inside = app.join("Contents/Resources").join(MACOS_BUNDLE);
        fs::create_dir_all(inside.join("tools")).unwrap();
        fs::write(inside.join("tools").join(SCRIPT_NAME), "").unwrap();
        let exe = app.join("Contents/MacOS/hng-installer");
        assert_eq!(
            find_script(&exe, None),
            Some(inside.join("tools").join(SCRIPT_NAME))
        );
    }

    #[test]
    fn runs_the_macos_bundle_from_its_copy() {
        let holder = tempfile::tempdir().unwrap();
        let inside = holder
            .path()
            .join("Harmony-NG Installer.app/Contents/Resources")
            .join(MACOS_BUNDLE);
        fs::create_dir_all(inside.join("tools")).unwrap();
        let script = inside.join("tools").join(SCRIPT_NAME);
        fs::write(&script, "").unwrap();
        let data = tempfile::tempdir().unwrap();
        let copied = from_copy(script.clone(), Some(data.path()));
        assert!(copied.starts_with(data.path()));
        assert!(copied.ends_with(Path::new("tools").join(SCRIPT_NAME)));
        assert!(copied.is_file());
        // No home folder, or a copy that fails: the app's own.
        assert_eq!(from_copy(script.clone(), None), script);
        let file = data.path().join("a-file");
        fs::write(&file, "").unwrap();
        assert_eq!(from_copy(script.clone(), Some(&file)), script);
    }

    #[test]
    fn other_bundles_run_where_they_are() {
        let bundle = bundle();
        let script = bundle.path().join("tools").join(SCRIPT_NAME);
        let data = tempfile::tempdir().unwrap();
        assert_eq!(from_copy(script.clone(), Some(data.path())), script);
        assert_eq!(fs::read_dir(data.path()).unwrap().count(), 0);
    }

    #[test]
    fn the_bundled_ssh_goes_last_in_path() {
        let bundle = bundle();
        assert_eq!(bundled_ssh(bundle.path()), None);
        fs::create_dir(bundle.path().join(BUNDLED_SSH)).unwrap();
        let ssh = bundled_ssh(bundle.path()).unwrap();
        assert_eq!(ssh, bundle.path().join(BUNDLED_SSH));
        let system = std::env::join_paths([Path::new("/usr/bin"), Path::new("/bin")]).unwrap();
        let path = path_with(Some(&system), &ssh);
        let folders: Vec<PathBuf> = std::env::split_paths(&path).collect();
        assert_eq!(
            folders,
            [
                PathBuf::from("/usr/bin"),
                PathBuf::from("/bin"),
                ssh.clone()
            ]
        );
        // No PATH at all: the bundle's folder alone.
        assert_eq!(path_with(None, &ssh), ssh.into_os_string());
    }

    #[test]
    fn a_folder_that_cannot_be_in_path_leaves_it_as_it_is() {
        // What join_paths refuses: the separator elsewhere; Windows quotes a ";" but not a '"'.
        let refused = if cfg!(windows) { "\"" } else { ":" };
        let odd = PathBuf::from(format!("/odd{refused}folder/openssh"));
        let system = OsString::from("/usr/bin");
        assert_eq!(path_with(Some(&system), &odd), system);
        assert_eq!(path_with(None, &odd), OsString::new());
    }

    #[test]
    fn the_bundle_holds_the_tools_folder() {
        assert_eq!(
            bundle_root(Path::new("/b/tools/install_hub.py")),
            Some(Path::new("/b"))
        );
        // A script picked outside a tools/ folder: its own folder.
        assert_eq!(
            bundle_root(Path::new("/b/install_hub.py")),
            Some(Path::new("/b"))
        );
        assert_eq!(bundle_root(Path::new("install_hub.py")), None);
    }

    #[test]
    fn the_bundled_python_comes_first() {
        let bundled = bundled_python(Path::new("/b"));
        let want = if cfg!(windows) {
            Path::new("/b/python/python.exe").to_path_buf()
        } else {
            Path::new("/b/python/bin/python3").to_path_buf()
        };
        assert_eq!(bundled, want);
        let list = candidates(Some(Path::new("/b")));
        assert_eq!(list[0], (bundled.clone(), Vec::new()));
        assert_eq!(list[1..], installed()[..]);
        assert_eq!(candidates(None), installed());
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

    /// A `python3` in `folder` that says it is `version`; the bundle's when `folder` is its
    /// `python/bin`.
    #[cfg(unix)]
    fn fake_python(folder: &Path, version: &str) -> PathBuf {
        use std::os::unix::fs::PermissionsExt;
        fs::create_dir_all(folder).unwrap();
        let program = folder.join("python3");
        fs::write(&program, format!("#!/bin/sh\necho 'Python {version}'\n")).unwrap();
        fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
        // A process another test starts during the write holds the file open until its exec, and
        // Linux refuses to run it until then (ETXTBSY).
        while let Err(error) = Command::new(&program).output() {
            assert_eq!(error.kind(), std::io::ErrorKind::ExecutableFileBusy);
        }
        program
    }

    /// The bundle's Python and an installed one, as `find_python` tries them.
    #[cfg(unix)]
    fn pick_with_bundle(bundle: &Path, installed: &Path) -> Result<Python, PythonError> {
        let list = candidates(Some(bundle))
            .into_iter()
            .take(1)
            .chain([(installed.to_path_buf(), Vec::new())])
            .collect();
        pick_python(list, ask_version)
    }

    #[cfg(unix)]
    #[test]
    fn runs_the_bundled_python_when_it_is_new_enough() {
        let bundle = bundle();
        let bundled = fake_python(&bundle.path().join("python/bin"), "3.13.18");
        let other = tempfile::tempdir().unwrap();
        let installed = fake_python(other.path(), "3.14.2");
        let found = pick_with_bundle(bundle.path(), &installed).unwrap();
        assert_eq!((found.program, found.version), (bundled, (3, 13)));
    }

    #[cfg(unix)]
    #[test]
    fn falls_back_to_an_installed_python() {
        let other = tempfile::tempdir().unwrap();
        let installed = fake_python(other.path(), "3.13.1");
        // No python/ folder in the bundle.
        let bundle = bundle();
        let found = pick_with_bundle(bundle.path(), &installed).unwrap();
        assert_eq!(found.program, installed);
        // A bundled Python too old.
        fake_python(&bundle.path().join("python/bin"), "3.12.9");
        let found = pick_with_bundle(bundle.path(), &installed).unwrap();
        assert_eq!(found.program, installed);
        // Neither runs: the bundle's age is reported.
        fs::remove_file(&installed).unwrap();
        assert_eq!(
            pick_with_bundle(bundle.path(), &installed),
            Err(PythonError::TooOld((3, 12)))
        );
    }
}
