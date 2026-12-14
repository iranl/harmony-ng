//! The Hub, as the screens see it: found on USB, read, and given its Wi-Fi.
//!
//! Each look opens the Hub, reads its status (`hng_core::hub::status::over_usb`, the code of
//! `hng hub status --usb`) and lets it go again, so a Hub plugged in, unplugged or restarting
//! is seen within a second or two. Looks only read; the one write is the Wi-Fi settings, after
//! the person pressed Connect.
//!
//! `HNG_SIMULATE=1` puts a made-up Hub in place of USB: a factory-reset stock Hub without
//! Wi-Fi, which joins any network but one with "5G" in its name (a Hub has 2.4 GHz only). It is
//! for trying the screens and taking pictures of them without a Hub, or without changing one.

use std::time::Duration;

use hng_core::hub::status::{self, HubStatus, System, Wifi};
use hng_core::hub::wifi::{self, Credentials, Outcome, WifiChange, WifiError};
use hng_core::usb::device::Model;
use hng_core::usb::UsbError;

use crate::wifi_scan::{self, Scan, Security};
use hng_core::hub::discover::{self, FoundHub};

/// How long the Hub may take to join a network, as `hng hub wifi --wait` and the root tool.
pub const WIFI_WAIT: Duration = Duration::from_secs(40);

/// What the last look found.
#[derive(Debug, Clone)]
pub enum Detection {
    /// No Hub on USB (yet).
    Looking,
    /// A Hub answered.
    Found(HubStatus),
    /// A Hub is there, but it cannot be used as things are.
    Problem {
        /// One short line.
        title: &'static str,
        /// What to do, in a sentence or two.
        detail: String,
    },
}

/// Where the Hub is: on USB, or simulated.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Backend {
    Usb,
    Simulated,
}

impl Backend {
    pub fn from_env() -> Self {
        if std::env::var_os("HNG_SIMULATE").is_some_and(|v| v == "1")
            || std::env::args_os().any(|arg| arg == "--preview")
        {
            Self::Simulated
        } else {
            Self::Usb
        }
    }

    /// One look; blocking (a few USB reports), so it runs off the UI thread.
    pub fn look(self) -> Detection {
        match self {
            Self::Usb => look_usb(),
            // HNG_DEMO=connect-none: no Hub ever shows up, for the help that comes after a while;
            // start-unplugged: the start screen with nothing on USB
            Self::Simulated
                if std::env::var("HNG_DEMO")
                    .is_ok_and(|d| d == "connect-none" || d == "start-unplugged") =>
            {
                Detection::Looking
            }
            Self::Simulated if std::env::args_os().any(|arg| arg == "--preview") => {
                Detection::Found(simulated_hub(Some("Home Wi-Fi".to_owned())))
            }
            Self::Simulated => Detection::Found(simulated_hub(None)),
        }
    }

    /// Sends the settings and waits for the Hub's attempt; blocking, up to [`WIFI_WAIT`] and a
    /// little more.
    pub fn set_wifi(
        self,
        credentials: &Credentials,
        _selected: Option<hng_core::hub::unit_id::UnitId>,
    ) -> Result<WifiChange, WifiError> {
        match self {
            #[cfg(not(target_os = "linux"))]
            Self::Usb => wifi::set_over_usb(credentials, WIFI_WAIT, || {}),
            #[cfg(target_os = "linux")]
            Self::Usb => {
                let opened = hng_core::usb::device::open_hub()?;
                let mut client = hng_core::usb::client::Client::new(opened.transport);
                let hub = status::read(opened.model, &mut client)?;
                // Keep this exact handle until the settings have been sent. A Hub
                // swapped after selection must never get the network password.
                if !hub.standard_stock_hub() || hub.unit != _selected {
                    return Err(UsbError::Os {
                        detail: "Could not confirm the selected Hub. Reconnect it and go back to the USB step.".into(),
                    }.into());
                }
                wifi::set(
                    opened.model,
                    &mut client,
                    credentials,
                    WIFI_WAIT,
                    wifi::POLL_INTERVAL,
                    || {},
                )
            }
            Self::Simulated => {
                std::thread::sleep(Duration::from_secs(4));
                Ok(simulated_change(credentials.ssid()))
            }
        }
    }
}

impl Backend {
    /// The Harmony-NG Hubs on the network, by name; blocking, about a second and a half.
    /// Simulated: two made-up Hubs.
    pub fn find_hubs(self) -> Vec<FoundHub> {
        match self {
            Self::Usb => discover::discover(discover::LISTEN),
            Self::Simulated => {
                std::thread::sleep(Duration::from_millis(800));
                let hub = |id: &str, name: &str, last| FoundHub {
                    id: id.to_owned(),
                    name: name.to_owned(),
                    address: std::net::Ipv4Addr::new(192, 168, 1, last),
                    version: Some(crate::install::preview_version().to_owned()),
                    auth: true,
                    ram: hng_core::hub::account::mdns::RamHint::new(
                        if last == 50 { 32 } else { 64 },
                        120,
                    ),
                };
                vec![hub("a1", "Living Room", 50), hub("b2", "Theatre Hub", 51)]
            }
        }
    }

    /// The 2.4 GHz networks near this computer; blocking, a few seconds. Simulated: made-up
    /// neighbours, this computer on a 5 GHz network (`HNG_DEMO=wifi-pick-location`: Windows
    /// without location access).
    pub fn scan_wifi(self) -> Scan {
        match self {
            Self::Usb => wifi_scan::scan(),
            Self::Simulated => {
                std::thread::sleep(Duration::from_millis(1500));
                if std::env::var("HNG_DEMO").is_ok_and(|d| d == "wifi-pick-location") {
                    return Scan::LocationOff;
                }
                let row = |ssid: &str, rssi, security| wifi_scan::Network {
                    ssid: ssid.to_owned(),
                    rssi,
                    security,
                    current: false,
                };
                Scan::Networks {
                    rows: vec![
                        row("MyHomeWiFi", -48, Security::Personal),
                        row("Neighbours", -71, Security::Personal),
                        row("Cafe Guest", -78, Security::Open),
                        row("Upstairs", -62, Security::Wpa3Only),
                    ],
                    own_not_on_2_4: true,
                }
            }
        }
    }
}

/// What the simulated Hub answers to a network: it joins any but one named "…5G…".
pub fn simulated_change(ssid: &str) -> WifiChange {
    let joins = !ssid.contains("5G");
    WifiChange {
        model: Model::Hub,
        system: simulated_hub(None).system,
        requested: ssid.to_owned(),
        outcome: if joins {
            Outcome::Connected
        } else {
            Outcome::Failed
        },
        wifi: simulated_hub(joins.then(|| ssid.to_owned())).wifi,
    }
}

/// The simulated Hub: stock firmware, on `network` or on none (just reset).
pub fn simulated_hub(network: Option<String>) -> HubStatus {
    HubStatus {
        unit: None,
        model: Model::Hub,
        system: System::Stock {
            version: Some("4.15.330".to_owned()),
            skin: Some(106),
        },
        wifi: Some(match network {
            Some(name) => Wifi {
                network: Some(name),
                state: "connected".to_owned(),
                address: Some("192.168.1.50".to_owned()),
                last_error: None,
            },
            None => Wifi {
                network: None,
                state: "inactive".to_owned(),
                address: None,
                last_error: None,
            },
        }),
        ssh_key: None,
    }
}

fn look_usb() -> Detection {
    match status::over_usb() {
        #[cfg(target_os = "linux")]
        Ok(found) if matches!(found.system, System::Stock { .. }) && !found.standard_stock_hub() => Detection::Problem {
            title: "Couldn’t confirm a standard Logitech Hub",
            detail: "Setup needs a standard Hub with a readable factory ID. Connect one Hub directly, wait for it to start and try again. The Pro 2400 uses Ethernet.".to_owned(),
        },
        Ok(found) => Detection::Found(found),
        Err(UsbError::NotFound | UsbError::Gone) => Detection::Looking,
        Err(UsbError::NoAnswer { .. }) => Detection::Problem {
            title: "Hub detected on USB, waiting for a response",
            detail: "Give it a minute to start. If it still does not answer, close other Harmony apps and try a different data cable.".to_owned(),
        },
        Err(UsbError::Busy { .. }) => Detection::Problem {
            title: "The Hub is in use by another program",
            detail: "Close the Logitech Harmony software, or any other Harmony tool, and this \
                     screen carries on by itself."
                .to_owned(),
        },
        Err(UsbError::PermissionDenied { detail }) => Detection::Problem {
            title: "This computer does not let the app use the Hub",
            detail,
        },
        Err(other) => Detection::Problem {
            title: "The Hub did not answer as expected",
            detail: format!("{other}. Unplug it, wait a few seconds and plug it in again."),
        },
    }
}

/// A Wi-Fi failure, in a sentence for the screen.
pub fn wifi_error_text(error: &WifiError) -> String {
    match error {
        WifiError::NotOffered(_) => "This Hub does not take Wi-Fi settings over USB: an older \
                                     Harmony-NG, or its USB setup is turned off in its settings."
            .to_owned(),
        WifiError::Usb(UsbError::NotFound | UsbError::Gone) => {
            "The Hub was unplugged before it answered. Plug it in and try again.".to_owned()
        }
        WifiError::NotJoined { ssid, .. } => format!(
            "The Hub could not join {ssid}. Check the password (letters are case-sensitive) and \
             that it is a 2.4 GHz network."
        ),
        WifiError::Rejected(_) => "The Hub did not take these settings. Check the network name \
                                   and the password, and try again."
            .to_owned(),
        WifiError::Usb(other) => format!("The Hub did not take the settings: {other}."),
    }
}
