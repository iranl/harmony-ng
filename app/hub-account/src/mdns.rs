//! Harmony-NG DNS-SD wire format. The Hub answers questions sent to its own
//! address as well as multicast. See payload/source/hub_mdns.c.
use std::collections::HashMap;
use std::net::{IpAddr, Ipv4Addr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

/// The service the Hub advertises.
pub const SERVICE: &str = "_harmony-ng._tcp.local";

/// A Hub that answered.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FoundHub {
    /// Its factory unit id: the same Hub, whatever its name or address.
    pub id: String,
    /// Its name, as set on the Hub ("Living Room"); "Harmony Hub" when none is set.
    pub name: String,
    pub address: Ipv4Addr,
    /// Its Harmony-NG version.
    pub version: Option<String>,
    /// Sign-in is on.
    pub auth: bool,
    /// Unauthenticated display hint. Never used in target or credential checks.
    pub ram: Option<RamHint>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct RamHint {
    mb: u8,
    expires: Instant,
}

impl RamHint {
    pub fn new(mb: u8, ttl: u32) -> Option<Self> {
        if !matches!(mb, 32 | 64) || ttl == 0 {
            return None;
        }
        // Match the Apple discovery window and respect shorter TXT lifetimes.
        Some(Self {
            mb,
            expires: Instant::now() + Duration::from_secs(ttl.min(60).into()),
        })
    }
    pub fn current(self) -> Option<u8> {
        (Instant::now() < self.expires).then_some(self.mb)
    }
}

impl FoundHub {
    pub fn ram_mb(&self) -> Option<u8> {
        self.ram.and_then(RamHint::current)
    }
    pub fn ram_label(&self) -> &'static str {
        super::ram::label(self.ram_mb())
    }
}

/// The question: a PTR question for [`SERVICE`], asking for a unicast answer.
pub fn question() -> Vec<u8> {
    let mut packet = vec![0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0];
    for label in SERVICE.split('.') {
        packet.push(label.len() as u8);
        packet.extend_from_slice(label.as_bytes());
    }
    packet.push(0);
    packet.extend_from_slice(&12u16.to_be_bytes()); // PTR
    packet.extend_from_slice(&0x8001u16.to_be_bytes()); // IN, unicast answer wanted
    packet
}

/// The Hub an answer describes, if it is one: its TXT record holds an `id`. `from` is the
/// address the answer came from, used when it has no A record.
pub fn read_answer(packet: &[u8], from: Ipv4Addr) -> Option<FoundHub> {
    parse_answer(packet, from, false)
}

// A browse reply can be partial. A credential check requires a fresh,
// unambiguous response from the selected address on the expected service.
fn parse_answer(packet: &[u8], from: Ipv4Addr, directed: bool) -> Option<FoundHub> {
    let count = |at: usize| -> Option<usize> {
        Some(usize::from(u16::from_be_bytes([
            *packet.get(at)?,
            *packet.get(at + 1)?,
        ])))
    };
    // a response (QR bit), not another computer's question
    if packet.get(2)? & 0x80 == 0 {
        return None;
    }
    // A directed credential probe only accepts a complete, successful
    // response. Ordinary discovery remains tolerant of partial replies.
    if directed && (count(2)? & 0x7a0f != 0 || count(6)? == 0) {
        return None;
    }
    let questions = count(4)?;
    let records = count(6)? + count(8)? + count(10)?;
    let mut at = 12;
    for _ in 0..questions {
        at = skip_name(packet, at)? + 4;
    }
    let mut txt: HashMap<String, String> = HashMap::new();
    let mut address = None;
    let mut service_port = None;
    let mut ram = None;
    let mut seen_ram = false;
    let mut txt_records = 0;
    let mut names = RecordNames::default();
    for _ in 0..records {
        let owner = at;
        at = skip_name(packet, at)?;
        let kind = count(at)?;
        let length = count(at + 8)?;
        let data = packet.get(at + 10..at + 10 + length)?;
        if directed && matches!(kind, 1 | 12 | 16 | 33) {
            // Ignore only the mDNS cache-flush bit on an Internet record.
            if count(at + 2)? & 0x7fff != 1 || packet.get(at + 4..at + 8)? == [0; 4] {
                return None;
            }
            names.record(packet, owner, kind, at + 10, length)?;
        }
        match kind {
            33 if directed => {
                if service_port.is_some() || length < 7 {
                    return None;
                }
                service_port = Some(u16::from_be_bytes([data[4], data[5]]));
            }
            16 => {
                txt_records += 1;
                let mut rest = data;
                while let [len, tail @ ..] = rest {
                    let len = usize::from(*len);
                    let Some(item) = tail.get(..len) else {
                        if directed {
                            return None;
                        }
                        ram = None;
                        break;
                    };
                    // Read the raw item before UTF-8 decoding. Duplicate keys, even
                    // with different case or malformed bytes, invalidate only the hint.
                    if item
                        .split(|b| *b == b'=')
                        .next()?
                        .eq_ignore_ascii_case(b"ram_mb")
                    {
                        let ttl = u32::from_be_bytes(packet.get(at + 4..at + 8)?.try_into().ok()?);
                        ram = match (seen_ram, item) {
                            (false, b"ram_mb=32") => RamHint::new(32, ttl),
                            (false, b"ram_mb=64") => RamHint::new(64, ttl),
                            _ => None,
                        };
                        seen_ram = true;
                    } else if let Ok(item) = std::str::from_utf8(item) {
                        if let Some((key, value)) = item.split_once('=') {
                            if directed && matches!(key, "id" | "auth") && txt.contains_key(key) {
                                return None;
                            }
                            txt.insert(key.to_owned(), value.to_owned());
                        }
                    }
                    rest = &tail[len..];
                }
            }
            1 if length == 4 => {
                if directed && address.is_some() {
                    return None;
                }
                address = Some(Ipv4Addr::new(data[0], data[1], data[2], data[3]))
            }
            _ => {}
        }
        at += 10 + length;
    }
    if directed
        && (service_port != Some(super::PORT)
            || address != Some(from)
            || !matches!(txt.get("auth").map(String::as_str), Some("0" | "1")))
    {
        return None;
    }
    let id = txt.remove("id").filter(|id| !id.is_empty())?;
    if directed {
        names.verify(&id)?;
    }
    Some(FoundHub {
        ram: if txt_records == 1 && super::valid_id(&id) {
            ram
        } else {
            None
        },
        id,
        name: txt
            .remove("name")
            .map(|n| n.trim().to_owned())
            .filter(|n| !n.is_empty())
            .unwrap_or_else(|| "Harmony Hub".to_owned()),
        address: address.unwrap_or(from),
        version: txt.remove("ver").filter(|v| !v.is_empty()),
        auth: txt.get("auth").is_some_and(|a| a == "1"),
    })
}

// The Hub emits compressed DNS names. Return the end of the encoded name as
// well as the expanded name so a PTR/SRV cannot run into the next record.
// Only support the Hub's label format, where dots separate labels.
fn dns_name(packet: &[u8], start: usize) -> Option<(String, usize)> {
    let mut text = String::new();
    let mut at = start;
    let mut end = None;
    let mut jumps = 0;
    loop {
        match *packet.get(at)? {
            0 => return Some((text, end.unwrap_or(at + 1))),
            len @ 1..=63 => {
                at += 1;
                let label = packet.get(at..at + usize::from(len))?;
                if !label
                    .iter()
                    .all(|b| b.is_ascii_alphanumeric() || b" -_".contains(b))
                {
                    return None;
                }
                if !text.is_empty() {
                    text.push('.');
                }
                text.push_str(std::str::from_utf8(label).ok()?);
                if text.len() > 253 {
                    return None;
                }
                at += label.len();
            }
            hi @ 0xc0..=0xff => {
                let ptr = usize::from(u16::from_be_bytes([hi & 0x3f, *packet.get(at + 1)?]));
                jumps += 1;
                if jumps > 16 || ptr < 12 || ptr >= at {
                    return None;
                }
                end.get_or_insert(at + 2);
                at = ptr;
            }
            _ => return None,
        }
    }
}

#[derive(Default)]
struct RecordNames {
    instance: Option<String>,
    service: Option<(String, String)>,
    txt: Option<String>,
    address: Option<String>,
}

impl RecordNames {
    fn record(
        &mut self,
        packet: &[u8],
        owner: usize,
        kind: usize,
        start: usize,
        len: usize,
    ) -> Option<()> {
        let (name, _) = dns_name(packet, owner)?;
        let value = |skip: usize| {
            if len <= skip {
                return None;
            }
            let (value, end) = dns_name(packet, start + skip)?;
            (end == start + len).then_some(value)
        };
        match kind {
            12 if self.instance.is_none() && name.eq_ignore_ascii_case(SERVICE) => {
                self.instance = Some(value(0)?)
            }
            33 if self.service.is_none() => self.service = Some((name, value(6)?)),
            16 if self.txt.is_none() => self.txt = Some(name),
            1 if self.address.is_none() && len == 4 => self.address = Some(name),
            _ => return None,
        }
        Some(())
    }

    // Do not combine the ID of one unit with the address of a different
    // unit in a mixed packet. These checks are consistency, not proof of
    // ownership. HTTP and discovery still require a trusted local network.
    fn verify(self, id: &str) -> Option<()> {
        let instance = self.instance?;
        let (label, suffix) = instance.split_once('.')?;
        let (owner, host) = self.service?;
        let expected = super::unit_hostname(id)?;
        (!label.is_empty()
            && suffix.eq_ignore_ascii_case(SERVICE)
            && instance.eq_ignore_ascii_case(&owner)
            && instance.eq_ignore_ascii_case(&self.txt?)
            && host.eq_ignore_ascii_case(&expected)
            && host.eq_ignore_ascii_case(&self.address?))
        .then_some(())
    }
}

/// Past a DNS name at `at`: labels, ending in a zero byte or a two-byte pointer.
fn skip_name(packet: &[u8], mut at: usize) -> Option<usize> {
    loop {
        let len = *packet.get(at)?;
        match len {
            0 => return Some(at + 1),
            l if l & 0xC0 == 0xC0 => return Some(at + 2),
            l => at += 1 + usize::from(l),
        }
    }
}

pub(super) fn checked_answer(buf: &[u8], peer: Ipv4Addr, query_id: [u8; 2]) -> Option<FoundHub> {
    if buf.get(..2)? != query_id {
        return None;
    }
    let hub = parse_answer(buf, peer, true)?;
    (hub.address == peer && super::valid_id(&hub.id)).then_some(hub)
}

/// Verify just the selected peer. No shared browse cache, reverse DNS or
/// broadcasts. A connected UDP socket accepts only the requested IP and port.
/// This distinguishes replacement Hubs on a trusted LAN, not a malicious LAN.
pub(crate) fn identity(ip: IpAddr) -> Option<FoundHub> {
    let IpAddr::V4(ip) = ip else { return None };
    if !super::local(ip.into()) {
        return None;
    }
    let socket = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).ok()?;
    socket.connect(SocketAddrV4::new(ip, 5353)).ok()?;
    socket
        .set_read_timeout(Some(Duration::from_millis(300)))
        .ok()?;
    let id = socket.local_addr().ok()?.port().to_be_bytes();
    let mut packet = question();
    packet[..2].copy_from_slice(&id);
    let mut answer = [0; 2048];
    for _ in 0..2 {
        socket.send(&packet).ok()?;
        if let Ok(n) = socket.recv(&mut answer) {
            return checked_answer(&answer[..n], ip, id);
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    const ID: [u8; 2] = [0x87, 0x54];
    const PEER: Ipv4Addr = Ipv4Addr::new(192, 168, 7, 25);

    fn encoded(name: &str) -> Vec<u8> {
        let mut bytes = Vec::new();
        for label in name.split('.') {
            bytes.push(label.len() as u8);
            bytes.extend_from_slice(label.as_bytes());
        }
        bytes.push(0);
        bytes
    }

    fn answer(txt: &[&str], port: u16) -> Vec<u8> {
        let mut msg = vec![ID[0], ID[1], 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 3];
        let mut record = |name: &str, kind: u16, data: &[u8]| {
            msg.extend(encoded(name));
            msg.extend_from_slice(&kind.to_be_bytes());
            msg.extend_from_slice(&[0, 1, 0, 0, 0, 30]);
            msg.extend_from_slice(&(data.len() as u16).to_be_bytes());
            msg.extend_from_slice(data);
        };
        let instance = format!("Room.{SERVICE}");
        let id = txt
            .iter()
            .find_map(|s| s.strip_prefix("id="))
            .unwrap_or("none");
        let host = format!("harmony-ng-{id}.local");
        record(SERVICE, 12, &encoded(&instance));
        let [hi, lo] = port.to_be_bytes();
        let mut srv = vec![0, 0, 0, 0, hi, lo];
        srv.extend(encoded(&host));
        record(&instance, 33, &srv);
        let mut body = Vec::new();
        for item in txt {
            body.push(item.len() as u8);
            body.extend_from_slice(item.as_bytes());
        }
        record(&instance, 16, &body);
        record(&host, 1, &PEER.octets());
        msg
    }

    #[test]
    fn capacity_is_optional_exact_fresh_and_never_changes_credential_selection() {
        for (item, expected) in [
            ("ram_mb=32", Some(32)),
            ("ram_mb=64", Some(64)),
            ("ram_mb=0", None),
            ("ram_mb=032", None),
            ("ram_mb=64 ", None),
            ("RAM_MB=64", None),
            ("ram_mb=32.0", None),
            ("ram_mb=128", None),
            ("ram_mb=", None),
            ("ram_mb", None),
            ("ram_mb=+32", None),
            ("other=64", None),
        ] {
            let packet = answer(&["id=unit-a", "auth=1", item], 8089);
            for hub in [
                read_answer(&packet, PEER),
                checked_answer(&packet, PEER, ID),
            ] {
                let hub = hub.unwrap();
                assert!(hub.auth && hub.id == "unit-a");
                assert_eq!(hub.ram_mb(), expected, "{item}");
            }
        }
        for item in ["ram_mb=32", "ram_mb=64", "RAM_MB=x", "ram_mb"] {
            let packet = answer(&["id=unit-a", "auth=1", "ram_mb=32", item], 8089);
            assert_eq!(read_answer(&packet, PEER).unwrap().ram_mb(), None);
        }
        let mut packet = answer(&["id=unit-a", "auth=1", "ram_mb=32"], 8089);
        let i = packet.windows(9).position(|w| w == b"ram_mb=32").unwrap();
        packet[i + 8] = 255;
        assert_eq!(read_answer(&packet, PEER).unwrap().ram_mb(), None);
        packet[i + 8] = b'2';
        let i = packet
            .windows(8)
            .position(|w| w == [0, 16, 0, 1, 0, 0, 0, 30])
            .unwrap();
        packet[i + 7] = 0;
        assert_eq!(read_answer(&packet, PEER).unwrap().ram_mb(), None);
        let stale = RamHint {
            mb: 64,
            expires: Instant::now(),
        };
        assert_eq!(stale.current(), None);
    }

    #[test]
    fn hostname_and_all_owners_must_describe_one_live_service() {
        let msg = answer(&["id=unit-a", "auth=1"], 8089);
        assert!(checked_answer(&msg, PEER, ID).is_some());
        // Every occurrence matters, including the service, each instance
        // owner, SRV target, TXT identity and the address record's owner.
        for part in ["_harmony-ng", "Room", "unit-a"] {
            let mut count = 0;
            for (at, _) in msg
                .windows(part.len())
                .enumerate()
                .filter(|(_, b)| *b == part.as_bytes())
            {
                let mut altered = msg.clone();
                altered[at + part.len() - 1] = b'z';
                assert!(checked_answer(&altered, PEER, ID).is_none());
                count += 1;
            }
            assert!(count >= 3);
        }
        let mut truncated = msg.clone();
        truncated[2] |= 2;
        assert!(checked_answer(&truncated, PEER, ID).is_none());
        let mut gone = msg;
        let ttl = gone.len() - 7;
        gone[ttl] = 0;
        assert!(checked_answer(&gone, PEER, ID).is_none());
    }

    #[test]
    fn compressed_names_have_bounded_lengths_and_backreferences() {
        let mut packet = vec![0; 12];
        packet.extend(encoded(SERVICE));
        let at = packet.len();
        packet.extend([3, b'D', b'e', b'n', 0xc0, 12]);
        assert_eq!(
            dns_name(&packet, at),
            Some((format!("Den.{SERVICE}"), at + 6))
        );
        for bad in [
            vec![0xc0],
            vec![0xc0, 0],
            vec![0xc0, at as u8],
            vec![1, b'.', 0],
            vec![0x80, 0],
            vec![1, b'D', 0xc0, at as u8],
        ] {
            packet.truncate(at);
            packet.extend(bad);
            assert!(dns_name(&packet, at).is_none());
        }
    }

    #[test]
    fn directed_identity_requires_exact_question_peer_and_service() {
        let txt = &["id=unit-1", "name=Den", "auth=1"];
        let packet = answer(txt, 8089);
        let found = checked_answer(&packet, PEER, ID).unwrap();
        assert_eq!(found.id, "unit-1");
        assert!(found.auth);
        assert!(checked_answer(&packet, PEER, [1, 2]).is_none());
        assert!(checked_answer(&packet, Ipv4Addr::LOCALHOST, ID).is_none());
        assert!(checked_answer(&answer(txt, 9090), PEER, ID).is_none());
        for n in 0..packet.len() {
            assert!(checked_answer(&packet[..n], PEER, ID).is_none());
        }
    }

    #[test]
    fn missing_or_ambiguous_identity_never_authorizes_reuse() {
        let cases: &[&[&str]] = &[
            &["auth=1"],
            &["auth=1", "id=unknown"],
            &["id=hub"],
            &["auth=2", "id=hub"],
            &["id=a", "id=b", "auth=1"],
            &["id=a", "auth=0", "auth=1"],
        ];
        for txt in cases {
            assert!(checked_answer(&answer(txt, 8089), PEER, ID).is_none());
        }
        let open = checked_answer(&answer(&["auth=0", "id=hub"], 8089), PEER, ID).unwrap();
        assert!(!open.auth);
    }
}
