//! Append-only JSONL audit log for Tier 2 (control) and Tier 3 (admin) calls.
//!
//! Only sanitized identifiers and action summaries are recorded — never tokens,
//! passwords, raw IR/hex payloads, or full Hub responses.
use serde::Serialize;
use serde_json::Value;
use std::{
    fs::{self, OpenOptions},
    io::Write,
    path::{Path, PathBuf},
    sync::Mutex,
    time::{SystemTime, UNIX_EPOCH},
};

#[derive(Debug, Serialize)]
pub struct AuditEntry<'a> {
    pub ts_epoch_s: u64,
    pub tier: &'static str,
    pub tool: &'static str,
    pub hub: &'a str,
    pub dry_run: bool,
    pub decision: &'static str,
    pub outcome: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_code: Option<&'static str>,
    pub summary: Value,
}

pub struct AuditLog {
    inner: Option<(PathBuf, Mutex<()>)>,
}

impl AuditLog {
    pub fn disabled() -> Self {
        Self { inner: None }
    }

    /// Validates that the audit log path can be created/opened for appending.
    pub fn open(path: impl AsRef<Path>) -> Result<Self, String> {
        let path = path.as_ref().to_path_buf();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)
                    .map_err(|e| format!("cannot create audit log directory: {e}"))?;
            }
        }
        OpenOptions::new()
            .create(true)
            .append(true)
            .open(&path)
            .map_err(|e| format!("cannot open audit log {:?}: {e}", path))?;
        Ok(Self {
            inner: Some((path, Mutex::new(()))),
        })
    }

    pub fn record(&self, entry: AuditEntry<'_>) {
        let Some((path, lock)) = &self.inner else {
            return;
        };
        let Ok(mut line) = serde_json::to_string(&entry) else {
            return;
        };
        line.push('\n');
        let _guard = lock.lock().unwrap_or_else(|p| p.into_inner());
        if let Ok(mut file) = OpenOptions::new().create(true).append(true).open(path) {
            if let Err(e) = file.write_all(line.as_bytes()) {
                eprintln!("hng-mcp: warning: audit log write failed: {e}");
            }
        }
    }
}

pub fn now_epoch_s() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}
