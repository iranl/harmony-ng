//! The 2.4 GHz Wi-Fi networks near this computer, for the list on the Wi-Fi step.
//!
//! At this step the Hub still runs Logitech's firmware, and the settings go to it over USB:
//! its built-in radio is 2.4 GHz only, and it joins open, WPA and WPA2 networks
//! (`Encryption` in `hng_core::hub::wifi`). Harmony-NG itself joins WPA3-Personal too (and
//! 5 GHz with a USB adapter), but only once it is installed, from its own network settings.
//! So the list keeps the access points this computer hears on 2.4 GHz, one row per name, and
//! says which of them the Hub cannot join for setup (WPA3 only, or a work network that asks
//! for a user name).
//!
//! Windows: the WLAN API (`wlanapi.dll`, through `windows-sys`, already in the build for
//! GPUI). Since Windows 11 24H2 it answers "access denied" to apps without location access;
//! the step then says so and offers Windows' location settings, and typing the name still
//! works. Linux optionally uses NetworkManager. Typing always works.
//!
//! Network names are never logged; they are only drawn.

#[cfg(any(windows, target_os = "linux", test))]
use std::collections::HashMap;

/// How many rows the list shows at most: the strongest, the computer's own network first.
#[cfg(any(windows, target_os = "linux", test))]
pub const MAX_SHOWN: usize = 5;

/// One network, as a row of the list.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Network {
    pub ssid: String,
    /// The strongest of its access points, in dBm.
    pub rssi: i32,
    pub security: Security,
    /// This computer is on it (on any band).
    pub current: bool,
}

impl Network {
    /// A word for the signal, as the Hub would hear it near this computer.
    pub fn signal(&self) -> &'static str {
        match self.rssi {
            r if r >= -55 => "Strong",
            r if r >= -67 => "Good",
            r if r >= -75 => "Fair",
            _ => "Weak",
        }
    }
}

/// How a network is secured, as far as the Hub is concerned.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Security {
    /// No password.
    Open,
    /// WPA or WPA2 with a password, also a WPA2/WPA3 network: the Hub joins with WPA2.
    Personal,
    /// WPA3 (SAE) or Enhanced Open only: Logitech's firmware cannot, so not for setup;
    /// Harmony-NG can, once installed.
    Wpa3Only,
    /// 802.1X: a user name and a password, as at work.
    #[cfg_attr(not(any(windows, test)), allow(dead_code))]
    Enterprise,
    /// WEP, from before WPA.
    #[cfg_attr(not(any(windows, test)), allow(dead_code))]
    Wep,
}

impl Security {
    pub fn joinable(self) -> bool {
        matches!(self, Self::Open | Self::Personal)
    }

    /// Why the Hub cannot join, for the row; `None` when it can.
    pub fn why_not(self) -> Option<&'static str> {
        match self {
            Self::Open | Self::Personal => None,
            Self::Wpa3Only => Some("WPA3 only: not for setup"),
            Self::Enterprise => Some("Asks for a user name: the Hub can't"),
            Self::Wep => Some("Old WEP security: the Hub can't"),
        }
    }
}

/// What a look around found.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Scan {
    Networks {
        /// The 2.4 GHz networks, at most [`MAX_SHOWN`], best first; may be empty.
        rows: Vec<Network>,
        /// This computer is on a network it hears on 5 or 6 GHz only: the usual mix-up, so
        /// the step says it.
        own_not_on_2_4: bool,
    },
    /// This computer has no Wi-Fi, or it is turned off.
    #[cfg_attr(not(windows), allow(dead_code))]
    NoWifi,
    /// Windows keeps the list from apps without location access.
    LocationOff,
    /// Something else went wrong; one short line, for the step.
    #[cfg_attr(not(windows), allow(dead_code))]
    Failed(String),
    /// Not on this system: the step shows the name field only.
    #[cfg_attr(windows, allow(dead_code))]
    Unavailable,
}

/// One access point heard, as the radio reports it.
#[derive(Debug, Clone)]
#[cfg(any(windows, target_os = "linux", test))]
pub struct Heard {
    pub ssid: Vec<u8>,
    /// Its channel's centre frequency, in kHz.
    pub khz: u32,
    pub rssi: i32,
    pub security: Security,
}

/// 2.4 GHz: channels 1 to 14.
#[cfg(any(windows, target_os = "linux", test))]
pub fn is_2_4_ghz(khz: u32) -> bool {
    (2_400_000..2_500_000).contains(&khz)
}

/// The security an access point announces, from its information elements (the RSN element,
/// or the older WPA one) and the "privacy" bit of its capabilities.
#[cfg(any(windows, test))]
pub fn security_from_ies(ies: &[u8], privacy: bool) -> Security {
    let mut wpa1 = None;
    let mut rest = ies;
    while let [id, len, tail @ ..] = rest {
        let len = usize::from(*len);
        if tail.len() < len {
            break;
        }
        let (body, next) = tail.split_at(len);
        match id {
            // RSN: WPA2 and WPA3; it wins over a WPA element
            48 => {
                if let Some(akms) = suites_after_ciphers(body.get(2..)) {
                    return from_akms(&akms);
                }
            }
            // vendor specific: Microsoft's OUI, type 1 is WPA
            221 if body.starts_with(&[0x00, 0x50, 0xF2, 0x01]) => {
                wpa1 = suites_after_ciphers(body.get(6..)).map(|akms| from_akms(&akms));
            }
            _ => {}
        }
        rest = next;
    }
    match wpa1 {
        Some(security) => security,
        None if privacy => Security::Wep,
        None => Security::Open,
    }
}

/// The AKM suite types of an RSN or WPA element, given the bytes from its group cipher on:
/// group cipher (4), pairwise count (2) and suites (4 each), AKM count (2) and suites.
#[cfg(any(windows, test))]
fn suites_after_ciphers(body: Option<&[u8]>) -> Option<Vec<u8>> {
    let body = body?;
    let pairwise = usize::from(u16::from_le_bytes([*body.get(4)?, *body.get(5)?]));
    let at = 6 + 4 * pairwise;
    let count = usize::from(u16::from_le_bytes([*body.get(at)?, *body.get(at + 1)?]));
    let suites = body.get(at + 2..at + 2 + 4 * count)?;
    Some(
        suites
            .as_chunks::<4>()
            .0
            .iter()
            .map(|suite| suite[3])
            .collect(),
    )
}

/// AKM suite types (IEEE 802.11 table 9-151): 2 and 6 are a password (PSK), 8 and 24 WPA3's
/// SAE, 18 Enhanced Open; 1, 3, 5 and the others 802.1X.
#[cfg(any(windows, test))]
fn from_akms(akms: &[u8]) -> Security {
    if akms.iter().any(|a| matches!(a, 2 | 6)) {
        Security::Personal
    } else if akms.iter().any(|a| matches!(a, 8 | 18 | 24 | 25)) {
        Security::Wpa3Only
    } else {
        Security::Enterprise
    }
}

/// The rows of the list from what was heard: 2.4 GHz only, hidden networks left out, one
/// row per name (its strongest access point; joinable if any of them is). The computer's own
/// network first, then those the Hub can join, each by signal.
#[cfg(any(windows, target_os = "linux", test))]
pub fn gather(heard: Vec<Heard>, current: Option<&[u8]>) -> Vec<Network> {
    let mut by_name: HashMap<String, Network> = HashMap::new();
    for ap in heard {
        if !is_2_4_ghz(ap.khz) || ap.ssid.iter().all(|&b| b == 0) {
            continue;
        }
        // a name that is not text cannot be typed or sent; it is left out
        let Ok(ssid) = String::from_utf8(ap.ssid.clone()) else {
            continue;
        };
        let is_current = current.is_some_and(|c| c == ap.ssid.as_slice());
        let row = by_name.entry(ssid.clone()).or_insert(Network {
            ssid,
            rssi: ap.rssi,
            security: ap.security,
            current: is_current,
        });
        row.rssi = row.rssi.max(ap.rssi);
        if ap.security.joinable() && !row.security.joinable() {
            row.security = ap.security;
        }
    }
    let mut rows: Vec<Network> = by_name.into_values().collect();
    rows.sort_by(|a, b| {
        b.current
            .cmp(&a.current)
            .then(b.security.joinable().cmp(&a.security.joinable()))
            .then(b.rssi.cmp(&a.rssi))
            .then(a.ssid.cmp(&b.ssid))
    });
    rows.truncate(MAX_SHOWN);
    rows
}

/// Looks around: asks the Wi-Fi adapters for a fresh scan, waits for it, and reads what they
/// heard. Blocking (about four seconds), so it runs off the UI thread.
pub fn scan() -> Scan {
    imp::scan()
}

/// Opens the system's location settings, where Windows lets apps see nearby networks.
pub fn open_location_settings() {
    imp::open_location_settings();
}

#[cfg(target_os = "linux")]
#[path = "wifi_scan_linux.rs"]
mod imp;

#[cfg(windows)]
mod imp {
    use std::ptr;
    use std::time::Duration;

    use windows_sys::Win32::NetworkManagement::WiFi::{
        dot11_BSS_type_any, WlanCloseHandle, WlanEnumInterfaces, WlanFreeMemory,
        WlanGetAvailableNetworkList, WlanGetNetworkBssList, WlanOpenHandle, WlanScan,
        WLAN_AVAILABLE_NETWORK_LIST, WLAN_BSS_ENTRY, WLAN_BSS_LIST, WLAN_INTERFACE_INFO_LIST,
    };

    use super::{gather, security_from_ies, Heard, Scan};

    const ERROR_ACCESS_DENIED: u32 = 5;
    /// The WLAN AutoConfig service is not running: no Wi-Fi adapter.
    const ERROR_SERVICE_NOT_ACTIVE: u32 = 1062;
    /// The network list entry for the network the adapter is on.
    const WLAN_AVAILABLE_NETWORK_CONNECTED: u32 = 1;
    /// A scan is over within four seconds (the WLAN API's own rule for drivers).
    const SCAN_TIME: Duration = Duration::from_millis(4000);

    pub fn scan() -> Scan {
        let mut version = 0;
        let mut handle = ptr::null_mut();
        // SAFETY: plain out-parameters; the handle is closed below
        let opened = unsafe { WlanOpenHandle(2, ptr::null(), &mut version, &mut handle) };
        match opened {
            0 => {}
            ERROR_SERVICE_NOT_ACTIVE => return Scan::NoWifi,
            code => return Scan::Failed(format!("Windows' Wi-Fi service answered {code}")),
        }
        let result = with_handle(handle);
        // SAFETY: the handle opened above, closed once
        unsafe { WlanCloseHandle(handle, ptr::null()) };
        result
    }

    fn with_handle(handle: *mut core::ffi::c_void) -> Scan {
        let mut list: *mut WLAN_INTERFACE_INFO_LIST = ptr::null_mut();
        // SAFETY: the list is the API's, freed with WlanFreeMemory
        let code = unsafe { WlanEnumInterfaces(handle, ptr::null(), &mut list) };
        if code != 0 {
            return Scan::Failed(format!("Windows' Wi-Fi service answered {code}"));
        }
        // SAFETY: dwNumberOfItems entries follow, as the API lays them out
        let guids: Vec<_> = unsafe {
            let count = (*list).dwNumberOfItems as usize;
            let first = (*list).InterfaceInfo.as_ptr();
            let guids = (0..count).map(|i| (*first.add(i)).InterfaceGuid).collect();
            WlanFreeMemory(list.cast());
            guids
        };
        if guids.is_empty() {
            return Scan::NoWifi;
        }

        // a fresh look on each adapter (one that is off answers an error: fine)
        for guid in &guids {
            // SAFETY: the GUID came from the list above
            unsafe { WlanScan(handle, guid, ptr::null(), ptr::null(), ptr::null()) };
        }
        std::thread::sleep(SCAN_TIME);

        let mut heard = Vec::new();
        let mut current = None;
        let mut denied = false;
        let mut answered = false;
        for guid in &guids {
            match bss_list(handle, guid) {
                Ok(aps) => {
                    answered = true;
                    heard.extend(aps);
                }
                Err(ERROR_ACCESS_DENIED) => denied = true,
                Err(_) => {}
            }
            if current.is_none() {
                current = connected_ssid(handle, guid);
            }
        }
        if denied && heard.is_empty() {
            Scan::LocationOff
        } else if !answered {
            Scan::NoWifi
        } else {
            let rows = gather(heard, current.as_deref());
            let own_not_on_2_4 = current.is_some() && !rows.iter().any(|row| row.current);
            Scan::Networks {
                rows,
                own_not_on_2_4,
            }
        }
    }

    fn bss_list(
        handle: *mut core::ffi::c_void,
        guid: &windows_sys::core::GUID,
    ) -> Result<Vec<Heard>, u32> {
        let mut list: *mut WLAN_BSS_LIST = ptr::null_mut();
        // SAFETY: the list is the API's, freed with WlanFreeMemory
        let code = unsafe {
            WlanGetNetworkBssList(
                handle,
                guid,
                ptr::null(),
                dot11_BSS_type_any,
                0,
                ptr::null(),
                &mut list,
            )
        };
        if code != 0 {
            return Err(code);
        }
        let mut heard = Vec::new();
        // SAFETY: dwNumberOfItems entries follow; each entry's information elements are
        // ulIeSize bytes at ulIeOffset from the entry's start, inside the list's memory
        unsafe {
            let count = (*list).dwNumberOfItems as usize;
            let first = (*list).wlanBssEntries.as_ptr();
            for i in 0..count {
                let entry: &WLAN_BSS_ENTRY = &*first.add(i);
                let ies = std::slice::from_raw_parts(
                    (entry as *const WLAN_BSS_ENTRY)
                        .cast::<u8>()
                        .add(entry.ulIeOffset as usize),
                    entry.ulIeSize as usize,
                );
                let length = (entry.dot11Ssid.uSSIDLength as usize).min(32);
                heard.push(Heard {
                    ssid: entry.dot11Ssid.ucSSID[..length].to_vec(),
                    khz: entry.ulChCenterFrequency,
                    rssi: entry.lRssi,
                    security: security_from_ies(ies, entry.usCapabilityInformation & 0x10 != 0),
                });
            }
            WlanFreeMemory(list.cast());
        }
        Ok(heard)
    }

    /// The name of the network this adapter is on, if any.
    fn connected_ssid(
        handle: *mut core::ffi::c_void,
        guid: &windows_sys::core::GUID,
    ) -> Option<Vec<u8>> {
        let mut list: *mut WLAN_AVAILABLE_NETWORK_LIST = ptr::null_mut();
        // SAFETY: the list is the API's, freed with WlanFreeMemory
        let code = unsafe { WlanGetAvailableNetworkList(handle, guid, 0, ptr::null(), &mut list) };
        if code != 0 {
            return None;
        }
        // SAFETY: dwNumberOfItems entries follow
        unsafe {
            let count = (*list).dwNumberOfItems as usize;
            let first = (*list).Network.as_ptr();
            let found = (0..count).map(|i| &*first.add(i)).find_map(|network| {
                (network.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED != 0).then(|| {
                    let length = (network.dot11Ssid.uSSIDLength as usize).min(32);
                    network.dot11Ssid.ucSSID[..length].to_vec()
                })
            });
            WlanFreeMemory(list.cast());
            found
        }
    }

    pub fn open_location_settings() {
        // explorer opens ms-settings: links without a console window
        let _ = std::process::Command::new("explorer")
            .arg("ms-settings:privacy-location")
            .spawn();
    }
}

#[cfg(not(any(windows, target_os = "linux")))]
mod imp {
    use super::Scan;

    pub fn scan() -> Scan {
        Scan::Unavailable
    }

    pub fn open_location_settings() {}
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An RSN element with the given AKM suite types (CCMP group and pairwise).
    fn rsn(akms: &[u8]) -> Vec<u8> {
        let mut body = vec![1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4];
        body.extend_from_slice(&(akms.len() as u16).to_le_bytes());
        for akm in akms {
            body.extend_from_slice(&[0x00, 0x0F, 0xAC, *akm]);
        }
        body.extend_from_slice(&[0, 0]); // RSN capabilities
        let mut ie = vec![48, body.len() as u8];
        ie.extend(body);
        ie
    }

    fn ssid_ie(name: &str) -> Vec<u8> {
        let mut ie = vec![0, name.len() as u8];
        ie.extend_from_slice(name.as_bytes());
        ie
    }

    #[test]
    fn security_is_read_from_the_rsn_element() {
        let with = |akms: &[u8]| {
            let mut ies = ssid_ie("Home");
            ies.extend(rsn(akms));
            security_from_ies(&ies, true)
        };
        assert_eq!(with(&[2]), Security::Personal);
        // WPA2/WPA3 transition: the Hub joins with WPA2
        assert_eq!(with(&[8, 2]), Security::Personal);
        assert_eq!(with(&[8]), Security::Wpa3Only);
        assert_eq!(with(&[1]), Security::Enterprise);
    }

    #[test]
    fn wpa_open_and_wep_are_told_apart() {
        // the old WPA element: Microsoft OUI, type 1, version 1, TKIP, one pairwise, one PSK
        let wpa = [
            221, 22, 0x00, 0x50, 0xF2, 1, 1, 0, 0x00, 0x50, 0xF2, 2, 1, 0, 0x00, 0x50, 0xF2, 2, 1,
            0, 0x00, 0x50, 0xF2, 2,
        ];
        assert_eq!(security_from_ies(&wpa, true), Security::Personal);
        assert_eq!(security_from_ies(&ssid_ie("Cafe"), false), Security::Open);
        assert_eq!(security_from_ies(&ssid_ie("Old"), true), Security::Wep);
        // a cut-off element is not read past its end
        assert_eq!(security_from_ies(&[48, 40, 1, 0], false), Security::Open);
    }

    fn ap(name: &str, khz: u32, rssi: i32, security: Security) -> Heard {
        Heard {
            ssid: name.as_bytes().to_vec(),
            khz,
            rssi,
            security,
        }
    }

    #[test]
    fn the_list_keeps_2_4_ghz_one_row_per_name_best_first() {
        let heard = vec![
            ap("Home", 5_220_000, -40, Security::Personal),
            ap("Home", 2_437_000, -60, Security::Personal),
            ap("Home", 2_412_000, -52, Security::Personal),
            ap("Neighbour", 2_462_000, -45, Security::Personal),
            ap("Only5", 5_745_000, -30, Security::Personal),
            ap("Sae", 2_412_000, -35, Security::Wpa3Only),
            ap("", 2_412_000, -20, Security::Personal),
            ap("\0\0\0", 2_412_000, -20, Security::Personal),
        ];
        let rows = gather(heard, Some(b"Home"));
        let names: Vec<&str> = rows.iter().map(|r| r.ssid.as_str()).collect();
        assert_eq!(names, ["Home", "Neighbour", "Sae"]);
        assert!(rows[0].current);
        assert_eq!(rows[0].rssi, -52);
        assert!(!rows[2].security.joinable());
    }

    #[test]
    fn a_name_with_a_joinable_access_point_is_joinable() {
        let heard = vec![
            ap("Mixed", 2_412_000, -50, Security::Wpa3Only),
            ap("Mixed", 2_437_000, -70, Security::Personal),
        ];
        assert_eq!(gather(heard, None)[0].security, Security::Personal);
    }

    #[test]
    fn the_list_is_capped() {
        let heard = (0..9)
            .map(|i| ap(&format!("Net{i}"), 2_412_000, -40 - i, Security::Personal))
            .collect();
        let rows = gather(heard, None);
        assert_eq!(rows.len(), MAX_SHOWN);
        assert_eq!(rows[0].ssid, "Net0");
    }

    /// On a real computer: `cargo test -- --ignored live_scan --nocapture`. Prints counts and
    /// bands only, never a network's name.
    #[test]
    #[ignore]
    fn live_scan() {
        match scan() {
            Scan::Networks {
                rows,
                own_not_on_2_4,
            } => {
                println!(
                    "{} networks on 2.4 GHz; own not on 2.4: {own_not_on_2_4}",
                    rows.len()
                );
                for row in rows {
                    println!(
                        "  rssi {} {:?} current {}",
                        row.rssi, row.security, row.current
                    );
                }
            }
            other => println!("{other:?}"),
        }
    }
}
