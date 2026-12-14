//! Verify the private settings TAR without extracting anything. Compare the
//! members against the independent inventory when the Hub supplies one.
use super::{Error, MAX_BYTES};
use std::{
    collections::BTreeMap,
    fs::File,
    io::{self, BufReader, Read},
    path::Path,
};

/// A directory is distinct from a file of size zero.
pub(super) type Contents = BTreeMap<Vec<u8>, Option<u64>>;

pub(super) fn check(
    path: &Path,
    proven_empty: bool,
    expected: Option<&Contents>,
) -> Result<(u64, usize, bool), Error> {
    let file = File::open(path)?;
    let bytes = file.metadata()?.len();
    if bytes > MAX_BYTES || bytes % 512 != 0 || bytes < 1024 {
        return Err(Error::Archive);
    }
    let mut archive = tar::Archive::new(BufReader::new(file));
    let mut members = Contents::new();
    let mut data = [false; 2];
    let damaged = |_: io::Error| Error::Archive;
    // Raw iteration also exposes extension records. Reject hidden/sparse
    // entries, links and special files instead of silently expanding them.
    for item in archive.entries().map_err(damaged)?.raw(true) {
        let mut entry = item.map_err(damaged)?;
        let kind = entry.header().entry_type();
        let name = entry.path_bytes();
        let key = name.strip_suffix(b"/").unwrap_or(&name);
        let root = match key.split(|b| *b == b'/').next() {
            Some(b"cache") => 0,
            Some(b"data") => 1,
            _ => return Err(Error::Archive),
        };
        if members.len() >= 16384
            || key.len() > 4096
            || key
                .split(|b| *b == b'/')
                .any(|p| p.is_empty() || p == b"." || p == b"..")
            || key
                .iter()
                .any(|b| b.is_ascii_control() || matches!(b, b':' | b'\\'))
            || (!kind.is_dir() && !kind.is_file())
            || (kind.is_dir() && entry.size() != 0)
            || (kind.is_file() && key.len() != name.len())
            || entry.size() > bytes
            || members
                .insert(key.to_vec(), kind.is_file().then_some(entry.size()))
                .is_some()
        {
            return Err(Error::Archive);
        }
        if io::copy(&mut entry, &mut io::sink()).map_err(damaged)? != entry.size() {
            return Err(Error::Archive);
        }
        if kind.is_file() && entry.size() > 0 {
            data[root] = true;
        }
    }
    // tar::Archive accepts EOF after the final entry. Require the second
    // complete zero block and reject any appended data.
    let mut tail = archive.into_inner();
    let mut buf = [0u8; 8192];
    let mut padding = 0;
    loop {
        let n = tail.read(&mut buf).map_err(damaged)?;
        if n == 0 {
            break;
        }
        if buf[..n].iter().any(|b| *b != 0) {
            return Err(Error::Archive);
        }
        padding += n;
    }
    if padding < 512 || !data[1] || !(data[0] || proven_empty) {
        return Err(Error::Archive);
    }
    for key in [b"cache".as_slice(), b"data".as_slice()] {
        if members.get(key) != Some(&None) {
            return Err(Error::Archive);
        }
    }
    for key in members.keys() {
        if let Some(i) = key.iter().rposition(|b| *b == b'/') {
            if members.get(&key[..i]) != Some(&None) {
                return Err(Error::Archive);
            }
        }
        if proven_empty && key.starts_with(b"cache/") {
            return Err(Error::Changed);
        }
    }
    if expected.is_some_and(|inventory| inventory != &members) {
        return Err(Error::Archive);
    }
    Ok((bytes, members.len(), proven_empty))
}
