use crate::{
    api::{self, Api, Context, Lan, Operation, Timing},
    error::{Code, Reply, ToolError},
    identity::{self, Finder, Identity, Seen},
    policy::Config,
    server::{Harmony, Shared},
};
use serde_json::{json, Value};
use std::{
    cell::RefCell,
    io::{BufRead, BufReader, Read, Write},
    net::{Ipv4Addr, SocketAddrV4, TcpListener},
    sync::{
        atomic::{AtomicUsize, Ordering},
        Arc, Mutex,
    },
    time::Duration,
};

const UNIT: &str = "20140101120000-000001";

fn config_json(token_env: Option<&str>) -> Value {
    let mut lab =
        json!({"address":"192.168.1.5","unit_id":UNIT,"activities":["12"],"power_off":true});
    if let Some(t) = token_env {
        lab["token_env"] = json!(t);
    }
    json!({"hubs":{"lab":lab,
        "other":{"address":"192.168.1.6","unit_id":"20140101120000-000002"}}})
}

fn config(enabled: bool) -> Config {
    Config::parse(&serde_json::to_vec(&config_json(None)).unwrap(), enabled).unwrap()
}

fn fast() -> Timing {
    Timing {
        connect: Duration::from_millis(300),
        request: Duration::from_millis(600),
        read_retries: vec![Duration::from_millis(10), Duration::from_millis(10)],
    }
}

struct Static(Vec<Seen>, AtomicUsize);
impl Finder for Static {
    fn find(&self) -> Result<Vec<Seen>, ToolError> {
        self.1.fetch_add(1, Ordering::SeqCst);
        Ok(self.0.clone())
    }
}
fn seen(unit: &str, addr: [u8; 4]) -> Seen {
    Seen {
        unit_id: Some(unit.into()),
        addresses: vec![Ipv4Addr::from(addr)],
        auth: Some(true),
        firmware: Some("4.0.8".into()),
    }
}

fn context(port: u16, finder: Vec<Seen>) -> Context {
    Context {
        port,
        timing: fast(),
        identity: Identity::new(Duration::from_secs(60)),
        finder: Box::new(Static(finder, AtomicUsize::new(0))),
    }
}

// ---------------------------------------------------------------- policy

#[test]
fn controls_require_both_policy_and_startup_flag() {
    for enabled in [false, true] {
        let service = Harmony::new(Shared::new(config(enabled), context(1, vec![])));
        assert_eq!(service.has_route("harmony_start_activity"), enabled);
        assert_eq!(service.has_route("harmony_power_off"), enabled);
        assert!(service.has_route("harmony_status"));
    }
    let cfg = config(true);
    let ctx = context(1, vec![]);
    let other = cfg.hub("other").unwrap();
    assert_eq!(
        api::run(&ctx, other, Operation::PowerOff).unwrap_err().code,
        Code::NotApproved
    );
    assert_eq!(
        api::run(&ctx, other, Operation::Start("12"))
            .unwrap_err()
            .code,
        Code::NotApproved
    );
    let lab = cfg.hub("lab").unwrap();
    assert_eq!(
        api::run(&ctx, lab, Operation::Start("13"))
            .unwrap_err()
            .code,
        Code::NotApproved
    );
    assert!(cfg.hub("https://example.com").is_none());
}

#[test]
fn policy_rejects_unapproved_targets_and_unknown_fields() {
    for address in [
        "127.0.0.1",
        "0.0.0.0",
        "169.254.169.254",
        "8.8.8.8",
        "192.168.1.5",
        "bad.test",
    ] {
        let cfg = json!({"blocked_addresses":["192.168.1.5"],"hubs":{"lab":{
            "address":address, "unit_id":UNIT}}});
        assert!(
            Config::parse(cfg.to_string().as_bytes(), true).is_err(),
            "{address}"
        );
    }
    for unit in ["", "unknown", "a b", "x/../y", &"1".repeat(65)] {
        let cfg = json!({"hubs":{"lab":{"address":"10.0.0.2","unit_id":unit}}});
        assert!(
            Config::parse(cfg.to_string().as_bytes(), true).is_err(),
            "{unit:?}"
        );
    }
    for env in [
        "PATH",
        "HNG_MCP_TOKEN_",
        "HNG_MCP_TOKEN_lower",
        "AWS_SECRET_ACCESS_KEY",
    ] {
        let cfg = json!({"hubs":{"lab":{"address":"10.0.0.2","unit_id":UNIT,"token_env":env}}});
        assert!(
            Config::parse(cfg.to_string().as_bytes(), true).is_err(),
            "{env}"
        );
    }
    let dup = json!({"hubs":{"a":{"address":"10.0.0.2","unit_id":UNIT},"b":{"address":"10.0.0.3","unit_id":UNIT.to_uppercase()}}});
    assert!(Config::parse(dup.to_string().as_bytes(), true).is_err());
    let alias = json!({"hubs":{"../x":{"address":"10.0.0.2","unit_id":UNIT}}});
    assert!(Config::parse(alias.to_string().as_bytes(), true).is_err());
    let act = json!({"hubs":{"a":{"address":"10.0.0.2","unit_id":UNIT,"activities":["1; rm"]}}});
    assert!(Config::parse(act.to_string().as_bytes(), true).is_err());
    assert!(Config::parse(br#"{"allow_all":true}"#, true).is_err());
    assert!(Config::parse(
        br#"{"hubs":{"a":{"address":"10.0.0.2","unit_id":"x","fingerprint":"y"}}}"#,
        true
    )
    .is_err());
}

#[test]
fn config_errors_do_not_echo_values() {
    let err = Config::parse(
        br#"{"hubs":{"a":{"address":"10.0.0.2","unit_id":"SECRETVALUE","token_env":"SECRET"}}}"#,
        true,
    )
    .unwrap_err()
    .to_string();
    assert!(!err.contains("SECRET"), "{err}");
}

// ------------------------------------------------------- projection (fake API)

struct Fake {
    id: &'static str,
    activity: Value,
    status: Value,
    calls: RefCell<Vec<(&'static str, Value)>>,
    post: Reply,
}
impl Fake {
    fn new() -> Self {
        Self {
            id: UNIT,
            activity: json!({"activity":"3","busy":false,"sending":false,"queued":null,"state":2}),
            status: json!({"updating":false,"busy":false}),
            calls: Default::default(),
            post: Ok(json!({"success":true,"state":"starting"})),
        }
    }
}
impl Api for Fake {
    fn get(&self, path: &'static str) -> Reply {
        Ok(match path {
            "/api/status" => {
                let mut s = json!({"hub_id":self.id,"user":"SECRET","ip":"SECRET","version":"4.0.8",
                    "hub_name":"Theatre\u{1b}[31m","mqtt":{"connected":true,"broker":"SECRET"},
                    "capabilities":["events","mdns"],"api_version":2});
                for (k, v) in self.status.as_object().unwrap() {
                    s[k] = v.clone();
                }
                s
            }
            "/api/activity" => self.activity.clone(),
            "/api/activities" => {
                json!({"activities":[{"id":"12","name":"Movies","startSequence":["SECRET"]},{"id":13,"name":"Music"}],"currentId":"3","state":2})
            }
            "/api/inventory" => {
                json!({"devices":[{"id":"8","name":"TV","commands":[{"keyCode":"SECRET","raw":"SECRET"}],
                "httpPassword":"SECRET","bdaddr":"SECRET","netHost":"SECRET","inputs":[{"name":"HDMI 1","command":"SECRET"}]}]})
            }
            "/api/plugins" => {
                json!({"plugins":[{"id":"apple-tv","name":"Apple TV","version":"0.2.0","manifest":{"x":"SECRET"},"pid":4242}],
                "storage":{"free_bytes":100}})
            }
            "/api/rf/status" => {
                json!({"running":true,"rf_address":"SECRET","slots":[{"slot":1,"model_name":"Harmony Elite","active":true,
                "address":"SECRET","remote_id":"SECRET","battery":{"percent":62,"charging":false}},
                {"slot":2,"model":"unknown","model_name":"unknown","active":false,"battery":{"percent":0}}]})
            }
            "/api/bt-status" => {
                json!({"running":true,"connected":true,"hosts":[{"addr":"SECRET","name":"SECRET"}],"target":"SECRET"})
            }
            other => panic!("unexpected endpoint {other}"),
        })
    }
    fn post(&self, path: &'static str, body: Value) -> Reply {
        self.calls.borrow_mut().push((path, body));
        self.post.clone()
    }
}

#[test]
fn projection_does_not_return_private_fields_or_change_a_hub() {
    let cfg = config(false);
    let hub = cfg.hub("lab").unwrap();
    let fake = Fake::new();
    for op in [
        Operation::Status,
        Operation::Activities,
        Operation::Devices,
        Operation::Plugins,
        Operation::Remotes,
    ] {
        let data = api::execute(hub, &fake, op).unwrap().to_string();
        assert!(
            !data.contains("SECRET") && !data.contains(UNIT) && !data.contains('\u{1b}'),
            "{data}"
        );
    }
    let acts = api::execute(hub, &fake, Operation::Activities).unwrap();
    assert_eq!(
        acts["activities"][1]["id"], "13",
        "numeric ids are read too"
    );
    let remotes = api::execute(hub, &fake, Operation::Remotes).unwrap();
    assert_eq!(
        remotes["remotes"].as_array().unwrap().len(),
        1,
        "empty slots are left out"
    );
    assert!(api::execute(hub, &fake, Operation::PowerOff).is_err());
    assert!(api::execute(hub, &fake, Operation::Start("12")).is_err());
    assert!(fake.calls.borrow().is_empty());
}

#[test]
fn commands_recheck_identity_state_and_activity_before_posting() {
    let cfg = config(true);
    let hub = cfg.hub("lab").unwrap();
    let mut fake = Fake::new();
    fake.id = "20140101120000-000009";
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff)
            .unwrap_err()
            .code,
        Code::IdentityMismatch
    );
    fake.id = UNIT;
    for activity in [
        json!({"activity":"3","busy":true,"sending":false,"queued":null}),
        json!({"activity":"3","busy":false,"sending":true,"queued":null}),
        json!({"activity":"3","busy":false,"sending":false,"queued":"12"}),
        json!({"busy":false,"sending":false,"queued":null}),
    ] {
        fake.activity = activity;
        assert_eq!(
            api::execute(hub, &fake, Operation::Start("12"))
                .unwrap_err()
                .code,
            Code::Busy
        );
    }
    fake.activity = Fake::new().activity;
    fake.status = json!({"updating":true,"busy":false});
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff)
            .unwrap_err()
            .code,
        Code::Busy
    );
    fake.status = json!({"busy":false});
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff)
            .unwrap_err()
            .code,
        Code::Busy,
        "missing state is not idle"
    );
    fake.status = Fake::new().status;
    assert_eq!(
        api::execute(hub, &fake, Operation::Start("13"))
            .unwrap_err()
            .code,
        Code::NotApproved
    );
    assert!(fake.calls.borrow().is_empty());
    api::execute(hub, &fake, Operation::Start("12")).unwrap();
    api::execute(hub, &fake, Operation::PowerOff).unwrap();
    assert_eq!(
        *fake.calls.borrow(),
        vec![
            ("/api/activity", json!({"activity":"12"})),
            ("/api/poweroff", json!({}))
        ]
    );
    fake.post = Ok(json!({"ok":false}));
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff)
            .unwrap_err()
            .code,
        Code::Uncertain
    );
}

#[test]
fn commands_are_skipped_when_already_in_that_state() {
    let cfg = config(true);
    let hub = cfg.hub("lab").unwrap();
    let mut fake = Fake::new();
    fake.activity = json!({"activity":"12","busy":false,"sending":false,"queued":null});
    assert_eq!(
        api::execute(hub, &fake, Operation::Start("12")).unwrap()["already_active"],
        true
    );
    fake.activity = json!({"activity":"-1","busy":false,"sending":false,"queued":null});
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff).unwrap()["already_off"],
        true
    );
    assert!(fake.calls.borrow().is_empty());
}

// ------------------------------------------------------ real HTTP, fake Hub

type Handler = dyn Fn(usize, &str) -> Option<String> + Send + Sync;

/// A one-thread HTTP server on 127.0.0.1. The handler gets the connection
/// number and the request (head and body); `None` drops the connection
/// without an answer.
struct FakeHub {
    port: u16,
    seen: Arc<Mutex<Vec<String>>>,
}

fn http(status: u16, body: &Value) -> Option<String> {
    let b = body.to_string();
    Some(format!(
        "HTTP/1.1 {status} X\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{b}",
        b.len()
    ))
}

impl FakeHub {
    fn start(handler: Box<Handler>) -> Self {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let seen = Arc::new(Mutex::new(Vec::new()));
        let log = seen.clone();
        std::thread::spawn(move || {
            for (n, stream) in listener.incoming().enumerate() {
                let Ok(mut stream) = stream else { continue };
                let mut reader = BufReader::new(stream.try_clone().unwrap());
                let mut head = String::new();
                let mut len = 0;
                loop {
                    let mut line = String::new();
                    if reader.read_line(&mut line).unwrap_or(0) == 0 {
                        break;
                    }
                    if let Some(v) = line.to_ascii_lowercase().strip_prefix("content-length:") {
                        len = v.trim().parse().unwrap_or(0);
                    }
                    head.push_str(&line);
                    if line == "\r\n" {
                        break;
                    }
                }
                let mut body = vec![0; len];
                let _ = reader.read_exact(&mut body);
                head.push_str(&String::from_utf8_lossy(&body));
                log.lock().unwrap().push(head.clone());
                if let Some(answer) = handler(n, &head) {
                    let _ = stream.write_all(answer.as_bytes());
                }
            }
        });
        Self { port, seen }
    }
    fn requests(&self) -> Vec<String> {
        self.seen.lock().unwrap().clone()
    }
    fn lan(&self, token: Option<&str>) -> Lan {
        Lan::new(
            SocketAddrV4::new(Ipv4Addr::LOCALHOST, self.port),
            token.map(Into::into),
            &fast(),
        )
    }
}

#[test]
fn reads_are_retried_after_a_dropped_connection() {
    let hub = FakeHub::start(Box::new(|n, _| {
        if n < 2 {
            None
        } else {
            http(200, &json!({"ok":true}))
        }
    }));
    assert_eq!(hub.lan(None).get("/api/status").unwrap()["ok"], true);
    assert_eq!(hub.requests().len(), 3);
}

#[test]
fn reads_give_up_with_a_clear_code() {
    let hub = FakeHub::start(Box::new(|_, _| None));
    let err = hub.lan(None).get("/api/status").unwrap_err();
    assert!(
        matches!(
            err.code,
            Code::Unreachable | Code::Timeout | Code::InvalidResponse
        ),
        "{err}"
    );
    assert_eq!(hub.requests().len(), 3, "one try and two retries");

    // Nothing listens on a port just freed.
    let port = TcpListener::bind("127.0.0.1:0")
        .unwrap()
        .local_addr()
        .unwrap()
        .port();
    let lan = Lan::new(SocketAddrV4::new(Ipv4Addr::LOCALHOST, port), None, &fast());
    let err = lan.get("/api/status").unwrap_err();
    // Windows retries a refused connection for about a second, past the
    // test's connect timeout.
    assert!(
        matches!(err.code, Code::Unreachable | Code::Timeout),
        "{err}"
    );
    assert!(err.code.retryable());
}

#[test]
fn a_silent_hub_times_out() {
    let hub = FakeHub::start(Box::new(|_, _| {
        std::thread::sleep(Duration::from_millis(1500));
        None
    }));
    let start = std::time::Instant::now();
    let mut timing = fast();
    timing.read_retries.clear();
    let lan = Lan::new(
        SocketAddrV4::new(Ipv4Addr::LOCALHOST, hub.port),
        None,
        &timing,
    );
    assert_eq!(lan.get("/api/status").unwrap_err().code, Code::Timeout);
    assert!(start.elapsed() < Duration::from_millis(1400));
}

#[test]
fn an_unreported_battery_is_null() {
    let cfg = config(false);
    let hub = cfg.hub("lab").unwrap();
    struct Rf(Value);
    impl Api for Rf {
        fn get(&self, path: &'static str) -> Reply {
            Ok(match path {
                "/api/rf/status" => {
                    json!({"running":true,"slots":[{"slot":1,"model_name":"Harmony Elite",
                    "active":true,"battery":self.0}]})
                }
                "/api/status" => Fake::new().get(path)?,
                _ => json!({}),
            })
        }
        fn post(&self, _: &'static str, _: Value) -> Reply {
            unreachable!()
        }
    }
    let remote = |battery: Value| {
        api::execute(hub, &Rf(battery), Operation::Remotes).unwrap()["remotes"][0].clone()
    };
    let none = remote(
        json!({"percent":0,"charging":false,"voltage_mv":0,"reported_at":null,"restored":false}),
    );
    assert!(
        none["battery_percent"].is_null() && none["charging"].is_null(),
        "{none}"
    );
    // A real report while the Hub's clock is not set, and a battery that is really empty.
    let no_clock =
        remote(json!({"percent":87,"charging":true,"voltage_mv":3980,"reported_at":null}));
    assert_eq!(no_clock["battery_percent"], 87);
    assert_eq!(no_clock["charging"], true);
    let empty =
        remote(json!({"percent":0,"charging":false,"voltage_mv":3300,"reported_at":1762387200}));
    assert_eq!(empty["battery_percent"], 0);
}

#[test]
fn a_hub_error_is_final_for_a_command_only() {
    let hub = FakeHub::start(Box::new(|_, _| http(500, &json!({}))));
    let command = hub.lan(None).post("/api/activity", json!({})).unwrap_err();
    assert_eq!(command.code, Code::HubError);
    assert_eq!(command.to_json()["error"]["retryable"], false);
    assert_eq!(hub.requests().len(), 1);
    let read = hub.lan(None).get("/api/status").unwrap_err();
    assert_eq!(read.to_json()["error"]["retryable"], true);
}

#[test]
fn commands_are_never_retried() {
    let hub = FakeHub::start(Box::new(|_, _| None));
    let err = hub.lan(None).post("/api/poweroff", json!({})).unwrap_err();
    assert_eq!(err.code, Code::Uncertain);
    assert!(!err.code.retryable());
    assert_eq!(hub.requests().len(), 1);
}

#[test]
fn hub_statuses_map_to_codes() {
    let hub = FakeHub::start(Box::new(|_, req| {
        let path = req.split(' ').nth(1).unwrap_or("");
        match path {
            "/401" => http(401, &json!({"error":"SECRET"})),
            "/403" => http(403, &json!({"error":"SECRET"})),
            "/404" => http(404, &json!({})),
            "/409" => http(409, &json!({})),
            "/500" => http(500, &json!({"error":"SECRET"})),
            "/302" => Some(
                "HTTP/1.1 302 Found\r\nLocation: http://example.com/\r\nContent-Length: 0\r\n\r\n"
                    .into(),
            ),
            "/junk" => Some("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc".into()),
            _ => http(200, &json!({})),
        }
    }));
    let lan = hub.lan(None);
    let code = |p: &'static str| lan.get(p).unwrap_err();
    assert_eq!(code("/401").code, Code::AuthRequired);
    assert!(code("/401").message.contains("token_env"));
    assert!(hub
        .lan(Some("pat_abcdefgh"))
        .get("/401")
        .unwrap_err()
        .message
        .contains("refused the configured token"));
    assert_eq!(code("/403").code, Code::Forbidden);
    assert_eq!(code("/404").code, Code::NotFound);
    assert_eq!(code("/409").code, Code::Busy);
    assert_eq!(
        code("/302").code,
        Code::HubError,
        "redirects are not followed"
    );
    assert_eq!(code("/junk").code, Code::InvalidResponse);
    let e500 = code("/500");
    assert_eq!(e500.code, Code::HubError);
    assert!(!e500.to_json().to_string().contains("SECRET"));
    assert!(!hub.requests().iter().any(|r| r.contains("example.com")));
}

#[test]
fn token_goes_only_in_the_authorization_header() {
    let hub = FakeHub::start(Box::new(|_, _| http(200, &json!({"ok":true}))));
    hub.lan(Some("pat_secret_token"))
        .get("/api/status")
        .unwrap();
    hub.lan(None).get("/api/status").unwrap();
    let r = hub.requests();
    assert!(
        r[0].contains("Authorization: Bearer pat_secret_token\r\n")
            || r[0].contains("authorization: Bearer pat_secret_token\r\n")
    );
    assert_eq!(r[0].matches("pat_secret_token").count(), 1);
    assert!(!r[1].to_ascii_lowercase().contains("authorization"));
}

// ---------------------------------------------------------------- identity

#[test]
fn mdns_must_show_the_configured_unit_at_the_address() {
    let cfg = config(false);
    let hub = cfg.hub("lab").unwrap();
    assert!(identity::check(hub, &[seen(UNIT, [192, 168, 1, 5])]).is_ok());
    assert_eq!(
        identity::check(hub, &[]).unwrap_err().code,
        Code::IdentityUnconfirmed
    );
    assert_eq!(
        identity::check(hub, &[seen(UNIT, [192, 168, 1, 9])])
            .unwrap_err()
            .code,
        Code::IdentityUnconfirmed
    );
    let both = [
        seen(UNIT, [192, 168, 1, 5]),
        seen("20140101120000-000009", [192, 168, 1, 5]),
    ];
    assert_eq!(
        identity::check(hub, &both).unwrap_err().code,
        Code::IdentityMismatch
    );
}

#[test]
fn confirmation_is_cached_and_forgotten() {
    let cfg = config(false);
    let hub = cfg.hub("lab").unwrap();
    let finder = Static(vec![seen(UNIT, [192, 168, 1, 5])], AtomicUsize::new(0));
    let id = Identity::new(Duration::from_secs(60));
    id.confirm(hub, &finder).unwrap();
    id.confirm(hub, &finder).unwrap();
    assert_eq!(finder.1.load(Ordering::SeqCst), 1);
    id.forget(hub);
    id.confirm(hub, &finder).unwrap();
    assert_eq!(finder.1.load(Ordering::SeqCst), 2);
}

fn token_config(var: &str, port_hub: Option<&FakeHub>) -> (Config, Context) {
    let mut v = config_json(Some(var));
    v["hubs"]["lab"]["address"] = json!("10.255.0.5");
    let cfg = Config::parse(v.to_string().as_bytes(), true).unwrap();
    let ctx = context(port_hub.map_or(1, |h| h.port), vec![]);
    (cfg, ctx)
}

#[test]
fn no_token_is_sent_without_confirmation() {
    let hub = FakeHub::start(Box::new(|_, _| http(200, &json!({}))));
    let (cfg, ctx) = token_config("HNG_MCP_TOKEN_TEST_MISSING", Some(&hub));
    let lab = cfg.hub("lab").unwrap();
    assert_eq!(
        api::run(&ctx, lab, Operation::Status).unwrap_err().code,
        Code::TokenMissing
    );
    std::env::set_var("HNG_MCP_TOKEN_TEST_SET", "pat_0123456789");
    let (cfg, ctx) = token_config("HNG_MCP_TOKEN_TEST_SET", Some(&hub));
    let lab = cfg.hub("lab").unwrap();
    assert_eq!(
        api::run(&ctx, lab, Operation::Status).unwrap_err().code,
        Code::IdentityUnconfirmed
    );
    std::env::set_var("HNG_MCP_TOKEN_TEST_BAD", "has space");
    let (cfg, ctx) = token_config("HNG_MCP_TOKEN_TEST_BAD", Some(&hub));
    assert_eq!(
        api::run(&ctx, cfg.hub("lab").unwrap(), Operation::Status)
            .unwrap_err()
            .code,
        Code::TokenMissing
    );
    assert!(hub.requests().is_empty());
}

#[test]
fn a_moved_hub_is_reported_not_followed() {
    // The configured address is unreachable (nothing listens on port 1 of a
    // documentation address); mDNS shows the same unit elsewhere.
    let cfg = config(false);
    let mut ctx = context(1, vec![seen(UNIT, [192, 168, 1, 77])]);
    ctx.timing.read_retries.clear();
    ctx.timing.connect = Duration::from_millis(200);
    let lab = cfg.hub("lab").unwrap();
    let err = api::run(&ctx, lab, Operation::Status).unwrap_err();
    assert!(
        matches!(err.code, Code::Unreachable | Code::Timeout),
        "{err}"
    );
    assert_eq!(
        err.to_json()["error"]["detail"]["advertised_addresses"],
        json!(["192.168.1.77"])
    );
}

#[test]
fn errors_are_structured() {
    let e = ToolError::new(Code::Busy, "x").to_json();
    assert_eq!(e["error"]["code"], "busy");
    assert_eq!(e["error"]["retryable"], true);
    assert_eq!(
        ToolError::new(Code::Uncertain, "x").to_json()["error"]["retryable"],
        false
    );
}
