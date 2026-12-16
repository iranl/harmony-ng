//! Discovery of Harmony-NG Hubs on the local network, over mDNS / DNS-SD.
//!
//! A Hub on Harmony-NG advertises [`SERVICE_TYPE`] (`docs/API.md`, 1.11): an
//! SRV record to `harmony-ng-<unit id>.local.` on port 8089, an A record (IPv4
//! only) and a TXT record whose `id` is the Hub's unit id. A Hub is identified
//! by that `id`, never by its instance name or host name, which follow its name
//! and change on a name conflict. A stock Hub advertises nothing here.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::io;
use std::net::IpAddr;
use std::time::{Duration, Instant};

use mdns_sd::{instance_name_unescaped, IfKind, ResolvedService, ServiceDaemon, ServiceEvent};
use serde::Serialize;

use crate::error::Error;
use crate::output::Output;

/// The DNS-SD service type a Harmony-NG Hub advertises.
pub const SERVICE_TYPE: &str = "_harmony-ng._tcp.local.";

/// The Hubs that answered a [`discover`], sorted by name, then unit id.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Discovery {
    /// One entry per advertised instance.
    pub hubs: Vec<DiscoveredHub>,
}

/// A Hub as its mDNS records describe it.
///
/// The TXT keys of `docs/API.md` 1.11 fill the typed fields; a key this
/// version does not know, or a known one whose value it cannot read, goes to
/// [`other_txt`](Self::other_txt), so a newer firmware's keys are kept rather
/// than refused.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct DiscoveredHub {
    /// The unit id (TXT `id`): the key of the Hub's host key, journals and
    /// backups. `None` only when the answer leaves it out, which the Hub's
    /// own responder never does.
    pub unit_id: Option<String>,
    /// The name to show: TXT `name` (the Hub's `hub_name`), else the instance
    /// name.
    pub name: String,
    /// The DNS-SD instance, as `Living Room._harmony-ng._tcp.local.`.
    pub instance: String,
    /// The host of the SRV record, as `harmony-ng-<unit id>.local.`.
    pub host: String,
    /// The port of the Hub's HTTP API (8089).
    pub port: u16,
    /// The host's addresses, IPv4 first.
    pub addresses: Vec<IpAddr>,
    /// The firmware version (TXT `ver`).
    pub firmware_version: Option<String>,
    /// The API version (TXT `api`).
    pub api_version: Option<u32>,
    /// Whether the Hub's API asks for a login (TXT `auth`).
    pub auth: Option<bool>,
    /// Whether MQTT is on (TXT `mqtt`).
    pub mqtt: Option<bool>,
    /// The MQTT base topic (TXT `topic`, only when MQTT is on).
    pub mqtt_topic: Option<String>,
    /// Whether the Logitech protocol shim is on (TXT `legacy`).
    pub legacy: Option<bool>,
    /// The other TXT entries, keys as sent; a key without a value has an
    /// empty one, and bytes that are not UTF-8 read as U+FFFD.
    pub other_txt: BTreeMap<String, String>,
}

/// Browses the local network for Hubs during `wait`, then returns those that
/// answered and did not say goodbye since.
///
/// It always takes the whole of `wait`: mDNS has no last answer. Only IPv4
/// interfaces are queried, the only ones the Hub's responder listens on.
/// mdns-sd reports a goodbye about a second after it comes, so a Hub that
/// leaves, or is renamed, in the last second is still listed (twice, for a
/// rename).
pub fn discover(wait: Duration) -> Result<Discovery, Error> {
    let daemon = ServiceDaemon::new().map_err(|error| mdns_error("start mDNS", error))?;
    let hubs = browse(&daemon, wait);
    // An error only says the daemon's thread has stopped already.
    let _ = daemon.shutdown();

    Ok(Discovery { hubs: hubs? })
}

fn browse(daemon: &ServiceDaemon, wait: Duration) -> Result<Vec<DiscoveredHub>, Error> {
    daemon
        .disable_interface(IfKind::IPv6)
        .map_err(|error| mdns_error("leave out the IPv6 interfaces", error))?;
    let events = daemon
        .browse(SERVICE_TYPE)
        .map_err(|error| mdns_error("browse for Hubs", error))?;

    let deadline = Instant::now() + wait;
    let mut found = HashMap::new();
    while let Ok(event) = events.recv_deadline(deadline) {
        match event {
            ServiceEvent::ServiceResolved(service) => {
                found.insert(
                    service.fullname.clone(),
                    DiscoveredHub::from_service(&service),
                );
            }
            ServiceEvent::ServiceRemoved(_, fullname) => {
                found.remove(&fullname);
            }
            _ => {}
        }
    }

    let mut hubs: Vec<_> = found.into_values().collect();
    hubs.sort_by(|a, b| (&a.name, &a.unit_id).cmp(&(&b.name, &b.unit_id)));
    Ok(hubs)
}

fn mdns_error(action: &str, error: mdns_sd::Error) -> Error {
    Error::io(
        format_args!("mDNS discovery: cannot {action}"),
        io::Error::other(error.to_string()),
    )
}

impl Output for Discovery {
    /// One block per Hub, separated by an empty line; a value the answer left
    /// out has no line. Every text from the network goes through [`shown`].
    fn render_text(&self) -> String {
        if self.hubs.is_empty() {
            return "no Harmony-NG Hub answered (a Hub on stock firmware or with \
                    mDNS off does not advertise itself)"
                .to_owned();
        }
        let blocks: Vec<_> = self.hubs.iter().map(DiscoveredHub::render_text).collect();
        blocks.join("\n\n")
    }
}

impl DiscoveredHub {
    fn from_service(service: &ResolvedService) -> Self {
        let mut hub = Self {
            unit_id: None,
            name: String::new(),
            instance: service.fullname.clone(),
            host: service.host.clone(),
            port: service.port,
            addresses: service
                .addresses
                .iter()
                .map(|address| address.to_ip_addr())
                .collect::<BTreeSet<_>>()
                .into_iter()
                .collect(),
            firmware_version: None,
            api_version: None,
            auth: None,
            mqtt: None,
            mqtt_topic: None,
            legacy: None,
            other_txt: BTreeMap::new(),
        };

        // TXT keys are case-insensitive, and the first of two equal keys
        // counts (RFC 6763, 6.4): mdns-sd has dropped the second already.
        for property in service.txt_properties.iter() {
            let value = String::from_utf8_lossy(property.val().unwrap_or_default());
            let read = match property.key().to_ascii_lowercase().as_str() {
                "id" => store(&mut hub.unit_id, text(&value)),
                "ver" => store(&mut hub.firmware_version, text(&value)),
                "topic" => store(&mut hub.mqtt_topic, text(&value)),
                "name" => store(&mut hub.name, value.to_string()),
                "api" => parsed(&mut hub.api_version, value.parse().ok()),
                "auth" => parsed(&mut hub.auth, flag(&value)),
                "mqtt" => parsed(&mut hub.mqtt, flag(&value)),
                "legacy" => parsed(&mut hub.legacy, flag(&value)),
                _ => false,
            };
            if !read {
                hub.other_txt
                    .insert(property.key().to_owned(), value.into_owned());
            }
        }

        // An empty `hub_name` advertises as "Harmony Hub" with an empty TXT `name`.
        if hub.name.is_empty() {
            hub.name = instance_name_unescaped(&service.fullname);
        }
        hub
    }

    fn render_text(&self) -> String {
        let addresses: Vec<_> = self.addresses.iter().map(IpAddr::to_string).collect();
        let on_off = |on: bool| if on { "on" } else { "off" };
        let details: Vec<_> = [
            self.unit_id
                .as_ref()
                .map(|id| format!("unit id: {}", shown(id))),
            Some(format!("addresses: {}", addresses.join(", "))),
            Some(format!("port: {}", self.port)),
            Some(format!("host: {}", shown(&self.host))),
            self.firmware_version
                .as_ref()
                .map(|version| format!("firmware: {}", shown(version))),
            self.api_version.map(|api| format!("API version: {api}")),
            self.auth.map(|auth| format!("login: {}", on_off(auth))),
            self.mqtt.map(|mqtt| match &self.mqtt_topic {
                Some(topic) if mqtt => format!("MQTT: on, topic {}", shown(topic)),
                _ => format!("MQTT: {}", on_off(mqtt)),
            }),
            self.legacy
                .map(|legacy| format!("Logitech protocol: {}", on_off(legacy))),
        ]
        .into_iter()
        .flatten()
        .chain(
            self.other_txt
                .iter()
                .map(|(key, value)| format!("{}: {}", shown(key), shown(value))),
        )
        .collect();

        format!("{}\n  {}", shown(&self.name), details.join("\n  "))
    }
}

/// Stores a value that always reads, as a text one: empty is absent.
fn store<T>(field: &mut T, value: T) -> bool {
    *field = value;
    true
}

/// Stores a value that parsed; returns `false`, leaving the field, when it
/// did not.
fn parsed<T>(field: &mut Option<T>, value: Option<T>) -> bool {
    let read = value.is_some();
    if read {
        *field = value;
    }
    read
}

/// A text from the network as the terminal should show it. Any machine on the
/// network can answer for [`SERVICE_TYPE`], so a control character, which
/// could drive the terminal or start a forged line, and a direction mark,
/// which could show the text in another order, are written escaped.
fn shown(text: &str) -> String {
    text.chars()
        .fold(String::with_capacity(text.len()), |mut out, c| {
            if c.is_control() || is_direction_mark(c) {
                out.extend(c.escape_default());
            } else {
                out.push(c);
            }
            out
        })
}

/// The Unicode marks and controls of the bidirectional algorithm (UAX #9).
fn is_direction_mark(c: char) -> bool {
    matches!(
        c,
        '\u{61c}' | '\u{200e}' | '\u{200f}' | '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}'
    )
}

fn text(value: &str) -> Option<String> {
    (!value.is_empty()).then(|| value.to_owned())
}

/// The firmware writes `1` or `0`.
fn flag(value: &str) -> Option<bool> {
    match value {
        "1" => Some(true),
        "0" => Some(false),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use mdns_sd::{ServiceInfo, TxtProperty};
    use serde_json::json;

    use super::*;

    const UNIT_ID: &str = "20140101120000-000001";
    const HOST: &str = "harmony-ng-20140101120000-000001.local.";

    /// A Hub's answer as mdns-sd resolves it: the instance, the A record and
    /// the TXT entries in the order the firmware writes them.
    fn answer(instance: &str, addresses: &str, txt: Vec<TxtProperty>) -> ResolvedService {
        ServiceInfo::new(SERVICE_TYPE, instance, HOST, addresses, 8089, txt)
            .expect("the fixture is a valid service")
            .as_resolved_service()
    }

    fn pairs(txt: &[(&str, &str)]) -> Vec<TxtProperty> {
        txt.iter().map(Into::into).collect()
    }

    /// The TXT record of `tests/test_mdns_packet.c`: MQTT on, with its topic.
    const FIRMWARE_TXT: &[(&str, &str)] = &[
        ("id", UNIT_ID),
        ("ver", "2.2.0"),
        ("api", "2"),
        ("auth", "0"),
        ("mqtt", "1"),
        ("topic", "harmony/hub"),
        ("legacy", "0"),
        ("name", "Test Hub"),
    ];

    fn test_hub() -> DiscoveredHub {
        DiscoveredHub::from_service(&answer("Test Hub", "192.168.1.20", pairs(FIRMWARE_TXT)))
    }

    #[test]
    fn the_firmware_txt_record_fills_every_field() {
        assert_eq!(
            test_hub(),
            DiscoveredHub {
                unit_id: Some(UNIT_ID.to_owned()),
                name: "Test Hub".to_owned(),
                instance: "Test Hub._harmony-ng._tcp.local.".to_owned(),
                host: HOST.to_owned(),
                port: 8089,
                addresses: vec!["192.168.1.20".parse().expect("an address")],
                firmware_version: Some("2.2.0".to_owned()),
                api_version: Some(2),
                auth: Some(false),
                mqtt: Some(true),
                mqtt_topic: Some("harmony/hub".to_owned()),
                legacy: Some(false),
                other_txt: BTreeMap::new(),
            }
        );
    }

    #[test]
    fn keys_of_a_newer_firmware_are_kept_as_sent() {
        // `ram_mb` comes with #598; a key without `=` has no value.
        let mut txt = FIRMWARE_TXT.to_vec();
        txt.push(("ram_mb", "64"));
        let mut properties: Vec<mdns_sd::TxtProperty> = txt.iter().map(Into::into).collect();
        properties.push("beta".into());
        let hub = DiscoveredHub::from_service(
            &ServiceInfo::new(
                SERVICE_TYPE,
                "Test Hub",
                HOST,
                "192.168.1.20",
                8089,
                properties,
            )
            .expect("the fixture is a valid service")
            .as_resolved_service(),
        );

        assert_eq!(hub.unit_id.as_deref(), Some(UNIT_ID));
        assert_eq!(hub.api_version, Some(2));
        assert_eq!(
            hub.other_txt,
            BTreeMap::from([
                ("beta".to_owned(), String::new()),
                ("ram_mb".to_owned(), "64".to_owned()),
            ])
        );
    }

    #[test]
    fn values_that_do_not_read_are_kept_as_text() {
        let hub = DiscoveredHub::from_service(&answer(
            "Test Hub",
            "192.168.1.20",
            pairs(&[
                ("ID", UNIT_ID),
                ("api", "two"),
                ("auth", "yes"),
                ("mqtt", "0"),
            ]),
        ));

        assert_eq!(hub.unit_id.as_deref(), Some(UNIT_ID), "keys ignore case");
        assert_eq!((hub.api_version, hub.auth), (None, None));
        assert_eq!(hub.mqtt, Some(false));
        assert_eq!(
            hub.other_txt,
            BTreeMap::from([
                ("api".to_owned(), "two".to_owned()),
                ("auth".to_owned(), "yes".to_owned()),
            ])
        );
    }

    #[test]
    fn an_empty_or_missing_name_shows_the_instance_name() {
        // An empty `hub_name` advertises as "Harmony Hub", with `name=`.
        let unnamed = answer(
            "Harmony Hub",
            "192.168.1.20",
            pairs(&[("id", UNIT_ID), ("name", "")]),
        );
        let bare = answer("Den", "192.168.1.20", Vec::new());

        assert_eq!(DiscoveredHub::from_service(&unnamed).name, "Harmony Hub");
        let bare = DiscoveredHub::from_service(&bare);
        assert_eq!((bare.name.as_str(), bare.unit_id), ("Den", None));
    }

    #[test]
    fn json_has_one_object_per_hub_with_addresses_sorted() {
        let hub = DiscoveredHub::from_service(&answer(
            "Test Hub",
            "192.168.1.20,10.0.0.5",
            pairs(&FIRMWARE_TXT[..3]),
        ));
        let discovery = Discovery { hubs: vec![hub] };

        let value: serde_json::Value =
            serde_json::from_str(&discovery.render_json().expect("the discovery serializes"))
                .expect("the output is JSON");
        assert_eq!(
            value,
            json!({ "hubs": [{
                "unit_id": UNIT_ID,
                "name": "Test Hub",
                "instance": "Test Hub._harmony-ng._tcp.local.",
                "host": HOST,
                "port": 8089,
                "addresses": ["10.0.0.5", "192.168.1.20"],
                "firmware_version": "2.2.0",
                "api_version": 2,
                "auth": null,
                "mqtt": null,
                "mqtt_topic": null,
                "legacy": null,
                "other_txt": {},
            }]})
        );
    }

    #[test]
    fn text_has_one_block_per_hub() {
        let mut other = test_hub();
        other.name = "Den".to_owned();
        other.mqtt = Some(false);
        other.mqtt_topic = None;
        other.other_txt.insert("ram_mb".to_owned(), "32".to_owned());

        assert_eq!(
            Discovery {
                hubs: vec![test_hub(), other]
            }
            .render_text(),
            format!(
                "Test Hub\n  unit id: {UNIT_ID}\n  addresses: 192.168.1.20\n  port: 8089\n  \
                 host: {HOST}\n  firmware: 2.2.0\n  API version: 2\n  login: off\n  \
                 MQTT: on, topic harmony/hub\n  Logitech protocol: off\n\n\
                 Den\n  unit id: {UNIT_ID}\n  addresses: 192.168.1.20\n  port: 8089\n  \
                 host: {HOST}\n  firmware: 2.2.0\n  API version: 2\n  login: off\n  \
                 MQTT: off\n  Logitech protocol: off\n  ram_mb: 32"
            )
        );
    }

    #[test]
    fn text_escapes_the_control_characters_of_an_answer() {
        let mut forged = test_hub();
        forged.name = "\u{1b}[31mEvil\u{1b}[0m\n  unit id: forged".to_owned();
        forged.mqtt_topic = Some("a\rb".to_owned());
        forged
            .other_txt
            .insert("k\u{7}".to_owned(), "v\tw".to_owned());

        let text = forged.render_text();
        assert!(
            text.starts_with("\\u{1b}[31mEvil\\u{1b}[0m\\n  unit id: forged\n  unit id: "),
            "{text}"
        );
        assert!(text.contains("MQTT: on, topic a\\rb\n"), "{text}");
        assert!(text.ends_with("\n  k\\u{7}: v\\tw"), "{text}");
        assert!(!text.contains(['\u{1b}', '\r', '\t', '\u{7}']), "{text}");
    }

    #[test]
    fn text_escapes_the_direction_marks_of_an_answer() {
        let mut reversed = test_hub();
        reversed.name = "Hub \u{202e}gnp.exe\u{2069}\u{200f}".to_owned();

        assert!(
            reversed
                .render_text()
                .starts_with("Hub \\u{202e}gnp.exe\\u{2069}\\u{200f}\n"),
            "{}",
            reversed.render_text()
        );
    }

    #[test]
    fn text_says_when_no_hub_answered() {
        let text = Discovery { hubs: Vec::new() }.render_text();
        assert!(text.starts_with("no Harmony-NG Hub answered"), "{text}");
    }
}
