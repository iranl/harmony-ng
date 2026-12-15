//! Measurements for one exact package on one hardware class and firmware build.
//!
//! No transport, sampling or trust decisions. The caller supplies independently
//! verified package and benchmark identities, a fresh clock and, for live data,
//! the current connection. Never accept these authorities from a plugin.

use crate::plugin_contract::{valid_digest, valid_id, valid_version, Access, Plugin, Role};
use serde::{Deserialize, Serialize};

/// Proposed maximum ages, counted from completion of the observation.
pub const LIVE_SECONDS: u64 = 60;
pub const BENCHMARK_SECONDS: u64 = 90 * 24 * 60 * 60;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Key {
    pub plugin_id: String,
    pub version: String,
    pub package_sha256: String,
    pub ram_mb: u8,
    /// Lowercase SHA-256 of the pinned firmware build inventory, never just "4.x".
    pub firmware_build: String,
}

impl Key {
    fn valid(&self) -> bool {
        valid_id(&self.plugin_id)
            && valid_version(&self.version)
            && valid_digest(&self.package_sha256)
            && matches!(self.ram_mb, 32 | 64)
            && valid_digest(&self.firmware_build)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Source {
    DeviceReading,
    ReleaseBenchmark,
    Fixture,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Sample {
    /// Versioned scenario ID with a separately reviewed workload description.
    pub scenario: String,
    pub sampled_at_unix_s: u64,
    /// Per-phase duration, not the age of the reading.
    pub duration_s: u32,
    pub interval_ms: u32,
    pub repeat_count: u16,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Memory {
    pub idle_bytes: Option<u64>,
    pub peak_active_bytes: Option<u64>,
}

impl Memory {
    fn valid(&self, max: u64) -> bool {
        [self.idle_bytes, self.peak_active_bytes]
            .into_iter()
            .flatten()
            .all(|bytes| bytes > 0 && bytes <= max)
    }

    fn complete(&self) -> bool {
        self.idle_bytes.is_some() && self.peak_active_bytes.is_some()
    }
}

/// All byte counters are integers. Missing or null means unmeasured.
/// Whole-Hub memory is MemTotal minus MemAvailable. A process RSS includes
/// shared pages and is never added to either whole-Hub measurement.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Record {
    pub schema_version: u8,
    pub key: Key,
    pub source: Source,
    pub sample: Sample,
    pub mem_total_kb: u64,
    pub download_bytes: Option<u64>,
    pub unpacked_bytes: Option<u64>,
    pub installed_bytes: Option<u64>,
    pub peak_temp_install_bytes: Option<u64>,
    /// Instantaneous counters from the same authorized connection, when available.
    pub hub_used_bytes: Option<u64>,
    pub process_rss_bytes: Option<u64>,
    pub baseline: Memory,
    pub enabled: Memory,
    /// Optional only for a measured standalone process. Omit for in-process profiles.
    pub process_rss: Option<Memory>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Connection<'a> {
    pub hub: &'a str,
    pub account: &'a str,
    pub generation: u64,
    pub access: Access,
}

/// The host supplies provenance outside the payload. A source label alone
/// cannot turn a local reading, fixture or catalog claim into release evidence.
#[derive(Debug, Clone, Copy)]
pub enum Channel<'a> {
    Authorized {
        current: Connection<'a>,
        observed: Connection<'a>,
    },
    ReviewedBenchmarks,
    Examples,
    Unverified,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum Unknown {
    #[error("Unknown. A verified measurement is unavailable.")]
    Unverified,
    #[error("Unknown. Refresh the authorized connection to this Hub.")]
    Connection,
    #[error("Unknown. The package, Hub capacity or firmware build is unconfirmed.")]
    Target,
    #[error("Unknown. No measurement matches this package, Hub and firmware.")]
    Missing,
    #[error("Unknown. More than one measurement matches this version.")]
    Ambiguous,
    #[error("Unknown. The measurement failed validation.")]
    Invalid,
    #[error("Unknown. The measurement is out of date.")]
    Stale,
    #[error("Unknown. The measurement used a different workload.")]
    Scenario,
}

/// Classify a confirmed MemTotal from this connection, never an mDNS hint.
pub fn ram_class(total_kb: u64) -> Option<u8> {
    match total_kb {
        24576..=32768 => Some(32),
        57344..=65536 => Some(64),
        _ => None,
    }
}

impl Record {
    fn validate(&self, source: Source, scenario: &str, now: u64) -> Result<(), Unknown> {
        if self.source != source {
            return Err(Unknown::Unverified);
        }
        let s = &self.sample;
        let instant = s.duration_s == 0 && s.interval_ms == 0 && s.repeat_count == 1;
        let timed = s.duration_s > 0
            && s.interval_ms > 0
            && s.repeat_count > 0
            && u64::from(s.interval_ms) <= u64::from(s.duration_s) * 1000;
        if self.schema_version != 1
            || !valid_id(&s.scenario)
            || s.sampled_at_unix_s == 0
            || s.sampled_at_unix_s > now
            || !(timed || instant && source == Source::DeviceReading)
            || ram_class(self.mem_total_kb) != Some(self.key.ram_mb)
        {
            return Err(Unknown::Invalid);
        }
        if s.scenario != scenario {
            return Err(Unknown::Scenario);
        }
        let max_age = if source == Source::DeviceReading {
            LIVE_SECONDS
        } else {
            BENCHMARK_SECONDS
        };
        if now - s.sampled_at_unix_s > max_age {
            return Err(Unknown::Stale);
        }
        let max = self.mem_total_kb * 1024; // bounded by the RAM class above
        let has_instant = self.hub_used_bytes.is_some() || self.process_rss_bytes.is_some();
        let has_phases = self.baseline != Memory::default()
            || self.enabled != Memory::default()
            || self.process_rss.is_some();
        if (has_instant && !instant)
            || (instant && has_phases)
            || [self.hub_used_bytes, self.process_rss_bytes]
                .into_iter()
                .flatten()
                .any(|n| n == 0 || n > max)
            || !self.baseline.valid(max)
            || !self.enabled.valid(max)
            || !self.process_rss.as_ref().is_none_or(|rss| rss.valid(max))
            || [
                self.download_bytes,
                self.unpacked_bytes,
                self.installed_bytes,
                self.peak_temp_install_bytes,
            ]
            .into_iter()
            .flatten()
            .any(|n| n == 0 || n > u32::MAX as u64)
        {
            return Err(Unknown::Invalid);
        }
        Ok(())
    }
}

impl Channel<'_> {
    /// Reject a stale connection before presenting even an empty inventory.
    pub fn source(self) -> Result<Source, Unknown> {
        let source = match self {
            Self::Authorized { current, observed } => {
                if current != observed
                    || current.access != Access::Administrator
                    || current.hub.trim().is_empty()
                    || current.account.trim().is_empty()
                {
                    return Err(Unknown::Connection);
                }
                Source::DeviceReading
            }
            Self::ReviewedBenchmarks => Source::ReleaseBenchmark,
            Self::Examples => Source::Fixture,
            Self::Unverified => return Err(Unknown::Unverified),
        };
        Ok(source)
    }
}

/// Only expose numbers through a matched observation. Discard it with the snapshot.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Observation<'a>(&'a Record);

pub fn select<'a>(
    key: &Key,
    records: &'a [Record],
    scenario: &str,
    now: u64,
    channel: Channel<'_>,
) -> Result<Observation<'a>, Unknown> {
    let source = channel.source()?;
    if !key.valid() {
        return Err(Unknown::Target);
    }
    let mut matching = records.iter().filter(|r| r.key == *key);
    let r = matching.next().ok_or(Unknown::Missing)?;
    if matching.next().is_some() {
        return Err(Unknown::Ambiguous);
    }
    r.validate(source, scenario, now)?;
    Ok(Observation(r))
}

impl<'a> Observation<'a> {
    pub fn record(self) -> &'a Record {
        self.0
    }

    /// Signed comparisons of the same statistic in two phases, never an
    /// exclusive cost, a process sum or a worst-case memory reservation.
    pub fn hub_change(self) -> (Option<i64>, Option<i64>) {
        let r = self.0;
        let diff = |a: Option<u64>, b: Option<u64>| a.zip(b).map(|(x, y)| y as i64 - x as i64);
        (
            diff(r.baseline.idle_bytes, r.enabled.idle_bytes),
            diff(r.baseline.peak_active_bytes, r.enabled.peak_active_bytes),
        )
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum ReleaseError {
    #[error("Expected the same reviewed package on both 32 MB and 64 MB Hubs.")]
    Package,
    #[error("{ram_mb} MB Hub. {reason}")]
    Measurement { ram_mb: u8, reason: Unknown },
    #[error("{0} MB Hub. Missing measurements or an insufficient sampling run.")]
    Incomplete(u8),
}

/// Check coverage, never trust or installation permission. Pass the exact
/// externally reviewed keys in [32 MB, 64 MB] order. The caller independently
/// verifies the artifact SHA-256, archive length and the evidence source.
/// Neither the package nor a catalog row can supply its own trusted record.
pub fn release_coverage(
    plugin: Plugin<'_>,
    targets: [&Key; 2],
    download_bytes: u64,
    reviewed: &[Record],
    scenario: &str,
    now: u64,
) -> Result<(), ReleaseError> {
    for (key, ram_mb) in targets.into_iter().zip([32, 64]) {
        if key.plugin_id != plugin.id
            || key.version != plugin.version
            || key.package_sha256 != targets[0].package_sha256
            || key.ram_mb != ram_mb
        {
            return Err(ReleaseError::Package);
        }
        let r = select(key, reviewed, scenario, now, Channel::ReviewedBenchmarks)
            .map_err(|reason| ReleaseError::Measurement { ram_mb, reason })?
            .record();
        if r.download_bytes.is_none() {
            return Err(ReleaseError::Incomplete(ram_mb));
        }
        if r.download_bytes != Some(download_bytes)
            || (plugin.role == Role::Input && r.process_rss.is_some())
        {
            return Err(ReleaseError::Package);
        }
        if r.installed_bytes.is_none()
            || r.unpacked_bytes.is_none()
            || r.peak_temp_install_bytes.is_none()
            || !r.baseline.complete()
            || !r.enabled.complete()
            || r.sample.repeat_count < 3
            || r.sample.duration_s < 60
            || r.sample.interval_ms > 1000
        {
            return Err(ReleaseError::Incomplete(ram_mb));
        }
    }
    Ok(())
}
