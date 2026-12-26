//! `hng hub wifi`: set a Hub's Wi-Fi network over USB.
//!
//! Ported from `tools/set_wifi_usb.py` and `HarmonyHid.provision_wifi`. The
//! settings are one write to `/sys/wifi/connect` (`ssid,...`, `password,...`,
//! `encryption,...`, one per line); the Hub answers it when its attempt is
//! over, and the result is in the Wi-Fi status read afterwards. Harmony-NG
//! tests the network first and keeps the previous settings when the test fails
//! (`payload/source/usb_wifi.c`); the stock firmware did the same over USB.
//!
//! The password goes to the Hub and nowhere else: it is never logged, never in
//! a message, and [`Credentials`]' `Debug` hides it.

use std::fmt;
use std::time::{Duration, Instant};

use serde::Serialize;

use super::status::{self, HubStatus, System, Wifi};
use crate::output::Output;
use crate::usb::client::{Client, Transport, WriteOptions};
use crate::usb::device::{self, Model};
use crate::usb::frame::cmd;
use crate::usb::UsbError;

/// The file the settings are written to, and the status read from.
const WIFI_FILE: &str = "/sys/wifi/connect";

/// The wait between two status reads after the settings were sent.
pub const POLL_INTERVAL: Duration = Duration::from_secs(2);

/// How a network is secured; the Hub accepts these three, as stock did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Encryption {
    /// WPA2 with a pass phrase (the usual home network).
    Wpa2Psk,
    /// WPA with a pass phrase.
    WpaPsk,
    /// An open network, no password.
    Open,
}

impl Encryption {
    /// The name the Hub expects.
    pub fn as_hub_str(self) -> &'static str {
        match self {
            Self::Wpa2Psk => "WPA2-PSK",
            Self::WpaPsk => "WPA-PSK",
            Self::Open => "NONE",
        }
    }
}

/// A network to join. Built with [`Credentials::new`], which checks it.
#[derive(Clone)]
pub struct Credentials {
    ssid: String,
    password: String,
    encryption: Encryption,
}

impl fmt::Debug for Credentials {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Credentials")
            .field("ssid", &self.ssid)
            .field("password", &"<hidden>")
            .field("encryption", &self.encryption)
            .finish()
    }
}

/// Why settings were not accepted before anything was sent.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum InvalidCredentials {
    /// The network name is empty or longer than 32 bytes.
    #[error("the network name must be 1 to 32 bytes long")]
    SsidLength,
    /// A field holds a line break or a NUL, which would end its line in the
    /// settings file.
    #[error("the {0} must not contain a line break or a NUL character")]
    ControlCharacter(&'static str),
    /// A WPA pass phrase must be 8 to 63 printable ASCII bytes, or 64 hex digits.
    #[error("a WPA password is 8 to 63 printable ASCII bytes long (or 64 hexadecimal digits)")]
    PasswordLength,
    /// A WPA pass phrase contained a non-ASCII or non-printable character.
    #[error("a WPA password must contain printable ASCII characters only")]
    PasswordCharacters,
    /// An open network takes no password.
    #[error("an open network takes no password")]
    PasswordOnOpenNetwork,
}

impl Credentials {
    /// Checks the settings as the Hub would, so a mistake is caught at once
    /// rather than after the Hub's network test.
    pub fn new(
        ssid: &str,
        password: &str,
        encryption: Encryption,
    ) -> Result<Self, InvalidCredentials> {
        if ssid.is_empty() || ssid.len() > 32 {
            return Err(InvalidCredentials::SsidLength);
        }
        let bad = |text: &str| text.contains(['\r', '\n', '\0']);
        if bad(ssid) {
            return Err(InvalidCredentials::ControlCharacter("network name"));
        }
        if bad(password) {
            return Err(InvalidCredentials::ControlCharacter("password"));
        }
        match encryption {
            Encryption::Open if !password.is_empty() => {
                return Err(InvalidCredentials::PasswordOnOpenNetwork)
            }
            Encryption::Open => {}
            Encryption::Wpa2Psk | Encryption::WpaPsk => {
                if !password.bytes().all(|b| (0x20..=0x7E).contains(&b)) {
                    return Err(InvalidCredentials::PasswordCharacters);
                }
                let hex_key =
                    password.len() == 64 && password.bytes().all(|b| b.is_ascii_hexdigit());
                let phrase = (8..=63).contains(&password.len());
                if !hex_key && !phrase {
                    return Err(InvalidCredentials::PasswordLength);
                }
            }
        }
        Ok(Self {
            ssid: ssid.to_owned(),
            password: password.to_owned(),
            encryption,
        })
    }

    /// The network name.
    pub fn ssid(&self) -> &str {
        &self.ssid
    }

    /// The settings file the Hub reads.
    fn payload(&self) -> Vec<u8> {
        format!(
            "ssid,{}\npassword,{}\nencryption,{}\n",
            self.ssid,
            self.password,
            self.encryption.as_hub_str()
        )
        .into_bytes()
    }
}

/// How a Wi-Fi change ended.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Outcome {
    /// On the network, with an address.
    Connected,
    /// The Hub could not use the network and kept its previous settings.
    Failed,
    /// No address in the time given; the Hub may still get one.
    NoAddress,
}

/// The result of `hng hub wifi`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct WifiChange {
    /// The model, by its USB product id.
    pub model: Model,
    /// What the Hub runs, read before the change.
    pub system: System,
    /// The network asked for.
    pub requested: String,
    /// How it ended.
    pub outcome: Outcome,
    /// True when the Hub changed networks and still has the address it had on
    /// the previous one when the wait ran out: usual for two names of one
    /// router, whose DHCP server knows the Hub by its MAC address.
    pub address_unchanged: bool,
    /// The last Wi-Fi status read.
    pub wifi: Option<Wifi>,
}

/// A failure of the change itself, before an outcome.
#[derive(Debug, thiserror::Error)]
pub enum WifiError {
    /// The Hub refused the settings: it offers no Wi-Fi setup over USB.
    #[error(
        "the Hub refused the Wi-Fi settings ({0}). It does not offer Wi-Fi setup over USB: an \
         older Harmony-NG, the setup is turned off in its settings, or its USB port is in host mode"
    )]
    NotOffered(UsbError),
    /// The stock firmware tests a network before it answers the write of the settings, and
    /// refuses the write when it cannot join: most often a mistyped password (on 2026-12-10 a
    /// Hub on 4.15.330 refused one so, `code 0x00`, and took the same settings typed again).
    #[error(
        "the Hub could not join '{ssid}' and did not take the settings. The usual cause is the \
         password (letters are case-sensitive); also check that '{ssid}' is a 2.4 GHz network \
         and that the Hub is in reach of it"
    )]
    NotJoined {
        ssid: String,
        /// The refusal, for the record.
        refusal: UsbError,
    },
    /// Harmony-NG refused the settings themselves (a value it does not take).
    #[error("the Hub refused these Wi-Fi settings ({0})")]
    Rejected(UsbError),
    /// USB failed.
    #[error(transparent)]
    Usb(#[from] UsbError),
}

/// Opens the first Hub on USB and sets its Wi-Fi. `sending` is called once
/// the Hub was found and read, just before the settings go out (the Hub then
/// takes up to about 15 s to test the network).
pub fn set_over_usb(
    credentials: &Credentials,
    wait: Duration,
    sending: impl FnOnce(),
) -> Result<WifiChange, WifiError> {
    let opened = device::open_hub()?;
    let mut client = Client::new(opened.transport);
    set(
        opened.model,
        &mut client,
        credentials,
        wait,
        POLL_INTERVAL,
        sending,
    )
}

/// Sets the Wi-Fi through a client, then reads the status until the Hub is
/// connected, reports a failure, or `wait` has passed.
///
/// Right after a change of network the Hub can still report the address of
/// the previous one, until its DHCP client has renewed the lease. So a new
/// address is waited for; one that is still the same when `wait` has passed
/// is the right one (two networks on the same LAN), and the Hub is connected.
pub fn set<T: Transport>(
    model: Model,
    client: &mut Client<T>,
    credentials: &Credentials,
    wait: Duration,
    poll: Duration,
    sending: impl FnOnce(),
) -> Result<WifiChange, WifiError> {
    let before: HubStatus = status::read(model, client)?;
    let old_address = before
        .wifi
        .as_ref()
        .filter(|w| w.is_connected() && w.network.as_deref() != Some(credentials.ssid()))
        .and_then(|w| w.address.as_deref());
    sending();

    match client.write_file(WIFI_FILE, &credentials.payload(), WriteOptions::wifi()) {
        Ok(()) => {}
        // a refused open: no Wi-Fi setup here. A refused write of the data: the settings
        // themselves, which on the stock firmware means it could not join the network
        Err(refused @ UsbError::Refused { command, .. }) => {
            return Err(match (command, &before.system) {
                (cmd::WRITE, System::HarmonyNg) => WifiError::Rejected(refused),
                (cmd::WRITE, _) => WifiError::NotJoined {
                    ssid: credentials.ssid.clone(),
                    refusal: refused,
                },
                _ => WifiError::NotOffered(refused),
            })
        }
        Err(other) => return Err(other.into()),
    }

    let deadline = Instant::now() + wait;
    let mut last = None;
    loop {
        // a read that fails is retried until the deadline: the Hub can be
        // busy right after a change
        if let Ok(now) = status::read_wifi(client) {
            last = now;
        }
        let joined = last.as_ref().is_some_and(|wifi| {
            wifi.is_connected() && wifi.network.as_deref() == Some(credentials.ssid())
        });
        let same_address = old_address.is_some()
            && last.as_ref().and_then(|wifi| wifi.address.as_deref()) == old_address;
        let failed = last
            .as_ref()
            .is_some_and(|wifi| wifi.state.eq_ignore_ascii_case("failed"));
        let out_of_time = Instant::now() + poll > deadline;

        let outcome = if joined && (!same_address || out_of_time) {
            Some(Outcome::Connected)
        } else if failed {
            Some(Outcome::Failed)
        } else if out_of_time {
            Some(Outcome::NoAddress)
        } else {
            None
        };
        if let Some(outcome) = outcome {
            return Ok(WifiChange {
                model,
                system: before.system,
                requested: credentials.ssid.clone(),
                address_unchanged: outcome == Outcome::Connected && same_address,
                outcome,
                wifi: last,
            });
        }
        std::thread::sleep(poll);
    }
}

impl WifiChange {
    /// True when the Hub is on the network asked for.
    pub fn succeeded(&self) -> bool {
        self.outcome == Outcome::Connected
    }
}

impl Output for WifiChange {
    fn render_text(&self) -> String {
        let address = self.wifi.as_ref().and_then(|w| w.address.as_deref());
        match self.outcome {
            Outcome::Connected => {
                let network = self
                    .wifi
                    .as_ref()
                    .and_then(|w| w.network.as_deref())
                    .unwrap_or(&self.requested);
                let address = address.unwrap_or("(none)");
                let mut text = format!(
                    "The {} is on '{network}', address {address}.",
                    self.model.name()
                );
                if self.address_unchanged {
                    text.push_str("\nThe address is the same as on the previous network.");
                }
                if self.system == System::HarmonyNg {
                    text.push_str(&format!("\nIts web UI is at http://{address}:8089/"));
                }
                text
            }
            Outcome::Failed => {
                let why = self
                    .wifi
                    .as_ref()
                    .and_then(|w| w.last_error.as_deref())
                    .unwrap_or("failed");
                format!(
                    "The Hub could not use '{}': {why}.\nIts previous Wi-Fi settings are kept. \
                     Check the name and the password (2.4 GHz networks only).",
                    self.requested
                )
            }
            Outcome::NoAddress => format!(
                "The Hub has no address on '{}' yet. It may still get one: check with \
                 `hng hub status --usb`.",
                self.requested
            ),
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;

    use super::*;
    use crate::usb::client::fake::FakeHub;
    use crate::usb::client::Timeouts;

    const BEFORE: &[u8] =
        b"ssid,\nconnect_status,inactive\nip_address,0.0.0.0\nerror_code,none\nfirmware,harmony-ng\n";

    fn client(hub: FakeHub) -> Client<FakeHub> {
        Client::with_timeouts(
            hub,
            Timeouts {
                open_and_read: Duration::from_millis(20),
                close: Duration::from_millis(20),
                drain: Duration::from_millis(1),
            },
        )
    }

    fn creds() -> Credentials {
        Credentials::new("Home", "correct horse", Encryption::Wpa2Psk).unwrap()
    }

    /// A Hub whose status becomes `after` once the settings are written.
    fn hub_answering(after: &'static [u8]) -> FakeHub {
        let mut hub = FakeHub::with_file(WIFI_FILE, BEFORE);
        hub.on_written = Some(Box::new(
            move |_path: &str, _data: &[u8], files: &mut BTreeMap<String, Vec<u8>>| {
                files.insert(WIFI_FILE.to_owned(), after.to_vec());
            },
        ));
        hub
    }

    #[test]
    fn the_settings_reach_the_hub_and_it_connects() {
        let mut client = client(hub_answering(
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.20\nfirmware,harmony-ng\n",
        ));
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
        .unwrap();
        assert!(change.succeeded());
        assert_eq!(
            client
                .transport_ref()
                .written
                .get(WIFI_FILE)
                .map(Vec::as_slice),
            Some(&b"ssid,Home\npassword,correct horse\nencryption,WPA2-PSK\n"[..])
        );
        let text = change.render_text();
        assert!(text.contains("address 192.168.1.20"), "{text}");
        assert!(text.contains("http://192.168.1.20:8089/"), "{text}");
    }

    #[test]
    fn a_failed_attempt_is_reported_with_its_reason() {
        let mut client = client(hub_answering(
            b"ssid,Old\nconnect_status,failed\nip_address,192.168.1.5\nerror_code,wrong_password\n\
firmware,harmony-ng\n",
        ));
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
        .unwrap();
        assert_eq!(change.outcome, Outcome::Failed);
        assert!(change.render_text().contains("wrong_password"));
    }

    #[test]
    fn no_address_in_time_is_its_own_outcome() {
        let mut client = client(hub_answering(
            b"ssid,Home\nconnect_status,connecting\nip_address,0.0.0.0\nfirmware,harmony-ng\n",
        ));
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_millis(30),
            Duration::from_millis(10),
            || {},
        )
        .unwrap();
        assert_eq!(change.outcome, Outcome::NoAddress);
    }

    fn refused_by(hub: FakeHub) -> Result<WifiChange, WifiError> {
        set(
            Model::Hub,
            &mut client(hub),
            &creds(),
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
    }

    #[test]
    fn a_refused_open_means_the_setup_is_not_offered() {
        // Harmony-NG with the USB setup turned off refuses the open (usb_wifi.c)
        let mut hub = FakeHub::with_file(WIFI_FILE, BEFORE);
        hub.refuse.insert(0x01, 0x0B);
        assert!(matches!(refused_by(hub), Err(WifiError::NotOffered(_))));
    }

    #[test]
    fn a_stock_hub_that_refuses_the_settings_could_not_join() {
        // what a Hub on 4.15.330 answered to a mistyped password: the write of the data
        // refused, code 0x00
        let mut hub = FakeHub::with_file(
            WIFI_FILE,
            b"ssid,\nconnect_status,inactive\nip_address,0.0.0.0\n",
        );
        hub.files.insert(
            "/sys/sysinfo".into(),
            b"fw_ver,4.15.330\0skin,106\0\0".to_vec(),
        );
        hub.refuse.insert(0x03, 0x00);
        let error = refused_by(hub).unwrap_err();
        assert!(matches!(&error, WifiError::NotJoined { ssid, .. } if ssid == "Home"));
        let text = error.to_string();
        assert!(text.contains("could not join 'Home'"), "{text}");
        assert!(text.contains("password"), "{text}");
        assert!(!text.contains("older Harmony-NG"), "{text}");
    }

    #[test]
    fn harmony_ng_refusing_the_data_refused_the_values() {
        let mut hub = FakeHub::with_file(WIFI_FILE, BEFORE);
        hub.refuse.insert(0x03, 0x0B);
        assert!(matches!(refused_by(hub), Err(WifiError::Rejected(_))));
    }

    #[test]
    fn the_password_never_shows() {
        let creds = creds();
        assert!(!format!("{creds:?}").contains("correct horse"));
        let mut client = client(hub_answering(
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.20\nfirmware,harmony-ng\n",
        ));
        let change = set(
            Model::Hub,
            &mut client,
            &creds,
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
        .unwrap();
        assert!(!change.render_text().contains("correct horse"));
        assert!(!change.render_json().unwrap().contains("correct horse"));
        assert!(!format!("{change:?}").contains("correct horse"));
    }

    #[test]
    fn settings_are_checked_before_anything_is_sent() {
        use InvalidCredentials::*;
        let check = |ssid: &str, password: &str, encryption| {
            Credentials::new(ssid, password, encryption).err()
        };
        assert_eq!(check("", "12345678", Encryption::Wpa2Psk), Some(SsidLength));
        assert_eq!(
            check(&"x".repeat(33), "12345678", Encryption::Wpa2Psk),
            Some(SsidLength)
        );
        assert_eq!(
            check("Home\n", "12345678", Encryption::Wpa2Psk),
            Some(ControlCharacter("network name"))
        );
        assert_eq!(
            check("Home", "1234567\n", Encryption::Wpa2Psk),
            Some(ControlCharacter("password"))
        );
        assert_eq!(
            check("Home", "short", Encryption::WpaPsk),
            Some(PasswordLength)
        );
        assert_eq!(
            check("Home", &"x".repeat(64), Encryption::Wpa2Psk),
            Some(PasswordLength)
        );
        assert_eq!(check("Home", &"a".repeat(64), Encryption::Wpa2Psk), None);
        assert_eq!(
            check("Home", "x", Encryption::Open),
            Some(PasswordOnOpenNetwork)
        );
        assert_eq!(
            check("Home", "éééééééé", Encryption::Wpa2Psk),
            Some(PasswordCharacters)
        );
        assert_eq!(
            check(
                "Home",
                &format!("{}éé", "a".repeat(60)),
                Encryption::Wpa2Psk
            ),
            Some(PasswordCharacters)
        );
        assert_eq!(
            check("Home", "1234\t6789", Encryption::Wpa2Psk),
            Some(PasswordCharacters)
        );
        assert_eq!(check("Home", &"a".repeat(63), Encryption::Wpa2Psk), None);
        assert_eq!(check("Café, 2.4", "", Encryption::Open), None);
    }

    #[test]
    fn connected_on_another_network_is_not_treated_as_connected() {
        let mut hub = FakeHub::with_file(
            WIFI_FILE,
            b"ssid,Old\nconnect_status,connected\nip_address,192.168.1.5\nfirmware,harmony-ng\n",
        );
        hub.on_written = Some(Box::new(|_, _, _| {}));
        let mut client = client(hub);
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_millis(30),
            Duration::from_millis(10),
            || {},
        )
        .unwrap();
        assert_eq!(change.outcome, Outcome::NoAddress);
        assert_eq!(
            change.wifi.as_ref().and_then(|w| w.network.as_deref()),
            Some("Old")
        );
    }

    #[test]
    fn switching_networks_waits_for_a_new_ip_address() {
        let mut hub = FakeHub::with_file(
            WIFI_FILE,
            b"ssid,Old\nconnect_status,connected\nip_address,192.168.1.5\nfirmware,harmony-ng\n",
        );
        let written = std::rc::Rc::new(std::cell::Cell::new(false));
        let written_flag = std::rc::Rc::clone(&written);
        hub.on_written = Some(Box::new(move |_, _, files| {
            written_flag.set(true);
            files.insert(
                WIFI_FILE.to_owned(),
                b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.5\nfirmware,harmony-ng\n"
                    .to_vec(),
            );
        }));
        let mut polls = 0usize;
        hub.on_read = Some(Box::new(move |path, files| {
            if path == WIFI_FILE && written.get() {
                polls += 1;
                if polls >= 2 {
                    files.insert(
                        WIFI_FILE.to_owned(),
                        b"ssid,Home\nconnect_status,connected\nip_address,192.168.2.20\nfirmware,harmony-ng\n"
                            .to_vec(),
                    );
                }
            }
        }));
        let mut client = client(hub);
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
        .unwrap();
        assert_eq!(change.outcome, Outcome::Connected);
        assert_eq!(
            change.wifi.as_ref().and_then(|w| w.address.as_deref()),
            Some("192.168.2.20")
        );
        assert!(!change.address_unchanged);
    }

    /// A Hub on 'Old' at 192.168.1.5 whose status becomes `after` once the
    /// settings are written, asked to join 'Home'.
    fn switch_from_old(after: &'static [u8]) -> WifiChange {
        let mut hub = hub_answering(after);
        hub.files.insert(
            WIFI_FILE.to_owned(),
            b"ssid,Old\nconnect_status,connected\nip_address,192.168.1.5\nfirmware,harmony-ng\n"
                .to_vec(),
        );
        set(
            Model::Hub,
            &mut client(hub),
            &creds(),
            Duration::from_millis(30),
            Duration::from_millis(10),
            || {},
        )
        .unwrap()
    }

    #[test]
    fn two_networks_on_one_lan_keep_the_address_and_count_as_connected() {
        let change = switch_from_old(
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.5\nfirmware,harmony-ng\n",
        );
        assert_eq!(change.outcome, Outcome::Connected);
        assert!(change.succeeded());
        assert!(change.address_unchanged);
        let text = change.render_text();
        assert!(text.contains("is on 'Home', address 192.168.1.5"), "{text}");
        assert!(text.contains("same as on the previous network"), "{text}");
        let json: serde_json::Value = serde_json::from_str(&change.render_json().unwrap()).unwrap();
        assert_eq!(json["outcome"], "connected");
        assert_eq!(json["address_unchanged"], true);
    }

    #[test]
    fn the_old_address_without_the_new_network_is_not_connected() {
        // the wait runs out while the Hub is still joining
        let change = switch_from_old(
            b"ssid,Home\nconnect_status,connecting\nip_address,192.168.1.5\nfirmware,harmony-ng\n",
        );
        assert_eq!(change.outcome, Outcome::NoAddress);
        assert!(!change.address_unchanged);
    }

    #[test]
    fn reconnecting_to_the_same_network_keeps_the_same_ip() {
        let mut hub = FakeHub::with_file(
            WIFI_FILE,
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.20\nfirmware,harmony-ng\n",
        );
        hub.on_written = Some(Box::new(|_, _, _| {}));
        let mut client = client(hub);
        let change = set(
            Model::Hub,
            &mut client,
            &creds(),
            Duration::from_secs(1),
            Duration::from_millis(1),
            || {},
        )
        .unwrap();
        assert_eq!(change.outcome, Outcome::Connected);
        assert_eq!(
            change.wifi.as_ref().and_then(|w| w.address.as_deref()),
            Some("192.168.1.20")
        );
        assert!(!change.address_unchanged);
    }
}
