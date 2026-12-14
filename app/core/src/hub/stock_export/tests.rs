use super::fixture::{capture, unit, Case};
use super::*;
struct Scratch(PathBuf);
impl Scratch {
    fn new() -> Self {
        use std::sync::atomic::{AtomicU32, Ordering};
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let dir = std::env::temp_dir().join(format!(
            "hng-test-export-{}-{}-{}",
            std::process::id(),
            SystemTime::now()
                .duration_since(SystemTime::UNIX_EPOCH)
                .unwrap()
                .as_nanos(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&dir).unwrap();
        Self(dir)
    }
    fn count(&self) -> usize {
        fs::read_dir(&self.0).unwrap().count()
    }
}
impl Drop for Scratch {
    fn drop(&mut self) {
        for item in fs::read_dir(&self.0).unwrap() {
            let path = item.unwrap().path();
            assert!(path.is_file());
            let _ = fs::remove_file(path);
        }
        let _ = fs::remove_dir(&self.0);
    }
}

#[test]
fn complete_archive_and_checksum_survive_retry() {
    let dir = Scratch::new();
    let old = dir.0.join("golden_hub_backup.tar");
    fs::write(&old, b"existing").unwrap();
    let mut steps = vec![];
    let a = capture(Case::Good, &dir.0, &mut |s| steps.push(s)).unwrap();
    assert_eq!(a.method(), Method::HubArchive);
    assert_eq!(steps.last(), Some(&Progress::Verifying));
    assert_eq!(a.entries(), 4);
    assert_eq!(a.sha256().len(), 64);
    assert_eq!(
        fs::read_to_string(a.path().with_extension("tar.sha256")).unwrap(),
        a.checksum_line()
    );
    assert_eq!(
        readback::check(a.path(), false, None).unwrap(),
        (a.bytes(), 4, false)
    );
    let again = capture(Case::Good, &dir.0, &mut |_| {}).unwrap();
    assert_ne!(again.path(), a.path());
    assert_eq!(fs::read(&old).unwrap(), b"existing");
    assert_eq!(dir.count(), 5);
    a.verify(unit()).unwrap();
    again.verify(unit()).unwrap();
}

#[test]
fn missing_tar_rebuilds_both_folders_on_the_computer() {
    let dir = Scratch::new();
    let r = capture(Case::NoTar, &dir.0, &mut |_| {}).unwrap();
    assert_eq!(r.method(), Method::ComputerArchive);
    r.verify(unit()).unwrap();
    assert_eq!(dir.count(), 2);
    let mut archive = tar::Archive::new(File::open(r.path()).unwrap());
    let mut bodies = vec![];
    for item in archive.entries().unwrap() {
        let mut entry = item.unwrap();
        if !entry.header().entry_type().is_file() {
            continue;
        }
        let mut body = String::new();
        entry.read_to_string(&mut body).unwrap();
        bodies.push((entry.path_bytes().into_owned(), body));
    }
    assert_eq!(
        bodies,
        vec![
            (b"cache/icon".to_vec(), "offline".into()),
            (b"data/preferences".to_vec(), "demo".into())
        ]
    );
}

#[test]
fn empty_cache_requires_a_mounted_empty_folder_and_an_explicit_tar_member() {
    let dir = Scratch::new();
    let r = capture(Case::EmptyCache, &dir.0, &mut |_| {}).unwrap();
    assert!(r.empty_cache());
    r.verify(unit()).unwrap();
    assert_eq!(readback::check(r.path(), false, None), Err(Error::Archive));
    for case in [Case::EmptyUnproven, Case::MissingRoot] {
        assert_eq!(
            capture(case, &dir.0, &mut |_| {}).unwrap_err(),
            Error::Archive
        );
    }
    assert_eq!(dir.count(), 2);
}

#[test]
fn interruptions_bad_metadata_unavailable_tools_and_identity_loss_never_publish() {
    for (case, expected) in [
        (Case::NoMetadata, Error::Metadata),
        (Case::NoTools, Error::Tools),
        (Case::Interrupted, Error::Connection),
        (Case::NoExit, Error::Connection),
        (Case::Truncated, Error::Archive),
        (Case::Changed, Error::Changed),
        (Case::LateSwitch, Error::Identity),
        (Case::BadList, Error::Unsupported),
        (Case::NestedLink, Error::Unsupported),
        (Case::ShortFile, Error::Read),
        (Case::Stderr, Error::Read),
    ] {
        let dir = Scratch::new();
        let kept = capture(Case::Good, &dir.0, &mut |_| {}).unwrap();
        assert_eq!(
            capture(case, &dir.0, &mut |_| {}).unwrap_err(),
            expected,
            "{case:?}"
        );
        kept.verify(unit()).unwrap();
        assert_eq!(dir.count(), 2, "{case:?}");
    }
}

#[test]
fn continue_refuses_changed_archive_checksum_or_different_unit() {
    let dir = Scratch::new();
    let r = capture(Case::NoTar, &dir.0, &mut |_| {}).unwrap();
    let other = UnitId::from_serial("00000000000000-000002").unwrap();
    assert_eq!(r.verify(other), Err(Error::Identity));
    let mut bytes = fs::read(r.path()).unwrap();
    bytes[1024] ^= 1;
    fs::write(r.path(), bytes).unwrap();
    assert_eq!(r.verify(unit()), Err(Error::Digest));
    let next = capture(Case::Good, &dir.0, &mut |_| {}).unwrap();
    let check = next.path().with_extension("tar.sha256");
    let mut altered = fs::read(&check).unwrap();
    altered[0] = b'!';
    fs::write(&check, altered).unwrap();
    assert_eq!(next.verify(unit()), Err(Error::Digest));
    fs::remove_file(check).unwrap();
    assert_eq!(next.verify(unit()), Err(Error::Digest));
}

#[test]
fn no_find_lists_both_directories_without_running_a_helper() {
    let dir = Scratch::new();
    let r = capture(Case::NoFind, &dir.0, &mut |_| {}).unwrap();
    assert_eq!(r.method(), Method::ComputerArchive);
    assert_eq!(r.entries(), 4);
    r.verify(unit()).unwrap();
}

#[test]
fn complete_tar_requires_matching_file_sizes_and_explicit_parents() {
    let dir = Scratch::new();
    let r = capture(Case::NoTar, &dir.0, &mut |_| {}).unwrap();
    let mut contents = readback::Contents::from([
        (b"cache".to_vec(), None),
        (b"data".to_vec(), None),
        (b"cache/icon".to_vec(), Some(7)),
        (b"data/preferences".to_vec(), Some(4)),
    ]);
    assert!(readback::check(r.path(), false, Some(&contents)).is_ok());
    contents.insert(b"data/another".to_vec(), Some(1));
    assert_eq!(
        readback::check(r.path(), false, Some(&contents)),
        Err(Error::Archive)
    );
    contents.remove(b"data/another".as_slice());
    contents.insert(b"cache/icon".to_vec(), Some(8));
    assert_eq!(
        readback::check(r.path(), false, Some(&contents)),
        Err(Error::Archive)
    );
}
