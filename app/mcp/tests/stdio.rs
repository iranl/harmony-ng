//! Exercise the binary through actual newline-delimited MCP messages without hardware.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Write},
    process::{Command, Stdio},
};

fn session_tool_names(args: &[&str]) -> Vec<String> {
    let mut child = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
        .args(args)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut input = child.stdin.take().unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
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
        serde_json::from_str(&line).unwrap()
    };
    request(
        1,
        "initialize",
        json!({"protocolVersion":"2025-11-25","capabilities":{},
        "clientInfo":{"name":"hng-test","version":"1"}}),
    );
    request(0, "notifications/initialized", json!({}));
    let list = request(2, "tools/list", json!({}));
    let names = list["result"]["tools"]
        .as_array()
        .unwrap()
        .iter()
        .map(|t| t["name"].as_str().unwrap().to_string())
        .collect();
    drop(input);
    assert!(child.wait().unwrap().success());
    names
}

#[test]
fn client_sees_only_read_tools_by_default() {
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
        assert_eq!(names.len(), 18, "expected 18 read tools: {names:?}");
        assert!(tools
            .iter()
            .all(|t| t["annotations"]["readOnlyHint"] == true));
        for (index, name) in [
            "harmony_start_activity",
            "harmony_power_off",
            "harmony_send_command",
            "harmony_save_activity",
            "harmony_update_check",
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
            10,
            "tools/call",
            json!({"name":"harmony_hubs","arguments":{}}),
        );
        assert_eq!(hubs["result"]["structuredContent"]["hubs"], json!([]));
        let unknown = request(
            11,
            "tools/call",
            json!({"name":"harmony_status","arguments":{"hub":"lab"}}),
        );
        assert_eq!(unknown["result"]["isError"], true);
        assert_eq!(
            unknown["result"]["structuredContent"]["error"]["code"],
            "unknown_hub"
        );
        let bad = request(
            12,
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
fn tier_flags_expose_controls_and_admin_tools() {
    let dir = std::env::temp_dir().join(format!("hng-mcp-tiers-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let cfg = dir.join("cfg.json");
    std::fs::write(
        &cfg,
        r#"{"hubs":{"lab":{"address":"192.168.1.50","unit_id":"20140101120000-000001","daily_controls":true,"admin":true}}}"#,
    )
    .unwrap();
    let cfg_s = cfg.to_str().unwrap();

    assert_eq!(session_tool_names(&["--config", cfg_s]).len(), 18);
    assert_eq!(
        session_tool_names(&["--config", cfg_s, "--enable-controls"]).len(),
        32
    );
    assert_eq!(
        session_tool_names(&["--config", cfg_s, "--enable-controls", "--enable-admin"]).len(),
        45
    );
    std::fs::remove_dir_all(&dir).ok();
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
