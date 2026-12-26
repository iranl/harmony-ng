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

/// A staging archive with the published v4.0.0 manifest and its signature
/// (`app/core/tests/fixtures/release`), `edit` applied to the manifest, and
/// none of its files.
fn bundle_of_the_v4_0_0_manifest(edit: impl FnOnce(&mut Vec<u8>)) -> tempfile::TempDir {
    let fixtures =
        std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../core/tests/fixtures/release");
    let mut manifest = std::fs::read(fixtures.join("manifest-4.0.0.json")).expect("the manifest");
    edit(&mut manifest);
    let signature = std::fs::read(fixtures.join("manifest-4.0.0.json.sig")).expect("its signature");

    let dir = tempfile::tempdir().expect("a temporary folder");
    let file =
        std::fs::File::create(dir.path().join("ota-staging-v4.0.0.tar.gz")).expect("the bundle");
    let mut archive = tar::Builder::new(flate2::write::GzEncoder::new(
        file,
        flate2::Compression::fast(),
    ));
    for (name, content) in [
        ("manifest.json", manifest),
        ("manifest.json.sig", signature),
    ] {
        let mut header = tar::Header::new_gnu();
        header.set_size(content.len() as u64);
        header.set_mode(0o644);
        header.set_cksum();
        archive
            .append_data(&mut header, name, content.as_slice())
            .expect("an entry");
    }
    archive.into_inner().expect("tar").finish().expect("gzip");
    dir
}

fn release_error(args: &[&str], code: i32) -> Value {
    let assert = hng()
        .args(["--json", "release", "verify"])
        .args(args)
        .assert()
        .code(code);
    let output = assert.get_output();
    assert!(output.stdout.is_empty());
    serde_json::from_slice(&output.stderr).expect("the error is JSON")
}

#[test]
fn release_verify_checks_the_project_signature_then_the_files() {
    let dir = bundle_of_the_v4_0_0_manifest(|_| {});
    let bundle = dir.path().join("ota-staging-v4.0.0.tar.gz");

    let error = release_error(&[bundle.to_str().expect("UTF-8")], 10);

    assert_eq!(error["kind"], "verification_failed");
    assert_eq!(error["exit_code"], 10);
    // the signature passed: the bundle only lacks the files
    assert!(error["message"]
        .as_str()
        .expect("a message")
        .starts_with("release.file_missing"));
}

#[test]
fn release_verify_refuses_a_changed_manifest() {
    let dir = bundle_of_the_v4_0_0_manifest(|manifest| {
        let text = String::from_utf8(manifest.clone()).expect("UTF-8");
        *manifest = text.replacen("4.0.0", "4.0.9", 1).into_bytes();
    });
    let bundle = dir.path().join("ota-staging-v4.0.0.tar.gz");

    hng()
        .args(["release", "verify"])
        .arg(&bundle)
        .assert()
        .code(10)
        .stdout(predicate::str::is_empty())
        .stderr(predicate::str::contains(
            "hng: verification failed: release.signature_invalid",
        ));
}

#[test]
fn release_verify_reports_an_unreadable_bundle_and_invalid_arguments() {
    let error = release_error(&["/nonexistent/ota-staging-v4.0.0.tar.gz"], 4);
    assert_eq!(error["kind"], "io");

    for args in [
        &["--channel", "pr:0"][..],
        &["--platform", "v3"],
        &["--release", "4.0.0-beta"],
        &["--release", "4.0.0", "--platform", "v4"],
        &["--channel", "nightly", "--source", "https://mirror.example"],
        &["bundle.tar.gz", "--source", "https://mirror.example"],
    ] {
        assert_eq!(
            release_error(args, 2)["kind"],
            "invalid_arguments",
            "{args:?}"
        );
    }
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
fn hub_discover_rejects_a_wait_outside_one_to_sixty_seconds() {
    for wait in ["0", "61"] {
        hng()
            .args(["hub", "discover", "--wait", wait])
            .assert()
            .code(2)
            .stdout(predicate::str::is_empty())
            .stderr(predicate::str::contains("--wait"));
    }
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
