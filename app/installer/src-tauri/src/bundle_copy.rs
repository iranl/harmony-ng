//! A writable copy of the bundle inside the macOS app.
//!
//! The tools write into their bundle (the icon archive, firmware downloads), but the app may be
//! read-only: Gatekeeper runs an app opened from a download from a read-only copy (App
//! Translocation), and a write inside the app would break its signature anyway. So the app runs
//! the bundle from a copy in its data folder, one per bundle content. The backups do not go there:
//! the bundle's `PORTABLE` marker sends them to the per-user folder (`tools/backup_location.py`).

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

/// A name that changes with the bundle's content: every file's path, size and time.
/// `DefaultHasher` may hash differently after a Rust update: the app then makes one copy more.
pub fn fingerprint(bundle: &Path) -> io::Result<String> {
    let mut entries = Vec::new();
    walk(bundle, Path::new(""), &mut entries)?;
    entries.sort();
    let mut hasher = DefaultHasher::new();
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
    let copy = copies.join(fingerprint(bundle)?);
    if !copy.is_dir() {
        fs::create_dir_all(&copies)?;
        // Renamed into place once complete: a copy cut short is never taken for one.
        let partial = copies.join(format!(".partial-{}", std::process::id()));
        let _ = fs::remove_dir_all(&partial);
        copy_tree(bundle, &partial)?;
        fs::rename(&partial, &copy)?;
    }
    for entry in fs::read_dir(&copies)?.flatten() {
        if entry.path() != copy {
            let _ = fs::remove_dir_all(entry.path());
        }
    }
    Ok(copy)
}

/// Copies a folder with its modes; links stay links (the Python's `bin/python3`).
fn copy_tree(from: &Path, to: &Path) -> io::Result<()> {
    fs::create_dir(to)?;
    for entry in fs::read_dir(from)? {
        let entry = entry?;
        let (source, target) = (entry.path(), to.join(entry.file_name()));
        let kind = entry.file_type()?;
        if kind.is_dir() {
            copy_tree(&source, &target)?;
        } else if kind.is_symlink() {
            copy_link(&source, &target)?;
        } else {
            fs::copy(&source, &target)?;
        }
    }
    Ok(())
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

    #[test]
    fn a_bundle_that_cannot_be_read_is_an_error() {
        let data = tempfile::tempdir().unwrap();
        let missing = data.path().join("no-bundle");
        assert!(writable_copy(&missing, data.path()).is_err());
        assert!(!data.path().join(COPIES).exists());
    }
}
