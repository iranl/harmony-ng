//! `hng hub root`: opens a Hub on the stock firmware for the install, over USB.
//!
//! Ported from `tools/root_hub_usb.py` (its steps 4 to 7). Three writes to the Hub's USB file
//! service, each as the Python tool sends it:
//!
//! 1. `/sys/dropbear`: a self-extracting payload, the shell script `root_bootstrap.sh` followed
//!    by the static MIPS Dropbear of `tools/bin` (`tools/bin/README.md`). The stock firmware
//!    runs it at boot once the trigger is armed: it installs this computer's public key,
//!    unpacks Dropbear to `/data` and starts it on port 22, for key logins only.
//! 2. `/tde/enable`: `1` arms that boot trigger (`/etc/tdeenable` on the persistent overlay).
//! 3. `/sys/reboot`: the Hub restarts; it usually drops off USB before it answers.
//!
//! Then [`wait_for_ssh`] waits on the network for the old system to go and SSH to come.
//!
//! Before anything is written, the Hub's status is read: only the stock firmware is rooted.
//! The firmware update check of the Python tool is not here (Logitech's update server).

use std::time::{Duration, Instant};

use serde::Serialize;
use sha2::{Digest as _, Sha256};

use super::ssh_key::PublicKey;
use super::status::{self, System};
use crate::net::{self, Host, NetError};
use crate::output::Output;
use crate::usb::client::{Client, Transport, WriteOptions};
use crate::usb::device::{self, Model};
use crate::usb::UsbError;

/// The Hub's SSH server, MIPS32 big-endian, static (`tools/bin/README.md`).
pub const DROPBEAR: &[u8] = include_bytes!("../../../../tools/bin/dropbearmulti_mips");

/// Its SHA-256, as `tools/bin/README.md` records it.
pub const DROPBEAR_SHA256: &str =
    "65c53c9534be562c0335138489ddd5712782898f1c93e85608f393dc4f54604f";

/// The bootstrap script, byte for byte the template of `tools/root_hub_usb.py`.
const BOOTSTRAP: &str = include_str!("root_bootstrap.sh");

/// The Hub's SSH port.
pub const SSH_PORT: u16 = 22;

/// The self-extracting payload for a key: the script, with the key and the offset of the
/// Dropbear binary in it, then the binary.
pub fn payload(key: &PublicKey) -> Vec<u8> {
    let script = BOOTSTRAP.replace("%PUBKEY%", key.line().trim());
    // the offset is eight digits, so the script's length does not depend on its value
    let length = script.replace("%OFFSET%", "00000000").len();
    let script = script.replace("%OFFSET%", &format!("{length:08}"));
    debug_assert_eq!(script.len(), length);
    let mut payload = script.into_bytes();
    payload.extend_from_slice(DROPBEAR);
    payload
}

/// Where the root is, for a progress display.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    /// The payload is being written: bytes sent of the total.
    Staging { sent: usize, total: usize },
    /// The boot trigger is being armed.
    Arming,
    /// The restart was asked for.
    Restarting,
}

/// The result of `hng hub root`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Rooted {
    /// The model, by its USB product id.
    pub model: Model,
    /// The stock firmware version, as the Hub reported it.
    pub firmware: Option<String>,
    /// The Hub's address on its Wi-Fi when it was read, where SSH will be.
    pub address: Option<String>,
    /// The size of the payload written.
    pub payload_bytes: usize,
    /// Whether the restart was sent (it is not with `--no-reboot`).
    pub restarted: bool,
    /// How the wait for SSH ended, when it was waited for.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ssh: Option<SshWait>,
}

impl Output for Rooted {
    fn render_text(&self) -> String {
        let firmware = self.firmware.as_deref().unwrap_or("version unknown");
        let mut text = format!(
            "Rooted the {} (stock {firmware}): Dropbear staged ({} bytes) and the boot trigger \
             armed.",
            self.model.name(),
            self.payload_bytes
        );
        let login = |address: &str| format!("ssh -i <your private key> root@{address}");
        if !self.restarted {
            text.push_str(
                "\nNot restarted: SSH starts at the Hub's next restart, as the stock system \
                 allows.",
            );
            return text;
        }
        match (self.ssh, self.address.as_deref()) {
            (Some(SshWait::Up), Some(address)) => {
                text.push_str(&format!("\nSSH is up. Log in with: {}", login(address)))
            }
            (_, Some(address)) => text.push_str(&format!(
                "\nRestarting; in about a minute log in with: {}",
                login(address)
            )),
            (_, None) => text.push_str("\nRestarting; SSH should answer in about a minute."),
        }
        text
    }
}

#[derive(Debug, thiserror::Error)]
pub enum RootError {
    /// Rooting is for the stock firmware.
    #[error("this Hub runs Harmony-NG: it was rooted already")]
    HarmonyNg,
    /// Neither system was recognised.
    #[error("the Hub's system was not recognised; only the stock firmware is rooted")]
    Unknown,
    /// The Hub said no to one of the writes.
    #[error("the Hub refused {what} ({source}); nothing after it was sent")]
    Refused {
        what: &'static str,
        source: UsbError,
    },
    #[error(transparent)]
    Usb(#[from] UsbError),
}

/// Opens the first Hub on USB and roots it; `restart` false leaves the restart for later.
pub fn root_over_usb(
    key: &PublicKey,
    restart: bool,
    progress: &mut dyn FnMut(Stage),
) -> Result<Rooted, RootError> {
    let opened = device::open_hub()?;
    root(
        opened.model,
        &mut Client::new(opened.transport),
        key,
        restart,
        progress,
    )
}

/// Roots a Hub through a client: reads its status, then stages, arms and restarts.
pub fn root<T: Transport>(
    model: Model,
    client: &mut Client<T>,
    key: &PublicKey,
    restart: bool,
    progress: &mut dyn FnMut(Stage),
) -> Result<Rooted, RootError> {
    let before = status::read(model, client)?;
    let firmware = match before.system {
        System::Stock { version, .. } => version,
        System::HarmonyNg => return Err(RootError::HarmonyNg),
        System::Unknown => return Err(RootError::Unknown),
    };
    let address = before
        .wifi
        .filter(|wifi| wifi.is_connected())
        .and_then(|wifi| wifi.address);

    let refused = |what| {
        move |error| match error {
            source @ UsbError::Refused { .. } => RootError::Refused { what, source },
            other => RootError::Usb(other),
        }
    };

    let payload = payload(key);
    client
        .write_file_with_progress(
            "/sys/dropbear",
            &payload,
            WriteOptions::default(),
            &mut |sent, total| progress(Stage::Staging { sent, total }),
        )
        .map_err(refused("the Dropbear payload"))?;

    progress(Stage::Arming);
    client
        .write_file("/tde/enable", b"1", WriteOptions::default())
        .map_err(refused("the boot trigger"))?;

    if restart {
        progress(Stage::Restarting);
        match client.write_file("/sys/reboot", b"reboot", WriteOptions::default()) {
            // the Hub restarts at once and often drops off USB before it answers
            Ok(()) => {}
            Err(source @ UsbError::Refused { .. }) => {
                return Err(RootError::Refused {
                    what: "the restart",
                    source,
                })
            }
            Err(_) => {}
        }
    }
    Ok(Rooted {
        model,
        firmware,
        address,
        payload_bytes: payload.len(),
        restarted: restart,
        ssh: None,
    })
}

/// How the wait for SSH after the restart ended.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum SshWait {
    /// The old system went and the SSH server answers.
    Up,
    /// The port stayed open: the Hub did not restart.
    NeverWentDown,
    /// The port did not open in time.
    NotUp,
}

/// Waits for a restarting Hub's SSH port: first for the old system to go (two missed probes
/// in a row; one lost probe is not a restart), then for the port to open, as the Python tool.
pub fn wait_for_ssh(host: &Host) -> Result<SshWait, NetError> {
    let mut probe = || net::port_open(host, SSH_PORT, Duration::from_secs(1));
    wait_with(
        &mut probe,
        Duration::from_secs(20),
        Duration::from_secs(90),
        Duration::from_secs(1),
    )
}

fn wait_with(
    probe: &mut dyn FnMut() -> Result<bool, NetError>,
    down_within: Duration,
    up_within: Duration,
    poll: Duration,
) -> Result<SshWait, NetError> {
    let down_by = Instant::now() + down_within;
    let mut misses = 0;
    while misses < 2 {
        if Instant::now() >= down_by {
            return Ok(SshWait::NeverWentDown);
        }
        misses = if probe()? { 0 } else { misses + 1 };
        if misses < 2 {
            std::thread::sleep(poll);
        }
    }
    let up_by = Instant::now() + up_within;
    while Instant::now() < up_by {
        if probe()? {
            return Ok(SshWait::Up);
        }
        std::thread::sleep(poll);
    }
    Ok(SshWait::NotUp)
}

/// The SHA-256 of the bundled Dropbear, in hex.
pub fn dropbear_sha256() -> String {
    Sha256::digest(DROPBEAR)
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::usb::client::fake::FakeHub;
    use crate::usb::client::Timeouts;

    const KEY: &str = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIJr3EJv7cOgxZ+2D/HY7dUPctdxEq8MHt8E9mWNCqJ6K harmony-hub-owner";

    fn key() -> PublicKey {
        PublicKey::parse(KEY).unwrap()
    }

    #[test]
    fn the_bootstrap_is_the_python_tools_template() {
        let python = std::fs::read_to_string(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../tools/root_hub_usb.py"
        ))
        .unwrap()
        .replace("\r\n", "\n");
        let start = python
            .find("BOOTSTRAP_SCRIPT_TEMPLATE = b\"\"\"")
            .expect("the template in root_hub_usb.py")
            + "BOOTSTRAP_SCRIPT_TEMPLATE = b\"\"\"".len();
        let end = start + python[start..].find("\"\"\"").unwrap();
        assert_eq!(BOOTSTRAP, &python[start..end]);
        assert!(
            !BOOTSTRAP.contains('\r'),
            "a CR would break the script on the Hub"
        );
    }

    #[test]
    fn the_bundled_dropbear_is_the_one_recorded() {
        assert_eq!(dropbear_sha256(), DROPBEAR_SHA256);
        assert_eq!(DROPBEAR.len(), 303_628);
        let readme = std::fs::read_to_string(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../tools/bin/README.md"
        ))
        .unwrap();
        assert!(readme.contains(DROPBEAR_SHA256));
    }

    #[test]
    fn the_payload_has_the_key_and_the_binary_at_its_offset() {
        let payload = payload(&key());
        let script_len = payload.len() - DROPBEAR.len();
        assert_eq!(&payload[script_len..], DROPBEAR);
        let script = std::str::from_utf8(&payload[..script_len]).unwrap();
        assert!(script.starts_with("#!/bin/sh\n"));
        assert!(script.contains(&format!("\n{KEY}\nEOF\n")));
        assert!(script.contains(&format!("f:seek(\"set\",{script_len:08})")));
        assert!(!script.contains('%'), "no placeholder is left");
    }

    fn stock_hub() -> FakeHub {
        let mut hub = FakeHub::with_file(
            "/sys/wifi/connect",
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.21\n",
        );
        hub.files.insert(
            "/sys/sysinfo".into(),
            b"fw_ver,4.15.330\0skin,106\0\0".to_vec(),
        );
        hub
    }

    fn quick() -> Timeouts {
        Timeouts {
            open_and_read: Duration::from_millis(50),
            close: Duration::from_millis(50),
            drain: Duration::from_millis(5),
        }
    }

    #[test]
    fn a_stock_hub_gets_the_payload_the_trigger_and_the_restart() {
        let mut client = Client::with_timeouts(stock_hub(), quick());
        let mut stages = Vec::new();
        let rooted = root(Model::Hub, &mut client, &key(), true, &mut |s| {
            stages.push(s)
        })
        .unwrap();
        let hub = client.transport_ref();
        assert_eq!(hub.written.get("/sys/dropbear"), Some(&payload(&key())));
        assert_eq!(
            hub.written.get("/tde/enable").map(Vec::as_slice),
            Some(&b"1"[..])
        );
        assert_eq!(
            hub.written.get("/sys/reboot").map(Vec::as_slice),
            Some(&b"reboot"[..])
        );
        // every burst count as a word, as the Python tool sends them
        assert!(hub.count_types.iter().all(|&t| t == 0x02));
        assert!(rooted.restarted);
        assert_eq!(rooted.firmware.as_deref(), Some("4.15.330"));
        assert_eq!(rooted.address.as_deref(), Some("192.168.1.21"));
        assert_eq!(rooted.payload_bytes, payload(&key()).len());
        assert!(matches!(stages.first(), Some(Stage::Staging { .. })));
        assert_eq!(
            stages.last(),
            Some(&Stage::Restarting),
            "staging, arming, then the restart"
        );
        assert!(stages.contains(&Stage::Arming));
    }

    #[test]
    fn without_restart_nothing_is_sent_to_sys_reboot() {
        let mut client = Client::with_timeouts(stock_hub(), quick());
        let rooted = root(Model::Hub, &mut client, &key(), false, &mut |_| {}).unwrap();
        assert!(!rooted.restarted);
        assert!(!client.transport_ref().written.contains_key("/sys/reboot"));
    }

    #[test]
    fn a_harmony_ng_hub_is_not_touched() {
        let hub = FakeHub::with_file("/sys/wifi/connect", b"firmware,harmony-ng\n");
        let mut client = Client::with_timeouts(hub, quick());
        assert!(matches!(
            root(Model::Hub, &mut client, &key(), true, &mut |_| {}),
            Err(RootError::HarmonyNg)
        ));
        assert!(client.transport_ref().written.is_empty());
    }

    #[test]
    fn a_refused_payload_stops_before_the_trigger_and_the_restart() {
        let mut hub = stock_hub();
        hub.refuse.insert(0x03, 0x09);
        let mut client = Client::with_timeouts(hub, quick());
        let error = root(Model::Hub, &mut client, &key(), true, &mut |_| {}).unwrap_err();
        assert!(matches!(
            error,
            RootError::Refused {
                what: "the Dropbear payload",
                ..
            }
        ));
        let hub = client.transport_ref();
        assert!(!hub.written.contains_key("/tde/enable"));
        assert!(!hub.written.contains_key("/sys/reboot"));
    }

    #[test]
    fn the_wait_needs_two_misses_then_an_open_port() {
        let ms = Duration::from_millis;
        // open, open, closed, closed (down), closed, open (up)
        let mut answers = vec![true, true, false, false, false, true].into_iter();
        let mut probe = || Ok(answers.next().unwrap_or(true));
        assert_eq!(
            wait_with(&mut probe, ms(500), ms(500), ms(0)).unwrap(),
            SshWait::Up
        );

        let mut probe = || Ok(true);
        assert_eq!(
            wait_with(&mut probe, ms(20), ms(20), ms(1)).unwrap(),
            SshWait::NeverWentDown
        );

        let mut probe = || Ok(false);
        assert_eq!(
            wait_with(&mut probe, ms(20), ms(20), ms(1)).unwrap(),
            SshWait::NotUp
        );
    }
}
