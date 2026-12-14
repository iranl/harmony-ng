//! Finding the Harmony-NG Hubs on the network, without their addresses: an mDNS (DNS-SD)
//! question for `_harmony-ng._tcp.local.`, as `docs/API.md` 1.11 describes the Hub's answer.
//!
//! The question goes from an ordinary UDP port to the mDNS group (224.0.0.251:5353): the Hub's
//! responder takes a question from a port other than 5353 as a "legacy unicast" one and answers
//! to that port directly (`payload/source/hub_mdns.c`), so nothing listens on 5353 here and no
//! other mDNS software on the computer is in the way.
//!
//! Each answer's TXT record names the Hub: `id` (identifies it), `name` (shown), `ver`, `auth`.
//! Its address is the A record's, else the address the answer came from.

pub use hng_hub_account::mdns::{question, read_answer, FoundHub, SERVICE};
use std::net::{Ipv4Addr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

const MDNS_GROUP: SocketAddrV4 = SocketAddrV4::new(Ipv4Addr::new(224, 0, 0, 251), 5353);
/// How long [`discover`] listens by default: Hubs answer within a few hundred milliseconds.
pub const LISTEN: Duration = Duration::from_millis(1500);

/// Asks the network for Harmony-NG Hubs and listens for `listen`; each Hub once (by id),
/// ordered by name. Blocking, so it runs off any UI thread. Nothing found (or no network) gives
/// an empty list: typing an address still works.
///
/// The question goes out from each of the computer's addresses: with several network adapters
/// (wired and Wi-Fi, a VPN, WSL's), the system may send multicast out of one that is not on the
/// Hub's network, and a socket bound to an address sends from its adapter.
pub fn discover(listen: Duration) -> Vec<FoundHub> {
    let packet = question();
    let sockets: Vec<UdpSocket> = local_addresses()
        .into_iter()
        .filter_map(|address| UdpSocket::bind((address, 0)).ok())
        .filter(|socket| {
            // twice: one datagram may be lost on Wi-Fi
            let sent = socket.send_to(&packet, MDNS_GROUP).is_ok();
            let _ = socket.send_to(&packet, MDNS_GROUP);
            sent
        })
        .collect();
    let deadline = Instant::now() + listen;
    let found = std::sync::Mutex::new(Vec::<FoundHub>::new());
    std::thread::scope(|scope| {
        for socket in &sockets {
            let found = &found;
            scope.spawn(move || {
                let mut buf = [0u8; 1500];
                loop {
                    let left = deadline.saturating_duration_since(Instant::now());
                    if left.is_zero() || socket.set_read_timeout(Some(left)).is_err() {
                        return;
                    }
                    let Ok((n, std::net::SocketAddr::V4(from))) = socket.recv_from(&mut buf) else {
                        return;
                    };
                    if let Some(hub) = read_answer(&buf[..n], *from.ip()) {
                        let mut found = found.lock().unwrap_or_else(|e| e.into_inner());
                        if !found.iter().any(|h| h.id == hub.id) {
                            found.push(hub);
                        }
                    }
                }
            });
        }
    });
    let mut found = found.into_inner().unwrap_or_else(|e| e.into_inner());
    found.sort_by(|a, b| a.name.cmp(&b.name).then(a.address.cmp(&b.address)));
    found
}

/// The computer's IPv4 addresses, as far as the standard library can tell: those its own name
/// resolves to (all adapters, on Windows), the one its default route leaves from (asking for a
/// route sends nothing), and "any" for the system's own choice.
fn local_addresses() -> Vec<Ipv4Addr> {
    let mut addresses = Vec::new();
    let name = std::env::var("COMPUTERNAME")
        .or_else(|_| std::env::var("HOSTNAME"))
        .ok()
        .or_else(|| std::fs::read_to_string("/etc/hostname").ok())
        .map(|n| n.trim().to_owned())
        .filter(|n| !n.is_empty());
    if let Some(name) = name {
        if let Ok(resolved) = std::net::ToSocketAddrs::to_socket_addrs(&(name.as_str(), 0)) {
            addresses.extend(resolved.filter_map(|a| match a {
                std::net::SocketAddr::V4(a) if !a.ip().is_loopback() => Some(*a.ip()),
                _ => None,
            }));
        }
    }
    if let Ok(probe) = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)) {
        if probe.connect((Ipv4Addr::new(192, 0, 2, 1), 9)).is_ok() {
            if let Ok(std::net::SocketAddr::V4(local)) = probe.local_addr() {
                addresses.push(*local.ip());
            }
        }
    }
    addresses.push(Ipv4Addr::UNSPECIFIED);
    let mut unique = Vec::new();
    for address in addresses {
        if !unique.contains(&address) {
            unique.push(address);
        }
    }
    unique
}

#[cfg(test)]
mod tests {
    use super::*;

    fn name(out: &mut Vec<u8>, name: &str) {
        for label in name.split('.') {
            out.push(label.len() as u8);
            out.extend_from_slice(label.as_bytes());
        }
        out.push(0);
    }

    fn record(out: &mut Vec<u8>, kind: u16, data: &[u8]) {
        out.extend_from_slice(&kind.to_be_bytes());
        out.extend_from_slice(&0x8001u16.to_be_bytes());
        out.extend_from_slice(&120u32.to_be_bytes());
        out.extend_from_slice(&(data.len() as u16).to_be_bytes());
        out.extend_from_slice(data);
    }

    /// An answer as the Hub sends it: the question echoed, PTR, then SRV, TXT and A.
    fn answer(txt: &[&str], a: Option<[u8; 4]>) -> Vec<u8> {
        let mut p = vec![
            0,
            0,
            0x84,
            0,
            0,
            1,
            0,
            1,
            0,
            0,
            0,
            if a.is_some() { 3 } else { 2 },
        ];
        name(&mut p, SERVICE);
        p.extend_from_slice(&[0, 12, 0x80, 1]);
        // PTR: the instance, its name compressed against the question
        name(&mut p, SERVICE);
        let mut instance = Vec::new();
        name(&mut instance, "Living Room._harmony-ng._tcp.local");
        record(&mut p, 12, &instance);
        // SRV: a pointer for the owner name
        p.extend_from_slice(&[0xC0, 12]);
        let mut srv = vec![0, 0, 0, 0, 0x1F, 0x99];
        name(&mut srv, "harmony-ng-abc.local");
        record(&mut p, 33, &srv);
        p.extend_from_slice(&[0xC0, 12]);
        let mut data = Vec::new();
        for item in txt {
            data.push(item.len() as u8);
            data.extend_from_slice(item.as_bytes());
        }
        record(&mut p, 16, &data);
        if let Some(a) = a {
            name(&mut p, "harmony-ng-abc.local");
            record(&mut p, 1, &a);
        }
        p
    }

    #[test]
    fn the_question_asks_for_the_service() {
        let q = question();
        assert_eq!(&q[4..6], &[0, 1]);
        assert!(q.windows(11).any(|w| w == b"_harmony-ng"));
        assert_eq!(&q[q.len() - 4..], &[0, 12, 0x80, 1]);
    }

    #[test]
    fn an_answer_names_the_hub() {
        let packet = answer(
            &[
                "id=abc",
                "ver=4.0.0",
                "api=2",
                "auth=1",
                "mqtt=0",
                "legacy=0",
                "name=Living Room",
            ],
            Some([10, 0, 0, 121]),
        );
        let hub = read_answer(&packet, Ipv4Addr::new(10, 0, 0, 99)).unwrap();
        assert_eq!(hub.id, "abc");
        assert_eq!(hub.name, "Living Room");
        assert_eq!(hub.address, Ipv4Addr::new(10, 0, 0, 121));
        assert_eq!(hub.version.as_deref(), Some("4.0.0"));
        assert!(hub.auth);
    }

    #[test]
    fn without_an_a_record_the_sender_is_the_address_and_no_name_is_harmony_hub() {
        let packet = answer(&["id=abc", "auth=0", "name="], None);
        let hub = read_answer(&packet, Ipv4Addr::new(10, 0, 0, 245)).unwrap();
        assert_eq!(hub.address, Ipv4Addr::new(10, 0, 0, 245));
        assert_eq!(hub.name, "Harmony Hub");
        assert!(!hub.auth);
    }

    #[test]
    fn questions_and_strangers_are_not_hubs() {
        let from = Ipv4Addr::LOCALHOST;
        // another computer's question
        assert_eq!(read_answer(&question(), from), None);
        // an answer without an id
        assert_eq!(read_answer(&answer(&["name=Printer"], None), from), None);
        // cut short anywhere: no panic, no Hub
        let full = answer(&["id=abc", "name=X"], Some([1, 2, 3, 4]));
        for cut in 0..full.len() - 1 {
            let _ = read_answer(&full[..cut], from);
        }
    }

    /// On a real network: `cargo test -p hng-core -- --ignored live_discover --nocapture`.
    #[test]
    #[ignore]
    fn live_discover() {
        for hub in discover(LISTEN) {
            println!(
                "{} at {} ({:?}, auth {})",
                hub.name, hub.address, hub.version, hub.auth
            );
        }
    }
}
