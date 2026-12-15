use super::*;

fn hub() -> Hub {
    Hub {
        generation: 1,
        unit_id: "unit-a".into(),
        name: "Studio".into(),
        host: "studio.local".into(),
        ip: [192, 168, 30, 23].into(),
        port: 8089,
        sign_in_required: true,
    }
}

fn ready() -> Guide {
    let mut guide = Guide::default();
    guide.open(Some(hub()));
    let request = guide.begin(Some(hub()), false).unwrap();
    assert!(guide.finish(&request, Some(hub()), Some(hub())).is_none());
    assert!(matches!(guide.page, Page::Phone { copied: false }));
    guide
}

#[test]
fn local_hosts_must_resolve_to_the_selected_private_ipv4() {
    let mut target = hub();
    for text in [
        "",
        "service",
        "one.two.local",
        "-invalid.local",
        "invalid-.local",
        "studio.local:8089",
        "studio.local/path",
        "other@studio.local",
        "studio.local\n",
        "192.168.30.24",
        "127.0.0.1",
        "::1",
        "studio.local?x",
    ] {
        target.host = text.into();
        assert!(target.endpoint().is_none());
    }
    target.host = "Studio.LOCAL".into();
    assert_eq!(target.endpoint().as_deref(), Some("studio.local:8089"));
    target.host = target.ip.to_string();
    assert_eq!(target.endpoint().as_deref(), Some("192.168.30.23:8089"));
    target = hub();
    target.ip = [203, 0, 113, 12].into();
    assert!(target.endpoint().is_none());
    target = hub();
    target.port = 8080;
    assert!(target.endpoint().is_none());
    target = hub();
    target.unit_id.clear();
    assert!(target.endpoint().is_none());
}

#[test]
fn file_guide_and_copy_do_not_require_a_watch_or_grant() {
    for sign_in_required in [false, true] {
        let selected = Some(Hub {
            sign_in_required,
            ..hub()
        });
        let mut guide = Guide::default();
        guide.open(selected.clone());
        assert!(matches!(guide.page, Page::File));
        assert!(guide.begin(selected.clone(), true).is_none());
        let show = guide.begin(selected.clone(), false).unwrap();
        assert!(guide
            .finish(&show, selected.clone(), selected.clone())
            .is_none());
        let copy = guide.begin(selected.clone(), true).unwrap();
        assert!(guide.begin(selected.clone(), true).is_none());
        assert_eq!(
            guide
                .finish(&copy, selected.clone(), selected.clone())
                .as_deref(),
            Some("studio.local:8089")
        );
        assert!(guide.finish(&copy, selected.clone(), selected).is_none());
    }
}

#[test]
fn failed_check_hides_address_and_allows_manual_retry() {
    let mut guide = ready();
    let copy = guide.begin(Some(hub()), true).unwrap();
    assert!(guide.finish(&copy, None, Some(hub())).is_none());
    assert!(matches!(guide.page, Page::Unavailable));
    assert!(guide.begin(Some(hub()), true).is_none());
    let retry = guide.begin(Some(hub()), false).unwrap();
    assert!(guide.finish(&retry, Some(hub()), Some(hub())).is_none());
    assert!(matches!(guide.page, Page::Phone { copied: false }));
}

#[test]
fn missing_access_or_identity_keeps_the_offline_guide_available() {
    let mut guide = Guide::default();
    guide.open(None);
    assert!(matches!(guide.page, Page::File));
    assert!(guide.begin(None, false).is_none());
    assert!(matches!(guide.page, Page::Unavailable));
    assert!(guide.begin(Some(hub()), true).is_none());
}

#[test]
fn replacing_a_hub_before_during_or_after_the_probe_never_copies() {
    for changed in [
        None,
        Some(Hub {
            unit_id: "unit-b".into(),
            ..hub()
        }),
        Some(Hub {
            generation: 2,
            ..hub()
        }),
        Some(Hub {
            host: "other.local".into(),
            ..hub()
        }),
        Some(Hub {
            ip: [192, 168, 30, 14].into(),
            ..hub()
        }),
        Some(Hub {
            sign_in_required: false,
            ..hub()
        }),
    ] {
        assert!(ready().begin(changed.clone(), true).is_none());
        for (observed, now) in [(changed.clone(), Some(hub())), (Some(hub()), changed)] {
            let mut guide = ready();
            let req = guide.begin(Some(hub()), true).unwrap();
            assert!(guide.finish(&req, observed, now).is_none());
            assert!(matches!(guide.page, Page::Unavailable));
        }
    }
}

#[test]
fn delayed_completion_cannot_copy_after_reopening_the_same_guide() {
    let mut guide = ready();
    let old = guide.begin(Some(hub()), true).unwrap();
    guide.open(Some(hub()));
    let new = guide.begin(Some(hub()), false).unwrap();
    assert!(guide.finish(&old, Some(hub()), Some(hub())).is_none());
    assert!(matches!(guide.page, Page::Checking(_)));
    assert!(guide.finish(&new, Some(hub()), Some(hub())).is_none());
    assert!(matches!(guide.page, Page::Phone { copied: false }));
}
