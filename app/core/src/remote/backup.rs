//! Stock touchscreen backup creation, streaming over SSH, and strict tar validation.

use std::fs::{self, File};
use std::io::{Read as _, Seek as _, SeekFrom, Write as _};
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use crate::hub_ssh::Remote;

pub const MIN_BACKUP_FREE_BYTES: u64 = 512 * 1024 * 1024;
const BUSYBOX_STAGE_TIMEOUT: Duration = Duration::from_secs(60);
const BACKUP_STREAM_IDLE_TIMEOUT: Duration = Duration::from_secs(120);
const CLEANUP_TIMEOUT: Duration = Duration::from_secs(20);

/// Returns and validates the private backup directory for `token`, requiring at least 512 MiB free.
pub fn backup_folder(hub_folder: &Path, token: &str) -> Result<PathBuf, &'static str> {
    if token.len() != 64 || !token.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("identity");
    }
    let dir = resolve_backup_dir(hub_folder, token)?;
    if free_space(&dir).map_err(|_| "backup")? < MIN_BACKUP_FREE_BYTES {
        return Err("space");
    }
    Ok(dir)
}

#[cfg(target_os = "linux")]
fn resolve_backup_dir(_hub_folder: &Path, token: &str) -> Result<PathBuf, &'static str> {
    let base = match std::env::var_os("XDG_STATE_HOME").map(PathBuf::from) {
        Some(p) if p.is_absolute() => p,
        _ => {
            let home = std::env::var_os("HOME")
                .filter(|h| !h.is_empty())
                .ok_or("backup")?;
            PathBuf::from(home).join(".local/state")
        }
    }
    .join("harmony-ng/backups");
    create_private_dir(&base)?;
    let remotes = base.join("remotes");
    create_private_dir(&remotes)?;
    let unit_dir = remotes.join(token);
    create_private_dir(&unit_dir)?;
    Ok(unit_dir)
}

#[cfg(not(target_os = "linux"))]
fn resolve_backup_dir(hub_folder: &Path, token: &str) -> Result<PathBuf, &'static str> {
    let base = if let Some(local) = std::env::var_os("LOCALAPPDATA").filter(|v| !v.is_empty()) {
        PathBuf::from(local).join("Harmony-NG/Backups")
    } else if cfg!(target_os = "macos") {
        let home = std::env::var_os("HOME")
            .filter(|h| !h.is_empty())
            .ok_or("backup")?;
        PathBuf::from(home).join("Library/Application Support/Harmony-NG/Backups")
    } else {
        hub_folder.join("backups")
    };
    let remotes = base.join("Remotes");
    let unit_dir = remotes.join(token);
    fs::create_dir_all(&unit_dir).map_err(|_| "backup")?;
    for dir in [&base, &remotes, &unit_dir] {
        let meta = fs::symlink_metadata(dir).map_err(|_| "backup")?;
        if meta.file_type().is_symlink() || !meta.is_dir() {
            return Err("backup");
        }
    }
    Ok(unit_dir)
}

#[cfg(unix)]
fn create_private_dir(path: &Path) -> Result<(), &'static str> {
    use std::os::unix::fs::{DirBuilderExt as _, PermissionsExt as _};
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(path)
        .map_err(|_| "backup")?;
    let meta = fs::symlink_metadata(path).map_err(|_| "backup")?;
    if meta.file_type().is_symlink() || !meta.is_dir() {
        return Err("backup");
    }
    if (meta.permissions().mode() & 0o077) != 0 {
        return Err("backup");
    }
    Ok(())
}

/// Available free bytes at `path`.
pub fn free_space(path: &Path) -> std::io::Result<u64> {
    free_space_impl(path)
}

#[cfg(unix)]
fn free_space_impl(path: &Path) -> std::io::Result<u64> {
    use std::ffi::CString;
    use std::os::unix::ffi::OsStrExt as _;

    let c_path = CString::new(path.as_os_str().as_bytes())
        .map_err(|_| std::io::Error::other("interior NUL in path"))?;
    let mut stat: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(c_path.as_ptr(), &mut stat) } != 0 {
        return Err(std::io::Error::last_os_error());
    }
    Ok((stat.f_bavail as u64).saturating_mul(stat.f_frsize as u64))
}

#[cfg(windows)]
fn free_space_impl(path: &Path) -> std::io::Result<u64> {
    use std::os::windows::ffi::OsStrExt as _;
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;

    let mut wide: Vec<u16> = path.as_os_str().encode_wide().collect();
    wide.push(0);
    let mut free_avail = 0u64;
    let ok = unsafe {
        GetDiskFreeSpaceExW(
            wide.as_ptr(),
            &mut free_avail,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
        )
    };
    if ok == 0 {
        Err(std::io::Error::last_os_error())
    } else {
        Ok(free_avail)
    }
}

/// Strictly validates a raw `.tar` backup archive:
/// - regular non-symlink file, `len >= 2048`, `len % 512 == 0`
/// - every header block until end-of-archive marker has a valid tar header checksum
/// - all trailing blocks after the first zero marker are zeros (>= 1024 zero bytes)
/// - contains at least one non-empty regular file under `data/`, `opt/luadraws/`, and `etc/`
pub fn verify_backup(path: &Path) -> Result<(), &'static str> {
    let meta = fs::symlink_metadata(path).map_err(|_| "backup")?;
    if meta.file_type().is_symlink() || !meta.is_file() {
        return Err("backup");
    }
    let size = meta.len();
    if size < 2048 || !size.is_multiple_of(512) {
        return Err("backup");
    }

    let mut file = File::open(path).map_err(|_| "backup")?;
    let mut header = [0u8; 512];
    let mut offset = 0u64;
    let mut saw_data = false;
    let mut saw_luadraws = false;
    let mut saw_etc = false;
    let mut long_name: Option<String> = None;

    loop {
        if offset + 512 > size {
            return Err("backup");
        }
        file.read_exact(&mut header).map_err(|_| "backup")?;
        offset += 512;

        if header.iter().all(|&b| b == 0) {
            // End-of-archive marker reached; require at least one more 512-byte zero block and all zeros to EOF.
            let remaining = size - offset;
            if remaining < 512 {
                return Err("backup");
            }
            let mut rem = remaining;
            let mut buf = [0u8; 65536];
            while rem > 0 {
                let want = (rem as usize).min(buf.len());
                file.read_exact(&mut buf[..want]).map_err(|_| "backup")?;
                if buf[..want].iter().any(|&b| b != 0) {
                    return Err("backup");
                }
                rem -= want as u64;
            }
            break;
        }

        if !valid_tar_checksum(&header) {
            return Err("backup");
        }
        let typeflag = header[156];
        let entry_size = parse_tar_octal(&header[124..136]).ok_or("backup")?;
        let data_blocks = entry_size.div_ceil(512) * 512;
        if offset + data_blocks > size {
            return Err("backup");
        }

        // Handle GNU LongName ('L') if present, otherwise USTAR prefix+name.
        if typeflag == b'L' {
            let len = usize::try_from(entry_size).map_err(|_| "backup")?;
            if len > 65536 {
                return Err("backup");
            }
            let mut name_buf = vec![0u8; len];
            file.read_exact(&mut name_buf).map_err(|_| "backup")?;
            let skip = i64::try_from(data_blocks - entry_size).map_err(|_| "backup")?;
            if skip > 0 {
                file.seek(SeekFrom::Current(skip)).map_err(|_| "backup")?;
            }
            let trimmed = name_buf.split(|&b| b == 0).next().unwrap_or(&[]);
            long_name = Some(String::from_utf8_lossy(trimmed).into_owned());
        } else {
            let name = match long_name.take() {
                Some(n) => n,
                None => parse_tar_name(&header),
            };
            let normalized = name.trim_start_matches("./");
            let is_regular = typeflag == b'0' || typeflag == 0;
            if is_regular && entry_size > 0 {
                if normalized.starts_with("data/") {
                    saw_data = true;
                } else if normalized.starts_with("opt/luadraws/") {
                    saw_luadraws = true;
                } else if normalized.starts_with("etc/") {
                    saw_etc = true;
                }
            }
            if data_blocks > 0 {
                let skip = i64::try_from(data_blocks).map_err(|_| "backup")?;
                file.seek(SeekFrom::Current(skip)).map_err(|_| "backup")?;
            }
        }
        offset += data_blocks;
    }

    if !(saw_data && saw_luadraws && saw_etc) {
        return Err("backup");
    }
    Ok(())
}

fn valid_tar_checksum(header: &[u8; 512]) -> bool {
    let Some(expected) = parse_tar_octal(&header[148..156]) else {
        return false;
    };
    let unsigned_sum: u64 = header
        .iter()
        .enumerate()
        .map(|(i, &b)| {
            if (148..156).contains(&i) {
                u64::from(b' ')
            } else {
                u64::from(b)
            }
        })
        .sum();
    if unsigned_sum == expected {
        return true;
    }
    // Some legacy implementations compute signed byte checksums.
    let signed_sum: i64 = header
        .iter()
        .enumerate()
        .map(|(i, &b)| {
            if (148..156).contains(&i) {
                i64::from(b' ')
            } else {
                i64::from(b as i8)
            }
        })
        .sum();
    signed_sum >= 0 && (signed_sum as u64) == expected
}

fn parse_tar_octal(field: &[u8]) -> Option<u64> {
    let s = field.split(|&b| b == 0).next().unwrap_or(&[]);
    let trimmed = std::str::from_utf8(s).ok()?.trim();
    if trimmed.is_empty() {
        return Some(0);
    }
    u64::from_str_radix(trimmed, 8).ok()
}

fn parse_tar_name(header: &[u8; 512]) -> String {
    let raw_name = header[..100].split(|&b| b == 0).next().unwrap_or(&[]);
    let name = String::from_utf8_lossy(raw_name);
    let raw_prefix = header[345..500].split(|&b| b == 0).next().unwrap_or(&[]);
    if raw_prefix.is_empty() || &header[257..263] != b"ustar\0" {
        name.into_owned()
    } else {
        let prefix = String::from_utf8_lossy(raw_prefix);
        format!("{prefix}/{name}")
    }
}

/// Streams a stock backup tar from the remote over SSH using a staged BusyBox binary,
/// verifies the complete archive + trailing end markers, and atomically renames it into place.
pub fn run_backup<R: Remote>(
    ssh: &mut R,
    busybox_bytes: &[u8],
    dest_dir: &Path,
) -> Result<PathBuf, &'static str> {
    let mut rnd = [0u8; 8];
    getrandom::fill(&mut rnd).map_err(|_| "backup")?;
    let hex: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
    let scratch = format!("/tmp/hng-backup-{hex}");
    let busybox_remote = format!("{scratch}/busybox");

    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let partial = dest_dir.join(format!("remote_backup_{secs}_{hex}.tar.partial"));
    let final_path = dest_dir.join(format!("remote_backup_{secs}_{hex}.tar"));

    let stage_cmd = format!(
        "mkdir -m 700 {scratch} && cat > {busybox_remote} && chmod 755 {busybox_remote}"
    );
    let stage = ssh.exec(&stage_cmd, busybox_bytes, BUSYBOX_STAGE_TIMEOUT);
    let Ok(stage_out) = stage else {
        let _ = ssh.exec(&format!("rm -rf {scratch}"), b"", CLEANUP_TIMEOUT);
        return Err("backup");
    };
    if !stage_out.success() {
        let _ = ssh.exec(&format!("rm -rf {scratch}"), b"", CLEANUP_TIMEOUT);
        return Err("backup");
    }

    let result = (|| -> Result<PathBuf, &'static str> {
        let mut out_file = File::create(&partial).map_err(|_| "backup")?;
        let cmd = format!("cd / && {busybox_remote} tar -cf - data opt/luadraws etc");
        let (status, _stderr) = ssh
            .exec_to(&cmd, &mut out_file, BACKUP_STREAM_IDLE_TIMEOUT, &mut |_| {})
            .map_err(|_| "backup")?;
        if status != Some(0) {
            return Err("backup");
        }
        out_file.flush().map_err(|_| "backup")?;
        out_file.sync_all().map_err(|_| "backup")?;
        drop(out_file);

        verify_backup(&partial)?;
        fs::rename(&partial, &final_path).map_err(|_| "backup")?;
        Ok(final_path.clone())
    })();

    let _ = fs::remove_file(&partial);
    let _ = ssh.exec(
        &format!("rm -f {busybox_remote} && rmdir {scratch}"),
        b"",
        CLEANUP_TIMEOUT,
    );
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::{Output, SshError};
    use std::io::Write;
    use tempfile::TempDir;

    fn build_tar(entries: &[(&str, &[u8])]) -> Vec<u8> {
        let mut buf = Vec::new();
        {
            let mut builder = tar::Builder::new(&mut buf);
            for &(name, data) in entries {
                let mut hdr = tar::Header::new_ustar();
                hdr.set_size(data.len() as u64);
                hdr.set_mode(0o644);
                hdr.set_cksum();
                builder.append_data(&mut hdr, name, data).unwrap();
            }
            builder.finish().unwrap();
        }
        buf
    }

    #[test]
    fn archive_must_include_real_files_and_end_markers() {
        let tmp = TempDir::new().unwrap();
        let archive = tmp.path().join("backup.tar");

        fs::write(&archive, build_tar(&[("etc/conf", b"test"), ("data/file", b"test")])).unwrap();
        assert_eq!(verify_backup(&archive), Err("backup"));

        let good = build_tar(&[
            ("etc/conf", b"test"),
            ("data/file", b"test"),
            ("opt/luadraws/file", b"test"),
        ]);
        fs::write(&archive, &good).unwrap();
        assert_eq!(verify_backup(&archive), Ok(()));

        // Truncated before end-of-archive markers
        fs::write(&archive, &good[..good.len() - 1024]).unwrap();
        assert_eq!(verify_backup(&archive), Err("backup"));
    }

    #[test]
    fn backup_rejects_a_damaged_final_entry_even_with_zero_padding() {
        let tmp = TempDir::new().unwrap();
        let archive = tmp.path().join("backup.tar");
        let good = build_tar(&[
            ("etc/conf", b"test"),
            ("data/file", b"test"),
            ("opt/luadraws/file", b"test"),
            ("data/more", b"test"),
        ]);
        fs::write(&archive, &good).unwrap();
        assert_eq!(verify_backup(&archive), Ok(()));

        // Offset of 4th header: 3 * (512 header + 512 data) = 3072
        let offset = 3 * 1024;
        for fill in [b'!', 0u8] {
            let mut corrupted = good.clone();
            corrupted[offset..offset + 512].fill(fill);
            fs::write(&archive, &corrupted).unwrap();
            assert_eq!(verify_backup(&archive), Err("backup"));
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn linux_backups_survive_package_replacement() {
        use std::os::unix::fs::PermissionsExt as _;

        let tmp = TempDir::new().unwrap();
        let prev = std::env::var_os("XDG_STATE_HOME");
        std::env::set_var("XDG_STATE_HOME", tmp.path());
        let token = "a".repeat(64);
        let dir = backup_folder(tmp.path(), &token).unwrap();
        assert_eq!(dir, tmp.path().join("harmony-ng/backups/remotes").join(&token));
        let base = tmp.path().join("harmony-ng/backups");
        assert_eq!(fs::metadata(&base).unwrap().permissions().mode() & 0o777, 0o700);
        fs::set_permissions(&base, fs::Permissions::from_mode(0o755)).unwrap();
        assert_eq!(backup_folder(tmp.path(), &token), Err("backup"));
        match prev {
            Some(v) => std::env::set_var("XDG_STATE_HOME", v),
            None => std::env::remove_var("XDG_STATE_HOME"),
        }
    }

    struct FakeBackupRemote {
        staged_path: Option<String>,
        cleaned: bool,
        fail_stage: bool,
        empty_tar: bool,
    }

    impl Remote for FakeBackupRemote {
        fn exec(&mut self, command: &str, input: &[u8], _timeout: Duration) -> Result<Output, SshError> {
            if command.contains("cat >") {
                if self.fail_stage {
                    return Ok(Output {
                        status: Some(1),
                        stdout: Vec::new(),
                        stderr: b"no space".to_vec(),
                    });
                }
                assert_eq!(input, b"busybox-bytes");
                let path = command
                    .split("cat > ")
                    .nth(1)
                    .and_then(|s| s.split_whitespace().next())
                    .unwrap()
                    .to_owned();
                self.staged_path = Some(path);
            } else if command.starts_with("rm ") {
                self.cleaned = true;
            }
            Ok(Output {
                status: Some(0),
                stdout: Vec::new(),
                stderr: Vec::new(),
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            out: &mut dyn Write,
            _idle: Duration,
            progress: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            assert!(command.contains("/busybox tar -cf - data opt/luadraws etc"));
            if !self.empty_tar {
                let bytes = build_tar(&[
                    ("etc/conf", b"test"),
                    ("data/file", b"test"),
                    ("opt/luadraws/file", b"test"),
                ]);
                out.write_all(&bytes).unwrap();
                progress(bytes.len() as u64);
            }
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "192.168.2.1"
        }
    }

    #[test]
    fn backup_uses_busybox_dispatch_and_keeps_only_complete_archives() {
        let tmp = TempDir::new().unwrap();
        let mut ssh = FakeBackupRemote {
            staged_path: None,
            cleaned: false,
            fail_stage: false,
            empty_tar: false,
        };
        let saved = run_backup(&mut ssh, b"busybox-bytes", tmp.path()).unwrap();
        let staged = ssh.staged_path.as_deref().unwrap();
        assert!(staged.starts_with("/tmp/hng-backup-") && staged.ends_with("/busybox"));
        assert!(ssh.cleaned);
        assert!(verify_backup(&saved).is_ok());

        // Empty tar stream must fail and leave only the previous saved archive
        ssh.empty_tar = true;
        assert_eq!(run_backup(&mut ssh, b"busybox-bytes", tmp.path()), Err("backup"));
        let files: Vec<_> = fs::read_dir(tmp.path())
            .unwrap()
            .flatten()
            .map(|e| e.path())
            .collect();
        assert_eq!(files, vec![saved.clone()]);

        // Stage failure must clean up and leave no partial archives
        ssh.fail_stage = true;
        assert_eq!(run_backup(&mut ssh, b"busybox-bytes", tmp.path()), Err("backup"));
        let files: Vec<_> = fs::read_dir(tmp.path())
            .unwrap()
            .flatten()
            .map(|e| e.path())
            .collect();
        assert_eq!(files, vec![saved]);
    }
}
