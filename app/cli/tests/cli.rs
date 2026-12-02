//! End-to-end tests of the `hng` binary.

use assert_cmd::Command;
use predicates::prelude::*;
use serde_json::Value;

fn hng() -> Command {
    Command::cargo_bin("hng").expect("the hng binary is built for the integration tests")
}

#[test]
fn version_flag_prints_the_cli_name_and_version() {
    hng()
        .arg("--version")
        .assert()
        .success()
        .stdout(predicate::str::contains("hng 0.1.0"));
}

#[test]
fn version_command_prints_plain_text() {
    hng()
        .arg("version")
        .assert()
        .success()
        .stdout(predicate::str::contains("version: 0.1.0"))
        .stdout(predicate::str::contains("git describe:"))
        .stderr(predicate::str::is_empty());
}

#[test]
fn version_command_prints_json_with_the_global_flag() {
    let assert = hng().args(["--json", "version"]).assert().success();
    let output = assert.get_output();

    assert!(output.stderr.is_empty());

    let value: Value = serde_json::from_slice(&output.stdout).expect("version output is JSON");
    assert_eq!(value["version"], "0.1.0");
    assert!(value["git_describe"].is_string());
}

#[test]
fn hub_status_returns_the_not_implemented_exit_code() {
    hng()
        .args(["hub", "status", "--usb"])
        .assert()
        .code(3)
        .stdout(predicate::str::is_empty())
        .stderr(predicate::str::contains("not implemented yet: hub status"));
}

#[test]
fn hub_status_prints_a_json_error_with_the_global_flag_after_the_subcommand() {
    let assert = hng()
        .args(["hub", "status", "--json", "--ip", "192.168.1.10"])
        .assert()
        .code(3);
    let output = assert.get_output();

    assert!(output.stdout.is_empty());

    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "not_implemented");
    assert_eq!(value["exit_code"], 3);
    let message = value["message"].as_str().expect("the message is a string");
    assert!(message.starts_with("not implemented yet: hub status"));
}

#[test]
fn hub_status_rejects_usb_and_ip_together() {
    hng()
        .args(["hub", "status", "--usb", "--ip", "192.168.1.10"])
        .assert()
        .code(2)
        .stdout(predicate::str::is_empty())
        .stderr(predicate::str::contains("--usb"))
        .stderr(predicate::str::contains("--ip"));
}

#[test]
fn json_usage_error_is_a_json_object_on_stderr() {
    let assert = hng()
        .args(["--json", "hub", "status", "--usb", "--ip", "1.2.3.4"])
        .assert()
        .code(2);
    let output = assert.get_output();

    assert!(output.stdout.is_empty());

    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
    assert_eq!(value["exit_code"], 2);
    let message = value["message"].as_str().expect("the message is a string");
    assert_eq!(
        message,
        "invalid arguments: the argument '--usb' cannot be used with '--ip <ADDR>'"
    );
}

#[test]
fn help_exits_successfully() {
    hng()
        .arg("--help")
        .assert()
        .success()
        .stdout(predicate::str::contains("Usage:"))
        .stderr(predicate::str::is_empty());
}
