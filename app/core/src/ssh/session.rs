//! A logged-in SSH connection to one device, and the commands run over it.
//!
//! The API blocks: the step engine's steps are plain functions
//! (`docs/APP_TOOLS_CONTRACTS.md`, 2.1), and a flow runs on its own thread in
//! the app as in the command-line tool. Each [`Session`] drives russh on a
//! single-thread tokio runtime it owns, so it must not be used from inside
//! another tokio runtime (in the app, run the flow on its own thread or with
//! `spawn_blocking`).

use std::fmt;
use std::future::Future;
use std::sync::Arc;
use std::time::Duration;

use russh::client::{self, Handle, Msg};
use russh::keys::PublicKeyOrCertificate;
use russh::{Channel, ChannelMsg, ChannelReadHalf, Disconnect};
use tokio::runtime::Runtime;

use super::checksum::DeviceChecksum;
use super::host_keys::HostKeyStore;
use super::key::KeyPair;
use crate::error::Error;

/// Seconds between the keepalive messages sent to the device, and how many
/// may go unanswered before the connection counts as lost: a device that
/// freezes in the middle of a command ends it after about 15 s, as
/// `remote/deploy_remote.py` does (`ServerAliveInterval=5`,
/// `ServerAliveCountMax=3`; `docs/APP_TOOLS_CONTRACTS.md`, 6.4 item 3).
const KEEPALIVE_INTERVAL: Duration = Duration::from_secs(5);
const KEEPALIVE_MAX: usize = 3;

/// How often a running operation checks whether it was cancelled.
const CANCEL_POLL: Duration = Duration::from_millis(100);

/// The device to connect to.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Target {
    /// The device's unit id, under which its host key is recorded.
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
    /// The time limit of the whole operation; past it, the call returns
    /// [`Error::Timeout`].
    pub timeout: Duration,
    /// Answers `true` once the operation should stop. Checked every 100 ms on
    /// the calling thread; the step engine passes its cancellation flag. The
    /// call then returns [`Error::Interrupted`].
    pub cancelled: &'a dyn Fn() -> bool,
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

/// A logged-in SSH connection to one device.
pub struct Session {
    runtime: Runtime,
    handle: Handle<Client>,
    address: String,
    pub(super) checksum: DeviceChecksum,
}

impl Session {
    /// Connects to `target`, checks its host key against `host_keys` and logs
    /// in with `key`.
    ///
    /// The first connection to a device records its host key; a later one
    /// that shows another key stops with [`Error::HostKeyChanged`] before
    /// logging in.
    pub fn connect(
        target: &Target,
        key: &KeyPair,
        host_keys: &HostKeyStore,
        limits: &Limits,
    ) -> Result<Self, Error> {
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(|error| Error::io("cannot start the SSH client", error))?;
        let address = format!("{}:{}", target.host, target.port);
        let client = Client {
            unit_id: target.unit_id.clone(),
            host_keys: host_keys.clone(),
        };

        let handle = runtime.block_on(within(
            format!("connecting to {address}"),
            limits,
            log_in(target, key, client, &address),
        ))?;
        Ok(Self {
            runtime,
            handle,
            address,
            checksum: DeviceChecksum::default(),
        })
    }

    /// Runs `command` in the device's shell and returns its status and
    /// output. Its standard input is empty.
    ///
    /// A command that fails is not an error: the caller reads how it ended.
    /// Nor is a connection lost while it runs: it returns with
    /// [`Exit::ConnectionLost`], as a command that restarts the device
    /// expects. A command stopped by the time limit or a cancellation may
    /// still run on the device. Neither the command nor its output is kept in
    /// an error, since they may hold a secret.
    pub fn exec(&self, command: &str, limits: &Limits) -> Result<CommandOutput, Error> {
        self.run(
            format!("a command on {}", self.address),
            limits,
            self.exec_async(command),
        )
    }

    /// Closes the connection.
    pub fn close(self) -> Result<(), Error> {
        self.runtime
            .block_on(self.handle.disconnect(Disconnect::ByApplication, "", "en"))
            .map_err(|error| self.broken(&error))
    }

    /// Runs `future` on this session's runtime within `limits`.
    pub(super) fn run<T>(
        &self,
        operation: String,
        limits: &Limits,
        future: impl Future<Output = Result<T, Error>>,
    ) -> Result<T, Error> {
        self.runtime.block_on(within(operation, limits, future))
    }

    pub(super) async fn exec_async(&self, command: &str) -> Result<CommandOutput, Error> {
        let mut read = self.start(command).await?;
        collect(&mut read).await
    }

    /// Starts `command` with an empty standard input and returns the half of
    /// its channel that reads what it sends back.
    pub(super) async fn start(&self, command: &str) -> Result<ChannelReadHalf, Error> {
        let (read, write) = self.start_with_input(command).await?.split();
        write.eof().await.map_err(|error| self.broken(&error))?;
        Ok(read)
    }

    /// Starts `command`, whose standard input the caller writes.
    pub(super) async fn start_with_input(&self, command: &str) -> Result<Channel<Msg>, Error> {
        let channel = self
            .handle
            .channel_open_session()
            .await
            .map_err(|error| self.broken(&error))?;
        channel
            .exec(true, command)
            .await
            .map_err(|error| self.broken(&error))?;
        Ok(channel)
    }

    pub(super) fn broken(&self, error: &russh::Error) -> Error {
        connection_error(&self.address, error)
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

/// Runs `future` until it ends, its time limit passes or the user cancels.
async fn within<T>(
    operation: String,
    limits: &Limits<'_>,
    future: impl Future<Output = Result<T, Error>>,
) -> Result<T, Error> {
    tokio::select! {
        result = tokio::time::timeout(limits.timeout, future) => {
            result.unwrap_or_else(|_| Err(Error::Timeout { operation, limit: limits.timeout }))
        }
        () = until_cancelled(limits.cancelled) => Err(Error::Interrupted {
            reason: format!("{operation} was cancelled"),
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
    client: Client,
    address: &str,
) -> Result<Handle<Client>, Error> {
    let config = Arc::new(client::Config {
        keepalive_interval: Some(KEEPALIVE_INTERVAL),
        keepalive_max: KEEPALIVE_MAX,
        nodelay: true,
        ..Default::default()
    });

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
    Ok(handle)
}

fn connection_error(address: &str, error: &russh::Error) -> Error {
    Error::SshConnection {
        address: address.to_owned(),
        reason: error.to_string(),
    }
}

/// The russh callbacks: only the host key check, against the records.
struct Client {
    unit_id: String,
    host_keys: HostKeyStore,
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
        match server_key {
            PublicKeyOrCertificate::PublicKey { key, .. } => self
                .host_keys
                .check(&self.unit_id, key)
                .map(|()| true)
                .map_err(ClientError::HostKey),
            // The devices show plain keys; a certificate is not expected.
            PublicKeyOrCertificate::Certificate(_) => Ok(false),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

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
