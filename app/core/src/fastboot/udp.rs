//! Fastboot over UDP, as U-Boot speaks it (`net/fastboot_udp.c`), and finding devices on the
//! network.
//!
//! Every packet starts with a 4-byte header: an id (query, init, fastboot, error), flags (bit 0:
//! more of the same message follows) and a big-endian sequence number. Each host packet gets one
//! answer with the same number, and the host sends the next only after it: the host sends again
//! when an answer is lost, and the device then sends its last answer again.
//!
//! What U-Boot does on top of the protocol, and this transport follows:
//!
//! - A command packet is only acknowledged (an empty answer): the command runs, and its answer
//!   comes, when the next packet arrives. [`Transport::read`] sends that next packet, empty.
//! - `INFO` messages while a command runs (`getvar:all`, every 30 s during a long download or
//!   flash) go out as extra packets, each with the next sequence number, and the final answer
//!   carries the number after them. The host takes any answer within a window after its own
//!   number, and the number after the last answer is its next.

use std::collections::VecDeque;
use std::io;
use std::net::{Ipv4Addr, SocketAddr, UdpSocket};
use std::time::{Duration, Instant};

use super::{FastbootError, Transport};

/// U-Boot's `CONFIG_UDP_FUNCTION_FASTBOOT_PORT`.
pub const PORT: u16 = 5554;

const ID_ERROR: u8 = 0;
const ID_QUERY: u8 = 1;
const ID_INIT: u8 = 2;
const ID_FASTBOOT: u8 = 3;
const FLAG_CONTINUATION: u8 = 0x01;
const HEADER_LEN: usize = 4;
const VERSION: u16 = 1;
/// The largest packet this host takes; U-Boot sends at most 1024 bytes.
const HOST_MAX_PACKET: u16 = 1024;
/// How long to wait for an answer before sending the packet again.
const RETRY_INTERVAL: Duration = Duration::from_millis(500);
/// How long the query and the init of a connection may take.
const CONNECT_TIMEOUT: Duration = Duration::from_secs(3);
/// How long one piece of download data may take, retries included.
const WRITE_TIMEOUT: Duration = Duration::from_secs(10);
/// How far past the host's number an answer may be (the extra `INFO` packets of one command).
const SEQ_WINDOW: u16 = 256;

/// A fastboot session with one device over UDP.
pub struct Udp {
    socket: UdpSocket,
    peer: SocketAddr,
    seq: u16,
    max_data: usize,
    /// Device messages received and not read yet.
    queue: VecDeque<Vec<u8>>,
}

impl Udp {
    /// Opens a session with the device at `peer` (port [`PORT`]): the query gives the device's
    /// sequence number, the init the protocol version and the packet size.
    pub fn connect(peer: SocketAddr) -> Result<Self, FastbootError> {
        let any: SocketAddr = if peer.is_ipv4() {
            (Ipv4Addr::UNSPECIFIED, 0).into()
        } else {
            (std::net::Ipv6Addr::UNSPECIFIED, 0).into()
        };
        let socket = UdpSocket::bind(any).map_err(os("open a UDP socket"))?;
        socket.connect(peer).map_err(os(&format!("reach {peer}")))?;
        let mut udp = Self {
            socket,
            peer,
            seq: 0,
            max_data: usize::from(HOST_MAX_PACKET) - HEADER_LEN,
            queue: VecDeque::new(),
        };
        let what = format!("a query to {peer}");
        let answer = udp.exchange(ID_QUERY, 0, &[], CONNECT_TIMEOUT, &what)?;
        let [hi, lo] = two_bytes(&answer.last, &what)?;
        udp.seq = u16::from_be_bytes([hi, lo]);

        let mut init = Vec::with_capacity(4);
        init.extend_from_slice(&VERSION.to_be_bytes());
        init.extend_from_slice(&HOST_MAX_PACKET.to_be_bytes());
        let what = format!("the init of a session with {peer}");
        let answer = udp.exchange(ID_INIT, 0, &init, CONNECT_TIMEOUT, &what)?;
        if answer.last.len() < 4 {
            return Err(FastbootError::Protocol(format!(
                "an init answer of {} bytes",
                answer.last.len()
            )));
        }
        let version = u16::from_be_bytes([answer.last[0], answer.last[1]]);
        let packet = u16::from_be_bytes([answer.last[2], answer.last[3]]);
        if version < 1 || usize::from(packet) <= HEADER_LEN {
            return Err(FastbootError::Protocol(format!(
                "UDP protocol version {version}, packets of {packet} bytes"
            )));
        }
        udp.max_data = usize::from(packet.min(HOST_MAX_PACKET)) - HEADER_LEN;
        Ok(udp)
    }

    /// The device's address.
    pub fn peer(&self) -> SocketAddr {
        self.peer
    }

    /// Sends one packet with the current sequence number and waits for its answer, sending it
    /// again every [`RETRY_INTERVAL`] until `limit`. The extra `INFO` packets before the answer
    /// come back too.
    fn exchange(
        &mut self,
        id: u8,
        flags: u8,
        data: &[u8],
        limit: Duration,
        what: &str,
    ) -> Result<Answer, FastbootError> {
        let deadline = Instant::now() + limit;
        let mut info = Vec::new();
        // the number after the last INFO packet: what the final answer will carry when INFO came
        let mut resend_seq = self.seq;
        let mut buf = [0u8; 2048];
        loop {
            let packet = packet(id, flags, resend_seq, data);
            self.socket
                .send(&packet)
                .map_err(os(&format!("send to {}", self.peer)))?;
            let retry_at = (Instant::now() + RETRY_INTERVAL).min(deadline);
            loop {
                let now = Instant::now();
                if now >= retry_at {
                    break;
                }
                self.socket
                    .set_read_timeout(Some(retry_at - now))
                    .map_err(os("wait on the UDP socket"))?;
                let len = match self.socket.recv(&mut buf) {
                    Ok(len) => len,
                    Err(e)
                        if matches!(
                            e.kind(),
                            io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
                        ) =>
                    {
                        break
                    }
                    // an ICMP "port unreachable" from an earlier packet: no fastboot there yet
                    Err(e) if e.kind() == io::ErrorKind::ConnectionRefused => break,
                    Err(e) => return Err(os(&format!("receive from {}", self.peer))(e)),
                };
                if len < HEADER_LEN {
                    continue;
                }
                let reply_seq = u16::from_be_bytes([buf[2], buf[3]]);
                if buf[0] == ID_ERROR {
                    return Err(FastbootError::Protocol(format!(
                        "the device reported an error: {}",
                        String::from_utf8_lossy(&buf[HEADER_LEN..len])
                    )));
                }
                // an old answer sent again, or one to another packet
                if buf[0] != id || reply_seq.wrapping_sub(self.seq) >= SEQ_WINDOW {
                    continue;
                }
                let payload = buf[HEADER_LEN..len].to_vec();
                if id == ID_FASTBOOT && is_info(&payload) {
                    resend_seq = reply_seq.wrapping_add(1);
                    info.push(payload);
                    continue;
                }
                self.seq = reply_seq.wrapping_add(1);
                return Ok(Answer {
                    info,
                    last: payload,
                });
            }
            if Instant::now() >= deadline {
                return Err(FastbootError::NoAnswer {
                    what: what.to_owned(),
                    limit,
                });
            }
        }
    }
}

impl Transport for Udp {
    fn write(&mut self, data: &[u8]) -> Result<(), FastbootError> {
        let pieces = data.chunks(self.max_data.max(1)).collect::<Vec<_>>();
        let last = pieces.len().saturating_sub(1);
        for (i, piece) in pieces.into_iter().enumerate() {
            let flags = if i < last { FLAG_CONTINUATION } else { 0 };
            let answer = self.exchange(ID_FASTBOOT, flags, piece, WRITE_TIMEOUT, "a write")?;
            self.queue.extend(answer.info);
            // a piece is acknowledged with nothing; anything else (a FAIL) is for the next read
            if !answer.last.is_empty() {
                self.queue.push_back(answer.last);
            }
        }
        Ok(())
    }

    fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError> {
        if let Some(message) = self.queue.pop_front() {
            return Ok(message);
        }
        let answer = self.exchange(ID_FASTBOOT, 0, &[], timeout, "an answer")?;
        self.queue.extend(answer.info);
        self.queue.push_back(answer.last);
        Ok(self.queue.pop_front().unwrap_or_default())
    }

    fn max_write(&self) -> usize {
        self.max_data
    }
}

struct Answer {
    info: Vec<Vec<u8>>,
    last: Vec<u8>,
}

fn packet(id: u8, flags: u8, seq: u16, data: &[u8]) -> Vec<u8> {
    let mut packet = Vec::with_capacity(HEADER_LEN + data.len());
    packet.extend_from_slice(&[id, flags]);
    packet.extend_from_slice(&seq.to_be_bytes());
    packet.extend_from_slice(data);
    packet
}

fn is_info(payload: &[u8]) -> bool {
    payload.starts_with(b"INFO") || payload.starts_with(b"TEXT")
}

fn two_bytes(data: &[u8], what: &str) -> Result<[u8; 2], FastbootError> {
    data.get(..2).map(|b| [b[0], b[1]]).ok_or_else(|| {
        FastbootError::Protocol(format!("{what}: an answer of {} bytes", data.len()))
    })
}

fn os(what: &str) -> impl Fn(io::Error) -> FastbootError + '_ {
    move |error| FastbootError::Os(format!("cannot {what}: {error}"))
}

/// The devices in fastboot that answer a query sent to `targets` (a broadcast address such as
/// 255.255.255.255, or single addresses), each once, listening for `wait`.
pub fn discover(targets: &[SocketAddr], wait: Duration) -> Result<Vec<SocketAddr>, FastbootError> {
    let socket = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).map_err(os("open a UDP socket"))?;
    socket
        .set_broadcast(true)
        .map_err(os("send UDP broadcasts"))?;
    let query = packet(ID_QUERY, 0, 0, &[]);
    let deadline = Instant::now() + wait;
    let mut found: Vec<SocketAddr> = Vec::new();
    let mut buf = [0u8; 64];
    let mut next_send = Instant::now();
    loop {
        let now = Instant::now();
        if now >= deadline {
            return Ok(found);
        }
        if now >= next_send {
            for target in targets {
                // a target this computer has no route to is skipped, not an error
                let _ = socket.send_to(&query, target);
            }
            next_send = now + RETRY_INTERVAL;
        }
        socket
            .set_read_timeout(Some(
                next_send
                    .min(deadline)
                    .saturating_duration_since(now)
                    .max(Duration::from_millis(1)),
            ))
            .map_err(os("wait on the UDP socket"))?;
        match socket.recv_from(&mut buf) {
            Ok((len, from)) => {
                if len == HEADER_LEN + 2 && buf[0] == ID_QUERY && !found.contains(&from) {
                    found.push(from);
                }
            }
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::WouldBlock
                        | io::ErrorKind::TimedOut
                        | io::ErrorKind::ConnectionRefused
                        | io::ErrorKind::ConnectionReset
                ) => {}
            Err(e) => return Err(os("receive UDP answers")(e)),
        }
    }
}

/// The broadcast target of [`discover`] for the local network.
pub fn broadcast() -> SocketAddr {
    (Ipv4Addr::BROADCAST, PORT).into()
}

#[cfg(test)]
mod tests {
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::Arc;
    use std::thread;

    use super::super::{Client, COMMAND_TIMEOUT};
    use super::*;

    /// U-Boot's `net/fastboot_udp.c`, enough of it: the sequence numbers, the resend of the last
    /// answer, the command that runs on the next packet, the download and the extra INFO packets
    /// of `getvar:all`. `drop_every` loses every n-th answer.
    struct UBoot {
        socket: UdpSocket,
        sequence_number: u16,
        last_packet: Vec<u8>,
        command: Option<String>,
        download_left: Option<usize>,
        downloaded: Vec<u8>,
        drop_every: usize,
        sent: usize,
        info_every_data: bool,
    }

    impl UBoot {
        fn start(drop_every: usize, info_every_data: bool) -> (SocketAddr, Arc<AtomicUsize>) {
            let socket = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
            let addr = socket.local_addr().unwrap();
            let got = Arc::new(AtomicUsize::new(0));
            let got_in = Arc::clone(&got);
            let mut dev = UBoot {
                socket,
                sequence_number: 1,
                last_packet: Vec::new(),
                command: None,
                download_left: None,
                downloaded: Vec::new(),
                drop_every,
                sent: 0,
                info_every_data,
            };
            thread::spawn(move || dev.serve(got_in));
            (addr, got)
        }

        fn send(&mut self, to: SocketAddr, packet: Vec<u8>, keep: bool) {
            if keep {
                self.last_packet = packet.clone();
            }
            self.sent += 1;
            if self.drop_every != 0 && self.sent.is_multiple_of(self.drop_every) {
                return;
            }
            let _ = self.socket.send_to(&packet, to);
        }

        /// `fastboot_udp_send_response`: an extra packet with the next number.
        fn send_extra(&mut self, to: SocketAddr, text: &str) {
            let p = packet(ID_FASTBOOT, 0, self.sequence_number, text.as_bytes());
            self.sequence_number = self.sequence_number.wrapping_add(1);
            self.send(to, p, true);
        }

        fn serve(&mut self, got: Arc<AtomicUsize>) {
            let mut buf = [0u8; 2048];
            loop {
                let Ok((len, from)) = self.socket.recv_from(&mut buf) else {
                    return;
                };
                if len < HEADER_LEN {
                    continue;
                }
                let (id, seq) = (buf[0], u16::from_be_bytes([buf[2], buf[3]]));
                let data = buf[HEADER_LEN..len].to_vec();
                match id {
                    ID_QUERY => {
                        let p = packet(ID_QUERY, 0, seq, &self.sequence_number.to_be_bytes());
                        self.send(from, p, true);
                    }
                    ID_INIT | ID_FASTBOOT => {
                        if seq == self.sequence_number {
                            let response = if id == ID_INIT {
                                let mut r = VERSION.to_be_bytes().to_vec();
                                r.extend_from_slice(&1024u16.to_be_bytes());
                                r
                            } else {
                                self.fastboot(from, &data, &got)
                            };
                            let p = packet(id, 0, self.sequence_number, &response);
                            self.send(from, p, true);
                            self.sequence_number = self.sequence_number.wrapping_add(1);
                        } else if seq == self.sequence_number.wrapping_sub(1) {
                            let p = self.last_packet.clone();
                            self.send(from, p, false);
                        }
                    }
                    _ => {}
                }
            }
        }

        fn fastboot(&mut self, from: SocketAddr, data: &[u8], got: &AtomicUsize) -> Vec<u8> {
            if let Some(left) = self.download_left {
                if data.is_empty() && left == 0 {
                    self.download_left = None;
                    got.store(self.downloaded.len(), Ordering::SeqCst);
                    return b"OKAY".to_vec();
                }
                if self.info_every_data {
                    self.send_extra(from, "INFOstill here");
                }
                self.downloaded.extend_from_slice(data);
                self.download_left = Some(left.saturating_sub(data.len()));
                return Vec::new();
            }
            let Some(command) = self.command.take() else {
                self.command = Some(String::from_utf8_lossy(data).into_owned());
                return Vec::new();
            };
            if let Some(size) = command.strip_prefix("download:") {
                let size = usize::from_str_radix(size, 16).unwrap();
                self.download_left = Some(size);
                self.downloaded.clear();
                return format!("DATA{size:08x}").into_bytes();
            }
            match command.as_str() {
                "getvar:version-bootloader" => b"OKAYU-Boot 2026.10".to_vec(),
                "getvar:all" => {
                    self.send_extra(from, "INFOversion:0.4");
                    self.send_extra(from, "INFOproduct:harmony");
                    b"OKAY".to_vec()
                }
                _ => b"FAILunknown command".to_vec(),
            }
        }
    }

    #[test]
    fn getvar_over_udp() {
        let (addr, _) = UBoot::start(0, false);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
    }

    #[test]
    fn extra_info_packets_shift_the_sequence() {
        let (addr, _) = UBoot::start(0, false);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        let reply = fb.command("getvar:all", COMMAND_TIMEOUT).unwrap();
        assert_eq!(reply.info, ["version:0.4", "product:harmony"]);
        // the next command uses the number after the final answer
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
    }

    #[test]
    fn fail_comes_back_as_an_error() {
        let (addr, _) = UBoot::start(0, false);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        let error = fb.command("oem nope", COMMAND_TIMEOUT).unwrap_err();
        assert!(matches!(error, FastbootError::Failed { .. }), "{error}");
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
    }

    #[test]
    fn download_of_several_packets() {
        let (addr, got) = UBoot::start(0, false);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        let data: Vec<u8> = (0..5000u32).map(|i| i as u8).collect();
        fb.download(&data, &mut |_, _| {}).unwrap();
        assert_eq!(got.load(Ordering::SeqCst), data.len());
    }

    #[test]
    fn lost_answers_are_sent_again() {
        let (addr, got) = UBoot::start(3, false);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        let data = vec![7u8; 4000];
        fb.download(&data, &mut |_, _| {}).unwrap();
        assert_eq!(got.load(Ordering::SeqCst), data.len());
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
        let reply = fb.command("getvar:all", COMMAND_TIMEOUT).unwrap();
        assert_eq!(reply.message, "");
    }

    #[test]
    fn keepalive_info_during_a_download() {
        let (addr, got) = UBoot::start(0, true);
        let mut fb = Client::new(Udp::connect(addr).unwrap());
        let data = vec![1u8; 3000];
        fb.download(&data, &mut |_, _| {}).unwrap();
        assert_eq!(got.load(Ordering::SeqCst), data.len());
        assert_eq!(fb.getvar("version-bootloader").unwrap(), "U-Boot 2026.10");
    }

    #[test]
    fn nothing_listening_is_no_answer() {
        let silent = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        let error = Udp::connect(silent.local_addr().unwrap()).err().unwrap();
        assert!(matches!(error, FastbootError::NoAnswer { .. }), "{error}");
    }

    #[test]
    fn discover_finds_a_device_once() {
        let (addr, _) = UBoot::start(0, false);
        let found = discover(&[addr, addr], Duration::from_millis(800)).unwrap();
        assert_eq!(found, [addr]);
    }
}
