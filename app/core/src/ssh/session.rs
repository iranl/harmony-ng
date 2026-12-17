//! A logged-in SSH connection to one device, and the commands run over it.
//!
//! The API blocks: the step engine's steps are plain functions
//! (`docs/APP_TOOLS_CONTRACTS.md`, 2.1), and a flow runs on its own thread in
//! the app as in the command-line tool. Each [`Session`] drives russh on a
//! single-thread tokio runtime it owns; called from inside another tokio
//! runtime (a Tauri async command), it returns an error instead of blocking
//! that runtime: run the flow on its own thread or with `spawn_blocking`.

use std::fmt;
use std::future::Future;
use std::io;
use std::sync::Arc;
use std::time::Duration;

use russh::client::{self, Handle, Msg};
use russh::keys::{PublicKey, PublicKeyOrCertificate};
use russh::{AlgorithmKind, ChannelMsg, ChannelReadHalf, ChannelWriteHalf, Disconnect};
use tokio::runtime::Runtime;
use tokio::sync::oneshot;
use tokio::time::Instant;

use super::checksum::DeviceChecksum;
use super::host_keys::{HostKeyStore, Recorded};
use super::key::{fingerprint, KeyPair};
use crate::error::Error;

/// Seconds between the keepalive messages sent to the device, and how many
/// may go unanswered (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 3), as
/// `remote/deploy_remote.py` sets them (`ServerAliveInterval=5`,
/// `ServerAliveCountMax=3`). Like OpenSSH, russh gives up when a fourth
/// interval passes without an answer, so a device that freezes in the middle
/// of a command ends it after about 20 s.
const KEEPALIVE_INTERVAL: Duration = Duration::from_secs(5);
const KEEPALIVE_MAX: usize = 3;

/// How often a running operation checks whether it was cancelled.
const CANCEL_POLL: Duration = Duration::from_millis(100);

/// How long the clean-up of a stopped call may take: ending its command's
/// channel, and removing a stopped upload's temporary file. It runs even
/// after a cancellation.
pub(super) const CLEANUP_TIMEOUT: Duration = Duration::from_secs(3);

/// The device to connect to.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Target {
    /// The device's unit id, under which its host key is recorded. Not used
    /// with [`NewHostKey::RecordLater`], whose caller does not know it yet.
    pub unit_id: String,
    /// The device's address or host name.
    pub host: String,
    /// The SSH port, 22 on the Hub and the remotes.
    pub port: u16,
    /// The user to log in as, `root` on the Hub and the remotes.
    pub user: String,
}

/// How long an operation may take, and how it learns that the user cancelled
/// it.
#[derive(Clone, Copy)]
pub struct Limits<'a> {
    /// The time limit of the whole call, every command it runs on the device
    /// included; past it, the call returns [`Error::Timeout`].
    pub timeout: Duration,
    /// Answers `true` once the call should stop. Checked every 100 ms on the
    /// calling thread; the step engine passes its cancellation flag. The call
    /// then returns [`Error::Interrupted`], after a clean-up on the device of
    /// up to 3 s for each step: ending the stopped command, then removing an
    /// upload's temporary file.
    pub cancelled: &'a dyn Fn() -> bool,
}

/// A call's limits as its commands use them: the time limit turned into a
/// deadline they share, and the name of the call for its errors.
pub(super) struct Budget<'a> {
    operation: String,
    deadline: Instant,
    limit: Duration,
    cancelled: &'a dyn Fn() -> bool,
}

impl<'a> Budget<'a> {
    /// The budget of a call named `operation` (without its secret parts),
    /// starting now.
    pub(super) fn new(operation: String, limits: &Limits<'a>) -> Self {
        Self {
            operation,
            deadline: Instant::now() + limits.timeout,
            limit: limits.timeout,
            cancelled: limits.cancelled,
        }
    }

    /// The budget of a clean-up, which a cancellation does not stop.
    pub(super) fn cleanup(operation: String) -> Self {
        Self::new(
            operation,
            &Limits {
                timeout: CLEANUP_TIMEOUT,
                cancelled: &|| false,
            },
        )
    }
}

/// How a command on the device ended.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Exit {
    /// It exited with this status.
    Status(u32),
    /// Its channel closed without a status: it was killed by a signal, or the
    /// device did not run it.
    NoStatus,
    /// The connection to the device was lost before the command ended. A
    /// command that restarts the device (`(sleep 1; reboot -f) &`) may end
    /// this way, which is then its success.
    ConnectionLost,
}

/// What a command on the device returned.
///
/// `Debug` prints the size of each output, not its bytes: a command may print
/// a secret (a Wi-Fi configuration file, for example).
#[derive(Clone, PartialEq, Eq)]
pub struct CommandOutput {
    /// How the command ended.
    pub exit: Exit,
    /// Everything the command wrote to its standard output.
    pub stdout: Vec<u8>,
    /// Everything the command wrote to its standard error.
    pub stderr: Vec<u8>,
}

impl CommandOutput {
    /// Whether the command ended with status 0.
    pub fn success(&self) -> bool {
        self.exit == Exit::Status(0)
    }
}

impl fmt::Debug for CommandOutput {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("CommandOutput")
            .field("exit", &self.exit)
            .field("stdout_bytes", &self.stdout.len())
            .field("stderr_bytes", &self.stderr.len())
            .finish()
    }
}

/// What a connection does with a host key the records do not hold.
///
/// Recording one is the caller's explicit choice: only the device's first
/// access, its factory reset (after which the device has a new key) and the
/// fingerprint confirmation step ask for it (`docs/APP_TOOLS_CONTRACTS.md`,
/// 6.4 item 5). Any other step meets a device it should already know, so an
/// unknown key there means the wrong machine, or records that were lost.
///
/// Whatever the choice, a key is written only once the login with the
/// user's key succeeded, and a key other than the recorded one is refused
/// with [`Error::HostKeyChanged`] unless the user confirmed that very change,
/// or the step records the key under the unit id the device reports
/// ([`NewHostKey::RecordLater`]).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum NewHostKey {
    /// Refuses a device without a recorded key with [`Error::HostKeyUnknown`]
    /// before the login.
    Refuse,
    /// Records the key of a device without a recorded key: its first access,
    /// and its factory reset once the caller forgot the old key
    /// ([`HostKeyStore::forget`]).
    Record,
    /// The first access of a device whose unit id the step reads on the
    /// device after the login, and the factory reset path: checks nothing
    /// against the records and writes nothing, holds the key the device
    /// shows and allows the login. The step then reads the unit id and
    /// records the key under it with [`Session::record_host_key`], replacing
    /// the key recorded for that unit id, if any. A connection that the step
    /// ends without that call records nothing, so it also serves the step's
    /// observation and dry run.
    RecordLater,
    /// The fingerprint confirmation step: records or replaces only the key
    /// the user confirmed, so that a machine answering in between is never
    /// recorded in its place. Like any connection, it also accepts the key
    /// the records already hold, changing nothing: the step compares
    /// [`Session::host_key`] with `fingerprint` to tell a recorded or
    /// replaced key from the old device answering. Both fingerprints are
    /// SHA-256, as the errors give them.
    Confirmed {
        /// The fingerprint of the key the user confirmed, the `offered` of
        /// the [`Error::HostKeyUnknown`] or [`Error::HostKeyChanged`] shown.
        fingerprint: String,
        /// For a changed key, the fingerprint of the recorded key the user
        /// saw beside it (the error's `recorded`): the key is replaced only
        /// while the records still hold that one. `None` for a device
        /// without a recorded key.
        replaces: Option<String>,
    },
}

/// The host key a device showed, and what [`log_in`] writes once the login
/// succeeded.
struct SeenKey {
    key: PublicKey,
    record: Option<NewRecord>,
}

enum NewRecord {
    Add,
    Replace { replaced: String },
}

/// The host key a [`NewHostKey::RecordLater`] session holds, and the records
/// [`Session::record_host_key`] writes it to.
struct HeldKey {
    host_keys: HostKeyStore,
    key: PublicKey,
}

/// A logged-in SSH connection to one device.
///
/// It owns its tokio runtime, and tokio panics when a runtime is dropped
/// inside an async context: drop a `Session` on the thread that runs the flow,
/// never inside an async task.
pub struct Session {
    runtime: Runtime,
    handle: Handle<Client>,
    address: String,
    host_key: String,
    held: Option<HeldKey>,
    pub(super) checksum: DeviceChecksum,
}

impl Session {
    /// Connects to `target`, checks its host key against `host_keys` and logs
    /// in with `key`.
    ///
    /// A host key the records do not hold is handled as `new_host_key` says:
    /// refused before the login, or recorded or replaced once the login
    /// succeeded, so a machine that answers at a wrong address and refuses
    /// the user's key leaves no record. A device that shows another key than
    /// the recorded one stops with [`Error::HostKeyChanged`] before the login,
    /// unless `new_host_key` is the user's confirmation of that change
    /// ([`NewHostKey::Confirmed`] with `replaces`). With
    /// [`NewHostKey::RecordLater`], any key is let in and nothing is written
    /// until [`Session::record_host_key`].
    pub fn connect(
        target: &Target,
        key: &KeyPair,
        host_keys: &HostKeyStore,
        new_host_key: NewHostKey,
        limits: &Limits,
    ) -> Result<Self, Error> {
        outside_a_runtime()?;
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|error| Error::io("cannot start the SSH client", error))?;
        let address = format!("{}:{}", target.host, target.port);
        let budget = Budget::new(format!("connecting to {address}"), limits);

        let later = new_host_key == NewHostKey::RecordLater;
        let (handle, host_key) = runtime.block_on(within(
            &budget,
            log_in(target, key, host_keys, new_host_key, &address),
        ))?;
        Ok(Self {
            runtime,
            handle,
            address,
            host_key: fingerprint(&host_key),
            held: later.then(|| HeldKey {
                host_keys: host_keys.clone(),
                key: host_key,
            }),
            checksum: DeviceChecksum::default(),
        })
    }

    /// The SHA-256 fingerprint of the host key the device showed, as the
    /// errors give it, for the journal and for the fingerprint confirmation
    /// step.
    pub fn host_key(&self) -> &str {
        &self.host_key
    }

    /// Records the host key the device showed under `unit_id`, the unit id
    /// the step read on the device after the login, replacing the key
    /// recorded for it, if any: the first access of a device whose unit id
    /// the step did not know, and the factory reset path
    /// (`docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 5 and 7.3.3). Returns the
    /// fingerprint of the key it replaced, `None` when none was recorded or
    /// it was this one.
    ///
    /// Only for a session connected with [`NewHostKey::RecordLater`]; any
    /// other session gets [`Error::InvalidArguments`], since its connection
    /// already checked or recorded the key under its target's unit id.
    pub fn record_host_key(&self, unit_id: &str) -> Result<Option<String>, Error> {
        let Some(held) = &self.held else {
            return Err(Error::InvalidArguments {
                message: "only a session connected with NewHostKey::RecordLater \
                          records its host key afterwards"
                    .to_owned(),
            });
        };
        held.host_keys.overwrite(unit_id, &held.key)
    }

    /// Runs `command` in the device's shell and returns its status and
    /// output. Its standard input is empty.
    ///
    /// A command that fails is not an error: the caller reads how it ended.
    /// Nor is a connection lost while it runs: it returns with
    /// [`Exit::ConnectionLost`], as a command that restarts the device
    /// expects. A command stopped by the time limit or a cancellation gets its
    /// input ended and its channel closed, but may still run on the device.
    /// Neither the command nor its output is kept in an error, since they may
    /// hold a secret.
    pub fn exec(&self, command: &str, limits: &Limits) -> Result<CommandOutput, Error> {
        self.exec_within(
            command,
            &Budget::new(format!("a command on {}", self.address), limits),
        )
    }

    /// Closes the connection.
    pub fn close(self) -> Result<(), Error> {
        outside_a_runtime()?;
        self.runtime
            .block_on(self.handle.disconnect(Disconnect::ByApplication, "", "en"))
            .map_err(|error| connection_error(&self.address, &error))
    }

    /// The device's address and port, for errors.
    pub(super) fn address(&self) -> &str {
        &self.address
    }

    /// Runs `command` with an empty standard input within `budget`.
    pub(super) fn exec_within(
        &self,
        command: &str,
        budget: &Budget,
    ) -> Result<CommandOutput, Error> {
        self.call(command, budget, async |read, write| {
            write
                .eof()
                .await
                .map_err(|error| connection_error(&self.address, &error))?;
            collect(read).await
        })
    }

    /// Starts `command` on a channel of its own and runs `talk` with the two
    /// halves of that channel, within `budget`.
    ///
    /// When `talk` fails, runs out of time or is cancelled, the command's
    /// input is ended and its channel closed before this returns. Otherwise
    /// the command would keep the channel, and an upload's `cat` its file
    /// open, until the session ends: russh closes no channel it drops.
    pub(super) fn call<T>(
        &self,
        command: &str,
        budget: &Budget,
        talk: impl AsyncFnOnce(&mut ChannelReadHalf, &ChannelWriteHalf<Msg>) -> Result<T, Error>,
    ) -> Result<T, Error> {
        outside_a_runtime()?;
        let broken = |error| connection_error(&self.address, &error);
        // Kept as soon as it is open, so that a call stopped while the
        // command starts closes it too. A call stopped before the device
        // confirmed the channel cannot reach it: the end of the session
        // frees it.
        let channel = self.runtime.block_on(within(budget, async {
            self.handle.channel_open_session().await.map_err(broken)
        }))?;
        let started = self.runtime.block_on(within(budget, async {
            channel.exec(true, command).await.map_err(broken)
        }));
        let (mut read, write) = channel.split();

        let result = match started {
            Ok(()) => self
                .runtime
                .block_on(within(budget, talk(&mut read, &write))),
            Err(error) => Err(error),
        };
        if result.is_err() {
            let end = async {
                // Best effort: the error that stopped the call is the one to
                // report, and the end of the session frees the channel anyway.
                let _ = write.eof().await;
                let _ = write.close().await;
            };
            // The timer is made inside the runtime, which it needs.
            let _ = self
                .runtime
                .block_on(async { tokio::time::timeout(CLEANUP_TIMEOUT, end).await });
        }
        result
    }
}

/// Reads what the command on `read` sends back until its channel closes or
/// the connection is lost: each piece of its standard output goes to
/// `stdout`, which may stop the reading with an error. Returns how the
/// command ended and its standard error.
pub(super) async fn drain(
    read: &mut ChannelReadHalf,
    mut stdout: impl AsyncFnMut(&[u8]) -> Result<(), Error>,
) -> Result<(Exit, Vec<u8>), Error> {
    let mut status = None;
    let mut stderr = Vec::new();
    loop {
        match read.wait().await {
            Some(ChannelMsg::Data { data }) => stdout(&data).await?,
            Some(ChannelMsg::ExtendedData { data, ext: 1 }) => stderr.extend_from_slice(&data),
            Some(ChannelMsg::ExitStatus { exit_status }) => status = Some(exit_status),
            Some(ChannelMsg::Close) => {
                return Ok((status.map_or(Exit::NoStatus, Exit::Status), stderr))
            }
            // The connection ended without closing the channel first.
            None => return Ok((status.map_or(Exit::ConnectionLost, Exit::Status), stderr)),
            Some(_) => {}
        }
    }
}

/// Everything the command on `read` sends back.
pub(super) async fn collect(read: &mut ChannelReadHalf) -> Result<CommandOutput, Error> {
    let mut stdout = Vec::new();
    let (exit, stderr) = drain(read, async |data: &[u8]| {
        stdout.extend_from_slice(data);
        Ok(())
    })
    .await?;
    Ok(CommandOutput {
        exit,
        stdout,
        stderr,
    })
}

/// `block_on` panics inside another tokio runtime: say so instead.
fn outside_a_runtime() -> Result<(), Error> {
    if tokio::runtime::Handle::try_current().is_ok() {
        return Err(Error::io(
            "cannot use the SSH client",
            io::Error::other(
                "called from inside an async runtime; run it on its own thread or with spawn_blocking",
            ),
        ));
    }
    Ok(())
}

/// Runs `future` until it ends, the budget's deadline passes or the user
/// cancels.
async fn within<T>(
    budget: &Budget<'_>,
    future: impl Future<Output = Result<T, Error>>,
) -> Result<T, Error> {
    tokio::select! {
        result = tokio::time::timeout_at(budget.deadline, future) => {
            result.unwrap_or_else(|_| Err(Error::Timeout {
                operation: budget.operation.clone(),
                limit: budget.limit,
            }))
        }
        () = until_cancelled(budget.cancelled) => Err(Error::Interrupted {
            reason: format!("{} was cancelled", budget.operation),
        }),
    }
}

async fn until_cancelled(cancelled: &dyn Fn() -> bool) {
    let mut ticks = tokio::time::interval(CANCEL_POLL);
    loop {
        ticks.tick().await;
        if cancelled() {
            return;
        }
    }
}

async fn log_in(
    target: &Target,
    key: &KeyPair,
    host_keys: &HostKeyStore,
    new_host_key: NewHostKey,
    address: &str,
) -> Result<(Handle<Client>, PublicKey), Error> {
    let config = Arc::new(client::Config {
        keepalive_interval: Some(KEEPALIVE_INTERVAL),
        keepalive_max: KEEPALIVE_MAX,
        nodelay: true,
        ..Default::default()
    });
    let (seen, mut seen_key) = oneshot::channel();
    let client = Client {
        unit_id: target.unit_id.clone(),
        host_keys: host_keys.clone(),
        new_host_key,
        seen: Some(seen),
    };

    let mut handle = client::connect(config, (target.host.as_str(), target.port), client)
        .await
        .map_err(|error| match error {
            ClientError::HostKey(error) => error,
            ClientError::Ssh(error) => connection_error(address, &error),
        })?;

    let auth = handle
        .authenticate_publickey(target.user.as_str(), key.signer())
        .await
        .map_err(|error| connection_error(address, &error))?;
    if !auth.success() {
        return Err(Error::SshAuthentication {
            address: address.to_owned(),
            user: target.user.clone(),
            fingerprint: key.fingerprint(),
        });
    }
    // The handler sent it during the connection, before the login: a
    // connection that got this far checked a host key.
    let seen = seen_key.try_recv().map_err(|_| Error::SshConnection {
        address: address.to_owned(),
        reason: "the device's host key was not checked".to_owned(),
    })?;
    match seen.record {
        Some(NewRecord::Add) => host_keys.record(&target.unit_id, &seen.key)?,
        Some(NewRecord::Replace { replaced }) => {
            host_keys.replace(&target.unit_id, &replaced, &seen.key)?
        }
        None => {}
    }
    Ok((handle, seen.key))
}

/// The error for a failure of the SSH library: a device without an Ed25519
/// host key gets its own, since the user can fix that on the device.
pub(super) fn connection_error(address: &str, error: &russh::Error) -> Error {
    match error {
        russh::Error::NoCommonAlgo {
            kind: AlgorithmKind::Key,
            theirs,
            ..
        } => Error::HostKeyUnsupported {
            address: address.to_owned(),
            offered: theirs.join(", "),
        },
        _ => Error::SshConnection {
            address: address.to_owned(),
            reason: error.to_string(),
        },
    }
}

/// The russh callbacks: only the host key check, against the records.
struct Client {
    unit_id: String,
    host_keys: HostKeyStore,
    new_host_key: NewHostKey,
    /// Hands the key it accepted, and the record to write, to [`log_in`],
    /// which writes it once the login succeeded.
    seen: Option<oneshot::Sender<SeenKey>>,
}

/// Carries a refused host key out of russh with its fingerprints, instead of
/// russh's own "unknown key" error.
#[derive(Debug)]
enum ClientError {
    Ssh(russh::Error),
    HostKey(Error),
}

impl From<russh::Error> for ClientError {
    fn from(error: russh::Error) -> Self {
        Self::Ssh(error)
    }
}

impl client::Handler for Client {
    type Error = ClientError;

    async fn check_server_key(
        &mut self,
        server_key: &PublicKeyOrCertificate,
    ) -> Result<bool, Self::Error> {
        // The devices show plain keys; a certificate is not expected.
        let PublicKeyOrCertificate::PublicKey { key, .. } = server_key else {
            return Ok(false);
        };
        let offered = fingerprint(key);
        let confirmed = |replaced: Option<&String>| match &self.new_host_key {
            NewHostKey::Confirmed {
                fingerprint,
                replaces,
            } => *fingerprint == offered && replaces.as_ref() == replaced,
            NewHostKey::Refuse | NewHostKey::Record | NewHostKey::RecordLater => false,
        };
        let recorded = match self.new_host_key {
            // The unit id is not known yet: the session holds the key.
            NewHostKey::RecordLater => Recorded::Same,
            _ => self
                .host_keys
                .lookup(&self.unit_id, key)
                .map_err(ClientError::HostKey)?,
        };
        let record = match recorded {
            Recorded::Same => None,
            Recorded::Nothing if self.new_host_key == NewHostKey::Record || confirmed(None) => {
                Some(NewRecord::Add)
            }
            Recorded::Nothing => {
                return Err(ClientError::HostKey(Error::HostKeyUnknown {
                    unit_id: self.unit_id.clone(),
                    offered,
                }))
            }
            Recorded::Other(recorded) if confirmed(Some(&recorded)) => {
                Some(NewRecord::Replace { replaced: recorded })
            }
            Recorded::Other(recorded) => {
                return Err(ClientError::HostKey(Error::HostKeyChanged {
                    unit_id: self.unit_id.clone(),
                    recorded,
                    offered,
                }))
            }
        };
        if let Some(seen) = self.seen.take() {
            // The receiver only goes away with a connection that failed.
            let _ = seen.send(SeenKey {
                key: key.clone(),
                record,
            });
        }
        Ok(true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_commands_of_a_call_share_one_deadline() {
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_time()
            .build()
            .expect("a runtime");
        let limits = Limits {
            timeout: Duration::from_secs(1),
            cancelled: &|| false,
        };
        let budget = Budget::new("a call".to_owned(), &limits);
        // Each step fits the limit alone; together they do not.
        let step = || async {
            tokio::time::sleep(Duration::from_millis(600)).await;
            Ok::<_, Error>(())
        };

        runtime
            .block_on(within(&budget, step()))
            .expect("the first step fits");
        let error = runtime
            .block_on(within(&budget, step()))
            .expect_err("the second step passes the deadline");

        assert_eq!(error.kind(), "timeout");
    }

    #[test]
    fn a_device_without_an_ed25519_host_key_gets_its_own_error() {
        let error = connection_error(
            "192.168.2.1:22",
            &russh::Error::NoCommonAlgo {
                kind: AlgorithmKind::Key,
                ours: vec!["ssh-ed25519".to_owned()],
                theirs: vec!["rsa-sha2-512".to_owned(), "rsa-sha2-256".to_owned()],
            },
        );

        assert_eq!(error.kind(), "host_key_unsupported");
        // What to do: the device's server makes the key, not a first access,
        // which refuses a device that is no longer stock.
        let message = error.to_string();
        assert!(message.contains("connect again"), "{message}");
        assert!(!message.contains("first access"), "{message}");
        assert!(
            error.to_string().contains("rsa-sha2-512, rsa-sha2-256"),
            "{error}"
        );
    }

    #[test]
    fn other_library_errors_are_connection_errors() {
        let error = connection_error("192.168.2.1:22", &russh::Error::Disconnect);

        assert_eq!(error.kind(), "ssh_connection");
    }

    #[test]
    fn debug_shows_the_output_sizes_and_never_the_bytes() {
        let output = CommandOutput {
            exit: Exit::Status(0),
            stdout: b"psk=\"secret\"\n".to_vec(),
            stderr: Vec::new(),
        };

        assert_eq!(
            format!("{output:?}"),
            "CommandOutput { exit: Status(0), stdout_bytes: 13, stderr_bytes: 0 }"
        );
    }
}
