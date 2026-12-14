//! The same archive schema and modulated Pronto subset as the Apple device library.
//! Public archive requests never use a Hub client, account, address or typed search text.
use super::io::{id, inventory, Link, Result};
use serde_json::{json, Value};
use std::{collections::HashSet, time::Duration};

const LIMIT: u64 = 4_000_000;
const HOST: &str =
    "https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/";
const UNAVAILABLE: &str =
    "Couldn’t read the Harmony IR Archive. Check your internet connection and try again.";
const INVALID: &str = "This archive entry is invalid or unsupported.";
const NONE: &str = "No usable infrared commands are published for this model. Try another entry.";
const UNCERTAIN:&str="The Hub may have saved part of this device. Refresh Devices and check its commands before retrying.";
#[derive(Clone, Debug)]
pub struct Item {
    pub title: String,
    pub path: String,
    pub number: u64,
}
pub fn search_key(s: &str) -> String {
    s.chars()
        .filter(|c| c.is_alphanumeric())
        .flat_map(char::to_lowercase)
        .collect()
}
fn segment(s: &str) -> bool {
    !matches!(s, "" | "." | "..")
        && s.len() < 240
        && s.bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"._-".contains(&c))
}
fn path_ok(s: &str) -> bool {
    s.len() < 512 && s.ends_with(".json") && s.split('/').all(segment)
}
pub(super) fn clean(s: &str) -> bool {
    !s.trim().is_empty()
        && s.len() <= 96
        && !s.contains(['<', '>'])
        && !s.contains(char::is_control)
}

fn fetch(path: &str) -> Result<Value> {
    if !path_ok(path) {
        return Err(INVALID.into());
    }
    let _ = rustls::crypto::aws_lc_rs::default_provider().install_default();
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .proxy(None)
        .max_redirects(0)
        .timeout_global(Some(Duration::from_secs(20)))
        .build()
        .into();
    let bytes = agent
        .get(format!("{HOST}{path}"))
        .call()
        .map_err(|_| UNAVAILABLE)?
        .body_mut()
        .with_config()
        .limit(LIMIT)
        .read_to_vec()
        .map_err(|_| UNAVAILABLE)?;
    serde_json::from_slice(&bytes).map_err(|_| INVALID.into())
}
fn items(v: Value, brands: bool) -> Result<Vec<Item>> {
    let mut result = Vec::new();
    for row in v.as_array().ok_or(INVALID)? {
        let Some(path) = row[if brands { "s" } else { "f" }]
            .as_str()
            .filter(|p| segment(p))
        else {
            continue;
        };
        let Some(number) = row[if brands { "c" } else { "id" }].as_u64() else {
            continue;
        };
        let name = row[if brands { "n" } else { "m" }]
            .as_str()
            .unwrap_or("")
            .trim();
        let title = if clean(name) {
            name.into()
        } else if !brands {
            format!("Model #{number}")
        } else {
            continue;
        };
        result.push(Item {
            title,
            path: path.into(),
            number,
        });
    }
    if result.is_empty() {
        Err(INVALID.into())
    } else {
        Ok(result)
    }
}
pub fn browse(brand: Option<&Item>, demo: bool) -> Result<Vec<Item>> {
    if demo {
        return match brand {
            None => items(
                json!([{"n":"Sony","s":"sony","c":1},{"n":"Samsung","s":"samsung","c":1},{"n":"LG","s":"lg","c":1},{"n":"Denon","s":"denon","c":1}]),
                true,
            ),
            Some(b) => items(
                json!([{"m":match b.path.as_str(){"sony"=>"BRAVIA X90L","lg"=>"OLED C3","samsung"=>"Q80C",_=>"AVR-X1700H"},"id":10,"f":"demo.json"}]),
                false,
            ),
        };
    }
    if let Some(brand) = brand {
        items(fetch(&format!("devices/{}/index.json", brand.path))?, false)
    } else {
        if fetch("manifest.json")?["schemaVersion"] != 2 {
            return Err(INVALID.into());
        }
        items(fetch("index.json")?, true)
    }
}

fn pronto(raw: &str) -> Option<String> {
    if raw.len() >= 16384 {
        return None;
    }
    let words = raw
        .split_whitespace()
        .map(|w| {
            if w.len() == 4 && w.bytes().all(|b| b.is_ascii_hexdigit()) {
                u16::from_str_radix(w, 16).ok()
            } else {
                None
            }
        })
        .collect::<Option<Vec<_>>>()?;
    if words.len() < 6
        || words[0] != 0
        || !(16..=1024).contains(&words[1])
        || words.len() != 4 + 2 * (words[2] as usize + words[3] as usize)
        || words[4..].contains(&0)
    {
        return None;
    }
    Some(
        raw.split_whitespace()
            .collect::<Vec<_>>()
            .join(" ")
            .to_ascii_uppercase(),
    )
}

#[derive(Debug, Clone)]
pub struct Profile {
    pub brand: String,
    pub model: String,
    pub commands: Vec<Value>,
    pub skipped: usize,
}
impl Profile {
    fn read(brand: &Item, model: &Item, doc: Value) -> Result<Self> {
        let rows = doc["commands"].as_array().ok_or(NONE)?;
        let mut seen = HashSet::new();
        let commands: Vec<_> = rows
            .iter()
            .filter_map(|row| {
                let name = row["name"].as_str()?.trim();
                let raw = pronto(row["pronto"].as_str()?)?;
                if !clean(name) || !seen.insert(name.to_lowercase()) {
                    return None;
                }
                Some(json!({"name":name,"raw":raw}))
            })
            .collect();
        if commands.is_empty() {
            return Err(NONE.into());
        }
        Ok(Self {
            brand: brand.title.clone(),
            model: model.title.clone(),
            skipped: rows.len() - commands.len(),
            commands,
        })
    }
    pub fn lookup(brand: &Item, model: &Item, demo: bool) -> Result<Self> {
        if demo {
            let c: Vec<_> = [
                "PowerOn",
                "PowerOff",
                "InputHDMI1",
                "VolumeUp",
                "VolumeDown",
                "Mute",
                "Menu",
                "DirectionUp",
                "DirectionDown",
                "Select",
                "Back",
                "Play",
                "Pause",
            ]
            .into_iter()
            .map(|name| json!({"name":name,"pronto":"0000 006D 0001 0000 0010 0020"}))
            .collect();
            return Self::read(brand, model, json!({"commands":c}));
        }
        let record = fetch(&format!("devices/{}/{}", brand.path, model.path))?;
        if record["globalDeviceId"] != model.number {
            return Err(INVALID.into());
        }
        let path = record["codeset"]
            .as_str()
            .filter(|p| p.starts_with("codesets/"))
            .ok_or(NONE)?;
        Self::read(brand, model, fetch(path)?)
    }
    pub fn install(&self, link: &Link, name: &str) -> Result<()> {
        let name = name.trim();
        if !clean(name) || self.commands.is_empty() {
            return Err("Choose commands and a device name of up to 96 bytes.".into());
        }
        let before = inventory(link)?;
        if before.iter().any(|v| {
            v["name"]
                .as_str()
                .is_some_and(|s| s.trim().eq_ignore_ascii_case(name))
        }) {
            return Err("There’s already a device with this name. Choose a different name.".into());
        }
        let mut saved: Option<Value> = None;
        let mut start = 0;
        while start < self.commands.len() {
            let mut bytes = 0;
            let mut end = start;
            while end < self.commands.len() {
                bytes += self.commands[end].to_string().len() + 1;
                if bytes > 60 * 1024 {
                    break;
                }
                end += 1;
            }
            if end == start {
                return Err(INVALID.into());
            }
            let batch = &self.commands[start..end];
            let key = if let Some(prev) = &saved {
                let key = id(prev)?;
                if !inventory(link)?.contains(prev) {
                    return Err(UNCERTAIN.into());
                }
                let reply = link
                    .write("commands-batch", json!({"deviceId":key,"commands":batch}))
                    .map_err(|_| UNCERTAIN)?;
                if reply["count"] != batch.len() {
                    return Err(UNCERTAIN.into());
                }
                key
            } else {
                let reply=link.write("device-save",json!({"name":name,"manufacturer":self.brand,"model":self.model,"type":"IR","controlPort":7,"commands":batch})).map_err(|_|UNCERTAIN)?;
                let key = id(&json!({"id":reply.get("deviceId").unwrap_or(&reply["id"])}))
                    .map_err(|_| UNCERTAIN)?;
                if before.iter().any(|v| id(v).ok().as_ref() == Some(&key)) {
                    return Err(UNCERTAIN.into());
                }
                key
            };
            let row = inventory(link)
                .map_err(|_| UNCERTAIN)?
                .into_iter()
                .find(|v| id(v).ok().as_ref() == Some(&key))
                .ok_or(UNCERTAIN)?;
            let codes = row["commands"].as_array().ok_or(UNCERTAIN)?;
            if row["name"] != name
                || row["manufacturer"] != self.brand
                || row["model"] != self.model
                || row.get("plugin").is_some_and(|p| !p.is_null())
                || row.get("transports").is_some()
                || !self.commands[..end].iter().all(|cmd| {
                    codes.iter().any(|c| {
                        c["name"] == cmd["name"]
                            && (c["raw"] == cmd["raw"] || c["keyCode"] == cmd["raw"])
                    })
                })
            {
                return Err(UNCERTAIN.into());
            }
            saved = Some(row);
            start = end;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn refuses_non_archive_paths_and_invalid_codes() {
        for path in [
            "../a.json",
            "https://example.org/a.json",
            "/a.json",
            "devices/a%2Fb.json",
            "devices/a.json?token",
        ] {
            assert!(!path_ok(path))
        }
        assert!(path_ok("codesets/a-2.json"));
        assert!(pronto("0000 006D 0001 0000 0010 0020").is_some());
        for raw in [
            "",
            "0000 006D 0001 0000 0010",
            "0000 006D 0001 0000 0010 0000",
            "0200 006D 0001 0000 0010 0020",
        ] {
            assert!(pronto(raw).is_none())
        }
    }
}
