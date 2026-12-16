//! The ssh module against an SSH server in this process that runs every
//! command with the local `sh`, as Dropbear does on a device. Unix only: the
//! commands need a POSIX shell, `cat`, `ls`, `mv`, `md5sum` and `sha256sum`.
#![cfg(unix)]

use std::cell::Cell;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::net::TcpListener;
use std::os::unix::fs::PermissionsExt;
use std::path::Path;
use std::process::Stdio;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

use hng_core::error::Error;
use hng_core::ssh::{
    Checksum, ChecksumAlgorithm, Exit, HostKeyStore, KeyPair, Limits, NewHostKey, Progress,
    Session, Target,
};
use md5::Md5;
use russh::keys::ssh_key::private::Ed25519Keypair;
use russh::keys::{HashAlg, PrivateKey, PublicKey};
use russh::server::{self, Auth, Msg, Session as ServerSession, VerifiedPublicKey};
use russh::{Channel, ChannelId, MethodKind, MethodSet};
use sha2::{Digest, Sha256};
use tokio::io::{AsyncRead, AsyncReadExt, AsyncWriteExt};
use tokio::process::{Child, ChildStdin, Command};

const UNIT_ID: &str = "hub-test-1";

/// Words that make the fake device misbehave when a command holds them (in a
/// device path, for a transfer).
mod quirk {
    /// Drops the connection, as a device that restarts does.
    pub const DROP_CONNECTION: &str = "drop the connection";
    /// Stops answering anything, as a device that freezes does.
    pub const FREEZE: &str = "freeze the device";
    /// Stops reading the command's input, and with it everything else.
    pub const STOP_READING: &str = "stop reading";
    /// Keeps the command's input open after its end, until the channel
    /// closes.
    pub const IGNORE_EOF: &str = "ignore eof";
}

/// Generous for CI, short enough for a test that waits on purpose.
fn limits() -> Limits<'static> {
    Limits {
        timeout: Duration::from_secs(20),
        cancelled: &|| false,
    }
}

/// A fake device listening on a local port, with its own host key.
struct FakeDevice {
    port: u16,
    /// How many of its commands are running.
    running: Arc<AtomicUsize>,
}

/// The host key of a fake device started with `host_seed`.
fn host_key(host_seed: u8) -> PrivateKey {
    PrivateKey::from(Ed25519Keypair::from_seed(&[host_seed; 32]))
}

impl FakeDevice {
    /// Starts a device whose host key comes from `host_seed` and that lets
    /// in `authorized` only.
    fn start(host_seed: u8, authorized: &KeyPair) -> Self {
        let authorized =
            PublicKey::from_openssh(&authorized.public_line().expect("the key encodes"))
                .expect("the public line parses");
        let config = Arc::new(server::Config {
            keys: vec![host_key(host_seed)],
            methods: MethodSet::from(&[MethodKind::PublicKey][..]),
            auth_rejection_time: Duration::from_millis(10),
            auth_rejection_time_initial: Some(Duration::ZERO),
            ..Default::default()
        });

        let listener = TcpListener::bind("127.0.0.1:0").expect("a local port");
        listener
            .set_nonblocking(true)
            .expect("a non-blocking socket");
        let port = listener.local_addr().expect("the port").port();
        let running = Arc::new(AtomicUsize::new(0));
        let counter = Arc::clone(&running);

        thread::spawn(move || {
            let runtime = tokio::runtime::Builder::new_current_thread()
                .enable_all()
                .build()
                .expect("a runtime");
            runtime.block_on(async move {
                let listener = tokio::net::TcpListener::from_std(listener).expect("a listener");
                while let Ok((socket, _)) = listener.accept().await {
                    let device = Device {
                        authorized: authorized.clone(),
                        stdin: HashMap::new(),
                        not_reading: HashSet::new(),
                        ignoring_eof: HashSet::new(),
                        running: Arc::clone(&counter),
                    };
                    let config = Arc::clone(&config);
                    tokio::spawn(async move {
                        if let Ok(session) = server::run_stream(config, socket, device).await {
                            let _ = session.await;
                        }
                    });
                }
            });
        });
        Self { port, running }
    }

    /// Waits up to 3 s for every command of the device to end.
    fn all_commands_ended(&self) -> bool {
        let start = Instant::now();
        while start.elapsed() < Duration::from_secs(3) {
            if self.running.load(Ordering::SeqCst) == 0 {
                return true;
            }
            thread::sleep(Duration::from_millis(20));
        }
        false
    }

    fn target(&self) -> Target {
        Target {
            unit_id: UNIT_ID.to_owned(),
            host: "127.0.0.1".to_owned(),
            port: self.port,
            user: "root".to_owned(),
        }
    }
}

/// One client connection to the fake device.
struct Device {
    authorized: PublicKey,
    stdin: HashMap<ChannelId, ChildStdin>,
    not_reading: HashSet<ChannelId>,
    ignoring_eof: HashSet<ChannelId>,
    running: Arc<AtomicUsize>,
}

impl server::Handler for Device {
    type Error = russh::Error;

    async fn auth_publickey(
        &mut self,
        _user: &str,
        key: VerifiedPublicKey<'_>,
    ) -> Result<Auth, Self::Error> {
        if key.public_key.key_data() == self.authorized.key_data() {
            Ok(Auth::Accept)
        } else {
            Ok(Auth::reject())
        }
    }

    async fn channel_open_session(
        &mut self,
        _channel: Channel<Msg>,
        reply: server::ChannelOpenHandle,
        _session: &mut ServerSession,
    ) -> Result<(), Self::Error> {
        reply.accept().await;
        Ok(())
    }

    async fn exec_request(
        &mut self,
        channel: ChannelId,
        data: &[u8],
        session: &mut ServerSession,
    ) -> Result<(), Self::Error> {
        let command = String::from_utf8_lossy(data);
        if command.contains(quirk::DROP_CONNECTION) {
            return Err(russh::Error::Disconnect);
        }
        if command.contains(quirk::FREEZE) {
            std::future::pending::<()>().await;
        }
        if command.contains(quirk::STOP_READING) {
            self.not_reading.insert(channel);
        }
        if command.contains(quirk::IGNORE_EOF) {
            self.ignoring_eof.insert(channel);
        }
        let mut child = Command::new("sh")
            .arg("-c")
            .arg(command.as_ref())
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()?;
        if let Some(stdin) = child.stdin.take() {
            self.stdin.insert(channel, stdin);
        }
        self.running.fetch_add(1, Ordering::SeqCst);
        session.channel_success(channel)?;
        tokio::spawn(relay(
            session.handle(),
            channel,
            child,
            Arc::clone(&self.running),
        ));
        Ok(())
    }

    async fn data(
        &mut self,
        channel: ChannelId,
        data: &[u8],
        _session: &mut ServerSession,
    ) -> Result<(), Self::Error> {
        if self.not_reading.contains(&channel) {
            std::future::pending::<()>().await;
        }
        if let Some(stdin) = self.stdin.get_mut(&channel) {
            // A command that stopped reading (a failed `cat >`) gets no more.
            if stdin.write_all(data).await.is_err() {
                self.stdin.remove(&channel);
            }
        }
        Ok(())
    }

    async fn channel_eof(
        &mut self,
        channel: ChannelId,
        _session: &mut ServerSession,
    ) -> Result<(), Self::Error> {
        if !self.ignoring_eof.contains(&channel) {
            self.stdin.remove(&channel);
        }
        Ok(())
    }

    /// Dropbear closes a command's input when its channel closes.
    async fn channel_close(
        &mut self,
        channel: ChannelId,
        _session: &mut ServerSession,
    ) -> Result<(), Self::Error> {
        self.stdin.remove(&channel);
        Ok(())
    }
}

/// Sends the command's output and status back, then closes its channel.
async fn relay(
    handle: server::Handle,
    channel: ChannelId,
    mut child: Child,
    running: Arc<AtomicUsize>,
) {
    let (stdout, stderr) =
        tokio::join!(read_all(child.stdout.take()), read_all(child.stderr.take()));
    let status = child
        .wait()
        .await
        .ok()
        .and_then(|status| status.code())
        .map_or(255, |code| code as u32);
    running.fetch_sub(1, Ordering::SeqCst);

    let _ = handle.data(channel, stdout).await;
    let _ = handle.extended_data(channel, 1, stderr).await;
    let _ = handle.exit_status_request(channel, status).await;
    let _ = handle.eof(channel).await;
    let _ = handle.close(channel).await;
}

async fn read_all(stream: Option<impl AsyncRead + Unpin>) -> Vec<u8> {
    let mut bytes = Vec::new();
    if let Some(mut stream) = stream {
        let _ = stream.read_to_end(&mut bytes).await;
    }
    bytes
}

/// A key, the host key records and a session on a fresh device.
struct Fixture {
    folder: tempfile::TempDir,
    key: KeyPair,
    host_keys: HostKeyStore,
}

impl Fixture {
    fn new() -> Self {
        let folder = tempfile::tempdir().expect("a temporary folder");
        let host_keys = HostKeyStore::new(&folder.path().join("ssh"));
        Self {
            key: KeyPair::generate("test").expect("a key is made"),
            folder,
            host_keys,
        }
    }

    fn device(&self, host_seed: u8) -> FakeDevice {
        FakeDevice::start(host_seed, &self.key)
    }

    /// Connects as the device's first access does, recording its host key.
    fn connect(&self, device: &FakeDevice) -> Result<Session, Error> {
        self.connect_as(device, NewHostKey::Record)
    }

    fn connect_as(&self, device: &FakeDevice, new_host_key: NewHostKey) -> Result<Session, Error> {
        Session::connect(
            &device.target(),
            &self.key,
            &self.host_keys,
            new_host_key,
            &limits(),
        )
    }

    /// A path in the test folder, which the fake device shares.
    fn path(&self, name: &str) -> String {
        self.folder.path().join(name).display().to_string()
    }
}

fn sample(len: usize) -> Vec<u8> {
    (0..len).map(|index| (index * 31 % 251) as u8).collect()
}

fn checksum_of(algorithm: ChecksumAlgorithm, bytes: &[u8]) -> Checksum {
    let digest = match algorithm {
        ChecksumAlgorithm::Md5 => Md5::digest(bytes).to_vec(),
        ChecksumAlgorithm::Sha256 => Sha256::digest(bytes).to_vec(),
    };
    Checksum {
        algorithm,
        hex: digest.iter().map(|byte| format!("{byte:02x}")).collect(),
    }
}

#[test]
fn a_command_returns_its_status_and_both_outputs() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");

    let output = session
        .exec("echo out; echo err >&2; exit 3", &limits())
        .expect("the command ran");

    assert_eq!(output.exit, Exit::Status(3));
    assert!(!output.success());
    assert_eq!(output.stdout, b"out\n");
    assert_eq!(output.stderr, b"err\n");
    session.close().expect("closed");
}

#[test]
fn a_command_reads_an_empty_standard_input() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");

    let output = session
        .exec("cat; echo done", &limits())
        .expect("the command ran");

    assert!(output.success());
    assert_eq!(output.stdout, b"done\n");
}

#[test]
fn a_command_that_drops_the_connection_ends_without_an_error() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let output = session
        .exec(quirk::DROP_CONNECTION, &limits())
        .expect("no error");

    assert_eq!(output.exit, Exit::ConnectionLost);
    assert!(!output.success());
}

#[test]
fn an_upload_and_a_download_are_checked_with_md5_by_default() {
    round_trip(ChecksumAlgorithm::Md5);
}

#[test]
fn an_upload_and_a_download_can_be_checked_with_sha256() {
    round_trip(ChecksumAlgorithm::Sha256);
}

fn round_trip(algorithm: ChecksumAlgorithm) {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let mut session = fixture.connect(&device).expect("connected");
    if algorithm != ChecksumAlgorithm::Md5 {
        session.set_checksum(algorithm, algorithm.applet());
    }
    let bytes = sample(300_000);
    let local = fixture.folder.path().join("local.bin");
    fs::write(&local, &bytes).expect("the local file is written");
    fs::create_dir(fixture.folder.path().join("it's a dir")).expect("the device folder exists");
    let remote = fixture.path("it's a dir/the file");

    let mut steps = Vec::new();
    let uploaded = session
        .upload(&local, &remote, Some(0o755), &limits(), &mut |progress| {
            steps.push(progress)
        })
        .expect("uploaded");

    assert_eq!(uploaded.bytes, bytes.len() as u64);
    assert_eq!(uploaded.checksum, checksum_of(algorithm, &bytes));
    assert_eq!(fs::read(&remote).expect("the device file exists"), bytes);
    let mode = fs::metadata(&remote)
        .expect("the device file exists")
        .permissions()
        .mode();
    assert_eq!(mode & 0o777, 0o755);
    assert!(
        !Path::new(&format!("{remote}.hng-new")).exists(),
        "no temporary file is left"
    );
    check_progress(&steps, bytes.len() as u64);

    let back = fixture.folder.path().join("back").join("copy.bin");
    fs::create_dir(back.parent().expect("a folder")).expect("the local folder exists");
    let mut steps = Vec::new();
    let downloaded = session
        .download(&remote, &back, &limits(), &mut |progress| {
            steps.push(progress)
        })
        .expect("downloaded");

    assert_eq!(downloaded, uploaded);
    assert_eq!(fs::read(&back).expect("the copy exists"), bytes);
    check_progress(&steps, bytes.len() as u64);
}

fn check_progress(steps: &[Progress], total: u64) {
    let total = Some(total);
    assert_eq!(steps.first(), Some(&Progress { done: 0, total }));
    assert_eq!(steps.last().map(|step| step.total), Some(total));
    assert_eq!(steps.last().map(|step| Some(step.done)), Some(total));
    assert!(steps.windows(2).all(|pair| pair[0].done <= pair[1].done));
}

#[test]
fn an_upload_whose_checksum_differs_leaves_the_target_as_it_was() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let mut session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("new.bin");
    fs::write(&local, b"new content").expect("the local file is written");
    let remote = fixture.path("target");
    fs::write(&remote, b"old content").expect("the device file exists");
    // Prints a checksum line of zeros for any file.
    session.set_checksum(
        ChecksumAlgorithm::Md5,
        &format!("echo {} #", "0".repeat(32)),
    );

    let error = session
        .upload(&local, &remote, None, &limits(), &mut |_| {})
        .expect_err("the checksums differ");

    assert_eq!(error.kind(), "transfer_failed");
    assert!(
        error
            .to_string()
            .contains(&checksum_of(ChecksumAlgorithm::Md5, b"new content").hex),
        "{error}"
    );
    assert_eq!(
        fs::read(&remote).expect("the target is kept"),
        b"old content"
    );
    assert!(
        !Path::new(&format!("{remote}.hng-new")).exists(),
        "the temporary file is removed"
    );
}

#[test]
fn an_upload_into_a_missing_folder_reports_the_device_error() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("file");
    fs::write(&local, b"content").expect("the local file is written");

    let error = session
        .upload(
            &local,
            &fixture.path("missing/file"),
            None,
            &limits(),
            &mut |_| {},
        )
        .expect_err("no such folder");

    assert_eq!(error.kind(), "transfer_failed");
    assert!(
        error
            .to_string()
            .contains("writing the file ended with status"),
        "{error}"
    );
}

#[test]
fn a_local_read_error_stops_the_upload_at_once() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    // A folder opens on Unix, and reading it fails once the upload started.
    let folder = fixture.folder.path().join("a folder");
    fs::create_dir(&folder).expect("the folder exists");
    let remote = fixture.path("target");
    let start = Instant::now();

    let error = session
        .upload(&folder, &remote, None, &limits(), &mut |_| {})
        .expect_err("a folder cannot be read");

    assert_eq!(error.kind(), "io", "{error}");
    assert!(start.elapsed() < Duration::from_secs(5));
    assert!(!Path::new(&remote).exists());
    assert!(
        !Path::new(&format!("{remote}.hng-new")).exists(),
        "the temporary file is removed"
    );
}

#[test]
fn a_command_output_is_saved_with_its_sha256() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let bytes = sample(200_000);
    let source = fixture.path("source.bin");
    fs::write(&source, &bytes).expect("the device file exists");
    let local = fixture.folder.path().join("backup.bin");

    let mut steps = Vec::new();
    let saved = session
        .download_output(
            &format!("cat {}", hng_core::ssh::quote(&source)),
            &local,
            &limits(),
            &mut |progress| steps.push(progress),
        )
        .expect("saved");

    assert_eq!(saved.bytes, bytes.len() as u64);
    assert_eq!(
        saved.checksum,
        checksum_of(ChecksumAlgorithm::Sha256, &bytes)
    );
    assert_eq!(fs::read(&local).expect("the copy exists"), bytes);
    assert_eq!(
        steps.first(),
        Some(&Progress {
            done: 0,
            total: None
        })
    );
    assert_eq!(
        steps.last(),
        Some(&Progress {
            done: bytes.len() as u64,
            total: None
        })
    );
}

#[test]
fn a_failed_command_output_is_not_kept() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("backup.bin");
    fs::write(&local, b"the last good backup").expect("the old file exists");

    let error = session
        .download_output(
            "echo partial; echo broken >&2; exit 2",
            &local,
            &limits(),
            &mut |_| {},
        )
        .expect_err("the command failed");

    assert_eq!(error.kind(), "transfer_failed");
    // The caller's command may print anything: only the size is kept.
    assert!(
        error
            .to_string()
            .contains("status 2 (7 bytes of error output)"),
        "{error}"
    );
    assert_eq!(
        fs::read(&local).expect("the old file is kept"),
        b"the last good backup"
    );
}

#[test]
fn downloading_a_missing_file_fails_and_writes_nothing() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("copy");

    let error = session
        .download(&fixture.path("missing"), &local, &limits(), &mut |_| {})
        .expect_err("no such file");

    assert_eq!(error.kind(), "transfer_failed");
    assert!(!local.exists());
}

#[test]
fn the_first_host_key_is_recorded_and_a_changed_one_is_refused() {
    let fixture = Fixture::new();
    let first = fixture.device(1);
    fixture
        .connect(&first)
        .expect("first access")
        .close()
        .expect("closed");
    fixture
        .connect_as(&first, NewHostKey::Refuse)
        .expect("the same key")
        .close()
        .expect("closed");

    // Another machine answering for the same unit id: refused even when
    // the caller records new keys.
    let other = fixture.device(2);
    let fingerprints = [1, 2].map(fingerprint_of);
    for new_host_key in [NewHostKey::Refuse, NewHostKey::Record] {
        let error = fixture
            .connect_as(&other, new_host_key)
            .err()
            .expect("the key changed");
        assert_eq!(error.kind(), "host_key_changed");
        let message = error.to_string();
        assert!(message.contains(UNIT_ID), "{message}");
        // The recorded and the offered key, for the user to compare, and
        // the step that replaces the recorded one.
        for fingerprint in &fingerprints {
            assert!(message.contains(fingerprint.as_str()), "{message}");
        }
        assert!(message.contains("Confirm fingerprint"), "{message}");
        assert!(message.contains("replaces the recorded one"), "{message}");
    }

    assert!(fixture.host_keys.forget(UNIT_ID).expect("forgotten"));
    fixture.connect(&other).expect("the new key is recorded");
}

#[test]
fn an_unknown_host_key_is_refused_unless_the_caller_records_it() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let records = fixture.folder.path().join("ssh").join("known_hosts");

    let error = fixture
        .connect_as(&device, NewHostKey::Refuse)
        .err()
        .expect("an unknown key is refused");

    assert_eq!(error.kind(), "host_key_unknown");
    assert!(error.to_string().contains(UNIT_ID), "{error}");
    // The user compares it with the device's own.
    assert!(error.to_string().contains(&fingerprint_of(1)), "{error}");
    assert!(error.to_string().contains("Confirm fingerprint"), "{error}");
    assert_eq!(error.exit_code(), 16);
    assert!(!records.exists(), "nothing is recorded");

    fixture
        .connect_as(&device, NewHostKey::Record)
        .expect("the first access records the key")
        .close()
        .expect("closed");
    fixture
        .connect_as(&device, NewHostKey::Refuse)
        .expect("the key is now known")
        .close()
        .expect("closed");
}

#[test]
fn a_refused_key_is_a_device_refusal() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let stranger = KeyPair::generate("stranger").expect("a key is made");

    let error = Session::connect(
        &device.target(),
        &stranger,
        &fixture.host_keys,
        NewHostKey::Record,
        &limits(),
    )
    .err()
    .expect("the key is refused");

    assert_eq!(error.kind(), "ssh_authentication");
    assert_eq!(error.exit_code(), 14);
    assert!(
        error.to_string().contains(&stranger.fingerprint()),
        "{error}"
    );
}

#[test]
fn a_device_that_never_answers_times_out() {
    let fixture = Fixture::new();
    // Accepts the connection in the kernel, never sends the SSH banner.
    let silent = TcpListener::bind("127.0.0.1:0").expect("a local port");
    let target = Target {
        unit_id: UNIT_ID.to_owned(),
        host: "127.0.0.1".to_owned(),
        port: silent.local_addr().expect("the port").port(),
        user: "root".to_owned(),
    };
    let limits = Limits {
        timeout: Duration::from_millis(300),
        cancelled: &|| false,
    };

    let error = Session::connect(
        &target,
        &fixture.key,
        &fixture.host_keys,
        NewHostKey::Record,
        &limits,
    )
    .err()
    .expect("no answer");

    assert_eq!(error.kind(), "timeout");
}

#[test]
fn a_command_past_its_time_limit_times_out() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let limits = Limits {
        timeout: Duration::from_millis(300),
        cancelled: &|| false,
    };

    let error = session.exec("sleep 5", &limits).expect_err("too slow");

    assert_eq!(error.kind(), "timeout");
}

#[test]
fn a_cancelled_command_stops_without_waiting_for_its_end() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let start = Instant::now();
    let cancelled = || start.elapsed() > Duration::from_millis(200);
    let limits = Limits {
        timeout: Duration::from_secs(20),
        cancelled: &cancelled,
    };

    let error = session.exec("sleep 5", &limits).expect_err("cancelled");

    assert_eq!(error.kind(), "interrupted");
    assert_eq!(error.exit_code(), 11);
    assert!(start.elapsed() < Duration::from_secs(4));
}

#[test]
fn a_machine_that_refuses_the_key_leaves_no_host_key_record() {
    let fixture = Fixture::new();
    // Another SSH machine at the device's address, which refuses our key.
    let stranger = FakeDevice::start(9, &KeyPair::generate("other").expect("a key is made"));
    let records = fixture.folder.path().join("ssh").join("known_hosts");

    let error = fixture
        .connect(&stranger)
        .err()
        .expect("the key is refused");

    assert_eq!(error.kind(), "ssh_authentication");
    assert!(!records.exists(), "nothing is recorded");
    let device = fixture.device(1);
    fixture
        .connect(&device)
        .expect("the real device is not refused")
        .close()
        .expect("closed");
    assert!(records.exists(), "the real device's key is recorded");
}

#[test]
fn a_stopped_upload_ends_the_device_command_and_leaves_no_file() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("big.bin");
    fs::write(&local, sample(32 * 1024 * 1024)).expect("the local file is written");
    // The device ends the command's input only when its channel closes.
    let remote = fixture.path(quirk::IGNORE_EOF);
    // Cancels once the first megabyte is sent.
    let sent = Cell::new(0);
    let cancelled = || sent.get() > 1024 * 1024;
    let limits = Limits {
        timeout: Duration::from_secs(20),
        cancelled: &cancelled,
    };

    let error = session
        .upload(&local, &remote, None, &limits, &mut |progress| {
            sent.set(progress.done)
        })
        .expect_err("cancelled");

    assert_eq!(error.kind(), "interrupted");
    assert!(device.all_commands_ended(), "the device's cat still runs");
    assert!(!Path::new(&format!("{remote}.hng-new")).exists());
    assert!(!Path::new(&remote).exists());
}

#[test]
fn an_upload_to_a_device_that_stops_reading_times_out() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("big.bin");
    fs::write(&local, sample(8 * 1024 * 1024)).expect("the local file is written");
    let remote = fixture.path(quirk::STOP_READING);
    let limits = Limits {
        timeout: Duration::from_secs(1),
        cancelled: &|| false,
    };
    let start = Instant::now();

    let error = session
        .upload(&local, &remote, None, &limits, &mut |_| {})
        .expect_err("the device stopped reading");

    assert_eq!(error.kind(), "timeout", "{error}");
    // The time limit, then up to 3 s for each clean-up step.
    assert!(start.elapsed() < Duration::from_secs(10));
}

#[test]
fn a_connection_lost_during_an_upload_is_a_connection_error() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let local = fixture.folder.path().join("file");
    fs::write(&local, sample(100_000)).expect("the local file is written");

    let error = session
        .upload(
            &local,
            &fixture.path(quirk::DROP_CONNECTION),
            None,
            &limits(),
            &mut |_| {},
        )
        .expect_err("the connection dropped");

    assert_eq!(error.kind(), "ssh_connection", "{error}");
}

#[test]
fn a_download_whose_checksum_differs_is_not_kept() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let mut session = fixture.connect(&device).expect("connected");
    let remote = fixture.path("source");
    fs::write(&remote, b"content").expect("the device file exists");
    let local = fixture.folder.path().join("copy");
    // Prints a checksum line of zeros for any file.
    session.set_checksum(
        ChecksumAlgorithm::Md5,
        &format!("echo {} #", "0".repeat(32)),
    );

    let error = session
        .download(&remote, &local, &limits(), &mut |_| {})
        .expect_err("the checksums differ");

    assert_eq!(error.kind(), "transfer_failed");
    assert!(
        error
            .to_string()
            .contains(&checksum_of(ChecksumAlgorithm::Md5, b"content").hex),
        "{error}"
    );
    assert!(!local.exists());
}

#[test]
fn keepalive_ends_a_command_on_a_device_that_stopped_answering() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("connected");
    let limits = Limits {
        timeout: Duration::from_secs(60),
        cancelled: &|| false,
    };
    let start = Instant::now();

    let output = session
        .exec(quirk::FREEZE, &limits)
        .expect("a lost connection is no error");

    assert_eq!(output.exit, Exit::ConnectionLost);
    // Four keepalive intervals of 5 s, well before the time limit.
    assert!(start.elapsed() < Duration::from_secs(30));
}

#[test]
fn connecting_from_inside_an_async_runtime_is_an_error_not_a_panic() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .expect("a runtime");

    let error = runtime
        .block_on(async { fixture.connect(&device) })
        .err()
        .expect("refused inside a runtime");

    assert_eq!(error.kind(), "io");
    assert!(error.to_string().contains("async runtime"), "{error}");
}

/// The SHA-256 fingerprint of a fake device's host key, as the errors give it.
fn fingerprint_of(host_seed: u8) -> String {
    host_key(host_seed)
        .public_key()
        .fingerprint(HashAlg::Sha256)
        .to_string()
}

#[test]
fn a_confirmed_unknown_key_is_recorded_only_from_that_device() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let stranger = fixture.device(3);
    let records = fixture.folder.path().join("ssh").join("known_hosts");
    let confirmed = NewHostKey::Confirmed {
        fingerprint: fingerprint_of(1),
        replaces: None,
    };

    // Another machine answers once the user confirmed the device's key.
    let error = fixture
        .connect_as(&stranger, confirmed.clone())
        .err()
        .expect("not the confirmed key");
    assert_eq!(error.kind(), "host_key_unknown");
    assert!(!records.exists(), "nothing is recorded");

    fixture
        .connect_as(&device, confirmed)
        .expect("the confirmed key")
        .close()
        .expect("closed");
    fixture
        .connect_as(&device, NewHostKey::Refuse)
        .expect("the key is now known")
        .close()
        .expect("closed");
}

#[test]
fn a_confirmed_change_replaces_only_the_key_the_user_saw() {
    let fixture = Fixture::new();
    let old = fixture.device(1);
    let new = fixture.device(2);
    let stranger = fixture.device(3);
    fixture
        .connect(&old)
        .expect("first access")
        .close()
        .expect("closed");
    let replace = NewHostKey::Confirmed {
        fingerprint: fingerprint_of(2),
        replaces: Some(fingerprint_of(1)),
    };

    // A confirmation without the recorded key the user saw replaces nothing,
    // nor does one that another machine answers.
    let unseen = NewHostKey::Confirmed {
        fingerprint: fingerprint_of(2),
        replaces: None,
    };
    for (device, new_host_key) in [(&new, unseen), (&stranger, replace.clone())] {
        let error = fixture
            .connect_as(device, new_host_key)
            .err()
            .expect("not replaced");
        assert_eq!(error.kind(), "host_key_changed");
    }
    // The confirmed device refuses the user's key: nothing is replaced.
    let refusing = FakeDevice::start(2, &KeyPair::generate("other").expect("a key is made"));
    let error = fixture
        .connect_as(&refusing, replace.clone())
        .err()
        .expect("the login is refused");
    assert_eq!(error.kind(), "ssh_authentication");
    // The old device answers: accepted, as any connection, with nothing
    // replaced, and the session says which key answered.
    let session = fixture
        .connect_as(&old, replace.clone())
        .expect("the recorded key");
    assert_eq!(session.host_key(), fingerprint_of(1));
    session.close().expect("closed");
    fixture
        .connect_as(&old, NewHostKey::Refuse)
        .expect("the old key is still recorded")
        .close()
        .expect("closed");

    let session = fixture
        .connect_as(&new, replace)
        .expect("the confirmed key replaces the old one");
    assert_eq!(session.host_key(), fingerprint_of(2));
    session.close().expect("closed");
    fixture
        .connect_as(&new, NewHostKey::Refuse)
        .expect("the new key is recorded")
        .close()
        .expect("closed");
    let error = fixture
        .connect_as(&old, NewHostKey::Refuse)
        .err()
        .expect("the old key is replaced");
    assert_eq!(error.kind(), "host_key_changed");
}

/// Connects as a first access that does not know the unit id: the target's
/// one is a provisional name.
fn connect_later(fixture: &Fixture, device: &FakeDevice) -> Result<Session, Error> {
    let target = Target {
        unit_id: "provisional".to_owned(),
        ..device.target()
    };
    Session::connect(
        &target,
        &fixture.key,
        &fixture.host_keys,
        NewHostKey::RecordLater,
        &limits(),
    )
}

#[test]
fn a_record_later_session_records_its_key_under_the_unit_id_read_after_login() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let records = fixture.folder.path().join("ssh").join("known_hosts");

    // The step's observation or dry run: connect, read, close.
    let session = connect_later(&fixture, &device).expect("logged in");
    assert_eq!(session.host_key(), fingerprint_of(1));
    session.close().expect("closed");
    assert!(!records.exists(), "nothing is recorded");

    let session = connect_later(&fixture, &device).expect("logged in");
    assert_eq!(session.record_host_key(UNIT_ID).expect("recorded"), None);
    session.close().expect("closed");

    assert_eq!(
        fixture.host_keys.recorded(UNIT_ID).expect("readable"),
        Some(fingerprint_of(1))
    );
    assert_eq!(
        fixture.host_keys.recorded("provisional").expect("readable"),
        None
    );
    fixture
        .connect_as(&device, NewHostKey::Refuse)
        .expect("the key is now known")
        .close()
        .expect("closed");
}

#[test]
fn a_record_later_session_replaces_the_key_of_a_reset_device() {
    let fixture = Fixture::new();
    let old = fixture.device(1);
    let reset = fixture.device(2);
    fixture
        .connect(&old)
        .expect("first access")
        .close()
        .expect("closed");

    // The device came back from its factory reset with a new key: let in,
    // with nothing changed until the step records it.
    let session = connect_later(&fixture, &reset).expect("logged in");
    assert_eq!(
        fixture.host_keys.recorded(UNIT_ID).expect("readable"),
        Some(fingerprint_of(1))
    );
    assert_eq!(
        session.record_host_key(UNIT_ID).expect("replaced"),
        Some(fingerprint_of(1))
    );
    session.close().expect("closed");

    fixture
        .connect_as(&reset, NewHostKey::Refuse)
        .expect("the new key is recorded")
        .close()
        .expect("closed");
    let error = fixture
        .connect_as(&old, NewHostKey::Refuse)
        .err()
        .expect("the old key is replaced");
    assert_eq!(error.kind(), "host_key_changed");
}

#[test]
fn a_record_later_session_refused_by_the_device_records_nothing() {
    let fixture = Fixture::new();
    let stranger = FakeDevice::start(9, &KeyPair::generate("other").expect("a key is made"));
    let records = fixture.folder.path().join("ssh").join("known_hosts");

    let error = connect_later(&fixture, &stranger)
        .err()
        .expect("the key is refused");

    assert_eq!(error.kind(), "ssh_authentication");
    assert_eq!(error.exit_code(), 14);
    assert!(!records.exists(), "nothing is recorded");
}

#[test]
fn only_a_record_later_session_records_its_key_afterwards() {
    let fixture = Fixture::new();
    let device = fixture.device(1);
    let session = fixture.connect(&device).expect("first access");

    let error = session
        .record_host_key("hub-other")
        .expect_err("the key was checked under the target's unit id");

    assert_eq!(error.kind(), "invalid_arguments");
    assert_eq!(
        fixture.host_keys.recorded("hub-other").expect("readable"),
        None
    );
}
