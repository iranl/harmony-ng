//! Pairing the Matter bridge (harmony-matter) with Apple Home or Google Home: its codes, the
//! homes it is in, and the QR code to scan.
//!
//! The bridge prints its codes only at its first start, so an app asks the bridge itself
//! (`harmony-matter pairing-code`) over SSH, with the Hub's owner key: [`PAIRING_COMMAND`]. The
//! same command counts the homes (Matter fabrics) the bridge is in, from the files rs-matter keeps
//! for them (`kv/k_0000` to `kv/k_00ff` in its state folder), so an app sees a pairing succeed
//! ([`HOMES_COMMAND`] alone, while it waits). Apple Home may count as two.
//!
//! A bridge in no home accepts a home for 15 minutes after it starts; a restart
//! ([`crate::api::restart`]) opens that window again, with the same code. A bridge already in a
//! home takes another only from that home app's own pairing mode.

mod setup_text;
pub use setup_text::{checked_manual, decode_bridge};

/// The bridge's plugin id, as the catalog names it.
pub const MATTER_ID: &str = "harmony-matter";

/// The bridge's state folder on the Hub (`HARMONY_PLUGIN_DATA`), as a literal for `concat!`.
macro_rules! state {
    () => {
        "/data/harmony/plugin-data/harmony-matter"
    };
}

/// The homes: rs-matter's files `kv/k_0000` to `kv/k_00ff`, one per fabric, less the bridge's
/// own controller fabric (made when it pairs a Rocker switch, its index in `controller.json`).
macro_rules! homes {
    () => {
        concat!(
            "n=$(ls ",
            state!(),
            "/kv 2>/dev/null | grep -c '^k_00'); ",
            "grep -Eq '\"fab_idx\": *[0-9]' ",
            state!(),
            "/controller.json 2>/dev/null && n=$((n-1)); ",
            "echo \"homes: $n\""
        )
    };
}

// A saved code and saved fabrics survive a bridge crash. Check the actual listener before
// reporting either. Linux exposes UDP 5540 as 15A4. Ignore loopback, tentative addresses
// and addresses that failed duplicate address detection.
macro_rules! ready {
    () => {
        r#"if ! test -r /proc/net/if_inet6 || ! awk '$6!="lo" && $5!~/[4567cdef][[:xdigit:]]$/ && $5!~/[89abcdef]$/ {up=1} END {exit !up}' /proc/net/if_inet6; then
    echo 'bridge: no-ipv6'; exit 0
fi
ready=
for pid in $(pidof harmony-matter); do
    [ "$(readlink /proc/$pid/exe)" = /data/harmony/plugins/harmony-matter/bin/harmony-matter ] || continue
    for inode in $(awk '$2 ~ /:15A4$/ {print $10}' /proc/net/udp6); do
        if ls -l /proc/$pid/fd | grep -Fq "socket:[$inode]"; then ready=yes; break; fi
    done
done
if [ -z "$ready" ]; then echo 'bridge: offline'; exit 0; fi
"#
    };
}

/// Why a Hub with the plugin installed cannot yet pair.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Blocked {
    NoIpv6,
    Offline,
}

/// Over SSH: the bridge's codes (`Manual pairing code: …`, `QR code text: MT:…`) and the homes it
/// is in (`homes: N`). Read with [`pairing`]. It changes nothing on the Hub (the bridge makes its
/// passcode file if it has none yet, as at its first start).
pub const PAIRING_COMMAND: &str = concat!(
    ready!(),
    homes!(),
    // Once commissioned, only an existing controller can open multi-admin pairing.
    // Do not even request the initial setup secret for a commissioned bridge.
    "; [ \"$n\" = 0 ] || exit 0; ",
    "/data/harmony/plugins/harmony-matter/bin/harmony-matter pairing-code --state-dir ",
    state!(),
    " 2>/dev/null | grep -E 'Manual pairing code:|QR code text:'"
);

/// Over SSH: only the homes the bridge is in (`homes: N`), for polling. Read with [`pairing`].
pub const HOMES_COMMAND: &str = concat!(ready!(), homes!());

/// What the commands tell.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Pairing {
    pub blocked: Option<Blocked>,
    /// The 11-digit manual pairing code, shown as `1234-567-8901`.
    pub manual: Option<String>,
    /// The QR code's text, `MT:…`.
    pub qr: Option<String>,
    /// The homes (Matter fabrics) the bridge is in.
    pub homes: Option<u32>,
}

/// Reads the output of [`PAIRING_COMMAND`] or [`HOMES_COMMAND`].
pub fn pairing(output: &str) -> Pairing {
    let mut found = Pairing::default();
    for line in output.lines() {
        let line = line.trim();
        if let Some(reason) = line.strip_prefix("bridge: ") {
            return Pairing {
                blocked: Some(if reason == "no-ipv6" {
                    Blocked::NoIpv6
                } else {
                    Blocked::Offline
                }),
                ..Pairing::default()
            };
        }
        if let Some(code) = line.strip_prefix("Manual pairing code:") {
            found.manual = manual_code(code.trim());
        } else if let Some(text) = line.strip_prefix("QR code text:") {
            let text = text.trim();
            let ok = text.len() > 3
                && text.starts_with("MT:")
                && text[3..]
                    .chars()
                    .all(|c| c.is_ascii_digit() || c.is_ascii_uppercase() || c == '-' || c == '.');
            if ok {
                found.qr = Some(text.to_owned());
            }
        } else if let Some(n) = line.strip_prefix("homes:") {
            found.homes = n.trim().parse().ok();
        }
    }
    if found.homes != Some(0) {
        found.manual = None;
        found.qr = None;
    }
    found
}

/// An 11-digit manual code, with or without dashes, shown as `1234-567-8901`.
pub fn manual_code(text: &str) -> Option<String> {
    let digits: String = text.chars().filter(|c| *c != '-' && *c != ' ').collect();
    (digits.len() == 11 && digits.chars().all(|c| c.is_ascii_digit()))
        .then(|| format!("{}-{}-{}", &digits[..4], &digits[4..7], &digits[7..]))
}

/// How the pairing stands, from the homes when the screen opened and now.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Status {
    /// Not known yet (no answer from the Hub).
    Unknown,
    /// In no home: it takes one with the code, for 15 minutes after it starts.
    Waiting,
    /// It joined a home while the screen was open.
    JustPaired,
    /// It was in a home already: another needs that home app's pairing mode.
    AlreadyPaired,
}

/// The status from the homes counted when the screen opened (`before`) and now.
pub fn status(before: Option<u32>, now: Option<u32>) -> Status {
    match (before, now) {
        (_, None) => Status::Unknown,
        (Some(b), Some(n)) if n > b => Status::JustPaired,
        (None, Some(n)) | (Some(_), Some(n)) if n == 0 => Status::Waiting,
        _ => Status::AlreadyPaired,
    }
}

/// A QR code to draw: `size` × `size` modules, dark where `true`, row by row. Draw it dark on
/// white with a light border of at least 4 modules, or phones may not read it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Qr {
    pub size: usize,
    pub dark: Vec<bool>,
}

impl Qr {
    pub fn is_dark(&self, x: usize, y: usize) -> bool {
        self.dark[y * self.size + x]
    }
}

/// The QR code of a pairing text (`MT:…`), at the error correction the Matter apps use.
pub fn qr(text: &str) -> Option<Qr> {
    let code = qrcodegen::QrCode::encode_text(text, qrcodegen::QrCodeEcc::Medium).ok()?;
    let size = usize::try_from(code.size()).ok()?;
    let mut dark = Vec::with_capacity(size * size);
    for y in 0..code.size() {
        for x in 0..code.size() {
            dark.push(code.get_module(x, y));
        }
    }
    Some(Qr { size, dark })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_commands_name_the_bridges_files() {
        assert!(crate::built_in()
            .iter()
            .any(|o| o.id == MATTER_ID && o.pairing == Some(crate::Pairing::Matter)));
        assert!(PAIRING_COMMAND.starts_with(ready!()));
        assert!(HOMES_COMMAND.starts_with(ready!()));
        assert!(PAIRING_COMMAND.contains(
            "/data/harmony/plugins/harmony-matter/bin/harmony-matter pairing-code --state-dir \
             /data/harmony/plugin-data/harmony-matter 2>/dev/null"
        ));
        let (before, _) = PAIRING_COMMAND.split_once(" pairing-code ").unwrap();
        assert!(before.contains(homes!()));
        assert!(before.contains("[ \"$n\" = 0 ] || exit 0"));
        assert!(HOMES_COMMAND.contains("/data/harmony/plugin-data/harmony-matter/kv "));
        assert!(HOMES_COMMAND.contains("/data/harmony/plugin-data/harmony-matter/controller.json"));
    }

    #[test]
    fn a_stopped_bridge_never_offers_cached_pairing_data() {
        for (line, reason) in [
            ("bridge: no-ipv6", Blocked::NoIpv6),
            ("bridge: offline", Blocked::Offline),
        ] {
            let out = format!("homes: 2\nManual pairing code: 34970112332\n{line}\nhomes: 3");
            assert_eq!(
                pairing(&out),
                Pairing {
                    blocked: Some(reason),
                    ..Pairing::default()
                }
            );
        }
    }

    #[test]
    fn the_codes_and_homes_are_read() {
        let out = "Manual pairing code: 34970112332\nQR code text:        MT:Y.K9042C00KA0648G00\nhomes: 0\n";
        let p = pairing(out);
        assert_eq!(p.manual.as_deref(), Some("3497-011-2332"));
        assert_eq!(p.qr.as_deref(), Some("MT:Y.K9042C00KA0648G00"));
        assert_eq!(p.homes, Some(0));
        assert_eq!(pairing("homes: 3").homes, Some(3));
        assert_eq!(pairing("").homes, None);
        assert_eq!(pairing("QR code text: not a code").qr, None);
        assert_eq!(
            manual_code("3497-011-2332").as_deref(),
            Some("3497-011-2332")
        );
        assert_eq!(manual_code("123"), None);
    }

    #[test]
    fn a_paired_or_unknown_bridge_never_returns_the_initial_secret() {
        for tail in ["homes: 1", "homes: 2", "homes: -1", ""] {
            let output = format!("Manual pairing code: 34970112332\nQR code text: MT:TEST\n{tail}");
            let result = pairing(&output);
            assert!(result.manual.is_none() && result.qr.is_none());
        }
    }

    #[test]
    fn the_status_follows_the_homes() {
        assert_eq!(status(Some(0), Some(0)), Status::Waiting);
        assert_eq!(status(Some(0), Some(1)), Status::JustPaired);
        assert_eq!(status(Some(2), Some(3)), Status::JustPaired);
        assert_eq!(status(Some(2), Some(2)), Status::AlreadyPaired);
        assert_eq!(status(None, Some(0)), Status::Waiting);
        assert_eq!(status(None, Some(2)), Status::AlreadyPaired);
        assert_eq!(status(Some(0), None), Status::Unknown);
    }

    #[test]
    fn a_pairing_text_makes_a_qr_code() {
        let q = qr("MT:Y.K9042C00KA0648G00").unwrap();
        assert!(q.size >= 21 && q.size % 4 == 1, "{}", q.size);
        assert_eq!(q.dark.len(), q.size * q.size);
        // the finder pattern's corner
        assert!(q.is_dark(0, 0) && q.is_dark(6, 6) && !q.is_dark(7, 7));
    }
}
