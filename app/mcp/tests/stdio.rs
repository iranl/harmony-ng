//! Exercise the binary through actual newline-delimited MCP messages without hardware.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Write},
    process::{Command, Stdio},
};

#[test]
fn client_sees_only_read_tools_and_cannot_call_hidden_routes() {
    let mut child = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut input = child.stdin.take().unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    {
        let mut request = |id: u64, method: &str, params: Value| -> Value {
            let mut msg = json!({"jsonrpc":"2.0","method":method,"params":params});
            if id != 0 {
                msg["id"] = json!(id);
            }
            writeln!(input, "{msg}").unwrap();
            input.flush().unwrap();
            if id == 0 {
                return Value::Null;
            }
            let mut line = String::new();
            output.read_line(&mut line).unwrap();
            let v: Value = serde_json::from_str(&line).unwrap();
            assert_eq!(v["id"], id);
            v
        };
        let hello = request(
            1,
            "initialize",
            json!({"protocolVersion":"2025-11-25","capabilities":{},
            "clientInfo":{"name":"hng-test","version":"1"}}),
        );
        assert_eq!(hello["result"]["serverInfo"]["name"], "hng-mcp");
        request(0, "notifications/initialized", json!({}));
        let list = request(2, "tools/list", json!({}));
        let tools = list["result"]["tools"].as_array().unwrap();
        let names: Vec<_> = tools.iter().map(|t| t["name"].as_str().unwrap()).collect();
        assert_eq!(
            names.len(),
            7,
            "harmony_hubs, discover, status, activities, devices, plugins, remotes: {names:?}"
        );
        assert!(tools
            .iter()
            .all(|t| t["annotations"]["readOnlyHint"] == true));
        for (index, name) in [
            "harmony_start_activity",
            "harmony_power_off",
            "harmony_install",
            "harmony_update_plugin",
        ]
        .iter()
        .enumerate()
        {
            let r = request(
                3 + index as u64,
                "tools/call",
                json!({"name":name,"arguments":{"hub":"test","activity_id":"12"}}),
            );
            assert_eq!(r["error"]["code"], -32602);
        }
        let hubs = request(
            7,
            "tools/call",
            json!({"name":"harmony_hubs","arguments":{}}),
        );
        assert_eq!(hubs["result"]["structuredContent"]["hubs"], json!([]));
        let unknown = request(
            8,
            "tools/call",
            json!({"name":"harmony_status","arguments":{"hub":"lab"}}),
        );
        assert_eq!(unknown["result"]["isError"], true);
        assert_eq!(
            unknown["result"]["structuredContent"]["error"]["code"],
            "unknown_hub"
        );
        let bad = request(
            9,
            "tools/call",
            json!({"name":"harmony_status","arguments":{"hub":"lab","url":"http://example.invalid"}}),
        );
        assert!(bad["error"].is_object() || bad["result"]["isError"] == true);
    }
    drop(input);
    assert!(
        child.wait().unwrap().success(),
        "closing stdin is a clean exit"
    );
}

#[test]
fn bad_configs_and_arguments_fail_at_startup() {
    let dir = std::env::temp_dir().join(format!("hng-mcp-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let cfg = dir.join("bad.json");
    std::fs::write(
        &cfg,
        r#"{"hubs":{"x":{"address":"8.8.8.8","unit_id":"1"}}}"#,
    )
    .unwrap();
    let out = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
        .arg("--config")
        .arg(&cfg)
        .stdin(Stdio::null())
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(1));
    assert!(String::from_utf8_lossy(&out.stderr).contains("private IPv4"));
    assert!(out.stdout.is_empty(), "stdout is reserved for MCP");
    let out = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
        .arg("--bogus")
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(2));
    std::fs::remove_dir_all(&dir).ok();
}
