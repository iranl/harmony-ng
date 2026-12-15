use hng_core::plugin_contract::{inspect, Access};
use hng_core::plugin_measurements::{
    release_coverage, select, Channel, Connection, Key, Memory, Observation, Record, ReleaseError,
    Source, Unknown, BENCHMARK_SECONDS, LIVE_SECONDS,
};
use serde_json::Value;

const TIME: u64 = 1_800_000_000;
const SCENARIO: &str = "lamp-local-v1";
const INPUT: &str = "studio-keys-v1";
const FIXTURES: &str = include_str!("fixtures/plugin-measurements-v1.json");

fn examples() -> Vec<Record> {
    serde_json::from_str(FIXTURES).unwrap()
}

fn example<'a>(key: &Key, records: &'a [Record]) -> Result<Observation<'a>, Unknown> {
    select(key, records, SCENARIO, TIME, Channel::Examples)
}

// Exercise the coverage policy on a simulated trusted input in memory. Never
// rewrite fixture files or export these simulated values as measurements.
fn simulated_review() -> Vec<Record> {
    let mut records = examples();
    for r in &mut records {
        r.source = Source::ReleaseBenchmark;
    }
    records
}

fn gate(records: &[Record], input: bool) -> Result<(), ReleaseError> {
    let m: Value = serde_json::from_str(include_str!("fixtures/plugin-manifests-v1.json")).unwrap();
    let pinned = examples();
    let (role, start, size, scenario) = if input {
        ("remote", 2, 1536, INPUT)
    } else {
        ("device", 0, 12288, SCENARIO)
    };
    let target = [&pinned[start].key, &pinned[start + 1].key];
    release_coverage(
        inspect(&m[role]).unwrap(),
        target,
        size,
        records,
        scenario,
        TIME,
    )
}

#[test]
fn fixtures_are_never_device_or_release_evidence() {
    let records = examples();
    assert_eq!(
        example(&records[0].key, &records).unwrap().record(),
        &records[0]
    );
    assert_eq!(
        gate(&records, false),
        Err(ReleaseError::Measurement {
            ram_mb: 32,
            reason: Unknown::Unverified
        })
    );
    assert!(gate(&records, true).is_err());
    for c in [Channel::Unverified, Channel::ReviewedBenchmarks] {
        assert_eq!(
            select(&records[0].key, &records, SCENARIO, TIME, c),
            Err(Unknown::Unverified)
        );
    }
    assert!(gate(&[], false).is_err());
}

#[test]
fn all_five_dimensions_must_match_even_with_one_candidate() {
    let records = examples();
    let expected = &records[0].key;
    for key in [
        Key {
            plugin_id: "other".into(),
            ..expected.clone()
        },
        Key {
            version: "1.0.1".into(),
            ..expected.clone()
        },
        Key {
            package_sha256: "a".repeat(64),
            ..expected.clone()
        },
        Key {
            ram_mb: 64,
            ..expected.clone()
        },
        Key {
            firmware_build: "a".repeat(64),
            ..expected.clone()
        },
    ] {
        assert_eq!(example(&key, &records[..1]), Err(Unknown::Missing));
    }
    for key in [
        Key {
            ram_mb: 48,
            ..expected.clone()
        },
        Key {
            firmware_build: "4.0.3".into(),
            ..expected.clone()
        },
        Key {
            package_sha256: "A".repeat(64),
            ..expected.clone()
        },
        Key {
            plugin_id: String::new(),
            ..expected.clone()
        },
    ] {
        assert_eq!(example(&key, &records), Err(Unknown::Target));
    }
    let mut extra = records.clone();
    extra.push(records[0].clone());
    assert_eq!(example(expected, &extra), Err(Unknown::Ambiguous));
}

#[test]
fn expired_or_mismatched_scenarios_are_unknown() {
    let records = examples();
    let key = &records[0].key;
    let find = |now, scenario| select(key, &records, scenario, now, Channel::Examples);
    assert!(find(TIME + BENCHMARK_SECONDS, SCENARIO).is_ok());
    assert_eq!(
        find(TIME + BENCHMARK_SECONDS + 1, SCENARIO),
        Err(Unknown::Stale)
    );
    assert_eq!(find(TIME - 1, SCENARIO), Err(Unknown::Invalid));
    assert_eq!(find(TIME, INPUT), Err(Unknown::Scenario));
}

#[test]
fn connected_readings_expire_and_are_scoped_by_hub_account_and_connection() {
    let mut records = examples();
    let r = &mut records[0];
    r.source = Source::DeviceReading;
    r.sample.duration_s = 0;
    r.sample.interval_ms = 0;
    r.sample.repeat_count = 1;
    r.hub_used_bytes = Some(10 * 1024 * 1024);
    r.process_rss_bytes = Some(120000);
    r.baseline = Memory::default();
    r.enabled = Memory::default();
    r.process_rss = None;
    let current = Connection {
        hub: "one",
        account: "admin",
        generation: 4,
        access: Access::Administrator,
    };
    let read = |selected, observed, now| {
        select(
            &records[0].key,
            &records,
            SCENARIO,
            now,
            Channel::Authorized {
                current: selected,
                observed,
            },
        )
    };
    assert!(read(current, current, TIME + LIVE_SECONDS).is_ok());
    assert_eq!(
        read(current, current, TIME + LIVE_SECONDS + 1),
        Err(Unknown::Stale)
    );
    for other in [
        Connection {
            hub: "two",
            ..current
        },
        Connection {
            account: "other",
            ..current
        },
        Connection {
            generation: 5,
            ..current
        },
        Connection {
            access: Access::Restricted,
            ..current
        },
        Connection {
            access: Access::Unknown,
            ..current
        },
    ] {
        assert_eq!(read(other, current, TIME), Err(Unknown::Connection));
    }
    for other in [
        Connection { hub: "", ..current },
        Connection {
            account: "",
            ..current
        },
        Connection {
            access: Access::Restricted,
            ..current
        },
    ] {
        assert_eq!(read(other, other, TIME), Err(Unknown::Connection));
    }
    assert!(gate(&records, false).is_err());
    records[0].enabled.idle_bytes = Some(12345);
    assert_eq!(
        select(
            &records[0].key,
            &records,
            SCENARIO,
            TIME,
            Channel::Authorized {
                current,
                observed: current
            }
        ),
        Err(Unknown::Invalid)
    );
}

#[test]
fn whole_hub_delta_uses_paired_counters_never_process_rss() {
    let mut rows = examples();
    let key = rows[0].key.clone();
    assert_eq!(
        example(&key, &rows).unwrap().hub_change(),
        (Some(262144), Some(524288))
    );
    rows[0].enabled.idle_bytes = Some(rows[0].baseline.idle_bytes.unwrap() - 4096);
    rows[0].process_rss = None;
    rows[0].baseline.peak_active_bytes = None;
    assert_eq!(
        example(&key, &rows).unwrap().hub_change(),
        (Some(-4096), None)
    );
}

#[test]
fn invalid_counters_schema_and_timing_fail_closed() {
    let expected = examples()[0].key.clone();
    for (pointer, value) in [
        ("/schema_version", 2),
        ("/sample/sampled_at_unix_s", 0),
        ("/sample/duration_s", 0),
        ("/sample/interval_ms", 60001),
        ("/sample/repeat_count", 0),
        ("/download_bytes", 0),
        ("/installed_bytes", u64::MAX),
        ("/peak_temp_install_bytes", 0),
        ("/mem_total_kb", 65536),
        ("/process_rss/idle_bytes", u64::MAX),
        ("/enabled/peak_active_bytes", 30720 * 1024 + 1),
    ] {
        let mut v = serde_json::to_value(&examples()[0]).unwrap();
        *v.pointer_mut(pointer).unwrap() = value.into();
        let r: Record = serde_json::from_value(v).unwrap();
        assert_eq!(example(&expected, &[r]), Err(Unknown::Invalid), "{pointer}");
    }
    for bad in [
        r#""schema_version":1,"schema_version":1"#,
        r#""schema_version":true"#,
        r#""schema_version":-1"#,
        r#""schema_version":1,"extra":1"#,
    ] {
        assert!(serde_json::from_str::<Vec<Record>>(
            &FIXTURES.replace(r#""schema_version": 1"#, bad)
        )
        .is_err());
    }
}

#[test]
fn matching_physical_class_requires_measured_mem_total() {
    for (i, low, high) in [(0, 24576, 32768), (1, 57344, 65536)] {
        let mut rows = examples();
        let key = rows[i].key.clone();
        for value in [low - 1, low, high, high + 1, u64::MAX] {
            rows[i].mem_total_kb = value;
            assert_eq!(example(&key, &rows).is_ok(), (low..=high).contains(&value));
        }
    }
}

#[test]
fn coverage_requires_both_classes_for_each_distinct_consumer() {
    let reviewed = simulated_review();
    assert!(gate(&reviewed, false).is_ok());
    assert!(gate(&reviewed, true).is_ok());
    assert_eq!(
        gate(&reviewed[..1], false),
        Err(ReleaseError::Measurement {
            ram_mb: 64,
            reason: Unknown::Missing
        })
    );
    assert!(gate(&reviewed[1..], false).is_err());
    let mut mismatch = reviewed.clone();
    mismatch[1].download_bytes = Some(500);
    assert_eq!(gate(&mismatch, false), Err(ReleaseError::Package));
    mismatch[2].process_rss = reviewed[0].process_rss.clone();
    assert_eq!(gate(&mismatch, true), Err(ReleaseError::Package));
}

#[test]
fn partial_measurements_cannot_qualify_a_release() {
    for path in [
        "/download_bytes",
        "/installed_bytes",
        "/peak_temp_install_bytes",
        "/unpacked_bytes",
        "/baseline/idle_bytes",
        "/enabled/idle_bytes",
        "/enabled/peak_active_bytes",
        "/baseline/peak_active_bytes",
    ] {
        let mut v = serde_json::to_value(simulated_review()).unwrap();
        *v[1].pointer_mut(path).unwrap() = Value::Null;
        let records: Vec<Record> = serde_json::from_value(v).unwrap();
        assert_eq!(
            gate(&records, false),
            Err(ReleaseError::Incomplete(64)),
            "{path}"
        );
    }
    for (duration, interval, repeats) in [(59, 1000, 3), (60, 1001, 3), (60, 1000, 2)] {
        let mut records = simulated_review();
        records[0].sample.duration_s = duration;
        records[0].sample.interval_ms = interval;
        records[0].sample.repeat_count = repeats;
        assert_eq!(gate(&records, false), Err(ReleaseError::Incomplete(32)));
    }
}
