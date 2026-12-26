//! The texts of the repair of a Hub in USB recovery (recovery.rs), each an English message and the
//! message key the window translates it by (script.KEY in the catalogues, as the keys of the Python
//! installers). src/lib/script-texts.test.ts reads this file like the scripts: keep every key and
//! its template in one call, and keep apostrophes and lifetimes out of the code and the comments.

use serde_json::{Map, Value};

/// An English message, its key and its params.
#[derive(Debug, Clone, PartialEq)]
pub struct Text {
    pub key: String,
    pub message: String,
    pub params: Map<String, Value>,
}

/// The message of `template` with each {name} filled from `params`.
fn text(key: &str, template: &str, params: &[(&str, Value)]) -> Text {
    let mut message = template.to_owned();
    let mut map = Map::new();
    for (name, value) in params {
        let shown = match value {
            Value::String(s) => s.clone(),
            other => other.to_string(),
        };
        message = message.replace(&format!("{{{name}}}"), &shown);
        map.insert((*name).to_owned(), value.clone());
    }
    Text {
        key: key.to_owned(),
        message,
        params: map,
    }
}

pub fn searching() -> Text {
    text(
        "detect.recovery_searching",
        "Looking for a Hub in USB recovery, on USB and on the network",
        &[],
    )
}

pub fn found_usb(version: &str) -> Text {
    text(
        "detect.recovery_usb",
        "Found a Hub in USB recovery on USB ({version})",
        &[("version", version.into())],
    )
}

pub fn found_remote(version: &str) -> Text {
    text(
        "detect.recovery_remote",
        "Found a remote in USB recovery on USB ({version})",
        &[("version", version.into())],
    )
}

pub fn found_udp(address: &str, version: &str) -> Text {
    text(
        "detect.recovery_udp",
        "Found a Hub Pro 2400 in recovery at {address} ({version})",
        &[("address", address.into()), ("version", version.into())],
    )
}

pub fn writing() -> Text {
    text(
        "kernel6.recovery_writing",
        "Writing the Linux 6.18 system of this release",
        &[],
    )
}

pub fn writing_kernel() -> Text {
    text("kernel6.recovery_kernel", "Writing the kernel", &[])
}

pub fn writing_root() -> Text {
    text("kernel6.recovery_root", "Writing the root file system", &[])
}

pub fn writing_remote_kernel() -> Text {
    text(
        "kernel6.recovery_linux",
        "Writing the kernel of the remote",
        &[],
    )
}

pub fn remote_written() -> Text {
    text(
        "kernel6.recovery_remote_done",
        "The kernel of the remote is written",
        &[],
    )
}

pub fn written() -> Text {
    text(
        "kernel6.recovery_done",
        "The kernel and the root file system are written",
        &[],
    )
}

pub fn starting() -> Text {
    text("verify.recovery_starting", "Starting the Hub", &[])
}

pub fn started() -> Text {
    text("verify.recovery_done", "The Hub started its system", &[])
}

pub fn remote_starting() -> Text {
    text(
        "verify.recovery_remote_starting",
        "Starting the remote",
        &[],
    )
}

pub fn remote_started() -> Text {
    text(
        "verify.recovery_remote_done",
        "The remote started its system",
        &[],
    )
}

pub fn remote_no_start(limit_s: u64) -> (Text, Text) {
    (
        text(
            "error.recovery_remote_no_start",
            "The remote did not start its system within {limit} s.",
            &[("limit", limit_s.into())],
        ),
        text(
            "hint.recovery_remote_no_start",
            "If it shows the logo with the fastboot band, it is in USB recovery again: start again, and send the exported log if it happens again.",
            &[],
        ),
    )
}

pub fn not_found(limit_s: u64) -> (Text, Text) {
    (
        text(
            "error.recovery_not_found",
            "No Hub in USB recovery was found within {limit} s.",
            &[("limit", limit_s.into())],
        ),
        text(
            "hint.recovery_not_found",
            "Hold Pair while you plug in the Hub, until its light turns amber, then start again. A Hub Pro 2400 must be on this network over Ethernet.",
            &[],
        ),
    )
}

pub fn several(count: usize) -> (Text, Text) {
    (
        text(
            "error.recovery_several",
            "{count} Hubs in USB recovery were found.",
            &[("count", count.into())],
        ),
        text(
            "hint.recovery_several",
            "Connect only the Hub to repair, then start again.",
            &[],
        ),
    )
}

pub fn images(detail: &str) -> (Text, Text) {
    (
        text(
            "error.recovery_images",
            "The Linux 6.18 system of this release cannot be used: {detail}",
            &[("detail", detail.into())],
        ),
        text(
            "hint.recovery_images",
            "Use the installer of a complete Harmony-NG release.",
            &[],
        ),
    )
}

pub fn usb_access(detail: &str) -> (Text, Text) {
    (
        text(
            "error.recovery_usb_access",
            "The Hub in USB recovery cannot be opened: {detail}",
            &[("detail", detail.into())],
        ),
        text(
            "hint.recovery_usb_access",
            "On Linux, install the udev rule of the release (tools/udev/60-harmony.rules), plug the Hub in again, then start again.",
            &[],
        ),
    )
}

pub fn not_hub(version: &str) -> (Text, Text) {
    (
        text(
            "error.recovery_not_hub",
            "The device in fastboot mode is not a Hub in USB recovery ({version}): nothing was written.",
            &[("version", version.into())],
        ),
        text(
            "hint.recovery_not_hub",
            "Unplug other devices in fastboot mode, such as a phone, and start again.",
            &[],
        ),
    )
}

pub fn device(detail: &str) -> (Text, Text) {
    (
        text(
            "error.recovery_device",
            "The Hub in USB recovery stopped answering: {detail}",
            &[("detail", detail.into())],
        ),
        text(
            "hint.recovery_device",
            "Keep the Hub plugged in: it stays in USB recovery until a system is written. Start again; if its light is off, hold Pair while you plug it in.",
            &[],
        ),
    )
}

pub fn write_failed(part: &str, detail: &str) -> (Text, Text) {
    (
        text(
            "error.recovery_write",
            "Writing the {part} failed: {detail}",
            &[("part", part.into()), ("detail", detail.into())],
        ),
        text(
            "hint.recovery_write",
            "Keep the Hub plugged in and start again: it stays in USB recovery until a system is written.",
            &[],
        ),
    )
}

pub fn no_start(limit_s: u64) -> (Text, Text) {
    (
        text(
            "error.recovery_no_start",
            "The Hub did not start its system within {limit} s.",
            &[("limit", limit_s.into())],
        ),
        text(
            "hint.recovery_no_start",
            "If its light is amber, it is in USB recovery again: start again, and send the exported log if it happens again.",
            &[],
        ),
    )
}
