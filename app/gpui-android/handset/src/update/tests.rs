use super::*;
use std::{
    collections::BTreeMap,
    fs,
    io::{self, Write},
};

fn metadata(id: &[u8], model: &[u8]) -> Vec<u8> {
    let mut out = b"harmony!".to_vec();
    for field in [&b"skin"[..], model, &b"unitid"[..], id] {
        out.extend_from_slice(&(field.len() as u32).to_be_bytes());
        out.extend_from_slice(field);
    }
    out
}
fn image(v: &str) -> Vec<u8> {
    let mut data = vec![0; 64];
    data[..6].copy_from_slice(b"\x7fELF\x01\x01");
    data[18] = 40;
    data.extend_from_slice(v.as_bytes());
    data.push(0);
    data
}
fn package() -> Package {
    Package::pack(BTreeMap::from([
        ("remote_ui".into(), image(RELEASE)),
        ("remote_sync".into(), image("sync")),
    ]))
    .unwrap()
}
fn tar(source: &[u8], skip: Option<&str>) -> Vec<u8> {
    let mut builder = tar::Builder::new(Vec::new());
    for (name, data) in [
        ("data/remote_ui", source),
        ("etc/init.d/rcS.local", b"boot"),
        ("opt/luadraws/luadraws", b"original"),
    ] {
        if skip == Some(name) {
            continue;
        }
        let mut h = tar::Header::new_ustar();
        h.set_size(data.len() as u64);
        h.set_mode(0o700);
        h.set_cksum();
        builder.append_data(&mut h, name, data).unwrap();
    }
    builder.into_inner().unwrap()
}

struct Device {
    connected: bool,
    host: &'static str,
    space: u64,
    target: Vec<u8>,
    image: Vec<u8>,
    backup: Vec<u8>,
    calls: Vec<&'static str>,
    fail: Option<&'static str>,
    changed: Option<&'static str>,
    running: Vec<u8>,
}

impl Default for Device {
    fn default() -> Self {
        let image = image("4.0.1");
        let package = package();
        Self {
            connected: true,
            host: "owner-verified-host",
            space: 600 * 1024 * 1024,
            target: metadata(b"12345678901234-123456", b"111"),
            backup: tar(&image, None),
            image,
            calls: vec![],
            fail: None,
            changed: None,
            running: format!(
                "{}  /proc/22/exe\n{}  /data/remote_ui\n{}  /data/remote_sync\n",
                package.ui, package.ui, package.sync
            )
            .into_bytes(),
        }
    }
}

impl Connection for Device {
    fn route(&self) -> Result<()> {
        if self.connected {
            Ok(())
        } else {
            Err("route")
        }
    }
    fn host_key(&self) -> &str {
        self.host
    }
    fn free_bytes(&self) -> u64 {
        self.space
    }
    fn command(&mut self, c: &str, data: &[u8], _: Duration) -> Result<Vec<u8>> {
        let (op, answer) = match c {
            MFG => ("identify", self.target.clone()),
            CURRENT => ("runtime", self.image.clone()),
            PREFLIGHT => ("ready", b"19000\n".to_vec()),
            STAGE => {
                assert_eq!(data, package().archive);
                ("stage", vec![])
            }
            CHECK_STAGE => {
                assert_eq!(data, package().staged.as_bytes());
                ("staged", vec![])
            }
            CANCEL_STAGE => ("discard", vec![]),
            ACTIVATE => {
                assert_eq!(data, package().installed.as_bytes());
                ("commit", vec![])
            }
            CHECK_INSTALLED => {
                assert_eq!(data, package().installed.as_bytes());
                ("readback", vec![])
            }
            RESTART => ("restart", b"verified\n".to_vec()),
            RUNNING => ("verify", self.running.clone()),
            _ => panic!("unexpected action"),
        };
        self.calls.push(op);
        if self.changed == Some(op) {
            self.target = metadata(b"12345678901234-999999", b"111");
        }
        if self.fail == Some(op) {
            Err("interrupted")
        } else {
            Ok(answer)
        }
    }
    fn stream(&mut self, c: &str, out: &mut dyn Write) -> Result<()> {
        assert_eq!(c, backup::READ);
        self.calls.push("archive");
        if self.changed == Some("archive") {
            self.target = metadata(b"12345678901234-999999", b"111");
        }
        io::copy(&mut self.backup.as_slice(), out).map_err(|_| "io")?;
        if self.fail == Some("archive") {
            Err("short")
        } else {
            Ok(())
        }
    }
}

#[test]
fn parse_supported_units_and_reject_truncated_manufacturing_records() {
    let data = metadata(b"12345678901234-123456", b"0x6f\0");
    assert_eq!(identity(&data).unwrap().0, "Elite");
    for i in 0..data.len() {
        assert!(identity(&data[..i]).is_err());
    }
    let mut padded = vec![0; 0x9000];
    padded.extend_from_slice(&data);
    assert_eq!(identity(&padded), identity(&data));
    assert!(identity(&metadata(b"12345678901234-12345a", b"99")).is_err());
    assert!(identity(&metadata(b"12345678901234-123456", b"+99")).is_err());
    assert_eq!(
        identity(&metadata(b"12345678901234-123456", b"123")),
        Err("unsupported")
    );
    for n in [99, 100, 102, 105, 108, 111, 112, 116] {
        assert!(identity(&metadata(
            b"12345678901234-123456",
            n.to_string().as_bytes()
        ))
        .is_ok());
    }
}

#[test]
fn check_is_read_only_and_requires_owner_route_supported_version_and_space() {
    let mut d = Device::default();
    let p = package();
    let review = inspect(&mut d, &p).unwrap();
    assert_eq!(review.model, "Elite");
    assert_eq!(d.calls, ["identify", "runtime", "ready"]);
    d.connected = false;
    assert_eq!(inspect(&mut d, &p).err(), Some("route"));
    d.connected = true;
    d.space = 500 * 1024 * 1024;
    assert_eq!(inspect(&mut d, &p).err(), Some("space"));
    for value in [
        "",
        "4.0.4",
        "5.0.0",
        "4.0.1\0\x004.1.0",
        "4.0.2-dev",
        "4.0.1\0\x0010.0.0",
        "4.0.1\0\x004.0.3-rc1",
    ] {
        assert!(version(&image(value)).is_err());
    }
    assert!(version(b"older software").is_err());
    let mut mips = image("4.0.1");
    mips[18] = 8;
    assert!(version(&mips).is_err());
}

#[test]
fn interrupted_confirmation_checks_all_paths_and_live_image_without_replay() {
    let p = package();
    let mut d = Device::default();
    let old = inspect(&mut d, &p).unwrap();
    assert_eq!(already_installed(&mut d, &p, &old), Ok(false));
    d.image = image(RELEASE);
    let current = inspect(&mut d, &p).unwrap();
    assert_eq!(already_installed(&mut d, &p, &current), Ok(true));
    d.fail = Some("readback");
    assert_eq!(already_installed(&mut d, &p, &current), Err("interrupted"));
    d.fail = None;
    let live = d.running.clone();
    for bad in ["remote_ui", "remote_sync", "/proc/22/exe"] {
        d.running = String::from_utf8_lossy(&live)
            .replace(bad, "different")
            .into_bytes();
        assert_eq!(already_installed(&mut d, &p, &current), Err("unconfirmed"));
    }
    assert!(d.calls.iter().all(|op| matches!(
        *op,
        "identify" | "runtime" | "ready" | "readback" | "verify"
    )));
}

#[test]
fn changed_remote_or_host_key_is_never_upgraded() {
    let tmp = tempfile::tempdir().unwrap();
    let p = package();
    for step in ["host", "image", "archive", "stage", "readback"] {
        let mut device = Device::default();
        let review = inspect(&mut device, &p).unwrap();
        match step {
            "host" => device.host = "another-host",
            "image" => device.image = image("4.0.0"),
            _ => device.changed = Some(step),
        }
        let error = install(&mut device, &p, &review.token, tmp.path()).err();
        assert_eq!(error, Some("changed"), "{step}");
        if matches!(step, "host" | "image") {
            assert!(!device.calls.contains(&"archive"));
        }
        if step != "readback" {
            assert!(!device.calls.contains(&"commit"));
        }
        assert!(!device.calls.contains(&"restart"));
    }
}

#[test]
fn incomplete_missing_or_wrong_backup_blocks_staging_and_cleans_partial_file() {
    let p = package();
    for case in [
        "payload",
        "end",
        "trailing",
        "wrong-image",
        "data/remote_ui",
        "etc/init.d/rcS.local",
        "opt/luadraws/luadraws",
        "interrupted",
    ] {
        let mut d = Device::default();
        let review = inspect(&mut d, &p).unwrap();
        let tmp = tempfile::tempdir().unwrap();
        match case {
            "payload" => d.backup.truncate(900),
            "end" => d.backup.truncate(d.backup.len() - 512),
            "trailing" => *d.backup.last_mut().unwrap() = 1,
            "wrong-image" => d.backup = tar(&image("4.0.0"), None),
            "interrupted" => d.fail = Some("archive"),
            path => d.backup = tar(&d.image, Some(path)),
        }
        assert_eq!(
            install(&mut d, &p, &review.token, tmp.path()).err(),
            Some("backup"),
            "{case}"
        );
        assert!(!d.calls.contains(&"stage"));
        assert_eq!(
            fs::read_dir(tmp.path().join(review.unit)).unwrap().count(),
            0
        );
    }
}

#[test]
fn failed_transfer_and_bad_readback_never_restart_or_replay() {
    let tmp = tempfile::tempdir().unwrap();
    let p = package();
    for point in ["stage", "staged", "commit", "readback", "restart"] {
        let mut d = Device::default();
        let review = inspect(&mut d, &p).unwrap();
        d.fail = Some(point);
        assert!(install(&mut d, &p, &review.token, tmp.path()).is_err());
        if matches!(point, "stage" | "staged") {
            assert!(!d.calls.contains(&"commit"));
        }
        assert_eq!(
            d.calls.iter().filter(|&&op| op == "restart").count(),
            usize::from(point == "restart")
        );
        assert_eq!(d.calls.iter().filter(|&&op| op == point).count(), 1);
    }
}

#[test]
fn complete_update_reopens_backup_and_requires_both_files_and_the_live_process() {
    let tmp = tempfile::tempdir().unwrap();
    let mut d = Device::default();
    let p = package();
    let review = inspect(&mut d, &p).unwrap();
    assert!(install(&mut d, &p, "", tmp.path()).is_err());
    let checked = install(&mut d, &p, &review.token, tmp.path()).unwrap();
    let stored = tmp
        .path()
        .join(&review.unit)
        .join(format!("{}.tar", digest(&d.backup)));
    assert_eq!(fs::read(&stored).unwrap(), d.backup);
    let sequence: Vec<_> = d
        .calls
        .iter()
        .filter(|op| !matches!(**op, "identify" | "runtime" | "ready"))
        .copied()
        .collect();
    assert_eq!(
        sequence,
        ["archive", "stage", "staged", "commit", "readback", "restart"]
    );
    verify(&mut d, &p, &checked).unwrap();
    for n in 0..3 {
        let valid = d.running.clone();
        let offset = d
            .running
            .split(|b| *b == b'\n')
            .take(n)
            .map(|l| l.len() + 1)
            .sum::<usize>();
        d.running[offset] = b'X';
        assert_eq!(verify(&mut d, &p, &checked), Err("unconfirmed"));
        d.running = valid;
    }
    assert_eq!(d.calls.iter().filter(|op| **op == "restart").count(), 1);
    fs::write(&stored, b"do not replace").unwrap();
    let stages = d.calls.iter().filter(|op| **op == "stage").count();
    assert!(install(&mut d, &p, &review.token, tmp.path()).is_err());
    assert_eq!(d.calls.iter().filter(|op| **op == "stage").count(), stages);
    assert_eq!(fs::read(&stored).unwrap(), b"do not replace");
}
