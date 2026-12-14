use super::*;
use gpui::TestAppContext;

// Each single-threaded GPUI test gets a private output directory. A parallel
// test must never race a preview that damages or deletes its own checksum.
pub(super) fn fixture_dir() -> PathBuf {
    thread_local! {
        static DIR: tempfile::TempDir = tempfile::tempdir().expect("temporary fixture directory");
    }
    DIR.with(|dir| dir.path().to_owned())
}

fn settle(app: &mut TestAppContext) {
    app.run_until_parked();
    app.executor().advance_clock(Duration::from_secs(1));
    app.run_until_parked();
}

fn idle(view: &Setup) {
    assert!(!view.install.running && view.install.installed.is_none());
    assert!(view.backup_approval.is_none());
}

fn sample(view: &Setup) -> Receipt {
    let Some(Page::Saved(saved)) = &view.stock_backup else {
        panic!("expected a saved, verified preview")
    };
    saved.receipt.clone()
}

// Each sample was created by this specific preview with create_new.
fn discard_sample(r: &Receipt) {
    assert!(r.path().starts_with(fixture_dir()));
    std::fs::remove_file(r.path().with_extension("tar.sha256")).unwrap();
    std::fs::remove_file(r.path()).unwrap();
}

#[test]
fn no_tar_stops_on_disk_and_requires_explicit_choice() {
    for stop in [true, false] {
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_on("install-backup-no-tar", w, cx);
            this.begin_settings_backup(cx);
            let Some(Page::Busy(first)) = &this.stock_backup else {
                panic!("copy not started")
            };
            let first = first.clone();
            this.begin_settings_backup(cx);
            this.go_start(cx);
            this.continue_from_backup(cx);
            assert!(this.backup_running(&first));
            assert!(!this.looks_on_usb());
            idle(this);
        })
        .unwrap();
        settle(&mut app);
        let receipt = win
            .update(&mut app, |this, w, cx| {
                let r = sample(this);
                assert_eq!(r.method(), export::Method::ComputerArchive);
                r.verify(fixture::unit()).unwrap();
                this.on_submit(&Submit, w, cx);
                assert!(matches!(this.stock_backup, Some(Page::Saved(_))));
                idle(this);
                if stop {
                    this.go_start(cx);
                    assert!(this.stock_backup.is_none() && this.flow.is_none());
                    this.continue_from_backup(cx);
                } else {
                    this.continue_from_backup(cx);
                    this.continue_from_backup(cx);
                    assert!(this.copying_stock());
                }
                r
            })
            .unwrap();
        settle(&mut app);
        win.update(&mut app, |this, _, cx| {
            idle(this);
            assert_eq!(
                matches!(this.stock_backup, Some(Page::PreviewComplete)),
                !stop
            );
            this.go_start(cx);
            idle(this);
        })
        .unwrap();
        receipt.verify(fixture::unit()).unwrap();
        discard_sample(&receipt);
    }
}

#[test]
fn failures_cannot_continue_even_after_retry() {
    for (case, why) in [
        ("no-tools", export::Error::Tools),
        ("no-metadata", export::Error::Metadata),
        ("interrupted", export::Error::Connection),
        ("truncated", export::Error::Archive),
        ("missing", export::Error::Archive),
    ] {
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_on(&format!("install-backup-{case}"), w, cx);
            this.begin_settings_backup(cx);
        })
        .unwrap();
        let title = backup_problem(why).title;
        for retry in [true, false] {
            settle(&mut app);
            win.update(&mut app, |this, w, cx| {
                this.on_submit(&Submit, w, cx);
                this.continue_from_backup(cx);
                let Some(Page::Failed(failure)) = &this.stock_backup else {
                    panic!("{case} did not stop on the backup failure screen")
                };
                assert_eq!(failure.stop.title, title, "{case}, first attempt = {retry}");
                idle(this);
                if retry {
                    this.retry_backup(cx);
                    assert!(this.copying_stock());
                } else {
                    this.go_start(cx);
                    assert!(this.stock_backup.is_none() && this.flow.is_none());
                }
            })
            .unwrap();
        }
    }
}

#[test]
fn stale_selection_or_changed_file_blocks_consent_and_retry_preserves_old_copy() {
    for change in ["choice", "address", "file", "disconnected"] {
        let mut app = TestAppContext::single();
        let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
        win.update(&mut app, |this, w, cx| {
            this.open_on("install-backup-empty", w, cx);
            this.begin_settings_backup(cx);
        })
        .unwrap();
        settle(&mut app);
        let receipt = win
            .update(&mut app, |this, _, cx| {
                let r = sample(this);
                assert!(r.empty_cache());
                match change {
                    "file" => {
                        std::fs::write(r.path().with_extension("tar.sha256"), b"changed").unwrap()
                    }
                    "choice" => this.old_setup = Some(OldSetup::StartFresh),
                    "address" => {
                        if let Some(Page::Saved(s)) = &mut this.stock_backup {
                            s.selected.target.address = "192.0.2.7".into()
                        }
                    }
                    _ => this.detection = Detection::Found(detect::simulated_hub(None)),
                }
                this.continue_from_backup(cx);
                r
            })
            .unwrap();
        settle(&mut app);
        win.update(&mut app, |this, _, cx| {
            idle(this);
            assert!(
                matches!(&this.stock_backup, Some(Page::Failed(_))),
                "{change}"
            );
            this.retry_backup(cx);
            assert_eq!(this.copying_stock(), change == "file");
        })
        .unwrap();
        settle(&mut app);
        win.update(&mut app, |this, _, cx| {
            idle(this);
            if change == "file" {
                let fresh = sample(this);
                assert_ne!(fresh.path(), receipt.path());
                fresh.verify(fixture::unit()).unwrap();
                discard_sample(&fresh);
            } else {
                assert!(matches!(&this.stock_backup, Some(Page::Failed(_))));
                receipt.verify(fixture::unit()).unwrap();
            }
            this.go_start(cx);
        })
        .unwrap();
        discard_sample(&receipt);
    }
}

#[test]
fn only_the_normal_stock_install_step_can_begin() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, w, cx| {
        this.open_on("install-backup", w, cx);
        this.missing_stock_key = true;
        assert!(this.backup_target().is_none());
        this.missing_stock_key = false;
        let mut hub = detect::simulated_hub(Some("Example".into()));
        for system in [System::Unknown, System::HarmonyNg] {
            hub.system = system;
            this.detection = Detection::Found(hub.clone());
            this.begin_settings_backup(cx);
            assert!(this.stock_backup.is_none());
        }
        this.go_start(cx);
        this.begin_settings_backup(cx);
        assert!(this.stock_backup.is_none());
        idle(this);
    })
    .unwrap();
}

#[test]
fn wrapping_display_never_alters_copy_target() {
    let path = Path::new(r"C:\A long fake tester folder with spaces\logitech\stock_2026-12-14.tar");
    assert_eq!(
        wrapped_path(path).replace('\u{200b}', ""),
        path.to_string_lossy()
    );
}

#[test]
fn existing_trust_selection_is_explicit_and_does_not_open_real_files_in_preview() {
    let mut app = TestAppContext::single();
    let win = app.add_window(|w, cx| Setup::with_backend(Backend::Simulated, w, cx));
    win.update(&mut app, |this, w, cx| {
        this.open_on("install-backup-trust", w, cx);
        this.begin_settings_backup(cx);
    })
    .unwrap();
    settle(&mut app);
    win.update(&mut app, |this, _, cx| {
        assert!(matches!(&this.stock_backup,Some(Page::Failed(f)) if f.stop.title==TRUST_MISSING));
        idle(this);
        this.choose_trust_file(cx);
        assert!(matches!(&this.stock_backup,Some(Page::Failed(f)) if f.stop.title==TRUST_SELECTED));
        idle(this);
        this.retry_backup(cx);
    })
    .unwrap();
    settle(&mut app);
    win.update(&mut app, |this, _, cx| {
        let r = sample(this);
        assert_eq!(r.method(), export::Method::ComputerArchive);
        idle(this);
        this.go_start(cx);
        discard_sample(&r);
    })
    .unwrap();
}
