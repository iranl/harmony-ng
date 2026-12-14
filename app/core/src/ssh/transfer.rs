//! File transfer over `exec` channels.
//!
//! The SSH server of the Hub and of the remotes (Dropbear) has no SFTP, so a
//! file travels as the standard input or output of a shell command, as in the
//! Python tools: `cat > file` to upload, `cat file` to download, `sha256sum`
//! on the device to check it against the SHA-256 computed here while the
//! bytes go by.
//!
//! Both directions are atomic. An upload is written under a temporary name
//! next to its target, checked, then moved over it with `mv -f` (a rename on
//! one file system), so the device never runs a half-written file; a failed
//! upload removes the temporary file. A download is written to a temporary
//! file next to its target on this computer, checked, then renamed.
//!
//! The device runs `cat`, `wc`, `chmod`, `mv`, `rm` and the checksum command
//! only: no `head`, `tail` or `grep -E`, which its BusyBox may lack.

use std::path::Path;
use std::time::Duration;

use sha2::{Digest, Sha256};
use tokio::io::{AsyncReadExt, AsyncWriteExt};

use super::session::{collect, next_reply, Limits, Reply, Session};
use super::shell::quote;
use crate::error::Error;

/// The size of the pieces an upload is sent in.
const CHUNK_SIZE: usize = 32 * 1024;

/// What an upload's temporary file is called: its target's path with this
/// suffix, in the same folder so that `mv` is a rename.
const TEMPORARY_SUFFIX: &str = ".hng-new";

/// How long removing a failed upload's temporary file may take. It runs even
/// after a cancellation.
const CLEANUP_TIMEOUT: Duration = Duration::from_secs(10);

/// How far a transfer is, in bytes, for the step engine's `progress` events.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Progress {
    /// Bytes transferred so far.
    pub done: u64,
    /// Bytes to transfer in all.
    pub total: u64,
}

/// A finished transfer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Transferred {
    /// The file's size in bytes.
    pub bytes: u64,
    /// The file's SHA-256, in lowercase hexadecimal, the same on both sides.
    pub sha256: String,
}

impl Session {
    /// Names the device command that prints SHA-256 checksums as `sha256sum`
    /// does (`<hex>  <path>`). The default is `sha256sum`; the BusyBox of a
    /// stock Hub may have none, so the Hub's steps name the BusyBox they
    /// staged instead, such as `/tmp/busybox sha256sum`. The command is put
    /// into the shell line as given: quote a path in it with
    /// [`quote`](super::quote).
    pub fn set_sha256sum(&mut self, command: &str) {
        self.sha256sum = command.to_owned();
    }

    /// Uploads the file at `local` to the absolute path `remote` on the
    /// device, replacing any file there once the copy is checked, and sets
    /// its permissions to `mode` (such as `0o755`) when given.
    ///
    /// `progress` is called as the bytes are sent, from `done` 0 up to the
    /// file's size.
    pub fn upload(
        &self,
        local: &Path,
        remote: &str,
        mode: Option<u32>,
        limits: &Limits,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        check_remote_path(remote)?;
        if let Some(mode) = mode.filter(|mode| *mode > 0o7777) {
            return Err(Error::InvalidArguments {
                message: format!("not a file mode: {mode:o}"),
            });
        }
        let temporary = format!("{remote}{TEMPORARY_SUFFIX}");

        let result = self.run(
            format!("uploading {remote}"),
            limits,
            self.send(local, remote, &temporary, mode, progress),
        );
        if result.is_err() {
            let cleanup = Limits {
                timeout: CLEANUP_TIMEOUT,
                cancelled: &|| false,
            };
            // Best effort: the error that stopped the upload is the one to
            // report, and the next upload replaces a file left behind.
            let _ = self.run(
                format!("removing {temporary}"),
                &cleanup,
                self.exec_async(&remove_command(&temporary)),
            );
        }
        result
    }

    /// Downloads the file at the absolute path `remote` on the device to
    /// `local`, replacing any file there once the copy is checked.
    ///
    /// `progress` is called as the bytes arrive, from `done` 0 up to the
    /// file's size.
    pub fn download(
        &self,
        remote: &str,
        local: &Path,
        limits: &Limits,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        check_remote_path(remote)?;
        self.run(
            format!("downloading {remote}"),
            limits,
            self.receive(remote, local, progress),
        )
    }

    async fn send(
        &self,
        local: &Path,
        remote: &str,
        temporary: &str,
        mode: Option<u32>,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        let unreadable = |error| Error::io(format!("cannot read {}", local.display()), error);
        let mut file = tokio::fs::File::open(local).await.map_err(unreadable)?;
        let total = file.metadata().await.map_err(unreadable)?.len();

        let (mut read, write) = self
            .start_with_input(&upload_command(temporary, &self.sha256sum))
            .await?
            .split();
        let sending = async {
            let streamed = async {
                let mut hasher = Sha256::new();
                let mut buffer = vec![0; CHUNK_SIZE];
                let mut done = 0;
                progress(Progress { done, total });
                loop {
                    let count = file.read(&mut buffer).await.map_err(unreadable)?;
                    if count == 0 {
                        break;
                    }
                    hasher.update(&buffer[..count]);
                    write
                        .data_bytes(buffer[..count].to_vec())
                        .await
                        .map_err(|error| self.broken(&error))?;
                    done += count as u64;
                    progress(Progress { done, total });
                }
                Ok::<_, Error>((done, hex(&hasher.finalize())))
            }
            .await;
            // End the command's input even after an error, so that it ends
            // and `collect` returns instead of waiting for the time limit.
            let ended = write.eof().await.map_err(|error| self.broken(&error));
            streamed.and_then(|streamed| ended.map(|()| streamed))
        };
        let (sent, written) = tokio::join!(sending, collect(&mut read));

        // A local read error is the cause: the device only saw its input end
        // early. It is the only I/O error the sending can return.
        if let Err(error @ Error::Io(_)) = sent {
            return Err(error);
        }
        // The device's own report says more than a channel it closed early.
        if !written.success() {
            return Err(transfer_error(
                remote,
                failure("writing the file", written.status, &written.stderr),
            ));
        }
        let (bytes, sha256) = sent?;
        let Some(device_sha256) = parse_sha256(&written.stdout) else {
            return Err(transfer_error(remote, no_checksum(&written.stdout)));
        };
        if device_sha256 != sha256 {
            return Err(transfer_error(
                remote,
                format!(
                    "the device's SHA-256 {device_sha256} differs from this computer's {sha256}"
                ),
            ));
        }

        let installed = self
            .exec_async(&install_command(temporary, remote, mode))
            .await?;
        if !installed.success() {
            return Err(transfer_error(
                remote,
                failure(
                    "moving the file into place",
                    installed.status,
                    &installed.stderr,
                ),
            ));
        }
        Ok(Transferred { bytes, sha256 })
    }

    async fn receive(
        &self,
        remote: &str,
        local: &Path,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        let described = self
            .exec_async(&describe_command(remote, &self.sha256sum))
            .await?;
        if !described.success() {
            return Err(transfer_error(
                remote,
                failure(
                    "reading its size and checksum",
                    described.status,
                    &described.stderr,
                ),
            ));
        }
        let Some((total, device_sha256)) = parse_size_and_sha256(&described.stdout) else {
            return Err(transfer_error(remote, no_checksum(&described.stdout)));
        };

        let unwritable = |error| Error::io(format!("cannot write {}", local.display()), error);
        let folder = match local.parent() {
            Some(folder) if !folder.as_os_str().is_empty() => folder,
            _ => Path::new("."),
        };
        let temporary = tempfile::NamedTempFile::new_in(folder).map_err(unwritable)?;
        let mut file = tokio::fs::File::from_std(temporary.reopen().map_err(unwritable)?);

        let mut read = self.start(&read_command(remote)).await?;
        let mut hasher = Sha256::new();
        let mut done = 0;
        let mut status = None;
        let mut stderr = Vec::new();
        progress(Progress { done, total });
        while let Some(reply) = next_reply(&mut read).await {
            match reply {
                Reply::Stdout(data) => {
                    hasher.update(&data);
                    file.write_all(&data).await.map_err(unwritable)?;
                    done += data.len() as u64;
                    progress(Progress { done, total });
                }
                Reply::Stderr(data) => stderr.extend(data),
                Reply::Exit(code) => status = Some(code),
            }
        }

        if status != Some(0) {
            return Err(transfer_error(
                remote,
                failure("reading the file", status, &stderr),
            ));
        }
        let sha256 = hex(&hasher.finalize());
        if done != total || sha256 != device_sha256 {
            return Err(transfer_error(
                remote,
                format!(
                    "received {done} bytes with SHA-256 {sha256}, \
                     but the device reported {total} bytes with SHA-256 {device_sha256}"
                ),
            ));
        }

        file.sync_all().await.map_err(unwritable)?;
        drop(file);
        temporary
            .persist(local)
            .map_err(|error| unwritable(error.error))?;
        Ok(Transferred {
            bytes: done,
            sha256,
        })
    }
}

/// A device path must be absolute, so a command never depends on the
/// directory the shell starts in, and name a file.
fn check_remote_path(path: &str) -> Result<(), Error> {
    if path.starts_with('/') && !path.ends_with('/') && !path.contains('\0') {
        Ok(())
    } else {
        Err(Error::InvalidArguments {
            message: format!("not an absolute file path on the device: {path:?}"),
        })
    }
}

/// Writes standard input to `temporary`, then prints its checksum.
fn upload_command(temporary: &str, sha256sum: &str) -> String {
    let temporary = quote(temporary);
    format!("cat > {temporary} && {sha256sum} {temporary}")
}

/// Moves the checked `temporary` over `target`, after setting its mode.
fn install_command(temporary: &str, target: &str, mode: Option<u32>) -> String {
    let (temporary, target) = (quote(temporary), quote(target));
    match mode {
        Some(mode) => format!("chmod {mode:o} {temporary} && mv -f {temporary} {target}"),
        None => format!("mv -f {temporary} {target}"),
    }
}

fn remove_command(path: &str) -> String {
    format!("rm -f {}", quote(path))
}

/// Prints the size of `path` on one line, then its checksum line.
fn describe_command(path: &str, sha256sum: &str) -> String {
    let path = quote(path);
    format!("wc -c < {path} && {sha256sum} {path}")
}

fn read_command(path: &str) -> String {
    format!("cat {}", quote(path))
}

/// The checksum at the start of a `sha256sum` line, in lowercase.
fn parse_sha256(output: &[u8]) -> Option<String> {
    let text = String::from_utf8_lossy(output);
    sha256_word(text.split_whitespace().next()?)
}

/// The size and checksum printed by [`describe_command`].
fn parse_size_and_sha256(output: &[u8]) -> Option<(u64, String)> {
    let text = String::from_utf8_lossy(output);
    let mut words = text.split_whitespace();
    let size = words.next()?.parse().ok()?;
    Some((size, sha256_word(words.next()?)?))
}

/// GNU `sha256sum` starts the line with a backslash when the file name holds
/// a backslash or a line break; BusyBox does not.
fn sha256_word(word: &str) -> Option<String> {
    let word = word.strip_prefix('\\').unwrap_or(word);
    (word.len() == 64 && word.chars().all(|c| c.is_ascii_hexdigit()))
        .then(|| word.to_ascii_lowercase())
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

fn transfer_error(path: &str, reason: String) -> Error {
    Error::Transfer {
        path: path.to_owned(),
        reason,
    }
}

/// Why a command of the transfer failed, with what it wrote to standard
/// error. These commands hold paths only, never a secret.
fn failure(action: &str, status: Option<u32>, stderr: &[u8]) -> String {
    let stderr = String::from_utf8_lossy(stderr);
    let detail = match stderr.trim() {
        "" => "no error output",
        text => text,
    };
    match status {
        Some(status) => format!("{action} ended with status {status} ({detail})"),
        None => format!("{action} ended without a status ({detail})"),
    }
}

fn no_checksum(output: &[u8]) -> String {
    format!(
        "the checksum command printed no SHA-256 ({:?})",
        String::from_utf8_lossy(output).trim()
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    const ABC_SHA256: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    #[test]
    fn hashes_are_lowercase_hexadecimal() {
        assert_eq!(hex(&Sha256::digest(b"abc")), ABC_SHA256);
        assert_eq!(hex(&[0x00, 0x0f, 0xa0, 0xff]), "000fa0ff");
    }

    #[test]
    fn an_upload_writes_a_temporary_file_and_prints_its_checksum() {
        assert_eq!(
            upload_command("/data/harmony/bin/app.hng-new", "sha256sum"),
            "cat > '/data/harmony/bin/app.hng-new' && sha256sum '/data/harmony/bin/app.hng-new'"
        );
    }

    #[test]
    fn the_checksum_command_is_used_as_given() {
        assert_eq!(
            upload_command("/tmp/f", "'/tmp/busy box' sha256sum"),
            "cat > '/tmp/f' && '/tmp/busy box' sha256sum '/tmp/f'"
        );
    }

    #[test]
    fn paths_with_spaces_and_quotes_stay_one_word() {
        let target = "/data/it's a file";
        let temporary = format!("{target}{TEMPORARY_SUFFIX}");

        assert_eq!(
            upload_command(&temporary, "sha256sum"),
            r"cat > '/data/it'\''s a file.hng-new' && sha256sum '/data/it'\''s a file.hng-new'"
        );
        assert_eq!(
            install_command(&temporary, target, None),
            r"mv -f '/data/it'\''s a file.hng-new' '/data/it'\''s a file'"
        );
        assert_eq!(
            remove_command(&temporary),
            r"rm -f '/data/it'\''s a file.hng-new'"
        );
        assert_eq!(read_command(target), r"cat '/data/it'\''s a file'");
    }

    #[test]
    fn the_mode_is_set_before_the_move() {
        assert_eq!(
            install_command("/a.hng-new", "/a", Some(0o755)),
            "chmod 755 '/a.hng-new' && mv -f '/a.hng-new' '/a'"
        );
    }

    #[test]
    fn a_download_first_reads_the_size_and_checksum() {
        assert_eq!(
            describe_command("/data/a b", "sha256sum"),
            "wc -c < '/data/a b' && sha256sum '/data/a b'"
        );
    }

    #[test]
    fn device_paths_must_be_absolute_file_paths() {
        assert!(check_remote_path("/data/harmony/config.json").is_ok());
        for path in ["", "data/x", "/data/", "/a\0b"] {
            let error = check_remote_path(path).expect_err(path);
            assert_eq!(error.kind(), "invalid_arguments", "{path:?}");
        }
    }

    #[test]
    fn a_checksum_line_gives_its_hash() {
        let line = format!("{}  /tmp/f\n", ABC_SHA256.to_uppercase());

        assert_eq!(parse_sha256(line.as_bytes()), Some(ABC_SHA256.to_owned()));
    }

    #[test]
    fn a_gnu_escaped_checksum_line_gives_its_hash() {
        let line = format!("\\{ABC_SHA256}  /tmp/a\\nb\n");

        assert_eq!(parse_sha256(line.as_bytes()), Some(ABC_SHA256.to_owned()));
    }

    #[test]
    fn output_without_a_checksum_gives_none() {
        assert_eq!(parse_sha256(b""), None);
        assert_eq!(parse_sha256(b"sh: sha256sum: not found\n"), None);
        assert_eq!(parse_sha256(b"abc123  /tmp/f\n"), None);
    }

    #[test]
    fn the_size_and_checksum_lines_are_read_together() {
        let output = format!("     3\n{ABC_SHA256}  /tmp/f\n");

        assert_eq!(
            parse_size_and_sha256(output.as_bytes()),
            Some((3, ABC_SHA256.to_owned()))
        );
        assert_eq!(parse_size_and_sha256(b"3\n"), None);
        assert_eq!(parse_size_and_sha256(b"three\n"), None);
    }

    #[test]
    fn a_failure_names_the_status_and_the_error_output() {
        assert_eq!(
            failure(
                "writing the file",
                Some(1),
                b"sh: can't create /x: Read-only file system\n"
            ),
            "writing the file ended with status 1 (sh: can't create /x: Read-only file system)"
        );
        assert_eq!(
            failure("reading the file", None, b""),
            "reading the file ended without a status (no error output)"
        );
    }
}
