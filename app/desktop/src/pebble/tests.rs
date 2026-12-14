use super::*;
use gpui::TestAppContext;
use hng_core::hub::plugins::{Auth, Session};
use std::fs;

#[test]
fn accepts_only_phone_compatible_lan_addresses() {
    for value in [
        "10.8.1.50",
        "172.16.1.30",
        "172.31.0.2",
        "192.168.1.50",
        "my-hub.local",
        "Hub.LOCAL",
    ] {
        assert_eq!(local_host(value).unwrap(), value.to_ascii_lowercase());
    }
    for value in [
        "",
        "172.15.1.3",
        "172.32.0.1",
        "0.0.0.0",
        "127.0.0.1",
        "169.254.20.10",
        "192.168.000.1",
        "192.168.0.300",
        "::1",
        "[fd00::1]",
        "192.168.1.21:8089",
        "name.local#fragment",
        "name.local/?next=abc",
        "https://example.org",
        "harmony-ng.downwithmusk.ca",
        "hub.local@other.local",
        "room.hub.local",
        "-bad.local",
        "end-.local",
        "http://10.0.0.1",
        "x\n.local",
        "x.local.",
        "private",
        "/local",
        "10.0.0.1/bad",
    ] {
        assert_eq!(local_host(value), None, "{value}");
    }
}

#[test]
fn missing_inaccessible_wrong_and_corrupt_files_are_never_verified() {
    let dir = tempfile::tempdir().unwrap();
    let file = dir.path().join("private-archive.pbw");
    assert_eq!(check_package(&file), Package::Unreadable);
    fs::create_dir(&file).unwrap();
    assert_eq!(check_package(&file), Package::Unreadable);
    fs::remove_dir(&file).unwrap();
    fs::write(&file, b"not a watchapp").unwrap();
    assert_eq!(check_package(&file), Package::Mismatch);
    fs::write(&file, vec![0; PBW_BYTES as usize]).unwrap();
    assert_eq!(check_package(&file), Package::Mismatch);
    assert_eq!(
        check_package(&file.with_extension("zip")),
        Package::Unreadable
    );
    assert_eq!(
        check_package(Path::new("relative.pbw")),
        Package::Unreadable
    );
    assert_eq!(
        check_package(Path::new("//files.invalid/share/remote.pbw")),
        Package::Unreadable
    );
    assert!(!Package::Unreadable.message().contains("private-archive"));
}

#[test]
#[ignore = "optional local PBW supplied for validation"]
fn supplied_pbw_matches_the_reviewed_build() {
    let file = std::env::var_os("HNG_TEST_PEBBLE_PBW").expect("supply HNG_TEST_PEBBLE_PBW");
    assert_eq!(check_package(Path::new(&file)), Package::Verified);
}

fn select(this: &mut Setup, login: bool, cx: &mut Context<Setup>) {
    this.flow = Some(Flow::Plugins);
    this.step = WORK;
    let ip = "192.168.1.50";
    let host = Host::parse(ip).unwrap();
    this.maintain.address.update(cx, |f, cx| f.set_text(ip, cx));
    this.plugins.host = Some(host.clone());
    this.plugins.auth = Some(Auth {
        auth_enabled: login,
        authenticated: true,
        role: Some("user".into()),
        username: Some("example".into()),
    });
    this.plugins.session = login.then(|| Session::simulated(host));
}

#[test]
fn the_operator_guide_copies_only_a_verified_address_and_back_returns_to_plugins() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, window, cx| {
        select(this, true, cx);
        this.plugins
            .confirm
            .update(cx, |f, cx| f.set_text("fictional", cx));
        this.plugins
            .password
            .update(cx, |f, cx| f.set_text("fictional", cx));
        cx.write_to_clipboard(ClipboardItem::new_string("unchanged".to_owned()));
        this.open_pebble(cx);
        assert!(this.plugins.connect.is_none());
        assert!(this.plugins.confirm.read(cx).text().is_empty());
        assert!(this.plugins.password.read(cx).text().is_empty());
        this.on_submit(&Submit, window, cx);
        assert_eq!(this.step, FINISHED);
        assert!(this.plugins.busy.is_none());
        this.pebble_page(Page::Phone, cx);
    })
    .unwrap();
    app.run_until_parked();
    win.update(&mut app, |this, _, cx| {
        assert_eq!(
            cx.read_from_clipboard().unwrap().text().as_deref(),
            Some("unchanged")
        );
        assert!(matches!(
            this.plugins.pebble.as_ref().unwrap().name,
            Some(Ok(_))
        ));
        this.check_pebble_hub(true, cx);
    })
    .unwrap();
    app.run_until_parked();
    win.update(&mut app, |this, _, cx| {
        assert_eq!(
            cx.read_from_clipboard().unwrap().text().as_deref(),
            Some("192.168.1.50:8089")
        );
        assert!(this.plugins.pebble.as_ref().unwrap().copied);
        this.pebble_page(Page::File, cx);
        assert!(!this.plugins.pebble.as_ref().unwrap().copied);
        this.pebble_exit(cx);
        assert!(this.plugins.pebble.is_none() && this.plugins.connect.is_none());
        assert_eq!(this.step, WORK);
        assert!(this.plugins.session.is_some());
    })
    .unwrap();
}

#[test]
fn cancelled_file_selection_keeps_the_open_hub_usable_without_login() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, _, cx| {
        select(this, false, cx);
        this.open_pebble(cx);
        this.choose_pbw(cx);
    })
    .unwrap();
    app.run_until_parked();
    assert!(app.did_prompt_for_paths());
    app.simulate_path_prompt_response(|options| {
        assert!(options.files && !options.directories && !options.multiple);
        None
    });
    app.run_until_parked();
    win.update(&mut app, |this, _, cx| {
        assert_eq!(
            this.plugins.pebble.as_ref().unwrap().package,
            Package::Missing
        );
        this.pebble_page(Page::Phone, cx);
    })
    .unwrap();
    app.run_until_parked();
    win.update(&mut app, |this, _, cx| {
        let g = this.plugins.pebble.as_ref().unwrap();
        assert!(matches!(g.name, Some(Ok(_))));
        assert!(!g.selection.as_ref().ok().unwrap().login);
        assert!(!this.plugins.auth.as_ref().unwrap().auth_enabled);
        assert!(this.plugins.session.is_none() && this.plugins.connect.is_none());
        this.go_start(cx);
        assert!(this.plugins.pebble.is_none());
    })
    .unwrap();
}

#[test]
fn late_copies_cannot_cross_a_switch_revocation_or_new_visit() {
    for case in 0..7 {
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, _, cx| {
            select(this, true, cx);
            cx.write_to_clipboard(ClipboardItem::new_string("unchanged".into()));
            this.open_pebble(cx);
            this.pebble_page(Page::Phone, cx);
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            this.check_pebble_hub(true, cx);
            match case {
                0 => this
                    .maintain
                    .address
                    .update(cx, |f, cx| f.set_text("192.168.1.51", cx)),
                1 => this.plugins.host = Some(Host::parse("192.168.1.51").unwrap()),
                2 => this.plugins.session.as_ref().unwrap().invalidate(),
                3 => {
                    this.pebble_exit(cx);
                    this.open_pebble(cx);
                    this.pebble_page(Page::Phone, cx);
                }
                4 => this.plugins.session = None,
                5 => this.flow = Some(Flow::Remotes),
                _ => this.plugins.auth.as_mut().unwrap().auth_enabled = false,
            }
        })
        .unwrap();
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            assert_eq!(
                cx.read_from_clipboard().unwrap().text().as_deref(),
                Some("unchanged")
            );
            assert!(!this.plugins.pebble.as_ref().unwrap().copied);
        })
        .unwrap();
    }
}

#[test]
fn reusing_the_same_address_does_not_match_a_different_unit() {
    let mut before = Selection {
        address: "192.168.1.50".to_owned(),
        host: Host::parse("192.168.1.50").unwrap(),
        identity: Identity::Discovered("fixture-a".into()),
        login: true,
        signed_in: true,
    };
    let visit = Arc::new(());
    let guide = Guide {
        page: Page::Phone,
        package: Package::Missing,
        selection: Ok(before.clone()),
        name: None,
        copied: false,
        visit: visit.clone(),
    };
    before.identity = Identity::Discovered("fixture-b".into());
    assert!(!guide.current(&visit, &Ok(before)));
    assert!(!guide.current(&visit, &Err(UNAVAILABLE)));
    assert!(!guide.current(&Arc::new(()), &guide.selection));
}

#[test]
fn admin_key_form_is_isolated_from_the_pebble_guide() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, _, cx| {
        select(this, true, cx);
        this.open_pebble(cx);
        this.open_connect_app(cx);
        assert!(this.plugins.pebble.is_some() && this.plugins.connect.is_none());
        this.pebble_exit(cx);
        this.open_connect_app(cx);
        assert!(this.plugins.connect.is_none(), "restricted user");
        this.plugins.auth.as_mut().unwrap().role = Some("admin".into());
        this.open_connect_app(cx);
        assert!(this.plugins.pebble.is_none());
        let form = this.plugins.connect.as_mut().unwrap();
        assert!(form.made.is_none() && !form.making);
        form.made = Some(crate::connect_app::sim_key("Example"));
        this.close_connect_app();
        this.step = WORK;
        this.open_pebble(cx);
        assert!(this.plugins.connect.is_none() && this.plugins.pebble.is_some());
    })
    .unwrap();
}

#[test]
fn confirmation_requires_the_same_unit_before_and_after_anonymous_status() {
    let selected = Selection {
        address: "192.168.1.50".to_owned(),
        host: Host::parse("192.168.1.50").unwrap(),
        identity: Identity::Discovered("fixture-a".into()),
        login: false,
        signed_in: false,
    };
    let good = || Ok("Office".to_owned());
    assert_eq!(selected.verify_with(good, || Ok(false)), good());
    assert_eq!(
        selected.verify_with(|| Err(CHANGED), || panic!("wrong peer")),
        Err(CHANGED)
    );
    assert_eq!(
        selected.verify_with(good, || Err(UNAVAILABLE)),
        Err(UNAVAILABLE)
    );
    assert_eq!(selected.verify_with(good, || Ok(true)), Err(CHANGED));
    for last in [Err(CHANGED), Err(UNAVAILABLE), Ok("Second Hub".to_owned())] {
        let mut replies = [good(), last].into_iter();
        assert!(selected
            .verify_with(|| replies.next().unwrap(), || Ok(false))
            .is_err());
        assert_eq!(replies.len(), 0);
    }
}

#[test]
fn an_unverified_or_missing_host_never_offers_a_copy() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, _, cx| {
        select(this, false, cx);
        cx.write_to_clipboard(ClipboardItem::new_string("untouched".to_owned()));
        this.plugins.host = None;
        this.open_pebble(cx);
        this.pebble_page(Page::Phone, cx);
        this.check_pebble_hub(true, cx);
        assert!(matches!(
            this.plugins.pebble.as_ref().unwrap().selection,
            Err(UNVERIFIED)
        ));
    })
    .unwrap();
    app.run_until_parked();
    assert_eq!(
        app.read_from_clipboard().unwrap().text().as_deref(),
        Some("untouched")
    );
}

#[test]
fn a_late_file_selection_cannot_overwrite_another_guide() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("test.pbw");
    fs::write(&path, b"invalid").unwrap();
    for leave in [false, true] {
        win.update(&mut app, |this, _, cx| {
            select(this, false, cx);
            this.open_pebble(cx);
            this.choose_pbw(cx);
            if leave {
                this.pebble_exit(cx);
                this.open_pebble(cx);
            }
        })
        .unwrap();
        app.run_until_parked();
        app.simulate_path_prompt_response(|_| Some(vec![path.clone()]));
        app.run_until_parked();
        win.update(&mut app, |this, _, cx| {
            let package = this.plugins.pebble.as_ref().unwrap().package;
            assert_eq!(
                package,
                if leave {
                    Package::Missing
                } else {
                    Package::Mismatch
                }
            );
            this.pebble_exit(cx);
        })
        .unwrap();
    }
}

#[test]
fn busy_plugin_work_matter_and_first_account_creation_stay_separate() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, _, cx| {
        select(this, false, cx);
        this.plugins.adding_repository = true;
        this.open_pebble(cx);
        assert!(this.plugins.pebble.is_none());
        this.plugins.adding_repository = false;
        this.plugins.matter_direct = true;
        this.open_pebble(cx);
        assert!(this.plugins.pebble.is_none());
        this.plugins.matter_direct = false;
        this.accounts.first = true;
        this.open_pebble(cx);
        assert!(this.plugins.pebble.is_none());
        assert_eq!(this.step, WORK);
    })
    .unwrap();
}
