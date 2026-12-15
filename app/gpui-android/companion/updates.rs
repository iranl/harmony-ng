//! Companion's online update is a Hub operation. Setup's bundled payload
//! does not determine this target. Require a forward release and re-read
//! exactly the versions and channel the user reviewed before requesting it.
use super::{Hub, HubError, HubResult, UpdateStatus};

fn version(value: Option<&str>) -> Option<[u32; 3]> {
    let raw = value?;
    let mut parts = raw.strip_prefix('v').unwrap_or(raw).split('.');
    let mut read = || {
        let part = parts.next()?;
        if (part.len() > 1 && part.starts_with('0')) || !part.bytes().all(|v| v.is_ascii_digit()) {
            return None;
        }
        part.parse().ok()
    };
    let numbers = [read()?, read()?, read()?];
    parts.next().is_none().then_some(numbers)
}

impl UpdateStatus {
    pub(crate) fn android_forward(&self) -> bool {
        matches!(
            (version(self.current_version.as_deref()), version(self.remote_version.as_deref())),
            (Some(current), Some(next)) if current[0] == next[0] && current < next
        )
    }

    fn same_release(&self, advertised: &Self) -> bool {
        self.android_forward()
            && self.installable()
            && advertised.installable()
            && self.current_version == advertised.current_version
            && self.remote_version == advertised.remote_version
            && self.channel == advertised.channel
            && self.release_url == advertised.release_url
            && self.state() == "idle"
    }
}

impl Hub {
    pub(crate) fn apply_reviewed(&self, reviewed: &UpdateStatus) -> HubResult<Option<String>> {
        let current = self.update_status()?;
        if !current.same_release(reviewed) {
            return Err(HubError::Bad(
                "The update changed. Check for updates again before continuing.".into(),
            ));
        }
        self.update_apply()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn offer(target: &str) -> UpdateStatus {
        UpdateStatus {
            current_version: Some("4.0.3".into()),
            remote_version: Some(target.into()),
            update_available: true,
            ota_installable: true,
            ..Default::default()
        }
    }

    #[test]
    fn android_refuses_ambiguous_versions_and_downgrades() {
        for v in [
            "",
            "4.0",
            "4.0.2",
            "v4.0.3",
            "4.2.03",
            "4.0.+5",
            "4.1.0-dev",
            "4.1.0.1",
            "5.0.0",
        ] {
            assert!(!offer(v).android_forward(), "{v}");
        }
        for v in ["v4.0.4", "4.0.12", "4.1.0"] {
            assert!(offer(v).android_forward(), "{v}");
        }
    }

    #[test]
    fn android_update_requires_fresh_and_matching_release() {
        let old = offer("4.0.4");
        let mut fresh = old.clone();
        assert!(fresh.same_release(&old));
        assert!(!offer("4.0.5").same_release(&old));
        fresh.updating = true;
        assert!(!fresh.same_release(&old));
        fresh.updating = false;
        fresh.channel = Some("testing".into());
        assert!(!fresh.same_release(&old));
        fresh.channel = None;
        fresh.release_url = Some("https://example.invalid/new".into());
        assert!(!fresh.same_release(&old));
        fresh.release_url = None;
        fresh.current_version = None;
        assert!(!fresh.same_release(&old));
    }
}
