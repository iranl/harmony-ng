//! A fastboot client for U-Boot-NG, the recovery boot loader of the Hub and the Hub Pro 2400.
//!
//! U-Boot-NG (`build/uboot_ng`) answers fastboot over USB on the Hub (18d1:4ee0) and over UDP on
//! the Pro 2400's Ethernet (port 5554). The protocol is the same on both: the host sends a command
//! of at most 64 bytes, and the device answers with `INFO` and `TEXT` messages and ends with
//! `OKAY`, `FAIL` or, for `download:`, `DATA` followed by the data and an `OKAY`.
//!
//! - [`Client`]: the commands, over any [`Transport`].
//! - [`usb`]: the transport over USB bulk endpoints (nusb on Linux, macOS and Windows).
//! - [`udp`]: the transport over UDP, as U-Boot's `net/fastboot_udp.c` speaks it, and finding
//!   devices on the network with a broadcast query.

pub mod udp;
pub mod usb;

use std::time::Duration;

use serde::Serialize;
use thiserror::Error;

use crate::output::Output;

/// The longest command U-Boot takes (`FASTBOOT_COMMAND_LEN`).
pub const MAX_COMMAND_LEN: usize = 64;

/// How long a quick command (`getvar`, `oem run:` of a setting) may take.
pub const COMMAND_TIMEOUT: Duration = Duration::from_secs(10);

/// How long `flash` may take: U-Boot erases and writes the SPI NOR before it answers, about
/// 30 s for the 3.6 MB root partition.
pub const FLASH_TIMEOUT: Duration = Duration::from_secs(300);

/// A failure while talking to a device in fastboot.
#[derive(Debug, Error)]
pub enum FastbootError {
    /// No device in fastboot was found.
    #[error("{0}")]
    NotFound(String),

    /// A device is there, but this user may not open it.
    #[error("{0}")]
    PermissionDenied(String),

    /// Another program holds the device.
    #[error("{0}")]
    Busy(String),

    /// The device left (cable out, or it restarted).
    #[error("the device in fastboot went away (cable out, or it restarted)")]
    Gone,

    /// The device did not answer in time.
    #[error("the device in fastboot did not answer {what} within {limit:?}")]
    NoAnswer {
        /// What was waited for, such as `getvar:version-bootloader`.
        what: String,
        /// The time limit.
        limit: Duration,
    },

    /// The device answered `FAIL`.
    #[error("the device refused {command}: {message}")]
    Failed {
        /// The command, such as `flash:kernel`.
        command: String,
        /// The device's reason, possibly empty.
        message: String,
    },

    /// The device's answer does not follow the protocol.
    #[error("unexpected answer from the device in fastboot: {0}")]
    Protocol(String),

    /// The request cannot be sent, such as a command over 64 bytes.
    #[error("{0}")]
    BadRequest(String),

    /// The operating system's USB or network layer failed.
    #[error("{0}")]
    Os(String),
}

/// Moves fastboot messages between this computer and the device.
pub trait Transport {
    /// Sends one host message: a command, or a piece of the data of a `download:`.
    fn write(&mut self, data: &[u8]) -> Result<(), FastbootError>;

    /// Returns the device's next message, waiting up to `timeout`.
    fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError>;

    /// The largest piece of download data [`Transport::write`] takes at once.
    fn max_write(&self) -> usize;
}

impl<T: Transport + ?Sized> Transport for Box<T> {
    fn write(&mut self, data: &[u8]) -> Result<(), FastbootError> {
        (**self).write(data)
    }

    fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError> {
        (**self).read(timeout)
    }

    fn max_write(&self) -> usize {
        (**self).max_write()
    }
}

/// Opens a session: over UDP with the device at `address` (a host name or an IP address, with
/// an optional port, [`udp::PORT`] when left out), else with the one device on USB.
pub fn open(address: Option<&str>) -> Result<Client<Box<dyn Transport>>, FastbootError> {
    let Some(address) = address else {
        return Ok(Client::new(Box::new(usb::Usb::open()?)));
    };
    let peer = resolve(address)?;
    Ok(Client::new(Box::new(udp::Udp::connect(peer)?)))
}

/// `address` as a socket address, port [`udp::PORT`] when it names none.
pub fn resolve(address: &str) -> Result<std::net::SocketAddr, FastbootError> {
    use std::net::{IpAddr, SocketAddr, ToSocketAddrs};

    if let Ok(peer) = address.parse::<SocketAddr>() {
        return Ok(peer);
    }
    let bare = address.trim_start_matches('[').trim_end_matches(']');
    if let Ok(ip) = bare.parse::<IpAddr>() {
        return Ok(SocketAddr::new(ip, udp::PORT));
    }
    let with_port = if address.contains(':') {
        address.to_owned()
    } else {
        format!("{address}:{}", udp::PORT)
    };
    // U-Boot-NG speaks IPv4: prefer it when the name has both
    let found: Vec<SocketAddr> = with_port
        .to_socket_addrs()
        .map(Iterator::collect)
        .unwrap_or_default();
    found
        .iter()
        .find(|peer| peer.is_ipv4())
        .or(found.first())
        .copied()
        .ok_or_else(|| FastbootError::BadRequest(format!("cannot find the address of {address}")))
}

/// The end of a successful command.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Reply {
    /// The text after `OKAY` (the value of a `getvar`).
    pub message: String,
    /// The `INFO` and `TEXT` messages before it, in order.
    pub info: Vec<String>,
}

/// The result of one fastboot command of the `hng` tool.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Outcome {
    /// The command, such as `getvar:version-bootloader` or `flash:kernel`.
    pub command: String,
    /// The text after `OKAY`.
    pub message: String,
    /// The `INFO` and `TEXT` messages before it.
    pub info: Vec<String>,
    /// The bytes sent, for a download.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub bytes: Option<u64>,
    /// How long the command took, in seconds.
    pub seconds: f64,
}

impl Outcome {
    /// The outcome of `command` that ended with `reply`, `started` when it began.
    pub fn new(
        command: impl Into<String>,
        reply: Reply,
        bytes: Option<u64>,
        started: std::time::Instant,
    ) -> Self {
        Self {
            command: command.into(),
            message: reply.message,
            info: reply.info,
            bytes,
            seconds: started.elapsed().as_secs_f64(),
        }
    }
}

impl Output for Outcome {
    fn render_text(&self) -> String {
        let mut lines: Vec<String> = self.info.iter().map(|i| format!("({i})")).collect();
        let mut done = format!("OKAY {}", self.message).trim_end().to_owned();
        if let Some(bytes) = self.bytes {
            let rate = bytes as f64 / self.seconds.max(0.001) / 1024.0;
            done.push_str(&format!(
                " ({bytes} bytes in {:.1} s, {rate:.0} KB/s)",
                self.seconds
            ));
        }
        lines.push(done);
        lines.join("\n")
    }
}

/// A device in fastboot.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Device {
    /// `usb` or `udp`.
    pub transport: &'static str,
    /// Its USB location, or its address and port.
    pub address: String,
}

/// The devices in fastboot, on USB and on the local network.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Devices {
    /// Every device found.
    pub devices: Vec<Device>,
}

impl Output for Devices {
    fn render_text(&self) -> String {
        if self.devices.is_empty() {
            return "No device in fastboot found on USB or on the local network.".into();
        }
        self.devices
            .iter()
            .map(|d| format!("{}\t{}", d.transport, d.address))
            .collect::<Vec<_>>()
            .join("\n")
    }
}

/// The devices in fastboot on USB, and those that answer a broadcast query on the local network
/// within `wait`.
pub fn devices(wait: Duration) -> Result<Devices, FastbootError> {
    let mut devices: Vec<Device> = usb::list()?
        .into_iter()
        .map(|found| Device {
            transport: "usb",
            address: found.location,
        })
        .collect();
    devices.extend(
        udp::discover(&[udp::broadcast()], wait)?
            .into_iter()
            .map(|peer| Device {
                transport: "udp",
                address: peer.to_string(),
            }),
    );
    Ok(Devices { devices })
}

/// What a device message says.
#[derive(Debug, PartialEq, Eq)]
enum Message {
    Okay(String),
    Fail(String),
    Data(u32),
    Info(String),
}

fn parse(raw: &[u8]) -> Result<Message, FastbootError> {
    if raw.len() < 4 {
        return Err(FastbootError::Protocol(format!(
            "a message of {} bytes",
            raw.len()
        )));
    }
    let text = String::from_utf8_lossy(&raw[4..])
        .trim_end_matches('\0')
        .to_owned();
    match &raw[..4] {
        b"OKAY" => Ok(Message::Okay(text)),
        b"FAIL" => Ok(Message::Fail(text)),
        b"INFO" | b"TEXT" => Ok(Message::Info(text)),
        b"DATA" => u32::from_str_radix(text.trim(), 16)
            .map(Message::Data)
            .map_err(|_| FastbootError::Protocol(format!("DATA{text}"))),
        _ => Err(FastbootError::Protocol(format!(
            "{:?}",
            String::from_utf8_lossy(raw)
        ))),
    }
}

/// Speaks fastboot over a [`Transport`].
pub struct Client<T: Transport> {
    transport: T,
}

impl<T: Transport> Client<T> {
    /// A client over `transport`.
    pub fn new(transport: T) -> Self {
        Self { transport }
    }

    /// The transport, to drop or reuse it.
    pub fn into_inner(self) -> T {
        self.transport
    }

    /// Sends `command` and waits up to `timeout` for its `OKAY`.
    pub fn command(&mut self, command: &str, timeout: Duration) -> Result<Reply, FastbootError> {
        self.send(command)?;
        match self.answer(command, timeout)? {
            (Message::Okay(message), info) => Ok(Reply { message, info }),
            (other, _) => Err(FastbootError::Protocol(format!(
                "{other:?} in answer to {command}"
            ))),
        }
    }

    /// The value of a fastboot variable, such as `version-bootloader`.
    pub fn getvar(&mut self, name: &str) -> Result<String, FastbootError> {
        Ok(self
            .command(&format!("getvar:{name}"), COMMAND_TIMEOUT)?
            .message)
    }

    /// Runs a U-Boot command line through `oem run:` (U-Boot-NG has `FASTBOOT_OEM_RUN`). Its
    /// output goes to the serial console only: the answer says whether it succeeded.
    pub fn oem_run(&mut self, command: &str, timeout: Duration) -> Result<Reply, FastbootError> {
        self.command(&format!("oem run:{command}"), timeout)
    }

    /// Sends `data` into the device's download buffer (`download:`, the host side of
    /// `fastboot stage`). `progress` gets the bytes sent so far and the total.
    pub fn download(
        &mut self,
        data: &[u8],
        progress: &mut dyn FnMut(u64, u64),
    ) -> Result<(), FastbootError> {
        let size = u32::try_from(data.len())
            .map_err(|_| FastbootError::BadRequest("an image over 4 GB".into()))?;
        let command = format!("download:{size:08x}");
        self.send(&command)?;
        match self.answer(&command, COMMAND_TIMEOUT)? {
            (Message::Data(accepted), _) if accepted == size => {}
            (Message::Data(accepted), _) => {
                return Err(FastbootError::Protocol(format!(
                    "DATA{accepted:08x} in answer to {command}"
                )))
            }
            (other, _) => {
                return Err(FastbootError::Protocol(format!(
                    "{other:?} in answer to {command}"
                )))
            }
        }
        let total = data.len() as u64;
        let mut sent = 0u64;
        progress(0, total);
        for piece in data.chunks(self.transport.max_write().max(1)) {
            self.transport.write(piece)?;
            sent += piece.len() as u64;
            progress(sent, total);
        }
        match self.answer(&command, COMMAND_TIMEOUT)? {
            (Message::Okay(_), _) => Ok(()),
            (other, _) => Err(FastbootError::Protocol(format!(
                "{other:?} after the data of {command}"
            ))),
        }
    }

    /// Writes `data` to a partition U-Boot-NG names (`kernel`, `root`): a download, then
    /// `flash:`.
    pub fn flash(
        &mut self,
        partition: &str,
        data: &[u8],
        progress: &mut dyn FnMut(u64, u64),
    ) -> Result<Reply, FastbootError> {
        self.download(data, progress)?;
        self.command(&format!("flash:{partition}"), FLASH_TIMEOUT)
    }

    /// Restarts the device.
    pub fn reboot(&mut self) -> Result<(), FastbootError> {
        self.command("reboot", COMMAND_TIMEOUT).map(|_| ())
    }

    /// Restarts the device into fastboot again.
    pub fn reboot_bootloader(&mut self) -> Result<(), FastbootError> {
        self.command("reboot-bootloader", COMMAND_TIMEOUT)
            .map(|_| ())
    }

    /// Leaves fastboot and boots Linux from the flash.
    pub fn continue_boot(&mut self) -> Result<(), FastbootError> {
        self.command("continue", COMMAND_TIMEOUT).map(|_| ())
    }

    fn send(&mut self, command: &str) -> Result<(), FastbootError> {
        if command.len() > MAX_COMMAND_LEN {
            return Err(FastbootError::BadRequest(format!(
                "the fastboot command is {} bytes, U-Boot takes at most {MAX_COMMAND_LEN}",
                command.len()
            )));
        }
        self.transport.write(command.as_bytes())
    }

    /// The final message of `command` (`OKAY` or `DATA`), with the `INFO` before it; a `FAIL`
    /// is an error.
    fn answer(
        &mut self,
        command: &str,
        timeout: Duration,
    ) -> Result<(Message, Vec<String>), FastbootError> {
        let mut info = Vec::new();
        loop {
            let raw = match self.transport.read(timeout) {
                Err(FastbootError::NoAnswer { limit, .. }) => {
                    return Err(FastbootError::NoAnswer {
                        what: command.to_owned(),
                        limit,
                    })
                }
                other => other?,
            };
            match parse(&raw)? {
                Message::Info(text) => info.push(text),
                Message::Fail(message) => {
                    return Err(FastbootError::Failed {
                        command: command.to_owned(),
                        message,
                    })
                }
                done => return Ok((done, info)),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::VecDeque;

    use super::*;

    /// A device that answers from a script and records what it got.
    #[derive(Default)]
    struct Scripted {
        answers: VecDeque<&'static [u8]>,
        written: Vec<Vec<u8>>,
    }

    impl Transport for Scripted {
        fn write(&mut self, data: &[u8]) -> Result<(), FastbootError> {
            self.written.push(data.to_vec());
            Ok(())
        }

        fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError> {
            self.answers
                .pop_front()
                .map(<[u8]>::to_vec)
                .ok_or(FastbootError::NoAnswer {
                    what: String::new(),
                    limit: timeout,
                })
        }

        fn max_write(&self) -> usize {
            4
        }
    }

    fn client(answers: &[&'static [u8]]) -> Client<Scripted> {
        Client::new(Scripted {
            answers: answers.iter().copied().collect(),
            written: Vec::new(),
        })
    }

    #[test]
    fn getvar_returns_the_value_after_okay() {
        let mut fb = client(&[b"OKAYU-Boot 2026.10"]);
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
        assert_eq!(
            fb.into_inner().written,
            [b"getvar:version-bootloader".to_vec()]
        );
    }

    #[test]
    fn info_before_okay_is_kept_in_order() {
        let mut fb = client(&[b"INFOone", b"TEXTtwo", b"OKAY"]);
        let reply = fb.oem_run("true", COMMAND_TIMEOUT).unwrap();
        assert_eq!(reply.info, ["one", "two"]);
        assert_eq!(reply.message, "");
    }

    #[test]
    fn fail_is_an_error_with_the_reason() {
        let mut fb = client(&[b"FAILunknown partition"]);
        let error = fb.command("flash:nope", COMMAND_TIMEOUT).unwrap_err();
        assert!(matches!(
            error,
            FastbootError::Failed { ref command, ref message }
                if command == "flash:nope" && message == "unknown partition"
        ));
    }

    #[test]
    fn download_sends_the_data_in_pieces_after_data() {
        let mut fb = client(&[b"DATA0000000a", b"OKAY"]);
        let mut seen = Vec::new();
        fb.download(b"0123456789", &mut |done, total| seen.push((done, total)))
            .unwrap();
        let written = fb.into_inner().written;
        assert_eq!(written[0], b"download:0000000a");
        assert_eq!(&written[1..], [&b"0123"[..], b"4567", b"89"]);
        assert_eq!(seen, [(0, 10), (4, 10), (8, 10), (10, 10)]);
    }

    #[test]
    fn download_refuses_a_different_size() {
        let mut fb = client(&[b"DATA00000004"]);
        let error = fb.download(b"0123456789", &mut |_, _| {}).unwrap_err();
        assert!(matches!(error, FastbootError::Protocol(_)), "{error}");
    }

    #[test]
    fn flash_downloads_then_flashes() {
        let mut fb = client(&[b"DATA00000002", b"OKAY", b"INFOerasing", b"OKAY"]);
        let reply = fb.flash("kernel", b"ab", &mut |_, _| {}).unwrap();
        assert_eq!(reply.info, ["erasing"]);
        let written = fb.into_inner().written;
        assert_eq!(written.last().unwrap(), b"flash:kernel");
    }

    #[test]
    fn no_answer_names_the_command() {
        let mut fb = client(&[]);
        let error = fb.getvar("product").unwrap_err();
        assert!(
            matches!(error, FastbootError::NoAnswer { ref what, .. } if what == "getvar:product"),
            "{error}"
        );
    }

    #[test]
    fn a_command_over_64_bytes_is_not_sent() {
        let mut fb = client(&[]);
        let long = "x".repeat(60);
        let error = fb.oem_run(&long, COMMAND_TIMEOUT).unwrap_err();
        assert!(matches!(error, FastbootError::BadRequest(_)));
        assert!(fb.into_inner().written.is_empty());
    }

    #[test]
    fn addresses_get_the_fastboot_port() {
        assert_eq!(resolve("192.0.2.7").unwrap().to_string(), "192.0.2.7:5554");
        assert_eq!(
            resolve("192.0.2.7:6000").unwrap().to_string(),
            "192.0.2.7:6000"
        );
        assert_eq!(
            resolve("[2001:db8::1]").unwrap().to_string(),
            "[2001:db8::1]:5554"
        );
        assert_eq!(resolve("localhost").unwrap().port(), 5554);
    }

    #[test]
    fn garbage_is_a_protocol_error() {
        assert!(matches!(parse(b"OK"), Err(FastbootError::Protocol(_))));
        assert!(matches!(parse(b"WHAT"), Err(FastbootError::Protocol(_))));
        assert!(matches!(parse(b"DATAzz"), Err(FastbootError::Protocol(_))));
        assert_eq!(parse(b"OKAY\0\0").unwrap(), Message::Okay(String::new()));
    }
}
