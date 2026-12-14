use super::*;
use serde_json::json;

fn profile(demo: bool) -> Profile {
    let brands = archive::browse(None, demo).unwrap();
    let b = brands
        .iter()
        .find(|b| b.title.eq_ignore_ascii_case("Sony"))
        .unwrap();
    let models = archive::browse(Some(b), demo).unwrap();
    for model in models.iter().take(8) {
        if let Ok(p) = Profile::lookup(b, model, demo) {
            return p;
        }
    }
    panic!("no supported Sony profiles");
}
#[test]
#[ignore = "read-only check against the public Harmony IR Archive"]
fn public_archive() {
    let p = profile(false);
    println!("{} {} with {} commands", p.brand, p.model, p.commands.len());
    assert!(!p.commands.is_empty());
    p.install(&Link::preview(vec![], vec![]), "Public archive demo")
        .unwrap();
}
#[test]
fn infrared_add_selection_readback_duplicate_and_remove() {
    let other = json!({"id":"1","name":"Keep me","commands":[{"name":"Learned","raw":"existing"}]});
    let link = Link::preview(vec![other.clone()], vec![]);
    let mut p = profile(true);
    p.commands.remove(0);
    p.install(&link, "Office").unwrap();
    assert!(p.install(&link, " office ").is_err());
    let added = io::inventory(&link).unwrap().pop().unwrap();
    assert_eq!(added["commands"], json!(p.commands));
    let mut stale = added.clone();
    stale["name"] = json!("Earlier");
    assert!(link.delete(&stale).is_err());
    link.delete(&added).unwrap();
    assert_eq!(io::inventory(&link).unwrap(), vec![other]);
}
#[test]
fn multi_batch_only_adds_to_the_verified_record() {
    let mut p = profile(true);
    p.commands = (0..120)
        .map(|i| json!({"name":format!("Code {i}"),"raw":"00AA ".repeat(128)}))
        .collect();
    let link = Link::preview(vec![], vec![]);
    p.install(&link, "Receiver").unwrap();
    let rows = io::inventory(&link).unwrap();
    assert_eq!(rows.len(), 1);
    assert_eq!(rows[0]["commands"], json!(p.commands));
}
#[test]
fn no_blind_retry_after_a_lost_reply() {
    let simulated = Link::preview(vec![], vec![]);
    let transport = simulated.clone();
    let link = Link::live(move |call| {
        let write = call.body.is_some();
        let v = transport.call(call)?;
        if write {
            Err("Disconnected".into())
        } else {
            Ok(v)
        }
    });
    link.pin_panel().unwrap();
    let p = profile(true);
    assert!(p.install(&link, "TV").unwrap_err().contains("Refresh"));
    assert!(p.install(&link, "TV").is_err());
    assert_eq!(io::inventory(&simulated).unwrap().len(), 1);
}
fn plugin(link: &Link, key: &str) -> Entry {
    link.catalog()
        .unwrap()
        .entries
        .into_iter()
        .find(|e| e.id() == key)
        .unwrap()
}
#[test]
fn plugin_roles_and_dependency_checks() {
    let link = Link::preview(
        vec![json!({"id":"8","name":"Den","commands":[{"plugin":"apple-tv"}]})],
        vec!["apple-tv".into(), p::PS3_BD_REMOTE_ID.into()],
    );
    let apple = plugin(&link, "apple-tv");
    assert_eq!(apple.kind(), Some(p::Kind::Device));
    assert_eq!(
        plugin(&link, p::PS3_BD_REMOTE_ID).kind(),
        Some(p::Kind::Remote)
    );
    assert!(link.plugins(&apple, true).is_err());
    let roku = plugin(&link, "roku-ecp");
    link.plugins(&roku, false).unwrap();
    assert!(link.plugins(&roku, false).is_err());
    link.plugins(&plugin(&link, "roku-ecp"), true).unwrap();
    assert!(link.catalog().unwrap().installed.active("apple-tv"));
}
#[test]
fn bluetooth_unpair_then_remove_restore_and_pair() {
    let link = Link::preview(vec![], vec![p::PS3_BD_REMOTE_ID.into()]);
    let entry = plugin(&link, p::PS3_BD_REMOTE_ID);
    assert!(link.plugins(&entry, true).is_err());
    let hands = link.remotes().unwrap();
    let sony = hands.list.ps3.as_ref().unwrap();
    assert!(link.unpair(sony, "stale").is_err());
    link.unpair(sony, &hands.identity(sony).unwrap()).unwrap();
    link.plugins(&entry, true).unwrap();
    link.activate(p::BundledAction::Restore).unwrap();
    link.pair(true).unwrap();
    assert!(link.remotes().unwrap().list.ps3.is_some())
}
#[test]
fn harmony_pairing_rechecks_the_slot() {
    let link = Link::preview(vec![], vec![]);
    let hands = link.remotes().unwrap();
    let remote = &hands.list.rf[0];
    assert!(link.unpair(remote, "different").is_err());
    link.unpair(remote, &hands.identity(remote).unwrap())
        .unwrap();
    assert_eq!(link.remotes().unwrap().list.rf.len(), 1);
    link.pair(false).unwrap();
    assert_eq!(link.remotes().unwrap().list.rf.len(), 2);
}

#[test]
fn resource_details_use_one_authorized_read_and_keep_limited_sessions_usable() {
    use std::sync::{
        atomic::{AtomicUsize, Ordering},
        Arc,
    };
    for (status, expected_reads, expected) in [
        (
            json!({"hub_id":"a","role":"admin","auth_enabled":true}),
            1,
            Some((32768, 7000)),
        ),
        (
            json!({"hub_id":"a","role":"admin","auth_enabled":true,"mem_total_kb":61440,"mem_available_kb":9000}),
            0,
            Some((61440, 9000)),
        ),
        (
            json!({"hub_id":"a","role":"user","auth_enabled":true}),
            0,
            None,
        ),
        (
            json!({"hub_id":"a","role":"admin","auth_enabled":false}),
            0,
            None,
        ),
        (json!({"hub_id":"a","mem_total_kb":32768}), 0, None),
    ] {
        let calls = Arc::new(AtomicUsize::new(0));
        let reads = calls.clone();
        let link = Link::live(move |call| {
            assert!(call.body.is_none());
            match call.path {
                "/api/status" => Ok(status.clone()),
                "/api/plugins" => Ok(json!({"plugins":[],"platform":"v4"})),
                "/api/plugins/marketplace" => Err("Offline".into()),
                "/api/system-info" => {
                    reads.fetch_add(1, Ordering::SeqCst);
                    Ok(json!({"mem_total_kb":32768,"mem_available_kb":7000}))
                }
                _ => panic!("Unexpected plugin call"),
            }
        })
        .bound_to(Some("a"));
        let pinned = link.pin_panel().unwrap();
        let list = link.catalog_for(Some(&pinned)).unwrap();
        assert!(list.offline && list.entries.iter().any(|e| e.id() == "apple-tv"));
        assert_eq!(
            list.installed.resources.memory_bytes(),
            expected.map(|(t, a)| (t * 1024u64, a * 1024u64))
        );
        // No diagnostic call or stale readings during a write preflight.
        assert!(link.catalog().unwrap().installed.resources.needs_memory());
        assert_eq!(calls.load(Ordering::SeqCst), expected_reads);
    }
}

#[test]
fn do_not_mix_measurements_between_hubs_or_fabricate_missing_ram() {
    let link = Link::live(|call| match call.path {
        "/api/plugins" => Ok(json!({"plugins":[],"platform":"v4"})),
        "/api/plugins/marketplace" => Ok(json!({"marketplace":[]})),
        "/api/system-info" => {
            Ok(json!({"hub_id":"b","mem_total_kb":60000,"mem_available_kb":9000}))
        }
        _ => panic!("Unexpected plugin call"),
    })
    .bound_to(Some("a"));
    let mut status = json!({"hub_id":"a","role":"admin","auth_enabled":true,"mem_total_kb":32768});
    let list = link.catalog_for(Some(&status)).unwrap();
    assert_eq!(list.installed.resources.memory_usage(), "Unknown");
    status["hub_id"] = json!("b");
    assert!(link.catalog_for(Some(&status)).is_err());

    let mut hub =
        OnHub::inventory(&json!({"plugins":[],"mem_total_kb":32768,"mem_available_kb":2048}))
            .unwrap();
    supplement_memory(&mut hub, &status, || -> Result<Value> {
        panic!("inventory already has measurements")
    })
    .unwrap();
    assert_eq!(
        hub.resources.memory_bytes(),
        Some((32768 * 1024, 2048 * 1024))
    );
}

#[test]
fn plugin_update_asks_capable_hub_to_measure_then_reads_back() {
    use std::sync::atomic::{AtomicBool, Ordering};
    let updated = AtomicBool::new(false);
    let link = Link::live(move |call| match call.path {
        "/api/status" => Ok(json!({"hub_id":"a","role":"admin","auth_enabled":true})),
        "/api/plugins" => {
            let version = if updated.load(Ordering::SeqCst) {
                "2.0.0"
            } else {
                "1.0.0"
            };
            Ok(
                json!({"plugins":[{"id":"audio","name":"Audio","version":version,
                   "size_bytes":65536,"enabled":true,"running":true}],"platform":"v4",
                "storage":{"total_bytes":8_000_000,"free_bytes":266240,
                           "reserve_bytes":262144,"reuse_unchanged":true}}),
            )
        }
        "/api/plugins/marketplace" => Ok(json!({"marketplace":[{
            "id":"audio","name":"Audio","version":"2.0.0","compatible":true,
            "unpacked_bytes":65536,"sha256":"0".repeat(64),
            "download_url":"https://example.invalid/audio.tar.gz"
        }]})),
        "/api/plugins/install" => {
            assert!(call.body.is_some() && !updated.swap(true, Ordering::SeqCst));
            Ok(json!({"ok":true}))
        }
        _ => panic!("Unexpected plugin call"),
    });
    link.pin_panel().unwrap();
    let list = link.catalog().unwrap();
    let entry = list.entries.iter().find(|e| e.id() == "audio").unwrap();
    assert_eq!(list.installed.advice(entry).label, "Hub will check space");
    link.plugins(entry, false).unwrap();
    let refreshed = link.catalog().unwrap();
    let audio = refreshed
        .entries
        .iter()
        .find(|e| e.id() == "audio")
        .unwrap();
    assert!(!audio.can_install());
}

#[test]
fn plugin_install_checks_space_again_before_any_post() {
    use std::sync::atomic::{AtomicBool, Ordering};
    let first = AtomicBool::new(true);
    let link = Link::live(move |call| {
        assert!(
            call.body.is_none(),
            "a storage shortage must stop the write"
        );
        match call.path {
            "/api/status" => Ok(json!({"hub_id":"a","role":"admin","auth_enabled":true})),
            "/api/plugins" => {
                let free = if first.swap(false, Ordering::SeqCst) {
                    8_000_000
                } else {
                    1
                };
                Ok(json!({"plugins":[],"platform":"v4","ipv6_available":true,
                    "storage":{"total_bytes":8_000_000,"free_bytes":free}}))
            }
            "/api/plugins/marketplace" => Ok(json!({"marketplace":[]})),
            "/api/system-info" => Err("Diagnostics unavailable".into()),
            _ => panic!("Unexpected plugin call"),
        }
    });
    let status = link.pin_panel().unwrap();
    let list = link.catalog_for(Some(&status)).unwrap();
    assert!(list.installed.resources.needs_memory());
    let apple = list.entries.iter().find(|e| e.id() == "apple-tv").unwrap();
    assert!(apple.can_install());
    assert!(!list.installed.advice(apple).blocked);
    let error = link.plugins(apple, false).unwrap_err();
    assert!(error.contains("free space"), "{error}");
}
