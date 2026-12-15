//! A verified, private recovery copy must exist before staging any replacement.
//! Never extract a remote-supplied archive on the phone.
use super::{Checked, Connection, Result};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File},
    io::{self, BufReader, Read, Write},
    path::{Path, PathBuf},
};

pub(crate) const READ: &str = "cd / && /data/busybox tar -cf - data opt/luadraws etc";
const MAX: u64 = 384 * 1024 * 1024;

struct Bounded<'a> {
    file: &'a mut File,
    written: u64,
    hash: Sha256,
}

impl Write for Bounded<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        if bytes.len() as u64 > MAX - self.written {
            return Err(io::Error::other("Unexpectedly large backup"));
        }
        let n = self.file.write(bytes)?;
        self.written += n as u64;
        self.hash.update(&bytes[..n]);
        Ok(n)
    }
    fn flush(&mut self) -> io::Result<()> {
        self.file.flush()
    }
}

fn verify(file: File, ui: &str) -> io::Result<bool> {
    let bytes = file.metadata()?.len();
    if !(2048..=MAX).contains(&bytes) || bytes % 512 != 0 {
        return Ok(false);
    }
    let mut archive = tar::Archive::new(BufReader::new(file));
    let mut program = false;
    let mut config = false;
    let mut stock = false;
    for item in archive.entries()? {
        let mut entry = item?;
        let name = entry.path_bytes().to_vec();
        let name = String::from_utf8_lossy(&name);
        if !(name.starts_with("data/")
            || name.starts_with("etc/")
            || name.starts_with("opt/luadraws/")
            || matches!(&*name, "data" | "etc" | "opt/luadraws"))
            || name.split('/').any(|p| p == ".." || p == ".")
            || entry.header().entry_type().is_gnu_sparse()
        {
            return Ok(false);
        }
        if entry.header().entry_type().is_file() && entry.size() > 0 {
            if name == "data/remote_ui" {
                let mut hash = Sha256::new();
                if program
                    || io::copy(&mut entry, &mut hash)? != entry.size()
                    || format!("{:x}", hash.finalize()) != ui
                {
                    return Ok(false);
                }
                program = true;
                continue;
            }
            config |= name == "etc/init.d/rcS.local";
            stock |= name.starts_with("opt/luadraws/");
        }
        if io::copy(&mut entry, &mut io::sink())? != entry.size() {
            return Ok(false);
        }
    }
    // tar::Archive consumes the first zero block. Require a second one, and
    // only whole zero blocks after it. EOF alone is not a complete backup.
    let mut tail = archive.into_inner();
    let mut remaining = 0;
    let mut buf = [0u8; 8192];
    loop {
        let n = tail.read(&mut buf)?;
        if n == 0 {
            break;
        }
        if buf[..n].iter().any(|b| *b != 0) {
            return Ok(false);
        }
        remaining += n;
    }
    Ok(remaining >= 512 && stock && config && program)
}

pub(crate) fn save(link: &mut impl Connection, reviewed: &Checked, root: &Path) -> Result<PathBuf> {
    let dir = root.join(&reviewed.unit);
    fs::create_dir_all(&dir).map_err(|_| "space")?;
    if dir.is_symlink() {
        return Err("backup");
    }
    let mut part = tempfile::Builder::new()
        .prefix(".partial-")
        .tempfile_in(&dir)
        .map_err(|_| "space")?;
    let mut out = Bounded {
        file: part.as_file_mut(),
        written: 0,
        hash: Sha256::new(),
    };
    link.stream(READ, &mut out).map_err(|_| "backup")?;
    out.flush().map_err(|_| "space")?;
    out.file.sync_all().map_err(|_| "space")?;
    let written = out.written;
    let hash = out.hash.finalize();
    let mut file = part.reopen().map_err(|_| "backup")?;
    let mut stored = Sha256::new();
    if io::copy(&mut file, &mut stored).map_err(|_| "backup")? != written
        || stored.finalize() != hash
        || !verify(part.reopen().map_err(|_| "backup")?, &reviewed.ui).unwrap_or(false)
    {
        return Err("backup");
    }
    let path = dir.join(format!("{hash:x}.tar"));
    match part.persist_noclobber(&path) {
        Ok(_) => {
            #[cfg(unix)]
            File::open(&dir)
                .and_then(|d| d.sync_all())
                .map_err(|_| "backup")?;
        }
        Err(error) if error.error.kind() == io::ErrorKind::AlreadyExists && !path.is_symlink() => {
            // A retry may produce exactly the same archive.
            let mut current = File::open(&path).map_err(|_| "backup")?;
            let mut saved = Sha256::new();
            io::copy(&mut current, &mut saved).map_err(|_| "backup")?;
            if saved.finalize() != hash {
                return Err("backup");
            }
        }
        _ => return Err("backup"),
    }
    Ok(path)
}
