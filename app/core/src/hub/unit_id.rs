//! Match the stock USB serial to the factory unitid (payload/source/mfg_id.h).
//! Only the fingerprint survives the read. Neither serial nor fingerprint is logged.
use crate::hub_ssh::{Remote, SshError};
use sha2::{Digest, Sha256};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::Duration;

#[derive(Clone, Copy, PartialEq, Eq)]
pub struct UnitId([u8; 32]);

impl std::fmt::Debug for UnitId {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("UnitId(<private>)")
    }
}

// The first record only. Never request the following factory key or certificate.
const HEADER: &[u8] = b"harmony!\0\0\0\x06unitid\0\0\0\x15";
const RECORD_LEN: usize = 43;
// The stock Hub may already have an owner SSH session but no dd applet.
// Its Lua interpreter can read exactly the same 43 bytes before any tools
// are staged. Both paths require a valid factory header and serial.
const READ_ID: &str = r#"part=$(grep '"mfg"' /proc/mtd | cut -d: -f1)
case "$part" in mtd[0-9]|mtd[0-9][0-9]) ;; *) exit 1 ;; esac
if command -v dd >/dev/null 2>&1; then
    dd if="/dev/$part" bs=4096 skip=9 count=1 2>/dev/null | dd bs=1 count=43 2>/dev/null
elif [ -x /usr/bin/lua ]; then
    MFG="/dev/$part" /usr/bin/lua -e 'local f=assert(io.open(os.getenv("MFG"),"rb")); assert(f:seek("set",36864)==36864); local r=assert(f:read(43)); f:close(); assert(#r==43); io.write(r)'
else
    exit 1
fi"#;

impl UnitId {
    /// Network login after installation must use the same physical unit.
    pub fn matches_account(self, selected: &super::account::Target) -> bool {
        selected.matches_factory_digest(&self.0)
    }

    pub fn from_serial(serial: &str) -> Option<Self> {
        let bytes = serial.as_bytes();
        if bytes.len() != 21
            || bytes[14] != b'-'
            || !bytes[..14]
                .iter()
                .chain(&bytes[15..])
                .all(u8::is_ascii_digit)
        {
            return None;
        }
        Some(Self(Sha256::digest(bytes).into()))
    }

    fn from_record(bytes: &[u8]) -> Option<Self> {
        Self::from_serial(std::str::from_utf8(bytes.strip_prefix(HEADER)?).ok()?)
    }

    pub fn from_session(remote: &mut dyn Remote) -> Result<Option<Self>, SshError> {
        let out = remote.exec(READ_ID, b"", Duration::from_secs(10))?;
        Ok(if out.success() {
            Self::from_record(&out.stdout)
        } else {
            None
        })
    }

    pub fn from_backup(dir: &Path) -> Option<Self> {
        let mut file = std::fs::File::open(dir.join("mfg.bin")).ok()?;
        file.seek(SeekFrom::Start(0x9000)).ok()?;
        let mut bytes = [0; RECORD_LEN];
        file.read_exact(&mut bytes).ok()?;
        Self::from_record(&bytes)
    }

    /// Local enrollment and backup key. Do not include this in agent responses.
    pub fn fingerprint(self) -> String {
        format!(
            "{:032x}",
            u128::from_be_bytes(self.0[..16].try_into().unwrap())
        )
    }

    pub fn backup_dir(self, backups: &Path) -> PathBuf {
        backups.join(format!("hub-{}", self.fingerprint()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn factory_record_must_match_usb_and_stay_private() {
        let serial = "12345678901234-123456";
        let unit = UnitId::from_serial(serial).unwrap();
        let record = [HEADER, serial.as_bytes()].concat();
        assert_eq!(UnitId::from_record(&record), Some(unit));
        assert_eq!(UnitId::from_record(&record[..42]), None);
        assert_eq!(UnitId::from_serial("12345678901234-12345/"), None);
        let other = UnitId::from_serial("12345678901234-123457").unwrap();
        let dir = Path::new("backups");
        assert_ne!(unit.backup_dir(dir), other.backup_dir(dir));
        assert!(!format!("{unit:?} {:?}", unit.backup_dir(dir)).contains(serial));
    }
}
