//! Make room for the root image only after the regular update checks refused
//! for space. Keep a verified per-Hub copy across reboot and application exits.
use super::system::{self, Images, Installed, Plan, Request, Stage, SystemError};
use super::unit_id::UnitId;
use crate::hub_ssh::Remote;
use sha2::{Digest, Sha256};
use std::{
    fs,
    io::Write,
    path::{Path, PathBuf},
    time::Duration,
};

const FILE: &str = "/cache/icons.tar.gz";
const MAX: usize = 12 * 1024 * 1024;
type Result<T> = std::result::Result<T, SystemError>;

fn error(detail: &str) -> SystemError {
    SystemError::Command {
        what: "preserving Hub icons".into(),
        detail: detail.into(),
    }
}

fn hash(bytes: &[u8]) -> String {
    Sha256::digest(bytes)
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}
fn local(path: &Path, e: std::io::Error) -> SystemError {
    SystemError::Local {
        path: path.to_owned(),
        error: e,
    }
}
fn run(remote: &mut dyn Remote, command: &str, input: &[u8]) -> Result<Vec<u8>> {
    let out = remote.exec(command, input, Duration::from_secs(90))?;
    if !out.success() {
        return Err(error(
            "Icon transfer failed. Keep this Setup folder and retry on the same computer.",
        ));
    }
    Ok(out.stdout)
}

fn current(remote: &mut dyn Remote) -> Result<Option<String>> {
    let output = run(
        remote,
        &format!(
            r#"f={FILE}
[ ! -L "$f" ] || exit 1
if [ ! -e "$f" ]; then echo missing; exit 0; fi
[ -f "$f" ] && [ "$(stat -c %h "$f")" = 1 ] && [ "$(stat -c %s "$f")" -le {MAX} ] && sha256sum "$f""#
        ),
        &[],
    )?;
    let digest = std::str::from_utf8(&output)
        .unwrap_or_default()
        .split_whitespace()
        .next()
        .unwrap_or("");
    if digest == "missing" {
        return Ok(None);
    }
    if digest.len() != 64 || !digest.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err(error("Cannot verify the Hub icon archive."));
    }
    Ok(Some(digest.to_ascii_lowercase()))
}

pub struct Reserve {
    unit: UnitId,
    dir: PathBuf,
}
impl Reserve {
    pub fn new(unit: UnitId, backups: &Path) -> Self {
        Self {
            unit,
            dir: unit.backup_dir(backups).join("pending-icons"),
        }
    }
    pub fn verify(&self, remote: &mut dyn Remote) -> Result<()> {
        if UnitId::from_session(remote)? != Some(self.unit) {
            return Err(error(
                "The selected Hub changed. Reconnect the original Hub.",
            ));
        }
        Ok(())
    }

    fn pending(&self) -> Result<Option<(PathBuf, Vec<u8>)>> {
        if !self.dir.try_exists().map_err(|e| local(&self.dir, e))? {
            return Ok(None);
        }
        let mut pending = None;
        for entry in fs::read_dir(&self.dir).map_err(|e| local(&self.dir, e))? {
            let path = entry.map_err(|e| local(&self.dir, e))?.path();
            if path.extension().and_then(|s| s.to_str()) != Some("pending") {
                continue;
            }
            if pending.is_some() || path.is_symlink() || !path.is_file() {
                return Err(error(
                    "Check the pending icon backups for this Hub before retrying.",
                ));
            }
            let bytes = fs::read(&path).map_err(|e| local(&path, e))?;
            if bytes.is_empty()
                || bytes.len() > MAX
                || path.file_stem().and_then(|s| s.to_str()) != Some(&hash(&bytes))
            {
                return Err(error(
                    "The saved icon archive did not pass verification. Keep the backup folder.",
                ));
            }
            pending = Some((path, bytes));
        }
        Ok(pending)
    }

    fn take(&self, remote: &mut dyn Remote, need_kib: usize) -> Result<bool> {
        self.verify(remote)?;
        let Some(digest) = current(remote)? else {
            return Ok(false);
        };
        let bytes = run(remote, "cat /cache/icons.tar.gz", &[])?;
        if bytes.is_empty() || bytes.len() > MAX || hash(&bytes) != digest {
            return Err(error("The icon copy did not match. No icons were removed."));
        }
        let raw = run(remote, "df -k /cache | awk 'NR==2 {print $4}'", &[])?;
        let free = String::from_utf8_lossy(&raw)
            .trim()
            .parse::<usize>()
            .map_err(|_| error("Cannot measure available space."))?;
        if free >= need_kib || free.saturating_add(bytes.len() / 1024) < need_kib {
            return Ok(false);
        }
        let path = self.dir.join(format!("{digest}.pending"));
        if let Some((old, _)) = self.pending()? {
            if old != path {
                return Err(error(
                    "A different icon backup is pending. Keep both copies.",
                ));
            }
        } else {
            fs::create_dir_all(&self.dir).map_err(|e| local(&self.dir, e))?;
            let temp = path.with_extension(format!("{}.tmp", std::process::id()));
            let mut f = fs::File::create_new(&temp).map_err(|e| local(&temp, e))?;
            f.write_all(&bytes)
                .and_then(|_| f.sync_all())
                .map_err(|e| local(&temp, e))?;
            drop(f);
            fs::rename(&temp, &path).map_err(|e| local(&path, e))?;
        }
        if !matches!(self.pending()?,Some((_,data)) if data==bytes) {
            return Err(error("Setup could not verify its saved icons."));
        }
        self.verify(remote)?;
        run(
            remote,
            &format!(
                r#"test ! -L {FILE} && test "$(sha256sum {FILE} | cut -d' ' -f1)" = {digest} && rm {FILE}"#
            ),
            &[],
        )?;
        Ok(true)
    }

    /// Never replace a different archive, including one created during reboot.
    pub fn restore(&self, remote: &mut dyn Remote) -> Result<()> {
        self.verify(remote)?;
        let Some((path, bytes)) = self.pending()? else {
            return Ok(());
        };
        let digest = hash(&bytes);
        if current(remote)?.is_none() {
            // Publish the verified file in the same filesystem without overwriting another file.
            run(
                remote,
                &format!(
                    r#"set -e
f={FILE}
tmp=/cache/.setup-icons-{digest}
test ! -L "$tmp"
test ! -e "$tmp" || rm "$tmp"
set -C
trap 'rm -f "$tmp"' EXIT
cat > "$tmp"
test "$(sha256sum "$tmp" | cut -d' ' -f1)" = {digest}
chmod 644 "$tmp"
test ! -e "$f" && test ! -L "$f" && ln "$tmp" "$f"
sync"#
                ),
                &bytes,
            )?;
        }
        if current(remote)?.as_deref() != Some(&digest) {
            return Err(error(
                "Icons on the Hub differ. The original remains in the pending-icons backup folder.",
            ));
        }
        fs::remove_file(&path).map_err(|e| local(&path, e))?;
        Ok(())
    }

    /// Only the in-place update path may borrow space. The original system
    /// installer repeats all checks before stopping services or writing flash.
    pub fn update(
        &self,
        remote: &mut dyn Remote,
        images: &Images,
        request: &Request,
        progress: &mut dyn FnMut(Stage),
    ) -> Result<Installed> {
        self.verify(remote)?;
        self.pending()?;
        let mut accept = |plan| matches!(plan, Plan::Update { .. });
        let first = system::install(remote, images, request, &mut accept, progress);
        let result = match first {
            Err(SystemError::Room(ref detail)) if detail.starts_with("/cache has ") => {
                progress(Stage::Sending {
                    what: "verified icon backup",
                    sent: 0,
                    total: 1,
                });
                if self.take(remote, images.rootfs.len() / 1024 + 128)? {
                    system::install(remote, images, request, &mut accept, progress)
                } else {
                    first
                }
            }
            _ => first,
        };
        match &result {
            Ok(Installed::Updated(u)) if u.restarts => (),
            Err(SystemError::KernelIncomplete { .. }) => (),
            _ => self.restore(remote)?,
        }
        result
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::{Output, SshError};

    struct Hub {
        icons: Option<Vec<u8>>,
        fail: bool,
        changed: bool,
    }
    impl Remote for Hub {
        fn host(&self) -> &str {
            "test"
        }
        fn exec_to(
            &mut self,
            _: &str,
            _: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> std::result::Result<(Option<u32>, Vec<u8>), SshError> {
            unreachable!()
        }
        fn exec(
            &mut self,
            c: &str,
            data: &[u8],
            _: Duration,
        ) -> std::result::Result<Output, SshError> {
            let mut status = Some(0);
            let stdout = if c.starts_with("part=") {
                let mut record = b"harmony!\0\0\0\x06unitid\0\0\0\x15".to_vec();
                record.extend_from_slice(if self.changed {
                    b"12345678901234-123450"
                } else {
                    b"12345678901234-123456"
                });
                record
            } else if c.starts_with("f=/cache/") {
                self.icons
                    .as_deref()
                    .map(hash)
                    .unwrap_or_else(|| "missing".into())
                    .into_bytes()
            } else if c.starts_with("cat /cache/") {
                if self.fail {
                    vec![0]
                } else {
                    self.icons.clone().unwrap()
                }
            } else if c.starts_with("df ") {
                b"3436".to_vec()
            } else if c.starts_with("test ! -L") {
                assert!(c.contains(&hash(self.icons.as_ref().unwrap())));
                self.icons = None;
                vec![]
            } else if c.starts_with("set -e") {
                assert!(self.icons.is_none());
                if self.fail {
                    status = Some(1)
                } else {
                    self.icons = Some(data.to_vec())
                }
                vec![]
            } else {
                panic!("unexpected SSH request")
            };
            Ok(Output {
                status,
                stdout,
                stderr: vec![],
            })
        }
    }
    fn fixture(label: &str) -> (Reserve, Hub) {
        let parent = std::env::temp_dir().join(format!(
            "hng-icons-{}-{label}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        (
            Reserve::new(
                UnitId::from_serial("12345678901234-123456").unwrap(),
                &parent,
            ),
            Hub {
                icons: Some(vec![11; 700 * 1024]),
                fail: false,
                changed: false,
            },
        )
    }
    #[test]
    fn preserves_cache_on_short_read_or_insufficient_gain() {
        let (r, mut h) = fixture("short");
        assert!(!r.take(&mut h, 5000).unwrap());
        h.fail = true;
        assert!(r.take(&mut h, 4040).is_err());
        assert!(h.icons.is_some() && r.pending().unwrap().is_none());
    }
    #[test]
    fn interrupted_restore_resumes_only_on_original_hub() {
        let (r, mut h) = fixture("resume");
        let saved = h.icons.clone();
        assert!(r.take(&mut h, 4040).unwrap());
        assert!(h.icons.is_none());
        h.fail = true;
        assert!(r.restore(&mut h).is_err());
        h.fail = false;
        h.changed = true;
        assert!(r.restore(&mut h).is_err());
        assert!(h.icons.is_none() && r.pending().unwrap().is_some());
        h.changed = false;
        r.restore(&mut h).unwrap();
        assert_eq!(saved, h.icons);
        assert!(r.pending().unwrap().is_none());
    }
    #[test]
    fn never_overwrites_new_icons_or_accepts_bad_backup() {
        let (r, mut h) = fixture("conflict");
        assert!(r.take(&mut h, 4040).unwrap());
        h.icons = Some(vec![2]);
        assert!(r.restore(&mut h).is_err());
        assert_eq!(h.icons, Some(vec![2]));
        let (p, _) = r.pending().unwrap().unwrap();
        fs::write(&p, b"corrupted").unwrap();
        h.icons = None;
        assert!(r.restore(&mut h).is_err());
        assert!(h.icons.is_none());
        fs::remove_file(p).unwrap();
    }
}
