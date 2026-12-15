//! SSH to a Hub: one session, commands over `exec` channels, input to them and their output
//! streamed to a file (`docs/APP_TOOLS_DESIGN.md` 6).
//!
//! Port of the SSH side of the Python tools (`tools/ssh_hostkeys.py`): the same key and the same
//! host key file, so a Hub the Python tools know is known here, and the other way round.
//!
//! - **Host keys:** `~/.ssh/harmony_ng_known_hosts` (or `HARMONY_KNOWN_HOSTS`), entries under the
//!   Hub's address as written (plain names, as the tools write them with `HashKnownHosts=no`). A Hub
//!   seen for the first time is recorded (their `StrictHostKeyChecking=accept-new`); a Hub that
//!   answers with another key than the one recorded is refused, with what to do.
//! - **Files:** the Hub's Dropbear has no SFTP server: files go through `cat > file` on an `exec`
//!   channel, as the tools do.
//! - **Blocking:** russh is async; a [`Session`] keeps its own single-thread tokio runtime, so the
//!   callers (the CLI, the app's background threads) stay plain blocking code, as with USB.

use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use russh::client;
use russh::keys::{self, PrivateKeyWithHashAlg, PublicKeyOrCertificate};
use russh::{ChannelMsg, Disconnect};
use thiserror::Error;

use crate::net::Host;

/// The SSH port of a rooted Hub.
pub const PORT: u16 = 22;
/// The only user on a Hub.
pub const USER: &str = "root";
/// The environment variable that names another host key file, as for the Python tools.
pub const KNOWN_HOSTS_ENV: &str = "HARMONY_KNOWN_HOSTS";

/// How long to wait for the Hub to answer the connection.
const CONNECT_TIMEOUT: Duration = Duration::from_secs(10);

/// Why SSH to a Hub did not work.
#[derive(Debug, Error)]
pub enum SshError {
    /// The host key file cannot be written: no key would ever be recorded or checked.
    #[error("SSH host keys cannot be recorded in {}: {reason}", path.display())]
    KnownHostsFile { path: PathBuf, reason: String },

    /// This computer's private key cannot be used.
    #[error("the SSH key {} cannot be used: {reason}", path.display())]
    Key { path: PathBuf, reason: String },

    /// Nothing answered SSH at the address.
    #[error("no SSH answer from {host}: {reason}")]
    Connect { host: String, reason: String },

    /// The Hub answered with another host key than the one recorded for it. Either it is another
    /// device at that address, or this Hub's key changed (a new system, a restore).
    #[error(
        "{host} answered with another SSH host key than the one recorded for it in {} (line {line}). \
         If this is your Hub and its system was changed (restored, reinstalled), remove that line \
         and try again; otherwise another device has this address",
        path.display()
    )]
    HostKeyChanged {
        host: String,
        path: PathBuf,
        line: usize,
    },

    /// The Hub refused this computer's key.
    #[error("{host} did not accept the key {}: this computer is not the one the Hub was opened for", key.display())]
    NotAuthorized { host: String, key: PathBuf },

    /// The session broke off.
    #[error("SSH to {host} broke off: {reason}")]
    Broken { host: String, reason: String },

    /// A command did not finish, or stopped sending, in time.
    #[error("{what} on {host} did not answer for {} s", after.as_secs())]
    Timeout {
        host: String,
        what: String,
        after: Duration,
    },

    /// Writing the output on this computer failed.
    #[error("writing on this computer failed: {0}")]
    Local(std::io::Error),
}

/// The host key file the Python tools use too.
pub fn known_hosts_file() -> Option<PathBuf> {
    if let Some(path) = std::env::var_os(KNOWN_HOSTS_ENV).filter(|p| !p.is_empty()) {
        return Some(PathBuf::from(path));
    }
    crate::owner_key::ssh_dir()
        .ok()
        .map(|dir| dir.join("harmony_ng_known_hosts"))
}

/// What a command answered.
#[derive(Debug, Clone, Default)]
pub struct Output {
    /// Its exit status; `None` when the Hub sent none (the session closed first).
    pub status: Option<u32>,
    pub stdout: Vec<u8>,
    pub stderr: Vec<u8>,
}

impl Output {
    pub fn success(&self) -> bool {
        self.status == Some(0)
    }

    pub fn stdout_text(&self) -> String {
        String::from_utf8_lossy(&self.stdout).into_owned()
    }

    pub fn stderr_text(&self) -> String {
        String::from_utf8_lossy(&self.stderr).trim().to_owned()
    }
}

/// What a backup or an install needs from a Hub over SSH: run a command, with input or with its
/// output streamed. [`Session`] is the real one; tests use a fake Hub.
pub trait Remote {
    /// Runs `command`, gives it `input` (then the end of input), and returns what it answered.
    /// `timeout` bounds the whole command.
    fn exec(&mut self, command: &str, input: &[u8], timeout: Duration) -> Result<Output, SshError>;

    /// [`Remote::exec`], with `progress` told the bytes of `input` sent so far: for large files.
    fn exec_input(
        &mut self,
        command: &str,
        input: &[u8],
        timeout: Duration,
        progress: &mut dyn FnMut(u64),
    ) -> Result<Output, SshError> {
        let output = self.exec(command, input, timeout)?;
        progress(input.len() as u64);
        Ok(output)
    }

    /// Runs `command` and writes its standard output to `out` as it comes; `progress` gets the
    /// bytes written so far. `idle` bounds the time without any output. Returns the exit status
    /// and the standard error.
    fn exec_to(
        &mut self,
        command: &str,
        out: &mut dyn Write,
        idle: Duration,
        progress: &mut dyn FnMut(u64),
    ) -> Result<(Option<u32>, Vec<u8>), SshError>;

    /// The address, for messages.
    fn host(&self) -> &str;
}

/// An SSH session with a Hub, logged in as root.
pub struct Session {
    runtime: tokio::runtime::Runtime,
    handle: client::Handle<HostKeyCheck>,
    host: String,
}

impl Session {
    /// Connects to `host` on port 22, checks its host key against `known_hosts` (recording a Hub
    /// seen for the first time) and logs in as root with the private key at `private_key`.
    pub fn connect(host: &Host, private_key: &Path, known_hosts: &Path) -> Result<Self, SshError> {
        Self::connect_on(host, PORT, private_key, known_hosts)
    }

    /// [`Session::connect`] on another port: the tests' fake Hub.
    pub fn connect_on(
        host: &Host,
        port: u16,
        private_key: &Path,
        known_hosts: &Path,
    ) -> Result<Self, SshError> {
        Self::connect_with_trust(host, port, private_key, known_hosts, Trust::RecordFirst)
    }

    /// Only accept a host already present in an existing trust file. This path
    /// never creates, probes for write access to, or edits the file.
    pub fn connect_trusted(
        host: &Host,
        private_key: &Path,
        known_hosts: &Path,
    ) -> Result<Self, SshError> {
        Self::connect_with_trust(host, PORT, private_key, known_hosts, Trust::Existing)
    }

    fn connect_with_trust(
        host: &Host,
        port: u16,
        private_key: &Path,
        known_hosts: &Path,
        trust: Trust,
    ) -> Result<Self, SshError> {
        let name = host.as_str().to_ascii_lowercase();
        match trust {
            Trust::RecordFirst => writable(known_hosts)?,
            Trust::Existing if !known_hosts.is_file() => {
                return Err(SshError::KnownHostsFile {
                    path: known_hosts.to_owned(),
                    reason: "an existing trusted-hosts file is required".into(),
                })
            }
            Trust::Existing => {}
        }
        let key = keys::load_secret_key(private_key, None).map_err(|e| SshError::Key {
            path: private_key.to_owned(),
            reason: e.to_string(),
        })?;
        let runtime = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .map_err(SshError::Local)?;

        let refusal = Arc::new(Mutex::new(None));
        let check = HostKeyCheck {
            trust,
            name: name.clone(),
            port,
            known_hosts: known_hosts.to_owned(),
            refusal: refusal.clone(),
        };
        let config = Arc::new(client::Config {
            // as the tools' ServerAliveInterval=5, ServerAliveCountMax=3
            keepalive_interval: Some(Duration::from_secs(5)),
            keepalive_max: 3,
            ..Default::default()
        });
        let broken = |reason: String| SshError::Connect {
            host: name.clone(),
            reason,
        };
        let handle = runtime.block_on(async {
            let connected = tokio::time::timeout(
                CONNECT_TIMEOUT,
                client::connect(config, (host.as_str(), port), check),
            )
            .await;
            let mut handle = match connected {
                Err(_) => return Err(broken("no answer within 10 s".to_owned())),
                Ok(Err(e)) => {
                    let refused = refusal.lock().unwrap_or_else(|p| p.into_inner()).take();
                    return Err(refused.unwrap_or_else(|| broken(e.to_string())));
                }
                Ok(Ok(handle)) => handle,
            };
            let auth = handle
                .authenticate_publickey(USER, PrivateKeyWithHashAlg::new(Arc::new(key), None))
                .await
                .map_err(|e| broken(e.to_string()))?;
            if !auth.success() {
                return Err(SshError::NotAuthorized {
                    host: name.clone(),
                    key: private_key.to_owned(),
                });
            }
            Ok(handle)
        })?;
        Ok(Self {
            runtime,
            handle,
            host: name,
        })
    }

    fn broken(&self, e: impl std::fmt::Display) -> SshError {
        SshError::Broken {
            host: self.host.clone(),
            reason: e.to_string(),
        }
    }

    fn timeout(&self, command: &str, after: Duration) -> SshError {
        SshError::Timeout {
            host: self.host.clone(),
            what: format!("\"{}\"", first_word(command)),
            after,
        }
    }
}

impl Remote for Session {
    fn exec(&mut self, command: &str, input: &[u8], timeout: Duration) -> Result<Output, SshError> {
        self.exec_input(command, input, timeout, &mut |_| {})
    }

    fn exec_input(
        &mut self,
        command: &str,
        input: &[u8],
        timeout: Duration,
        progress: &mut dyn FnMut(u64),
    ) -> Result<Output, SshError> {
        let run = async {
            let mut channel = self.handle.channel_open_session().await?;
            channel.exec(true, command).await?;
            let mut sent = 0u64;
            for chunk in input.chunks(64 * 1024) {
                channel.data(chunk).await?;
                sent += chunk.len() as u64;
                progress(sent);
            }
            channel.eof().await?;
            let mut output = Output::default();
            while let Some(msg) = channel.wait().await {
                match msg {
                    ChannelMsg::Data { data } => output.stdout.extend_from_slice(&data),
                    ChannelMsg::ExtendedData { data, ext: 1 } => {
                        output.stderr.extend_from_slice(&data)
                    }
                    ChannelMsg::ExitStatus { exit_status } => output.status = Some(exit_status),
                    ChannelMsg::Close => break,
                    _ => {}
                }
            }
            Ok::<_, russh::Error>(output)
        };
        match self
            .runtime
            .block_on(async { tokio::time::timeout(timeout, run).await })
        {
            Err(_) => Err(self.timeout(command, timeout)),
            Ok(Err(e)) => Err(self.broken(e)),
            Ok(Ok(output)) => Ok(output),
        }
    }

    fn exec_to(
        &mut self,
        command: &str,
        out: &mut dyn Write,
        idle: Duration,
        progress: &mut dyn FnMut(u64),
    ) -> Result<(Option<u32>, Vec<u8>), SshError> {
        enum Stop {
            Ssh(russh::Error),
            Idle,
            Local(std::io::Error),
        }
        let run = async {
            let mut channel = self
                .handle
                .channel_open_session()
                .await
                .map_err(Stop::Ssh)?;
            channel.exec(true, command).await.map_err(Stop::Ssh)?;
            channel.eof().await.map_err(Stop::Ssh)?;
            let (mut status, mut stderr, mut written) = (None, Vec::new(), 0u64);
            loop {
                let msg = match tokio::time::timeout(idle, channel.wait()).await {
                    Err(_) => return Err(Stop::Idle),
                    Ok(None) => break,
                    Ok(Some(msg)) => msg,
                };
                match msg {
                    ChannelMsg::Data { data } => {
                        out.write_all(&data).map_err(Stop::Local)?;
                        written += data.len() as u64;
                        progress(written);
                    }
                    ChannelMsg::ExtendedData { data, ext: 1 } => stderr.extend_from_slice(&data),
                    ChannelMsg::ExitStatus { exit_status } => status = Some(exit_status),
                    ChannelMsg::Close => break,
                    _ => {}
                }
            }
            Ok((status, stderr))
        };
        match self.runtime.block_on(run) {
            Ok(done) => Ok(done),
            Err(Stop::Idle) => Err(self.timeout(command, idle)),
            Err(Stop::Ssh(e)) => Err(self.broken(e)),
            Err(Stop::Local(e)) => Err(SshError::Local(e)),
        }
    }

    fn host(&self) -> &str {
        &self.host
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        let _ = self
            .runtime
            .block_on(self.handle.disconnect(Disconnect::ByApplication, "", "en"));
    }
}

/// The program a command runs, for messages (never its arguments: they may hold paths of this
/// computer or values that do not belong in a message).
fn first_word(command: &str) -> &str {
    command.split_whitespace().next().unwrap_or(command)
}

/// The host key file can be written: the tools check the same before anything, since a key that
/// cannot be recorded is a key never checked (`known_hosts_problem` of `ssh_hostkeys.py`). An
/// existing file is opened to append; without one, a file is made in its folder (made too when
/// missing) and removed again: what the check creates, it removes.
fn writable(path: &Path) -> Result<(), SshError> {
    let fail = |e: std::io::Error| SshError::KnownHostsFile {
        path: path.to_owned(),
        reason: e.to_string(),
    };
    if path.exists() {
        if !path.is_file() {
            return Err(SshError::KnownHostsFile {
                path: path.to_owned(),
                reason: "it is not a regular file".to_owned(),
            });
        }
        return std::fs::OpenOptions::new()
            .append(true)
            .open(path)
            .map(drop)
            .map_err(fail);
    }
    let dir = path
        .parent()
        .filter(|d| !d.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    std::fs::create_dir_all(dir).map_err(fail)?;
    let probe = dir.join(format!(".known_hosts.{}", std::process::id()));
    std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&probe)
        .map_err(fail)?;
    std::fs::remove_file(&probe).map_err(fail)
}

/// Appends the Hub's key to the host key file, as OpenSSH writes it: `host key` on port 22,
/// `[host]:port key` on another. (russh's own `learn_known_hosts_path` starts a new file with an
/// empty line.)
fn record(name: &str, port: u16, key: &russh::keys::PublicKey, path: &Path) -> Result<(), String> {
    let key = key.to_openssh().map_err(|e| e.to_string())?;
    let entry = if port == PORT {
        format!("{name} {key}\n")
    } else {
        format!("[{name}]:{port} {key}\n")
    };
    let before = std::fs::read(path).unwrap_or_default();
    let separator = if before.is_empty() || before.ends_with(b"\n") {
        ""
    } else {
        "\n"
    };
    let mut file = std::fs::OpenOptions::new()
        .append(true)
        .create(true)
        .open(path)
        .map_err(|e| e.to_string())?;
    file.write_all(format!("{separator}{entry}").as_bytes())
        .map_err(|e| e.to_string())
}

/// Records `key_line` (`ssh-ed25519 AAAA…`, as `dropbearkey -y` prints it) for `host` on port 22,
/// read over a connection already checked against `path`: the Hub's Ed25519 key when the one
/// recorded is another type. Only when no key of that type is recorded for the host: a different
/// key of the same type is never replaced. True when added. Port of `record_host_key` in
/// `tools/ssh_hostkeys.py` (names compared in plain text: the tools never hash them).
pub fn record_host_key(host: &str, key_line: &str, path: &Path) -> std::io::Result<bool> {
    let fields: Vec<&str> = key_line.split_whitespace().collect();
    if fields.len() < 2 {
        return Ok(false);
    }
    let name = host
        .rsplit('@')
        .next()
        .unwrap_or(host)
        .trim()
        .to_lowercase();
    let before = match std::fs::read(path) {
        Ok(data) => data,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Vec::new(),
        Err(e) => return Err(e),
    };
    let text = String::from_utf8_lossy(&before);
    let recorded = text.lines().any(|line| {
        let words: Vec<&str> = line.split_whitespace().collect();
        words.len() > 1
            && !line.trim_start().starts_with('#')
            && !words[0].starts_with('@')
            && words[0].split(',').any(|p| p.to_lowercase() == name)
            && words[1] == fields[0]
    });
    if recorded {
        return Ok(false);
    }
    let separator = if before.is_empty() || before.ends_with(b"\n") {
        ""
    } else {
        "\n"
    };
    let mut file = std::fs::OpenOptions::new()
        .append(true)
        .create(true)
        .open(path)?;
    file.write_all(format!("{separator}{name} {} {}\n", fields[0], fields[1]).as_bytes())?;
    Ok(true)
}

/// Removes every known-hosts line naming `host` (plain or `[host]:22`), like `ssh-keygen -R`.
pub fn remove_known_host(host: &str, path: &Path) -> std::io::Result<()> {
    let raw = match std::fs::read_to_string(path) {
        Ok(s) => s,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
        Err(e) => return Err(e),
    };
    let target = host.trim().to_ascii_lowercase();
    let bracketed = format!("[{target}]:{PORT}");
    let mut kept = String::with_capacity(raw.len());
    for line in raw.lines() {
        let trimmed = line.trim_start();
        let drop_line = !trimmed.is_empty()
            && !trimmed.starts_with('#')
            && !trimmed.starts_with('@')
            && line
                .split_whitespace()
                .next()
                .is_some_and(|hosts| {
                    hosts.split(',').any(|entry| {
                        let lower = entry.trim().to_ascii_lowercase();
                        lower == target || lower == bracketed
                    })
                });
        if !drop_line {
            kept.push_str(line);
            kept.push('\n');
        }
    }
    if !raw.ends_with('\n') && kept.ends_with('\n') && kept == raw + "\n" {
        kept.pop();
    }
    let dir = path
        .parent()
        .filter(|d| !d.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let tmp = dir.join(format!(".known_hosts.rm.{}", std::process::id()));
    let mut options = std::fs::OpenOptions::new();
    options.write(true).create(true).truncate(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt as _;
        options.mode(0o600);
    }
    let mut file = options.open(&tmp)?;
    file.write_all(kept.as_bytes())?;
    file.sync_all()?;
    drop(file);
    std::fs::rename(&tmp, path)
}

/// Checks the Hub's host key during the connection: known and the same, go on; not known yet,
/// record it and go on; known with another key, stop and say why.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Trust {
    Existing,
    RecordFirst,
}

struct HostKeyCheck {
    trust: Trust,
    name: String,
    port: u16,
    known_hosts: PathBuf,
    refusal: Arc<Mutex<Option<SshError>>>,
}

impl HostKeyCheck {
    fn refuse(&self, error: SshError) -> Result<bool, russh::Error> {
        *self.refusal.lock().unwrap_or_else(|p| p.into_inner()) = Some(error);
        Ok(false)
    }
}

impl client::Handler for HostKeyCheck {
    type Error = russh::Error;

    async fn check_server_key(
        &mut self,
        server_key: &PublicKeyOrCertificate,
    ) -> Result<bool, Self::Error> {
        let PublicKeyOrCertificate::PublicKey { key, .. } = server_key else {
            return self.refuse(SshError::Connect {
                host: self.name.clone(),
                reason: "it offered a host certificate, which a Hub never does".to_owned(),
            });
        };
        match keys::check_known_hosts_path(&self.name, self.port, key, &self.known_hosts) {
            Ok(true) => Ok(true),
            Ok(false) if self.trust == Trust::Existing => self.refuse(SshError::KnownHostsFile {
                path: self.known_hosts.clone(),
                reason: "no matching trusted host key".into(),
            }),
            Ok(false) => match record(&self.name, self.port, key, &self.known_hosts) {
                Ok(()) => Ok(true),
                Err(reason) => self.refuse(SshError::KnownHostsFile {
                    path: self.known_hosts.clone(),
                    reason,
                }),
            },
            Err(keys::Error::KeyChanged { line }) => self.refuse(SshError::HostKeyChanged {
                host: self.name.clone(),
                path: self.known_hosts.clone(),
                line,
            }),
            Err(e) => self.refuse(SshError::KnownHostsFile {
                path: self.known_hosts.clone(),
                reason: e.to_string(),
            }),
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    //! A real SSH server in the test process: russh's own, with an Ed25519 host key, that runs a
    //! few commands of a fake Hub.

    use super::*;
    use russh::keys::ssh_key::private::{Ed25519Keypair, KeypairData};
    use russh::keys::ssh_key::{LineEnding, PrivateKey};
    use russh::server::{self, Auth, Msg, Server as _};
    use russh::{Channel, ChannelId};

    pub(crate) fn key(seed: u8) -> PrivateKey {
        PrivateKey::new(
            KeypairData::Ed25519(Ed25519Keypair::from_seed(&[seed; 32])),
            "test",
        )
        .expect("an Ed25519 key")
    }

    /// The fake Hub: its host key, the client key it accepts, and its answers.
    #[derive(Clone)]
    struct FakeHub {
        allowed: russh::keys::PublicKey,
        input: Arc<Mutex<Vec<u8>>>,
        /// A `cat` waiting for the end of its input, as a real one does.
        reading: Option<ChannelId>,
    }

    fn finish(
        session: &mut server::Session,
        channel: ChannelId,
        status: u32,
    ) -> Result<(), russh::Error> {
        session.exit_status_request(channel, status)?;
        session.eof(channel)?;
        session.close(channel)
    }

    impl server::Server for FakeHub {
        type Handler = Self;
        fn new_client(&mut self, _: Option<std::net::SocketAddr>) -> Self {
            self.clone()
        }
    }

    impl server::Handler for FakeHub {
        type Error = russh::Error;

        async fn auth_publickey(
            &mut self,
            user: &str,
            key: server::VerifiedPublicKey<'_>,
        ) -> Result<Auth, Self::Error> {
            let accepted = key.public_key.key_data() == self.allowed.key_data();
            Ok(if user == USER && accepted {
                Auth::Accept
            } else {
                Auth::reject()
            })
        }

        async fn channel_open_session(
            &mut self,
            _: Channel<Msg>,
            reply: server::ChannelOpenHandle,
            _: &mut server::Session,
        ) -> Result<(), Self::Error> {
            reply.accept().await;
            Ok(())
        }

        async fn data(
            &mut self,
            _: ChannelId,
            data: &[u8],
            _: &mut server::Session,
        ) -> Result<(), Self::Error> {
            self.input.lock().unwrap().extend_from_slice(data);
            Ok(())
        }

        async fn channel_eof(
            &mut self,
            channel: ChannelId,
            session: &mut server::Session,
        ) -> Result<(), Self::Error> {
            if self.reading.take() == Some(channel) {
                finish(session, channel, 0)?;
            }
            Ok(())
        }

        async fn exec_request(
            &mut self,
            channel: ChannelId,
            data: &[u8],
            session: &mut server::Session,
        ) -> Result<(), Self::Error> {
            session.channel_success(channel)?;
            if data.starts_with(b"cat >") {
                self.reading = Some(channel);
                return Ok(());
            }
            let (out, err, status): (Vec<u8>, &[u8], u32) = match data {
                b"uname -r" => (b"2.6.31\n".to_vec(), b"", 0),
                b"big" => (vec![7u8; 300_000], b"", 0),
                b"fail" => (Vec::new(), b"no such file\n", 1),
                _ => (Vec::new(), b"", 0),
            };
            if !out.is_empty() {
                session.data(channel, out)?;
            }
            if !err.is_empty() {
                session.extended_data(channel, 1, err.to_vec())?;
            }
            finish(session, channel, status)
        }
    }

    /// Starts the fake Hub on a free local port, on a thread of its own; returns the port.
    fn start(host_key: PrivateKey, allowed: &PrivateKey) -> (u16, Arc<Mutex<Vec<u8>>>) {
        let input = Arc::new(Mutex::new(Vec::new()));
        let mut hub = FakeHub {
            allowed: allowed.public_key().clone(),
            input: input.clone(),
            reading: None,
        };
        let listener = std::net::TcpListener::bind("127.0.0.1:0").expect("a free port");
        let port = listener.local_addr().unwrap().port();
        listener.set_nonblocking(true).unwrap();
        std::thread::spawn(move || {
            let runtime = tokio::runtime::Builder::new_current_thread()
                .enable_all()
                .build()
                .unwrap();
            runtime.block_on(async move {
                let listener = tokio::net::TcpListener::from_std(listener).unwrap();
                let config = Arc::new(server::Config {
                    keys: vec![host_key],
                    auth_rejection_time: Duration::from_millis(10),
                    ..Default::default()
                });
                let _ = hub.run_on_socket(config, &listener).await;
            });
        });
        (port, input)
    }

    struct Files {
        dir: PathBuf,
    }

    impl Files {
        fn new(name: &str) -> Self {
            let dir = std::env::temp_dir().join(format!("hng-ssh-{name}-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            std::fs::create_dir_all(&dir).unwrap();
            Self { dir }
        }
        fn client_key(&self, key: &PrivateKey) -> PathBuf {
            let path = self.dir.join("id_ed25519");
            std::fs::write(&path, key.to_openssh(LineEnding::LF).unwrap().as_bytes()).unwrap();
            path
        }
        fn known_hosts(&self) -> PathBuf {
            self.dir.join("known_hosts")
        }
    }

    impl Drop for Files {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.dir);
        }
    }

    fn localhost() -> Host {
        Host::parse("127.0.0.1").unwrap()
    }

    #[test]
    fn stock_export_requires_an_existing_pin_and_never_records_keys() {
        let files = Files::new("export-strict");
        let client = key(1);
        let host_key = key(2);
        let (port, _) = start(host_key.clone(), &client);
        let id = files.client_key(&client);
        let hosts = files.known_hosts();
        let connect =
            || Session::connect_with_trust(&localhost(), port, &id, &hosts, Trust::Existing);
        assert!(matches!(connect(), Err(SshError::KnownHostsFile { .. })));
        assert!(!hosts.exists());
        std::fs::write(&hosts, b"# empty\n").unwrap();
        assert!(matches!(connect(), Err(SshError::KnownHostsFile { .. })));
        assert_eq!(std::fs::read(&hosts).unwrap(), b"# empty\n");
        let pin = |k: &PrivateKey| {
            format!(
                "[127.0.0.1]:{port} {}\n",
                k.public_key().to_openssh().unwrap()
            )
        };
        let wrong = pin(&key(3));
        std::fs::write(&hosts, &wrong).unwrap();
        assert!(matches!(connect(), Err(SshError::HostKeyChanged { .. })));
        assert_eq!(std::fs::read_to_string(&hosts).unwrap(), wrong);
        let expected = pin(&host_key);
        std::fs::write(&hosts, &expected).unwrap();
        let session = connect().expect("trusted synthetic host");
        drop(session);
        assert_eq!(std::fs::read_to_string(&hosts).unwrap(), expected);
    }

    #[test]
    fn a_new_hub_is_recorded_then_recognised() {
        let files = Files::new("new");
        let client = key(1);
        let (port, _) = start(key(2), &client);
        let id = files.client_key(&client);

        let mut session = Session::connect_on(&localhost(), port, &id, &files.known_hosts())
            .expect("first contact");
        let out = session
            .exec("uname -r", b"", Duration::from_secs(5))
            .unwrap();
        assert!(out.success());
        assert_eq!(out.stdout_text(), "2.6.31\n");
        drop(session);

        let recorded = std::fs::read_to_string(files.known_hosts()).unwrap();
        // the format of OpenSSH and the Python tools: [host]:port off port 22, the key itself
        assert!(
            recorded.starts_with(&format!("[127.0.0.1]:{port} ssh-ed25519 ")),
            "{recorded}"
        );
        assert_eq!(recorded.lines().count(), 1);

        // a second session checks against it and adds nothing
        Session::connect_on(&localhost(), port, &id, &files.known_hosts()).expect("known Hub");
        let again = std::fs::read_to_string(files.known_hosts()).unwrap();
        assert_eq!(again, recorded);
    }

    #[test]
    fn another_host_key_is_refused() {
        let files = Files::new("changed");
        let client = key(1);
        let (port, _) = start(key(3), &client);
        let id = files.client_key(&client);
        // the line a Hub with another key left
        let other = key(4).public_key().to_openssh().unwrap();
        std::fs::write(files.known_hosts(), format!("[127.0.0.1]:{port} {other}\n")).unwrap();

        match Session::connect_on(&localhost(), port, &id, &files.known_hosts()) {
            Err(SshError::HostKeyChanged { line, host, .. }) => {
                assert_eq!(line, 1);
                assert_eq!(host, "127.0.0.1");
            }
            other => panic!("expected HostKeyChanged, got {:?}", other.err()),
        }
        // nothing was added or replaced
        let left = std::fs::read_to_string(files.known_hosts()).unwrap();
        assert_eq!(left.lines().count(), 1);
    }

    #[test]
    fn a_key_the_hub_does_not_have_is_refused() {
        let files = Files::new("refused");
        let (port, _) = start(key(2), &key(1));
        let id = files.client_key(&key(9));
        assert!(matches!(
            Session::connect_on(&localhost(), port, &id, &files.known_hosts()),
            Err(SshError::NotAuthorized { .. })
        ));
    }

    #[test]
    fn input_output_errors_and_streams() {
        let files = Files::new("exec");
        let client = key(1);
        let (port, input) = start(key(2), &client);
        let id = files.client_key(&client);
        let mut session =
            Session::connect_on(&localhost(), port, &id, &files.known_hosts()).unwrap();

        let out = session
            .exec("cat > /tmp/x", b"payload bytes", Duration::from_secs(5))
            .unwrap();
        assert!(out.success());
        assert_eq!(input.lock().unwrap().as_slice(), b"payload bytes");

        input.lock().unwrap().clear();
        let big = vec![5u8; 200_000];
        let mut reports = Vec::new();
        let out = session
            .exec_input("cat > /tmp/y", &big, Duration::from_secs(5), &mut |n| {
                reports.push(n)
            })
            .unwrap();
        assert!(out.success());
        assert_eq!(input.lock().unwrap().len(), 200_000);
        assert_eq!(reports.last(), Some(&200_000));
        assert!(reports.len() >= 4, "{reports:?}");

        let out = session.exec("fail", b"", Duration::from_secs(5)).unwrap();
        assert_eq!(out.status, Some(1));
        assert_eq!(out.stderr_text(), "no such file");

        let mut file = Vec::new();
        let mut seen = 0;
        let (status, stderr) = session
            .exec_to("big", &mut file, Duration::from_secs(5), &mut |n| seen = n)
            .unwrap();
        assert_eq!(status, Some(0));
        assert!(stderr.is_empty());
        assert_eq!(file.len(), 300_000);
        assert_eq!(seen, 300_000);
    }

    #[test]
    fn no_hub_at_the_address() {
        let files = Files::new("none");
        let id = files.client_key(&key(1));
        // a port nothing listens on
        let port = std::net::TcpListener::bind("127.0.0.1:0")
            .unwrap()
            .local_addr()
            .unwrap()
            .port();
        assert!(matches!(
            Session::connect_on(&localhost(), port, &id, &files.known_hosts()),
            Err(SshError::Connect { .. })
        ));
    }

    #[test]
    fn an_unwritable_host_key_file_stops_before_connecting() {
        let files = Files::new("unwritable");
        let id = files.client_key(&key(1));
        // a folder where the file should be
        let path = files.dir.join("known_hosts_dir");
        std::fs::create_dir_all(&path).unwrap();
        assert!(matches!(
            Session::connect_on(&localhost(), 1, &id, &path),
            Err(SshError::KnownHostsFile { .. })
        ));
    }

    #[test]
    fn remove_known_host_removes_matching_entries_only() {
        let files = Files::new("rm-host");
        let hosts = files.known_hosts();
        let k1 = key(1).public_key().to_openssh().unwrap();
        let k2 = key(2).public_key().to_openssh().unwrap();
        std::fs::write(
            &hosts,
            format!(
                "# keep comment\n192.168.2.1 {k1}\n10.0.0.5 {k2}\n192.168.2.1,alias {k1}\n[192.168.2.1]:22 {k1}\n"
            ),
        )
        .unwrap();

        remove_known_host("192.168.2.1", &hosts).unwrap();
        let remaining = std::fs::read_to_string(&hosts).unwrap();
        assert_eq!(remaining, format!("# keep comment\n10.0.0.5 {k2}\n"));

        // Missing file is a no-op.
        remove_known_host("192.168.2.1", &files.dir.join("missing")).unwrap();
    }

    #[test]
    fn rsa_host_key_is_accepted_with_ed25519_client_key() {
        use russh::keys::ssh_key::private::RsaKeypair;
        use russh::keys::ssh_key::rand_core::{CryptoRng, TryCryptoRng, TryRng};

        struct SystemRng;
        impl TryRng for SystemRng {
            type Error = std::convert::Infallible;
            fn try_next_u32(&mut self) -> Result<u32, Self::Error> {
                let mut buf = [0u8; 4];
                self.try_fill_bytes(&mut buf)?;
                Ok(u32::from_le_bytes(buf))
            }
            fn try_next_u64(&mut self) -> Result<u64, Self::Error> {
                let mut buf = [0u8; 8];
                self.try_fill_bytes(&mut buf)?;
                Ok(u64::from_le_bytes(buf))
            }
            fn try_fill_bytes(&mut self, dest: &mut [u8]) -> Result<(), Self::Error> {
                getrandom::fill(dest).expect("system RNG");
                Ok(())
            }
        }
        impl TryCryptoRng for SystemRng {}

        fn to_rng<R: CryptoRng>(rng: &mut R) -> &mut R {
            rng
        }

        let rsa_pair = RsaKeypair::random(to_rng(&mut SystemRng), 1024).unwrap();
        let host_key = PrivateKey::new(KeypairData::Rsa(rsa_pair), "rsa-test").unwrap();
        let client = key(7);

        let files = Files::new("rsa-host");
        let (port, _) = start(host_key, &client);
        let id = files.client_key(&client);

        let mut session = Session::connect_on(&localhost(), port, &id, &files.known_hosts())
            .expect("RSA host key connects with Ed25519 client key");
        let out = session
            .exec("uname -r", b"", Duration::from_secs(5))
            .unwrap();
        assert!(out.success());
        assert_eq!(out.stdout_text(), "2.6.31\n");

        let recorded = std::fs::read_to_string(files.known_hosts()).unwrap();
        assert!(
            recorded.starts_with(&format!("[127.0.0.1]:{port} ssh-rsa ")),
            "{recorded}"
        );
    }
}
