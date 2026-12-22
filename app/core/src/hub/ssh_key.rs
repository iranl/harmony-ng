//! `hng hub ssh-key`: install an SSH public key on a Harmony-NG Hub over USB.
//!
//! Ported from `set_ssh_key` in `tools/set_wifi_usb.py`. Harmony-NG's USB
//! service (`payload/source/usb_wifi.c`) installs one Ed25519 key when the Hub
//! has none, or replaces one installed over USB since the Hub started; it
//! refuses any other case, so a key over USB can never take over a Hub that
//! already has an owner. A stock Hub gets its key when it is rooted instead.
//!
//! The key is checked here as the Hub checks it (one `ssh-ed25519` line, a
//! 51-byte blob with the Ed25519 header, under 512 bytes), so a wrong file is
//! caught before anything is sent.

use base64::Engine as _;
use serde::Serialize;

use super::status::{self, System, SSH_KEY};
use crate::output::Output;
use crate::usb::client::{Client, CountWidth, Transport, WriteOptions};
use crate::usb::device::{self, Model};
use crate::usb::UsbError;

/// The start of an Ed25519 public key blob: the length-prefixed name and the
/// length of the 32-byte key.
const ED25519_HEADER: &[u8; 19] = b"\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20";

/// The Hub refuses a key line of this length or more.
const MAX_LINE: usize = 512;

/// A checked `ssh-ed25519` public key line.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PublicKey(String);

/// Why a key file was not accepted.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum InvalidKey {
    /// Empty, or more than one line.
    #[error("the file must hold one SSH public key on a single line")]
    NotOneLine,
    /// Another key type: Dropbear on the Hub takes Ed25519 keys only.
    #[error("only ssh-ed25519 keys are supported (Dropbear on the Hub accepts Ed25519 only)")]
    NotEd25519,
    /// The key data is not a valid Ed25519 key.
    #[error("this is not a valid ssh-ed25519 public key")]
    Malformed,
    /// Longer than the Hub accepts.
    #[error("the key line is longer than {MAX_LINE} bytes")]
    TooLong,
    /// A private key was given instead of the public one.
    #[error("this is a private key: give the public key (the .pub file)")]
    PrivateKey,
}

impl PublicKey {
    /// Checks the text of a `.pub` file.
    pub fn parse(text: &str) -> Result<Self, InvalidKey> {
        if text.contains("PRIVATE KEY") {
            return Err(InvalidKey::PrivateKey);
        }
        let line = text.trim();
        if line.is_empty() || line.contains(['\n', '\r', '\0']) {
            return Err(InvalidKey::NotOneLine);
        }
        if line.len() + 1 >= MAX_LINE {
            return Err(InvalidKey::TooLong);
        }
        let rest = if let Some(rest) = line.strip_prefix("ssh-ed25519 ") {
            if rest.starts_with(char::is_whitespace) {
                return Err(InvalidKey::Malformed);
            }
            rest
        } else if line == "ssh-ed25519"
            || line
                .strip_prefix("ssh-ed25519")
                .is_some_and(|r| r.starts_with(char::is_whitespace))
        {
            return Err(InvalidKey::Malformed);
        } else {
            return Err(InvalidKey::NotEd25519);
        };
        let b64 = rest.split([' ', '\t']).next().unwrap_or("");
        let blob = base64::engine::general_purpose::STANDARD
            .decode(b64)
            .map_err(|_| InvalidKey::Malformed)?;
        if blob.len() != 51 || !blob.starts_with(ED25519_HEADER) {
            return Err(InvalidKey::Malformed);
        }
        Ok(Self(line.to_owned()))
    }

    /// The whole key line: type, key and comment.
    pub fn line(&self) -> &str {
        &self.0
    }

    /// The comment after the key, usually `user@computer`, if any.
    pub fn comment(&self) -> Option<&str> {
        let after_type = self.0.strip_prefix("ssh-ed25519")?.trim_start();
        let (_, comment) = after_type.split_once(char::is_whitespace)?;
        let comment = comment.trim();
        (!comment.is_empty()).then_some(comment)
    }
}

/// The result of `hng hub ssh-key`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct KeyInstalled {
    /// The model, by its USB product id.
    pub model: Model,
    /// The Hub's address, when it is on Wi-Fi: where to connect.
    pub address: Option<String>,
}

/// Why a key was not installed.
#[derive(Debug, thiserror::Error)]
pub enum KeyError {
    /// A stock Hub: the key comes with the root.
    #[error(
        "this Hub runs the stock firmware: it gets its SSH key when it is rooted, not over USB \
         setup"
    )]
    Stock,
    /// The Hub refused the key: it has one already, or USB setup is off.
    #[error(
        "the Hub refused the key ({0}): it already has an SSH key (log in with that key, or \
         replace it over SSH), or its USB setup is turned off in its settings"
    )]
    Refused(UsbError),
    /// The Hub took the key but does not report one afterwards.
    #[error("the Hub took the key but does not report one installed")]
    NotInstalled,
    /// USB failed.
    #[error(transparent)]
    Usb(#[from] UsbError),
}

/// Opens the first Hub on USB and installs the key.
pub fn install_over_usb(key: &PublicKey) -> Result<KeyInstalled, KeyError> {
    let opened = device::open_hub()?;
    install(opened.model, &mut Client::new(opened.transport), key)
}

/// Installs the key through a client, then checks that the Hub reports one.
pub fn install<T: Transport>(
    model: Model,
    client: &mut Client<T>,
    key: &PublicKey,
) -> Result<KeyInstalled, KeyError> {
    let before = status::read(model, client)?;
    if matches!(before.system, System::Stock { .. }) {
        return Err(KeyError::Stock);
    }

    let line = format!("{}\n", key.0);
    // as tools/set_wifi_usb.py: one burst, the count as a byte
    let options = WriteOptions {
        reports_per_burst: 50,
        count: CountWidth::Byte,
        ..WriteOptions::default()
    };
    match client.write_file(SSH_KEY, line.as_bytes(), options) {
        Ok(()) => {}
        Err(refused @ UsbError::Refused { .. }) => return Err(KeyError::Refused(refused)),
        Err(other) => return Err(other.into()),
    }

    if status::ssh_key_present(client)? != Some(true) {
        return Err(KeyError::NotInstalled);
    }
    Ok(KeyInstalled {
        model,
        address: before
            .wifi
            .filter(|w| w.is_connected())
            .and_then(|w| w.address),
    })
}

impl Output for KeyInstalled {
    fn render_text(&self) -> String {
        let mut text = format!("SSH key installed on the {}.", self.model.name());
        if let Some(address) = &self.address {
            text.push_str(&format!(
                "\nLog in with: ssh -i <your private key> root@{address}"
            ));
        }
        text
    }
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::time::Duration;

    use super::*;
    use crate::usb::client::fake::FakeHub;
    use crate::usb::client::Timeouts;

    /// A real key's shape: the header and 32 key bytes, base64.
    fn key_line(comment: &str) -> String {
        let mut blob = ED25519_HEADER.to_vec();
        blob.extend_from_slice(&[7u8; 32]);
        let b64 = base64::engine::general_purpose::STANDARD.encode(blob);
        format!("ssh-ed25519 {b64} {comment}")
    }

    const NG_WIFI: &[u8] =
        b"ssid,Home\nconnect_status,connected\nip_address,192.168.1.20\nfirmware,harmony-ng\n";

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

    fn ng_hub() -> FakeHub {
        let mut hub = FakeHub::with_file("/sys/wifi/connect", NG_WIFI);
        hub.files.insert(SSH_KEY.into(), b"present,0\n".to_vec());
        hub.on_written = Some(Box::new(
            |path: &str, _: &[u8], files: &mut BTreeMap<String, Vec<u8>>| {
                if path == SSH_KEY {
                    files.insert(SSH_KEY.into(), b"present,1\n".to_vec());
                }
            },
        ));
        hub
    }

    #[test]
    fn a_valid_key_is_accepted_with_its_comment() {
        let key = PublicKey::parse(&format!("{}\n", key_line("me@laptop"))).unwrap();
        assert_eq!(key.comment(), Some("me@laptop"));
        let key_with_spaces =
            PublicKey::parse(&format!("{}   me@laptop  extra", key_line("").trim_end())).unwrap();
        assert_eq!(key_with_spaces.comment(), Some("me@laptop  extra"));
        assert_eq!(PublicKey::parse(&key_line("")).unwrap().comment(), None);

        let b64 = key_line("").split_whitespace().nth(1).unwrap().to_owned();
        assert_eq!(
            PublicKey(format!("ssh-ed25519  {b64} me")).comment(),
            Some("me")
        );
    }

    #[test]
    fn wrong_key_files_are_refused_before_usb() {
        use InvalidKey::*;
        let b64 = key_line("").split_whitespace().nth(1).unwrap().to_owned();
        assert_eq!(PublicKey::parse(""), Err(NotOneLine));
        assert_eq!(
            PublicKey::parse(&format!("{}\n{}", key_line("a"), key_line("b"))),
            Err(NotOneLine)
        );
        assert_eq!(
            PublicKey::parse("ssh-rsa AAAAB3NzaC1yc2E= me"),
            Err(NotEd25519)
        );
        assert_eq!(
            PublicKey::parse(&format!("ssh-ed25519-cert-v01@openssh.com {b64}")),
            Err(NotEd25519)
        );
        assert_eq!(
            PublicKey::parse(&format!("ssh-ed25519\t{b64} me")),
            Err(Malformed)
        );
        assert_eq!(
            PublicKey::parse(&format!("ssh-ed25519  {b64} me")),
            Err(Malformed)
        );
        assert_eq!(PublicKey::parse("ssh-ed25519"), Err(Malformed));
        assert_eq!(PublicKey::parse("ssh-ed25519 !!!notbase64"), Err(Malformed));
        assert_eq!(PublicKey::parse("ssh-ed25519 AAAA"), Err(Malformed));
        assert_eq!(
            PublicKey::parse("-----BEGIN OPENSSH PRIVATE KEY-----\nb3Bl\n"),
            Err(PrivateKey)
        );
        assert_eq!(PublicKey::parse(&key_line(&"c".repeat(500))), Err(TooLong));
    }

    #[test]
    fn the_key_is_installed_and_checked() {
        let key = PublicKey::parse(&key_line("me@laptop")).unwrap();
        let mut client = client(ng_hub());
        let installed = install(Model::Hub, &mut client, &key).unwrap();
        assert_eq!(installed.address.as_deref(), Some("192.168.1.20"));
        assert_eq!(
            client.transport_ref().written.get(SSH_KEY),
            Some(&format!("{}\n", key_line("me@laptop")).into_bytes())
        );
        assert!(installed.render_text().contains("root@192.168.1.20"));
    }

    #[test]
    fn a_hub_that_has_a_key_refuses_another() {
        let key = PublicKey::parse(&key_line("x")).unwrap();
        let mut hub = ng_hub();
        hub.refuse.insert(0x03, 0x0B);
        assert!(matches!(
            install(Model::Hub, &mut client(hub), &key),
            Err(KeyError::Refused(_))
        ));
    }

    #[test]
    fn a_key_the_hub_does_not_report_afterwards_is_not_installed() {
        let key = PublicKey::parse(&key_line("x")).unwrap();
        let mut hub = ng_hub();
        hub.on_written = None;
        assert!(matches!(
            install(Model::Hub, &mut client(hub), &key),
            Err(KeyError::NotInstalled)
        ));
    }

    #[test]
    fn a_stock_hub_gets_its_key_from_the_root() {
        let key = PublicKey::parse(&key_line("x")).unwrap();
        let mut hub = FakeHub::with_file(
            "/sys/wifi/connect",
            b"ssid,Home\nconnect_status,connected\n",
        );
        hub.files.insert(
            "/sys/sysinfo".into(),
            b"fw_ver,4.15.600\nskin,97\n".to_vec(),
        );
        let mut client = client(hub);
        assert!(matches!(
            install(Model::Hub, &mut client, &key),
            Err(KeyError::Stock)
        ));
        assert!(client.transport_ref().written.is_empty());
    }
}
