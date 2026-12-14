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
        .stdout(predicate::str::contains(format!(
            "hng {}",
            env!("CARGO_PKG_VERSION")
        )));
}

#[test]
fn version_command_prints_plain_text() {
    hng()
        .arg("version")
        .assert()
        .success()
        .stdout(predicate::str::contains(format!(
            "version: {}",
            env!("CARGO_PKG_VERSION")
        )))
        .stdout(predicate::str::contains("git describe:"))
        .stderr(predicate::str::is_empty());
}

#[test]
fn version_command_prints_json_with_the_global_flag() {
    let assert = hng().args(["--json", "version"]).assert().success();
    let output = assert.get_output();

    assert!(output.stderr.is_empty());

    let value: Value = serde_json::from_slice(&output.stdout).expect("version output is JSON");
    assert_eq!(value["version"], env!("CARGO_PKG_VERSION"));
    assert!(value["git_describe"].is_string());
}

#[test]
fn hub_status_without_usb_is_not_implemented_yet() {
    hng()
        .args(["hub", "status"])
        .assert()
        .code(3)
        .stdout(predicate::str::is_empty())
        .stderr(predicate::str::contains("not implemented yet: hub status"));
}

/// The test machines have no Hub on USB; with one plugged in, the command
/// reads it and succeeds instead.
#[test]
fn hub_status_over_usb_without_a_hub_says_none_was_found() {
    let output = hng()
        .args(["--json", "hub", "status", "--usb"])
        .output()
        .expect("run hng");
    if output.status.code() == Some(0) {
        let value: Value = serde_json::from_slice(&output.stdout).expect("status is JSON");
        assert!(value["model"].is_string());
        return;
    }

    assert_eq!(output.status.code(), Some(6), "{output:?}");
    assert!(output.stdout.is_empty());
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "no_hub");
    assert_eq!(value["exit_code"], 6);
}

#[test]
fn hub_status_prints_a_json_error_with_the_global_flag_after_the_subcommand() {
    let assert = hng().args(["hub", "status", "--json"]).assert().code(3);
    let output = assert.get_output();

    assert!(output.stdout.is_empty());

    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "not_implemented");
    assert_eq!(value["exit_code"], 3);
    assert!(value["message"]
        .as_str()
        .unwrap()
        .starts_with("hub status without an address"));
}

// No test reaches a real network address: `--ip` is tested with addresses
// that fail the check, before any connection.
#[test]
fn hub_status_refuses_a_url_or_a_port_as_the_address() {
    for address in ["http://192.168.1.10", "192.168.1.10:8089", "two words"] {
        let output = hng()
            .args(["--json", "hub", "status", "--ip", address])
            .output()
            .expect("run hng");
        assert_eq!(output.status.code(), Some(2), "{address}: {output:?}");
        let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
        assert_eq!(value["kind"], "invalid_arguments");
    }
}

#[test]
fn hub_wifi_checks_the_settings_before_touching_usb() {
    let output = hng()
        .args(["--json", "hub", "wifi", "--ssid", "Home"])
        .env("HNG_WIFI_PASSWORD", "short")
        .output()
        .expect("run hng");
    assert_eq!(output.status.code(), Some(2));
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
    assert!(value["message"].as_str().unwrap().contains("8 to 63"));
}

// The Wi-Fi tests stop at the settings check, before USB: a test must never
// send Wi-Fi settings to a Hub that happens to be plugged in.

#[test]
fn hub_wifi_reads_the_password_from_stdin() {
    // a too-short password on stdin is rejected: proof that stdin was read
    // (without it, the environment variable or a prompt would be used)
    let output = hng()
        .args([
            "--json",
            "hub",
            "wifi",
            "--ssid",
            "Home",
            "--password-stdin",
        ])
        .env_remove("HNG_WIFI_PASSWORD")
        .write_stdin("short\n")
        .output()
        .expect("run hng");
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert!(value["message"].as_str().unwrap().contains("8 to 63"));
    assert!(!String::from_utf8_lossy(&output.stderr).contains("short\""));
}

#[test]
fn hub_wifi_on_an_open_network_asks_no_password() {
    // no password source at all, and no prompt: the name check answers first
    let long_name = "x".repeat(33);
    let output = hng()
        .args([
            "--json",
            "hub",
            "wifi",
            "--ssid",
            &long_name,
            "--encryption",
            "NONE",
        ])
        .env_remove("HNG_WIFI_PASSWORD")
        .output()
        .expect("run hng");
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert!(value["message"].as_str().unwrap().contains("1 to 32 bytes"));
}

#[test]
fn hub_ssh_key_refuses_a_wrong_file_before_usb() {
    let dir = std::env::temp_dir().join(format!("hng-test-{}", std::process::id()));
    std::fs::create_dir_all(&dir).expect("temp dir");
    let rsa = dir.join("id_rsa.pub");
    std::fs::write(&rsa, "ssh-rsa AAAAB3NzaC1yc2E= me@laptop\n").expect("write key");
    let output = hng()
        .args(["--json", "hub", "ssh-key"])
        .arg(&rsa)
        .output()
        .expect("run hng");
    let _ = std::fs::remove_dir_all(&dir);
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert!(value["message"].as_str().unwrap().contains("ssh-ed25519"));
}

#[test]
fn hub_ssh_key_needs_a_readable_file() {
    let output = hng()
        .args(["--json", "hub", "ssh-key", "no/such/key.pub"])
        .output()
        .expect("run hng");
    assert_eq!(output.status.code(), Some(2), "{output:?}");
}

fn fixture(name: &str) -> std::path::PathBuf {
    std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../core/tests/fixtures")
        .join(name)
}

#[test]
fn release_verify_refuses_a_list_signed_with_another_key() {
    // the fixtures are signed with a public test key, not a release key
    let output = hng()
        .args(["--json", "release", "verify"])
        .arg(fixture("harmony-hub-v9.9.9.zip"))
        .output()
        .expect("run hng");
    assert_eq!(output.status.code(), Some(10), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "verification_failed");
    assert!(value["message"].as_str().unwrap().contains("release key"));
}

#[test]
fn release_verify_reports_an_unsigned_list() {
    // a list given without its signature: the check of a release from before
    // signed lists
    let dir = std::env::temp_dir().join(format!("hng-cli-unsigned-{}", std::process::id()));
    std::fs::create_dir_all(&dir).expect("temp dir");
    for name in ["harmony-hub-v9.9.9.zip", "sha256sums.txt"] {
        std::fs::copy(fixture(name), dir.join(name)).expect("copy fixture");
    }
    let output = hng()
        .args(["--json", "release", "verify"])
        .arg(dir.join("harmony-hub-v9.9.9.zip"))
        .output()
        .expect("run hng");
    let strict = hng()
        .args(["release", "verify", "--require-signature"])
        .arg(dir.join("harmony-hub-v9.9.9.zip"))
        .output()
        .expect("run hng");
    let _ = std::fs::remove_dir_all(&dir);

    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stdout).expect("output is JSON");
    assert_eq!(value["file"], "harmony-hub-v9.9.9.zip");
    assert_eq!(value["trust"], "unsigned_list");
    assert_eq!(strict.status.code(), Some(10), "{strict:?}");
}

#[test]
fn release_verify_without_a_list_says_what_to_download() {
    let dir = std::env::temp_dir().join(format!("hng-cli-nolist-{}", std::process::id()));
    std::fs::create_dir_all(&dir).expect("temp dir");
    std::fs::write(dir.join("a.zip"), b"x").expect("write");
    let output = hng()
        .args(["--json", "release", "verify"])
        .arg(dir.join("a.zip"))
        .output()
        .expect("run hng");
    let _ = std::fs::remove_dir_all(&dir);
    assert_eq!(output.status.code(), Some(9), "{output:?}");
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert!(value["message"]
        .as_str()
        .unwrap()
        .contains("sha256sums.txt"));
}

#[test]
fn hub_wifi_needs_a_network_name() {
    hng().args(["hub", "wifi"]).assert().code(2);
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
    assert!(message.contains("--usb"));
    assert!(message.contains("--ip"));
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

#[test]
fn json_help_and_version_stay_plain_text() {
    hng()
        .args(["--json", "--help"])
        .assert()
        .success()
        .stdout(predicate::str::contains("Usage:"))
        .stderr(predicate::str::is_empty());

    hng()
        .args(["--json", "--version"])
        .assert()
        .success()
        .stdout(predicate::str::contains(format!(
            "hng {}",
            env!("CARGO_PKG_VERSION")
        )))
        .stderr(predicate::str::is_empty());
}

#[test]
fn json_is_only_recognised_as_a_whole_argument() {
    // `--json=true` is not the `--json` the pre-parse scan looks for, so clap's
    // usage error stays plain text.
    let assert = hng().args(["--json=true", "version"]).assert().code(2);
    let output = assert.get_output();
    assert!(output.stdout.is_empty());
    assert!(serde_json::from_slice::<Value>(&output.stderr).is_err());

    // A `--json` after `--` is a literal argument: the scan sees it, then clap
    // rejects the argument and the error is JSON.
    let assert = hng().args(["--", "--json"]).assert().code(2);
    let output = assert.get_output();
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
    assert_eq!(value["exit_code"], 2);
}

#[cfg(unix)]
#[test]
fn a_non_utf8_argument_is_a_usage_error_not_a_panic() {
    use std::ffi::OsStr;
    use std::os::unix::ffi::OsStrExt;

    let invalid = OsStr::from_bytes(b"\xff");

    let argument_lists = [
        vec![invalid],
        vec![
            OsStr::new("hub"),
            OsStr::new("status"),
            OsStr::new("--ip"),
            invalid,
        ],
    ];
    for arguments in argument_lists {
        let assert = hng().args(arguments).assert().code(2);
        let output = assert.get_output();
        assert!(output.stdout.is_empty());
        assert!(!output.stderr.is_empty());
    }

    let assert = hng()
        .arg("--json")
        .args(["hub", "status", "--ip"])
        .arg(invalid)
        .assert()
        .code(2);
    let value: Value =
        serde_json::from_slice(&assert.get_output().stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
    assert_eq!(value["exit_code"], 2);
}

/// Output failures need a sink that rejects writes, so these run on Linux only.
#[cfg(target_os = "linux")]
mod output_failures {
    use std::fs::OpenOptions;
    use std::process::{Command as ProcessCommand, Output, Stdio};

    use serde_json::Value;

    fn hng() -> ProcessCommand {
        ProcessCommand::new(env!("CARGO_BIN_EXE_hng"))
    }

    fn with_stdout(path: &str, arguments: &[&str]) -> Output {
        let sink = OpenOptions::new()
            .write(true)
            .open(path)
            .unwrap_or_else(|error| panic!("open {path}: {error}"));
        hng()
            .args(arguments)
            .stdout(Stdio::from(sink))
            .output()
            .expect("run hng")
    }

    #[test]
    fn a_failed_stdout_write_is_an_io_error() {
        let output = with_stdout("/dev/full", &["version"]);

        assert_eq!(output.status.code(), Some(4));
        assert!(String::from_utf8_lossy(&output.stderr).contains("I/O error"));
    }

    #[test]
    fn a_failed_json_stdout_write_is_a_json_io_error() {
        let output = with_stdout("/dev/full", &["--json", "version"]);

        assert_eq!(output.status.code(), Some(4));
        let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
        assert_eq!(value["kind"], "io");
        assert_eq!(value["exit_code"], 4);
    }

    #[test]
    fn a_failed_stderr_write_keeps_the_exit_code() {
        let sink = OpenOptions::new()
            .write(true)
            .open("/dev/full")
            .expect("open /dev/full");
        let output = hng()
            .args(["--json", "hub", "status"])
            .stderr(Stdio::from(sink))
            .output()
            .expect("run hng");

        assert_eq!(output.status.code(), Some(3));
    }

    #[test]
    fn a_broken_stdout_pipe_ends_quietly() {
        use std::os::fd::OwnedFd;
        use std::os::unix::net::UnixStream;

        // The read end is closed before the child starts, so its first write
        // always sees EPIPE and the test does not race the reader.
        let (writer, reader) = UnixStream::pair().expect("create a socket pair");
        drop(reader);

        let output = hng()
            .args(["--json", "version"])
            .stdout(Stdio::from(OwnedFd::from(writer)))
            .output()
            .expect("run hng");

        assert_eq!(output.status.code(), Some(0));
        assert!(output.stderr.is_empty());
    }
}

// `hub root` tests never pass --yes: a Hub may be plugged in where they run, and rooting
// changes it. Each checks a refusal that comes before USB is opened.
#[test]
fn hub_root_without_yes_sends_nothing() {
    let assert = hng().args(["--json", "hub", "root"]).assert().code(2);
    let output = assert.get_output();
    assert!(output.stdout.is_empty());
    let value: Value = serde_json::from_slice(&output.stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
    assert!(value["message"].as_str().unwrap().contains("--yes"));
}

#[test]
fn hub_root_checks_the_address_before_anything_else() {
    let assert = hng()
        .args(["--json", "hub", "root", "--ip", "http://192.168.1.10"])
        .assert()
        .code(2);
    let value: Value =
        serde_json::from_slice(&assert.get_output().stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
}

#[test]
fn hub_root_is_documented_with_its_guard() {
    hng()
        .args(["hub", "root", "--help"])
        .assert()
        .success()
        .stdout(predicate::str::contains("--yes"))
        .stdout(predicate::str::contains("--no-reboot"));
}

#[test]
fn hub_reset_auth_help_and_flag_validation() {
    hng()
        .args(["hub", "reset-auth", "--help"])
        .assert()
        .success()
        .stdout(predicate::str::contains("--disable"))
        .stdout(predicate::str::contains("--username"))
        .stdout(predicate::str::contains("--password-stdin"))
        .stdout(predicate::str::contains("--host"));

    // --disable conflicts with --username and --password-stdin
    hng()
        .args([
            "hub",
            "reset-auth",
            "--host",
            "192.168.1.10",
            "--disable",
            "--username",
            "admin",
        ])
        .assert()
        .code(2);
    hng()
        .args([
            "hub",
            "reset-auth",
            "--host",
            "192.168.1.10",
            "--disable",
            "--password-stdin",
        ])
        .assert()
        .code(2);

    // Invalid username fails before touching SSH
    let assert = hng()
        .args([
            "--json",
            "hub",
            "reset-auth",
            "--host",
            "192.168.1.10",
            "--username",
            "bad:user",
            "--password-stdin",
        ])
        .write_stdin("secret123\n")
        .assert()
        .code(2);
    let value: Value =
        serde_json::from_slice(&assert.get_output().stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");

    // Without --disable or --password-stdin on non-tty fails before SSH
    let assert = hng()
        .args(["--json", "hub", "reset-auth", "--host", "192.168.1.10"])
        .assert()
        .code(2);
    let value: Value =
        serde_json::from_slice(&assert.get_output().stderr).expect("error output is JSON");
    assert_eq!(value["kind"], "invalid_arguments");
}
