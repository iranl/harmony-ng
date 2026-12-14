//! The Hub's live events: its WebSocket (`ws://<hub>:8089/ws`, `docs/API.md` 10), read-only.
//!
//! A small client of RFC 6455 on a plain TCP stream, enough for the Hub on the LAN: the upgrade,
//! the Hub's text frames (put together when split), a pong for each ping (the Hub closes a client
//! that answers nothing within 10 s of its ping) and the close. No TLS, no extensions. The
//! bearer goes in a request header to keep it out of URLs (any role may listen).

use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use base64::Engine;

use crate::net::{self, Host, NetError};

/// The largest message kept: the snapshot is a few KB, a status object less.
const MAX_MESSAGE: usize = 1024 * 1024;

/// An open WebSocket to a Hub.
pub struct Live {
    stream: TcpStream,
    addr: SocketAddr,
    /// Bytes read and not yet a whole frame.
    buffer: Vec<u8>,
    /// A text message whose first frames came.
    partial: Option<Vec<u8>>,
}

impl std::fmt::Debug for Live {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Live").field("addr", &self.addr).finish()
    }
}

fn authorization(token: Option<&str>) -> Option<String> {
    match token {
        Some(t) if !t.is_empty() && t.bytes().all(|b| b.is_ascii_graphic()) => {
            Some(format!("Authorization: Bearer {t}\r\n"))
        }
        Some(_) => None,
        None => Some(String::new()),
    }
}

/// Sixteen bytes for the handshake's key and the frames' masks. They need not be secret: the
/// mask only keeps proxies from mistaking frames for requests.
fn noise(salt: u64) -> [u8; 16] {
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos() as u64)
        .unwrap_or(0);
    let mut x = nanos ^ salt.rotate_left(17) ^ 0x9E37_79B9_7F4A_7C15;
    let mut out = [0u8; 16];
    for chunk in out.chunks_mut(8) {
        // xorshift64*
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        chunk.copy_from_slice(&x.wrapping_mul(0x2545_F491_4F6C_DD1D).to_le_bytes());
    }
    out
}

impl Live {
    /// Opens the Hub's WebSocket on `port` (8089), with `token` when its sign-in is on.
    pub fn connect(host: &Host, port: u16, token: Option<&str>) -> Result<Self, NetError> {
        let timeout = Duration::from_secs(5);
        let (mut stream, addr) = net::connect(host, port, timeout)?;
        let io = |e: std::io::Error| NetError::Io {
            addr,
            detail: e.to_string(),
        };
        stream.set_read_timeout(Some(timeout)).map_err(io)?;
        stream.set_write_timeout(Some(timeout)).map_err(io)?;
        let key = base64::engine::general_purpose::STANDARD.encode(noise(port.into()));
        let authorization = authorization(token).ok_or(NetError::BadResponse {
            addr,
            detail: "invalid authentication header",
        })?;
        let request = format!(
            "GET /ws HTTP/1.1\r\n{authorization}Host: {}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\
             Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n",
            host.as_str()
        );
        stream.write_all(request.as_bytes()).map_err(io)?;
        // the answer's headers; frames may follow in the same read
        let mut buffer = Vec::new();
        let end = loop {
            let mut chunk = [0u8; 2048];
            let n = stream.read(&mut chunk).map_err(io)?;
            if n == 0 {
                return Err(NetError::BadResponse {
                    addr,
                    detail: "the connection closed during the WebSocket upgrade",
                });
            }
            buffer.extend_from_slice(&chunk[..n]);
            if let Some(i) = buffer.windows(4).position(|w| w == b"\r\n\r\n") {
                break i + 4;
            }
            if buffer.len() > 16 * 1024 {
                return Err(NetError::BadResponse {
                    addr,
                    detail: "the WebSocket upgrade's answer is too long",
                });
            }
        };
        let head = String::from_utf8_lossy(&buffer[..end]).to_string();
        let status = head.split_whitespace().nth(1).unwrap_or("");
        match status {
            "101" => {}
            "401" | "403" => {
                return Err(NetError::BadResponse {
                    addr,
                    detail: "the Hub refused the WebSocket: sign in first",
                })
            }
            _ => {
                return Err(NetError::BadResponse {
                    addr,
                    detail: "the Hub did not upgrade to a WebSocket",
                })
            }
        }
        buffer.drain(..end);
        Ok(Self {
            stream,
            addr,
            buffer,
            partial: None,
        })
    }

    fn io(&self, e: std::io::Error) -> NetError {
        NetError::Io {
            addr: self.addr,
            detail: e.to_string(),
        }
    }

    /// The next text message, waiting at most `wait`: `None` when none came in that time.
    /// Pings are answered on the way. A close from the Hub is an error.
    pub fn next(&mut self, wait: Duration) -> Result<Option<String>, NetError> {
        let deadline = std::time::Instant::now() + wait;
        loop {
            while let Some(frame) =
                take_frame(&mut self.buffer).map_err(|detail| NetError::BadResponse {
                    addr: self.addr,
                    detail,
                })?
            {
                if let Some(text) = self.handle(frame)? {
                    return Ok(Some(text));
                }
            }
            let left = deadline.saturating_duration_since(std::time::Instant::now());
            if left.is_zero() {
                return Ok(None);
            }
            self.stream
                .set_read_timeout(Some(left.max(Duration::from_millis(1))))
                .map_err(|e| self.io(e))?;
            let mut chunk = [0u8; 8192];
            match self.stream.read(&mut chunk) {
                Ok(0) => {
                    return Err(NetError::BadResponse {
                        addr: self.addr,
                        detail: "the Hub closed the WebSocket",
                    })
                }
                Ok(n) => self.buffer.extend_from_slice(&chunk[..n]),
                Err(e)
                    if matches!(
                        e.kind(),
                        std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                    ) =>
                {
                    return Ok(None)
                }
                Err(e) => return Err(self.io(e)),
            }
        }
    }

    fn handle(&mut self, frame: Frame) -> Result<Option<String>, NetError> {
        match frame.opcode {
            0x1 | 0x0 => {
                let mut message = if frame.opcode == 0x1 {
                    Vec::new()
                } else {
                    match self.partial.take() {
                        Some(m) => m,
                        None => return Ok(None), // a continuation of nothing
                    }
                };
                message.extend_from_slice(&frame.payload);
                if message.len() > MAX_MESSAGE {
                    return Err(NetError::BadResponse {
                        addr: self.addr,
                        detail: "a WebSocket message is too long",
                    });
                }
                if frame.fin {
                    Ok(Some(String::from_utf8_lossy(&message).into_owned()))
                } else {
                    self.partial = Some(message);
                    Ok(None)
                }
            }
            0x8 => {
                let _ = self.send(0x8, &frame.payload);
                Err(NetError::BadResponse {
                    addr: self.addr,
                    detail: "the Hub closed the WebSocket",
                })
            }
            0x9 => {
                self.send(0xA, &frame.payload)?;
                Ok(None)
            }
            _ => Ok(None), // pong, binary: nothing for us
        }
    }

    /// Sends one frame, masked as a client must.
    fn send(&mut self, opcode: u8, payload: &[u8]) -> Result<(), NetError> {
        let mask = noise(payload.len() as u64);
        let mut frame = vec![0x80 | opcode];
        let len = payload.len();
        if len < 126 {
            frame.push(0x80 | len as u8);
        } else {
            frame.push(0x80 | 126);
            frame.extend_from_slice(&(len as u16).to_be_bytes());
        }
        frame.extend_from_slice(&mask[..4]);
        frame.extend(payload.iter().enumerate().map(|(i, b)| b ^ mask[i % 4]));
        self.stream.write_all(&frame).map_err(|e| self.io(e))
    }

    /// Closes the WebSocket politely.
    pub fn close(mut self) {
        let _ = self.send(0x8, &1000u16.to_be_bytes());
    }
}

#[derive(Debug)]
struct Frame {
    fin: bool,
    opcode: u8,
    payload: Vec<u8>,
}

/// One whole frame from the front of `buffer`, or `None` when it is not all there yet.
fn take_frame(buffer: &mut Vec<u8>) -> Result<Option<Frame>, &'static str> {
    if buffer.len() < 2 {
        return Ok(None);
    }
    let fin = buffer[0] & 0x80 != 0;
    let opcode = buffer[0] & 0x0F;
    let masked = buffer[1] & 0x80 != 0;
    let (len, mut at) = match buffer[1] & 0x7F {
        126 => {
            if buffer.len() < 4 {
                return Ok(None);
            }
            (u16::from_be_bytes([buffer[2], buffer[3]]) as usize, 4)
        }
        127 => {
            if buffer.len() < 10 {
                return Ok(None);
            }
            let mut b = [0u8; 8];
            b.copy_from_slice(&buffer[2..10]);
            let len = u64::from_be_bytes(b);
            if len > MAX_MESSAGE as u64 {
                return Err("a WebSocket frame is too long");
            }
            (len as usize, 10)
        }
        n => (n as usize, 2),
    };
    let mask = if masked {
        if buffer.len() < at + 4 {
            return Ok(None);
        }
        let m = [buffer[at], buffer[at + 1], buffer[at + 2], buffer[at + 3]];
        at += 4;
        Some(m)
    } else {
        None
    };
    if buffer.len() < at + len {
        return Ok(None);
    }
    let mut payload: Vec<u8> = buffer[at..at + len].to_vec();
    if let Some(m) = mask {
        for (i, b) in payload.iter_mut().enumerate() {
            *b ^= m[i % 4];
        }
    }
    buffer.drain(..at + len);
    Ok(Some(Frame {
        fin,
        opcode,
        payload,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    fn server_frame(fin: bool, opcode: u8, payload: &[u8]) -> Vec<u8> {
        let mut f = vec![if fin { 0x80 } else { 0 } | opcode];
        if payload.len() < 126 {
            f.push(payload.len() as u8);
        } else {
            f.push(126);
            f.extend_from_slice(&(payload.len() as u16).to_be_bytes());
        }
        f.extend_from_slice(payload);
        f
    }

    #[test]
    fn frames_are_taken_whole_and_unmasked() {
        let mut buf = server_frame(true, 1, b"hello");
        buf.truncate(4);
        assert!(
            take_frame(&mut buf).unwrap().is_none(),
            "half a frame waits"
        );
        let mut buf = server_frame(true, 1, &[b'x'; 300]);
        let f = take_frame(&mut buf).unwrap().unwrap();
        assert_eq!(f.payload.len(), 300);
        assert!(buf.is_empty());
        // a masked frame, as a client sends
        let mut masked = vec![0x81, 0x80 | 2, 1, 2, 3, 4, b'o' ^ 1, b'k' ^ 2];
        assert_eq!(take_frame(&mut masked).unwrap().unwrap().payload, b"ok");
    }

    #[test]
    fn token_stays_out_of_the_url_and_cannot_add_headers() {
        assert!(authorization(Some("invalid\r\nheader")).is_none());
        assert!(authorization(None).unwrap().is_empty());
    }

    #[test]
    fn a_live_link_reads_messages_and_answers_pings() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            let mut head = Vec::new();
            let mut b = [0u8; 1];
            while !head.ends_with(b"\r\n\r\n") {
                s.read_exact(&mut b).unwrap();
                head.push(b[0]);
            }
            let request = String::from_utf8(head).unwrap();
            let mut out = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n".to_vec();
            out.extend(server_frame(true, 1, br#"{"type":"snapshot"}"#));
            out.extend(server_frame(true, 9, b"p"));
            out.extend(server_frame(false, 1, br#"{"type":"#));
            out.extend(server_frame(true, 0, br#""button"}"#));
            s.write_all(&out).unwrap();
            // the pong: masked, the ping's payload
            let mut pong = [0u8; 7];
            s.read_exact(&mut pong).unwrap();
            s.write_all(&server_frame(true, 8, &1000u16.to_be_bytes()))
                .unwrap();
            (request, pong)
        });
        let host = Host::parse("127.0.0.1").unwrap();
        let mut live = Live::connect(&host, port, Some("hht_1")).unwrap();
        let wait = Duration::from_secs(2);
        assert_eq!(
            live.next(wait).unwrap().as_deref(),
            Some(r#"{"type":"snapshot"}"#)
        );
        assert_eq!(
            live.next(wait).unwrap().as_deref(),
            Some(r#"{"type":"button"}"#)
        );
        assert!(live.next(wait).is_err(), "the Hub's close ends it");
        let (request, pong) = server.join().unwrap();
        assert!(request.starts_with("GET /ws HTTP/1.1\r\n"));
        assert!(request.contains("Authorization: Bearer hht_1\r\n"));
        assert!(request.contains("Upgrade: websocket\r\n"));
        assert_eq!(pong[0], 0x8A, "a final pong");
        assert_eq!(pong[1], 0x80 | 1, "masked, one byte");
        assert_eq!(pong[6] ^ pong[2], b'p');
    }

    #[test]
    fn a_quiet_hub_gives_none() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            let mut b = [0u8; 512];
            let _ = s.read(&mut b);
            s.write_all(b"HTTP/1.1 101 OK\r\n\r\n").unwrap();
            std::thread::sleep(Duration::from_millis(300));
        });
        let host = Host::parse("127.0.0.1").unwrap();
        let mut live = Live::connect(&host, port, None).unwrap();
        assert_eq!(live.next(Duration::from_millis(50)).unwrap(), None);
        server.join().unwrap();
    }
}
