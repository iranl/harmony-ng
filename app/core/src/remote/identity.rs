//! Factory identity and stock `/sys/sysinfo` parsing for Harmony touchscreen remotes.

use std::collections::HashMap;

use sha2::{Digest as _, Sha256};

/// Map from factory `skin` decimal/hex ID to human-readable touchscreen model name.
pub fn model_name(skin: u32) -> Option<&'static str> {
    match skin {
        99 => Some("Touch"),
        100 => Some("Ultimate"),
        102 => Some("Ultimate One"),
        105 | 108 => Some("Ultimate Home"),
        111 => Some("Elite"),
        112 => Some("950"),
        116 => Some("Pro 2400"),
        _ => None,
    }
}

/// Validates a `YYYYMMDDHHMMSS-NNNNNN` factory serial / unitid (`14 digits - 6 digits`).
pub fn valid_unit_id(raw: &str) -> bool {
    let Some((left, right)) = raw.split_once('-') else {
        return false;
    };
    left.len() == 14
        && right.len() == 6
        && left.bytes().all(|b| b.is_ascii_digit())
        && right.bytes().all(|b| b.is_ascii_digit())
}

/// Parses a decimal (`100`) or hex (`0x64`) skin string.
pub fn parse_skin(raw: &str) -> Option<u32> {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return None;
    }
    if let Some(hex) = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
    {
        if hex.is_empty() || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
            return None;
        }
        u32::from_str_radix(hex, 16).ok()
    } else {
        if !trimmed.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        trimmed.parse::<u32>().ok()
    }
}

/// SHA-256 hex token of the unit ID / serial number.
pub fn sha256_hex(bytes: &[u8]) -> String {
    Sha256::digest(bytes)
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

/// Parses the `harmony!` length-prefixed factory record block (`mfg` UBI/MTD partition).
///
/// Mirrors `payload/source/mfg_id.c` and returns `(model_name, token)`.
pub fn parse_mfg_identity(blob: &[u8]) -> Result<(String, String), &'static str> {
    const MAGIC: &[u8; 8] = b"harmony!";
    let start = if blob.len() >= 0x9008 && &blob[0x9000..0x9008] == MAGIC {
        0x9000
    } else if blob.len() >= 8 && &blob[..8] == MAGIC {
        0
    } else {
        return Err("identity");
    };
    let mut pos = start + 8;

    let read_record = |pos: &mut usize| -> Result<Vec<u8>, &'static str> {
        if *pos + 4 > blob.len() {
            return Err("identity");
        }
        let len = u32::from_be_bytes([blob[*pos], blob[*pos + 1], blob[*pos + 2], blob[*pos + 3]])
            as usize;
        *pos += 4;
        if len > 4096 || *pos + len > blob.len() {
            return Err("identity");
        }
        let slice = &blob[*pos..*pos + len];
        *pos += len;
        Ok(trim_record(slice).to_vec())
    };

    let mut skin_raw: Option<String> = None;
    let mut unit_raw: Option<String> = None;
    while pos + 8 <= blob.len() {
        let name = read_record(&mut pos)?;
        if name.is_empty() {
            break;
        }
        let value = read_record(&mut pos)?;
        if name == b"skin" {
            skin_raw = Some(String::from_utf8_lossy(&value).into_owned());
        } else if name == b"unitid" {
            unit_raw = Some(String::from_utf8_lossy(&value).into_owned());
        }
        if skin_raw.is_some() && unit_raw.is_some() {
            break;
        }
    }

    let unit = unit_raw.ok_or("identity")?;
    let skin_str = skin_raw.ok_or("identity")?;
    if !valid_unit_id(&unit) {
        return Err("identity");
    }
    let skin = parse_skin(&skin_str).ok_or("identity")?;
    let model = model_name(skin).ok_or("unsupported")?;
    Ok((model.to_owned(), sha256_hex(unit.as_bytes())))
}

/// Stock `/sys/sysinfo` identity result.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct StockInfo {
    pub model: String,
    pub token: String,
    pub version: String,
}

/// Parses `/sys/sysinfo` read over stock USB HID.
pub fn parse_stock_sysinfo(bytes: &[u8]) -> Result<StockInfo, &'static str> {
    let mut map: HashMap<String, String> = HashMap::new();
    for (k, v) in crate::hub::status::key_values(bytes) {
        map.entry(k).or_insert(v);
    }

    let skin_raw = map.get("skin").map(|s| s.trim()).unwrap_or("");
    let skin = parse_skin(skin_raw).ok_or("identity")?;
    let model = model_name(skin).ok_or("unsupported")?;

    let serial = map.get("serial_number").map(|s| s.trim()).unwrap_or("");
    let version = ["fw_ver", "sw_version", "fw_version", "version"]
        .into_iter()
        .find_map(|k| map.get(k).map(|s| s.trim()).filter(|s| !s.is_empty()))
        .unwrap_or("");

    if !valid_unit_id(serial) || !valid_version(version) {
        return Err("stock_identity");
    }

    Ok(StockInfo {
        model: model.to_owned(),
        token: sha256_hex(serial.as_bytes()),
        version: version.to_owned(),
    })
}

fn valid_version(v: &str) -> bool {
    let parts: Vec<&str> = v.split('.').collect();
    (3..=4).contains(&parts.len())
        && parts
            .iter()
            .all(|p| !p.is_empty() && p.len() <= 5 && p.bytes().all(|b| b.is_ascii_digit()))
}

fn trim_record(bytes: &[u8]) -> &[u8] {
    let is_pad = |b: u8| matches!(b, 0 | b' ' | b'\r' | b'\n' | b'\t');
    let start = bytes.iter().position(|&b| !is_pad(b)).unwrap_or(bytes.len());
    let end = bytes[start..]
        .iter()
        .rposition(|&b| !is_pad(b))
        .map_or(start, |idx| start + idx + 1);
    &bytes[start..end]
}

#[cfg(test)]
mod tests {
    use super::*;

    fn factory_blob(skin: &[u8], offset: usize) -> Vec<u8> {
        let mut out = vec![0u8; offset];
        out.extend_from_slice(b"harmony!");
        for item in [
            b"unitid".as_slice(),
            b"12345678901234-000000".as_slice(),
            b"skin".as_slice(),
            skin,
        ] {
            out.extend_from_slice(&(item.len() as u32).to_be_bytes());
            out.extend_from_slice(item);
        }
        out
    }

    #[test]
    fn models_and_malformed_records() {
        for (skin, name) in [
            (b"0x64".as_slice(), "Ultimate"),
            (b"102", "Ultimate One"),
            (b"105", "Ultimate Home"),
            (b"108", "Ultimate Home"),
            (b"111", "Elite"),
            (b"112", "950"),
            (b"116", "Pro 2400"),
            (b"99", "Touch"),
        ] {
            let (model, token) = parse_mfg_identity(&factory_blob(skin, 0x9000)).unwrap();
            assert_eq!(model, name);
            assert_eq!(token.len(), 64);
            let (model0, token0) = parse_mfg_identity(&factory_blob(skin, 0)).unwrap();
            assert_eq!((model0, token0), (model, token));
        }
        assert_eq!(
            parse_mfg_identity(&factory_blob(b"106", 0x9000)),
            Err("unsupported")
        );
        assert_eq!(
            parse_mfg_identity(&factory_blob(b"115", 0x9000)),
            Err("unsupported")
        );
        let truncated = factory_blob(b"100", 0x9000);
        assert_eq!(
            parse_mfg_identity(&truncated[..truncated.len() - 1]),
            Err("identity")
        );
        assert_eq!(parse_mfg_identity(b"not a remote"), Err("identity"));
    }

    #[test]
    fn stock_sysinfo_validates_fields() {
        let raw = b"skin,0x64\0serial_number,12345678901234-000000\0fw_ver,4.15.330\0";
        let info = parse_stock_sysinfo(raw).unwrap();
        assert_eq!(info.model, "Ultimate");
        assert_eq!(info.version, "4.15.330");
        assert_eq!(info.token, sha256_hex(b"12345678901234-000000"));

        assert_eq!(
            parse_stock_sysinfo(b"skin,0x64\0serial_number,bad\0fw_ver,4.15.330\0"),
            Err("stock_identity")
        );
        assert_eq!(
            parse_stock_sysinfo(b"skin,97\0serial_number,12345678901234-000000\0fw_ver,4.15.330\0"),
            Err("unsupported")
        );
    }
}
