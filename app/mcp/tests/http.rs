//! The Streamable HTTP transport, through real sockets.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Read, Write},
    net::TcpStream,
    process::{Child, Command, Stdio},
    time::Duration,
};

const TOKEN: &str = "0123456789abcdef0123456789abcdef-test";

struct Server {
    child: Child,
    port: u16,
}

impl Drop for Server {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn start(args: &[&str], token: Option<&str>) -> Server {
    let mut cmd = Command::new(env!("CARGO_BIN_EXE_hng-mcp"));
    cmd.args(args)
        .env_remove("HNG_MCP_HTTP_TOKEN")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::piped());
    if let Some(t) = token {
        cmd.env("HNG_MCP_HTTP_TOKEN", t);
    }
    let mut child = cmd.spawn().unwrap();
    let mut err = BufReader::new(child.stderr.take().unwrap());
    let mut line = String::new();
    err.read_line(&mut line).unwrap();
    let port = line
        .split("http://")
        .nth(1)
        .and_then(|r| r.split('/').next())
        .and_then(|a| a.rsplit(':').next())
        .and_then(|p| p.parse().ok())
        .unwrap_or_else(|| panic!("no address in {line:?}"));
    Server { child, port }
}

struct Answer {
    status: u16,
    headers: String,
    body: String,
}

impl Answer {
    /// The JSON-RPC message of an SSE or JSON answer.
    fn message(&self) -> Value {
        if let Ok(v) = serde_json::from_str(&self.body) {
            return v;
        }
        self.body
            .lines()
            .filter_map(|l| l.strip_prefix("data:"))
            .map(str::trim)
            .filter(|d| !d.is_empty())
            .find_map(|d| serde_json::from_str(d).ok())
            .unwrap_or_else(|| panic!("no message in {:?}", self.body))
    }
    fn header(&self, name: &str) -> Option<String> {
        self.headers.lines().find_map(|l| {
            let (k, v) = l.split_once(':')?;
            k.eq_ignore_ascii_case(name).then(|| v.trim().to_string())
        })
    }
}

fn post(port: u16, extra: &[(&str, &str)], body: &Value) -> Answer {
    let mut s = TcpStream::connect(("127.0.0.1", port)).unwrap();
    s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
    let body = body.to_string();
    let mut req = format!(
        "POST /mcp HTTP/1.1\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\nContent-Length: {}\r\nConnection: close\r\n",
        body.len()
    );
    if !extra.iter().any(|(k, _)| k.eq_ignore_ascii_case("host")) {
        req.push_str(&format!("Host: 127.0.0.1:{port}\r\n"));
    }
    for (k, v) in extra {
        req.push_str(&format!("{k}: {v}\r\n"));
    }
    req.push_str("\r\n");
    req.push_str(&body);
    s.write_all(req.as_bytes()).unwrap();
    let mut raw = Vec::new();
    let _ = s.read_to_end(&mut raw);
    let raw = String::from_utf8_lossy(&raw).to_string();
    let (headers, body) = raw.split_once("\r\n\r\n").unwrap_or((&raw, ""));
    let status = headers
        .split(' ')
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(0);
    Answer {
        status,
        headers: headers.to_string(),
        body: body.to_string(),
    }
}

fn init() -> Value {
    json!({"jsonrpc":"2.0","id":1,"method":"initialize","params":{
        "protocolVersion":"2025-06-18","capabilities":{},
        "clientInfo":{"name":"hng-http-test","version":"1"}}})
}

#[test]
fn http_requires_the_token_and_checks_host_and_origin() {
    let server = start(&["--http", "127.0.0.1:0"], Some(TOKEN));
    let port = server.port;
    let auth = format!("Bearer {TOKEN}");

    assert_eq!(post(port, &[], &init()).status, 401);
    assert_eq!(
        post(port, &[("Authorization", "Bearer wrong")], &init()).status,
        401
    );
    let other = format!("Bearer {}", TOKEN.replace('0', "1"));
    assert_eq!(
        post(port, &[("Authorization", &other)], &init()).status,
        401
    );

    // DNS rebinding: a page whose name now resolves to 127.0.0.1.
    let host = post(
        port,
        &[("Authorization", &auth), ("Host", "evil.example")],
        &init(),
    );
    assert_eq!(host.status, 403, "{}", host.body);
    let origin = post(
        port,
        &[("Authorization", &auth), ("Origin", "http://evil.example")],
        &init(),
    );
    assert_eq!(origin.status, 403, "{}", origin.body);

    let hello = post(port, &[("Authorization", &auth)], &init());
    assert_eq!(hello.status, 200, "{}", hello.body);
    assert_eq!(hello.message()["result"]["serverInfo"]["name"], "hng-mcp");
    let session = hello.header("mcp-session-id");
    let mut headers = vec![
        ("Authorization", auth.as_str()),
        ("MCP-Protocol-Version", "2025-06-18"),
    ];
    if let Some(s) = &session {
        headers.push(("Mcp-Session-Id", s.as_str()));
    }
    let ack = post(
        port,
        &headers,
        &json!({"jsonrpc":"2.0","method":"notifications/initialized"}),
    );
    assert!(ack.status == 202 || ack.status == 200, "{}", ack.status);
    let list = post(
        port,
        &headers,
        &json!({"jsonrpc":"2.0","id":2,"method":"tools/list"}),
    );
    assert_eq!(list.status, 200, "{}", list.body);
    assert_eq!(
        list.message()["result"]["tools"].as_array().unwrap().len(),
        19
    );
    let resources = post(
        port,
        &headers,
        &json!({"jsonrpc":"2.0","id":21,"method":"resources/list"}),
    );
    assert_eq!(resources.status, 200, "{}", resources.body);
    assert_eq!(
        resources.message()["result"]["resources"][0]["uri"],
        "harmony://hubs"
    );
    let prompts = post(
        port,
        &headers,
        &json!({"jsonrpc":"2.0","id":22,"method":"prompts/list"}),
    );
    assert_eq!(prompts.status, 200, "{}", prompts.body);
    assert_eq!(
        prompts.message()["result"]["prompts"]
            .as_array()
            .unwrap()
            .len(),
        6
    );
    let call = post(
        port,
        &headers,
        &json!({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"harmony_hubs","arguments":{}}}),
    );
    assert_eq!(
        call.message()["result"]["structuredContent"]["hubs"],
        json!([])
    );
}

#[test]
fn loopback_without_a_token_is_allowed() {
    let server = start(&["--http", "127.0.0.1:0"], None);
    let hello = post(server.port, &[], &init());
    assert_eq!(hello.status, 200, "{}", hello.body);
}

#[test]
fn lan_listening_is_refused_without_flag_and_token() {
    for (args, token) in [
        (vec!["--http", "192.168.77.1:0"], Some(TOKEN)),
        (vec!["--http", "192.168.77.1:0", "--allow-lan"], None),
        (
            vec!["--http", "192.168.77.1:0", "--allow-lan"],
            Some("short"),
        ),
        (vec!["--http", "0.0.0.0:0", "--allow-lan"], Some(TOKEN)),
        (vec!["--http", "203.0.113.5:0", "--allow-lan"], Some(TOKEN)),
    ] {
        let mut cmd = Command::new(env!("CARGO_BIN_EXE_hng-mcp"));
        cmd.args(&args).env_remove("HNG_MCP_HTTP_TOKEN");
        if let Some(t) = token {
            cmd.env("HNG_MCP_HTTP_TOKEN", t);
        }
        let out = cmd.output().unwrap();
        assert_eq!(out.status.code(), Some(2), "{args:?}");
    }
}

#[cfg(unix)]
#[test]
fn sigterm_stops_the_server_cleanly() {
    let mut server = start(&["--http", "127.0.0.1:0"], None);
    let pid = server.child.id().to_string();
    Command::new("kill").args(["-TERM", &pid]).status().unwrap();
    let status = server.child.wait().unwrap();
    assert!(status.success(), "{status:?}");
}
