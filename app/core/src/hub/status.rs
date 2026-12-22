//! `hng hub status --usb`: what a Hub on USB runs and whether it is on Wi-Fi.
//!
//! A Hub answers two files over USB that matter here:
//!
//! - `/sys/wifi/connect`, read: the Wi-Fi status, one `key,value` per line
//!   (`ssid`, `connect_status`, `ip_address`, ...). Harmony-NG's USB service
//!   (`payload/source/usb_wifi.c`) adds `firmware,harmony-ng`; stock does not.
//! - `/sys/sysinfo` (or `/rf/deviceinfo`), stock only: the firmware version and
//!   the skin. Harmony-NG refuses it.
//! - `/sys/ssh/authorized_keys`, read, Harmony-NG only: `present,0` or
//!   `present,1`, whether an SSH key is installed.
//!
//! Only the fields below are kept: the files also carry serial numbers and
//! addresses that have no place in a status or a report.

use serde::Serialize;

use crate::net::{self, Host, NetError};
use crate::output::Output;
use crate::usb::client::{Client, Transport};
use crate::usb::device::{self, Model};
use crate::usb::UsbError;

/// The Wi-Fi status file.
pub(crate) const WIFI_STATUS: &str = "/sys/wifi/connect";

/// Whether an SSH key is installed (Harmony-NG); written, it installs one.
pub(crate) const SSH_KEY: &str = "/sys/ssh/authorized_keys";

/// Where a stock Hub reports its firmware, in the order they are tried.
const SYSINFO: [&str; 2] = ["/sys/sysinfo", "/rf/deviceinfo"];

/// Upper bound on any status file read over USB. Real status answers are a few
/// hundred bytes; anything above 64 KiB is a bogus 4-byte length from the
/// device and is rejected before allocating or reading.
pub(crate) const MAX_STATUS_BYTES: usize = 64 * 1024;

/// What a Hub on USB reports.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct HubStatus {
    /// The model, by its USB product id.
    pub model: Model,
    /// What the Hub runs.
    pub system: System,
    /// Its Wi-Fi, when it answered.
    pub wifi: Option<Wifi>,
    /// Whether an SSH key is installed: Harmony-NG reports it over USB; `None`
    /// on a stock Hub or when the Hub did not say.
    pub ssh_key: Option<bool>,
}

/// What a Hub runs.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum System {
    /// Harmony-NG.
    HarmonyNg,
    /// Logitech's firmware.
    Stock {
        /// Such as `4.15.600`, when the Hub reported it.
        version: Option<String>,
        /// The hardware skin, such as 97 for a Hub, 115 for a Pro.
        skin: Option<u32>,
    },
    /// Neither file answered as either system does.
    Unknown,
}

/// The Wi-Fi state a Hub reports.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Wifi {
    /// The network's name; `None` when it has none (not set, or reconnecting).
    pub network: Option<String>,
    /// The Hub's own words: `connected`, `connecting`, `failed`, `inactive`.
    pub state: String,
    /// The Hub's address on that network; `None` without one.
    pub address: Option<String>,
    /// Why the last Wi-Fi attempt over USB failed, when it did.
    pub last_error: Option<String>,
}

impl Wifi {
    /// True when the Hub is on a network with an address.
    pub fn is_connected(&self) -> bool {
        self.state.eq_ignore_ascii_case("connected") && self.address.is_some()
    }
}

/// Opens a single Hub on USB and reads its status.
pub fn over_usb() -> Result<HubStatus, UsbError> {
    let opened = device::open_hub()?;
    read(opened.model, &mut Client::new(opened.transport))
}

/// Reads the status through a client: the Wi-Fi status first, which names
/// Harmony-NG; the stock firmware files only when it does not.
pub fn read<T: Transport>(model: Model, client: &mut Client<T>) -> Result<HubStatus, UsbError> {
    let fields = match client.read_file_limited(WIFI_STATUS, MAX_STATUS_BYTES) {
        Ok(text) => Some(key_values(&text)),
        Err(UsbError::Refused { .. }) => None,
        Err(other) => return Err(other),
    };
    let harmony_ng = fields
        .as_ref()
        .is_some_and(|f| value(f, "firmware") == Some("harmony-ng"));

    let (system, ssh_key) = if harmony_ng {
        (System::HarmonyNg, ssh_key_present(client)?)
    } else {
        (stock_system(client)?, None)
    };
    Ok(HubStatus {
        model,
        system,
        wifi: fields.as_deref().map(wifi),
        ssh_key,
    })
}

/// The Wi-Fi status alone, for polling after a change.
pub fn read_wifi<T: Transport>(client: &mut Client<T>) -> Result<Option<Wifi>, UsbError> {
    match client.read_file_limited(WIFI_STATUS, MAX_STATUS_BYTES) {
        Ok(text) => Ok(Some(wifi(&key_values(&text)))),
        Err(UsbError::Refused { .. }) => Ok(None),
        Err(other) => Err(other),
    }
}

/// Whether Harmony-NG reports an SSH key (`present,1`); `None` when it does
/// not answer (an older Harmony-NG).
pub(crate) fn ssh_key_present<T: Transport>(
    client: &mut Client<T>,
) -> Result<Option<bool>, UsbError> {
    match client.read_file_limited(SSH_KEY, MAX_STATUS_BYTES) {
        Ok(text) => Ok(match value(&key_values(&text), "present") {
            Some("1") => Some(true),
            Some("0") => Some(false),
            _ => None,
        }),
        Err(UsbError::Refused { .. }) => Ok(None),
        Err(other) => Err(other),
    }
}

fn stock_system<T: Transport>(client: &mut Client<T>) -> Result<System, UsbError> {
    for path in SYSINFO {
        match client.read_file_limited(path, MAX_STATUS_BYTES) {
            Ok(text) => {
                let fields = key_values(&text);
                if fields.is_empty() {
                    continue;
                }
                return Ok(stock_fields(&fields));
            }
            Err(UsbError::Refused { .. }) => continue,
            Err(other) => return Err(other),
        }
    }
    Ok(System::Unknown)
}

pub(crate) fn stock_fields(fields: &[(String, String)]) -> System {
    let version = ["fw_ver", "sw_version", "fw_version", "version"]
        .iter()
        .find_map(|key| value(fields, key))
        .map(str::to_owned);
    let skin = value(fields, "skin").and_then(parse_skin);
    System::Stock { version, skin }
}

/// The `key,value` (or `key=value`, `key value`) lines of a status file;
/// NUL also ends a line, as stock pads its files with it.
pub(crate) fn key_values(raw: &[u8]) -> Vec<(String, String)> {
    String::from_utf8_lossy(raw)
        .split(['\0', '\n', '\r'])
        .map(str::trim)
        .filter(|line| !line.is_empty())
        .filter_map(|line| {
            let (key, value) = line
                .split_once(',')
                .or_else(|| line.split_once('='))
                .or_else(|| line.split_once(' '))?;
            Some((key.trim().to_owned(), value.trim().to_owned()))
        })
        .collect()
}

/// The first non-empty value of a key.
fn value<'a>(fields: &'a [(String, String)], key: &str) -> Option<&'a str> {
    fields
        .iter()
        .find(|(k, v)| k == key && !v.is_empty())
        .map(|(_, v)| v.as_str())
}

fn parse_skin(text: &str) -> Option<u32> {
    match text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        Some(hex) => u32::from_str_radix(hex, 16).ok(),
        None => text.parse().ok(),
    }
}

fn wifi(fields: &[(String, String)]) -> Wifi {
    let address = value(fields, "ip_address")
        .filter(|ip| *ip != "0.0.0.0")
        .map(str::to_owned);
    Wifi {
        network: value(fields, "ssid").map(str::to_owned),
        state: value(fields, "connect_status")
            .unwrap_or("unknown")
            .to_owned(),
        address,
        last_error: value(fields, "error_code")
            .filter(|code| *code != "none")
            .map(str::to_owned),
    }
}

/// What a Hub on the network reports without a token (`GET /health`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct NetworkStatus {
    /// The address asked.
    pub address: String,
    /// What the Hub runs: Harmony-NG answers on port 8089; only the Logitech
    /// port 8088 answering means the stock firmware.
    pub system: System,
    /// The Harmony-NG version, such as `2.4.2`.
    pub version: Option<String>,
    /// The web UI, on Harmony-NG.
    pub web_ui: Option<String>,
}

/// How long one connection or read may take on the local network.
const NET_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(3);

/// Asks the Hub at `host` what it runs, on its fixed ports.
pub fn over_network(host: &Host) -> Result<NetworkStatus, NetError> {
    probe(host, net::API_PORT, net::COMPAT_PORT, NET_TIMEOUT)
}

fn probe(
    host: &Host,
    api_port: u16,
    compat_port: u16,
    timeout: std::time::Duration,
) -> Result<NetworkStatus, NetError> {
    let address = host.as_str().to_owned();
    match net::get(host, api_port, "/health", timeout) {
        Ok(response) => {
            let health: Option<serde_json::Value> = serde_json::from_slice(&response.body).ok();
            let field = |name: &str| {
                health
                    .as_ref()
                    .and_then(|h| h.get(name))
                    .and_then(|v| v.as_str())
                    .map(str::to_owned)
            };
            if response.status != 200 || field("service").as_deref() != Some("hub_daemon") {
                return Err(NetError::NotAHub {
                    host: address,
                    port: api_port,
                });
            }
            let version = field("version").filter(|v| {
                !v.is_empty() && v.len() <= 32 && v.chars().all(|c| c.is_ascii_graphic())
            });
            let web_ui = Some(format!("http://{}:{api_port}/", host.for_url()));
            Ok(NetworkStatus {
                address,
                system: System::HarmonyNg,
                version,
                web_ui,
            })
        }
        Err(unreachable @ NetError::Unreachable { .. }) => {
            if net::port_open(host, compat_port, timeout)? {
                Ok(NetworkStatus {
                    address,
                    system: System::Stock {
                        version: None,
                        skin: None,
                    },
                    version: None,
                    web_ui: None,
                })
            } else {
                Err(unreachable)
            }
        }
        Err(other) => Err(other),
    }
}

impl Output for NetworkStatus {
    fn render_text(&self) -> String {
        let mut lines = vec![format!("Harmony Hub at {}", self.address)];
        match &self.system {
            System::HarmonyNg => {
                let version = self.version.as_deref().unwrap_or("(version not given)");
                lines.push(format!("System:   Harmony-NG {version}"));
            }
            _ => lines.push(
                "System:   the stock Logitech firmware (its version needs USB: \
                 `hng hub status --usb`)"
                    .to_owned(),
            ),
        }
        if let Some(web_ui) = &self.web_ui {
            lines.push(format!("Web UI:   {web_ui}"));
        }
        lines.join("\n")
    }
}

impl Output for HubStatus {
    fn render_text(&self) -> String {
        let system = match &self.system {
            System::HarmonyNg => "Harmony-NG".to_owned(),
            System::Stock { version, skin } => {
                let mut text = "stock Logitech firmware".to_owned();
                if let Some(version) = version {
                    text.push_str(&format!(" {version}"));
                }
                if let Some(skin) = skin {
                    text.push_str(&format!(" (skin {skin})"));
                }
                text
            }
            System::Unknown => "unknown (the Hub did not say)".to_owned(),
        };
        let mut lines = vec![
            format!("{} on USB", self.model.name()),
            format!("System:   {system}"),
        ];
        match &self.wifi {
            None => lines.push("Wi-Fi:    the Hub did not report it".to_owned()),
            Some(wifi) => {
                let state = describe_state(wifi);
                lines.push(format!(
                    "Wi-Fi:    {}",
                    wifi.network.as_deref().unwrap_or("(no network)")
                ));
                lines.push(format!("State:    {state}"));
                lines.push(format!(
                    "Address:  {}",
                    wifi.address.as_deref().unwrap_or("(none)")
                ));
                if let Some(error) = &wifi.last_error {
                    lines.push(format!("Last Wi-Fi attempt over USB failed: {error}"));
                }
            }
        }
        match self.ssh_key {
            Some(true) => lines.push("SSH key:  installed".to_owned()),
            Some(false) => lines
                .push("SSH key:  none (install one with `hng hub ssh-key <file.pub>`)".to_owned()),
            None => {}
        }
        lines.join("\n")
    }
}

/// Harmony-NG reports `failed` for two minutes after a USB attempt that did
/// not work, while the Hub goes back to its previous network
/// (`show_status` in `tools/set_wifi_usb.py`).
fn describe_state(wifi: &Wifi) -> String {
    if wifi.state.eq_ignore_ascii_case("failed") {
        if wifi.address.is_some() {
            return "on its previous network (the last USB attempt failed)".to_owned();
        }
        if wifi.network.is_none() {
            return "reconnecting to its previous network".to_owned();
        }
    }
    wifi.state.clone()
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use super::*;
    use crate::usb::client::fake::FakeHub;
    use crate::usb::client::Timeouts;

    const NG_WIFI: &[u8] = b"ssid,Home\nencryption,WPA2-PSK\npassword,\nconnect_status,connected\n\
ip_address,192.168.1.20\nerror_code,none\nlast_attempt,none\nfirmware,harmony-ng\n";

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

    #[test]
    fn a_harmony_ng_hub_is_named_by_its_wifi_status() {
        let mut client = client(FakeHub::with_file(WIFI_STATUS, NG_WIFI));
        let status = read(Model::Hub, &mut client).unwrap();
        assert_eq!(status.system, System::HarmonyNg);
        let wifi = status.wifi.unwrap();
        assert!(wifi.is_connected());
        assert_eq!(wifi.network.as_deref(), Some("Home"));
        assert_eq!(wifi.address.as_deref(), Some("192.168.1.20"));
        assert_eq!(wifi.last_error, None);
        // sysinfo, which Harmony-NG refuses, is not asked for: the Wi-Fi
        // status is read, and the SSH key file (missing here) refused
        assert_eq!(client_opens(&client), 1);
        assert_eq!(status.ssh_key, None);
    }

    fn client_opens(client: &Client<FakeHub>) -> usize {
        client.transport_ref().closed.len()
    }

    mod network {
        use super::super::*;
        use crate::net::fake;
        use std::time::Duration;

        const SHORT: Duration = Duration::from_secs(2);

        fn local() -> Host {
            Host::parse("127.0.0.1").unwrap()
        }

        #[test]
        fn harmony_ng_answers_its_health_route() {
            let (port, server) = fake::serve_once(
                b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n\
{\"status\":\"ok\",\"service\":\"hub_daemon\",\"version\":\"2.4.2\",\"min_app_version\":\"1.3.0\"}",
            );
            let status = probe(&local(), port, fake::closed_port(), SHORT).unwrap();
            assert!(server.join().unwrap().starts_with("GET /health "));
            assert_eq!(status.system, System::HarmonyNg);
            assert_eq!(status.version.as_deref(), Some("2.4.2"));
            assert_eq!(
                status.render_text(),
                format!(
                    "Harmony Hub at 127.0.0.1\nSystem:   Harmony-NG 2.4.2\nWeb UI:   http://127.0.0.1:{port}/"
                )
            );
        }

        #[test]
        fn only_the_logitech_port_means_stock() {
            let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
            let compat = listener.local_addr().unwrap().port();
            let status = probe(&local(), fake::closed_port(), compat, SHORT).unwrap();
            assert_eq!(
                status.system,
                System::Stock {
                    version: None,
                    skin: None
                }
            );
            assert!(status.render_text().contains("stock Logitech firmware"));
            assert_eq!(status.web_ui, None);
        }

        #[test]
        fn another_web_server_is_not_a_hub() {
            let (port, _server) =
                fake::serve_once(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi");
            match probe(&local(), port, fake::closed_port(), SHORT) {
                Err(NetError::NotAHub { port: p, .. }) => assert_eq!(p, port),
                other => panic!("{other:?}"),
            }
        }

        #[test]
        fn nothing_answering_is_unreachable() {
            assert!(matches!(
                probe(&local(), fake::closed_port(), fake::closed_port(), SHORT),
                Err(NetError::Unreachable { .. })
            ));
        }
    }

    #[test]
    fn harmony_ng_reports_whether_an_ssh_key_is_installed() {
        let mut hub = FakeHub::with_file(WIFI_STATUS, NG_WIFI);
        hub.files.insert(SSH_KEY.into(), b"present,0\n".to_vec());
        let status = read(Model::Hub, &mut client(hub)).unwrap();
        assert_eq!(status.ssh_key, Some(false));
        assert!(status
            .render_text()
            .ends_with("SSH key:  none (install one with `hng hub ssh-key <file.pub>`)"));

        let mut hub = FakeHub::with_file(WIFI_STATUS, NG_WIFI);
        hub.files.insert(SSH_KEY.into(), b"present,1\n".to_vec());
        let status = read(Model::Hub, &mut client(hub)).unwrap();
        assert_eq!(status.ssh_key, Some(true));
    }

    #[test]
    fn a_stock_hub_reports_its_firmware_and_skin() {
        let mut hub = FakeHub::with_file(
            WIFI_STATUS,
            b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.21\n",
        );
        hub.files.insert(
            "/sys/sysinfo".into(),
            b"serial_number,12345678901234-123456\0fw_ver,4.15.600\0skin,97\0\0\0".to_vec(),
        );
        let status = read(Model::Hub, &mut client(hub)).unwrap();
        assert_eq!(
            status.system,
            System::Stock {
                version: Some("4.15.600".into()),
                skin: Some(97)
            }
        );
        let json = status.render_json().unwrap();
        assert!(!json.contains("12345678901234"), "{json}");
    }

    #[test]
    fn the_device_info_file_is_tried_when_sysinfo_is_refused() {
        let mut hub = FakeHub::default();
        hub.files.insert(
            "/rf/deviceinfo".into(),
            b"sw_version=10.0.230\nskin=0x73\n".to_vec(),
        );
        let status = read(Model::HubPro, &mut client(hub)).unwrap();
        assert_eq!(
            status.system,
            System::Stock {
                version: Some("10.0.230".into()),
                skin: Some(115)
            }
        );
        assert_eq!(status.wifi, None);
    }

    #[test]
    fn a_hub_that_answers_nothing_useful_is_unknown() {
        let status = read(Model::Hub, &mut client(FakeHub::default())).unwrap();
        assert_eq!(status.system, System::Unknown);
    }

    #[test]
    fn a_failed_usb_attempt_on_the_previous_network_is_explained() {
        let text = b"ssid,Home\nconnect_status,failed\nip_address,192.168.1.20\n\
error_code,wrong_password\nfirmware,harmony-ng\n";
        let status = read(
            Model::Hub,
            &mut client(FakeHub::with_file(WIFI_STATUS, text)),
        )
        .unwrap();
        let rendered = status.render_text();
        assert!(rendered.contains("on its previous network"), "{rendered}");
        assert!(rendered.contains("failed: wrong_password"), "{rendered}");
    }

    #[test]
    fn no_address_is_none() {
        let text = b"ssid,\nconnect_status,inactive\nip_address,0.0.0.0\nfirmware,harmony-ng\n";
        let status = read(
            Model::Hub,
            &mut client(FakeHub::with_file(WIFI_STATUS, text)),
        )
        .unwrap();
        let wifi = status.wifi.unwrap();
        assert_eq!((wifi.network, wifi.address), (None, None));
    }

    #[test]
    fn the_text_and_json_forms() {
        let status = read(
            Model::Hub,
            &mut client(FakeHub::with_file(WIFI_STATUS, NG_WIFI)),
        )
        .unwrap();
        assert_eq!(
            status.render_text(),
            "Harmony Hub on USB\nSystem:   Harmony-NG\nWi-Fi:    Home\nState:    connected\n\
Address:  192.168.1.20"
        );
        assert_eq!(
            status.render_json().unwrap(),
            r#"{"model":"hub","system":{"kind":"harmony_ng"},"wifi":{"network":"Home","state":"connected","address":"192.168.1.20","last_error":null},"ssh_key":null}"#
        );
    }

    #[test]
    fn key_values_take_every_separator() {
        assert_eq!(
            key_values(b"a,1\nb=2\0c 3\r\n\nnovalue\n"),
            vec![
                ("a".into(), "1".into()),
                ("b".into(), "2".into()),
                ("c".into(), "3".into())
            ]
        );
        assert_eq!(parse_skin("0x61"), Some(97));
        assert_eq!(parse_skin("115"), Some(115));
        assert_eq!(parse_skin("x"), None);
    }

    #[test]
    fn an_oversized_status_file_is_rejected_before_reading() {
        let over = (MAX_STATUS_BYTES as u32) + 1;

        for bogus in [over, u32::MAX] {
            let mut hub = FakeHub::with_file(WIFI_STATUS, NG_WIFI);
            hub.reported_sizes.insert(WIFI_STATUS.into(), bogus);
            let mut c = client(hub);
            assert!(matches!(
                read(Model::Hub, &mut c),
                Err(UsbError::Unexpected { .. })
            ));
            assert_eq!(c.transport_ref().reads, 0);
            assert_eq!(client_opens(&c), 1);

            let mut hub = FakeHub::with_file(WIFI_STATUS, NG_WIFI);
            hub.reported_sizes.insert(WIFI_STATUS.into(), bogus);
            let mut c = client(hub);
            assert!(matches!(
                read_wifi(&mut c),
                Err(UsbError::Unexpected { .. })
            ));
            assert_eq!(c.transport_ref().reads, 0);
            assert_eq!(client_opens(&c), 1);
        }

        let mut hub = FakeHub::with_file(WIFI_STATUS, NG_WIFI);
        hub.files.insert(SSH_KEY.into(), b"present,1\n".to_vec());
        hub.reported_sizes.insert(SSH_KEY.into(), u32::MAX);
        let mut c = client(hub);
        assert!(matches!(
            read(Model::Hub, &mut c),
            Err(UsbError::Unexpected { .. })
        ));
        assert_eq!(client_opens(&c), 2);

        let mut hub = FakeHub::default();
        hub.files
            .insert("/sys/sysinfo".into(), b"fw_ver,4.15.600\n".to_vec());
        hub.reported_sizes.insert("/sys/sysinfo".into(), over);
        let mut c = client(hub);
        assert!(matches!(
            read(Model::Hub, &mut c),
            Err(UsbError::Unexpected { .. })
        ));
        assert_eq!(c.transport_ref().reads, 0);
        assert_eq!(client_opens(&c), 1);
    }
}
