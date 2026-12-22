//! A small HTTP/1.1 client for the Hub on the local network.
//!
//! Plain HTTP to the Hub only (`hub_daemon` on port 8089): no TLS, no
//! redirects, no cookies. Every API answer of the Hub closes the connection
//! (`docs/API.md`, time limits), so a request is one connection: send, read to
//! the end, parse. Downloads from the internet (M3) need TLS and will use a
//! full client; this one keeps the local status free of dependencies. A request
//! may carry a JSON body and a Bearer token (`docs/API.md` 11.2), for the routes
//! that need a login, such as the plugin installs (`hub::plugins`).

use std::io::{Read, Write};
use std::net::{IpAddr, Shutdown, SocketAddr, TcpStream, ToSocketAddrs};
use std::time::Duration;

/// The Hub's REST API port.
pub const API_PORT: u16 = 8089;

/// The Logitech protocol port: the stock firmware answers on it, and
/// Harmony-NG with its compatibility layer on.
pub const COMPAT_PORT: u16 = 8088;

/// The largest answer read; the routes used here answer a few hundred bytes.
const MAX_RESPONSE: usize = 256 * 1024;

/// Why a request failed.
#[derive(Debug, thiserror::Error)]
pub enum NetError {
    /// The address is neither an IP address nor a host name.
    #[error("'{0}' is not an IP address or a host name")]
    BadAddress(String),
    /// The HTTP request path, method or header value is malformed.
    #[error("invalid HTTP request: {0}")]
    BadRequest(&'static str),
    /// The name does not resolve.
    #[error("cannot find {host}: {detail}")]
    Resolve {
        /// The name asked for.
        host: String,
        /// The resolver's words.
        detail: String,
    },
    /// Nothing listens, or the address does not answer in time.
    #[error("nothing answers at {addr}: {detail}")]
    Unreachable {
        /// Where.
        addr: SocketAddr,
        /// The system's words.
        detail: String,
    },
    /// The connection broke or timed out during the exchange.
    #[error("the connection to {addr} failed: {detail}")]
    Io {
        /// Where.
        addr: SocketAddr,
        /// The system's words.
        detail: String,
    },
    /// An HTTP server answers, but not a Harmony-NG Hub.
    #[error("{host} answers on port {port}, but not as a Harmony-NG Hub")]
    NotAHub {
        /// The host asked.
        host: String,
        /// The port.
        port: u16,
    },
    /// The answer is not HTTP as expected.
    #[error("{addr} did not answer as an HTTP server: {detail}")]
    BadResponse {
        /// Where.
        addr: SocketAddr,
        /// What was wrong.
        detail: &'static str,
    },
}

/// A host: an IP address or a host name such as `harmony-hub.local`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Host(String);

impl Host {
    /// Checks an address given by the user. A port is not part of it: the
    /// Hub's ports are fixed.
    pub fn parse(text: &str) -> Result<Self, NetError> {
        let text = text.trim();
        let bare = text
            .strip_prefix('[')
            .and_then(|t| t.strip_suffix(']'))
            .unwrap_or(text);
        if bare.parse::<IpAddr>().is_ok() {
            return Ok(Self(bare.to_owned()));
        }
        let name_ok = !bare.is_empty()
            && bare.len() <= 253
            && bare.split('.').all(|label| {
                !label.is_empty()
                    && label.len() <= 63
                    && !label.starts_with('-')
                    && !label.ends_with('-')
                    && label.chars().all(|c| c.is_ascii_alphanumeric() || c == '-')
            });
        if name_ok {
            Ok(Self(bare.to_owned()))
        } else {
            Err(NetError::BadAddress(text.to_owned()))
        }
    }

    /// The host as given.
    pub fn as_str(&self) -> &str {
        &self.0
    }

    /// The host as it goes in a URL or a `Host` header: IPv6 in brackets.
    pub fn for_url(&self) -> String {
        if self.0.contains(':') {
            format!("[{}]", self.0)
        } else {
            self.0.clone()
        }
    }

    fn resolve(&self, port: u16) -> Result<Vec<SocketAddr>, NetError> {
        let found = (self.0.as_str(), port)
            .to_socket_addrs()
            .map_err(|error| NetError::Resolve {
                host: self.0.clone(),
                detail: error.to_string(),
            })?
            .collect::<Vec<_>>();
        if found.is_empty() {
            return Err(NetError::Resolve {
                host: self.0.clone(),
                detail: "no address".to_owned(),
            });
        }
        Ok(found)
    }
}

/// An HTTP answer.
#[derive(Clone, PartialEq, Eq)]
pub struct Response {
    /// The status code, such as 200.
    pub status: u16,
    /// The body, after any chunked encoding.
    pub body: Vec<u8>,
}

/// Opens a connection to the first address of `host` that answers.
pub(crate) fn connect(
    host: &Host,
    port: u16,
    timeout: Duration,
) -> Result<(TcpStream, SocketAddr), NetError> {
    let mut last = None;
    for addr in host.resolve(port)? {
        match TcpStream::connect_timeout(&addr, timeout) {
            Ok(stream) => return Ok((stream, addr)),
            Err(error) => {
                last = Some(NetError::Unreachable {
                    addr,
                    detail: error.to_string(),
                })
            }
        }
    }
    Err(last.expect("resolve returns at least one address"))
}

/// True when something accepts a connection on that port.
pub fn port_open(host: &Host, port: u16, timeout: Duration) -> Result<bool, NetError> {
    match connect(host, port, timeout) {
        Ok((stream, _)) => {
            let _ = stream.shutdown(Shutdown::Both);
            Ok(true)
        }
        Err(NetError::Unreachable { .. }) => Ok(false),
        Err(other) => Err(other),
    }
}

/// `GET path` on `host:port`, with `timeout` for the connection and for each
/// read and write.
pub fn get(host: &Host, port: u16, path: &str, timeout: Duration) -> Result<Response, NetError> {
    request(host, port, &Request::get(path), timeout)
}

/// A request beyond a plain `GET`.
#[derive(Clone, Copy)]
pub struct Request<'a> {
    /// `GET`, `POST`, ...
    pub method: &'a str,
    pub path: &'a str,
    /// Sent as `Authorization: Bearer <token>`.
    pub token: Option<&'a str>,
    /// Sent as `application/json`.
    pub json: Option<&'a str>,
}

impl std::fmt::Debug for Response {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Response")
            .field("status", &self.status)
            .field("length", &self.body.len())
            .finish()
    }
}
impl std::fmt::Debug for Request<'_> {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Request")
            .field("method", &self.method)
            .field("authenticated", &self.token.is_some())
            .finish_non_exhaustive()
    }
}

impl<'a> Request<'a> {
    /// A `GET` with no token.
    pub fn get(path: &'a str) -> Self {
        Self {
            method: "GET",
            path,
            token: None,
            json: None,
        }
    }

    /// A `POST` of a JSON body.
    pub fn post(path: &'a str, json: &'a str) -> Self {
        Self {
            method: "POST",
            path,
            token: None,
            json: Some(json),
        }
    }

    /// The same, with a Bearer token.
    pub fn with_token(self, token: Option<&'a str>) -> Self {
        Self { token, ..self }
    }
}

/// Sends `request` to `host:port`, with `timeout` for the connection and for
/// each read and write, and reads the whole answer.
pub fn request(
    host: &Host,
    port: u16,
    request: &Request<'_>,
    timeout: Duration,
) -> Result<Response, NetError> {
    request_with_origin(host, port, request, timeout, None)
}

pub(crate) fn request_with_origin(
    host: &Host,
    port: u16,
    request: &Request<'_>,
    timeout: Duration,
    origin: Option<&str>,
) -> Result<Response, NetError> {
    validate_request(request, origin)?;

    let (mut stream, addr) = connect(host, port, timeout)?;
    let io = |error: std::io::Error| NetError::Io {
        addr,
        detail: error.to_string(),
    };
    stream.set_read_timeout(Some(timeout)).map_err(io)?;
    stream.set_write_timeout(Some(timeout)).map_err(io)?;

    let host_header = if port == 80 {
        host.for_url()
    } else {
        format!("{}:{port}", host.for_url())
    };
    let mut head = format!(
        "{} {} HTTP/1.1\r\nHost: {host_header}\r\nUser-Agent: hng/{}\r\n\
         Accept: application/json\r\nConnection: close\r\n",
        request.method,
        request.path,
        env!("CARGO_PKG_VERSION")
    );
    if let Some(origin) = origin {
        head.push_str(&format!("Origin: {origin}\r\n"));
    }
    if let Some(token) = request.token {
        head.push_str(&format!("Authorization: Bearer {token}\r\n"));
    }
    if let Some(json) = request.json {
        head.push_str(&format!(
            "Content-Type: application/json\r\nContent-Length: {}\r\n",
            json.len()
        ));
    }
    head.push_str("\r\n");
    stream.write_all(head.as_bytes()).map_err(io)?;
    if let Some(json) = request.json {
        stream.write_all(json.as_bytes()).map_err(io)?;
    }

    let mut raw = Vec::new();
    Read::by_ref(&mut stream)
        .take(MAX_RESPONSE as u64 + 1)
        .read_to_end(&mut raw)
        .map_err(io)?;
    if raw.len() > MAX_RESPONSE {
        return Err(NetError::BadResponse {
            addr,
            detail: "the answer is too long",
        });
    }
    parse_response(&raw).map_err(|detail| NetError::BadResponse { addr, detail })
}

/// Checks `request` and `origin` before opening a socket so control characters
/// (`<= 0x20`, `0x7f`, `\r`, `\n`), spaces or a missing leading `'/'` can never
/// reach the HTTP request line or headers.
fn validate_request(request: &Request<'_>, origin: Option<&str>) -> Result<(), NetError> {
    if request.method.is_empty() || !request.method.bytes().all(|b| b.is_ascii_graphic()) {
        return Err(NetError::BadRequest("invalid HTTP method"));
    }
    if !request.path.starts_with('/') || !request.path.bytes().all(|b| b.is_ascii_graphic()) {
        return Err(NetError::BadRequest(
            "the request path must start with '/' and contain no spaces or control characters",
        ));
    }
    if let Some(origin) = origin {
        if origin.is_empty() || !origin.bytes().all(|b| b.is_ascii_graphic()) {
            return Err(NetError::BadRequest("invalid origin"));
        }
    }
    if let Some(token) = request.token {
        if token.is_empty() || !token.bytes().all(|b| b.is_ascii_graphic()) {
            return Err(NetError::BadRequest("the authentication header is invalid"));
        }
    }
    Ok(())
}

/// Parses a whole HTTP/1.x answer read to the end of the connection.
fn parse_response(raw: &[u8]) -> Result<Response, &'static str> {
    let split = raw
        .windows(4)
        .position(|w| w == b"\r\n\r\n")
        .ok_or("no end of headers")?;
    let head = std::str::from_utf8(&raw[..split]).map_err(|_| "headers are not text")?;
    let rest = &raw[split + 4..];

    let mut lines = head.split("\r\n");
    let status_line = lines.next().unwrap_or_default();
    let mut parts = status_line.splitn(3, ' ');
    if !parts.next().is_some_and(|v| v.starts_with("HTTP/1.")) {
        return Err("no HTTP status line");
    }
    let status = parts
        .next()
        .and_then(|code| code.parse::<u16>().ok())
        .filter(|code| (100..600).contains(code))
        .ok_or("no status code")?;

    let mut length = None;
    let mut chunked = false;
    for line in lines {
        let Some((name, value)) = line.split_once(':') else {
            continue;
        };
        let value = value.trim();
        if name.eq_ignore_ascii_case("content-length") {
            length = Some(value.parse::<usize>().map_err(|_| "bad Content-Length")?);
        } else if name.eq_ignore_ascii_case("transfer-encoding") {
            chunked = value
                .rsplit(',')
                .next()
                .is_some_and(|last| last.trim().eq_ignore_ascii_case("chunked"));
        }
    }

    let body = if chunked {
        dechunk(rest)?
    } else if let Some(length) = length {
        rest.get(..length)
            .ok_or("the body is shorter than its Content-Length")?
            .to_vec()
    } else {
        rest.to_vec()
    };
    Ok(Response { status, body })
}

fn dechunk(mut data: &[u8]) -> Result<Vec<u8>, &'static str> {
    let mut body = Vec::new();
    loop {
        let end = data
            .windows(2)
            .position(|w| w == b"\r\n")
            .ok_or("a chunk has no size line")?;
        let size_line = std::str::from_utf8(&data[..end]).map_err(|_| "bad chunk size")?;
        let size_hex = size_line.split(';').next().unwrap_or_default().trim();
        let size = usize::from_str_radix(size_hex, 16).map_err(|_| "bad chunk size")?;
        data = &data[end + 2..];
        if size == 0 {
            return Ok(body);
        }
        let chunk = data.get(..size).ok_or("a chunk is cut short")?;
        body.extend_from_slice(chunk);
        data = data.get(size..).ok_or("a chunk is cut short")?;
        data = data
            .strip_prefix(b"\r\n")
            .ok_or("a chunk does not end its line")?;
    }
}

#[cfg(test)]
pub(crate) mod fake {
    //! A one-shot HTTP server on the loopback address for tests.

    use std::io::{Read, Write};
    use std::net::TcpListener;
    use std::thread::JoinHandle;

    /// Serves `answer` to one connection on a free port and returns the
    /// port, and the thread that gives back the request it read.
    pub(crate) fn serve_once(answer: &'static [u8]) -> (u16, JoinHandle<String>) {
        let (port, thread) = serve(vec![answer]);
        (
            port,
            std::thread::spawn(move || thread.join().expect("server").remove(0)),
        )
    }

    /// Serves `answers` to as many connections, one each, in order; the thread
    /// gives back the requests read (headers and body).
    pub(crate) fn serve(answers: Vec<&'static [u8]>) -> (u16, JoinHandle<Vec<String>>) {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let port = listener.local_addr().expect("addr").port();
        let thread = std::thread::spawn(move || {
            let mut seen = Vec::new();
            for answer in answers {
                let (mut stream, _) = listener.accept().expect("accept");
                let mut request = Vec::new();
                let mut byte = [0u8; 1];
                while !request.ends_with(b"\r\n\r\n") {
                    if stream.read(&mut byte).expect("read") == 0 {
                        break;
                    }
                    request.push(byte[0]);
                }
                let length = String::from_utf8_lossy(&request)
                    .lines()
                    .find_map(|l| {
                        l.strip_prefix("Content-Length: ")?
                            .trim()
                            .parse::<usize>()
                            .ok()
                    })
                    .unwrap_or(0);
                let mut body = vec![0u8; length];
                stream.read_exact(&mut body).expect("body");
                request.extend_from_slice(&body);
                stream.write_all(answer).expect("write");
                seen.push(String::from_utf8_lossy(&request).into_owned());
            }
            seen
        });
        (port, thread)
    }

    /// A port nothing listens on (bound, then released).
    pub(crate) fn closed_port() -> u16 {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        listener.local_addr().expect("addr").port()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SHORT: Duration = Duration::from_secs(2);

    #[test]
    fn addresses_are_checked() {
        assert_eq!(
            Host::parse("192.168.1.10").unwrap().as_str(),
            "192.168.1.10"
        );
        assert_eq!(Host::parse("[fe80::1]").unwrap().for_url(), "[fe80::1]");
        assert_eq!(Host::parse("fe80::1").unwrap().for_url(), "[fe80::1]");
        assert_eq!(
            Host::parse("harmony-hub.local").unwrap().for_url(),
            "harmony-hub.local"
        );
        for bad in [
            "",
            "http://192.168.1.10",
            "192.168.1.10:8089",
            "a b",
            "-x.local",
            "a..b",
        ] {
            assert!(Host::parse(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn a_get_sends_a_plain_request_and_reads_the_body() {
        let (port, server) = fake::serve_once(
            b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello",
        );
        let host = Host::parse("127.0.0.1").unwrap();
        let response = get(&host, port, "/health", SHORT).unwrap();
        assert_eq!(
            response,
            Response {
                status: 200,
                body: b"hello".to_vec()
            }
        );
        let request = server.join().unwrap();
        assert!(request.starts_with("GET /health HTTP/1.1\r\n"), "{request}");
        assert!(
            request.contains(&format!("Host: 127.0.0.1:{port}\r\n")),
            "{request}"
        );
        assert!(!request.contains("Authorization"));
    }

    #[test]
    fn a_post_sends_its_json_and_token() {
        let (port, server) = fake::serve_once(
            b"HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}",
        );
        let host = Host::parse("127.0.0.1").unwrap();
        let sent = Request::post("/api/plugins/install", r#"{"id":"x"}"#).with_token(Some("hht_1"));
        let response = request(&host, port, &sent, SHORT).unwrap();
        assert_eq!(response.status, 200);
        let request = server.join().unwrap();
        assert!(
            request.starts_with("POST /api/plugins/install HTTP/1.1\r\n"),
            "{request}"
        );
        assert!(
            request.contains("Authorization: Bearer hht_1\r\n"),
            "{request}"
        );
        assert!(
            request.contains("Content-Type: application/json\r\n"),
            "{request}"
        );
        assert!(request.contains("Content-Length: 10\r\n"), "{request}");
        assert!(request.ends_with("\r\n\r\n{\"id\":\"x\"}"), "{request}");
    }

    #[test]
    fn bodies_are_read_to_the_end_or_dechunked() {
        assert_eq!(
            parse_response(b"HTTP/1.0 404 Not Found\r\n\r\nno such").unwrap(),
            Response {
                status: 404,
                body: b"no such".to_vec()
            }
        );
        assert_eq!(
            parse_response(
                b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nhell\r\n1;x=y\r\no\r\n0\r\n\r\n"
            )
            .unwrap()
            .body,
            b"hello"
        );
        assert!(parse_response(b"SSH-2.0-dropbear\r\n").is_err());
        assert!(parse_response(b"HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nshort").is_err());
        assert!(
            parse_response(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n").is_err()
        );
    }

    #[test]
    fn a_closed_port_is_unreachable() {
        let host = Host::parse("127.0.0.1").unwrap();
        let port = fake::closed_port();
        assert!(matches!(
            get(&host, port, "/", SHORT),
            Err(NetError::Unreachable { .. })
        ));
        assert!(!port_open(&host, port, SHORT).unwrap());
    }

    #[test]
    fn invalid_paths_and_headers_are_rejected_before_connecting() {
        let host = Host::parse("127.0.0.1").unwrap();
        // Closed port: if validation did not run upfront, `connect` would fail
        // with `NetError::Unreachable` instead of `NetError::BadRequest`.
        let port = fake::closed_port();

        for bad_path in [
            "",
            "health",
            "http://127.0.0.1/health",
            "/health\r\nX-Injected: 1",
            "/health\r",
            "/health\n",
            "/health check",
            "/health\t",
            "/health\0",
            "/health\x7f",
        ] {
            let err = get(&host, port, bad_path, SHORT).unwrap_err();
            assert!(
                matches!(err, NetError::BadRequest(_)),
                "expected BadRequest for {bad_path:?}, got {err:?}"
            );
            assert_eq!(crate::error::Error::from(err).exit_code(), 2);
        }

        // Valid query-string characters (`?`, `&`, `=`, `%`) are still accepted.
        let (live_port, server) =
            fake::serve_once(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        let ok = get(&host, live_port, "/api/activity-keys?detail=1&a=%20", SHORT).unwrap();
        assert_eq!(ok.status, 200);
        assert!(server
            .join()
            .unwrap()
            .starts_with("GET /api/activity-keys?detail=1&a=%20 HTTP/1.1\r\n"));

        // Bad method, token, and origin are also rejected before connecting.
        let bad_method = Request {
            method: "GET\r\n",
            path: "/health",
            token: None,
            json: None,
        };
        assert!(matches!(
            request(&host, port, &bad_method, SHORT),
            Err(NetError::BadRequest(_))
        ));
        let bad_token = Request::get("/health").with_token(Some("tok\r\nX: 1"));
        assert!(matches!(
            request(&host, port, &bad_token, SHORT),
            Err(NetError::BadRequest(_))
        ));
        assert!(matches!(
            request_with_origin(
                &host,
                port,
                &Request::get("/health"),
                SHORT,
                Some("bad origin")
            ),
            Err(NetError::BadRequest(_))
        ));
    }
}
