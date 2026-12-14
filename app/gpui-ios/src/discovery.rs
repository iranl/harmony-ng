//! Copied from `app/shell/src/bonjour.rs` (the Tauri shell). Hub discovery on macOS and iOS through the system's DNS-SD API (`dns_sd.h`, in libSystem).
//!
//! mDNSResponder does the multicast, so the app needs neither raw multicast sockets nor, on iOS,
//! the `com.apple.developer.networking.multicast` entitlement: `NSBonjourServices` in Info.plist
//! (`_harmony-ng._tcp`) and the Local Network prompt are enough. The browse, resolve and address
//! steps each run against a deadline, driven by `poll` on the service socket.

use std::collections::HashMap;
use std::ffi::{CStr, CString, c_char, c_int, c_void};
use std::net::Ipv4Addr;
use std::ptr;
use std::time::{Duration, Instant};

/// A Hub found on the network.
#[derive(Clone, Debug, PartialEq)]
pub struct DiscoveredHub {
    pub id: String,
    pub name: String,
    /// `http://address:port`
    pub origin: String,
    pub version: Option<String>,
    pub auth: bool,
    pub memory: MemoryHint,
}

pub const FRESH: Duration = Duration::from_secs(60);

#[derive(Clone, Debug, PartialEq)]
pub struct MemoryHint {
    id: Option<String>,
    ram: Option<&'static str>,
    seen: Instant,
}

pub fn identity(value: &str) -> bool {
    !value.is_empty()
        && value.len() <= 128
        && !value.eq_ignore_ascii_case("unknown")
        && value.bytes().all(|b| b.is_ascii_graphic())
}

impl MemoryHint {
    fn new(txt: &HashMap<String, String>, now: Instant) -> Self {
        Self {
            id: txt.get("id").filter(|v| identity(v)).cloned(),
            ram: match txt.get("ram_mb").map(String::as_str) {
                Some("32") => Some("32 MB RAM"),
                Some("64") => Some("64 MB RAM"),
                _ => None,
            },
            seen: now,
        }
    }

    pub fn picker(&self, confirmed: &Confirmed, now: Instant) -> &'static str {
        if now.duration_since(self.seen) >= FRESH {
            return "RAM unknown";
        }
        self.ram
            .or_else(|| confirmed.get(self.id.as_ref()?).copied())
            .unwrap_or("RAM unknown")
    }
}

pub type Confirmed = HashMap<String, &'static str>;

/// Session-only display data. Only an authenticated response may bind a saved
/// card to a Hub. Discovery can invalidate that binding but cannot create one.
#[derive(Default)]
pub struct PickerMemory {
    pub confirmed: Confirmed,
    saved_ids: HashMap<String, String>,
}

impl PickerMemory {
    pub fn observe(&mut self, origin: &str, id: Option<&str>, reading: Option<&'static str>) {
        self.saved_ids.remove(origin);
        let Some(id) = id.filter(|s| identity(s)) else {
            return;
        };
        self.saved_ids.retain(|_, old| old != id);
        self.saved_ids.insert(origin.to_owned(), id.to_owned());
        if let Some(value) = reading {
            self.confirmed.insert(id.to_owned(), value);
        }
    }

    pub fn forget(&mut self, origin: &str) {
        if let Some(id) = self.saved_ids.remove(origin) {
            self.confirmed.remove(&id);
        }
    }

    pub fn reconcile(&mut self, found: &[DiscoveredHub]) {
        self.saved_ids.retain(|origin, id| {
            found.iter().all(|hub| {
                let same_id = hub.memory.id.as_ref() == Some(id);
                (hub.origin == *origin) == same_id
            })
        });
    }

    pub fn label(
        &self,
        origin: &str,
        saved: bool,
        found: &[DiscoveredHub],
        now: Instant,
    ) -> &'static str {
        let mut matches = found.iter().filter(|h| h.origin == origin);
        if let Some(hub) = matches.next() {
            if matches.next().is_some() {
                return "RAM unknown";
            }
            if now.duration_since(hub.memory.seen) < FRESH {
                return hub.memory.picker(&self.confirmed, now);
            }
        }
        if saved {
            if let Some(id) = self.saved_ids.get(origin) {
                return self.confirmed.get(id).copied().unwrap_or("RAM unknown");
            }
        }
        "RAM unknown"
    }
}

#[derive(Clone, Default)]
pub struct MemorySources {
    pub confirmed: Confirmed,
    pub nearby: Vec<MemoryHint>,
}

impl MemorySources {
    pub fn prior(&self, id: &str, now: Instant) -> Option<&'static str> {
        if !identity(id) {
            return None;
        }
        self.nearby
            .iter()
            .find(|ad| ad.id.as_deref() == Some(id) && now.duration_since(ad.seen) < FRESH)
            .and_then(|ad| ad.ram)
            .or_else(|| self.confirmed.get(id).copied())
    }
}

type DNSServiceRef = *mut c_void;
type DNSServiceErrorType = i32;
type DNSServiceFlags = u32;

const K_FLAGS_ADD: DNSServiceFlags = 0x2;
const K_PROTOCOL_IPV4: u32 = 0x01;
const K_NO_ERROR: DNSServiceErrorType = 0;

type BrowseReply = extern "C" fn(
    DNSServiceRef,
    DNSServiceFlags,
    u32,
    DNSServiceErrorType,
    *const c_char,
    *const c_char,
    *const c_char,
    *mut c_void,
);
type ResolveReply = extern "C" fn(
    DNSServiceRef,
    DNSServiceFlags,
    u32,
    DNSServiceErrorType,
    *const c_char,
    *const c_char,
    u16,
    u16,
    *const u8,
    *mut c_void,
);
type AddrInfoReply = extern "C" fn(
    DNSServiceRef,
    DNSServiceFlags,
    u32,
    DNSServiceErrorType,
    *const c_char,
    *const libc::sockaddr,
    u32,
    *mut c_void,
);

unsafe extern "C" {
    fn DNSServiceBrowse(
        sd_ref: *mut DNSServiceRef,
        flags: DNSServiceFlags,
        interface_index: u32,
        regtype: *const c_char,
        domain: *const c_char,
        callback: BrowseReply,
        context: *mut c_void,
    ) -> DNSServiceErrorType;
    fn DNSServiceResolve(
        sd_ref: *mut DNSServiceRef,
        flags: DNSServiceFlags,
        interface_index: u32,
        name: *const c_char,
        regtype: *const c_char,
        domain: *const c_char,
        callback: ResolveReply,
        context: *mut c_void,
    ) -> DNSServiceErrorType;
    fn DNSServiceGetAddrInfo(
        sd_ref: *mut DNSServiceRef,
        flags: DNSServiceFlags,
        interface_index: u32,
        protocol: u32,
        hostname: *const c_char,
        callback: AddrInfoReply,
        context: *mut c_void,
    ) -> DNSServiceErrorType;
    fn DNSServiceRefSockFD(sd_ref: DNSServiceRef) -> c_int;
    fn DNSServiceProcessResult(sd_ref: DNSServiceRef) -> DNSServiceErrorType;
    fn DNSServiceRefDeallocate(sd_ref: DNSServiceRef);
}

/// Owns a `DNSServiceRef` and deallocates it on drop.
struct Service(DNSServiceRef);

impl Drop for Service {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe { DNSServiceRefDeallocate(self.0) };
        }
    }
}

impl Service {
    /// Processes replies until `done()` or the deadline; false on a socket or daemon error.
    fn run_until(&self, deadline: Instant, mut done: impl FnMut() -> bool) -> bool {
        let fd = unsafe { DNSServiceRefSockFD(self.0) };
        if fd < 0 {
            return false;
        }
        while !done() {
            let Some(left) = deadline.checked_duration_since(Instant::now()) else {
                return true;
            };
            let mut pfd = libc::pollfd {
                fd,
                events: libc::POLLIN,
                revents: 0,
            };
            let ms = left.as_millis().clamp(1, i32::MAX as u128) as c_int;
            let n = unsafe { libc::poll(&mut pfd, 1, ms) };
            if n < 0 {
                if std::io::Error::last_os_error().kind() == std::io::ErrorKind::Interrupted {
                    continue;
                }
                return false;
            }
            if n == 0 {
                return true;
            }
            if unsafe { DNSServiceProcessResult(self.0) } != K_NO_ERROR {
                return false;
            }
        }
        true
    }
}

fn cstr(p: *const c_char) -> String {
    if p.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
    }
}

#[derive(Default)]
struct Browse {
    found: Vec<(String, String, String, u32)>,
    error: Option<i32>,
}

extern "C" fn on_browse(
    _: DNSServiceRef,
    flags: DNSServiceFlags,
    if_index: u32,
    err: DNSServiceErrorType,
    name: *const c_char,
    regtype: *const c_char,
    domain: *const c_char,
    ctx: *mut c_void,
) {
    let state = unsafe { &mut *(ctx as *mut Browse) };
    if err != K_NO_ERROR {
        state.error = Some(err);
        return;
    }
    if flags & K_FLAGS_ADD == 0 {
        return;
    }
    let entry = (cstr(name), cstr(regtype), cstr(domain), if_index);
    if !state.found.iter().any(|e| e.0 == entry.0) {
        state.found.push(entry);
    }
}

#[derive(Default)]
struct Resolve {
    host: Option<String>,
    port: u16,
    txt: HashMap<String, String>,
}

extern "C" fn on_resolve(
    _: DNSServiceRef,
    _: DNSServiceFlags,
    _: u32,
    err: DNSServiceErrorType,
    _fullname: *const c_char,
    host: *const c_char,
    port_be: u16,
    txt_len: u16,
    txt: *const u8,
    ctx: *mut c_void,
) {
    let state = unsafe { &mut *(ctx as *mut Resolve) };
    if err != K_NO_ERROR || state.host.is_some() {
        return;
    }
    state.host = Some(cstr(host));
    state.port = u16::from_be(port_be);
    if !txt.is_null() {
        let bytes = unsafe { std::slice::from_raw_parts(txt, txt_len as usize) };
        state.txt = parse_txt(bytes);
    }
}

extern "C" fn on_addr(
    _: DNSServiceRef,
    _: DNSServiceFlags,
    _: u32,
    err: DNSServiceErrorType,
    _: *const c_char,
    addr: *const libc::sockaddr,
    _: u32,
    ctx: *mut c_void,
) {
    let state = unsafe { &mut *(ctx as *mut Option<Ipv4Addr>) };
    if err != K_NO_ERROR || addr.is_null() || state.is_some() {
        return;
    }
    if unsafe { (*addr).sa_family } as c_int == libc::AF_INET {
        let sin = unsafe { &*(addr as *const libc::sockaddr_in) };
        *state = Some(Ipv4Addr::from(u32::from_be(sin.sin_addr.s_addr)));
    }
}

/// TXT rdata: length-prefixed `key=value` strings (RFC 6763 section 6).
pub(crate) fn parse_txt(mut bytes: &[u8]) -> HashMap<String, String> {
    let mut map = HashMap::new();
    while let Some((&len, rest)) = bytes.split_first() {
        if len as usize > rest.len() {
            map.remove("ram_mb");
            map.remove("id");
            break;
        }
        let len = len as usize;
        let (entry, tail) = rest.split_at(len);
        bytes = tail;
        let entry = String::from_utf8_lossy(entry);
        let (k, v) = entry.split_once('=').unwrap_or((&entry, ""));
        if !k.is_empty() {
            let key = k.to_ascii_lowercase();
            if matches!(key.as_str(), "ram_mb" | "id") && map.contains_key(&key) {
                map.insert(key, String::new());
                continue;
            }
            map.entry(key).or_insert_with(|| v.to_string());
        }
    }
    map
}

/// Browses `_harmony-ng._tcp` for most of `timeout`, then resolves each Hub found.
pub fn discover(timeout: Duration) -> Result<Vec<DiscoveredHub>, String> {
    let start = Instant::now();
    let browse_until = start + timeout.mul_f32(0.6);
    let deadline = start + timeout;

    let regtype = CString::new("_harmony-ng._tcp").unwrap();
    let mut browse = Box::new(Browse::default());
    let mut sd: DNSServiceRef = ptr::null_mut();
    let err = unsafe {
        DNSServiceBrowse(
            &mut sd,
            0,
            0,
            regtype.as_ptr(),
            ptr::null(),
            on_browse,
            &mut *browse as *mut Browse as *mut c_void,
        )
    };
    if err != K_NO_ERROR {
        return Err(format!("Bonjour browse failed ({err})"));
    }
    let service = Service(sd);
    if !service.run_until(browse_until, || browse.error.is_some()) {
        return Err("Bonjour browse failed".into());
    }
    drop(service);
    if let Some(err) = browse.error {
        // -65570 (kDNSServiceErr_PolicyDenied): the Local Network permission was refused.
        return Err(format!("Bonjour browse failed ({err})"));
    }

    let mut hubs = Vec::new();
    for (name, regtype, domain, if_index) in browse.found.iter() {
        let per_step = Instant::now() + Duration::from_millis(1000).min(remaining(deadline));
        let (Ok(n), Ok(r), Ok(d)) = (
            CString::new(name.as_str()),
            CString::new(regtype.as_str()),
            CString::new(domain.as_str()),
        ) else {
            continue;
        };
        let mut res = Box::new(Resolve::default());
        let mut sd: DNSServiceRef = ptr::null_mut();
        let err = unsafe {
            DNSServiceResolve(
                &mut sd,
                0,
                *if_index,
                n.as_ptr(),
                r.as_ptr(),
                d.as_ptr(),
                on_resolve,
                &mut *res as *mut Resolve as *mut c_void,
            )
        };
        if err != K_NO_ERROR {
            continue;
        }
        Service(sd).run_until(per_step, || res.host.is_some());
        let Some(host) = res.host.clone() else {
            continue;
        };

        let per_step = Instant::now() + Duration::from_millis(1000).min(remaining(deadline));
        let Ok(h) = CString::new(host.as_str()) else {
            continue;
        };
        let mut addr: Box<Option<Ipv4Addr>> = Box::new(None);
        let mut sd: DNSServiceRef = ptr::null_mut();
        let err = unsafe {
            DNSServiceGetAddrInfo(
                &mut sd,
                0,
                *if_index,
                K_PROTOCOL_IPV4,
                h.as_ptr(),
                on_addr,
                &mut *addr as *mut Option<Ipv4Addr> as *mut c_void,
            )
        };
        if err == K_NO_ERROR {
            Service(sd).run_until(per_step, || addr.is_some());
        }
        // Without an IPv4 answer, the .local name still works through the system resolver.
        let authority = addr
            .map(|a| a.to_string())
            .unwrap_or_else(|| host.trim_end_matches('.').to_string());

        let txt = &res.txt;
        let hub = DiscoveredHub {
            memory: MemoryHint::new(txt, Instant::now()),
            id: txt
                .get("id")
                .filter(|s| identity(s))
                .cloned()
                .unwrap_or_else(|| name.clone()),
            name: txt.get("name").cloned().unwrap_or_else(|| name.clone()),
            origin: format!("http://{authority}:{}", res.port),
            version: txt.get("ver").cloned(),
            auth: txt.get("auth").map(String::as_str) == Some("1"),
        };
        if !hubs.iter().any(|h: &DiscoveredHub| h.id == hub.id) {
            hubs.push(hub);
        }
    }
    hubs.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(hubs)
}

fn remaining(deadline: Instant) -> Duration {
    deadline
        .checked_duration_since(Instant::now())
        .unwrap_or(Duration::from_millis(1))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hint(fields: &[&str], now: Instant) -> MemoryHint {
        let mut wire = Vec::new();
        for field in fields {
            wire.push(field.len() as u8);
            wire.extend(field.as_bytes());
        }
        MemoryHint::new(&parse_txt(&wire), now)
    }

    #[test]
    fn strict_memory_txt() {
        let now = Instant::now();
        for bad in ["", "032", "64 ", "32MB", "-32", "32.0", "128"] {
            assert_eq!(hint(&[&format!("ram_mb={bad}")], now).ram, None);
        }
        assert_eq!(hint(&["ram_mb=32", "RAM_MB=64"], now).ram, None);
        assert_eq!(MemoryHint::new(&parse_txt(b"\x0aram_mb=32"), now).ram, None);
        assert_eq!(hint(&["RAM_MB=64"], now).ram, Some("64 MB RAM"));
    }

    #[test]
    fn memory_follows_id_across_address_changes_and_expires() {
        let now = Instant::now();
        let mut sources = MemorySources::default();
        sources.confirmed.insert("unit-a".into(), "32 MB RAM");
        let moved = hint(&["id=unit-a"], now);
        let replaced = hint(&["id=unit-b"], now);
        let fresh = hint(&["id=unit-a", "ram_mb=64"], now);
        assert_eq!(moved.picker(&sources.confirmed, now), "32 MB RAM");
        assert_eq!(replaced.picker(&sources.confirmed, now), "RAM unknown");
        assert_eq!(fresh.picker(&sources.confirmed, now), "64 MB RAM");
        assert_eq!(fresh.picker(&sources.confirmed, now + FRESH), "RAM unknown");
        sources.nearby.push(fresh);
        assert_eq!(sources.prior("unit-a", now), Some("64 MB RAM"));
        assert_eq!(sources.prior("unit-a", now + FRESH), Some("32 MB RAM"));
        assert_eq!(sources.prior("unknown", now), None);
    }

    #[test]
    fn status_overrides_discovery_and_legacy_is_admin_only_once() {
        use serde_json::json;
        let hub = crate::hub::Hub::new("http://fixture.invalid", Some("fixture".into()));
        let mut sources = MemorySources::default();
        sources
            .nearby
            .push(hint(&["id=a", "ram_mb=64"], Instant::now()));
        let read = |raw| {
            hub.status_from(raw, &sources, || panic!("unexpected fallback"))
                .unwrap()
        };
        let direct = read(json!({"hub_id":"a","role":"admin","mem_total_kb":30000}));
        assert_eq!(direct.ram, "32 MB RAM");
        assert_eq!(direct.confirmed_id.as_deref(), Some("a"));
        let advertised = read(json!({"hub_id":"a","role":"admin"}));
        assert_eq!(advertised.ram, "64 MB RAM");
        assert!(advertised.confirmed_id.is_none());
        assert_eq!(read(json!({"hub_id":"b","role":"user"})).ram, "RAM unknown");
        let old = json!({"hub_id":"b","role":"admin"});
        let first = hub
            .status_from(old.clone(), &sources, || Ok(json!({"mem_total_kb":60000})))
            .unwrap();
        assert_eq!(first.ram, "64 MB RAM");
        assert_eq!(read(old).ram, "64 MB RAM");
        assert_eq!(
            read(json!({"hub_id":"c","role":"admin"})).ram,
            "RAM unknown"
        );
    }

    #[test]
    fn saved_memory_survives_refresh_but_never_moves_to_a_replacement() {
        let now = Instant::now();
        let mut cache = PickerMemory::default();
        let found = |origin: &str, id: &str| DiscoveredHub {
            origin: origin.into(),
            id: id.into(),
            name: "Same name".into(),
            auth: true,
            version: None,
            memory: hint(&[&format!("id={id}")], now),
        };
        cache.observe("one", Some("a"), Some("64 MB RAM"));
        cache.observe("two", Some("b"), Some("32 MB RAM"));
        cache.reconcile(&[]);
        assert_eq!(cache.label("one", true, &[], now), "64 MB RAM");
        assert_eq!(cache.label("one", false, &[], now), "RAM unknown");
        assert_eq!(cache.label("two", true, &[], now), "32 MB RAM");
        let stale = [found("one", "a")];
        cache.reconcile(&stale);
        assert_eq!(cache.label("one", true, &stale, now + FRESH), "64 MB RAM");
        let moved = [found("one", "c"), found("three", "a")];
        cache.reconcile(&moved);
        assert_eq!(cache.label("one", true, &moved, now), "RAM unknown");
        assert_eq!(cache.label("one", true, &[], now), "RAM unknown");
        assert_eq!(cache.label("three", false, &moved, now), "64 MB RAM");
        cache.observe("two", Some("c"), None);
        assert_eq!(cache.label("two", true, &[], now), "RAM unknown");
        cache.observe("three", Some("a"), None);
        cache.forget("three");
        assert_eq!(cache.label("three", true, &moved, now), "RAM unknown");
    }

    #[test]
    fn parses_txt_records() {
        let rdata =
            b"\x15id=20200828113904-000\x09ver=4.0.0\x06auth=1\x10name=Theatre Hub\x00\x04flag";
        let txt = parse_txt(rdata);
        assert_eq!(txt["id"], "20200828113904-000");
        assert_eq!(txt["ver"], "4.0.0");
        assert_eq!(txt["auth"], "1");
        assert_eq!(txt["name"], "Theatre Hub");
        assert_eq!(txt["flag"], "");
    }

    #[test]
    fn truncated_txt_does_not_panic() {
        let txt = parse_txt(b"\x20id=short");
        assert!(!txt.contains_key("id"));
    }
}
