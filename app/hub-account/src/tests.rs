use super::*;
use std::cell::{Cell, RefCell};
use vault::Entry;

mod daemon;

#[derive(Default)]
struct Memory {
    items: RefCell<Vec<(App, Entry)>>,
    fail: Cell<bool>,
}
impl Vault for Memory {
    fn entries(&self, a: App) -> Result<Vec<Entry>, Error> {
        Ok(self
            .items
            .borrow()
            .iter()
            .filter(|(app, _)| *app == a)
            .map(|(_, e)| e.clone())
            .collect())
    }
    fn put(&self, a: App, item: &Entry) -> Result<(), Error> {
        if self.fail.get() {
            return Err(Error::Storage);
        }
        self.items.borrow_mut().push((a, item.clone()));
        Ok(())
    }
    fn delete(&self, a: App, p: &Profile) -> Result<(), Error> {
        self.items
            .borrow_mut()
            .retain(|(app, e)| *app != a || e.profile != *p);
        Ok(())
    }
}
fn found(id: &str, last: u8) -> mdns::FoundHub {
    mdns::FoundHub {
        id: id.into(),
        name: "TV Room".into(),
        address: [192, 168, 11, last].into(),
        version: None,
        ram: None,
        auth: true,
    }
}
struct Fake {
    busy: Cell<bool>,
    lifecycle: Cell<bool>,
    peer: RefCell<mdns::FoundHub>,
    user: Cell<&'static str>,
    role: Cell<&'static str>,
    calls: RefCell<Vec<(&'static str, String, bool)>>,
    fail: Cell<Option<Error>>,
    old: Cell<bool>,
    revoked: Cell<bool>,
    total: Cell<Option<u64>>,
    mismatch: Cell<bool>,
    wrong_role: Cell<bool>,
    ambiguous_logout: Cell<bool>,
    auth_off: Cell<bool>,
    stale_after_create: Cell<u8>,
    labels: RefCell<Vec<(String, String, String, String)>>,
    cancel: RefCell<Option<Attempt>>,
}
impl Fake {
    fn new() -> Self {
        Self {
            busy: Cell::new(false),
            lifecycle: Cell::new(false),
            peer: RefCell::new(found("unit-a", 1)),
            user: Cell::new("admin"),
            role: Cell::new("admin"),
            calls: Default::default(),
            fail: Cell::new(None),
            old: Cell::new(false),
            revoked: Cell::new(false),
            total: Cell::new(None),
            mismatch: Cell::new(false),
            wrong_role: Cell::new(false),
            ambiguous_logout: Cell::new(false),
            auth_off: Cell::new(false),
            stale_after_create: Cell::new(0),
            labels: Default::default(),
            cancel: Default::default(),
        }
    }
    fn target(&self) -> Target {
        let h = self.peer.borrow();
        Target::from_probe(h.address.into(), None, Some(h.clone())).unwrap()
    }
    fn count(&self, key: &str) -> usize {
        self.calls
            .borrow()
            .iter()
            .filter(|(_, p, _)| p.starts_with(key))
            .count()
    }
    fn client<'a>(&'a self, v: &'a dyn Vault) -> Accounts<'a> {
        Accounts {
            wire: self,
            vault: v,
            app: App::Setup,
        }
    }
    fn save(&self, v: &dyn Vault) -> Access {
        let access = self
            .client(v)
            .sign_in(
                &self.target(),
                self.user.get(),
                "fixture-test",
                Mode::Remember,
                &Attempt::default(),
            )
            .unwrap();
        assert!(access.profile().is_some());
        access
    }
}
impl Wire for Fake {
    fn identity(&self, _: IpAddr) -> Option<mdns::FoundHub> {
        let mut answer = self.peer.borrow().clone();
        let remaining = self.stale_after_create.get();
        if answer.auth && remaining > 0 {
            answer.auth = false;
            self.stale_after_create.set(remaining - 1)
        }
        Some(answer)
    }
    fn exchange(
        &self,
        addr: IpAddr,
        method: &'static str,
        path: &str,
        token: Option<&str>,
        body: Option<&str>,
    ) -> Result<(u16, Vec<u8>), Error> {
        assert!(self.peer.borrow().address == addr);
        self.calls
            .borrow_mut()
            .push((method, path.into(), token.is_some()));
        if let Some(e) = self.fail.get() {
            return Err(e);
        }
        let reply = |code, v: Value| Ok((code, serde_json::to_vec(&v).unwrap()));
        let user = self.user.get();
        let role = self.role.get();
        if self.revoked.get() && token.is_some() {
            return reply(401, json!({}));
        }
        let body = || serde_json::from_str::<Value>(body.unwrap()).unwrap();
        match (method, path) {
            ("GET", "/api/auth/me") if self.auth_off.get() => {
                reply(200, json!({"auth_enabled":false}))
            }
            ("GET", "/api/auth/me") if token.is_none() => reply(401, json!({})),
            ("GET", "/api/auth/me") => {
                let mut name = user.to_string();
                if let Some(bearer) = token.and_then(|s| s.strip_prefix("pat_")) {
                    let i = usize::from_str_radix(bearer, 16).unwrap();
                    name = format!("pat:{}", self.labels.borrow()[i - 1].1);
                    name.truncate(31);
                }
                reply(
                    200,
                    json!({"auth_enabled":true,"authenticated":true,"username":name,"role":role,
                     "lifecycle": if self.lifecycle.get() { json!({"version":1,"session_ttl_seconds":86400,"session_sliding":false,"pat_expires":false}) } else { Value::Null }}),
                )
            }
            ("POST", "/api/system-action") => {
                assert!(self.auth_off.get() && token.is_none());
                let input = body();
                assert!(
                    input["action"] == "auth"
                        && input["authEnabled"] == true
                        && input["authUsername"] == user
                        && input["authPassword"] == "fixture-test"
                );
                self.auth_off.set(false);
                self.peer.borrow_mut().auth = true;
                reply(
                    200,
                    json!({"ok":true, "auth_enabled":true, "to_check":{"users":[{"role":"user"}]}}),
                )
            }
            ("POST", "/api/auth/token") => {
                assert!(token.is_none());
                if body()["username"] != user || body()["password"] != "fixture-test" {
                    return reply(401, json!({"error":"discard server text"}));
                }
                reply(
                    200,
                    json!({"access_token":"hht_fixture","username":user,"role":role,"expires_in":86400}),
                )
            }
            ("GET", "/api/system-info") => reply(200, json!({"mem_total_kb":61440})),
            ("GET", "/api/status") => {
                let id = if self.mismatch.get() {
                    "other-unit".to_owned()
                } else {
                    self.peer.borrow().id.clone()
                };
                let mut body = json!({"hub_id":id,"auth_enabled":true,"version":"4.0.2","commit":"fixture",
                                       "role":role,"updating":false});
                if let Some(kb) = self.total.get() {
                    body["mem_total_kb"] = json!(kb);
                }
                reply(200, body)
            }
            ("GET", "/api/activity") => reply(
                200,
                json!({"activity":"-1","state":0,"busy":self.busy.get(),
                                  "queued":null,"sending":false}),
            ),
            ("POST", "/api/auth/tokens") => {
                if self.old.get() {
                    return reply(403, json!({}));
                }
                assert!(token == Some("hht_fixture") && body()["role"] == role);
                if let Some(x) = self.cancel.borrow().as_ref() {
                    x.cancel()
                }
                let mut labels = self.labels.borrow_mut();
                let i = labels.len() + 1;
                let id = format!("tok_{i:08x}");
                let name = body()["name"].as_str().unwrap().to_string();
                labels.push((id.clone(), name.clone(), user.into(), role.into()));
                let assigned = if self.wrong_role.get() { "admin" } else { role };
                reply(
                    201,
                    json!({"id":id,"role":assigned,"name":name,"token":format!("pat_{i:032x}")}),
                )
            }
            ("GET", "/api/auth/tokens") => {
                let list = self
                    .labels
                    .borrow()
                    .iter()
                    .map(|(id, name, u, r)| json!({"id":id,"name":name,"owner":u,"role":r}))
                    .collect::<Vec<_>>();
                reply(200, json!({"tokens":list}))
            }
            ("POST", "/api/auth/logout") => {
                assert!(token == Some("hht_fixture"));
                reply(200, json!({"ok":true}))
            }
            ("DELETE", p) if p.starts_with("/api/auth/tokens?id=tok_") => {
                assert!(token.is_some_and(|s| hex(s, "pat_", 32)));
                if self.ambiguous_logout.get() {
                    return reply(200, json!({}));
                }
                reply(200, json!({"ok":true}))
            }
            _ => panic!("unexpected account route"),
        }
    }
}

#[test]
fn network_identity_must_match_the_installed_unit_before_credentials() {
    use sha2::{Digest, Sha256};
    let hub = Fake::new();
    let target = hub.target();
    let fingerprint: [u8; 32] = Sha256::digest(b"unit-a").into();
    assert!(target.matches_factory_digest(&fingerprint));
    *hub.peer.borrow_mut() = found("unit-b", 1);
    assert!(!hub.target().matches_factory_digest(&fingerprint));
    let manual = Target::from_probe(target.ip(), None, None).unwrap();
    assert!(!manual.matches_factory_digest(&fingerprint));
    assert!(hub.calls.borrow().is_empty());
}

#[test]
fn stable_password_manager_uri_is_bound_to_the_unit_and_never_the_ip() {
    let first = found("unit-a", 1);
    let moved = found("unit-a", 2);
    let replacement = found("unit-b", 1);
    let select = |peer: &mdns::FoundHub| {
        Target::from_probe(peer.address.into(), None, Some(peer.clone())).unwrap()
    };
    let old = select(&first);
    let new = select(&moved);
    let other = select(&replacement);
    assert_eq!(
        old.password_manager_uri().as_deref(),
        Some("http://harmony-ng-unit-a.local:8089")
    );
    assert_eq!(new.password_manager_uri(), old.password_manager_uri());
    assert_ne!(old.password_manager_uri(), other.password_manager_uri());
    assert_ne!(old.origin(), new.origin());
    assert_eq!(old.origin(), other.origin());
    assert!(new.check_hostname("HARMONY-NG-unit-A.LocAL.").is_ok());
    assert!(matches!(
        other.check_hostname("harmony-ng-unit-a.local"),
        Err(Error::Changed)
    ));
    let unknown = Target::from_probe(first.address.into(), None, None).unwrap();
    assert!(unknown.password_manager_uri().is_none());
    assert!(matches!(
        unknown.check_hostname("harmony-ng-unit-a.local"),
        Err(Error::Changed)
    ));
    for id in [
        "",
        "0",
        "UNKNOWN",
        "NULL",
        "undefined",
        "-",
        "A-",
        "a.b",
        "a_b",
        "a/local",
        "a:8089",
        "a@b",
        "x\n",
    ] {
        assert!(unit_hostname(id).is_none());
    }
    assert!(unit_hostname(&"a".repeat(63 - HOST_PREFIX.len())).is_some());
    assert!(unit_hostname(&"a".repeat(64 - HOST_PREFIX.len())).is_none());
}

#[test]
fn password_manager_is_never_a_login_target() {
    assert_eq!(AUTOFILL_URL, "https://harmony-ng.downwithmusk.ca/");
    for input in [
        AUTOFILL_URL,
        AUTOFILL_HOST,
        "HARMONY-NG.DOWNWITHMUSK.CA.",
        "https://www.avivarma.ca/harmony-ng-ios/",
        "example.com/path",
        "192.168.0.1@public.example",
        "198.51.100.3",
        "2001:db8::1",
    ] {
        assert!(matches!(local_address(input), Err(Error::Address)))
    }
    for input in ["10.0.0.3", "192.168.1.5", "fd01::4", "169.254.0.1"] {
        assert!(local_address(input).is_ok())
    }
}

#[test]
fn malformed_revocation_is_never_reported_as_a_success() {
    let hub = Fake::new();
    let v = Memory::default();
    let signed = hub.save(&v);
    hub.ambiguous_logout.set(true);
    assert!(matches!(
        hub.client(&v).sign_out(&signed),
        Err(Error::Unconfirmed)
    ));
    assert!(hub.client(&v).profiles().unwrap().is_empty());
}

#[test]
fn invalid_first_account_data_stops_before_contacting_the_hub() {
    let hub = Fake::new();
    let v = Memory::default();
    let h = hub.target();
    for (name, secret) in [
        ("admin", "short"),
        ("bad:name", "test test"),
        ("bad space", "testtest"),
        ("admin", "\0testtest"),
        ("admin", "testtest\n"),
        ("admin", &"界".repeat(43)),
        (&"a".repeat(64), "testtest"),
    ] {
        assert!(hub
            .client(&v)
            .create_admin(&h, name, secret, secret, Mode::Once, &Attempt::default())
            .is_err());
    }
    assert_eq!(
        check_new_account("bad space", "testtest", "testtest"),
        Err(Error::InvalidUsername)
    );
    assert_eq!(
        check_new_account("user+home@example.com", "testtest", "testtest"),
        Ok(())
    );
    assert_eq!(
        check_new_account(&"a".repeat(63), "testtest", "testtest"),
        Ok(())
    );
    assert!(hub.calls.borrow().is_empty());
}

#[test]
fn admin_uses_a_session_once_and_can_revoke_it() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    let h = hub.target();
    let access = a
        .sign_in(
            &h,
            " admin ",
            "fixture-test",
            Mode::Once,
            &Attempt::default(),
        )
        .unwrap();
    assert!(access.profile().is_none());
    assert_eq!(hub.count("/api/auth/tokens"), 0);
    assert!(a.profiles().unwrap().is_empty());
    a.sign_out(&access).unwrap();
    assert_eq!(hub.count("/api/auth/logout"), 1);
}

#[test]
fn operator_saved_as_operator_reopens_and_signs_out() {
    let hub = Fake::new();
    hub.user.set("guest");
    hub.role.set("user");
    let vault = Memory::default();
    drop(hub.save(&vault));
    assert_eq!(hub.count("/api/auth/logout"), 1);
    let restarted = hub.client(&vault);
    let got = restarted
        .restore(&hub.target(), None, &Attempt::default())
        .unwrap()
        .unwrap();
    assert_eq!(got.username(), "guest");
    assert_eq!(got.role(), "user");
    assert_eq!(
        hub.calls
            .borrow()
            .iter()
            .filter(|(_, p, _)| p == "/api/auth/token")
            .count(),
        1
    );
    restarted.sign_out(&got).unwrap();
    assert_eq!(hub.count("/api/auth/tokens?id="), 1);
    assert!(restarted.profiles().unwrap().is_empty());
}

#[test]
fn wrong_password_and_disabled_auth_never_create_access() {
    let hub = Fake::new();
    let v = Memory::default();
    let a = hub.client(&v);
    let h = hub.target();
    assert!(matches!(
        a.sign_in(&h, "admin", "bad", Mode::Remember, &Attempt::default()),
        Err(Error::Rejected)
    ));
    hub.auth_off.set(true);
    assert!(matches!(
        a.sign_in(
            &h,
            "admin",
            "fixture-test",
            Mode::Remember,
            &Attempt::default()
        ),
        Err(Error::AuthOff)
    ));
    assert_eq!(hub.count("/api/auth/tokens"), 0);
    assert!(a.profiles().unwrap().is_empty());
}

#[test]
fn same_address_replacement_and_cancelled_selection_never_send_credentials() {
    let hub = Fake::new();
    let v = Memory::default();
    let a = hub.client(&v);
    let h = hub.target();
    let access = hub.save(&v);
    let marker = hub.calls.borrow().len();
    *hub.peer.borrow_mut() = found("unit-b", 1);
    assert!(matches!(
        a.restore(&h, None, &Attempt::default()),
        Err(Error::Changed)
    ));
    assert!(a
        .restore(&hub.target(), None, &Attempt::default())
        .unwrap()
        .is_none());
    assert!(matches!(
        a.sign_in(&h, "admin", "fixture-test", Mode::Once, &Attempt::default()),
        Err(Error::Changed)
    ));
    let c = Attempt::default();
    c.cancel();
    assert!(matches!(
        a.sign_in(&hub.target(), "admin", "fixture-test", Mode::Once, &c),
        Err(Error::Cancelled)
    ));
    assert!(!c.current(&Attempt::default()));
    assert!(matches!(a.sign_out(&access), Err(Error::Unconfirmed)));
    assert_eq!(hub.calls.borrow().len(), marker);
}

#[test]
fn companion_startup_only_returns_to_a_single_trusted_hub() {
    let hub = Fake::new();
    let v = Memory::default();
    let mut a = hub.client(&v);
    let first = found("unit-a", 1);
    let other = found("unit-b", 2);
    let choices = [first.clone(), other.clone()];
    assert!(a.startup_hub(&choices).is_none());
    a.app = App::Companion;
    let remember = || {
        a.sign_in(
            &hub.target(),
            hub.user.get(),
            "fixture-test",
            Mode::Remember,
            &Attempt::default(),
        )
        .unwrap()
    };
    let _first = remember();
    assert_eq!(a.startup_hub(&choices), Some(first.address));
    assert!(a.startup_hub(&[]).is_none());
    assert!(a.startup_hub(&[found("unit-a", 3)]).is_none());
    assert!(a.startup_hub(&[found("unit-b", 1)]).is_none());
    assert!(a
        .startup_hub(&[found("unit-a", 1), found("unit-b", 1)])
        .is_none());
    assert!(a
        .startup_hub(&[mdns::FoundHub {
            auth: false,
            ..first
        }])
        .is_none());
    hub.user.set("other");
    let _second = remember();
    assert!(a.startup_hub(&choices).is_none());
}

#[test]
fn named_profiles_stay_separate_and_multiple_accounts_require_selection() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    let h1 = hub.target();
    let a1 = hub.save(&vault);
    *hub.peer.borrow_mut() = found("unit-b", 2);
    let b = hub.save(&vault);
    let restored = a
        .restore(&hub.target(), None, &Attempt::default())
        .unwrap()
        .unwrap();
    assert!(restored.profile() == b.profile() && restored.bearer() != a1.bearer());
    *hub.peer.borrow_mut() = found("unit-a", 1);
    hub.user.set("casey");
    hub.role.set("user");
    let operator = hub.save(&vault);
    let before = hub.calls.borrow().len();
    assert!(a.restore(&h1, None, &Attempt::default()).unwrap().is_none());
    assert!(a
        .restore(&h1, b.profile(), &Attempt::default())
        .unwrap()
        .is_none());
    assert_eq!(hub.calls.borrow().len(), before);
    let selected = a
        .restore(&h1, operator.profile(), &Attempt::default())
        .unwrap()
        .unwrap();
    assert_eq!(selected.username(), "casey");
    a.forget(selected.profile().unwrap()).unwrap();
    assert_eq!(a.for_hub(&h1).unwrap().len(), 1);
    assert_eq!(a.profiles().unwrap().len(), 2);
    assert_eq!(hub.count("/api/auth/tokens?id="), 0);
}

#[test]
fn offline_keeps_saved_login_and_revocation_clears_it() {
    let hub = Fake::new();
    let v = Memory::default();
    hub.save(&v);
    let a = hub.client(&v);
    let h = hub.target();
    hub.fail.set(Some(Error::Unreachable));
    assert!(matches!(
        a.restore(&h, None, &Attempt::default()),
        Err(Error::Unreachable)
    ));
    assert_eq!(a.profiles().unwrap().len(), 1);
    hub.fail.set(None);
    hub.revoked.set(true);
    assert!(matches!(
        a.restore(&h, None, &Attempt::default()),
        Err(Error::Revoked)
    ));
    assert!(a.profiles().unwrap().is_empty());
    assert!(a.restore(&h, None, &Attempt::default()).unwrap().is_none());
}

#[test]
fn old_firmware_storage_denial_and_role_mismatch_do_not_persist_or_escalate() {
    let hub = Fake::new();
    let v = Memory::default();
    let a = hub.client(&v);
    let h = hub.target();
    hub.user.set("guest");
    hub.role.set("user");
    hub.old.set(true);
    let login = || {
        a.sign_in(
            &h,
            "guest",
            "fixture-test",
            Mode::Remember,
            &Attempt::default(),
        )
        .unwrap()
    };
    assert_eq!(login().notice, Some(ONCE_ONLY));
    hub.old.set(false);
    v.fail.set(true);
    assert_eq!(login().notice, Some(STORAGE_ONCE));
    v.fail.set(false);
    hub.wrong_role.set(true);
    let once = login();
    assert_eq!(once.role(), "user");
    assert!(once.profile().is_none());
    assert!(a.profiles().unwrap().is_empty());
    assert_eq!(hub.count("/api/auth/tokens?id="), 2);
}

#[test]
fn no_identity_means_no_auto_reuse_or_persistent_grant() {
    let hub = Fake::new();
    let v = Memory::default();
    let a = hub.client(&v);
    let h = Target::from_probe(hub.target().ip(), None, None).unwrap();
    assert!(!h.identified());
    let s = a
        .sign_in(
            &h,
            "admin",
            "fixture-test",
            Mode::Remember,
            &Attempt::default(),
        )
        .unwrap();
    assert_eq!(s.notice, Some(ONCE_ONLY));
    assert!(a.restore(&h, None, &Attempt::default()).unwrap().is_none());
    assert_eq!(hub.count("/api/auth/tokens"), 0);
}

#[test]
fn stale_reply_and_status_identity_change_cannot_commit() {
    let hub = Fake::new();
    let v = Memory::default();
    let a = hub.client(&v);
    let h = hub.target();
    let attempt = Attempt::default();
    hub.mismatch.set(true);
    assert!(matches!(
        a.sign_in(&h, "admin", "fixture-test", Mode::Remember, &attempt),
        Err(Error::Changed)
    ));
    assert_eq!(hub.count("/api/auth/tokens"), 0);
    hub.mismatch.set(false);
    *hub.cancel.borrow_mut() = Some(attempt.clone());
    assert!(matches!(
        a.sign_in(&h, "admin", "fixture-test", Mode::Remember, &attempt),
        Err(Error::Cancelled)
    ));
    assert_eq!(hub.count("/api/auth/tokens?id="), 1);
    assert!(a.profiles().unwrap().is_empty());
}

#[test]
fn fresh_setup_creates_a_local_admin_once_without_a_saved_selection() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    hub.peer.borrow_mut().auth = false;
    hub.auth_off.set(true);
    hub.stale_after_create.set(1);
    let target = hub.target();
    let attempt = Attempt::default();
    assert!(a
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "other",
            Mode::Once,
            &attempt
        )
        .is_err());
    let cancelled = Attempt::default();
    cancelled.cancel();
    assert!(a
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "fixture-test",
            Mode::Remember,
            &cancelled
        )
        .is_err());
    assert_eq!(hub.count("/api/system-action"), 0);
    let signed = a
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "fixture-test",
            Mode::Once,
            &attempt,
        )
        .unwrap();
    assert_eq!(hub.stale_after_create.get(), 0);
    assert_eq!(signed.username(), "admin");
    assert!(signed.profile().is_none() && a.profiles().unwrap().is_empty());
    assert!(a
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "fixture-test",
            Mode::Once,
            &attempt
        )
        .is_err());
    assert_eq!(hub.count("/api/system-action"), 1);
    assert_eq!(hub.count("/api/auth/tokens"), 0);
}

#[test]
fn owner_can_choose_remember_at_setup_then_return_or_revoke_without_a_password() {
    let hub = Fake::new();
    let vault = Memory::default();
    hub.peer.borrow_mut().auth = false;
    hub.auth_off.set(true);
    let target = hub.target();
    let attempt = Attempt::default();
    let mut control = hub.client(&vault);
    control.app = App::Companion;
    assert!(control
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "fixture-test",
            Mode::Remember,
            &attempt
        )
        .is_err());
    assert_eq!(hub.count("/api/system-action"), 0);
    let initial = hub
        .client(&vault)
        .create_admin(
            &target,
            "admin",
            "fixture-test",
            "fixture-test",
            Mode::Remember,
            &attempt,
        )
        .unwrap();
    assert!(initial.profile().is_some());
    assert!(initial.review_existing);
    drop(initial);
    let resumed = hub
        .client(&vault)
        .restore(&target, None, &Attempt::default())
        .unwrap()
        .unwrap();
    assert_eq!(resumed.username(), "admin");
    assert_eq!(hub.count("/api/system-action"), 1);
    assert_eq!(
        hub.calls
            .borrow()
            .iter()
            .filter(|(_, path, _)| path == "/api/auth/token")
            .count(),
        1
    );
    assert!(control
        .restore(&target, None, &Attempt::default())
        .unwrap()
        .is_none());
    hub.client(&vault).sign_out(&resumed).unwrap();
    assert!(hub.client(&vault).profiles().unwrap().is_empty());
}

/// The real Windows vault crosses a process boundary. Only a unique test
/// namespace and a synthetic server-side display label cross via environment.
/// Both processes use Fake as the entire network transport.
#[cfg(windows)]
#[test]
#[ignore = "explicit opt-in, disposable Windows credential and second process"]
fn windows_setup_relaunches_without_password_and_revokes_its_own_grant() {
    const KEY: &str = "HNG_DISPOSABLE_ACCOUNT_TEST_SCOPE";
    const LABEL: &str = "HNG_DISPOSABLE_ACCOUNT_TEST_LABEL";
    let hub = Fake::new();
    let target = hub.target();
    if let Ok(scope) = std::env::var(KEY) {
        assert!(!scope.is_empty() && scope.bytes().all(|b| b.is_ascii_digit() || b == b'-'));
        let label = std::env::var(LABEL).unwrap();
        hub.labels.borrow_mut().push((
            "tok_00000001".into(),
            label,
            "admin".into(),
            "admin".into(),
        ));
        let vault = SystemVault { test_scope: scope };
        let api = hub.client(&vault);
        let access = api
            .restore(&target, None, &Attempt::default())
            .unwrap()
            .unwrap();
        assert_eq!(access.username(), "admin");
        assert!(hub
            .calls
            .borrow()
            .iter()
            .all(|(_, p, _)| p != "/api/auth/token"));
        assert!(vault.entries(App::Companion).unwrap().is_empty());
        api.sign_out(&access).unwrap();
        assert_eq!(hub.count("/api/auth/tokens?id="), 1);
        return;
    }
    let scope = format!(
        "{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    );
    let vault = SystemVault {
        test_scope: scope.clone(),
    };
    assert!(vault.entries(App::Setup).unwrap().is_empty());
    let profile = hub.save(&vault).profile().unwrap().clone();
    let child = std::process::Command::new(std::env::current_exe().unwrap())
        .args([
            "--ignored",
            "--exact",
            "tests::windows_setup_relaunches_without_password_and_revokes_its_own_grant",
        ])
        .env(KEY, scope)
        .env(LABEL, &profile.label)
        .status();
    let empty = vault.entries(App::Setup);
    vault.delete(App::Setup, &profile).unwrap();
    assert!(child.unwrap().success());
    assert!(empty.unwrap().is_empty());
}

#[test]
fn watch_and_tv_grants_are_selected_by_verified_id_even_if_names_match() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    let own = hub.save(&vault);
    for (i, name, owner, role) in [
        (2, "Harmony-NG · Apple Watch", "admin", "admin"),
        (3, "Harmony-NG · Apple TV", "admin", "admin"),
        (4, "Harmony-NG · Apple TV", "admin", "admin"),
        (5, "Harmony-NG · Apple TV", "other", "admin"),
        (6, "Harmony-NG · Apple Watch", "admin", "user"),
        (7, "Harmony-NG · Apple TV plugin", "admin", "admin"),
        (8, "Harmony-NG app (hidden\u{202e})", "admin", "admin"),
        (9, "Harmony-NG · Apple Watch backup", "admin", "admin"),
    ] {
        hub.labels.borrow_mut().push((
            format!("tok_{i:08x}"),
            name.into(),
            owner.into(),
            role.into(),
        ));
    }
    let list = a.other_devices(&own).unwrap();
    assert_eq!(list.len(), 3);
    assert_eq!(list[0].name, "Harmony-NG · Apple Watch");
    assert_eq!(list[1].name, list[2].name);
    assert_ne!(list[1].reference(), list[2].reference());
    let mut stale = list[2].clone();
    stale.created = Some(1);
    assert_eq!(
        a.revoke_device(&own, &stale, &Attempt::default()),
        Err(Error::Changed)
    );
    hub.labels.borrow_mut().swap(1, 3);
    a.revoke_device(&own, &list[2], &Attempt::default())
        .unwrap();
    assert_eq!(hub.count("/api/auth/tokens?id=tok_00000004"), 1);
    assert_eq!(hub.count("/api/auth/tokens?id="), 1);
    assert_eq!(a.profiles().unwrap().len(), 1);
}

/// The labels depend on the system the test runs on: CI runs it on Linux, macOS and Windows.
#[test]
fn every_app_s_own_token_label_shows_under_other_devices() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    let own = hub.save(&vault);
    let labels = [App::Setup, App::Companion, App::Shell].map(crate::vault::token_label);
    for (i, label) in labels.iter().enumerate() {
        hub.labels.borrow_mut().push((
            format!("tok_{:08x}", i + 2),
            label.clone(),
            "admin".into(),
            "admin".into(),
        ));
    }
    let devices = a.other_devices(&own).unwrap();
    let names: Vec<_> = devices.iter().map(|d| d.name.clone()).collect();
    assert_eq!(names, labels);
}

#[test]
fn revoke_only_a_confirmed_sibling_app_for_the_same_owner_on_this_hub() {
    let hub = Fake::new();
    let vault = Memory::default();
    let a = hub.client(&vault);
    let own = hub.save(&vault);
    for (i, label, owner) in [
        (2, "Harmony-NG app (Phone, 2026-12-11)", "admin"),
        (3, "Home Assistant", "admin"),
        (4, "Harmony-NG Companion (Windows 050505)", "other"),
        (5, "Harmony-NG app (TV)", "admin"),
    ] {
        hub.labels.borrow_mut().push((
            format!("tok_{i:08x}"),
            label.into(),
            owner.into(),
            "admin".into(),
        ));
    }
    let devices = a.other_devices(&own).unwrap();
    assert_eq!(devices.len(), 2);
    let attempt = Attempt::default();
    hub.labels.borrow_mut()[1].1 = "Harmony-NG app (changed)".into();
    assert_eq!(
        a.revoke_device(&own, &devices[0], &attempt),
        Err(Error::Changed)
    );
    let cancelled = Attempt::default();
    cancelled.cancel();
    assert_eq!(
        a.revoke_device(&own, &devices[1], &cancelled),
        Err(Error::Cancelled)
    );
    assert_eq!(hub.count("/api/auth/tokens?id="), 0);
    a.revoke_device(&own, &devices[1], &attempt).unwrap();
    assert_eq!(hub.count("/api/auth/tokens?id=tok_00000005"), 1);
    assert_eq!(a.profiles().unwrap().len(), 1);
}

#[test]
fn setup_ram_uses_checked_status_then_discovery_then_history_then_admin_only() {
    for (total, hint, cached, role, expected, requests) in [
        (Some(30000), Some(64), None, "admin", Some(32), 0),
        (Some(49000), Some(64), None, "admin", None, 0),
        (None, Some(32), Some(64), "admin", Some(32), 0),
        (None, None, Some(32), "admin", Some(32), 0),
        (None, None, None, "user", None, 0),
        (None, None, None, "admin", Some(64), 1),
    ] {
        let hub = Fake::new();
        let vault = Memory::default();
        hub.role.set(role);
        hub.total.set(total);
        let a = hub.client(&vault);
        let mut nearby = [hub.peer.borrow().clone()];
        nearby[0].ram = hint.and_then(|mb| mdns::RamHint::new(mb, 120));
        let mut history = ram::Confirmed::default();
        if let Some(mb) = cached {
            history.record("unit-a", mb)
        }
        let access = a
            .sign_in(
                &hub.target(),
                "admin",
                "fixture-test",
                Mode::Once,
                &Attempt::default(),
            )
            .unwrap();
        for grant in [&access, &access.clone()] {
            a.setup_ram(grant, &nearby, &history).unwrap();
            assert_eq!(history.connected(grant, &nearby), expected);
        }
        history.remember(&access);
        assert_eq!(hub.count("/api/status"), 1);
        assert_eq!(hub.count("/api/system-info"), requests);
        if total.is_none() && hint.is_some() {
            assert_eq!(history.lookup("unit-a", &[]), cached);
        }
    }
    let hub = Fake::new();
    let vault = Memory::default();
    hub.total.set(Some(60000));
    let remembered = hub.save(&vault);
    let prior = hub.count("/api/status");
    let history = ram::Confirmed::default();
    hub.client(&vault)
        .setup_ram(&remembered, &[], &history)
        .unwrap();
    assert_eq!(history.connected(&remembered, &[]), Some(64));
    assert_eq!(hub.count("/api/status"), prior);
}

#[test]
fn release_guard_only_reads_the_matching_remembered_admin_and_idle_state() {
    let hub = Fake::new();
    let vault = Memory::default();
    let accounts = hub.client(&vault);
    let target = hub.target();
    let check = || accounts.verify_setup_update(&target, "4.0.2", None);
    assert!(check().is_err());
    hub.save(&vault);
    hub.calls.borrow_mut().clear();
    assert_eq!(check(), Ok(()));
    assert!(accounts
        .verify_setup_update(&target, "4.0.3", None)
        .is_err());
    let policy = |build| accounts.verify_setup_update(&target, "4.0.2", Some(build));
    assert!(policy("fixture").is_err());
    hub.lifecycle.set(true);
    assert!(policy("other").is_err());
    assert_eq!(policy("fixture"), Ok(()));
    hub.busy.set(true);
    assert!(check().is_err());
    hub.busy.set(false);
    hub.mismatch.set(true);
    assert!(check().is_err());
    hub.mismatch.set(false);
    hub.revoked.set(true);
    assert!(check().is_err());
    assert_eq!(vault.items.borrow().len(), 1);
    assert!(hub.calls.borrow().iter().all(|c| c.0 == "GET"));
}

#[test]
fn release_guard_refuses_operator() {
    let hub = Fake::new();
    hub.role.set("user");
    let vault = Memory::default();
    hub.save(&vault);
    hub.calls.borrow_mut().clear();
    assert!(hub
        .client(&vault)
        .verify_setup_update(&hub.target(), "4.0.2", None)
        .is_err());
    assert!(hub.calls.borrow().is_empty());
}

#[test]
fn email_username_setup_and_macos_vision_pro_grants_and_legacy_limit() {
    let hub = Fake::new();
    hub.auth_off.set(true);
    hub.peer.borrow_mut().auth = false;
    hub.user.set("user+home@example.com");
    let vault = Memory::default();
    let setup = Accounts {
        wire: &hub,
        vault: &vault,
        app: App::Setup,
    };
    let h = hub.target();
    let access = setup
        .create_admin(
            &h,
            "user+home@example.com",
            "fixture-test",
            "fixture-test",
            Mode::Remember,
            &Attempt::default(),
        )
        .unwrap();
    assert_eq!(access.user, "user+home@example.com");
    hub.labels.borrow_mut().push((
        "tok_deadbee1".into(),
        "Harmony-NG Setup (macOS abcdef)".into(),
        "user+home@example.com".into(),
        "admin".into(),
    ));
    hub.labels.borrow_mut().push((
        "tok_deadbee2".into(),
        "Harmony-NG · Vision Pro".into(),
        "user+home@example.com".into(),
        "admin".into(),
    ));
    let others = setup.other_devices(&access).unwrap();
    let names: Vec<_> = others.iter().map(|g| g.name.as_str()).collect();
    assert!(names.contains(&"Harmony-NG Setup (macOS abcdef)"));
    assert!(names.contains(&"Harmony-NG · Vision Pro"));

    struct LegacyHub;
    impl Wire for LegacyHub {
        fn identity(&self, addr: IpAddr) -> Option<mdns::FoundHub> {
            Some(mdns::FoundHub {
                id: "unit-legacy".into(),
                name: "Old".into(),
                address: match addr {
                    IpAddr::V4(v4) => v4,
                    IpAddr::V6(_) => return None,
                },
                version: None,
                ram: None,
                auth: false,
            })
        }
        fn exchange(
            &self,
            _: IpAddr,
            method: &'static str,
            path: &str,
            _: Option<&str>,
            _: Option<&str>,
        ) -> Result<(u16, Vec<u8>), Error> {
            match (method, path) {
                ("GET", "/api/auth/me") => Ok((200, br#"{"auth_enabled":false}"#.to_vec())),
                ("POST", "/api/system-action") => Ok((
                    400,
                    br#"{"ok":false,"error":"Username must be shorter than 32 bytes"}"#.to_vec(),
                )),
                _ => unreachable!("{method} {path}"),
            }
        }
    }
    let old = LegacyHub;
    let old_setup = Accounts {
        wire: &old,
        vault: &vault,
        app: App::Setup,
    };
    let old_target = Target::from_probe(
        [192, 168, 11, 9].into(),
        None,
        old.identity([192, 168, 11, 9].into()),
    )
    .unwrap();
    let err = match old_setup.create_admin(
        &old_target,
        "very.long.email.address@example.com",
        "fixture-test",
        "fixture-test",
        Mode::Once,
        &Attempt::default(),
    ) {
        Err(e) => e,
        Ok(_) => panic!("expected LegacyUsernameLimit"),
    };
    assert_eq!(err, Error::LegacyUsernameLimit);
}

/// The apps save a login under this key: another value would lose the saved ones.
#[cfg(any(target_os = "linux", target_os = "macos", target_os = "android"))]
#[test]
fn the_storage_key_of_a_saved_login_does_not_change() {
    let profile = Profile {
        unit: "unit-a".into(),
        address: "192.168.1.2".parse().unwrap(),
        name: "Living room".into(),
        username: "admin".into(),
        role: "admin".into(),
        id: "tok_00000001".into(),
        label: "Laptop".into(),
    };
    assert_eq!(
        profile.storage_key().unwrap(),
        "520527499eff5b7aa4ae7fe44305668949a4a49bd632e331c841e792341591c4"
    );
}
