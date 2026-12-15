use super::*;
use gpui::{relative, FocusHandle, Focusable};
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
    filter: Option<Kind>,
    details: bool,
}

struct Snapshot {
    hub: String,
    storage: Option<Capacity>,
    memory: Option<Capacity>,
    rows: Vec<Row>,
}

struct Row {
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
    match bytes {
        None => "unknown".into(),
        Some(n) if n >= 1024 * 1024 => {
            format!("{} MiB", (n as f64 / 1048576. * 100.).round() / 100.)
        }
        Some(n) if n >= 1024 => format!("{} KiB", (n as f64 / 1024. * 10.).round() / 10.),
        Some(n) => format!("{n} B"),
    }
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

impl Report<'_> {
    fn measured(
        &self,
        item: &Installed<'_>,
        hub: &Inventory<'_>,
    ) -> Result<(String, Vec<String>, bool), Unknown> {
        let mut choices = self.targets.iter().filter(|t| t.release.id == item.id);
        let target = choices.next().ok_or(Unknown::Missing)?;
        if choices.next().is_some() {
            return Err(Unknown::Ambiguous);
        }
        let class = |raw: &Value| raw["mem_total_kb"].as_u64().and_then(ram_class);
        let system = self.system.filter(|v| v["ok"] == true);
        let system_class = system.and_then(class);
        let list_class = class(self.inventory);
        if system_class.zip(list_class).is_some_and(|(a, b)| a != b) {
            return Err(Unknown::Target);
        }
        // Never fall back to a less authoritative value when a supplied observation is malformed.
        let ram_mb = if system.is_some_and(|v| v.get("mem_total_kb").is_some()) {
            system_class
        } else {
            list_class
        }
        .ok_or(Unknown::Target)?;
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
        Ok((summary, detail, warning))
    }
}

fn row(item: &Installed<'_>, review: &Review<'_>, hub: &Inventory<'_>, data: &Report<'_>) -> Row {
    let status = match review.state {
        State::Running => ("Running", 0x5ee1af),
        State::Disabled => ("Disabled", MUTED),
        State::Stopped => ("Stopped", MUTED),
        State::Inactive => ("Inactive", MUTED),
        State::Unknown => ("State unknown", MUTED),
    };
    let resources = format!("Installed here · {}", size(item.size_bytes));
    let (summary, details, warning) = match review.support {
        Err(why) => (why.to_string(), Vec::new(), true),
        Ok(_) => match data.measured(item, hub) {
            Ok(text) => text,
            Err(why) => (why.to_string(), Vec::new(), true),
        },
    };
    Row {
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
            .map(|(item, assessment)| row(item, assessment, &inventory, data))
            .collect();
        Some(Self {
            hub: data.hub.into(),
            memory: inventory.memory,
            storage: inventory.storage,
            rows,
        })
    }

    fn visible(&self, filter: Option<Kind>) -> impl Iterator<Item = &Row> {
        self.rows
            .iter()
            .filter(move |row| filter.is_none_or(|k| row.kind == k))
    }
}

impl PluginLibrary {
    /// Start without an inventory. Use the focus handle for keyboard navigation.
    pub fn new(cx: &mut Context<Self>) -> Self {
        Self {
            focus: cx.focus_handle(),
            scroll: ScrollHandle::new(),
            snapshot: None,
            filter: None,
            details: false,
        }
    }

    /// Clear on disconnect, Hub change or loss of access, before loading another inventory.
    pub fn clear(&mut self, cx: &mut Context<Self>) {
        self.snapshot = None;
        self.filter = None;
        self.details = false;
        self.scroll.set_offset(Default::default());
        cx.notify();
    }

    /// Pass only the current host snapshot. A failed review clears any previous results.
    pub fn show(&mut self, data: &Report<'_>, cx: &mut Context<Self>) {
        self.clear(cx);
        self.snapshot = Snapshot::read(data);
    }
}

impl Focusable for PluginLibrary {
    fn focus_handle(&self, _: &App) -> FocusHandle {
        self.focus.clone()
    }
}

fn meter(title: &'static str, value: Option<Capacity>, color: u32) -> Div {
    let content = column().flex_1().child(note(title));
    let Some(c) = value else {
        return content.child("Unavailable");
    };
    let used = c.total.saturating_sub(c.available);
    let fraction = used as f32 / c.total.max(1) as f32;
    content
        .child(format!("{} available", size(Some(c.available))))
        .child(
            div()
                .w_full()
                .h(px(6.))
                .bg(rgb(0x35445c))
                .rounded_full()
                .child(
                    div()
                        .w(relative(fraction))
                        .h_full()
                        .rounded_full()
                        .bg(rgb(color)),
                ),
        )
        .child(note(format!(
            "{} of {} used",
            size(Some(used)),
            size(Some(c.total))
        )))
}

fn entry(row: &Row, details: bool) -> Div {
    let kind = match row.kind {
        Kind::Device => "Device",
        Kind::Remote => "Remote",
        Kind::Unknown => "Unclassified",
    };
    let mut item = card()
        .child(
            line()
                .justify_between()
                .child(
                    div()
                        .flex_1()
                        .truncate()
                        .font_weight(FontWeight::SEMIBOLD)
                        .child(row.name.clone()),
                )
                .child(
                    div()
                        .text_sm()
                        .text_color(rgb(row.status.1))
                        .child(row.status.0),
                ),
        )
        .child(note(format!("{kind}  ·  {}", row.version)).truncate());
    if details {
        item = item.child(note(row.resources.clone()));
    }
    let tint = if row.warning { WARNING } else { BLUE };
    item = item.child(
        div()
            .text_sm()
            .text_color(rgb(tint))
            .child(row.summary.clone()),
    );
    if details {
        for caption in &row.details {
            item = item.child(note(caption.clone()));
        }
    }
    item
}

impl Render for PluginLibrary {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let mut view = column()
            .size_full()
            .p_5()
            .gap_4()
            .bg(rgb(CANVAS))
            .text_color(rgb(TEXT))
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|this, e, w, cx| navigate(e, &this.scroll, w, cx)))
            .child(
                div()
                    .text_2xl()
                    .font_weight(FontWeight::SEMIBOLD)
                    .child("Plugin library"),
            );
        let Some(data) = &self.snapshot else {
            return view.child(card().child("Plugin list unavailable").child(note(
                "Select a Hub and check that you have administrator access.",
            )));
        };
        view =
            view.child(note(format!("{}  ·  {} installed", data.hub, data.rows.len())).truncate());
        let mut controls = line().flex_none().flex_wrap();
        for (label, filter) in [
            ("All", None),
            ("Devices", Some(Kind::Device)),
            ("Remotes", Some(Kind::Remote)),
        ] {
            controls = controls.child(button(
                label,
                label,
                self.filter == filter,
                cx,
                move |this, _, cx| {
                    this.filter = filter;
                    this.scroll.set_offset(Default::default());
                    cx.notify();
                },
            ));
        }
        controls = controls.child(button(
            "resources",
            if self.details {
                "Hide usage"
            } else {
                "Show usage"
            },
            false,
            cx,
            |this, _, cx| {
                this.details = !this.details;
                this.scroll.set_offset(Default::default());
                cx.notify();
            },
        ));
        let mut list = column()
            .id("plugin-list")
            .flex_1()
            .min_h_0()
            .overflow_y_scroll()
            .track_scroll(&self.scroll);
        if self.details {
            let gauges = line()
                .gap_4()
                .items_start()
                .child(meter("Plugin storage", data.storage, BLUE))
                .child(meter("Hub RAM", data.memory, 0x5ee1af));
            list = list.child(card().child(gauges).child(note(
                "The comparison shows whole-Hub memory with each plugin off and on.",
            )));
        }
        if data.visible(self.filter).next().is_none() {
            list = list.child(card().child(if data.rows.is_empty() {
                "No plugins installed"
            } else {
                "No plugins in this category"
            }));
        }
        view.child(controls)
            .child(list.children(data.visible(self.filter).map(|r| entry(r, self.details))))
    }
}

#[cfg(test)]
mod tests;
