//! Exercise the binary through actual newline-delimited MCP messages without hardware.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Write},
    process::{Command, Stdio},
};

fn session_tools(args: &[&str]) -> Vec<Value> {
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
    let mut list = request(2, "tools/list", json!({}));
    drop(input);
    assert!(child.wait().unwrap().success());
    serde_json::from_value(list["result"]["tools"].take()).unwrap()
}

// A single untyped array can make Gemini reject the entire tool list.
fn check_array_items(schema: &Value, path: &str) {
    let ty = &schema["type"];
    if ty == "array"
        || ty
            .as_array()
            .is_some_and(|types| types.iter().any(|t| t == "array"))
    {
        assert!(
            schema["items"]["type"].is_string(),
            "{path}: expected typed array items, got {}",
            schema["items"]
        );
    }
    match schema {
        Value::Object(fields) => {
            for (key, value) in fields {
                check_array_items(value, &format!("{path}.{key}"));
            }
        }
        Value::Array(values) => {
            for (index, value) in values.iter().enumerate() {
                check_array_items(value, &format!("{path}[{index}]"));
            }
        }
        _ => {}
    }
}

#[test]
fn client_sees_only_read_tools_resources_and_prompts_by_default() {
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
        assert!(hello["result"]["capabilities"]["resources"].is_object());
        assert!(hello["result"]["capabilities"]["prompts"].is_object());
        request(0, "notifications/initialized", json!({}));
        let list = request(2, "tools/list", json!({}));
        let tools = list["result"]["tools"].as_array().unwrap();
        let names: Vec<_> = tools.iter().map(|t| t["name"].as_str().unwrap()).collect();
        assert_eq!(names.len(), 19, "expected 19 read tools: {names:?}");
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

        let res_list = request(13, "resources/list", json!({}));
        assert_eq!(res_list["result"]["resources"][0]["uri"], "harmony://hubs");
        let tpl_list = request(14, "resources/templates/list", json!({}));
        assert_eq!(
            tpl_list["result"]["resourceTemplates"]
                .as_array()
                .unwrap()
                .len(),
            10
        );
        let read_hubs = request(15, "resources/read", json!({"uri":"harmony://hubs"}));
        assert!(read_hubs["result"]["contents"][0]["text"]
            .as_str()
            .unwrap()
            .contains("\"hubs\""));

        let prompts_list = request(16, "prompts/list", json!({}));
        assert_eq!(
            prompts_list["result"]["prompts"].as_array().unwrap().len(),
            6
        );
        let get_prompt = request(
            17,
            "prompts/get",
            json!({"name":"diagnose-hub","arguments":{"hub":"living"}}),
        );
        assert!(get_prompt["result"]["messages"][0]["content"]["text"]
            .as_str()
            .unwrap()
            .contains("living"));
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

    assert_eq!(session_tools(&["--config", cfg_s]).len(), 19);
    assert_eq!(
        session_tools(&["--config", cfg_s, "--enable-controls"]).len(),
        33
    );
    let tools = session_tools(&["--config", cfg_s, "--enable-controls", "--enable-admin"]);
    assert_eq!(tools.len(), 46);
    for tool in &tools {
        check_array_items(&tool["inputSchema"], tool["name"].as_str().unwrap());
    }
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn init_subcommand_generates_valid_config_and_snippets() {
    let dir = std::env::temp_dir().join(format!("hng-mcp-init-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let out_path = dir.join("hng-mcp.json");
    let out = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
        .args([
            "init",
            "--no-discover",
            "--preset",
            "daily",
            "--hub",
            "living=192.168.1.50:20140101120000-000001",
            "--output",
            out_path.to_str().unwrap(),
            "--http",
        ])
        .output()
        .unwrap();
    assert!(
        out.status.success(),
        "{}",
        String::from_utf8_lossy(&out.stderr)
    );
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(stdout.contains("Claude Desktop"));
    assert!(stdout.contains("Codex CLI"));
    assert!(stdout.contains("Streamable HTTP"));
    let cfg_text = std::fs::read_to_string(&out_path).unwrap();
    let v: Value = serde_json::from_str(&cfg_text).unwrap();
    assert_eq!(v["hubs"]["living"]["daily_controls"], true);
    std::fs::remove_dir_all(&dir).ok();

    for flag in ["--help", "-h"] {
        let help = Command::new(env!("CARGO_BIN_EXE_hng-mcp"))
            .args(["init", flag])
            .output()
            .unwrap();
        assert_eq!(help.status.code(), Some(0), "init {flag}");
        assert!(
            String::from_utf8_lossy(&help.stdout).contains("Usage: hng-mcp init"),
            "init {flag} stdout"
        );
        assert!(help.stderr.is_empty(), "init {flag} stderr");
    }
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
