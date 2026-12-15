//! Native transport for the explicitly confirmed, update-only handset flow.
//! No process-wide network change and no route through Wi-Fi.
use super::{files, with_host};
use hng_core::{
    hub_ssh::{Remote, Session, SshError},
    net::Host,
    owner_key,
    remote::{Handset, State},
};
pub use hng_handset::RELEASE;
use hng_handset::{Connection, Package, Result};

use jni::objects::{JByteArray, JString};
use sha2::{Digest, Sha256};
use socket2::{Domain, Protocol, Socket, Type};
use std::{
    fs,
    io::Write,
    net::{Ipv4Addr, SocketAddrV4, TcpStream},
    os::fd::AsRawFd,
    path::Path,
    time::Duration,
};

#[cfg(feature = "runtime-403")]
pub const HUB_FILES: &str = include_str!("../../firmware/v4.0.3/hub-files.json");
#[cfg(not(feature = "runtime-403"))]
pub const HUB_FILES: &str = include_str!("../../../desktop/assets/hub-files.json");
pub const REVIEW_BUILD: bool = cfg!(feature = "runtime-403");

#[link(name = "android")]
extern "C" {
    fn android_setsocknetwork(network: u64, fd: i32) -> i32;
}

#[derive(PartialEq, Eq)]
struct Network {
    handle: u64,
    last: u8,
    device: u32,
}

fn network() -> Result<Network> {
    if cfg!(feature = "lab") {
        return Err("usb");
    }
    let raw: String = with_host(|env, host| {
        let result = env
            .call_method(host, "remoteNetwork", "()Ljava/lang/String;", &[])?
            .l()?;
        let value = JString::from(result);
        let text: String = env.get_string(&value)?.into();
        Ok(text)
    })
    .map_err(|_| "driver")?;
    match raw.as_str() {
        "usb" => return Err("usb"),
        "driver" => return Err("driver"),
        "multiple" => return Err("multiple"),
        _ => {}
    }
    let mut fields = raw.split(':');
    let handle = fields
        .next()
        .and_then(|s| s.parse::<u64>().ok())
        .filter(|v| *v != 0)
        .ok_or("route")?;
    let last = fields
        .next()
        .and_then(|s| s.parse::<u8>().ok())
        .filter(|v| (2..=254).contains(v))
        .ok_or("route")?;
    let device = fields
        .next()
        .and_then(|s| s.parse::<u32>().ok())
        .ok_or("route")?;
    if fields.next().is_some() {
        return Err("route");
    }
    Ok(Network {
        handle,
        last,
        device,
    })
}

impl Network {
    fn socket(&self) -> Result<TcpStream> {
        let socket =
            Socket::new(Domain::IPV4, Type::STREAM, Some(Protocol::TCP)).map_err(|_| "route")?;
        // SAFETY: the descriptor is live, owned here, and has not connected.
        // Only this socket uses the network handle obtained from Android.
        if unsafe { android_setsocknetwork(self.handle, socket.as_raw_fd()) } != 0 {
            return Err("route");
        }
        let local = Ipv4Addr::new(192, 168, 2, self.last);
        socket
            .bind(&SocketAddrV4::new(local, 0).into())
            .map_err(|_| "route")?;
        let target = SocketAddrV4::new(Ipv4Addr::new(192, 168, 2, 1), 22);
        socket
            .connect_timeout(&target.into(), Duration::from_secs(6))
            .map_err(|_| "usb")?;
        let stream: TcpStream = socket.into();
        if stream.local_addr().map_err(|_| "route")?.ip() != local || network()? != *self {
            return Err("route");
        }
        Ok(stream)
    }
}

struct HandsetLink {
    network: Network,
    session: Session,
    key: String,
}

fn connect(known: &Path, pinned: bool) -> Result<HandsetLink> {
    let network = network()?;
    let dir = owner_key::ssh_dir().map_err(|_| "owner")?;
    let key = owner_key::find(&dir).map_err(|_| "owner")?.ok_or("owner")?;
    let host = Host::parse("192.168.2.1").map_err(|_| "route")?;
    let session =
        Session::connect_bound(&host, network.socket()?, &key.private_path, known, pinned)
            .map_err(|e| match e {
                SshError::HostKeyChanged { .. } | SshError::KnownHostsFile { .. } => "changed",
                _ => "owner",
            })?;
    let identity = fs::read(known).map_err(|_| "identity")?;
    if identity.is_empty() {
        return Err("identity");
    }
    Ok(HandsetLink {
        network,
        session,
        key: format!("{:x}", Sha256::digest(identity)),
    })
}

impl Connection for HandsetLink {
    fn route(&self) -> Result<()> {
        if network()? == self.network {
            Ok(())
        } else {
            Err("changed")
        }
    }
    fn host_key(&self) -> &str {
        &self.key
    }
    fn free_bytes(&self) -> u64 {
        with_host(|env, host| env.call_method(host, "backupSpace", "()J", &[])?.j())
            .unwrap_or(0)
            .max(0) as u64
    }
    fn command(&mut self, command: &str, input: &[u8], timeout: Duration) -> Result<Vec<u8>> {
        self.route()?;
        let result = self
            .session
            .exec(command, input, timeout)
            .map_err(|_| "interrupted")?;
        if !result.success() {
            return Err("preflight");
        }
        Ok(result.stdout)
    }
    fn stream(&mut self, command: &str, output: &mut dyn Write) -> Result<()> {
        self.route()?;
        let (status, stderr) = self
            .session
            .exec_to(command, output, Duration::from_secs(45), &mut |_| {})
            .map_err(|_| "backup")?;
        if status != Some(0) || !stderr.is_empty() {
            return Err("backup");
        }
        Ok(())
    }
}

fn payload() -> Result<Package> {
    let bytes = with_host(|env, host| {
        let array = env.call_method(host, "remoteRuntime", "()[B", &[])?.l()?;
        env.convert_byte_array(JByteArray::from(array))
    })
    .map_err(|_| "bundle")?;
    Package::parse(&bytes)
}

fn pin(path: &Path, data: &[u8]) -> Result<()> {
    use std::fs::OpenOptions;
    match OpenOptions::new().write(true).create_new(true).open(path) {
        Ok(mut file) => {
            if file.write_all(data).and_then(|_| file.sync_all()).is_err() {
                let _ = fs::remove_file(path);
                return Err("space");
            }
            Ok(())
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists && !path.is_symlink() => {
            if fs::read(path).map_err(|_| "changed")? == data {
                Ok(())
            } else {
                Err("changed")
            }
        }
        Err(_) => Err("owner"),
    }
}

pub fn run(action: &str, expected: &str) -> std::result::Result<Handset, String> {
    execute(action, expected).map_err(str::to_owned)
}

fn execute(action: &str, expected: &str) -> Result<Handset> {
    if !matches!(action, "check" | "install" | "bundle")
        || (cfg!(feature = "lab") && action != "bundle")
    {
        return Err("upgrade_only");
    }
    if (action == "install" || !expected.is_empty())
        && (expected.len() != 64 || !expected.bytes().all(|b| b.is_ascii_hexdigit()))
    {
        return Err("request");
    }
    let package = payload()?;
    if action == "bundle" {
        return Ok(Handset::default());
    }
    let root = files().ok_or("owner")?;
    let trust = root.join("touchscreen-hosts");
    fs::create_dir_all(&trust).map_err(|_| "space")?;
    if trust.is_symlink() {
        return Err("owner");
    }
    let scratch = tempfile::tempdir_in(&trust).map_err(|_| "space")?;
    let known = if expected.is_empty() {
        scratch.path().join("key")
    } else {
        trust.join(expected)
    };
    let mut link = connect(&known, !expected.is_empty())?;
    let result = if action == "check" {
        let checked = hng_handset::inspect(&mut link, &package)?;
        let data = fs::read(&known).map_err(|_| "owner")?;
        if !expected.is_empty()
            && fs::read_to_string(trust.join(format!("target-{expected}")))
                .as_deref()
                .ok()
                != Some(checked.unit_digest())
        {
            return Err("changed");
        }
        // Every USB remote has the same IP. Pin per factory identity AND
        // reviewed image so the next remote cannot inherit the confirmation.
        pin(
            &trust.join(format!("unit-{}", checked.unit_digest())),
            &data,
        )?;
        pin(&trust.join(&checked.token), &data)?;
        pin(
            &trust.join(format!("target-{}", checked.token)),
            checked.unit_digest().as_bytes(),
        )?;
        if hng_handset::already_installed(&mut link, &package, &checked)? {
            return Ok(Handset {
                state: State::Installed,
                model: checked.model,
                token: checked.token,
                stock_version: None,
            });
        }
        if !expected.is_empty() && expected != checked.token {
            return Err("changed");
        }
        checked
    } else {
        let approved =
            hng_handset::install(&mut link, &package, expected, &root.join("Backups/Remotes"))?;
        drop(link);
        for _ in 0..20 {
            std::thread::sleep(Duration::from_secs(3));
            match connect(&known, true)
                .and_then(|mut link| hng_handset::verify(&mut link, &package, &approved))
            {
                Ok(()) => {
                    return Ok(Handset {
                        state: State::Installed,
                        model: approved.model,
                        token: approved.token,
                        stock_version: None,
                    })
                }
                Err("changed") => return Err("changed"),
                Err(_) => continue,
            }
        }
        return Err("unconfirmed");
    };
    Ok(Handset {
        state: State::Update,
        model: result.model,
        token: result.token,
        stock_version: None,
    })
}
