//! Run explicitly with a local Docker engine and an existing gcc:13 Linux
//! image. No host ports, Internet, LAN, real Hub, USB or OS credential store.
//! The pipe carries the normal requests to tests/hub_harness.py. The C daemon
//! (including identity, permissions and session handling) is unmodified.
use super::{Memory, RefCell};
use crate::{mdns, Accounts, App, Attempt, Error, Mode, Target, Wire};
use serde_json::{json, Value};
use std::io::{BufRead, BufReader, Write};
use std::net::{IpAddr, Ipv4Addr};
use std::path::Path;
use std::process::{Child, ChildStdout, Command, Stdio};

const PEER: IpAddr = IpAddr::V4(Ipv4Addr::LOCALHOST);
const QUERY_ID: [u8; 2] = [92, 61];

struct Harness(RefCell<(Child, BufReader<ChildStdout>)>);

impl Harness {
    fn start() -> Self {
        let root = Path::new(env!("CARGO_MANIFEST_DIR"))
            .parent()
            .unwrap()
            .parent()
            .unwrap();
        let mut cmd = Command::new("docker");
        // Never inherit a remote Docker context. Only mount source and
        // fixtures, read-only. Container writes disappear after each run.
        let local = if cfg!(windows) {
            "npipe:////./pipe/docker_engine"
        } else {
            "unix:///var/run/docker.sock"
        };
        cmd.args([
            "--host",
            local,
            "run",
            "--pull",
            "never",
            "--rm",
            "-i",
            "--network",
            "none",
            "--cap-drop",
            "ALL",
            "--security-opt",
            "no-new-privileges",
        ]);
        for sub in [
            "payload/source",
            "tests",
            "app/hub-account/src/tests",
            "plugins/ps3-bd-remote/bundled.h",
        ] {
            let path = root.join(sub);
            // Older branches predate the built-in input profile.
            if sub.ends_with("bundled.h") && !path.exists() {
                continue;
            }
            cmd.arg("--mount").arg(format!(
                "type=bind,source={},target=/test/{sub},readonly",
                path.display()
            ));
        }
        let mut child = cmd
            .args([
                "-w",
                "/test",
                "--entrypoint",
                "python3",
                "gcc:13",
                "-IBu",
                "/test/app/hub-account/src/tests/daemon.py",
            ])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .expect("local Docker engine");
        let rx = BufReader::new(child.stdout.take().unwrap());
        Self(RefCell::new((child, rx)))
    }

    fn run(&self, input: Value) -> Value {
        let mut guard = self.0.borrow_mut();
        let (child, data) = &mut *guard;
        let wr = child.stdin.as_mut().unwrap();
        writeln!(wr, "{input}").unwrap();
        wr.flush().unwrap();
        let mut s = String::new();
        assert!(data.read_line(&mut s).unwrap() > 0, "local harness closed");
        serde_json::from_str(&s).unwrap()
    }

    fn ws(&self, t: &str) -> u64 {
        self.run(json!({"method":"WS","token":t}))[0]
            .as_u64()
            .unwrap()
    }
}

impl Drop for Harness {
    fn drop(&mut self) {
        let (child, _) = self.0.get_mut();
        drop(child.stdin.take());
        let exit = child.wait();
        if !std::thread::panicking() {
            assert!(exit.is_ok_and(|s| s.success()));
        }
    }
}

impl Wire for Harness {
    fn exchange(
        &self,
        address: IpAddr,
        method: &'static str,
        path: &str,
        token: Option<&str>,
        body: Option<&str>,
    ) -> Result<(u16, Vec<u8>), Error> {
        assert_eq!(address, PEER);
        let v = self.run(json!({"method":method,"path":path,"token":token,"body":body}));
        let code = v[0].as_u64().unwrap() as u16;
        Ok((code, serde_json::to_vec(&v[1]).unwrap()))
    }

    fn identity(&self, ip: IpAddr) -> Option<mdns::FoundHub> {
        assert_eq!(ip, PEER);
        let mut q = mdns::question();
        q[..2].copy_from_slice(&QUERY_ID);
        let raw: Vec<u8> = serde_json::from_value(self.run(json!({"mdns":q}))).unwrap();
        let found = mdns::checked_answer(&raw, Ipv4Addr::LOCALHOST, QUERY_ID)
            .expect("directed firmware response must verify");
        assert_eq!(found.id, "20140101120000-000001");
        Some(found)
    }
}

#[test]
#[ignore = "offline C daemon integration, requires local Docker with gcc:13"]
fn first_account_to_other_devices_on_the_c_daemon() {
    let pipe = Harness::start();
    let vault = Memory::default();
    let api = Accounts {
        app: App::Setup,
        wire: &pipe,
        vault: &vault,
    };
    let hub = Target::from_probe(PEER, None, pipe.identity(PEER)).unwrap();
    assert_eq!(
        hub.password_manager_uri().as_deref(),
        Some("http://harmony-ng-20140101120000-000001.local:8089")
    );
    let attempt = Attempt::default();
    let pw = format!(
        "test-only-{}",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_micros()
    );
    let first = api
        .create_admin(&hub, "admin", &pw, &pw, Mode::Remember, &attempt)
        .expect("create after boot");
    assert_eq!(first.role(), "admin");
    assert!(
        first.profile().is_some(),
        "remember admin: {:?}",
        first.notice
    );
    assert_eq!(pipe.ws(first.bearer()), 101);
    let resumed = api
        .restore(&hub, None, &attempt)
        .unwrap()
        .expect("resuming a remembered login");
    assert_eq!(resumed.username(), "admin");

    // These are grants matching the Apple clients' naming conventions, not
    // a claim about the UI or hardware. Never use the display name as the ID.
    for name in [
        "Harmony-NG app (iPhone, 2026-12-13)",
        "Harmony-NG · Apple Watch",
        "Harmony-NG · Apple TV",
        "Harmony-NG · Apple TV",
    ] {
        let body = json!({"name":name,"role":"admin"}).to_string();
        api.send(
            &hub,
            "POST",
            "/api/auth/tokens",
            Some(resumed.bearer()),
            Some(&body),
        )
        .expect("issue other client");
    }
    let list = api.other_devices(&resumed).unwrap();
    assert_eq!(list.len(), 4);
    let tv = list.iter().find(|d| d.name.ends_with("TV")).unwrap();
    api.revoke_device(&resumed, tv, &attempt).unwrap();
    let remaining = api.other_devices(&resumed).unwrap();
    assert_eq!(remaining.len(), 3);
    assert!(!remaining.contains(tv));
    assert_eq!(
        remaining.iter().filter(|d| d.name.ends_with("TV")).count(),
        1
    );

    let body = json!({"username":"viewer","role":"user","password":pw}).to_string();
    api.send(
        &hub,
        "POST",
        "/api/users",
        Some(resumed.bearer()),
        Some(&body),
    )
    .expect("create operator");
    let viewer = api
        .sign_in(&hub, "viewer", &pw, Mode::Remember, &attempt)
        .expect("remember operator");
    assert_eq!(viewer.role(), "user");
    assert!(
        viewer.profile().is_some(),
        "remember operator {:?}",
        viewer.notice
    );
    assert!(api.restore(&hub, None, &attempt).unwrap().is_none());
    let active = api
        .restore(&hub, viewer.profile(), &attempt)
        .unwrap()
        .expect("specific profile");
    assert_eq!(active.role(), "user");
    assert!(api.other_devices(&active).unwrap().is_empty());
    assert_eq!(pipe.ws(viewer.bearer()), 101);
    api.sign_out(&viewer).expect("operator signs out");
    assert_ne!(pipe.ws(viewer.bearer()), 101);

    for path in ["/api/plugins", "/api/rf/status"] {
        let code = pipe
            .exchange(PEER, "GET", path, Some(resumed.bearer()), None)
            .unwrap()
            .0;
        assert_eq!(code, 200, "{path}");
    }
    // A second client is revoked from Setup. Its next restore must drop the
    // rejected credential without asking for a password or replaying a command.
    let other = Accounts {
        app: App::Companion,
        wire: &pipe,
        vault: &vault,
    };
    let desktop = other
        .sign_in(&hub, "admin", &pw, Mode::Remember, &attempt)
        .unwrap();
    assert!(desktop.profile().is_some());
    let grant = api
        .other_devices(&resumed)
        .unwrap()
        .into_iter()
        .find(|d| d.name.starts_with("Harmony-NG Companion"))
        .unwrap();
    api.revoke_device(&resumed, &grant, &attempt).unwrap();
    assert!(matches!(
        other.restore(&hub, None, &attempt),
        Err(Error::Revoked)
    ));
    assert!(other.profiles().unwrap().is_empty());
    assert_ne!(pipe.ws(desktop.bearer()), 101);

    api.sign_out(&resumed).unwrap();
    assert!(api.restore(&hub, None, &attempt).unwrap().is_none());
    assert_ne!(pipe.ws(resumed.bearer()), 101);
    let once = api
        .sign_in(&hub, "admin", &pw, Mode::Once, &attempt)
        .expect("one time admin");
    assert!(once.profile().is_none());
    assert_eq!(pipe.ws(once.bearer()), 101);
    api.sign_out(&once).unwrap();
    assert_ne!(pipe.ws(once.bearer()), 101);
    assert!(matches!(
        api.sign_in(&hub, "admin", "wrong fixture", Mode::Once, &attempt),
        Err(Error::Rejected)
    ));
}
