//! Logitech settings export for a USB-identified Hub over a single, already
//! trusted owner session. Nothing is staged on the Hub. No recovery image,
//! account material, or firmware command is part of this protocol.
use super::{backup, unit_id::UnitId};
use crate::hub_ssh::{Remote, SshError};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    path::{Path, PathBuf},
    time::{Duration, SystemTime},
};

#[cfg(any(test, feature = "stock-export-preview"))]
pub mod fixture;
mod local_tar;
mod readback;
#[cfg(test)]
mod tests;

const MAX_BYTES: u64 = 128 * 1024 * 1024;
const WAIT: Duration = Duration::from_secs(20);
const STREAM_IDLE: Duration = Duration::from_secs(40);
const STOCK: &str = "test -d /cache && test -d /data && test ! -L /cache && test ! -L /data && test ! -e /data/harmony && uname -r";
// An empty mount point is not proof the partition was mounted. Include hidden
// names. Only the boolean result is retained, never the directory listing.
const CACHE: &str =
    "test -r /cache && test -x /cache && grep -q ' /cache ' /proc/mounts && LC_ALL=C ls -A /cache";
const TAR: [&str; 4] = [
    "/bin/tar",
    "/usr/bin/tar",
    "/bin/busybox tar",
    "/usr/bin/busybox tar",
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Method {
    HubArchive,
    ComputerArchive,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Progress {
    Checking,
    Copying(Method, u64),
    CheckingFiles,
    Verifying,
}

/// Deliberately free of paths, device identifiers, SSH output and archive data.
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum Error {
    #[error("The SSH connection stopped or did not return a result.")]
    Connection,
    #[error("This is not the selected Logitech Hub, or its identity could not be confirmed.")]
    Identity,
    #[error("This Hub could not confirm both Logitech settings folders.")]
    Folders,
    #[error("This Hub cannot make a TAR or supply a complete read-only file list with metadata.")]
    Tools,
    #[error("The Hub could not supply file sizes, times and ownership for the local TAR.")]
    Metadata,
    #[error("One or more items cannot be copied safely with the Hub’s file tools.")]
    Unsupported,
    #[error("The Hub could not read all of its settings. No complete archive was received.")]
    Read,
    #[error("The settings changed during the copy. Wait for the Hub to be idle and retry.")]
    Changed,
    #[error("The export did not pass the /cache and /data checks.")]
    Archive,
    #[error("The archive does not match its SHA-256 checksum or is missing.")]
    Digest,
    #[error("The private backup folder could not save the archive. Check space and permissions.")]
    Local,
}

impl From<io::Error> for Error {
    fn from(_: io::Error) -> Self {
        Self::Local
    }
}
impl From<SshError> for Error {
    fn from(e: SshError) -> Self {
        if matches!(e, SshError::Local(_)) {
            Self::Local
        } else {
            Self::Connection
        }
    }
}

#[derive(Clone, Debug)]
pub struct Receipt {
    unit: UnitId,
    path: PathBuf,
    method: Method,
    digest: String,
    entries: usize,
    bytes: u64,
    empty_cache: bool,
}

impl Receipt {
    pub fn path(&self) -> &Path {
        &self.path
    }
    pub fn sha256(&self) -> &str {
        &self.digest
    }
    pub fn method(&self) -> Method {
        self.method
    }
    pub fn entries(&self) -> usize {
        self.entries
    }
    pub fn bytes(&self) -> u64 {
        self.bytes
    }
    pub fn empty_cache(&self) -> bool {
        self.empty_cache
    }
    fn checksum_line(&self) -> String {
        format!(
            "{}  {}\n",
            self.digest,
            self.path
                .file_name()
                .expect("generated filename")
                .to_string_lossy()
        )
    }
    /// Never reconstruct an approval from a path, IP or previously saved file.
    pub fn verify(&self, selected: UnitId) -> Result<(), Error> {
        if selected != self.unit {
            return Err(Error::Identity);
        }
        let sha = self.path.with_extension("tar.sha256");
        let attrs = |path: &Path| fs::symlink_metadata(path).map_err(|_| Error::Digest);
        let expected = self.checksum_line();
        let a = attrs(&self.path)?;
        let b = attrs(&sha)?;
        if !a.is_file()
            || !b.is_file()
            || a.len() != self.bytes
            || b.len() != expected.len() as u64
            || fs::read(&sha).map_err(|_| Error::Digest)? != expected.as_bytes()
            || disk_digest(&self.path)? != self.digest
        {
            return Err(Error::Digest);
        }
        // The bytes are identical to those that already passed full readback.
        Ok(())
    }
}

struct HashWriter<'a>(&'a mut Sha256);

impl Write for HashWriter<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.0.update(bytes);
        Ok(bytes.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn disk_digest(path: &Path) -> Result<String, Error> {
    let f = File::open(path).map_err(|_| Error::Digest)?;
    let mut hash = Sha256::new();
    let mut writer = HashWriter(&mut hash);
    if io::copy(&mut f.take(MAX_BYTES + 1), &mut writer).map_err(|_| Error::Digest)? > MAX_BYTES {
        return Err(Error::Archive);
    }
    Ok(hex(&hash.finalize()))
}

/// The first failed step wins. Never turn a disconnected channel into an
/// unsupported command, and never log stdout or stderr.
fn status(code: Option<u32>) -> Result<bool, Error> {
    match code {
        Some(0) => Ok(true),
        None | Some(255) => Err(Error::Connection),
        _ => Ok(false),
    }
}
pub fn verify_selected(remote: &mut dyn Remote, unit: UnitId) -> Result<(), Error> {
    if UnitId::from_session(remote)? != Some(unit) {
        return Err(Error::Identity);
    }
    let reply = remote.exec(STOCK, b"", WAIT)?;
    let kernel = reply.stdout_text();
    let stock = kernel.trim().strip_prefix("2.6.").is_some_and(|rest| {
        rest.starts_with(|c: char| c.is_ascii_digit())
            && rest
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"._+-".contains(&b))
    });
    if !status(reply.status)? || !reply.stderr.is_empty() || !stock {
        return Err(Error::Folders);
    }
    Ok(())
}
fn cache_empty(remote: &mut dyn Remote) -> Result<Option<bool>, Error> {
    let out = remote.exec(CACHE, b"", WAIT)?;
    Ok((status(out.status)? && out.stderr.is_empty()).then_some(out.stdout.is_empty()))
}

struct Limited<W> {
    inner: W,
    left: u64,
    overflow: bool,
}
impl<W> Limited<W> {
    fn new(inner: W, left: u64) -> Self {
        Self {
            inner,
            left,
            overflow: false,
        }
    }
}
impl<W: Write> Write for Limited<W> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        if bytes.len() as u64 > self.left {
            self.overflow = true;
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "unexpected length",
            ));
        }
        let n = self.inner.write(bytes)?;
        self.left -= n as u64;
        Ok(n)
    }
    fn flush(&mut self) -> io::Result<()> {
        self.inner.flush()
    }
}

struct Capture<'a> {
    writer: Limited<&'a mut File>,
    hash: Sha256,
}
impl Write for Capture<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        let n = self.writer.write(bytes)?;
        self.hash.update(&bytes[..n]);
        Ok(n)
    }
    fn flush(&mut self) -> io::Result<()> {
        self.writer.flush()
    }
}

fn native_tar(remote: &mut dyn Remote) -> Result<Option<&'static str>, Error> {
    for tool in TAR {
        // A real stream over the same SSH channel family as the capture. No
        // dependence on /etc/hosts, shell symlinks or a writable temp folder.
        let command = format!("cd / && {tool} -cf - dev/null");
        let mut sink = Limited::new(io::sink(), 64 * 1024);
        let result = remote.exec_to(&command, &mut sink, WAIT, &mut |_| {});
        if sink.overflow {
            return Err(Error::Archive);
        }
        let (code, err) = result?;
        if status(code)? && err.is_empty() && sink.left < 64 * 1024 {
            return Ok(Some(tool));
        }
    }
    Ok(None)
}

/// A fresh, non-overwriting partial. Only a complete, flushed and reread file
/// gets a .tar name. Hard links provide no-replace publication on NTFS/APFS.
/// On failure remove only names made by this invocation, never older snapshots.
struct Partial {
    part: PathBuf,
    final_path: PathBuf,
    made_checksum: bool,
    made_archive: bool,
    committed: bool,
}
fn create(path: &Path) -> io::Result<File> {
    let mut opts = OpenOptions::new();
    opts.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        opts.mode(0o600);
    }
    opts.open(path)
}
impl Partial {
    fn begin(dir: &Path) -> Result<(Self, File), Error> {
        let mut opts = fs::DirBuilder::new();
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            opts.mode(0o700);
        }
        opts.recursive(true).create(dir)?;
        if !fs::symlink_metadata(dir)?.is_dir() {
            return Err(Error::Local);
        }
        let stamp = backup::timestamp(SystemTime::now());
        for number in 0..1000 {
            let suffix = if number == 0 {
                String::new()
            } else {
                format!("_{number:03}")
            };
            let final_path = dir.join(format!("stock_hub_backup_{stamp}{suffix}.tar"));
            if final_path.try_exists()? || final_path.with_extension("tar.sha256").try_exists()? {
                continue;
            }
            let part = final_path.with_extension("tar.partial");
            match create(&part) {
                Ok(file) => {
                    return Ok((
                        Self {
                            part,
                            final_path,
                            made_checksum: false,
                            made_archive: false,
                            committed: false,
                        },
                        file,
                    ))
                }
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(e.into()),
            }
        }
        Err(Error::Local)
    }
    fn publish(mut self, receipt: Receipt) -> Result<Receipt, Error> {
        let mut sum = create(&self.final_path.with_extension("tar.sha256"))?;
        self.made_checksum = true;
        sum.write_all(receipt.checksum_line().as_bytes())?;
        sum.sync_all()?;
        drop(sum);
        fs::hard_link(&self.part, &self.final_path)?;
        self.made_archive = true;
        receipt.verify(receipt.unit)?;
        fs::remove_file(&self.part)?;
        self.committed = true;
        Ok(receipt)
    }
}
impl Drop for Partial {
    fn drop(&mut self) {
        if !self.committed {
            if self.made_archive {
                let _ = fs::remove_file(&self.final_path);
            }
            if self.made_checksum {
                let _ = fs::remove_file(self.final_path.with_extension("tar.sha256"));
            }
            let _ = fs::remove_file(&self.part);
        }
    }
}

/// The caller supplies a strictly verified owner session and the identity
/// selected over USB. The session never reconnects during a capture.
pub fn export(
    remote: &mut dyn Remote,
    unit: UnitId,
    dir: &Path,
    notify: &mut dyn FnMut(Progress),
) -> Result<Receipt, Error> {
    notify(Progress::Checking);
    verify_selected(remote, unit)?;
    let before = cache_empty(remote)?;
    let tar = native_tar(remote)?;
    let (partial, mut file) = Partial::begin(dir)?;
    let mut writer = Capture {
        writer: Limited::new(&mut file, MAX_BYTES),
        hash: Sha256::new(),
    };
    let (method, expected) = if let Some(tool) = tar {
        let method = Method::HubArchive;
        notify(Progress::Copying(method, 0));
        let result = remote.exec_to(
            &format!("cd / && {tool} -cf - cache data"),
            &mut writer,
            STREAM_IDLE,
            &mut |n| notify(Progress::Copying(method, n)),
        );
        if writer.writer.overflow {
            return Err(Error::Archive);
        }
        let (code, err) = result?;
        if !status(code)? || !err.is_empty() {
            return Err(Error::Read);
        }
        (method, None)
    } else {
        notify(Progress::CheckingFiles);
        let expected = local_tar::build(remote, &mut writer, notify)?;
        (Method::ComputerArchive, Some(expected))
    };
    let digest = hex(&writer.hash.finalize());
    file.sync_all()?;
    drop(file);
    let after = cache_empty(remote)?;
    verify_selected(remote, unit)?;
    if before != after {
        return Err(Error::Changed);
    }
    notify(Progress::Verifying);
    let (bytes, entries, empty_cache) =
        readback::check(&partial.part, before == Some(true), expected.as_ref())?;
    if disk_digest(&partial.part)? != digest {
        return Err(Error::Digest);
    }
    let path = partial.final_path.clone();
    partial.publish(Receipt {
        unit,
        path,
        method,
        digest,
        entries,
        bytes,
        empty_cache,
    })
}
