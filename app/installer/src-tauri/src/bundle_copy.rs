//! A writable copy of the bundle inside the macOS app.
//!
//! The tools write into their bundle (the icon archive, firmware downloads), but the app may be
//! read-only: Gatekeeper runs an app opened from a download from a read-only copy (App
//! Translocation), and a write inside the app would break its signature anyway. So the app runs
//! the bundle from a copy in its data folder, one per bundle content. The backups do not go there:
//! the bundle's `PORTABLE` marker sends them to the per-user folder (`tools/backup_location.py`).
//!
//! Archive Utility marks every file it unpacks from a browser download with `com.apple.quarantine`
//! and a copy keeps the mark, so Gatekeeper may refuse to run the copy's ad-hoc-signed `python3`
//! and `7zz`. The files come from the same archive as the app, which the user has just allowed
//! ("Open Anyway"): the app removes the mark from the files of its copy, and from nothing else.

use std::collections::hash_map::DefaultHasher;
use std::fs;
use std::hash::{Hash, Hasher};
use std::io;
use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

/// The app's data folder on macOS, as Tauri names it from the identifier.
pub const MACOS_DATA: &str = "Library/Application Support/org.harmony-ng.installer";

/// Where the copies are, in the data folder.
const COPIES: &str = "bundle";

/// How copies are made, in their name: raised when that changes, so that copies made the old way
/// are made again. 2: the files lose their quarantine mark (copies of 1 kept it).
const LAYOUT: u32 = 2;

/// A name that changes with the bundle's content (every file's path, size and time) and the
/// [`LAYOUT`]. `DefaultHasher` may hash differently after a Rust update: the app then makes one
/// copy more.
fn fingerprint(bundle: &Path, layout: u32) -> io::Result<String> {
    let mut entries = Vec::new();
    walk(bundle, Path::new(""), &mut entries)?;
    entries.sort();
    let mut hasher = DefaultHasher::new();
    layout.hash(&mut hasher);
    entries.hash(&mut hasher);
    Ok(format!("{:016x}", hasher.finish()))
}

fn walk(root: &Path, relative: &Path, out: &mut Vec<(PathBuf, u64, u64)>) -> io::Result<()> {
    for entry in fs::read_dir(root.join(relative))? {
        let entry = entry?;
        let path = relative.join(entry.file_name());
        let meta = entry.metadata()?;
        if meta.is_dir() {
            walk(root, &path, out)?;
        } else {
            let time = meta
                .modified()?
                .duration_since(UNIX_EPOCH)
                .map_or(0, |time| time.as_secs());
            out.push((path, meta.len(), time));
        }
    }
    Ok(())
}

/// The copy of `bundle` in `data`, made when there is none for its content yet. Other copies are
/// removed: the app runs one bundle at a time (two apps of different versions open at once would
/// remove each other's, which is rare and only costs a copy).
pub fn writable_copy(bundle: &Path, data: &Path) -> io::Result<PathBuf> {
    let copies = data.join(COPIES);
    let copy = copies.join(fingerprint(bundle, LAYOUT)?);
    if !copy.is_dir() {
        fs::create_dir_all(&copies)?;
        // Renamed into place once complete: a copy cut short is never taken for one.
        let partial = copies.join(format!(".partial-{}", std::process::id()));
        let _ = fs::remove_dir_all(&partial);
        copy_tree(bundle, &partial, &unquarantine)?;
        fs::rename(&partial, &copy)?;
    }
    for entry in fs::read_dir(&copies)?.flatten() {
        if entry.path() != copy {
            let _ = fs::remove_dir_all(entry.path());
        }
    }
    Ok(copy)
}

/// Copies a folder with its modes; links stay links (the Python's `bin/python3`). `after`, such as
/// [`unquarantine`], sees each copied file (not the folders and links, which a copy does not
/// mark); its failure is logged and the copy goes on, as the tool may still run.
fn copy_tree(from: &Path, to: &Path, after: &dyn Fn(&Path) -> io::Result<()>) -> io::Result<()> {
    fs::create_dir(to)?;
    for entry in fs::read_dir(from)? {
        let entry = entry?;
        let (source, target) = (entry.path(), to.join(entry.file_name()));
        let kind = entry.file_type()?;
        if kind.is_dir() {
            copy_tree(&source, &target, after)?;
        } else if kind.is_symlink() {
            copy_link(&source, &target)?;
        } else {
            fs::copy(&source, &target)?;
            if let Err(error) = after(&target) {
                eprintln!("{}: {error}", target.display());
            }
        }
    }
    Ok(())
}

/// Removes the quarantine mark from a copied file (see the module's comment).
#[cfg(target_os = "macos")]
fn unquarantine(file: &Path) -> io::Result<()> {
    remove_attribute(file, c"com.apple.quarantine")
        .map_err(|error| io::Error::new(error.kind(), format!("quarantine kept: {error}")))
}

#[cfg(not(target_os = "macos"))]
fn unquarantine(_file: &Path) -> io::Result<()> {
    Ok(())
}

/// Removes an extended attribute from a file, never through a link; a file without it is fine.
#[cfg(target_os = "macos")]
fn remove_attribute(file: &Path, name: &std::ffi::CStr) -> io::Result<()> {
    use std::os::unix::ffi::OsStrExt;
    let path = std::ffi::CString::new(file.as_os_str().as_bytes())?;
    // SAFETY: both pointers are NUL-terminated strings that outlive the call.
    if unsafe { libc::removexattr(path.as_ptr(), name.as_ptr(), libc::XATTR_NOFOLLOW) } == 0 {
        return Ok(());
    }
    let error = io::Error::last_os_error();
    match error.raw_os_error() {
        Some(libc::ENOATTR) => Ok(()),
        _ => Err(error),
    }
}

#[cfg(unix)]
fn copy_link(source: &Path, target: &Path) -> io::Result<()> {
    std::os::unix::fs::symlink(fs::read_link(source)?, target)
}

#[cfg(not(unix))]
fn copy_link(source: &Path, target: &Path) -> io::Result<()> {
    fs::copy(source, target).map(|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn bundle() -> tempfile::TempDir {
        let bundle = tempfile::tempdir().unwrap();
        fs::create_dir_all(bundle.path().join("tools")).unwrap();
        fs::write(bundle.path().join("tools/install_hub.py"), "print()").unwrap();
        fs::create_dir_all(bundle.path().join("python/bin")).unwrap();
        fs::write(bundle.path().join("python/bin/python3.13"), "#!/bin/sh\n").unwrap();
        bundle
    }

    #[cfg(unix)]
    #[test]
    fn copies_files_modes_and_links() {
        use std::os::unix::fs::PermissionsExt;
        let bundle = bundle();
        let python = bundle.path().join("python/bin");
        fs::set_permissions(python.join("python3.13"), fs::Permissions::from_mode(0o755)).unwrap();
        std::os::unix::fs::symlink("python3.13", python.join("python3")).unwrap();
        let data = tempfile::tempdir().unwrap();
        let copy = writable_copy(bundle.path(), data.path()).unwrap();
        assert!(copy.starts_with(data.path().join(COPIES)));
        assert_eq!(
            fs::read_to_string(copy.join("tools/install_hub.py")).unwrap(),
            "print()"
        );
        let mode = fs::metadata(copy.join("python/bin/python3.13"))
            .unwrap()
            .permissions()
            .mode();
        assert_eq!(mode & 0o111, 0o111);
        assert_eq!(
            fs::read_link(copy.join("python/bin/python3")).unwrap(),
            Path::new("python3.13")
        );
    }

    #[test]
    fn keeps_the_copy_of_the_same_bundle() {
        let bundle = bundle();
        let data = tempfile::tempdir().unwrap();
        let copy = writable_copy(bundle.path(), data.path()).unwrap();
        // What a tool wrote there stays: no new copy is made.
        fs::write(copy.join("icons.tar.gz"), "icons").unwrap();
        assert_eq!(writable_copy(bundle.path(), data.path()).unwrap(), copy);
        assert!(copy.join("icons.tar.gz").is_file());
    }

    #[test]
    fn a_changed_bundle_gets_a_new_copy_and_the_old_one_goes() {
        let bundle = bundle();
        let data = tempfile::tempdir().unwrap();
        let old = writable_copy(bundle.path(), data.path()).unwrap();
        fs::write(bundle.path().join("tools/install_hub.py"), "print('v2')").unwrap();
        let new = writable_copy(bundle.path(), data.path()).unwrap();
        assert_ne!(new, old);
        assert!(!old.exists());
        assert_eq!(
            fs::read_to_string(new.join("tools/install_hub.py")).unwrap(),
            "print('v2')"
        );
    }

    #[test]
    fn a_copy_cut_short_is_not_taken() {
        let bundle = bundle();
        let data = tempfile::tempdir().unwrap();
        let copies = data.path().join(COPIES);
        // Left by an app that stopped while it copied.
        let stale = copies.join(".partial-1");
        fs::create_dir_all(stale.join("tools")).unwrap();
        let copy = writable_copy(bundle.path(), data.path()).unwrap();
        assert!(copy.join("python/bin/python3.13").is_file());
        assert!(!stale.exists());
        assert_eq!(fs::read_dir(&copies).unwrap().count(), 1);
    }

    #[cfg(unix)]
    #[test]
    fn each_copied_file_and_only_those_is_seen_after_its_copy() {
        let bundle = bundle();
        std::os::unix::fs::symlink("python3.13", bundle.path().join("python/bin/python3")).unwrap();
        let dir = tempfile::tempdir().unwrap();
        let to = dir.path().join("copy");
        let seen = std::cell::RefCell::new(Vec::new());
        copy_tree(bundle.path(), &to, &|file: &Path| {
            assert!(file.is_file(), "seen before its copy: {}", file.display());
            seen.borrow_mut().push(file.to_path_buf());
            Ok(())
        })
        .unwrap();
        let mut seen = seen.into_inner();
        seen.sort();
        assert_eq!(
            seen,
            [
                to.join("python/bin/python3.13"),
                to.join("tools/install_hub.py")
            ]
        );
    }

    #[test]
    fn a_failure_after_a_copy_does_not_stop_the_copy() {
        let bundle = bundle();
        let dir = tempfile::tempdir().unwrap();
        let to = dir.path().join("copy");
        copy_tree(bundle.path(), &to, &|_: &Path| {
            Err(io::Error::other("refused"))
        })
        .unwrap();
        assert!(to.join("tools/install_hub.py").is_file());
        assert!(to.join("python/bin/python3.13").is_file());
    }

    #[test]
    fn a_copy_made_the_old_way_is_made_again() {
        let bundle = bundle();
        let data = tempfile::tempdir().unwrap();
        // A copy of the same bundle by an app whose copies kept the quarantine mark.
        let old = data
            .path()
            .join(COPIES)
            .join(fingerprint(bundle.path(), LAYOUT - 1).unwrap());
        fs::create_dir_all(&old).unwrap();
        let copy = writable_copy(bundle.path(), data.path()).unwrap();
        assert_ne!(copy, old);
        assert!(!old.exists());
        assert!(copy.join("tools/install_hub.py").is_file());
    }

    #[cfg(target_os = "macos")]
    mod attributes {
        use super::super::remove_attribute;
        use std::ffi::{CStr, CString};
        use std::os::unix::ffi::OsStrExt;
        use std::path::Path;
        use std::{fs, ptr};

        /// Not the quarantine mark: the tests do not mark files as downloaded.
        const NAME: &CStr = c"org.harmony-ng.test";

        fn c_path(file: &Path) -> CString {
            CString::new(file.as_os_str().as_bytes()).unwrap()
        }

        fn set(file: &Path) {
            let path = c_path(file);
            // SAFETY: NUL-terminated strings and a 1-byte value, all alive for the call.
            let status = unsafe {
                libc::setxattr(path.as_ptr(), NAME.as_ptr(), b"1".as_ptr().cast(), 1, 0, 0)
            };
            assert_eq!(status, 0, "{}", std::io::Error::last_os_error());
        }

        fn has(file: &Path) -> bool {
            let path = c_path(file);
            // SAFETY: NUL-terminated strings; a null buffer only asks for the size.
            unsafe { libc::getxattr(path.as_ptr(), NAME.as_ptr(), ptr::null_mut(), 0, 0, 0) >= 0 }
        }

        #[test]
        fn removes_the_attribute_and_a_file_without_it_is_fine() {
            let dir = tempfile::tempdir().unwrap();
            let file = dir.path().join("python3");
            fs::write(&file, "").unwrap();
            set(&file);
            remove_attribute(&file, NAME).unwrap();
            assert!(!has(&file));
            remove_attribute(&file, NAME).unwrap();
        }

        #[test]
        fn a_missing_file_is_an_error() {
            let dir = tempfile::tempdir().unwrap();
            assert!(remove_attribute(&dir.path().join("none"), NAME).is_err());
        }

        #[test]
        fn a_link_is_not_followed() {
            let dir = tempfile::tempdir().unwrap();
            let outside = dir.path().join("outside");
            fs::write(&outside, "").unwrap();
            set(&outside);
            let link = dir.path().join("link");
            std::os::unix::fs::symlink(&outside, &link).unwrap();
            remove_attribute(&link, NAME).unwrap();
            assert!(has(&outside));
        }
    }

    #[test]
    fn a_bundle_that_cannot_be_read_is_an_error() {
        let data = tempfile::tempdir().unwrap();
        let missing = data.path().join("no-bundle");
        assert!(writable_copy(&missing, data.path()).is_err());
        assert!(!data.path().join(COPIES).exists());
    }
}
