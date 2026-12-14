//! Linux Wi-Fi list. NetworkManager is optional. We never request secrets,
//! change the computer's connection, or surface command output on failure.
use super::{gather, Heard, Scan, Security};

pub fn scan() -> Scan {
    let result = std::process::Command::new("nmcli")
        .env("LC_ALL", "C.UTF-8")
        .args([
            "--wait",
            "6",
            "--colors",
            "no",
            "--terse",
            "--escape",
            "no",
            "--fields",
            "IN-USE,FREQ,SIGNAL,SECURITY,SSID",
            "device",
            "wifi",
            "list",
            "--rescan",
            "auto",
        ])
        .output();
    match result {
        Ok(output) if output.status.success() => networks(&output.stdout),
        _ => Scan::Unavailable,
    }
}

pub fn open_location_settings() {}

fn networks(bytes: &[u8]) -> Scan {
    let mut current = None;
    let mut heard = Vec::new();
    for line in bytes.split(|&b| b == b'\n') {
        let Ok(line) = std::str::from_utf8(line) else {
            continue;
        };
        // The SSID is last so ':' and '\' in names need no escape processing.
        let mut fields = line.splitn(5, ':');
        let active = fields.next() == Some("*");
        let Some(freq) = fields
            .next()
            .and_then(|s| s.split_whitespace().next())
            .and_then(|f| f.parse::<u32>().ok())
        else {
            continue;
        };
        let Some(signal) = fields
            .next()
            .and_then(|s| s.parse::<i32>().ok())
            .filter(|s| (0..=100).contains(s))
        else {
            continue;
        };
        let Some(security) = fields.next() else {
            continue;
        };
        let Some(name) = fields
            .next()
            .filter(|s| !s.is_empty() && s.len() <= 32 && !s.contains(char::is_control))
        else {
            continue;
        };
        let security = match security {
            "" | "--" => Security::Open,
            s if s.contains("802.1X") || s.contains("EAP") => Security::Enterprise,
            s if s.contains("WEP") => Security::Wep,
            s if s
                .split_ascii_whitespace()
                .any(|word| matches!(word, "WPA1" | "WPA2" | "WPA")) =>
            {
                Security::Personal
            }
            s if s.contains("WPA3") || s.contains("OWE") => Security::Wpa3Only,
            _ => continue,
        };
        let ssid = name.as_bytes().to_vec();
        if active {
            current = Some(ssid.clone());
        }
        // Approximate NetworkManager's quality percentage for the signal label.
        heard.push(Heard {
            ssid,
            khz: freq.saturating_mul(1000),
            rssi: signal / 2 - 100,
            security,
        });
    }
    let rows = gather(heard, current.as_deref());
    Scan::Networks {
        own_not_on_2_4: current.is_some() && !rows.iter().any(|r| r.current),
        rows,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nmcli_keeps_names_and_the_current_network_across_bands() {
        let Scan::Networks {rows,own_not_on_2_4} = networks(
            b"*:5180 MHz:95:WPA2:home:tv\\room\n:2437 MHz:40:WPA2 WPA3:home:tv\\room\n:2412:88::Cafe\n:2452:50:WPA2 802.1X:Work\n:2412:73:WPA3:Modern\n:2437:0:WEP:\n") else {panic!()};
        assert!(!own_not_on_2_4);
        assert_eq!(rows.len(), 4);
        assert!(rows[0].current);
        assert_eq!(rows[0].ssid, r"home:tv\room");
        assert_eq!(rows[0].security, Security::Personal);
        assert_eq!(rows[1].security, Security::Open);
        assert_eq!(rows[2].security, Security::Wpa3Only);
        assert_eq!(rows[3].security, Security::Enterprise);
    }

    #[test]
    fn five_only_and_malformed_records_are_never_offered() {
        let Scan::Networks {rows,own_not_on_2_4} = networks(
            b"*:5210 MHz:55:WPA2:Only5\n:2412:500:WPA:Bad\n:2457:70:Unknown:Not open\n:2412:50::\xff\n:broken\n") else {panic!()};
        assert!(rows.is_empty());
        assert!(own_not_on_2_4);
    }
}
