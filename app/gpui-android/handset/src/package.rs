use super::Result;
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeMap,
    io::{Cursor, Read},
};

// Each build trusts one specific Hub and touchscreen pair. Never select the
// expected release from the installed device or the incoming archive.
#[cfg(feature = "runtime-403")]
pub const RELEASE: &str = "4.0.3";
#[cfg(feature = "runtime-403")]
const REVIEW: &str = include_str!("../../firmware/v4.0.3/review.json");
#[cfg(not(feature = "runtime-403"))]
pub const RELEASE: &str = "4.0.2";
// app/desktop/scripts/upgrade_runtime.py. Changes require review of the
// complete file inventory and device compatibility, not just a version bump.
#[cfg(not(feature = "runtime-403"))]
const REVIEW: &str = include_str!("../../firmware/desktop.json");
pub(crate) const BINARIES: [&str; 6] = [
    "busybox",
    "dropbear",
    "dropbearkey",
    "scp",
    "remote_sync",
    "remote_ui",
];
pub(crate) const SCRIPTS: [&str; 4] = [
    "init.sh",
    "remote_watchdog.sh",
    "safe_reboot.sh",
    "factory_reset.sh",
];
pub(crate) const THEMES: [&str; 3] = ["colourful", "dark", "light"];
const BIDI: &str = "remote_bidi_v1";
const FONT: &str = "remote_fonts_v1.bin";

pub(crate) fn digest(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}

pub struct Package {
    pub(crate) archive: Vec<u8>,
    pub(crate) staged: String,
    pub(crate) installed: String,
    pub(crate) ui: String,
    pub(crate) sync: String,
}

fn file_path(path: &str) -> Option<String> {
    if path.len() > 98
        || path.split('/').any(|part| matches!(part, "" | "." | ".."))
        || !path
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"/._-".contains(&b))
    {
        return None;
    }
    if path == "rcS.local" || SCRIPTS.contains(&path) {
        return Some(path.to_owned());
    }
    let target = path.strip_prefix("bin/")?;
    if BINARIES.contains(&target)
        || matches!(target, BIDI | FONT)
        || THEMES
            .iter()
            .any(|theme| target.starts_with(&format!("themes/{theme}/")))
    {
        return Some(target.to_owned());
    }
    None
}

pub(crate) fn arm(image: &[u8]) -> bool {
    image.len() >= 52 && image.starts_with(b"\x7fELF\x01\x01") && image[18..20] == [40, 0]
}

impl Package {
    pub fn parse(bytes: &[u8]) -> Result<Self> {
        // The APK verifier reads this same review record back from the
        // native library. It is compiled in, never loaded from a Hub or ZIP.
        let pins: serde_json::Value = serde_json::from_str(REVIEW).map_err(|_| "bundle")?;
        if pins["version"] != RELEASE || pins["remote_sha256"] != digest(bytes) {
            return Err("bundle");
        }
        Self::read_archive(bytes, RELEASE)
    }

    // Production calls this only after authenticating the complete ZIP.
    fn read_archive(bytes: &[u8], release: &str) -> Result<Self> {
        let expected = crate::update::numbers(release).ok_or("bundle")?;
        let mut zip = zip::ZipArchive::new(Cursor::new(bytes)).map_err(|_| "bundle")?;
        let mut files = BTreeMap::new();
        let mut version = false;
        let mut platform = false;
        for index in 0..zip.len() {
            let mut entry = zip.by_index(index).map_err(|_| "bundle")?;
            if entry.size() == 0 || entry.size() > 2_000_000 || !entry.is_file() {
                return Err("bundle");
            }
            let mut data = Vec::new();
            entry.read_to_end(&mut data).map_err(|_| "bundle")?;
            match entry.name().map_err(|_| "bundle")?.as_ref() {
                "VERSION" if !version && data == format!("{release}\n").as_bytes() => {
                    version = true
                }
                "bin/platform" if !platform && data == b"v4\n" => platform = true,
                name => {
                    let target = file_path(name).ok_or("bundle")?;
                    if (BINARIES.contains(&target.as_str()) || target == BIDI) && !arm(&data) {
                        return Err("bundle");
                    }
                    if target == FONT
                        && (data.len() <= 16 || !data.starts_with(b"HNGFNT1\0\x06\0\0\0"))
                    {
                        return Err("bundle");
                    }
                    if target == "remote_ui" && crate::update::image_version(&data) != Ok(expected)
                    {
                        return Err("bundle");
                    }
                    if files.insert(target, data).is_some() {
                        return Err("bundle");
                    }
                }
            }
        }
        if !version
            || !platform
            || expected[0] != 4
            || files.contains_key(BIDI) != (release != "4.0.2")
            || files.contains_key(FONT) != (release != "4.0.2")
            || !BINARIES
                .iter()
                .chain(&SCRIPTS)
                .chain(&["rcS.local"])
                .all(|n| files.contains_key(*n))
            || !THEMES
                .iter()
                .all(|t| files.keys().any(|n| n.starts_with(&format!("themes/{t}/"))))
        {
            return Err("bundle");
        }
        Self::pack(files)
    }

    pub(crate) fn pack(files: BTreeMap<String, Vec<u8>>) -> Result<Self> {
        let ui = digest(files.get("remote_ui").ok_or("bundle")?);
        let sync = digest(files.get("remote_sync").ok_or("bundle")?);
        let mut builder = tar::Builder::new(Vec::new());
        let mut staged = String::new();
        let mut installed = String::new();
        for (name, data) in files {
            let mut header = tar::Header::new_ustar();
            header.set_size(data.len() as u64);
            header.set_mode(if name.starts_with("themes/") || name == FONT {
                0o644
            } else {
                0o755
            });
            header.set_uid(0);
            header.set_gid(0);
            header.set_mtime(0);
            header.set_cksum();
            builder
                .append_data(&mut header, &name, data.as_slice())
                .map_err(|_| "bundle")?;
            let sha = digest(&data);
            let root = if name == "rcS.local" {
                "/etc/init.d"
            } else {
                "/data"
            };
            staged.push_str(&format!("{sha}  {name}\n"));
            installed.push_str(&format!("{sha}  {root}/{name}\n"));
        }
        let archive = builder.into_inner().map_err(|_| "bundle")?;
        Ok(Self {
            archive,
            staged,
            installed,
            ui,
            sync,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_extra_or_unsafe_archive_paths() {
        for path in [
            "bin/../etc",
            "/data/remote_ui",
            "bin/themes/test/file",
            "bin//busybox",
            "bin/themes/dark/../escape",
            "bin/themes/light/$var",
            "bin/themes/dark/a\nb",
            "boot.sh",
        ] {
            assert_eq!(file_path(path), None, "{path:?}");
        }
        assert!(Package::parse(b"an unreviewed release").is_err());
    }

    #[test]
    #[cfg(feature = "runtime-403")]
    fn pins_match_the_review() {
        let report: serde_json::Value = serde_json::from_str(REVIEW).unwrap();
        assert_eq!(report["version"], RELEASE);
        assert_eq!(report["touchscreen_files"], 255);
        assert_eq!(include_str!("../../../../VERSION").trim(), RELEASE);
    }

    #[test]
    #[cfg(not(feature = "runtime-403"))]
    fn pins_match_the_desktop_release() {
        let report: serde_json::Value = serde_json::from_str(REVIEW).unwrap();
        assert_eq!(report["version"], RELEASE);
        assert!(include_str!("../../../desktop/scripts/upgrade_runtime.py")
            .contains(report["remote_sha256"].as_str().unwrap()));
        assert_eq!(
            include_str!("../../../desktop/assets/hub-version.txt").trim(),
            RELEASE
        );
    }

    #[test]
    #[ignore = "requires the pinned Setup runtime downloaded by suite.ps1"]
    fn verify_shipping_archive() {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .join(format!("../target/setup-runtime-v{RELEASE}.zip"));
        let mut archive = zip::ZipArchive::new(std::fs::File::open(path).unwrap()).unwrap();
        let mut remote = Vec::new();
        archive
            .by_name("remote.zip")
            .unwrap()
            .read_to_end(&mut remote)
            .unwrap();
        let package = Package::parse(&remote).unwrap();
        let expected = if cfg!(feature = "runtime-403") { 253 } else { 251 };
        assert_eq!(package.staged.lines().count(), expected);
        assert_eq!(package.installed.lines().count(), expected);
        assert!(package.installed.contains("  /etc/init.d/rcS.local\n"));
        let mut count = 0;
        for entry in tar::Archive::new(package.archive.as_slice())
            .entries()
            .unwrap()
        {
            let mut entry = entry.unwrap();
            let mut data = Vec::new();
            entry.read_to_end(&mut data).unwrap();
            let path = entry.path().unwrap().to_string_lossy().replace('\\', "/");
            assert!(package
                .staged
                .contains(&format!("{}  {path}\n", digest(&data))));
            if path == "remote_ui" {
                assert_eq!(
                    crate::update::version(&data).unwrap(),
                    crate::update::numbers(RELEASE).unwrap()
                );
            }
            count += 1;
        }
        assert_eq!(count, expected);
        remote[7] ^= 1;
        assert!(Package::parse(&remote).is_err());
    }

    #[test]
    #[ignore = "set HNG_REVIEW_REMOTE to the offline 4.0.3 candidate path"]
    fn check_next_archive_offline() {
        // The published desktop build must still reject this separate candidate.
        let path = std::env::var_os("HNG_REVIEW_REMOTE").expect("supply the local review ZIP");
        let bytes = std::fs::read(path).unwrap();
        if RELEASE == "4.0.2" {
            assert!(Package::parse(&bytes).is_err());
        }
        let package = Package::read_archive(&bytes, "4.0.3").unwrap();
        assert_eq!(package.staged.lines().count(), 253);
        for name in [BIDI, FONT] {
            assert!(package.installed.contains(&format!("  /data/{name}\n")));
        }
        assert!(Package::read_archive(&bytes, "4.0.2").is_err());
        let root = tempfile::tempdir().unwrap();
        zip::ZipArchive::new(Cursor::new(bytes))
            .unwrap()
            .extract(root.path())
            .unwrap();
        hng_core::remote::deploy::check_bundle(root.path(), "4.0.3", None).unwrap();
    }
}
