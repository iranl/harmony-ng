use super::*;
use hng_core::plugin_measurements::{Connection, BENCHMARK_SECONDS, LIVE_SECONDS};
use serde_json::json;

const NOW: u64 = 1_800_000_000;

fn manifests() -> Value {
    serde_json::from_str(include_str!(
        "../../../core/tests/fixtures/plugin-manifests-v1.json"
    ))
    .unwrap()
}

fn data() -> Value {
    let m = manifests();
    json!({"ok":true,"mem_total_kb":30720,"mem_available_kb":6656,
    "storage":{"total_bytes":8388608,"free_bytes":786432},
    "plugins":[
        {"id":"desk-lamp","name":"Lamp","version":"1.0.0","enabled":true,"running":true,
         "compatible":true,"stopped":false,"size_bytes":49152,"manifest":m["device"]},
        {"id":"studio-keypad","version":"2.1.0","enabled":true,"running":true,"stopped":false,
         "compatible":true,"pid":5,"manifest":m["remote"]},
        {"id":"old","name":"Old receiver","enabled":false,"running":false,"stopped":false}
    ]})
}
fn records() -> Vec<Record> {
    serde_json::from_str(include_str!(
        "../../../core/tests/fixtures/plugin-measurements-v1.json"
    ))
    .unwrap()
}
fn targets() -> [Target<'static>; 2] {
    [
        Target {
            release: Release {
                id: "desk-lamp",
                version: "1.0.0",
                sha256: "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",
            },
            scenario: "lamp-local-v1",
        },
        Target {
            release: Release {
                id: "studio-keypad",
                version: "2.1.0",
                sha256: "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",
            },
            scenario: "studio-keys-v1",
        },
    ]
}
fn example<'a>(v: &'a Value, records: &'a [Record], targets: &'a [Target<'a>]) -> Report<'a> {
    Report {
        hub: "Studio",
        access: Access::Administrator,
        inventory: v,
        system: None,
        firmware_build: Some("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"),
        supports_input: |m| m == &manifests()["remote"],
        targets,
        records,
        channel: Channel::Examples,
        now: NOW,
    }
}

#[test]
fn valid_roles_filter_and_legacy_remains_visible_with_next_step() {
    let s = Snapshot::read(&example(&data(), &records(), &targets())).unwrap();
    assert_eq!(s.rows.len(), 3);
    assert_eq!(s.visible(Some(Kind::Device)).next().unwrap().name, "Lamp");
    assert_eq!(
        s.visible(Some(Kind::Remote)).next().unwrap().name,
        "studio-keypad"
    );
    // no manifest kind: a device plugin (docs/PLUGINS.md), still asked to move to API 1
    assert_eq!(s.rows[2].kind, Kind::Device);
    assert_eq!(s.rows[2].status.0, "Disabled");
    assert!(s.rows[2].warning && s.rows[2].summary.contains("API 1"));
    let mut v = data();
    v["plugins"][0]["permissions"] = json!([]);
    v["plugins"][0]["manifest"]["permissions"] = json!(["future"]);
    assert!(Snapshot::read(&example(&v, &records(), &targets()))
        .unwrap()
        .rows[0]
        .summary
        .contains("permission"));
}

#[test]
fn report_whole_hub_memory_without_charging_rss_to_inputs() {
    let s = Snapshot::read(&example(&data(), &records(), &targets())).unwrap();
    let lamp = &s.rows[0];
    assert!(lamp.summary.contains("Demo data") && lamp.summary.contains("256 KiB more"));
    assert_eq!(lamp.resources, "Installed here · 48 KiB");
    let text = lamp.details.join(" ");
    for expected in [
        "3 runs",
        "12 KiB",
        "48 KiB",
        "60 KiB",
        "18 MiB",
        "768 KiB",
        "shared pages",
    ] {
        assert!(text.contains(expected), "{expected}");
    }
    let keys = &s.rows[1];
    assert!(!keys.resources.contains("RSS"));
    assert!(!keys.details.join(" ").contains("RSS"));
    assert!(keys.summary.contains("32 KiB more"));
}

#[test]
fn role_access_or_support_cannot_be_claimed_by_a_package() {
    let (v, r, t) = (data(), records(), targets());
    let mut report = example(&v, &r, &t);
    report.supports_input = |_| false;
    let s = Snapshot::read(&report).unwrap();
    assert!(s.rows[1].summary.contains("supported input profile"));
    assert!(s.rows[1].details.is_empty());
    for access in [Access::Unknown, Access::Restricted] {
        report.access = access;
        assert!(Snapshot::read(&report).is_none());
    }
}

#[test]
fn missing_ambiguous_and_unrelated_packages_never_predict_fit() {
    let (v, r, mut t) = (data(), records(), targets());
    t[0].release.sha256 = t[1].release.sha256;
    let s = Snapshot::read(&example(&v, &r, &t)).unwrap();
    assert!(s.rows[0].warning && s.rows[0].details.is_empty());
    t[1].release.id = "desk-lamp";
    let s = Snapshot::read(&example(&v, &r, &t)).unwrap();
    assert!(s.rows[0].summary.contains("More than one"));
    assert!(s.rows[1].summary.contains("No measurement"));
}

#[test]
fn storage_uses_full_unpack_plus_reserve_never_rss_or_delta() {
    let mut v = data();
    v["plugins"][0]["version"] = json!("0.9.0");
    v["plugins"][0]["manifest"]["version"] = json!("0.9.0");
    for (free, expected, warn) in [
        (240 * 1024, "needs 64 KiB more", true),
        (304 * 1024 - 1, "needs 1 KiB more", true),
        (304 * 1024, "has room", false),
    ] {
        v["storage"]["free_bytes"] = json!(free);
        let s = Snapshot::read(&example(&v, &records(), &targets())).unwrap();
        assert!(s.rows[0].summary.contains(expected));
        assert_eq!(s.rows[0].warning, warn);
        assert!(s.rows[0]
            .details
            .join(" ")
            .contains("RAM requirement unknown"));
    }
}

#[test]
fn stale_build_capacity_and_permission_changes_hide_measured_values() {
    let (v, r, t) = (data(), records(), targets());
    let mut report = example(&v, &r, &t);
    report.now += BENCHMARK_SECONDS + 1;
    assert!(Snapshot::read(&report).unwrap().rows[0]
        .summary
        .contains("out of date"));
    report.now = NOW;
    let different = json!({"ok":true,"mem_total_kb":60416});
    report.system = Some(&different);
    assert!(Snapshot::read(&report).unwrap().rows[0].details.is_empty());
    report.system = None;
    report.firmware_build = None;
    assert!(Snapshot::read(&report).unwrap().rows[1].details.is_empty());
    report.firmware_build = Some("4.0.3");
    assert!(Snapshot::read(&report).unwrap().rows[0].details.is_empty());
}

#[test]
fn current_readings_cannot_be_presented_as_benchmarks_or_survive_reconnect() {
    let (v, mut r, t) = (data(), records(), targets());
    let connection = Connection {
        hub: "one",
        account: "admin",
        generation: 1,
        access: Access::Administrator,
    };
    r[0].source = Source::DeviceReading;
    let mut report = example(&v, &r, &t);
    report.channel = Channel::ReviewedBenchmarks;
    assert!(Snapshot::read(&report).unwrap().rows[0].details.is_empty());
    report.channel = Channel::Authorized {
        current: connection,
        observed: connection,
    };
    assert!(Snapshot::read(&report).unwrap().rows[0]
        .summary
        .contains("This Hub"));
    report.now += LIVE_SECONDS + 1;
    assert!(Snapshot::read(&report).unwrap().rows[0].details.is_empty());
    report.now = NOW;
    report.channel = Channel::Authorized {
        observed: connection,
        current: Connection {
            generation: 2,
            ..connection
        },
    };
    assert!(Snapshot::read(&report).is_none());
}

#[test]
fn unavailable_and_empty_snapshots_are_distinct() {
    for bad in [json!({}), json!({"ok":false,"plugins":[]})] {
        assert!(Snapshot::read(&example(&bad, &[], &[])).is_none());
    }
    let empty = json!({"ok":true,"plugins":[]});
    let next = Snapshot::read(&example(&empty, &[], &[])).unwrap();
    assert!(next.rows.is_empty());
    assert_eq!((next.memory, next.storage), (None, None));
}

fn keypad(id: &str) -> Example<'_> {
    Example {
        id,
        title: "Scene pad",
        version: "2.0.1",
        kind: Kind::Remote,
        description: "Trigger a lighting scene.",
        guidance: "Example only.",
        labels: &["Bright", "Dim lights"],
    }
}

#[test]
fn examples_are_searchable_but_never_count_as_installed_or_measured() {
    let mut s = Snapshot::read(&example(&data(), &records(), &targets())).unwrap();
    s.add_examples(&[
        keypad("room-pad"),
        keypad("desk-lamp"),
        keypad("room-pad"),
        keypad(""),
    ]);
    assert_eq!(s.rows.len(), 4);
    assert_eq!(s.results(Tab::All, "  ROOM_PAD  2.0.1  dIM  "), vec![0]);
    assert_eq!(s.results(Tab::Remote, "bright"), vec![0]);
    assert!(s.results(Tab::Device, "room_pad").is_empty());
    assert_eq!(s.results(Tab::Installed, "").len(), 3);
    assert!(s.results(Tab::Installed, "scene").is_empty());
    assert_eq!(s.visible(None).count(), 3);
    assert_eq!(s.visible(Some(Kind::Device)).next().unwrap().name, "Lamp");
    let item = &s.rows[0];
    assert!(item.reference && item.installed.is_none() && item.measured.is_none());
    assert_eq!(item.caption(), "2 buttons");
}

#[test]
fn examples_cannot_fill_empty_or_real_inventories() {
    let items = [keypad("room-pad")];
    let mut empty = Snapshot::read(&example(&json!({"ok":true,"plugins":[]}), &[], &[])).unwrap();
    empty.add_examples(&items);
    assert!(empty.rows.is_empty());
    let (v, r, t) = (data(), records(), targets());
    let mut report = example(&v, &r, &t);
    report.channel = Channel::ReviewedBenchmarks;
    let mut real = Snapshot::read(&report).unwrap();
    real.add_examples(&items);
    assert_eq!(real.rows.len(), 3);
    assert!(real.results(Tab::All, "room-pad").is_empty());
}
