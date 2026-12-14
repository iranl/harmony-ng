//! File transfer over `exec` channels.
//!
//! The SSH server of the Hub and of the remotes (Dropbear) has no SFTP, so a
//! file travels as the standard input or output of a shell command, as in the
//! Python tools: `cat > file` to upload, `cat file` or any command's output
//! (`tar -cf - ...`) to download. An upload or a file download is checked by
//! a checksum the device computes (`md5sum` by default, see
//! [`ChecksumAlgorithm`]) against the one computed here while the bytes go
//! by. Nothing is held in memory: the bytes stream between the file and the
//! channel.
//!
//! Every transfer is atomic. An upload is written under a temporary name next
//! to its target, checked, then moved over it with `mv -f` (a rename on one
//! file system), so the device never runs a half-written file; a failed or
//! stopped upload ends the device's `cat` and removes the temporary file. A
//! download is written to a temporary file next to its target on this
//! computer, checked, then renamed.
//!
//! On the device, a transfer runs `cat`, `ls`, `chmod`, `mv`, `rm` and the
//! checksum command only: no `wc`, `head`, `tail` or `grep -E`, which a
//! device's BusyBox may lack (`docs/APP_TOOLS_CONTRACTS.md`, 7.2.5).

use std::fs::File;
use std::io;
use std::path::Path;

use tempfile::NamedTempFile;
use tokio::io::{AsyncReadExt, AsyncWriteExt};

use super::checksum::{Checksum, ChecksumAlgorithm, DeviceChecksum, Hasher};
use super::session::{collect, connection_error, drain, Budget, Exit, Limits, Session};
use super::shell::quote;
use crate::error::Error;

/// The size of the pieces an upload is sent in.
const CHUNK_SIZE: usize = 32 * 1024;

/// What an upload's temporary file is called: its target's path with this
/// suffix, in the same folder so that `mv` is a rename.
const TEMPORARY_SUFFIX: &str = ".hng-new";

/// How far a transfer is, in bytes, for the step engine's `progress` events.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Progress {
    /// Bytes transferred so far.
    pub done: u64,
    /// Bytes to transfer in all, when known: a command's output has no size
    /// until it ends.
    pub total: Option<u64>,
}

/// A finished transfer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Transferred {
    /// The size in bytes.
    pub bytes: u64,
    /// The checksum of the bytes, the same on both sides when the device
    /// checked it.
    pub checksum: Checksum,
}

impl Session {
    /// Names the checksum that checks uploads and downloads, and the device
    /// command that prints it as `md5sum` does (`<hex>  <path>`): `md5sum`
    /// until this is called. A device without the applet gets it from the
    /// BusyBox the steps staged, such as `/tmp/busybox sha256sum`. The command
    /// goes into the shell line as given: quote a path in it with
    /// [`quote`](super::quote).
    pub fn set_checksum(&mut self, algorithm: ChecksumAlgorithm, command: &str) {
        self.checksum = DeviceChecksum {
            algorithm,
            command: command.to_owned(),
        };
    }

    /// Uploads the file at `local` to the absolute path `remote` on the
    /// device, replacing any file there once the copy is checked, and sets
    /// its permissions to `mode` (such as `0o755`) when given.
    ///
    /// `progress` is called as the bytes are sent, from `done` 0 up to the
    /// file's size. A failed or stopped upload then takes up to 3 s to end
    /// the device's command and up to 3 s more to remove its temporary file,
    /// even after a cancellation.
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
        let budget = Budget::new(format!("uploading {remote}"), limits);

        let result = self.send(local, remote, &temporary, mode, &budget, progress);
        if result.is_err() {
            // Best effort: the error that stopped the upload is the one to
            // report, and the next upload replaces a file left behind.
            let _ = self.exec_within(
                &remove_command(&temporary),
                &Budget::cleanup(format!("removing {temporary}")),
            );
        }
        result
    }

    /// Downloads the file at the absolute path `remote` on the device to
    /// `local`, replacing any file there once the copy is checked.
    ///
    /// `progress` is called as the bytes arrive, from `done` 0 up to the
    /// file's size, which `ls -l` gives when it can.
    pub fn download(
        &self,
        remote: &str,
        local: &Path,
        limits: &Limits,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        check_remote_path(remote)?;
        let budget = Budget::new(format!("downloading {remote}"), limits);

        let described =
            self.exec_within(&describe_command(remote, &self.checksum.command), &budget)?;
        if !described.success() {
            return Err(self.failed(
                remote,
                "reading its checksum",
                described.exit,
                &error_output(&described.stderr),
            ));
        }
        let Some(device) = self.checksum.parse(&described.stdout) else {
            return Err(transfer_error(
                remote,
                no_checksum(self.checksum.algorithm, &described.stdout),
            ));
        };
        let total = listed_size(&described.stdout);

        let received = self.receive(
            &read_command(remote),
            local,
            self.checksum.algorithm,
            total,
            &budget,
            progress,
        )?;
        if received.exit != Exit::Status(0) {
            let detail = error_output(&received.stderr);
            return Err(self.failed(remote, "reading the file", received.exit, &detail));
        }
        if received.checksum != device {
            return Err(transfer_error(
                remote,
                format!(
                    "this computer's copy has {}, the device's file {device}",
                    received.checksum
                ),
            ));
        }
        received.keep(local)
    }

    /// Runs `command` on the device and saves its standard output to `local`
    /// (a `tar -cf - ...` backup, for example), replacing any file there once
    /// the command has succeeded.
    ///
    /// The device checks nothing here: the returned checksum is this
    /// computer's SHA-256 of the bytes, for the caller to check or record.
    /// `progress` has no `total`. Neither the command nor its error output is
    /// kept in an error, since they may hold a secret: only the size of that
    /// output.
    pub fn download_output(
        &self,
        command: &str,
        local: &Path,
        limits: &Limits,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        let budget = Budget::new(
            format!("saving a command's output to {}", local.display()),
            limits,
        );
        let received = self.receive(
            command,
            local,
            ChecksumAlgorithm::Sha256,
            None,
            &budget,
            progress,
        )?;
        if received.exit != Exit::Status(0) {
            let detail = format!("{} bytes of error output", received.stderr.len());
            return Err(self.failed(
                &local.display().to_string(),
                "running the command",
                received.exit,
                &detail,
            ));
        }
        received.keep(local)
    }

    fn send(
        &self,
        local: &Path,
        remote: &str,
        temporary: &str,
        mode: Option<u32>,
        budget: &Budget,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Transferred, Error> {
        let unreadable = |error| Error::io(format!("cannot read {}", local.display()), error);
        let file = File::open(local).map_err(unreadable)?;
        let total = Some(file.metadata().map_err(unreadable)?.len());
        let mut file = tokio::fs::File::from_std(file);

        let command = upload_command(temporary, &self.checksum.command);
        let (sent, written) = self.call(&command, budget, async |read, write| {
            let sending = async {
                let streamed = async {
                    let mut hasher = Hasher::new(self.checksum.algorithm);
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
                    Ok::<_, Error>(Transferred {
                        bytes: done,
                        checksum: hasher.finish(),
                    })
                }
                .await;
                // End the command's input even after an error, so that it
                // ends and `collect` returns instead of waiting for the time
                // limit.
                let ended = write.eof().await.map_err(|error| self.broken(&error));
                streamed.and_then(|streamed| ended.map(|()| streamed))
            };
            let (sent, written) = tokio::join!(sending, collect(read));
            // A local read error is the cause: the device only saw its input
            // end early. It is the only I/O error the sending can return.
            if let Err(error @ Error::Io(_)) = sent {
                return Err(error);
            }
            Ok((sent, written?))
        })?;

        // The device's own report says more than a channel it closed early.
        if !written.success() {
            return Err(self.failed(
                remote,
                "writing the file",
                written.exit,
                &error_output(&written.stderr),
            ));
        }
        let sent = sent?;
        let Some(device) = self.checksum.parse(&written.stdout) else {
            return Err(transfer_error(
                remote,
                no_checksum(self.checksum.algorithm, &written.stdout),
            ));
        };
        if device != sent.checksum {
            return Err(transfer_error(
                remote,
                format!(
                    "the device's {device} differs from this computer's {}",
                    sent.checksum
                ),
            ));
        }

        let installed = self.exec_within(&install_command(temporary, remote, mode), budget)?;
        if !installed.success() {
            return Err(self.failed(
                remote,
                "moving the file into place",
                installed.exit,
                &error_output(&installed.stderr),
            ));
        }
        Ok(sent)
    }

    /// Streams the standard output of `command` into a temporary file beside
    /// `local`, computing its checksum with `algorithm` on the way. A local
    /// write error stops the command and closes its channel.
    fn receive(
        &self,
        command: &str,
        local: &Path,
        algorithm: ChecksumAlgorithm,
        total: Option<u64>,
        budget: &Budget,
        progress: &mut dyn FnMut(Progress),
    ) -> Result<Received, Error> {
        let folder = match local.parent() {
            Some(folder) if !folder.as_os_str().is_empty() => folder,
            _ => Path::new("."),
        };
        let temporary = NamedTempFile::new_in(folder).map_err(|error| unwritable(local, error))?;
        let reopened = temporary
            .reopen()
            .map_err(|error| unwritable(local, error))?;
        let mut file = tokio::fs::File::from_std(reopened);
        let mut hasher = Hasher::new(algorithm);
        let mut done = 0;

        let (exit, stderr) = self.call(command, budget, async |read, write| {
            write.eof().await.map_err(|error| self.broken(&error))?;
            progress(Progress { done, total });
            let ended = drain(read, async |data: &[u8]| {
                hasher.update(data);
                file.write_all(data)
                    .await
                    .map_err(|error| unwritable(local, error))?;
                done += data.len() as u64;
                progress(Progress { done, total });
                Ok(())
            })
            .await?;
            file.sync_all()
                .await
                .map_err(|error| unwritable(local, error))?;
            Ok(ended)
        })?;

        Ok(Received {
            temporary,
            bytes: done,
            checksum: hasher.finish(),
            exit,
            stderr,
        })
    }

    /// The error for a command of a transfer that did not end with status 0:
    /// a lost connection is the session's, anything else the transfer's.
    fn failed(&self, path: &str, action: &str, exit: Exit, detail: &str) -> Error {
        match exit {
            Exit::ConnectionLost => Error::SshConnection {
                address: self.address().to_owned(),
                reason: format!("the connection was lost while {action}"),
            },
            Exit::Status(status) => transfer_error(
                path,
                format!("{action} ended with status {status} ({detail})"),
            ),
            Exit::NoStatus => {
                transfer_error(path, format!("{action} ended without a status ({detail})"))
            }
        }
    }

    fn broken(&self, error: &russh::Error) -> Error {
        connection_error(self.address(), error)
    }
}

/// A command's standard output in a temporary file beside its target on this
/// computer; the file is removed unless it is kept.
struct Received {
    temporary: NamedTempFile,
    bytes: u64,
    checksum: Checksum,
    exit: Exit,
    stderr: Vec<u8>,
}

impl Received {
    /// Renames the file to `local`, replacing any file there.
    fn keep(self, local: &Path) -> Result<Transferred, Error> {
        self.temporary
            .persist(local)
            .map_err(|error| unwritable(local, error.error))?;
        Ok(Transferred {
            bytes: self.bytes,
            checksum: self.checksum,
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
fn upload_command(temporary: &str, checksum: &str) -> String {
    let temporary = quote(temporary);
    format!("cat > {temporary} && {checksum} {temporary}")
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

/// Prints the checksum line of `path`, then its `ls -l` line for the size.
fn describe_command(path: &str, checksum: &str) -> String {
    let path = quote(path);
    format!("{checksum} {path} && ls -l {path}")
}

fn read_command(path: &str) -> String {
    format!("cat {}", quote(path))
}

/// The size in the `ls -l` line after the checksum line (its fifth field),
/// when it reads as one. It only sizes the progress: the checksum checks the
/// copy. Every BusyBox on the devices has `ls -l`; the remote's has no `wc`.
fn listed_size(output: &[u8]) -> Option<u64> {
    String::from_utf8_lossy(output)
        .lines()
        .nth(1)?
        .split_whitespace()
        .nth(4)?
        .parse()
        .ok()
}

fn unwritable(local: &Path, error: io::Error) -> Error {
    Error::io(format!("cannot write {}", local.display()), error)
}

fn transfer_error(path: &str, reason: String) -> Error {
    Error::Transfer {
        path: path.to_owned(),
        reason,
    }
}

/// The standard error of one of this module's own commands, which hold paths
/// only, never a secret.
fn error_output(stderr: &[u8]) -> String {
    match String::from_utf8_lossy(stderr).trim() {
        "" => "no error output".to_owned(),
        text => text.to_owned(),
    }
}

fn no_checksum(algorithm: ChecksumAlgorithm, output: &[u8]) -> String {
    format!(
        "the checksum command printed no {algorithm} ({:?})",
        String::from_utf8_lossy(output).trim()
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_upload_writes_a_temporary_file_and_prints_its_checksum() {
        assert_eq!(
            upload_command("/data/harmony/bin/app.hng-new", "md5sum"),
            "cat > '/data/harmony/bin/app.hng-new' && md5sum '/data/harmony/bin/app.hng-new'"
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
            upload_command(&temporary, "md5sum"),
            r"cat > '/data/it'\''s a file.hng-new' && md5sum '/data/it'\''s a file.hng-new'"
        );
        assert_eq!(
            install_command(&temporary, target, None),
            r"mv -f '/data/it'\''s a file.hng-new' '/data/it'\''s a file'"
        );
        assert_eq!(
            remove_command(&temporary),
            r"rm -f '/data/it'\''s a file.hng-new'"
        );
        assert_eq!(
            describe_command(target, "md5sum"),
            r"md5sum '/data/it'\''s a file' && ls -l '/data/it'\''s a file'"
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
    fn device_paths_must_be_absolute_file_paths() {
        assert!(check_remote_path("/data/harmony/config.json").is_ok());
        for path in ["", "data/x", "/data/", "/a\0b"] {
            let error = check_remote_path(path).expect_err(path);
            assert_eq!(error.kind(), "invalid_arguments", "{path:?}");
        }
    }

    #[test]
    fn the_size_comes_from_the_listing_after_the_checksum() {
        let busybox = b"900150983cd24fb0d6963f7d28e17f72  /data/a b\n\
            -rw-r--r--    1 root     root        123456 Jan  1 00:00 /data/a b\n";
        let macos = b"900150983cd24fb0d6963f7d28e17f72  /tmp/f\n\
            -rw-r--r--@ 1 user  staff  42 Dec 14 10:00 /tmp/f\n";

        assert_eq!(listed_size(busybox), Some(123_456));
        assert_eq!(listed_size(macos), Some(42));
    }

    #[test]
    fn a_listing_without_a_size_gives_none() {
        let device_node = b"900150983cd24fb0d6963f7d28e17f72  /dev/mtd0\n\
            crw-rw----    1 root     root       90,   0 Jan  1 00:00 /dev/mtd0\n";

        assert_eq!(listed_size(device_node), None);
        assert_eq!(
            listed_size(b"900150983cd24fb0d6963f7d28e17f72  /tmp/f\n"),
            None
        );
    }

    #[test]
    fn the_error_output_is_trimmed_or_named_when_empty() {
        assert_eq!(
            error_output(b"sh: can't create /x: Read-only file system\n"),
            "sh: can't create /x: Read-only file system"
        );
        assert_eq!(error_output(b" \n"), "no error output");
    }
}
