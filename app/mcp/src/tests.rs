use crate::{
    api::{self, Api, Context, Lan, Operation, Timing},
    audit::{now_epoch_s, AuditEntry, AuditLog},
    error::{Code, Reply, ToolError},
    identity::{self, Finder, Identity, Seen},
    policy::Config,
    prompts, resources,
    server::{CommandsBatchParams, Harmony, Shared, TestSequenceParams},
};
use rmcp::{model::GetPromptRequestParams, schemars};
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
    Config::parse(
        &serde_json::to_vec(&config_json(None)).unwrap(),
        enabled,
        false,
    )
    .unwrap()
}

fn daily_config(controls: bool, admin: bool) -> Config {
    let j = json!({"hubs":{"lab":{
        "address":"192.168.1.5",
        "unit_id":UNIT,
        "daily_controls":true,
        "admin":true
    }}});
    Config::parse(&serde_json::to_vec(&j).unwrap(), controls, admin).unwrap()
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
        firmware: Some("4.1.2".into()),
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
        assert!(!service.has_route("harmony_send_command"));
        assert!(!service.has_route("harmony_save_activity"));
        assert!(service.has_route("harmony_status"));
        assert!(service.has_route("harmony_health"));
        assert!(service.has_route("harmony_logs"));
    }
    let cfg = config(true);
    let ctx = context(1, vec![]);
    let other = cfg.hub("other").unwrap();
    assert_eq!(
        api::run(&ctx, other, Operation::PowerOff { dry_run: false })
            .unwrap_err()
            .code,
        Code::NotApproved
    );
    assert_eq!(
        api::run(
            &ctx,
            other,
            Operation::Start {
                activity_id: Some("12".into()),
                activity_name: None,
                dry_run: false,
            }
        )
        .unwrap_err()
        .code,
        Code::NotApproved
    );
    let lab = cfg.hub("lab").unwrap();
    assert_eq!(
        api::run(
            &ctx,
            lab,
            Operation::Start {
                activity_id: Some("13".into()),
                activity_name: None,
                dry_run: false,
            }
        )
        .unwrap_err()
        .code,
        Code::NotApproved
    );
    assert!(cfg.hub("https://example.com").is_none());
}

#[test]
fn daily_and_admin_tiers_and_allowed_devices() {
    let ro = daily_config(false, false);
    let ro_svc = Harmony::new(Shared::new(ro, context(1, vec![])));
    assert!(!ro_svc.has_route("harmony_send_command"));
    assert!(!ro_svc.has_route("harmony_save_activity"));

    let daily = daily_config(true, false);
    let daily_svc = Harmony::new(Shared::new(daily, context(1, vec![])));
    assert!(daily_svc.has_route("harmony_send_command"));
    assert!(daily_svc.has_route("harmony_activity_key"));
    assert!(daily_svc.has_route("harmony_sleep_timer_set"));
    assert!(daily_svc.has_route("harmony_set_led"));
    assert!(!daily_svc.has_route("harmony_save_activity"));

    let admin = daily_config(true, true);
    let admin_svc = Harmony::new(Shared::new(admin, context(1, vec![])));
    assert!(admin_svc.has_route("harmony_save_activity"));
    assert!(admin_svc.has_route("harmony_save_device"));
    assert!(admin_svc.has_route("harmony_plugin_action"));
    assert!(admin_svc.has_route("harmony_update_check"));

    let restricted = json!({"hubs":{"lab":{
        "address":"192.168.1.5",
        "unit_id":UNIT,
        "activities":["*"],
        "commands":true,
        "device_power":true,
        "allowed_devices":["8"]
    }}});
    let rcfg = Config::parse(&serde_json::to_vec(&restricted).unwrap(), true, false).unwrap();
    let rhub = rcfg.hub("lab").unwrap();
    assert!(rhub.can_start_activity("99"));
    assert!(rhub.can_send_command("8"));
    assert!(!rhub.can_send_command("9"));
    assert!(rhub.can_device_power("8"));
    assert!(!rhub.can_device_power("9"));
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
            Config::parse(cfg.to_string().as_bytes(), true, false).is_err(),
            "{address}"
        );
    }
    for unit in ["", "unknown", "a b", "x/../y", &"1".repeat(65)] {
        let cfg = json!({"hubs":{"lab":{"address":"10.0.0.2","unit_id":unit}}});
        assert!(
            Config::parse(cfg.to_string().as_bytes(), true, false).is_err(),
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
            Config::parse(cfg.to_string().as_bytes(), true, false).is_err(),
            "{env}"
        );
    }
    let dup = json!({"hubs":{"a":{"address":"10.0.0.2","unit_id":UNIT},"b":{"address":"10.0.0.3","unit_id":UNIT.to_uppercase()}}});
    assert!(Config::parse(dup.to_string().as_bytes(), true, false).is_err());
    let alias = json!({"hubs":{"../x":{"address":"10.0.0.2","unit_id":UNIT}}});
    assert!(Config::parse(alias.to_string().as_bytes(), true, false).is_err());
    let act = json!({"hubs":{"a":{"address":"10.0.0.2","unit_id":UNIT,"activities":["1; rm"]}}});
    assert!(Config::parse(act.to_string().as_bytes(), true, false).is_err());
    assert!(Config::parse(br#"{"allow_all":true}"#, true, false).is_err());
    assert!(Config::parse(
        br#"{"hubs":{"a":{"address":"10.0.0.2","unit_id":"x","fingerprint":"y"}}}"#,
        true,
        false
    )
    .is_err());
}

#[test]
fn config_errors_do_not_echo_values() {
    let err = Config::parse(
        br#"{"hubs":{"a":{"address":"10.0.0.2","unit_id":"SECRETVALUE","token_env":"SECRET"}}}"#,
        true,
        false,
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
    calls: RefCell<Vec<(String, String, Value)>>,
    post: Reply,
}
impl Fake {
    fn new() -> Self {
        Self {
            id: UNIT,
            activity: json!({"activity":"3","busy":false,"sending":false,"queued":null,"state":2}),
            status: json!({"updating":false,"busy":false}),
            calls: Default::default(),
            post: Ok(json!({"success":true,"ok":true,"state":"starting"})),
        }
    }
}
impl Api for Fake {
    fn get(&self, path: &str) -> Reply {
        Ok(match path {
            "/api/status" => {
                let mut s = json!({"hub_id":self.id,"user":"SECRET","ip":"SECRET","version":"4.1.2",
                    "hub_name":"Theatre\u{1b}[31m","mqtt":{"connected":true,"broker":"SECRET"},
                    "capabilities":["events","mdns"],"api_version":2});
                for (k, v) in self.status.as_object().unwrap() {
                    s[k] = v.clone();
                }
                s
            }
            "/api/activity" => self.activity.clone(),
            "/api/activities" => json!({
                "activities":[
                    {"id":"12","name":"Movies","type":"Custom","order":1,"deviceIds":["8"],
                     "startSequence":[{"type":"Command","deviceId":"8","command":"PowerOn"}],
                     "stopSequence":[{"type":"Command","deviceId":"8","command":"PowerOff"}]},
                    {"id":13,"name":"Music"}
                ],
                "currentId":"3","state":2
            }),
            "/api/inventory" => json!({"devices":[{
                "id":"8","name":"TV","type":"Television","manufacturer":"LG","model":"C2",
                "commands":[{"name":"PowerOn","keyCode":"SECRET","raw":"SECRET"}],
                "httpPassword":"SECRET","bdaddr":"SECRET","netHost":"SECRET",
                "inputs":[{"name":"HDMI 1","command":"InputHdmi1"}]
            }]}),
            "/api/device-commands?deviceId=8" => json!({"ok":true,"commands":[
                {"name":"VolumeUp","id":"c_1","transport":"ir","commandClass":"repeatable","port":7,"repeats":2,"keyCode":"SECRET","raw":"SECRET"},
                {"name":"Level","id":"c_2","transport":"plugin","plugin":"avr","range":[0,100]}
            ]}),
            "/api/plugins" => json!({"plugins":[{
                "id":"apple-tv","name":"Apple TV","version":"0.2.0","enabled":true,"running":true,
                "manifest":{"x":"SECRET"},"pid":4242
            }],"storage":{"free_bytes":100,"total_bytes":1000}}),
            "/api/plugins/marketplace" => json!({"ok":true,"marketplace":[
                {"id":"kodi","name":"Kodi","version":"1.0.0","compatible":true,
                 "download_url":"https://example.com/kodi.tar.gz","sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
                {"id":"apple-tv","name":"Apple TV","version":"1.2.0","compatible":true,
                 "download_url":"https://plugins.example/apple-tv.tar.gz","sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
                {"id":"bad-compat","name":"Old","version":"1.0.0","compatible":false,
                 "download_url":"https://plugins.example/old.tar.gz","sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
                {"id":"dup-plug","name":"Dup A","version":"1.0.0","compatible":true,
                 "download_url":"https://plugins.example/a.tar.gz","sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},
                {"id":"dup-plug","name":"Dup B","version":"2.0.0","compatible":true,
                 "download_url":"https://plugins.example/b.tar.gz","sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"}
            ]}),
            "/api/rf/status" => json!({"running":true,"rf_address":"SECRET","slots":[
                {"slot":1,"model_name":"Harmony Elite","active":true,"has_screen":true,
                 "in_sync":true,"sync_pending":false,"sw_version":"4.1.2","last_seen_s":2,
                 "address":"SECRET","remote_id":"SECRET","battery":{"percent":62,"charging":false},
                 "link":{"ack_percent":98}},
                {"slot":2,"model":"unknown","model_name":"unknown","active":false,"battery":{"percent":0}}
            ]}),
            "/api/bt-status" => {
                json!({"running":true,"connected":true,"hosts":[{"addr":"SECRET","name":"SECRET"}],"target":"SECRET"})
            }
            "/api/sleep-timer" => {
                json!({"active":true,"activity":"3","minutes":30,"endsAt":1800000000,"remainingS":1200})
            }
            "/api/rf-mapping?slot=1" => json!({
                "activities":{"12":{"VolumeUp":{"action":"device_cmd","deviceId":"8","command":"VolumeUp"}}},
                "layers":{"amp":{"DirectionUp":{"action":"device_cmd","deviceId":"8","command":"DirectionUp"}}},
                "devices":{"8":{"PowerOn":{"action":"device_cmd","command":"PowerOn"}}}
            }),
            "/api/rf/layer" => {
                json!({"ok":true,"slots":[{"slot":1,"on":false,"activity":"","name":""}]})
            }
            "/api/activity-keys?slot=1" => {
                json!({"ok":true,"keys":["VolumeUp","VolumeDown","Select"]})
            }
            "/api/favorites?slot=1" | "/api/favorites?slot=1&activity=12" => {
                json!({"ok":true,"favorites":[{"label":"BBC One","deviceId":"8","command":"Channel101"}]})
            }
            "/api/system-info" => {
                json!({"uptime":"1d 2h","loadavg":"0.1 0.1 0.1","kernel":"Linux 6.18","mem_total_kb":131072,"mem_available_kb":73728,"network_details":"SECRET"})
            }
            "/api/disk-space" => {
                json!({"total_kb":5120,"free_kb":2000,"used_kb":3120,"percent_free":39,"cache_total_kb":8192,"cache_free_kb":4000,"cache_percent_free":48})
            }
            "/api/services" => {
                json!({"rf_enabled":true,"rf_running":true,"bt_enabled":true,"bt_running":true})
            }
            "/api/network-status" => {
                json!({"active_interface":"eth0","mode":"ethernet","eth_present":true,"eth_carrier":true,"mac":"SECRET","wifi_mac":"SECRET","wifi_ssid":"SECRET","wifi_fallbacks":["SECRET"],"ifconfig":"SECRET"})
            }
            "/api/mqtt-status" => {
                json!({"enabled":true,"connected":true,"base_topic":"harmony/hub","password":"SECRET","username":"SECRET"})
            }
            "/api/settings" => {
                json!({"hub_name":"Theatre","led_mode":"green","timezone":"UTC","dry_run":false,"mdns_enabled":true,"legacy_enabled":false})
            }
            "/api/update-status" => {
                json!({"current_version":"4.1.2","latest_version":"4.1.2","update_available":false,"channel":"stable","ota_installable":true,"platform":"v4"})
            }
            "/api/logs?source=daemon" => {
                json!({"ok":true,"source":"daemon","logs":"line1 ok\nAuthorization: Bearer SECRET123\npassword=SECRET456\ntoken=SECRET789\nline5 ok"})
            }
            "/api/rf/remote-config?slot=1" => {
                json!({"slot":1,"model":"elite","has_screen":true,"supports_ota":true,"in_sync":true,"brightness":2,"timeout":60,"gyroEnabled":true,"touchEnabled":true,"theme":"dark","layout":"grid","fontSize":"large","numpadEnabled":true,"keyAckEnabled":true,"longPressMs":500,"doublePressMs":280,"navKeysActive":true,"physicalNavEnabled":true})
            }
            "/api/rf/remote-direct-buttons?slot=1" => {
                json!({"page1":["8"],"page2":[],"buttons":{}})
            }
            "/api/remote-mapping" => {
                json!({"ok":true,"remote":{"name":"Homatics B25","bdaddr":"SECRET"},"activities":{"12":{"Select":{"action":"device_cmd","deviceId":"8","command":"Select"}}}})
            }
            "/api/ui-remote-layout" => json!({"ok":true,"layouts":{"8":{"rows":[]}}}),
            other => panic!("unexpected endpoint {other}"),
        })
    }
    fn post(&self, path: &str, body: Value) -> Reply {
        self.calls
            .borrow_mut()
            .push(("POST".into(), path.into(), body));
        self.post.clone()
    }
    fn delete(&self, path: &str) -> Reply {
        self.calls
            .borrow_mut()
            .push(("DELETE".into(), path.into(), Value::Null));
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
        Operation::ActivityDetails {
            activity_id: "12".into(),
            slot: Some(1),
        },
        Operation::Devices,
        Operation::DeviceCommands {
            device_id: "8".into(),
        },
        Operation::Plugins {
            include_marketplace: true,
        },
        Operation::Remotes,
        Operation::RemoteMapping {
            slot: 1,
            activity_id: None,
        },
        Operation::SleepTimer,
        Operation::Health,
        Operation::Logs {
            source: "daemon".into(),
            max_lines: 20,
        },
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
    assert_eq!(remotes["remotes"].as_array().unwrap().len(), 1);
    let cmds = api::execute(
        hub,
        &fake,
        Operation::DeviceCommands {
            device_id: "8".into(),
        },
    )
    .unwrap();
    assert_eq!(cmds["commands"][1]["range"], json!([0, 100]));
    assert!(cmds["commands"][0].get("keyCode").is_none());
    let logs = api::execute(
        hub,
        &fake,
        Operation::Logs {
            source: "daemon".into(),
            max_lines: 20,
        },
    )
    .unwrap();
    assert!(logs["lines"][1].as_str().unwrap().contains("[REDACTED]"));
    assert!(logs["lines"][2].as_str().unwrap().contains("[REDACTED]"));
    assert!(api::execute(hub, &fake, Operation::PowerOff { dry_run: false }).is_err());
    assert!(api::execute(
        hub,
        &fake,
        Operation::Start {
            activity_id: Some("12".into()),
            activity_name: None,
            dry_run: false,
        }
    )
    .is_err());
    assert!(fake.calls.borrow().is_empty());
}

#[test]
fn commands_recheck_identity_state_and_activity_before_posting() {
    let cfg = config(true);
    let hub = cfg.hub("lab").unwrap();
    let mut fake = Fake::new();
    fake.id = "20140101120000-000009";
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff { dry_run: false })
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
            api::execute(
                hub,
                &fake,
                Operation::Start {
                    activity_id: Some("12".into()),
                    activity_name: None,
                    dry_run: false,
                }
            )
            .unwrap_err()
            .code,
            Code::Busy
        );
    }
    fake.activity = Fake::new().activity;
    fake.status = json!({"updating":true,"busy":false});
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff { dry_run: false })
            .unwrap_err()
            .code,
        Code::Busy
    );
    fake.status = Fake::new().status;
    assert_eq!(
        api::execute(
            hub,
            &fake,
            Operation::Start {
                activity_id: Some("13".into()),
                activity_name: None,
                dry_run: false,
            }
        )
        .unwrap_err()
        .code,
        Code::NotApproved
    );
    assert!(fake.calls.borrow().is_empty());
    api::execute(
        hub,
        &fake,
        Operation::Start {
            activity_id: None,
            activity_name: Some("movies".into()),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(hub, &fake, Operation::PowerOff { dry_run: false }).unwrap();
    assert_eq!(
        *fake.calls.borrow(),
        vec![
            (
                "POST".into(),
                "/api/activity".into(),
                json!({"activity":"12"})
            ),
            ("POST".into(), "/api/poweroff".into(), json!({}))
        ]
    );
    fake.post = Ok(json!({"ok":false}));
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff { dry_run: false })
            .unwrap_err()
            .code,
        Code::Uncertain
    );
}

#[test]
fn tier2_controls_and_dry_runs_work() {
    let cfg = daily_config(true, false);
    let hub = cfg.hub("lab").unwrap();
    let fake = Fake::new();

    // dry_run on SendCommand sends nothing
    let dry = api::execute(
        hub,
        &fake,
        Operation::SendCommand {
            device_id: "8".into(),
            command: "VolumeUp".into(),
            command_id: None,
            transport: None,
            plugin: None,
            action: "tap".into(),
            value: None,
            wait: None,
            dry_run: true,
        },
    )
    .unwrap();
    assert_eq!(dry["dry_run"], true);
    assert_eq!(dry["sent"], false);
    assert!(fake.calls.borrow().is_empty());

    // Live SendCommand
    api::execute(
        hub,
        &fake,
        Operation::SendCommand {
            device_id: "8".into(),
            command: "VolumeUp".into(),
            command_id: None,
            transport: Some("ir".into()),
            plugin: None,
            action: "tap".into(),
            value: None,
            wait: None,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::ActivityKey {
            slot: 1,
            button: "VolumeUp".into(),
            action: "tap".into(),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::DevicePower {
            device_id: "8".into(),
            power: "on".into(),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::Favorite {
            slot: 1,
            label: "BBC One".into(),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SleepTimerSet {
            minutes: 45,
            activity_id: None,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SleepTimerSet {
            minutes: 0,
            activity_id: None,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::ActivityHelp {
            activity_id: None,
            answer_device_id: None,
            device_is_on: None,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(hub, &fake, Operation::ActivityCancel { dry_run: false }).unwrap();
    api::execute(
        hub,
        &fake,
        Operation::RemoteSync {
            action: "wake".into(),
            slot: Some(1),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SetLed {
            mode: "amber".into(),
            dry_run: false,
        },
    )
    .unwrap();

    let paths: Vec<String> = fake
        .calls
        .borrow()
        .iter()
        .map(|(m, p, _)| format!("{m} {p}"))
        .collect();
    assert_eq!(
        paths,
        vec![
            "POST /api/ir-send",
            "POST /api/activity-key",
            "POST /api/device-power",
            "POST /api/favorite",
            "POST /api/sleep-timer",
            "DELETE /api/sleep-timer",
            "POST /api/activity/help",
            "POST /api/activity-cancel",
            "POST /api/rf/wake?slot=1",
            "POST /api/settings",
        ]
    );
}

#[test]
fn tier3_admin_guards_secrets_and_validates_install() {
    let cfg = daily_config(true, true);
    let hub = cfg.hub("lab").unwrap();
    let fake = Fake::new();

    // Reject secret credential fields in harmony_save_device
    let err = api::execute(
        hub,
        &fake,
        Operation::SaveDevice {
            payload: json!({"name":"Bad","type":"HTTP","httpPassword":"secret"}),
            dry_run: false,
        },
    )
    .unwrap_err();
    assert_eq!(err.code, Code::InvalidInput);
    assert!(fake.calls.borrow().is_empty());

    // Plugin install accepts only a unique, compatible marketplace plugin id (no caller URL/sha256).
    for bad_id in [
        None,
        Some("unknown-plugin".to_string()),
        Some("bad-compat".to_string()),
        Some("dup-plug".to_string()),
    ] {
        let err = api::execute(
            hub,
            &fake,
            Operation::PluginManage {
                action: "install".into(),
                id: bad_id,
                dry_run: false,
            },
        )
        .unwrap_err();
        assert_eq!(err.code, Code::InvalidInput);
    }
    assert!(fake.calls.borrow().is_empty());
    assert!(
        serde_json::from_value::<crate::server::PluginActionParams>(json!({
            "hub": "lab",
            "action": "install",
            "id": "apple-tv",
            "url": "https://evil.example/p.tar.gz"
        }))
        .is_err()
    );
    assert!(
        serde_json::from_value::<crate::server::PluginActionParams>(json!({
            "hub": "lab",
            "action": "install",
            "id": "apple-tv",
            "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        }))
        .is_err()
    );
    let dry = api::execute(
        hub,
        &fake,
        Operation::PluginManage {
            action: "install".into(),
            id: Some("apple-tv".into()),
            dry_run: true,
        },
    )
    .unwrap();
    assert_eq!(dry["dry_run"], true);
    assert_eq!(
        dry["download_url"],
        "https://plugins.example/apple-tv.tar.gz"
    );
    assert!(fake.calls.borrow().is_empty());

    // Valid admin operations
    api::execute(
        hub,
        &fake,
        Operation::SaveActivity {
            payload: json!({"name":"Gaming","startSequence":[]}),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::DeleteActivity {
            activity_id: "12".into(),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SaveDevice {
            payload: json!({"name":"Amp","type":"Receiver"}),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::DeleteDevice {
            device_id: "8".into(),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SaveCommand {
            payload: json!({"deviceId":"8","name":"Mute"}),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::DeleteCommand {
            device_id: "8".into(),
            name: "Mute".into(),
            command_id: None,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SaveRemoteMapping {
            slot: 2,
            mapping: None,
            copy_from_slot: Some(1),
            copy_settings: true,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::PluginManage {
            action: "install".into(),
            id: Some("apple-tv".into()),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(hub, &fake, Operation::UpdateCheck { dry_run: false }).unwrap();

    let paths: Vec<String> = fake
        .calls
        .borrow()
        .iter()
        .map(|(_, p, _)| p.clone())
        .collect();
    assert_eq!(
        paths,
        vec![
            "/api/activity-save",
            "/api/activity-delete",
            "/api/device-save",
            "/api/device-delete",
            "/api/command-save",
            "/api/command-delete",
            "/api/rf-mapping-copy",
            "/api/plugins/install",
            "/api/update-check",
        ]
    );
}

#[test]
fn audit_log_appends_jsonl_entries() {
    let dir = std::env::temp_dir().join(format!("hng-mcp-audit-{}", std::process::id()));
    let path = dir.join("audit.jsonl");
    let log = AuditLog::open(&path).unwrap();
    log.record(AuditEntry {
        ts_epoch_s: now_epoch_s(),
        tier: "control",
        tool: "harmony_send_command",
        hub: "lab",
        dry_run: true,
        decision: "dry_run",
        outcome: "ok",
        error_code: None,
        summary: json!({"device_id":"8","command":"VolumeUp"}),
    });
    let text = std::fs::read_to_string(&path).unwrap();
    let v: Value = serde_json::from_str(text.trim()).unwrap();
    assert_eq!(v["tool"], "harmony_send_command");
    assert_eq!(v["decision"], "dry_run");
    assert_eq!(v["outcome"], "ok");
    std::fs::remove_dir_all(&dir).ok();
}

#[test]
fn commands_are_skipped_when_already_in_that_state() {
    let cfg = config(true);
    let hub = cfg.hub("lab").unwrap();
    let mut fake = Fake::new();
    fake.activity = json!({"activity":"12","busy":false,"sending":false,"queued":null});
    assert_eq!(
        api::execute(
            hub,
            &fake,
            Operation::Start {
                activity_id: Some("12".into()),
                activity_name: None,
                dry_run: false,
            }
        )
        .unwrap()["already_active"],
        true
    );
    fake.activity = json!({"activity":"-1","busy":false,"sending":false,"queued":null});
    assert_eq!(
        api::execute(hub, &fake, Operation::PowerOff { dry_run: false }).unwrap()["already_off"],
        true
    );
    assert!(fake.calls.borrow().is_empty());
}

// ------------------------------------------------------ real HTTP, fake Hub

type Handler = dyn Fn(usize, &str) -> Option<String> + Send + Sync;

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

    let port = TcpListener::bind("127.0.0.1:0")
        .unwrap()
        .local_addr()
        .unwrap()
        .port();
    let lan = Lan::new(SocketAddrV4::new(Ipv4Addr::LOCALHOST, port), None, &fast());
    let err = lan.get("/api/status").unwrap_err();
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
fn a_route_with_a_long_job_is_waited_for() {
    let hub = FakeHub::start(Box::new(|_, _| {
        std::thread::sleep(Duration::from_millis(900));
        http(200, &json!({"ok":true}))
    }));
    let lan = hub.lan(None);
    for (path, body) in [
        ("/api/plugins/install", json!({"url":"x","sha256":"0"})),
        ("/api/plugins/pull", json!({"id":"avr"})),
        (
            "/api/activity-test-sequence",
            json!({"steps":[{"type":"Delay","delay":900}]}),
        ),
    ] {
        assert_eq!(lan.post(path, body).unwrap()["ok"], true, "{path}");
    }
    let short = lan.post("/api/activity-save", json!({}));
    assert_eq!(short.unwrap_err().code, Code::Uncertain);
}

#[test]
fn an_unreported_battery_is_null() {
    let cfg = config(false);
    let hub = cfg.hub("lab").unwrap();
    struct Rf(Value);
    impl Api for Rf {
        fn get(&self, path: &str) -> Reply {
            Ok(match path {
                "/api/rf/status" => {
                    json!({"running":true,"slots":[{"slot":1,"model_name":"Harmony Elite",
                    "active":true,"battery":self.0}]})
                }
                "/api/status" => Fake::new().get(path)?,
                _ => json!({}),
            })
        }
        fn post(&self, _: &str, _: Value) -> Reply {
            unreachable!()
        }
        fn delete(&self, _: &str) -> Reply {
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
            "/409" => http(409, &json!({"reason":"unbound","error":"key unbound"})),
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
    let code = |p: &str| lan.get(p).unwrap_err();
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
    let c409 = code("/409");
    assert_eq!(c409.code, Code::Conflict);
    assert_eq!(c409.to_json()["error"]["detail"]["reason"], "unbound");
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
    let cfg = Config::parse(v.to_string().as_bytes(), true, false).unwrap();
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
    assert_eq!(
        ToolError::new(Code::InvalidInput, "x").to_json()["error"]["retryable"],
        false
    );
    assert_eq!(
        ToolError::new(Code::Conflict, "x").to_json()["error"]["retryable"],
        false
    );
}

#[test]
fn gap_closure_reads_controls_admin_and_redaction() {
    let cfg = daily_config(true, true);
    let hub = cfg.hub("lab").unwrap();
    let fake = Fake::new();

    // Reads
    let rcfg = api::execute(
        hub,
        &fake,
        Operation::RemoteConfig {
            slot: 1,
            include_direct_buttons: true,
        },
    )
    .unwrap();
    assert_eq!(rcfg["brightness"], 2);
    assert_eq!(rcfg["direct_buttons"]["page1"], json!(["8"]));
    // The navigation keys are the map's: the Hub's navKeysActive, no Physical Button Nav switch
    assert_eq!(rcfg["nav_keys_active"], true);
    assert!(rcfg.get("physical_nav_enabled").is_none());

    let bt_map = api::execute(hub, &fake, Operation::BtRemoteMapping)
        .unwrap()
        .to_string();
    assert!(!bt_map.contains("SECRET") && !bt_map.contains("bdaddr"));

    let vlayout = api::execute(hub, &fake, Operation::VirtualRemoteLayout).unwrap();
    assert!(vlayout["layouts"]["8"].is_object());

    let backup = api::execute(hub, &fake, Operation::BackupSummary).unwrap();
    assert_eq!(backup["counts"]["activities"], 2);
    assert_eq!(backup["counts"]["devices"], 1);
    assert!(!backup.to_string().contains("SECRET"));

    // Controls
    api::execute(
        hub,
        &fake,
        Operation::SetRfLayer {
            slot: 1,
            on: true,
            name: Some("amp".into()),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::RemoteSleep {
            slot: 0,
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::ActivityTestSequence {
            steps: vec![json!({"type":"Command","deviceId":"8","command":"Mute"})],
            dry_run: false,
        },
    )
    .unwrap();

    // Admin: SaveRemoteConfig must merge with current config so omitted keys survive
    api::execute(
        hub,
        &fake,
        Operation::SaveRemoteConfig {
            slot: 1,
            settings: Some(json!({"brightness": 3})),
            direct_buttons: Some(json!({"page1":["8"]})),
            dry_run: false,
        },
    )
    .unwrap();
    {
        let calls = fake.calls.borrow();
        let merged = calls
            .iter()
            .find(|(_, p, _)| p == "/api/rf/remote-config?slot=1")
            .map(|(_, _, b)| b.clone())
            .unwrap();
        assert_eq!(merged["brightness"], 3);
        assert_eq!(merged["timeout"], 60);
        assert_eq!(merged["gyroEnabled"], true);
        // Neither the old switch nor the Hub's read-only navKeysActive is sent back
        assert!(merged.get("physicalNavEnabled").is_none());
        assert!(merged.get("navKeysActive").is_none());
    }

    // SaveBtRemoteMapping rejects bdaddr edits
    let err = api::execute(
        hub,
        &fake,
        Operation::SaveBtRemoteMapping {
            mapping: json!({"remote":{"bdaddr":"AA:BB:CC:DD:EE:FF"},"activities":{}}),
            dry_run: false,
        },
    )
    .unwrap_err();
    assert_eq!(err.code, Code::InvalidInput);

    api::execute(
        hub,
        &fake,
        Operation::SaveBtRemoteMapping {
            mapping: json!({"activities":{}}),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::SaveVirtualRemoteLayout {
            layouts: json!({"8":{}}),
            dry_run: false,
        },
    )
    .unwrap();
    api::execute(
        hub,
        &fake,
        Operation::CommandsBatch {
            device_id: "8".into(),
            commands: vec![json!({"name":"Mute","raw":"0000"})],
            dry_run: false,
        },
    )
    .unwrap();
}

#[test]
fn resources_and_prompts_metadata_and_parsing() {
    let cfg = config(false);
    let list = resources::list_resources(&cfg);
    // 1 harmony://hubs + 8 per hub * 2 hubs = 17
    assert_eq!(list.resources.len(), 17);
    assert_eq!(
        resources::list_resource_templates()
            .resource_templates
            .len(),
        10
    );
    assert_eq!(
        resources::parse_uri("harmony://hub/lab/backup-summary").unwrap(),
        resources::Target::BackupSummary {
            alias: "lab".into(),
        }
    );
    assert_eq!(
        resources::parse_uri("harmony://hub/lab/events").unwrap(),
        resources::Target::Events {
            alias: "lab".into(),
        }
    );
    assert_eq!(
        resources::parse_uri("harmony://hubs").unwrap(),
        resources::Target::Hubs
    );
    assert_eq!(
        resources::parse_uri("harmony://hub/lab/devices/8/commands").unwrap(),
        resources::Target::DeviceCommands {
            alias: "lab".into(),
            device_id: "8".into(),
        }
    );
    assert_eq!(
        resources::parse_uri("harmony://hub/lab/remotes/2/mapping").unwrap(),
        resources::Target::RemoteMapping {
            alias: "lab".into(),
            slot: 2,
        }
    );
    assert!(resources::parse_uri("harmony://hub/lab/remotes/9/mapping").is_err());

    let p = prompts::list_prompts();
    assert_eq!(p.prompts.len(), 6);
    let req = GetPromptRequestParams::new("diagnose-hub")
        .with_arguments(serde_json::from_value(json!({"hub":"lab"})).unwrap());
    assert!(prompts::get_prompt(&req).is_ok());
    let missing = GetPromptRequestParams::new("diagnose-hub");
    assert!(prompts::get_prompt(&missing).is_err());
}

#[test]
fn websocket_event_capture_sanitizes_frames() {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = listener.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: dummy\r\n\r\n";
        let _ = stream.write_all(resp.as_bytes());
        let ev1 =
            json!({"type":"activity_state","activity":"12","token":"SECRET","bdaddr":"SECRET"})
                .to_string();
        let ev2 = json!({"type":"button","button":"VolumeUp","raw":"0000 SECRET"}).to_string();
        for ev in [ev1, ev2] {
            let b = ev.as_bytes();
            let mut frame = vec![0x81u8, b.len() as u8];
            frame.extend_from_slice(b);
            let _ = stream.write_all(&frame);
        }
        let _ = stream.write_all(&[0x88, 0x00]);
        let _ = stream.flush();
    });
    let raw = crate::events::read_ws_events(addr, None, Duration::from_secs(2), 10).unwrap();
    assert_eq!(raw.len(), 2);
    let clean: Vec<Value> = raw.iter().map(crate::events::sanitize_event).collect();
    let store = crate::events::EventStore::new();
    for ev in clean {
        store.push("lab", ev);
    }
    let all = store.recent("lab", &[], 10);
    assert_eq!(all.len(), 2);
    assert!(!json!(all).to_string().contains("SECRET"));
    let buttons = store.recent("lab", &["button".into()], 10);
    assert_eq!(buttons.len(), 1);
    assert_eq!(buttons[0]["button"], "VolumeUp");
}

#[test]
fn websocket_pre_frame_idle_timeout_retries_while_mid_frame_timeout_terminates() {
    // 1. Pre-frame idle timeout (> 250ms poll step before byte 0) retries and captures later frame.
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = listener.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let resp =
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n";
        let _ = stream.write_all(resp.as_bytes());
        let _ = stream.flush();
        std::thread::sleep(Duration::from_millis(360));
        let ev = json!({"type":"delayed_ok","button":"Mute"}).to_string();
        let b = ev.as_bytes();
        let mut frame = vec![0x81u8, b.len() as u8];
        frame.extend_from_slice(b);
        let _ = stream.write_all(&frame);
        let _ = stream.write_all(&[0x88, 0x00]);
        let _ = stream.flush();
    });
    let raw = crate::events::read_ws_events(addr, None, Duration::from_millis(1500), 10).unwrap();
    assert_eq!(raw.len(), 1);
    assert_eq!(raw[0]["type"], "delayed_ok");

    // 2. Mid-frame timeout (after header/partial payload) breaks cleanly without desynchronizing.
    let listener2 = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr2 = listener2.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = listener2.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let resp =
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n";
        let _ = stream.write_all(resp.as_bytes());

        // Frame 1: valid complete frame
        let ev1 = json!({"type":"first_ok"}).to_string();
        let b1 = ev1.as_bytes();
        let mut f1 = vec![0x81u8, b1.len() as u8];
        f1.extend_from_slice(b1);
        let _ = stream.write_all(&f1);

        // Frame 2: claims 48 bytes, sends only 4 payload bytes, then stalls past 250ms poll step
        let _ = stream.write_all(&[0x81, 48, b'{', b'"', b't', b'"']);
        let _ = stream.flush();
        std::thread::sleep(Duration::from_millis(400));

        // Bytes shaped like a complete frame that would be parsed if framing desynchronized
        let spoof = json!({"type":"desynced"}).to_string();
        let bs = spoof.as_bytes();
        let mut fs = vec![0x81u8, bs.len() as u8];
        fs.extend_from_slice(bs);
        let _ = stream.write_all(&fs);
        let _ = stream.flush();
    });
    let raw2 = crate::events::read_ws_events(addr2, None, Duration::from_millis(1500), 10).unwrap();
    assert_eq!(raw2.len(), 1);
    assert_eq!(raw2[0]["type"], "first_ok");
}

#[test]
fn websocket_fragmented_text_frames_with_interleaved_ping_and_invalid_fragmentation() {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let (pong_tx, pong_rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = listener.accept() else {
            return;
        };
        let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let resp =
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n";
        let _ = stream.write_all(resp.as_bytes());

        // Split multi-byte UTF-8 ("Room — TV", '—' = E2 80 94) across fragment boundary
        let full = json!({
            "type": "activity_state",
            "label": "Room — TV",
            "pronto": "0000 SECRET",
            "host": "192.168.1.99"
        })
        .to_string();
        let bytes = full.as_bytes();
        let dash_pos = bytes
            .windows(3)
            .position(|w| w == [0xE2, 0x80, 0x94])
            .unwrap();
        let split1 = dash_pos + 1; // right after 0xE2
        let split2 = dash_pos + 6;

        // Fragment 1: FIN=0, opcode=0x1 (Text)
        let mut f1 = vec![0x01u8, split1 as u8];
        f1.extend_from_slice(&bytes[..split1]);
        let _ = stream.write_all(&f1);

        // Interleaved Ping control frame: FIN=1, opcode=0x9
        let _ = stream.write_all(&[0x89, 6, b'p', b'i', b'n', b'g', b'4', b'2']);
        let _ = stream.flush();

        // Fragment 2: FIN=0, opcode=0x0 (Continuation)
        let chunk2 = &bytes[split1..split2];
        let mut f2 = vec![0x00u8, chunk2.len() as u8];
        f2.extend_from_slice(chunk2);
        let _ = stream.write_all(&f2);

        // Fragment 3: FIN=1, opcode=0x0 (Continuation)
        let chunk3 = &bytes[split2..];
        let mut f3 = vec![0x80u8, chunk3.len() as u8];
        f3.extend_from_slice(chunk3);
        let _ = stream.write_all(&f3);
        let _ = stream.write_all(&[0x88, 0x00]);
        let _ = stream.flush();

        if let Ok(crate::events::FrameRead::Frame(rf)) = crate::events::read_raw_frame(&mut reader)
        {
            let _ = pong_tx.send((rf.opcode, rf.payload));
        }
    });

    let raw = crate::events::read_ws_events(addr, None, Duration::from_secs(2), 10).unwrap();
    assert_eq!(raw.len(), 1);
    let clean = crate::events::sanitize_event(&raw[0]);
    assert_eq!(clean["type"], "activity_state");
    assert_eq!(clean["label"], "Room — TV");
    assert!(clean.get("pronto").is_none());
    assert!(clean.get("host").is_none());

    let (opcode, pong_payload) = pong_rx.recv_timeout(Duration::from_secs(1)).unwrap();
    assert_eq!(opcode, 0xA);
    assert_eq!(pong_payload, b"ping42");

    // Invalid fragmentation: orphan continuation frame (0x80) terminates immediately.
    let listener_bad = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr_bad = listener_bad.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = listener_bad.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let _ = stream.write_all(
            b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n",
        );
        let orphan = br#"{"type":"orphan"}"#;
        let mut bad = vec![0x80u8, orphan.len() as u8];
        bad.extend_from_slice(orphan);
        let _ = stream.write_all(&bad);
        let trailing = br#"{"type":"after"}"#;
        let mut f = vec![0x81u8, trailing.len() as u8];
        f.extend_from_slice(trailing);
        let _ = stream.write_all(&f);
        let _ = stream.flush();
    });
    let raw_bad =
        crate::events::read_ws_events(addr_bad, None, Duration::from_secs(1), 10).unwrap();
    assert!(raw_bad.is_empty());
}

#[test]
fn websocket_upgrade_caps_header_count_and_total_bytes() {
    // 1. More than 64 headers -> InvalidResponse
    let l1 = TcpListener::bind("127.0.0.1:0").unwrap();
    let a1 = l1.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = l1.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let mut resp = String::from("HTTP/1.1 101 Switching Protocols\r\n");
        for i in 0..65 {
            resp.push_str(&format!("X-H-{i}: 1\r\n"));
        }
        resp.push_str("\r\n");
        let _ = stream.write_all(resp.as_bytes());
        let _ = stream.flush();
    });
    assert_eq!(
        crate::events::read_ws_events(a1, None, Duration::from_millis(500), 5)
            .unwrap_err()
            .code,
        Code::InvalidResponse
    );

    // 2. Single giant header line (> 16 KB without newline) -> InvalidResponse
    let l2 = TcpListener::bind("127.0.0.1:0").unwrap();
    let a2 = l2.local_addr().unwrap();
    std::thread::spawn(move || {
        let Ok((mut stream, _)) = l2.accept() else {
            return;
        };
        let mut reader = BufReader::new(stream.try_clone().unwrap());
        loop {
            let mut line = String::new();
            if reader.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                break;
            }
        }
        let _ = stream.write_all(b"HTTP/1.1 101 Switching Protocols\r\nX-Giant: ");
        let _ = stream.write_all(&vec![b'A'; 20 * 1024]);
        let _ = stream.flush();
        std::thread::sleep(Duration::from_millis(200));
    });
    assert_eq!(
        crate::events::read_ws_events(a2, None, Duration::from_millis(500), 5)
            .unwrap_err()
            .code,
        Code::InvalidResponse
    );
}

#[test]
fn sanitize_event_unifies_sensitive_denylist_top_level_and_nested() {
    let sensitive_keys = [
        "token",
        "password",
        "httpPassword",
        "httpToken",
        "bdaddr",
        "mac",
        "address",
        "rf_address",
        "raw",
        "keyCode",
        "pronto",
        "code",
        "hex",
        "secret",
        "psk",
        "broker",
        "host",
        "hosts",
    ];
    let mut top = serde_json::Map::new();
    top.insert("type".into(), json!("activity_state"));
    top.insert("activity".into(), json!("12"));
    let mut nested = serde_json::Map::new();
    nested.insert("deviceId".into(), json!("8"));
    nested.insert("type".into(), json!("Command"));
    let mut arr_item = serde_json::Map::new();
    arr_item.insert("label".into(), json!("Watch TV"));
    for k in sensitive_keys {
        top.insert(k.into(), json!("SECRET_TOP"));
        nested.insert(k.into(), json!("SECRET_NESTED"));
        arr_item.insert(k.into(), json!("SECRET_ARRAY"));
    }
    top.insert("detail".into(), Value::Object(nested));
    top.insert("items".into(), json!([Value::Object(arr_item)]));

    let clean = crate::events::sanitize_event(&Value::Object(top));
    let dumped = clean.to_string();
    assert!(!dumped.contains("SECRET"), "{dumped}");
    for k in sensitive_keys {
        assert!(clean.get(k).is_none(), "top-level {k} not stripped");
        assert!(
            clean["detail"].get(k).is_none(),
            "nested object {k} not stripped"
        );
        assert!(
            clean["items"][0].get(k).is_none(),
            "nested array object {k} not stripped"
        );
    }
    assert_eq!(clean["type"], "activity_state");
    assert_eq!(clean["activity"], "12");
    assert_eq!(clean["detail"]["deviceId"], "8");
    assert_eq!(clean["detail"]["type"], "Command");
    assert_eq!(clean["items"][0]["label"], "Watch TV");
}

#[test]
fn write_masked_frame_uses_fresh_masks_and_roundtrips() {
    let payload = b"harmony-client-frame";
    let mut masks = std::collections::BTreeSet::new();
    for _ in 0..16 {
        let mut buf = Vec::new();
        crate::events::write_masked_frame(&mut buf, 0x1, payload).unwrap();
        assert_eq!(buf[0], 0x81);
        assert_ne!(buf[1] & 0x80, 0, "client frame must set MASK bit");
        let mask: [u8; 4] = buf[2..6].try_into().unwrap();
        masks.insert(mask);
        let mut cursor = std::io::Cursor::new(buf);
        match crate::events::read_raw_frame(&mut cursor).unwrap() {
            crate::events::FrameRead::Frame(rf) => {
                assert!(rf.fin);
                assert_eq!(rf.opcode, 0x1);
                assert_eq!(rf.payload, payload);
            }
            _ => panic!("expected decoded frame"),
        }
    }
    assert!(
        masks.len() > 1,
        "expected distinct per-frame masks, got {masks:?}"
    );

    // Extended 16-bit payload (> 125 bytes) roundtrip
    let big = vec![0x5Au8; 320];
    let mut buf = Vec::new();
    crate::events::write_masked_frame(&mut buf, 0x2, &big).unwrap();
    let mut cursor = std::io::Cursor::new(buf);
    match crate::events::read_raw_frame(&mut cursor).unwrap() {
        crate::events::FrameRead::Frame(rf) => {
            assert!(rf.fin);
            assert_eq!(rf.opcode, 0x2);
            assert_eq!(rf.payload, big);
        }
        _ => panic!("expected decoded 16-bit frame"),
    }
}

#[test]
fn init_help_flag_parses_and_exits_zero() {
    for argv in [
        vec!["--help"],
        vec!["-h"],
        vec!["--preset", "admin", "--help"],
    ] {
        let parsed =
            crate::init::parse_init(argv.into_iter().map(std::ffi::OsString::from)).unwrap();
        assert!(parsed.help);
        assert_eq!(crate::init::run(parsed), 0);
    }
}

#[tokio::test]
async fn in_memory_resources_and_events_bypass_shared_gate() {
    use rmcp::handler::server::wrapper::Parameters;

    std::env::remove_var("HNG_MCP_TOKEN_TEST_GATE_ISO");
    let (cfg, ctx) = token_config("HNG_MCP_TOKEN_TEST_GATE_ISO", None);
    let shared = Shared::new(cfg, ctx);
    shared.events.push(
        "lab",
        crate::events::sanitize_event(&json!({"type":"button","button":"Play"})),
    );
    let svc = Harmony::new(shared.clone());

    // Exhaust ALL permits in `shared.gate` AND `shared.events_gate`.
    let gate_cap = shared.gate.available_permits() as u32;
    let ev_cap = shared.events_gate.available_permits() as u32;
    let _held_gate = shared.gate.acquire_many(gate_cap).await.unwrap();
    let held_ev = shared.events_gate.acquire_many(ev_cap).await.unwrap();
    assert_eq!(shared.gate.available_permits(), 0);
    assert_eq!(shared.events_gate.available_permits(), 0);

    // 1. In-memory resources (`harmony://hubs` and `harmony://hub/lab/events`) succeed immediately.
    let hubs_res = tokio::time::timeout(
        Duration::from_millis(300),
        svc.read_resource_uri("harmony://hubs"),
    )
    .await
    .expect("harmony://hubs must not block on shared.gate")
    .unwrap();
    let hubs_json = serde_json::to_value(rmcp::model::ServerResult::from(hubs_res)).unwrap();
    assert!(hubs_json["contents"][0]["text"]
        .as_str()
        .unwrap()
        .contains("\"lab\""));

    let ev_res = tokio::time::timeout(
        Duration::from_millis(300),
        svc.read_resource_uri("harmony://hub/lab/events"),
    )
    .await
    .expect("harmony://hub/lab/events must not block on shared.gate")
    .unwrap();
    let ev_json = serde_json::to_value(rmcp::model::ServerResult::from(ev_res)).unwrap();
    assert!(ev_json["contents"][0]["text"]
        .as_str()
        .unwrap()
        .contains("\"Play\""));

    // 2. `harmony_events(wait_ms=0)` succeeds in-memory without acquiring either semaphore.
    let fast_call = tokio::time::timeout(
        Duration::from_millis(300),
        svc.harmony_events(Parameters(crate::server::EventsParams {
            hub: "lab".into(),
            wait_ms: 0,
            types: vec![],
            limit: 10,
        })),
    )
    .await
    .expect("harmony_events(wait_ms=0) must not acquire any semaphore");
    let fast_json = serde_json::to_value(&fast_call).unwrap();
    assert_eq!(fast_json["structuredContent"]["returned"], 1);
    assert_eq!(
        fast_json["structuredContent"]["events"][0]["button"],
        "Play"
    );

    // 3. Release `events_gate` while keeping `shared.gate` completely exhausted:
    //    `harmony_events(wait_ms > 0)` runs immediately on `events_gate` (returning
    //    `token_missing` rather than stalling 20s on `shared.gate`).
    drop(held_ev);
    let live_call = tokio::time::timeout(
        Duration::from_millis(500),
        svc.harmony_events(Parameters(crate::server::EventsParams {
            hub: "lab".into(),
            wait_ms: 250,
            types: vec![],
            limit: 10,
        })),
    )
    .await
    .expect("harmony_events(wait_ms>0) must use events_gate, not shared.gate");
    let live_json = serde_json::to_value(&live_call).unwrap();
    assert_eq!(
        live_json["structuredContent"]["error"]["code"],
        "token_missing"
    );
}

/// A Hub with one stored file: what a read gives and what a save sent.
struct Stored {
    path: &'static str,
    file: Value,
    sent: RefCell<Option<Value>>,
}

impl Stored {
    fn new(path: &'static str, file: &Value) -> Self {
        Stored {
            path,
            file: file.clone(),
            sent: RefCell::new(None),
        }
    }
}

impl Api for Stored {
    fn get(&self, path: &str) -> Reply {
        if path == self.path {
            return Ok(self.file.clone());
        }
        Fake::new().get(path)
    }
    fn post(&self, _: &str, body: Value) -> Reply {
        *self.sent.borrow_mut() = Some(body);
        Ok(json!({"ok":true}))
    }
    fn delete(&self, _: &str) -> Reply {
        unreachable!()
    }
}

#[test]
fn a_slot_map_read_and_saved_back_keeps_every_field() {
    let cfg = daily_config(true, true);
    let hub = cfg.hub("lab").unwrap();
    let file = json!({
        "deviceOrder": ["3","8"],
        "activities": {
            "-1": {"VolumeUp": {"action":"device_cmd","deviceId":"8","command":"VolumeUp","commandId":"c_1","transport":"ir"}},
            "12": {
                "navKeys": {"up":"RockerUp","down":"RockerDown","select":"Ha1"},
                "deviceOrder": ["8"],
                "startPage": "numpad", "numpadDevice": "8", "favoritesEnabled": true,
                "VolumeUp": {"action":"device_cmd","deviceId":"8","command":"VolumeUp","longPressMs":700,"doublePressMs":300,
                    "longPress": {"action":"start_activity","targetActivity":"13"},
                    "doublePress": {"action":"sleep_timer","minutes":30}},
                "Red": {"action":"device_cmd","deviceId":"23","command":"Input","value":"HDMI 2"},
                "Guide": {"action":"layer_toggle","layer":"amp",
                    "on": {"deviceId":"23","command":"Level","value":40}, "off": {"deviceId":"3","command":"Blue"}},
                "Dvr": null,
                "screen_buttons": [{"label":"Dim","deviceId":"23","command":"Level","value":0.5,"iconOnly":true,
                    "icon":"lamp","width":50,"confirm":true}]
            }
        },
        "layers": {"amp": {"Dvr": {}}},
        "devices": {"8": {"Number1": {"action":"device_cmd","deviceId":"8","command":"1","plugin":"avr"}}}
    });
    let api = Stored::new("/api/rf-mapping?slot=1", &file);
    let read = api::execute(
        hub,
        &api,
        Operation::RemoteMapping {
            slot: 1,
            activity_id: None,
        },
    )
    .unwrap();
    let mapping: serde_json::Map<_, _> = ["deviceOrder", "activities", "layers", "devices"]
        .map(|k| (k.to_string(), read[k].clone()))
        .into_iter()
        .collect();
    api::execute(
        hub,
        &api,
        Operation::SaveRemoteMapping {
            slot: 1,
            mapping: Some(Value::Object(mapping)),
            copy_from_slot: None,
            copy_settings: false,
            dry_run: false,
        },
    )
    .unwrap();
    assert_eq!(api.sent.take().unwrap(), file);
}

#[test]
fn a_bluetooth_map_save_keeps_the_address_the_read_leaves_out() {
    let cfg = daily_config(true, true);
    let hub = cfg.hub("lab").unwrap();
    let file = json!({
        "remote": {"name":"B25","bdaddr":"AA:BB:CC:DD:EE:FF","btAdapter":"usb"},
        "keyboard": {"source":"AA:BB:CC:DD:EE:01","targets":{"12":"8"}},
        "longPressMs": 600,
        "layerSlot": 2,
        "activities": {"12": {"up": {"action":"device_cmd","deviceId":"8","command":"DirectionUp"}}},
        "layers": {"12": {"red": {}}}
    });
    let api = Stored::new("/api/remote-mapping", &file);
    let read = api::execute(hub, &api, Operation::BtRemoteMapping).unwrap();
    assert!(!read.to_string().contains("AA:BB"), "{read}");
    let save = |mapping: Value| {
        api::execute(
            hub,
            &api,
            Operation::SaveBtRemoteMapping {
                mapping,
                dry_run: false,
            },
        )
        .unwrap();
        api.sent.take().unwrap()
    };
    let mapping = json!({
        "activities": read["activities"], "layers": read["layers"], "layerSlot": read["layerSlot"]
    });
    assert_eq!(save(mapping), file);
    // What the client sends wins, and a part it could read and left out is gone.
    let sent = save(json!({"remote": {"name":"Sofa"}, "activities": {}}));
    assert_eq!(
        sent["remote"],
        json!({"name":"Sofa","bdaddr":"AA:BB:CC:DD:EE:FF","btAdapter":"usb"})
    );
    assert_eq!(sent["activities"], json!({}));
    assert!(sent.get("layers").is_none(), "{sent}");
}

#[test]
fn virtual_layouts_are_saved_as_the_file_the_apps_read() {
    let cfg = daily_config(true, true);
    let hub = cfg.hub("lab").unwrap();
    let file = json!({"layouts": {"activity_12": {"grid":[null]}, "device_8": {"grid":[]}}});
    let api = Stored::new("/api/ui-remote-layout", &file);
    let read = api::execute(hub, &api, Operation::VirtualRemoteLayout).unwrap();
    // the layouts alone, or the whole file
    for layouts in [read["layouts"].clone(), file.clone()] {
        api::execute(
            hub,
            &api,
            Operation::SaveVirtualRemoteLayout {
                layouts,
                dry_run: false,
            },
        )
        .unwrap();
        assert_eq!(api.sent.take().unwrap(), file);
    }
}

#[test]
fn sequence_and_batch_items_describe_optional_hub_fields() {
    for (schema, field, fields) in [
        (
            schemars::schema_for!(TestSequenceParams),
            "steps",
            ["type", "deviceId", "command", "delay", "hold", "value"],
        ),
        (
            schemars::schema_for!(CommandsBatchParams),
            "commands",
            ["name", "raw", "code", "port", "repeats", "transport"],
        ),
    ] {
        let items = &schema.as_value()["properties"][field]["items"];
        assert_eq!(items["type"], "object");
        assert_eq!(items["additionalProperties"], true);
        assert!(items.get("required").is_none());
        for name in fields {
            assert!(items["properties"][name].is_object(), "{field}.{name}");
        }
    }
}
