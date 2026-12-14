use hng_core::plugins::{Estimate, Inventory, InventoryError, Kind, Release, FLASH_RESERVE};
use serde_json::{json, Value};

fn list() -> Value {
    json!({"ok": true, "plugins": [
        {"id":"player", "name":"Remote Play", "version":"1.0", "running":true,
         "compatible":true, "size_bytes":4096, "manifest":{"id":"player"}},
        {"id":"keys-2", "running":false, "manifest":{"kind":"remote"}},
        {"id":"switch_3", "manifest":{"kind":"future"}}
    ], "storage":{"total_bytes":1048576,"free_bytes":FLASH_RESERVE+1024}})
}

fn selected(hash: &str) -> Release<'_> {
    Release {
        id: "player",
        version: "2.0",
        sha256: hash,
    }
}

fn measurement() -> Value {
    json!({"id":"player","version":"2.0","sha256":"a".repeat(64),
           "unpacked_bytes":1024, "ram_required_kb":512})
}

#[test]
fn legacy_manifest_and_unknown_kind_do_not_depend_on_name() {
    let response = list();
    let hub = Inventory::read(&response, None).unwrap();
    let [player, keys, future] = &hub.installed[..] else {
        panic!("expected three rows")
    };
    assert_eq!(
        (player.kind, keys.kind, future.kind),
        (Kind::Device, Kind::Remote, Kind::Unknown)
    );
    assert_eq!(keys.name, "keys-2");
    assert_eq!(player.size_bytes, Some(4096));
    assert_eq!(player.rss_bytes, None);
    assert_eq!(hub.memory, None);
}

#[test]
fn errors_are_distinct_from_an_empty_inventory() {
    for response in [
        json!({"ok":false,"plugins":[]}),
        json!({"ok":true}),
        json!({"ok":1,"plugins":[]}),
        json!({"plugins":[]}),
    ] {
        assert_eq!(
            Inventory::read(&response, None).unwrap_err(),
            InventoryError::Unavailable
        );
    }
    assert!(Inventory::read(&json!({"ok":true,"plugins":[]}), None)
        .unwrap()
        .installed
        .is_empty());
}

#[test]
fn malformed_or_ambiguous_inventory_is_rejected_as_a_whole() {
    for row in [
        json!({}),
        json!({"id":""}),
        json!({"id":"two words"}),
        json!({"id":"x".repeat(64)}),
    ] {
        let mut raw = list();
        raw["plugins"][1] = row;
        assert_eq!(
            Inventory::read(&raw, None).unwrap_err(),
            InventoryError::InvalidId
        );
    }
    let mut raw = list();
    raw["plugins"][1]["id"] = json!("player");
    assert_eq!(
        Inventory::read(&raw, None).unwrap_err(),
        InventoryError::DuplicateId
    );
}

#[test]
fn rss_is_optional_checked_and_only_for_a_running_process() {
    for (running, kib, expected) in [
        (true, 25, Some(25 * 1024)),
        (true, 0, None),
        (true, u64::MAX, None),
        (false, 100, None),
    ] {
        let mut raw = list();
        raw["plugins"][0]["running"] = json!(running);
        raw["plugins"][0]["rss_kb"] = json!(kib);
        assert_eq!(
            Inventory::read(&raw, None).unwrap().installed[0].rss_bytes,
            expected
        );
    }
}

#[test]
fn one_complete_memory_sample_and_no_free_or_swap_substitution() {
    let system = json!({"ok":true, "mem_total_kb":65536, "mem_available_kb":512});
    let mut raw = list();
    raw["mem_total_kb"] = json!(32768);
    raw["mem_free_kb"] = json!(8);
    raw["swap_free_kb"] = json!(2048);
    assert_eq!(Inventory::read(&raw, None).unwrap().memory, None);
    let m = Inventory::read(&raw, Some(&system))
        .unwrap()
        .memory
        .unwrap();
    assert_eq!((m.total, m.available), (65536 * 1024, 512 * 1024));
    raw["mem_available_kb"] = json!(0);
    let m = Inventory::read(&raw, Some(&system))
        .unwrap()
        .memory
        .unwrap();
    assert_eq!((m.total, m.available), (32768 * 1024, 0));
}

#[test]
fn invalid_or_denied_counters_are_unknown() {
    for system in [
        json!({"ok":false, "mem_total_kb":64, "mem_available_kb":4}),
        json!({"ok":true, "mem_total_kb":64, "mem_available_kb":65}),
        json!({"ok":true, "mem_total_kb":u64::MAX, "mem_available_kb":4}),
        json!({"ok":true, "mem_total_kb":0, "mem_available_kb":0}),
    ] {
        let mut raw = list();
        raw["storage"]["free_bytes"] = json!(1048577);
        let hub = Inventory::read(&raw, Some(&system)).unwrap();
        assert_eq!((hub.storage, hub.memory), (None, None));
    }
}

#[test]
fn estimates_require_one_complete_exact_match() {
    let hash = "A".repeat(64);
    let release = selected(&hash);
    let expected = Estimate {
        unpacked_bytes: Some(1024),
        ram_bytes: Some(512 * 1024),
    };
    let unknown = Estimate::default();
    assert_eq!(release.estimate(&[measurement()]), expected);
    assert_eq!(release.estimate(&[]), unknown);
    let different = "f".repeat(64);
    for (key, value) in [
        ("id", "other"),
        ("version", "2"),
        ("sha256", different.as_str()),
    ] {
        let mut other = measurement();
        other[key] = json!(value);
        assert_eq!(release.estimate(&[other.clone()]), unknown);
        assert_eq!(release.estimate(&[other, measurement()]), expected);
    }
    let mut conflict = measurement();
    conflict["ram_required_kb"] = json!(128);
    assert_eq!(release.estimate(&[measurement(), conflict]), unknown);
    for invalid in ["a".repeat(63), "g".repeat(64)] {
        let mut row = measurement();
        row["sha256"] = json!(invalid);
        assert_eq!(selected(&invalid).estimate(&[row]), unknown);
    }
}

#[test]
fn unknown_forecasts_do_not_become_zero() {
    let hash = "a".repeat(64);
    for value in [json!(null), json!("3"), json!(-1), json!(0), json!(1.2)] {
        let mut row = measurement();
        row["ram_required_kb"] = value.clone();
        row["unpacked_bytes"] = value;
        assert_eq!(selected(&hash).estimate(&[row]), Estimate::default());
    }
    let estimate = selected(&hash).estimate(&[measurement()]);
    assert_eq!(estimate.storage_fits(None), None);
    assert_eq!(estimate.memory_fits(None), None);
}

#[test]
fn full_update_and_reserve_even_when_existing_plugin_is_larger() {
    let mut raw = list();
    let estimate = selected(&"a".repeat(64)).estimate(&[measurement()]);
    for (free, fits) in [
        (0, false),
        (FLASH_RESERVE + 1023, false),
        (FLASH_RESERVE + 1024, true),
    ] {
        raw["storage"]["free_bytes"] = json!(free);
        let storage = Inventory::read(&raw, None).unwrap().storage;
        assert_eq!(estimate.storage_fits(storage), Some(fits));
        let huge = Estimate {
            unpacked_bytes: Some(u64::MAX),
            ..estimate
        };
        assert_eq!(huge.storage_fits(storage), Some(false));
    }
}

#[test]
fn memory_advice_is_independent_of_disk_space() {
    let estimate = selected(&"a".repeat(64)).estimate(&[measurement()]);
    for (available, fits) in [(0, false), (511, false), (512, true)] {
        let raw = list();
        let system = json!({"ok":true,"mem_total_kb":32768,"mem_available_kb":available});
        let hub = Inventory::read(&raw, Some(&system)).unwrap();
        assert_eq!(estimate.storage_fits(hub.storage), Some(true));
        assert_eq!(estimate.memory_fits(hub.memory), Some(fits));
    }
}

#[test]
fn malformed_metrics_do_not_hide_other_plugin_information() {
    let mut raw = list();
    raw["mem_total_kb"] = json!(32768);
    raw["mem_available_kb"] = json!(512);
    raw["plugins"][0]["rss_kb"] = json!(32769);
    raw["plugins"][1]["manifest"] = json!(42);
    raw["plugins"][1]["running"] = json!("false");
    let hub = Inventory::read(&raw, None).unwrap();
    assert_eq!(hub.installed[0].rss_bytes, None);
    assert_eq!(hub.installed[0].running, Some(true));
    assert_eq!(hub.installed[1].kind, Kind::Unknown);
    assert_eq!(hub.installed[1].running, None);
    let mut row = measurement();
    row["ram_required_kb"] = json!(u64::MAX);
    let plan = selected(&"a".repeat(64)).estimate(&[row]);
    assert_eq!(plan.memory_fits(hub.memory), None);
    assert_eq!(plan.storage_fits(hub.storage), Some(true));
}

#[test]
fn a_manifest_with_another_id_marks_only_that_row() {
    let mut raw = list();
    raw["plugins"][1]["manifest"]["id"] = json!("other");
    let hub = Inventory::read(&raw, None).unwrap();
    assert_eq!(hub.installed.len(), 3);
    let marks: Vec<_> = hub
        .installed
        .iter()
        .map(|p| p.manifest_id_differs)
        .collect();
    assert_eq!(marks, [false, true, false]);
    assert_eq!(hub.installed[1].id, "keys-2");
}

#[test]
fn a_capacity_with_all_of_it_free_is_known() {
    let mut raw = list();
    raw["storage"] = json!({"total_bytes":4096,"free_bytes":4096});
    let system = json!({"ok":true,"mem_total_kb":64,"mem_available_kb":64});
    let hub = Inventory::read(&raw, Some(&system)).unwrap();
    assert_eq!(
        hub.storage.map(|s| (s.total, s.available)),
        Some((4096, 4096))
    );
    assert_eq!(
        hub.memory.map(|m| (m.total, m.available)),
        Some((65536, 65536))
    );
}

#[test]
fn an_rss_equal_to_the_total_memory_is_kept() {
    let mut raw = list();
    raw["plugins"][0]["rss_kb"] = json!(64);
    let system = json!({"ok":true,"mem_total_kb":64,"mem_available_kb":4});
    let hub = Inventory::read(&raw, Some(&system)).unwrap();
    assert_eq!(hub.installed[0].rss_bytes, Some(64 * 1024));
}

#[test]
fn a_blank_name_or_version_is_not_kept() {
    let mut raw = list();
    raw["plugins"][0]["name"] = json!("   ");
    raw["plugins"][0]["version"] = json!(" ");
    let hub = Inventory::read(&raw, None).unwrap();
    assert_eq!(hub.installed[0].name, "player");
    assert_eq!(hub.installed[0].version, None);
}

#[test]
fn a_release_the_hub_would_refuse_gets_no_estimate() {
    let hash = "a".repeat(64);
    for (id, version) in [("two words", "2.0"), ("player", ""), ("player", " 2.0")] {
        let mut row = measurement();
        row["id"] = json!(id);
        row["version"] = json!(version);
        let release = Release {
            id,
            version,
            sha256: &hash,
        };
        assert_eq!(
            release.estimate(&[row]),
            Estimate::default(),
            "{id:?} {version:?}"
        );
    }
}
