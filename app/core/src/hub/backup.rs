//! The stock backup: everything in `/cache` and `/data` of a rooted Hub still on the stock
//! firmware, copied to this computer as one tar archive before anything of the Hub is changed.
//!
//! Port of `backup_stock_partitions` of `tools/root_hub_usb.py` (`--backup-only` there), with the
//! same commands on the Hub and the same files here, so `tools/restore_stock.py` finds what this
//! saves:
//!
//! 1. The BusyBox to use. The stock system's own has no `tar` that works for this: a BusyBox for
//!    the stock kernel, the 2017.05-toolchain build (`build/build_busybox.sh`, `tools/bin/busybox`
//!    in a release), is staged to `/tmp/busybox` unless the Hub has one that passes the check, and
//!    removed again at the end. A build for the Linux 6.18 system does not pass: its `tar` stops at
//!    the first file on the 2.6 kernel.
//! 2. The Hub must still be stock (the 2.6 kernel, no `/data/harmony`): a backup of a Hub that
//!    is not is no stock backup.
//! 3. Require a clean TAR exit, complete file bodies, non-empty files in both roots and both
//!    end blocks. Verify the private partial copy before publishing a unique UTC-dated TAR.
//! 4. Preserve the first golden copy and, in backup-only mode, any previous latest copy.
//!    The Python stock backup entry point uses the same verification and naming rules.

use std::fs;
use std::io::BufWriter;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde::Serialize;
use thiserror::Error;

use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

/// Prints the path of a BusyBox the Hub has already (a run before staged one), or an empty line.
pub const BUSYBOX_LOOKUP: &str = "if [ -x /cache/bin/busybox ]; then echo /cache/bin/busybox; \
     elif [ -x /data/harmony/bin/busybox ]; then echo /data/harmony/bin/busybox; \
     elif [ -x /tmp/busybox ]; then echo /tmp/busybox; else echo ''; fi";

/// The places [`BUSYBOX_LOOKUP`] can answer.
const HUB_BUSYBOXES: [&str; 3] = [
    "/cache/bin/busybox",
    "/data/harmony/bin/busybox",
    STAGED_BUSYBOX,
];

/// The kernel, and `harmony-ng` when Harmony-NG is installed.
pub const STOCK_CHECK: &str = "uname -r; [ -e /data/harmony ] && echo harmony-ng; true";

/// Run after a BusyBox path: succeeds only when its `tar` can read a file on this kernel.
pub const BUSYBOX_PROBE: &str = "tar -cf - /etc/passwd >/dev/null 2>&1";

/// Where the BusyBox from this computer goes on the Hub.
pub const STAGED_BUSYBOX: &str = "/tmp/busybox";

/// Names another stock BusyBox than the one of the Harmony-NG folder.
pub const BUSYBOX_ENV: &str = "HNG_STOCK_BUSYBOX";

/// The folder, in the Harmony-NG folder, the Python tools keep their backups in.
pub const BACKUP_DIR: &str = "backups";
/// The newest stock backup, the one `restore_stock.py` takes first.
pub const LATEST: &str = "stock_hub_backup_latest.tar";
/// The first stock backup, never replaced.
pub const GOLDEN: &str = "golden_hub_backup.tar";

/// Even an empty TAR must have two end blocks.
const MIN_BYTES: u64 = 1024;
/// The copy stops when the Hub sends nothing for this long.
const COPY_IDLE: Duration = Duration::from_secs(60);
const QUICK: Duration = Duration::from_secs(30);
const STAGING: Duration = Duration::from_secs(120);

/// What a backup needs to know.
#[derive(Debug, Clone)]
pub struct Request {
    /// Where the archives go: `backups` of the Harmony-NG folder, for `restore_stock.py`.
    pub dir: PathBuf,
    /// The stock BusyBox on this computer, staged when the Hub has none that works
    /// ([`find_stock_busybox`]).
    pub busybox: Option<PathBuf>,
    /// Keep a `stock_hub_backup_latest.tar` there already (`--backup-only` of the Python tool, a
    /// Hub rooted earlier: the backup from before may be the closer one to stock). The new backup
    /// is still saved, under its date.
    pub keep_latest: bool,
}

/// Where the backup is, for progress.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    /// Checking that the Hub is stock, and its BusyBox.
    Checking,
    /// Sending this computer's BusyBox to the Hub.
    StagingBusybox { bytes: u64 },
    /// Copying; `bytes` so far.
    Copying { bytes: u64 },
    /// Reading the archive back.
    Verifying,
}

/// A backup taken.
#[derive(Debug, Clone, Serialize)]
pub struct Backup {
    pub host: String,
    /// The archive, named with its date.
    pub path: PathBuf,
    pub bytes: u64,
    pub entries: usize,
    pub seconds: f64,
    /// `stock_hub_backup_latest.tar`.
    pub latest: PathBuf,
    /// The latest was there already and kept ([`Request::keep_latest`]).
    pub latest_kept: bool,
    /// `golden_hub_backup.tar`, when this backup made it.
    pub golden_created: Option<PathBuf>,
    /// The BusyBox that read the Hub: one it had, or [`STAGED_BUSYBOX`] from this computer.
    pub busybox: String,
}

impl Output for Backup {
    fn render_text(&self) -> String {
        let mut text = format!(
            "Stock backup of {} saved: {} ({:.2} MB, {} entries, {:.1} s).",
            self.host,
            self.path.display(),
            self.bytes as f64 / (1024.0 * 1024.0),
            self.entries,
            self.seconds
        );
        if self.latest_kept {
            text.push_str(&format!(
                "\nKept {}: a backup from before (restore the new one with \
                 restore_stock.py --backup {}).",
                LATEST,
                self.path.display()
            ));
        } else {
            text.push_str(&format!("\nUpdated {}.", self.latest.display()));
        }
        if let Some(golden) = &self.golden_created {
            text.push_str(&format!(
                "\nMade {}: the first stock backup, kept for good.",
                golden.display()
            ));
        }
        text
    }
}

/// Why no backup was taken. Nothing was saved, and nothing of the Hub was changed: a BusyBox
/// staged for the backup is removed.
#[derive(Debug, Error)]
pub enum BackupError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    /// The Hub did not answer a check.
    #[error("the Hub did not answer the check before the backup ({0})")]
    CheckIncomplete(String),

    /// The Hub is not on the stock firmware any more.
    #[error(
        "this Hub is no longer stock: {reason}. A backup now would not be a stock backup, so \
         nothing was saved. The stock state is only in backups taken before, if any ({}: {GOLDEN}, \
         stock_hub_backup_<date>.tar)",
        dir.display()
    )]
    NotStock { reason: String, dir: PathBuf },

    /// The Hub has no BusyBox that works, and none was found here.
    #[error(
        "no BusyBox for the stock Hub on this computer: it is tools/bin/busybox in the Harmony-NG \
         release (or payload/bin/busybox_stock from build/build_busybox.sh with \
         TOOLCHAIN_VER=2017.05). Run from the Harmony-NG folder, or name it with {BUSYBOX_ENV}"
    )]
    NoBusybox,

    /// The BusyBox file here is not one for the Hub.
    #[error("{} is not a BusyBox for the Hub: {reason}", path.display())]
    BusyboxFile { path: PathBuf, reason: String },

    /// The BusyBox could not be sent to the Hub.
    #[error("the BusyBox could not be copied to the Hub ({0})")]
    Staging(String),

    /// The BusyBox sent does not work on the stock kernel.
    #[error(
        "the BusyBox from {} does not run on this Hub (its tar cannot read a file): it is not \
         the build for the stock kernel (the 2017.05 toolchain)",
        path.display()
    )]
    BusyboxDoesNotRun { path: PathBuf },

    /// `tar` on the Hub failed.
    #[error("tar on the Hub failed (exit status {})", status.map_or_else(|| "none".to_owned(), |s| s.to_string()))]
    Tar { status: Option<u32> },

    /// What came back is too small to be a backup.
    #[error("the backup is empty or cut off ({bytes} bytes)")]
    Empty { bytes: u64 },

    /// An archive with nothing in it: `tar` could read no file.
    #[error("the backup archive has no entries: nothing was read from /cache and /data")]
    NoEntries,

    /// The archive does not read back.
    #[error("the backup archive does not read back: {0}")]
    Damaged(String),

    /// Writing here failed.
    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },
}

/// Names the Harmony-NG folder outright, ahead of the search of [`harmony_folder`]: the macOS
/// setup app sets it when the system runs it from a copy away from its folder (App Translocation).
pub const FOLDER_ENV: &str = "HARMONY_NG_FOLDER";

/// A packaged download keeps the payload alongside the executable or macOS app.
pub fn packaged_folder(program_dir: &Path) -> Option<PathBuf> {
    let root = if program_dir.ends_with("Contents/MacOS") {
        program_dir.ancestors().nth(3)?
    } else {
        program_dir
    };
    let folder = root.join("Hub files");
    is_release_folder(&folder).then_some(folder)
}

fn is_release_folder(folder: &Path) -> bool {
    folder.join("tools/root_hub_usb.py").is_file()
        || (folder.join("VERSION").is_file()
            && folder.join("bin/hub_daemon").is_file()
            && folder.join("bin/hub_rf").is_file()
            && folder.join("tools/bin/busybox").is_file())
}

/// An explicit folder takes precedence over a packaged download, then a legacy
/// release or checkout. The legacy layout has a folder that holds
/// `tools/root_hub_usb.py`. [`FOLDER_ENV`] when it names one; else looked for from the current
/// folder and from the program's own, and up from each (a macOS app bundle inside the folder is
/// found from `Contents/MacOS`).
pub fn harmony_folder() -> Option<PathBuf> {
    let named = std::env::var_os(FOLDER_ENV)
        .filter(|p| !p.is_empty())
        .map(PathBuf::from);
    let program = std::env::current_exe()
        .ok()
        .and_then(|exe| exe.parent().map(Path::to_owned));
    let starts = [
        program.as_deref().and_then(packaged_folder),
        std::env::current_dir().ok(),
        program,
    ];
    find_harmony_folder(named, starts.into_iter().flatten())
}

/// [`harmony_folder`] from `named` and `starts`.
pub fn find_harmony_folder(
    named: Option<PathBuf>,
    starts: impl IntoIterator<Item = PathBuf>,
) -> Option<PathBuf> {
    let is_folder = is_release_folder;
    if let Some(dir) = named.filter(|d| is_folder(d)) {
        return Some(dir);
    }
    starts
        .into_iter()
        .flat_map(|start| start.ancestors().map(Path::to_owned).collect::<Vec<_>>())
        .find(|dir| is_folder(dir))
}

/// The stock BusyBox on this computer: [`BUSYBOX_ENV`], else where the Python tools look in
/// `folder` (`tools/bin/busybox` of a release, `payload/bin/busybox_stock` of a build).
pub fn find_stock_busybox(folder: Option<&Path>) -> Option<PathBuf> {
    if let Some(path) = std::env::var_os(BUSYBOX_ENV).filter(|p| !p.is_empty()) {
        return Some(PathBuf::from(path));
    }
    let folder = folder?;
    [
        folder.join("tools").join("bin").join("busybox"),
        folder.join("payload").join("bin").join("busybox_stock"),
        folder.join("bin").join("busybox"),
    ]
    .into_iter()
    .find(|path| path.is_file())
}

/// Takes the stock backup of the Hub at the other end of `remote`.
pub fn backup_stock(
    remote: &mut dyn Remote,
    request: &Request,
    progress: &mut dyn FnMut(Stage),
) -> Result<Backup, BackupError> {
    backup_stock_checked(remote, request, None, progress)
}

/// Setup pins the backup tool against its embedded inventory. Verify the same
/// buffer that will be sent, even if the file changes during the USB checks.
pub fn backup_stock_checked(
    remote: &mut dyn Remote,
    request: &Request,
    tool_sha256: Option<&str>,
    progress: &mut dyn FnMut(Stage),
) -> Result<Backup, BackupError> {
    progress(Stage::Checking);
    let local = |path: &Path| {
        let path = path.to_owned();
        move |error| BackupError::Local { path, error }
    };
    fs::create_dir_all(&request.dir).map_err(local(&request.dir))?;

    let lookup = remote.exec(BUSYBOX_LOOKUP, b"", QUICK)?;
    if !lookup.success() {
        return Err(BackupError::CheckIncomplete(failed(
            "the BusyBox lookup",
            &lookup,
        )));
    }
    let stock = remote.exec(STOCK_CHECK, b"", QUICK)?;
    // an answer without a kernel line (uname missing, a dropped connection) is no answer
    if !stock.success() || stock.stdout_text().split_whitespace().next().is_none() {
        return Err(BackupError::CheckIncomplete(failed(
            "the stock check",
            &stock,
        )));
    }
    if let Some(reason) = not_stock_reason(&stock.stdout_text()) {
        return Err(BackupError::NotStock {
            reason,
            dir: request.dir.clone(),
        });
    }

    let on_hub = lookup.stdout_text().trim().to_owned();
    let (busybox, staged) = pick_busybox(remote, &on_hub, request, tool_sha256, progress)?;
    let taken = copy(remote, &busybox, request, progress);
    if staged {
        // best effort, as the Python tool: a /tmp file goes at the next restart anyway
        let _ = remote.exec(
            &format!("rm -f {STAGED_BUSYBOX}"),
            b"",
            Duration::from_secs(15),
        );
    }
    let mut backup = taken?;
    backup.busybox = busybox;
    Ok(backup)
}

/// Why the answer of [`STOCK_CHECK`] is not a stock Hub, or `None` when it is.
pub fn not_stock_reason(answer: &str) -> Option<String> {
    let words: Vec<&str> = answer.split_whitespace().collect();
    if words.contains(&"harmony-ng") {
        return Some("Harmony-NG is installed (/data/harmony)".to_owned());
    }
    match words.as_slice() {
        [kernel]
            if kernel.strip_prefix("2.6.").is_some_and(|rest| {
                rest.starts_with(|c: char| c.is_ascii_digit())
                    && rest
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b"._+-".contains(&b))
            }) =>
        {
            None
        }
        [kernel]
            if kernel.bytes().all(|b| {
                b.is_ascii_digit() || b == b'.' || b == b'-' || b.is_ascii_alphabetic()
            }) =>
        {
            Some(format!("it runs Linux {kernel}, not the stock 2.6 kernel"))
        }
        _ => Some("the Hub's stock kernel could not be confirmed".to_owned()),
    }
}

/// The BusyBox to use: the Hub's own when it passes the check, else this computer's staged and
/// checked (a copy on the Hub that fails, a wrong build staged by an earlier run, never blocks a
/// good one from here). Returns its path on the Hub, and whether it was staged.
fn pick_busybox(
    remote: &mut dyn Remote,
    on_hub: &str,
    request: &Request,
    tool_sha256: Option<&str>,
    progress: &mut dyn FnMut(Stage),
) -> Result<(String, bool), BackupError> {
    if HUB_BUSYBOXES.contains(&on_hub) && runs(remote, on_hub)? {
        return Ok((on_hub.to_owned(), false));
    }
    let path = request.busybox.as_deref().ok_or(BackupError::NoBusybox)?;
    let bytes = fs::read(path).map_err(|error| BackupError::BusyboxFile {
        path: path.to_owned(),
        reason: error.to_string(),
    })?;
    if let Some(pin) = tool_sha256 {
        use sha2::{Digest, Sha256};
        let actual: String = Sha256::digest(&bytes)
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect();
        if actual != pin {
            return Err(BackupError::BusyboxFile {
                path: path.to_owned(),
                reason: "the archive tool does not match this Setup release".into(),
            });
        }
    }
    if let Some(reason) = not_a_hub_program(&bytes) {
        return Err(BackupError::BusyboxFile {
            path: path.to_owned(),
            reason,
        });
    }
    progress(Stage::StagingBusybox {
        bytes: bytes.len() as u64,
    });
    let cleanup = |remote: &mut dyn Remote| {
        let _ = remote.exec(
            &format!("rm -f {STAGED_BUSYBOX}"),
            b"",
            Duration::from_secs(15),
        );
    };
    let sent = remote.exec(
        &format!("cat > {STAGED_BUSYBOX} && chmod 755 {STAGED_BUSYBOX}"),
        &bytes,
        STAGING,
    );
    match sent {
        Ok(out) if out.success() => {}
        Ok(out) => {
            cleanup(remote);
            return Err(BackupError::Staging(failed("the copy", &out)));
        }
        Err(e) => {
            cleanup(remote);
            return Err(e.into());
        }
    }
    match runs(remote, STAGED_BUSYBOX) {
        Ok(true) => Ok((STAGED_BUSYBOX.to_owned(), true)),
        outcome => {
            cleanup(remote);
            outcome?;
            Err(BackupError::BusyboxDoesNotRun {
                path: path.to_owned(),
            })
        }
    }
}

/// Whether the BusyBox at `path` on the Hub can read a file with its `tar`.
fn runs(remote: &mut dyn Remote, path: &str) -> Result<bool, BackupError> {
    Ok(remote
        .exec(
            &format!("{path} {BUSYBOX_PROBE}"),
            b"",
            Duration::from_secs(60),
        )?
        .success())
}

/// Why `bytes` cannot run on the Hub: it must be a 32-bit big-endian MIPS ELF program.
fn not_a_hub_program(bytes: &[u8]) -> Option<String> {
    if bytes.len() < 20 || &bytes[..4] != b"\x7fELF" {
        return Some("not a program (no ELF header)".to_owned());
    }
    if bytes[4] != 1 || bytes[5] != 2 || bytes[18..20] != [0, 8] {
        return Some(
            "a program for another processor (the Hub is 32-bit big-endian MIPS)".to_owned(),
        );
    }
    None
}

fn local(path: &Path) -> impl FnOnce(std::io::Error) -> BackupError + '_ {
    |error| BackupError::Local {
        path: path.to_owned(),
        error,
    }
}

/// A private, exclusively created file in the destination filesystem. A failed
/// transaction removes only its own partial copy, including on early return.
struct Partial(PathBuf);

impl Partial {
    fn new(dir: &Path) -> Result<(Self, fs::File), BackupError> {
        let mut options = fs::OpenOptions::new();
        options.write(true).create_new(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o600);
        }
        for i in 0..1000 {
            let path = dir.join(format!(".stock-{}-{i}.part", std::process::id()));
            match options.open(&path) {
                Ok(file) => return Ok((Self(path), file)),
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(local(&path)(e)),
            }
        }
        Err(BackupError::CheckIncomplete(
            "no free temporary backup name".into(),
        ))
    }

    /// Install the completed file without replacing a previous recovery copy.
    fn publish_new(&self, path: &Path) -> Result<bool, BackupError> {
        match fs::hard_link(&self.0, path) {
            Ok(()) => Ok(true),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => Ok(false),
            Err(e) => Err(local(path)(e)),
        }
    }

    fn publish_dated(&self, dir: &Path, date: &str) -> Result<PathBuf, BackupError> {
        for index in 0..1000 {
            let suffix = if index == 0 {
                String::new()
            } else {
                format!("_{index:02}")
            };
            let path = dir.join(format!("stock_hub_backup_{date}{suffix}.tar"));
            if self.publish_new(&path)? {
                return Ok(path);
            }
        }
        Err(BackupError::CheckIncomplete(
            "no free dated backup name".into(),
        ))
    }
}

impl Drop for Partial {
    fn drop(&mut self) {
        if !self.0.as_os_str().is_empty() {
            let _ = fs::remove_file(&self.0);
        }
    }
}

/// Always use an independent copy for a recovery alias. Opening the live alias
/// for writing could truncate a previous backup before a disk-full error.
fn copy_alias(source: &Path, dest: &Path, keep: bool) -> Result<bool, BackupError> {
    if keep && dest.try_exists().map_err(local(dest))? {
        return Ok(false);
    }
    let (mut part, mut output) = Partial::new(dest.parent().unwrap())?;
    let mut input = fs::File::open(source).map_err(local(source))?;
    let bytes = std::io::copy(&mut input, &mut output).map_err(local(dest))?;
    if bytes != input.metadata().map_err(local(source))?.len() {
        return Err(BackupError::Damaged("short local copy".into()));
    }
    output.sync_all().map_err(local(dest))?;
    drop(output);
    if keep {
        part.publish_new(dest)
    } else {
        fs::rename(&part.0, dest).map_err(local(dest))?;
        part.0.clear(); // the temporary name is now free for another copy
        Ok(true)
    }
}

/// Streams the archive, checks it, and puts it in place.
fn copy(
    remote: &mut dyn Remote,
    busybox: &str,
    request: &Request,
    progress: &mut dyn FnMut(Stage),
) -> Result<Backup, BackupError> {
    let started = Instant::now();
    let date = timestamp(SystemTime::now());
    let (part, file) = Partial::new(&request.dir)?;
    let mut out = BufWriter::with_capacity(256 * 1024, file);
    let (status, _) = remote.exec_to(
        &format!("{busybox} tar -cf - /cache /data 2>/dev/null"),
        &mut out,
        COPY_IDLE,
        &mut |bytes| progress(Stage::Copying { bytes }),
    )?;
    let file = out
        .into_inner()
        .map_err(|e| local(&part.0)(e.into_error()))?;
    // A warning may mean a file changed or was skipped. Never certify it.
    if status != Some(0) {
        return Err(BackupError::Tar { status });
    }
    file.sync_all().map_err(local(&part.0))?;
    drop(file);
    progress(Stage::Verifying);
    let (bytes, entries) = verify_stock_archive(&part.0)?;
    let path = part.publish_dated(&request.dir, &date)?;
    let latest = request.dir.join(LATEST);
    let golden = request.dir.join(GOLDEN);
    let latest_kept = !copy_alias(&path, &latest, request.keep_latest)?;
    let golden_created = copy_alias(&path, &golden, true)?.then_some(golden);
    Ok(Backup {
        host: remote.host().to_owned(),
        path,
        bytes,
        entries,
        seconds: started.elapsed().as_secs_f64(),
        latest,
        latest_kept,
        golden_created,
        busybox: String::new(),
    })
}

/// Read a plain stock TAR without extracting it. This establishes readability
/// and coverage only. A TAR has no payload checksums or proof of device identity.
pub fn verify_stock_archive(path: &Path) -> Result<(u64, usize), BackupError> {
    use std::io::Read;
    let file = fs::File::open(path).map_err(local(path))?;
    let bytes = file.metadata().map_err(local(path))?.len();
    if bytes < MIN_BYTES {
        return Err(BackupError::Empty { bytes });
    }
    let mut archive = tar::Archive::new(std::io::BufReader::new(file));
    let damaged = |e: std::io::Error| BackupError::Damaged(e.to_string());
    let mut roots = [false; 2];
    let mut count = 0;
    for entry in archive.entries().map_err(damaged)? {
        let mut entry = entry.map_err(damaged)?;
        let name = entry.path_bytes();
        let mut parts = name
            .split(|&c| c == b'/')
            .filter(|p| !p.is_empty() && *p != b".");
        let root = match parts.next() {
            Some(b"cache") => 0,
            Some(b"data") => 1,
            _ => return Err(BackupError::Damaged("unexpected backup path".into())),
        };
        let child = parts.clone().next().is_some();
        if name.contains(&b'\\') || parts.any(|p| p == b"..") {
            return Err(BackupError::Damaged("unexpected backup path".into()));
        }
        let kind = entry.header().entry_type();
        if kind.is_gnu_sparse() || (kind.is_file() && !child) {
            return Err(BackupError::Damaged("unexpected backup file".into()));
        }
        let read = std::io::copy(&mut entry, &mut std::io::sink()).map_err(damaged)?;
        if read != entry.size() {
            return Err(BackupError::Damaged("a file was cut off".into()));
        }
        if kind.is_file() && read > 0 {
            roots[root] = true;
        }
        count += 1;
    }
    if count == 0 {
        return Err(BackupError::NoEntries);
    }
    // tar::Archive stops at the first zero block or EOF. Require the second
    // block and allow only whole, all-zero padding blocks after it.
    let mut tail = archive.into_inner();
    let mut block = [0; 8192];
    let mut zeros = 0;
    loop {
        let n = tail.read(&mut block).map_err(damaged)?;
        if n == 0 {
            break;
        }
        if block[..n].iter().any(|&b| b != 0) {
            return Err(BackupError::Damaged("unexpected trailing data".into()));
        }
        zeros += n;
    }
    if bytes % 512 != 0 || zeros < 512 {
        return Err(BackupError::Damaged("incomplete TAR end markers".into()));
    }
    if roots != [true, true] {
        return Err(BackupError::Damaged(
            "expected readable, non-empty files in both /cache and /data".into(),
        ));
    }
    Ok((bytes, count))
}

/// `YYYYmmdd_HHMMSS` in UTC, the Python tool's name pattern.
pub(crate) fn timestamp(at: SystemTime) -> String {
    let secs = at.duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs());
    let (days, rest) = (secs / 86_400, secs % 86_400);
    // days since 1970-01-01 to a civil date (Howard Hinnant's algorithm)
    let z = days as i64 + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = yoe + era * 400 + i64::from(month <= 2);
    format!(
        "{year:04}{month:02}{day:02}_{:02}{:02}{:02}",
        rest / 3600,
        rest % 3600 / 60,
        rest % 60
    )
}

/// A command that answered with a failure, in a few words: its exit status and its first error
/// line.
fn failed(what: &str, out: &crate::hub_ssh::Output) -> String {
    let status = out.status.map_or_else(
        || "no exit status".to_owned(),
        |s| format!("exit status {s}"),
    );
    match out.stderr_text().lines().next() {
        Some(line) if !line.is_empty() => format!("{what}: {status}, {line}"),
        _ => format!("{what}: {status}"),
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn packaged_setup_finds_its_own_payload() {
        let root = std::env::temp_dir().join(format!("hng-package-{}", std::process::id()));
        let payload = root.join("Hub files");
        std::fs::create_dir_all(payload.join("tools")).unwrap();
        std::fs::write(payload.join("tools/root_hub_usb.py"), b"").unwrap();
        assert_eq!(super::packaged_folder(&root), Some(payload.clone()));
        let mac = root.join("Harmony-NG Setup.app/Contents/MacOS");
        assert_eq!(super::packaged_folder(&mac), Some(payload));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn packaged_setup_finds_upgrade_data_without_host_scripts() {
        let root = std::env::temp_dir().join(format!("hng-upgrade-{}", std::process::id()));
        let payload = root.join("Hub files");
        std::fs::create_dir_all(payload.join("tools/bin")).unwrap();
        std::fs::create_dir_all(payload.join("bin")).unwrap();
        for name in ["VERSION", "bin/hub_daemon", "bin/hub_rf"] {
            std::fs::write(payload.join(name), b"test").unwrap();
        }
        assert_eq!(super::packaged_folder(&root), None);
        std::fs::write(payload.join("tools/bin/busybox"), b"test").unwrap();
        assert_eq!(super::packaged_folder(&root), Some(payload.clone()));
        assert_eq!(
            super::find_harmony_folder(None, [payload.clone()]),
            Some(payload)
        );
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn the_folder_is_found_from_an_app_bundle_or_by_name() {
        let root = std::env::temp_dir().join(format!("hng-folder-{}", std::process::id()));
        let tools = root.join("tools");
        std::fs::create_dir_all(&tools).unwrap();
        std::fs::write(tools.join("root_hub_usb.py"), b"").unwrap();
        let macos = root
            .join("Harmony-NG Setup.app")
            .join("Contents")
            .join("MacOS");
        assert_eq!(
            super::find_harmony_folder(None, [macos]),
            Some(root.clone())
        );
        let elsewhere = std::env::temp_dir().join("AppTranslocation").join("x");
        assert_eq!(super::find_harmony_folder(None, [elsewhere.clone()]), None);
        assert_eq!(
            super::find_harmony_folder(Some(root.clone()), [elsewhere.clone()]),
            Some(root.clone())
        );
        // A name that is not a Harmony-NG folder is passed over
        assert_eq!(super::find_harmony_folder(Some(elsewhere), []), None);
        std::fs::remove_dir_all(&root).unwrap();
    }

    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::io::Write;

    /// A stock Hub as far as the backup sees it.
    struct FakeHub {
        kernel: &'static str,
        harmony_ng: bool,
        /// What the BusyBox lookup answers.
        has_busybox: &'static str,
        /// Whether the Hub's own BusyBox passes the probe.
        own_runs: bool,
        /// Whether a staged one passes it.
        staged_runs: bool,
        staged: Option<Vec<u8>>,
        archive: Vec<u8>,
        tar_status: u32,
        commands: Vec<String>,
    }

    impl FakeHub {
        fn stock() -> Self {
            Self {
                kernel: "2.6.37",
                harmony_ng: false,
                has_busybox: "",
                own_runs: false,
                staged_runs: true,
                staged: None,
                archive: archive(&[("cache/a", b"one"), ("data/b", &[9; 5000])]),
                tar_status: 0,
                commands: Vec::new(),
            }
        }

        fn ran(&self, start: &str) -> bool {
            self.commands.iter().any(|c| c.starts_with(start))
        }
    }

    fn ok(stdout: &str) -> Answer {
        Answer {
            status: Some(0),
            stdout: stdout.as_bytes().to_vec(),
            stderr: Vec::new(),
        }
    }

    impl Remote for FakeHub {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            self.commands.push(command.to_owned());
            Ok(match command {
                BUSYBOX_LOOKUP => ok(&format!("{}\n", self.has_busybox)),
                STOCK_CHECK => ok(&format!(
                    "{}\n{}",
                    self.kernel,
                    if self.harmony_ng { "harmony-ng\n" } else { "" }
                )),
                c if c.starts_with("cat > /tmp/busybox") => {
                    self.staged = Some(input.to_vec());
                    ok("")
                }
                c if c.starts_with("rm -f /tmp/busybox") => {
                    self.staged = None;
                    ok("")
                }
                c if c.ends_with(BUSYBOX_PROBE) => {
                    let works = if c.starts_with(STAGED_BUSYBOX) {
                        self.staged.is_some() && self.staged_runs
                    } else {
                        self.own_runs
                    };
                    Answer {
                        status: Some(if works { 0 } else { 1 }),
                        ..Answer::default()
                    }
                }
                other => panic!("unexpected command {other}"),
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            out: &mut dyn Write,
            _: Duration,
            progress: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            self.commands.push(command.to_owned());
            assert!(command.ends_with("tar -cf - /cache /data 2>/dev/null"));
            for (i, chunk) in self.archive.chunks(4096).enumerate() {
                out.write_all(chunk).map_err(SshError::Local)?;
                progress(((i + 1) * 4096).min(self.archive.len()) as u64);
            }
            Ok((Some(self.tar_status), Vec::new()))
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    fn archive(files: &[(&str, &[u8])]) -> Vec<u8> {
        let mut builder = tar::Builder::new(Vec::new());
        for (name, data) in files {
            let mut header = tar::Header::new_ustar();
            header.set_size(data.len() as u64);
            header.set_mode(0o644);
            header.set_cksum();
            builder.append_data(&mut header, name, *data).unwrap();
        }
        builder.into_inner().unwrap()
    }

    /// A file that looks like the Hub's BusyBox: a MIPS32 big-endian ELF header.
    fn mips_program(dir: &Path) -> PathBuf {
        let mut bytes = vec![0u8; 64];
        bytes[..4].copy_from_slice(b"\x7fELF");
        bytes[4] = 1;
        bytes[5] = 2;
        bytes[18..20].copy_from_slice(&[0, 8]);
        let path = dir.join("busybox");
        fs::write(&path, bytes).unwrap();
        path
    }

    struct Dir(PathBuf);

    impl Dir {
        fn new(name: &str) -> Self {
            let dir =
                std::env::temp_dir().join(format!("hng-backup-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&dir);
            fs::create_dir_all(&dir).unwrap();
            Self(dir)
        }
        fn request(&self, keep_latest: bool) -> Request {
            Request {
                dir: self.0.join("backups"),
                busybox: Some(mips_program(&self.0)),
                keep_latest,
            }
        }
        fn backups(&self) -> Vec<String> {
            let mut names: Vec<String> = fs::read_dir(self.0.join("backups"))
                .map(|entries| {
                    entries
                        .filter_map(Result::ok)
                        .map(|e| e.file_name().to_string_lossy().into_owned())
                        .collect()
                })
                .unwrap_or_default();
            names.sort();
            names
        }
    }

    impl Drop for Dir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn a_stock_hub_is_backed_up_with_a_staged_busybox() {
        let dir = Dir::new("stock");
        let mut hub = FakeHub::stock();
        let mut stages = Vec::new();
        let backup = backup_stock(&mut hub, &dir.request(false), &mut |s| stages.push(s)).unwrap();

        assert_eq!(backup.entries, 2);
        assert_eq!(backup.busybox, STAGED_BUSYBOX);
        assert_eq!(fs::read(&backup.path).unwrap(), hub.archive);
        assert_eq!(fs::read(&backup.latest).unwrap(), hub.archive);
        assert!(backup.golden_created.is_some());
        let names = dir.backups();
        assert_eq!(names.len(), 3, "{names:?}");
        assert!(names.iter().all(|n| !n.ends_with(".part")));
        assert!(names[1].starts_with("stock_hub_backup_2"));
        // the staged BusyBox is gone again, and the copy used it
        assert!(hub.staged.is_none());
        assert!(hub.ran("/tmp/busybox tar -cf - /cache /data"));
        assert_eq!(stages.first(), Some(&Stage::Checking));
        assert!(stages.contains(&Stage::StagingBusybox { bytes: 64 }));
        assert!(stages.contains(&Stage::Verifying));
        assert!(backup.render_text().contains("Made "));
    }

    #[test]
    fn the_hubs_own_busybox_is_used_when_it_works() {
        let dir = Dir::new("own");
        let mut hub = FakeHub::stock();
        hub.has_busybox = "/cache/bin/busybox";
        hub.own_runs = true;
        let request = Request {
            busybox: None,
            ..dir.request(false)
        };
        let backup = backup_stock(&mut hub, &request, &mut |_| {}).unwrap();
        assert_eq!(backup.busybox, "/cache/bin/busybox");
        assert!(!hub.ran("cat >"));
        assert!(!hub.ran("rm -f"));
    }

    #[test]
    fn a_busybox_on_the_hub_that_fails_is_passed_over() {
        let dir = Dir::new("wrong-build");
        let mut hub = FakeHub::stock();
        hub.has_busybox = "/tmp/busybox";
        let backup = backup_stock(&mut hub, &dir.request(false), &mut |_| {}).unwrap();
        assert_eq!(backup.busybox, STAGED_BUSYBOX);
        assert!(hub.ran("cat > /tmp/busybox"));
    }

    #[test]
    fn no_busybox_anywhere_stops_before_anything() {
        let dir = Dir::new("none");
        let mut hub = FakeHub::stock();
        let request = Request {
            busybox: None,
            ..dir.request(false)
        };
        assert!(matches!(
            backup_stock(&mut hub, &request, &mut |_| {}),
            Err(BackupError::NoBusybox)
        ));
        assert!(!hub.ran("cat >"));
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn a_busybox_that_does_not_run_is_removed() {
        let dir = Dir::new("does-not-run");
        let mut hub = FakeHub::stock();
        hub.staged_runs = false;
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::BusyboxDoesNotRun { .. })
        ));
        assert!(hub.staged.is_none());
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn a_changed_helper_cannot_be_sent_by_setup() {
        let dir = Dir::new("mismatch");
        let mut hub = FakeHub::stock();
        assert!(matches!(
            backup_stock_checked(
                &mut hub,
                &dir.request(true),
                Some(&"0".repeat(64)),
                &mut |_| {}
            ),
            Err(BackupError::BusyboxFile { .. })
        ));
        assert!(!hub.ran("cat >"));
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn a_file_for_another_processor_is_not_sent() {
        let dir = Dir::new("x86");
        let mut hub = FakeHub::stock();
        let request = dir.request(false);
        let path = request.busybox.clone().unwrap();
        let mut bytes = fs::read(&path).unwrap();
        bytes[5] = 1; // little-endian
        fs::write(&path, bytes).unwrap();
        assert!(matches!(
            backup_stock(&mut hub, &request, &mut |_| {}),
            Err(BackupError::BusyboxFile { .. })
        ));
        assert!(!hub.ran("cat >"));
    }

    #[test]
    fn a_hub_that_is_not_stock_is_refused() {
        let dir = Dir::new("not-stock");
        let mut hub = FakeHub::stock();
        hub.harmony_ng = true;
        match backup_stock(&mut hub, &dir.request(false), &mut |_| {}) {
            Err(BackupError::NotStock { reason, .. }) => assert!(reason.contains("Harmony-NG")),
            other => panic!("{other:?}"),
        }
        let mut hub = FakeHub::stock();
        hub.kernel = "6.18.65-harmony";
        match backup_stock(&mut hub, &dir.request(false), &mut |_| {}) {
            Err(BackupError::NotStock { reason, .. }) => assert!(reason.contains("6.18.65")),
            other => panic!("{other:?}"),
        }
        assert!(!hub.ran("cat >"));
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn an_archive_with_nothing_in_it_is_no_backup() {
        let dir = Dir::new("no-entries");
        let mut hub = FakeHub::stock();
        // what a tar that could stat nothing writes: the end blocks only
        hub.archive = archive(&[]);
        assert!(hub.archive.len() >= 1000);
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::NoEntries)
        ));
        assert!(dir.backups().is_empty());
        assert!(hub.staged.is_none());
    }

    #[test]
    fn a_cut_off_or_failed_copy_leaves_nothing() {
        let dir = Dir::new("cut");
        let mut hub = FakeHub::stock();
        hub.archive.truncate(2048); // inside the second file
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::Damaged(_))
        ));
        let mut hub = FakeHub::stock();
        hub.archive.truncate(100);
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::Empty { bytes: 100 })
        ));
        let mut hub = FakeHub::stock();
        hub.tar_status = 2;
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::Tar { status: Some(2) })
        ));
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn a_tar_that_skipped_a_changed_file_is_not_a_verified_backup() {
        let dir = Dir::new("status-1");
        let mut hub = FakeHub::stock();
        hub.tar_status = 1;
        assert!(matches!(
            backup_stock(&mut hub, &dir.request(false), &mut |_| {}),
            Err(BackupError::Tar { status: Some(1) })
        ));
        assert!(dir.backups().is_empty());
    }

    #[test]
    fn latest_and_golden_from_before() {
        let dir = Dir::new("before");
        let backups = dir.0.join("backups");
        fs::create_dir_all(&backups).unwrap();
        fs::write(backups.join(LATEST), b"earlier").unwrap();
        fs::write(backups.join(GOLDEN), b"first").unwrap();

        let mut hub = FakeHub::stock();
        let kept = backup_stock(&mut hub, &dir.request(true), &mut |_| {}).unwrap();
        assert!(kept.latest_kept);
        assert_eq!(fs::read(backups.join(LATEST)).unwrap(), b"earlier");
        assert!(kept.golden_created.is_none());
        assert!(kept.render_text().contains("Kept "));

        let mut hub = FakeHub::stock();
        let updated = backup_stock(&mut hub, &dir.request(false), &mut |_| {}).unwrap();
        assert!(!updated.latest_kept);
        assert_ne!(updated.path, kept.path);
        assert_eq!(fs::read(&kept.path).unwrap(), hub.archive);
        assert_eq!(fs::read(backups.join(LATEST)).unwrap(), hub.archive);
        // the golden backup is never replaced
        assert_eq!(fs::read(backups.join(GOLDEN)).unwrap(), b"first");
    }

    #[test]
    fn stock_answers() {
        assert_eq!(not_stock_reason("2.6.37\n"), None);
        assert_eq!(not_stock_reason("2.6.31.8-local\n"), None);
        for invalid in ["", "2.4.8", "2.6.", "2.6.invalid", "2.6.31 other"] {
            assert!(not_stock_reason(invalid).is_some());
        }
        assert!(not_stock_reason("2.6.37\nharmony-ng\n").is_some());
        assert!(not_stock_reason("6.18.65-harmony\n").is_some());
    }

    #[test]
    fn missing_tree_or_short_end_never_replaces_recovery_data() {
        let dir = Dir::new("both-trees");
        let request = dir.request(false);
        let mut hub = FakeHub::stock();
        let saved = backup_stock(&mut hub, &request, &mut |_| {}).unwrap();
        let before = dir.backups();
        let good = hub.archive.clone();
        let mut garbage = good.clone();
        garbage.extend_from_slice(&[7; 512]);
        let mut bad_header = good.clone();
        bad_header[1024] ^= 1;
        for bad in [
            archive(&[("cache/a", b"abc")]),
            archive(&[("data/a", b"abc")]),
            archive(&[("cachetest/a", b"abc"), ("data/b", b"good")]),
            archive(&[("cache/a", b""), ("data/b", b"good")]),
            archive(&[("cache/a", b"good"), ("data/b", b"good"), ("extra/c", b"?")]),
            good[..good.len() - 1024].to_vec(),
            good[..good.len() - 512].to_vec(),
            good[..good.len() - 1].to_vec(),
            bad_header,
            garbage,
        ] {
            hub.archive = bad;
            assert!(matches!(
                backup_stock(&mut hub, &request, &mut |_| {}),
                Err(BackupError::Damaged(_))
            ));
            assert_eq!(dir.backups(), before);
            for path in [
                &saved.path,
                &saved.latest,
                saved.golden_created.as_ref().unwrap(),
            ] {
                assert_eq!(fs::read(path).unwrap(), good);
            }
        }
    }

    #[test]
    fn a_directory_or_a_link_cannot_stand_in_for_a_tree() {
        let dir = Dir::new("links");
        let path = dir.0.join("test.tar");
        for kind in [tar::EntryType::Directory, tar::EntryType::Symlink] {
            let mut builder = tar::Builder::new(Vec::new());
            let mut header = tar::Header::new_ustar();
            header.set_size(1);
            builder
                .append_data(&mut header, "cache/file", &b"x"[..])
                .unwrap();
            header.set_size(0);
            header.set_entry_type(kind);
            builder
                .append_data(&mut header, "data/empty", std::io::empty())
                .unwrap();
            fs::write(&path, builder.into_inner().unwrap()).unwrap();
            assert!(matches!(
                verify_stock_archive(&path),
                Err(BackupError::Damaged(_))
            ));
        }
    }

    #[test]
    fn the_same_timestamp_cannot_clobber_an_existing_file_or_partial() {
        let dir = Dir::new("collision");
        let date = "20261214_033000";
        let (one, first_file) = Partial::new(&dir.0).unwrap();
        let (two, second_file) = Partial::new(&dir.0).unwrap();
        drop((first_file, second_file));
        assert_ne!(one.0, two.0);
        fs::write(&one.0, b"first").unwrap();
        fs::write(&two.0, b"second").unwrap();
        let first = one.publish_dated(&dir.0, date).unwrap();
        let second = two.publish_dated(&dir.0, date).unwrap();
        assert_ne!(first, second);
        assert_eq!(fs::read(first).unwrap(), b"first");
        assert_eq!(fs::read(second).unwrap(), b"second");
    }

    #[test]
    fn utc_names() {
        let at = UNIX_EPOCH + Duration::from_secs(1_796_985_045); // 2026-12-11 10:30:45 UTC
        assert_eq!(timestamp(at), "20261211_103045");
        assert_eq!(timestamp(UNIX_EPOCH), "19700101_000000");
        let leap = UNIX_EPOCH + Duration::from_secs(951_782_400); // 2000-02-29
        assert_eq!(timestamp(leap), "20000229_000000");
    }
}
