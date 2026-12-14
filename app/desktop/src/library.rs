use super::*;
use gallery::{art::Art, Category, Tile};
use gpui::{FocusHandle, Focusable};
mod search;
mod view;
use hng_core::plugin_contract::{review, Access, Review, State};
use hng_core::plugin_measurements::{
    ram_class, select, Channel, Key, Observation, Record, Source, Unknown,
};
use hng_core::plugins::{Capacity, Estimate, Installed, Inventory, Kind, Release, FLASH_RESERVE};
use serde_json::Value;

pub struct PluginLibrary {
    focus: FocusHandle,
    scroll: ScrollHandle,
    snapshot: Option<Snapshot>,
    page: Page,
    tab: Tab,
    compact: bool,
    search_focus: FocusHandle,
    search: search::Query,
    saved_scroll: gpui::Point<gpui::Pixels>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Page {
    Browse,
    Usage,
    Profile(usize),
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Tab {
    All,
    Device,
    Remote,
    Installed,
}

/// Offline examples may present illustrative catalog entries beside a mock
/// inventory. They are never targets for install, update or resource matching.
pub struct Example<'a> {
    pub id: &'a str,
    pub title: &'a str,
    pub kind: Kind,
    pub version: &'a str,
    pub description: &'a str,
    pub guidance: &'a str,
    pub labels: &'a [&'a str],
}

struct Snapshot {
    hub: String,
    ram_mb: Option<u8>,
    demo: bool,
    storage: Option<Capacity>,
    memory: Option<Capacity>,
    rows: Vec<Row>,
}

struct Row {
    id: String,
    description: String,
    labels: Vec<String>,
    reference: bool,
    measured: Option<Box<Record>>,
    installed: Option<u64>,
    kind: Kind,
    name: String,
    version: String,
    status: (&'static str, u32),
    resources: String,
    summary: String,
    details: Vec<String>,
    warning: bool,
}

fn size(bytes: Option<u64>) -> String {
    bytes.map_or_else(|| "unknown".into(), gallery::bytes)
}

/// A selection independently verified by the host, including the exact package
/// digest. An update never inherits the installed version's measurements.
pub struct Target<'a> {
    pub release: Release<'a>,
    pub scenario: &'a str,
}

/// One authorized, immutable snapshot. Leave fields unknown when firmware
/// doesn't supply them. Never use discovery TXT or the plugin's own claims.
pub struct Report<'a> {
    pub hub: &'a str,
    pub access: Access,
    pub inventory: &'a Value,
    pub system: Option<&'a Value>,
    pub firmware_build: Option<&'a str>,
    pub supports_input: fn(&Value) -> bool,
    pub targets: &'a [Target<'a>],
    pub records: &'a [Record],
    pub channel: Channel<'a>,
    pub now: u64,
}

fn change(bytes: Option<i64>) -> String {
    match bytes {
        Some(0) => "unchanged".into(),
        Some(n) => format!(
            "{} {}",
            size(Some(n.unsigned_abs())),
            if n < 0 { "less" } else { "more" }
        ),
        None => "unknown".into(),
    }
}

fn usage(reading: Observation<'_>, now: u64) -> (String, Vec<String>) {
    let r = reading.record();
    let s = &r.sample;
    let label = match r.source {
        Source::DeviceReading => "This Hub",
        Source::ReleaseBenchmark => "Benchmark",
        Source::Fixture => "Demo data",
    };
    let elapsed = now.saturating_sub(s.sampled_at_unix_s);
    let age = match elapsed {
        0 => "just now".to_string(),
        1..=59 => format!("{elapsed}s ago"),
        60..=3599 => format!("{}m ago", elapsed / 60),
        3600..=86399 => format!("{}h ago", elapsed / 3600),
        _ => format!("{}d ago", elapsed / 86400),
    };
    let mut detail = Vec::new();
    if s.duration_s == 0 {
        detail.push(format!(
            "Current process RSS {} · Includes shared pages",
            size(r.process_rss_bytes)
        ));
        return (
            format!("This Hub used {} · {age}", size(r.hub_used_bytes)),
            detail,
        );
    }
    let (idle, active) = reading.hub_change();
    let summary = format!(
        "{label} · Idle {} · Active peak {}",
        change(idle),
        change(active)
    );
    detail.push(format!(
        "{} MB · {} · {} runs of {}s per phase · {age}",
        r.key.ram_mb, s.scenario, s.repeat_count, s.duration_s
    ));
    detail.push(format!(
        "Download {} · Installed {} · Peak temporary space {}",
        size(r.download_bytes),
        size(r.installed_bytes),
        size(r.peak_temp_install_bytes)
    ));
    detail.push(format!(
        "Whole Hub at idle  {} → {}   ·   Active peak  {} → {}",
        size(r.baseline.idle_bytes),
        size(r.enabled.idle_bytes),
        size(r.baseline.peak_active_bytes),
        size(r.enabled.peak_active_bytes)
    ));
    if let Some(rss) = &r.process_rss {
        detail.push(format!(
            "{label} · Process RSS {} idle · {} peak · Includes shared pages",
            size(rss.idle_bytes),
            size(rss.peak_active_bytes)
        ));
    }
    (summary, detail)
}

struct Measurement {
    summary: String,
    details: Vec<String>,
    warning: bool,
    observed: Box<Record>,
}

impl Report<'_> {
    fn capacity_class(&self) -> Option<u8> {
        let class = |raw: &Value| raw["mem_total_kb"].as_u64().and_then(ram_class);
        let system = self.system.filter(|v| v["ok"] == true);
        let system_class = system.and_then(class);
        let list_class = class(self.inventory);
        if system_class.zip(list_class).is_some_and(|(a, b)| a != b) {
            return None;
        }
        // Never fall back to a less authoritative value when a supplied observation is malformed.
        if system.is_some_and(|v| v.get("mem_total_kb").is_some()) {
            system_class
        } else {
            list_class
        }
    }
    fn measured(&self, item: &Installed<'_>, hub: &Inventory<'_>) -> Result<Measurement, Unknown> {
        let mut choices = self.targets.iter().filter(|t| t.release.id == item.id);
        let target = choices.next().ok_or(Unknown::Missing)?;
        if choices.next().is_some() {
            return Err(Unknown::Ambiguous);
        }
        let ram_mb = self.capacity_class().ok_or(Unknown::Target)?;
        let package = target.release;
        let key = Key {
            plugin_id: item.id.into(),
            version: package.version.into(),
            package_sha256: package.sha256.into(),
            ram_mb,
            firmware_build: self.firmware_build.ok_or(Unknown::Target)?.into(),
        };
        let observation = select(&key, self.records, target.scenario, self.now, self.channel)?;
        let r = observation.record();
        let update = item.version != Some(package.version);
        if r.source == Source::DeviceReading && update {
            return Err(Unknown::Target);
        }
        if (r.process_rss.is_some() || r.process_rss_bytes.is_some())
            && (item.kind != Kind::Device
                || (r.source == Source::DeviceReading && item.running != Some(true)))
        {
            return Err(Unknown::Invalid);
        }
        let (mut summary, mut detail) = usage(observation, self.now);
        let mut warning = r.sample.duration_s > 0
            && (r.baseline.idle_bytes.is_none()
                || r.baseline.peak_active_bytes.is_none()
                || r.enabled.idle_bytes.is_none()
                || r.enabled.peak_active_bytes.is_none());
        if update {
            // Keep observed usage separate from a memory reservation for updates.
            let plan = Estimate {
                unpacked_bytes: r.unpacked_bytes,
                ram_bytes: None,
            };
            warning |= plan.storage_fits(hub.storage) != Some(true);
            let disk = match (
                plan.storage_fits(hub.storage),
                r.unpacked_bytes,
                hub.storage,
            ) {
                (Some(false), Some(bytes), Some(storage)) => {
                    let extra = bytes as u128 + FLASH_RESERVE as u128 - storage.available as u128;
                    format!("needs {} KiB more storage", extra.div_ceil(1024))
                }
                (Some(true), ..) => "has room for the unpacked files".to_string(),
                _ => "has unknown storage requirements".to_string(),
            };
            detail.insert(0, summary);
            summary = format!("Update {} {disk}", package.version);
            detail.push(format!(
                "{} unpacked + {} reserve · Update RAM requirement unknown",
                size(plan.unpacked_bytes),
                size(Some(FLASH_RESERVE))
            ));
        }
        Ok(Measurement {
            summary,
            details: detail,
            warning,
            observed: Box::new(r.clone()),
        })
    }
}

fn installed_row(
    raw: &Value,
    item: &Installed<'_>,
    review: &Review<'_>,
    hub: &Inventory<'_>,
    data: &Report<'_>,
) -> Row {
    let status = match review.state {
        State::Running => ("Running", 0x5ee1af),
        State::Disabled => ("Disabled", gallery::DIM),
        State::Stopped => ("Stopped", gallery::DIM),
        State::Inactive => ("Inactive", gallery::DIM),
        State::Unknown => ("State unknown", gallery::DIM),
    };
    let resources = format!("Installed here · {}", size(item.size_bytes));
    let measure = match review.support {
        Err(why) => Err(why.to_string()),
        Ok(_) => data.measured(item, hub).map_err(|why| why.to_string()),
    };
    let (summary, details, warning, measured) = match measure {
        Ok(m) => (m.summary, m.details, m.warning, Some(m.observed)),
        Err(why) => (why, Vec::new(), true, None),
    };
    let manifest = &raw["manifest"];
    let labels = match review.support {
        Ok(_) if item.kind == Kind::Device => manifest["device_definition"]["default_commands"]
            .as_array()
            .into_iter()
            .flatten()
            .filter_map(|cmd| cmd["name"].as_str().map(str::to_owned))
            .collect(),
        Ok(_) if item.kind == Kind::Remote => {
            let input = &manifest["remote_definition"];
            input["buttons"]
                .as_object()
                .into_iter()
                .flat_map(|b| b.values())
                .filter_map(|button| {
                    let key = button.as_str()?;
                    Some(
                        input["mapper"]["labels"][key]
                            .as_str()
                            .unwrap_or(key)
                            .to_owned(),
                    )
                })
                .collect()
        }
        _ => vec![],
    };
    let description = raw["description"]
        .as_str()
        .or_else(|| manifest["description"].as_str())
        .filter(|d| !d.trim().is_empty())
        .unwrap_or(&summary)
        .to_owned();
    Row {
        id: item.id.into(),
        description,
        labels,
        reference: false,
        measured,
        installed: item.size_bytes,
        kind: item.kind,
        name: item.name.into(),
        version: item.version.unwrap_or("Unknown version").into(),
        status,
        resources,
        summary,
        details,
        warning,
    }
}

impl Snapshot {
    fn read(data: &Report<'_>) -> Option<Self> {
        if matches!(data.channel.source(), Err(Unknown::Connection)) {
            return None;
        }
        let reviews = review(data.access, data.inventory, data.supports_input).ok()?;
        let inventory = Inventory::read(data.inventory, data.system).ok()?;
        let rows = inventory
            .installed
            .iter()
            .zip(&reviews)
            .enumerate()
            .map(|(i, (item, assessment))| {
                installed_row(
                    &data.inventory["plugins"][i],
                    item,
                    assessment,
                    &inventory,
                    data,
                )
            })
            .collect();
        Some(Self {
            hub: data.hub.into(),
            demo: matches!(data.channel, Channel::Examples),
            ram_mb: data.capacity_class(),
            memory: inventory.memory,
            storage: inventory.storage,
            rows,
        })
    }

    fn visible(&self, filter: Option<Kind>) -> impl Iterator<Item = &Row> {
        self.rows
            .iter()
            .filter(move |row| !row.reference && filter.is_none_or(|k| row.kind == k))
    }
}

impl Row {
    fn example(item: &Example<'_>) -> Self {
        Self {
            id: item.id.into(),
            name: item.title.into(),
            version: item.version.into(),
            kind: item.kind,
            description: item.description.into(),
            labels: item.labels.iter().map(|&s| s.to_owned()).collect(),
            reference: true,
            installed: None,
            measured: None,
            status: ("Catalog example", gallery::ACCENT),
            summary: item.guidance.into(),
            details: Vec::new(),
            warning: false,
            resources: "Package size and Hub memory impact are unknown for this example.".into(),
        }
    }

    fn category(&self) -> Category {
        match self.kind {
            Kind::Device => Category::Device,
            Kind::Remote => Category::Remote,
            Kind::Unknown => Category::Other,
        }
    }

    fn caption(&self) -> String {
        if self.reference {
            return match (self.kind, self.labels.len()) {
                (_, 0) => "Catalog example".into(),
                (Kind::Device, 1) => "1 command".into(),
                (Kind::Device, n) => format!("{n} commands"),
                (Kind::Remote, 1) => "1 button".into(),
                (Kind::Remote, n) => format!("{n} buttons"),
                _ => "Catalog example".into(),
            };
        }
        if self.kind == Kind::Unknown {
            return "Check version".into();
        }
        if self.warning && self.measured.is_some() {
            return "Review update".into();
        }
        self.installed.map_or_else(
            || "Size unknown".into(),
            |n| format!("{} installed", gallery::bytes(n)),
        )
    }

    fn tile<'a>(&'a self, caption: &'a str) -> Tile<'a> {
        Tile {
            title: &self.name,
            description: &self.description,
            art: Art::for_id(&self.id),
            category: self.category(),
            status: (!self.reference).then_some(self.status),
            caption,
            warning: self.warning,
        }
    }

    fn matches(&self, tab: Tab, words: &[&str]) -> bool {
        let scope = match tab {
            Tab::All => true,
            Tab::Installed => !self.reference,
            Tab::Device => self.kind == Kind::Device,
            Tab::Remote => self.kind == Kind::Remote,
        };
        if !scope || words.is_empty() {
            return scope;
        }
        let text = normalize(&format!(
            "{} {} {} {} {}",
            self.name,
            self.id,
            self.description,
            self.version,
            self.labels.join(" ")
        ));
        words.iter().all(|word| text.contains(word))
    }
}

fn normalize(s: &str) -> String {
    s.to_lowercase().replace(['-', '_'], " ")
}

impl Snapshot {
    fn add_examples(&mut self, items: &[Example<'_>]) {
        if !self.demo || self.rows.is_empty() {
            return;
        }
        let mut ids = std::collections::HashSet::new();
        let mut examples = items
            .iter()
            .filter(|m| {
                !m.id.is_empty() && !self.rows.iter().any(|r| r.id == m.id) && ids.insert(m.id)
            })
            .map(Row::example)
            .collect::<Vec<_>>();
        // Show the first group of catalog examples above the installed fixtures.
        let rest = examples.split_off(examples.len().min(3));
        examples.append(&mut self.rows);
        examples.extend(rest);
        self.rows = examples;
    }

    fn results(&self, tab: Tab, search: &str) -> Vec<usize> {
        let query = normalize(search);
        let words = query.split_whitespace().collect::<Vec<_>>();
        self.rows
            .iter()
            .enumerate()
            .filter_map(|(i, r)| r.matches(tab, &words).then_some(i))
            .collect()
    }
}

impl PluginLibrary {
    /// Start without an inventory. Use the focus handle for keyboard navigation.
    pub fn new(cx: &mut Context<Self>) -> Self {
        Self {
            focus: cx.focus_handle(),
            search_focus: cx.focus_handle().tab_stop(true),
            search: Default::default(),
            scroll: ScrollHandle::new(),
            snapshot: None,
            page: Page::Browse,
            tab: Tab::All,
            compact: false,
            saved_scroll: Default::default(),
        }
    }

    /// Clear on disconnect, Hub change or access loss, including the previous search and detail.
    pub fn clear(&mut self, cx: &mut Context<Self>) {
        self.snapshot = None;
        self.tab = Tab::All;
        self.search = Default::default();
        self.page = Page::Browse;
        self.saved_scroll = Default::default();
        self.scroll.set_offset(Default::default());
        cx.notify();
    }

    pub fn show(&mut self, data: &Report<'_>, cx: &mut Context<Self>) {
        self.clear(cx);
        self.snapshot = Snapshot::read(data);
    }

    /// Show examples only in an explicitly synthetic, authorized preview.
    pub fn show_examples(
        &mut self,
        data: &Report<'_>,
        items: &[Example<'_>],
        cx: &mut Context<Self>,
    ) {
        self.show(data, cx);
        if let Some(snapshot) = &mut self.snapshot {
            snapshot.add_examples(items);
        }
    }
}

impl Focusable for PluginLibrary {
    fn focus_handle(&self, _: &App) -> FocusHandle {
        self.focus.clone()
    }
}

#[cfg(test)]
mod tests;
