#!/usr/bin/env python3
"""tools/install_hub.py against a fake Hub: the tools it runs, ssh and the web UI are replaced.

- every step: happy path, failure path, skip on resume (a Hub already rooted, or on 6.18);
- the order rule: no tool that writes to the Hub after the root runs before a verified backup;
- every line of --json against docs/INSTALL_HUB_EVENTS.md (schema check), result last;
- prompts: answers, wrong answers ignored, cancel, end of input, --yes, the host key, the tools' own
  questions (a real child process: its stdin carries only their answers);
- redaction: no Wi-Fi password, key, unit id or serial in any output; replies cut at 2 KiB;
- Ctrl+C ends with a result; stdout carries only JSON, also for what the tools print;
- a Hub on USB that runs Harmony-NG: SSH on its USB network or its Wi-Fi, its key sent over USB.
- the Hubs on the network: offered without an address, a Harmony-NG one updated over SSH, a stock one
  installed at its address, a Harmony-NG Hub SSH does not let in, --discover.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import re
import pathlib
import signal
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import install_hub as ih  # noqa: E402
from test_progress import COUNTS, check_counts  # noqa: E402
from test_uncut import slow_to_end  # noqa: E402
from wait_helpers import wait_for  # noqa: E402

IP = "10.0.0.5"
USB_IP = ih.root_hub_usb.USB_NETWORK_HUB
PASSWORD = "S3cr3t!pw-wifi"
STOCK_REL, K6_REL = "2.6.31-g89d565c", "6.18.2-harmony"
PUBKEY = ["--pubkey", "/k/id.pub"]   # SSH_KEY of the tests: the root tools authorize its .pub
HOST_KEY_ERR = "@@@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @@@\nHost key verification failed.\n"

STEP_STATUS = {"start", "progress", "done", "skipped", "failed"}
PROMPT_KINDS = {"text", "secret", "choice", "confirm"}
LOG_LEVELS = {"info", "warn", "error", "debug"}
SOURCES = {"tool", "usb", "ssh", "hub", "http", "lan"}
RESULT_STATUS = {"ok", "failed", "cancelled"}
KEY = re.compile(r"[a-z0-9_]+\.[a-z0-9_]+")
# a message key of the script: a step id, or a kind of text
SCRIPT_KEY = re.compile(r"(?:detect|wifi|root|backup|kernel6|deploy|verify|prompt|error|hint|stop)\.[a-z0-9_]+")
MADE: set[str] = set()   # the message keys the tests made the script produce
RAN: set[type] = set()   # the test classes that ran (the key check needs them all)


REAL_TEXT = ih.text


def made_text(key, template, **params):
    MADE.add(key)
    return REAL_TEXT(key, template, **params)


def setUpModule():
    ih.text = made_text   # not a mock.patch: the tests stop all of theirs


def tearDownModule():
    """Every message key of the script is made by a test, when the whole module ran"""
    ih.text = REAL_TEXT
    cases = {c for c in globals().values() if isinstance(c, type) and issubclass(c, Case)
             and unittest.defaultTestLoader.getTestCaseNames(c)}
    if RAN >= cases:
        missing = sorted(script_keys() - MADE)
        assert not missing, f"message keys no test makes: {missing}"


def script_keys() -> set[str]:
    """Every message key in install_hub.py"""
    import ast
    tree = ast.parse((REPO_DIR / "tools/install_hub.py").read_text())
    return {n.value for n in ast.walk(tree) if isinstance(n, ast.Constant) and isinstance(n.value, str)
            and SCRIPT_KEY.fullmatch(n.value)}


class Case(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        RAN.add(cls)


def check_keyed(obj: dict, prefix: str = "") -> None:
    """The message key and params a window translates by: params only with a key; a param is text, a
    number or a message itself"""
    key, params = obj.get(f"{prefix}key"), obj.get(f"{prefix}params")
    assert key is None or KEY.fullmatch(key), obj
    if key:
        MADE.add(key)
    assert params is None or (key is not None and isinstance(params, dict) and params), obj
    for value in (params or {}).values():
        if isinstance(value, dict):
            assert set(value) <= {"key", "params"} and "key" in value, obj
            check_keyed(value)
        else:
            assert isinstance(value, (str, int)), obj


def check_event(obj: dict) -> None:
    """One event of docs/INSTALL_HUB_EVENTS.md, or AssertionError"""
    assert obj.get("v") == 1, obj
    t = obj.get("type")

    def keys(required: set, optional: set = frozenset()):
        have = set(obj) - {"v", "type"}
        assert required <= have <= required | optional, (t, sorted(have))

    def text(name):
        assert isinstance(obj[name], str), (name, obj)

    if t == "step":
        keys({"id", "status", "message", "key"}, {"percent", "params", "uncut", *COUNTS})
        assert obj["id"] in ih.STEPS and obj["status"] in STEP_STATUS, obj
        text("message"), check_keyed(obj)
        if "percent" in obj:
            assert obj["status"] == "progress" and isinstance(obj["percent"], int) and 0 <= obj["percent"] <= 100
        if "uncut" in obj:
            assert obj["status"] == "progress" and obj["uncut"] is True, obj
        check_counts(obj)
    elif t == "prompt":
        keys({"id", "kind", "label"}, {"choices", "default", "key", "params"})
        assert obj["kind"] in PROMPT_KINDS, obj
        text("id"), text("label"), check_keyed(obj)
        assert "key" in obj or obj["id"] == "tool_confirm", obj   # only a tool's unknown question has no key
        if obj["kind"] == "choice":
            assert obj["choices"] and all({"value", "label", "key"} <= set(c) <= {"value", "label", "key", "params"}
                                          for c in obj["choices"]), obj
            for c in obj["choices"]:
                check_keyed(c)
        else:
            assert "choices" not in obj, obj
        if "default" in obj:   # typed by kind; never for a secret
            d = obj["default"]
            assert {"confirm": isinstance(d, bool), "text": isinstance(d, str), "secret": False,
                    "choice": d in [c["value"] for c in obj.get("choices", [])]}[obj["kind"]], obj
    elif t == "log":
        keys({"level", "message"}, {"source"})
        assert obj["level"] in LOG_LEVELS and obj.get("source", "tool") in SOURCES, obj
        text("message")
    elif t == "hub":   # --discover only
        keys({"kind", "address", "name"}, {"version"})
        assert obj["kind"] in ("ng", "stock") and all(isinstance(v, str) and v for v in list(obj.values())[2:]), obj
    elif t == "result":
        keys({"status"}, {"hub", "backup", "rollback", "error"})
        assert obj.get("rollback", "none") == "none", obj
        assert obj["status"] in RESULT_STATUS, obj
        if "hub" in obj:   # with any status once the address is known; web_ui only when installed
            assert set(obj["hub"]) <= {"address", "web_ui"} and "address" in obj["hub"], obj
            assert ("web_ui" in obj["hub"]) == (obj["status"] == "ok"), obj
            if "web_ui" in obj["hub"]:
                assert obj["hub"]["web_ui"].startswith("http://") and obj["hub"]["web_ui"].endswith("/app/")
        if obj["status"] == "ok":
            assert "hub" in obj, obj
        if "error" in obj:
            error = obj["error"]
            assert {"step", "code", "message", "hint", "key", "hint_key"} <= set(error) <= \
                {"step", "code", "message", "hint", "key", "params", "hint_key", "hint_params"}, obj
            assert all(isinstance(error[k], str) for k in ("step", "code", "message", "hint")), obj
            assert error["step"] in ih.STEPS, obj
            check_keyed(error), check_keyed(error, "hint_")
        if "backup" in obj:
            text("backup")
        assert (obj["status"] == "ok") == ("error" not in obj), obj
    else:
        raise AssertionError(f"unknown type: {obj}")


class FakeHub:
    """What the Hub is, and what the tools do to it"""

    def __init__(self, backups: pathlib.Path):
        self.backups = backups
        self.rooted = False
        self.rel = STOCK_REL
        self.daemon = False
        self.web = True
        self.host_key_changed = False
        self.root_rc = 0
        self.root_backup = True          # the root tool takes the stock backup
        self.backup_only_works = True
        self.backup_only_out = ""        # what the root tool prints with --backup-only
        self.backup_empty = False        # the backups the tools write have no entries
        self.kernel6_rc = 0
        self.kernel6_nothing = False
        self.uboot_ng_refused = False
        self.kernel6_relocated: str | None = None
        self.deploy_rc = 0
        self.deploy_starts_daemon = True
        self.ssh_after_root = True
        self.interrupt_in: str | None = None
        self.extra_output = ""
        self.ng_data = False             # Harmony-NG 3.x on the stock kernel (/data/harmony)
        self.mtd = ""                    # /proc/mtd
        self.key_dir: pathlib.Path | None = None   # the root tool makes its owner key there
        self.ssh_down_after_deploy = False
        self.deploy_output = ""
        self.ssh_keys: list = []         # the key of each ssh call
        self.reachable = {IP}            # where SSH reaches the Hub from this computer
        self.usb: dict[str, str] = {"connect_status": "connected", "ip_address": IP}   # its Wi-Fi status over USB
        self.usb_key_rc = 0              # set_wifi_usb.py --ssh-key
        self.ssh_after_usb_key = True
        self.port_checks: list = []      # (address, wait) of each SSH port check
        self.found: list = []            # the Hubs the network search finds
        self.searches = 0
        self.ng_at: ih.hub_discovery.FoundHub | None = None   # the Harmony-NG Hub that answers mDNS at IP
        self.ng_asked: list = []         # the addresses asked whether they are a Harmony-NG Hub
        self.plugins: list = []          # GET /api/plugins "plugins"
        self.pull_fails: set = set()     # plugin ids POST /api/plugins/pull fails for
        self.pull_late: set = set()      # plugin ids whose pull outlasts wget, then finishes on the Hub
        self.list_fails = False          # GET /api/plugins does not answer
        self.list_fails_after_pull = False  # it answers until the first pull, then no more
        self.pulled: list = []           # (id, ssh timeout) of each pull

    def harmony_ng_on_usb(self, key: bool, usb_network: bool = True, wifi_ip: str = "") -> None:
        """A Hub that runs Harmony-NG on the 6.18 system, on USB; root logs in when it has the key"""
        self.rel = K6_REL
        self.rooted = key
        self.reachable = {USB_IP} if usb_network else set()
        if wifi_ip:
            self.reachable.add(wifi_ip)
        self.usb = {"connect_status": "connected" if wifi_ip else "inactive", "ip_address": wifi_ip or "0.0.0.0",
                    "password": "", "firmware": "harmony-ng"}

    def write_backup(self) -> None:
        self.backups.mkdir(parents=True, exist_ok=True)
        path = self.backups / f"stock_hub_backup_{len(list(self.backups.glob('*.tar'))):04d}.tar"
        with tarfile.open(path, "w") as tar:
            if self.backup_empty:
                return
            info = tarfile.TarInfo("data/x")
            info.size = 3
            tar.addfile(info, io.BytesIO(b"abc"))


class FakeInstaller(ih.Installer):
    def __init__(self, ui, args, hub: FakeHub, timeline: list):
        super().__init__(ui, args)
        self.hub = hub
        self.timeline = timeline
        self.calls: list[tuple[str, list[str], dict | None]] = []

    def run_tool(self, script, argv, env=None):
        name = script.name
        self.calls.append((name, list(argv), env))
        self.timeline.append(("tool", name, "--backup-only" in argv))
        h = self.hub
        if h.interrupt_in == name:
            raise KeyboardInterrupt
        if name in ("root_hub_usb.py", "root_hub_lan.py") and "--backup-only" in argv:
            if h.backup_only_works:
                h.write_backup()
            return 0, h.backup_only_out
        if name in ("root_hub_usb.py", "root_hub_lan.py"):
            if h.root_rc:
                return h.root_rc, "[-] Error\n"
            h.rooted = h.ssh_after_root
            if h.key_dir:
                (h.key_dir / "harmony_owner_ed25519").write_text("key")
            if h.root_backup:
                h.write_backup()
            return 0, f"[+] SUCCESS\n    Connect: ssh -i ~/.ssh/k root@{IP}\n{h.extra_output}"
        if name == "set_wifi_usb.py":
            if h.usb_key_rc:
                return h.usb_key_rc, "[-] The Hub refused the SSH key\n"
            h.rooted = h.ssh_after_usb_key
            return 0, "[+] SSH public key installed on Hub.\n"
        if name == "install_kernel6.py":
            if h.kernel6_rc:
                return h.kernel6_rc, ""
            h.rel = K6_REL
            out = "nothing to write\n" if h.kernel6_nothing else "=== Done ===\n"
            if "--uboot-ng" in argv:
                out += "=== U-Boot-NG (USB recovery bootloader) ===\n"
                if h.uboot_ng_refused:
                    out += ("[!] U-Boot-NG was not installed (nothing was written; the reason is above). The Hub "
                            "runs on as before; the rest of the install goes on.\n")
            if h.kernel6_relocated:
                out += f"HUB_RELOCATED_IP={h.kernel6_relocated}\n"
            return 0, out
        if name == "deploy_hub.py":
            if h.deploy_rc:
                return h.deploy_rc, ""
            h.daemon = h.deploy_starts_daemon
            h.rooted = not h.ssh_down_after_deploy
            return 0, h.deploy_output
        raise AssertionError(name)

    def ssh(self, command, timeout=30):
        h = self.hub
        self.ui.debug("ssh", f"$ {command}")
        if h.host_key_changed:
            return subprocess.CompletedProcess([], 255, "", HOST_KEY_ERR)
        h.ssh_keys.append(self.key)
        if not h.rooted or self.ip not in h.reachable:
            return subprocess.CompletedProcess([], 255, "", "Connection refused")
        if command == ih.PROBE:
            return subprocess.CompletedProcess([], 0, h.rel + "\n" + ("harmony-ng\n" if h.ng_data else "") + h.mtd, "")
        if command == "pidof hub_daemon":
            return subprocess.CompletedProcess([], 0, "123\n" if h.daemon else "", "")
        if command == f"wget -q -T 10 -O - {ih.PLUGIN_API}":
            if h.list_fails:
                return subprocess.CompletedProcess([], 1, "", "")
            return subprocess.CompletedProcess([], 0, json.dumps({"ok": True, "plugins": h.plugins}), "")
        if command.startswith("wget ") and command.endswith(f" {ih.PLUGIN_API}/pull"):
            pid = json.loads(re.search(r"--post-data '([^']*)'", command).group(1))["id"]
            h.pulled.append((pid, timeout))
            h.list_fails = h.list_fails or h.list_fails_after_pull
            if pid not in h.pull_fails:
                for p in h.plugins:
                    if p["id"] == pid:
                        p["compatible"] = True
            return subprocess.CompletedProcess([], 1 if pid in h.pull_fails | h.pull_late else 0, "", "")
        raise AssertionError(command)

    def web_ui_answers(self):
        return self.hub.web

    def usb_status(self):
        self.timeline.append(("usb",))
        return dict(self.hub.usb)

    def ssh_port_answers(self, ip, wait):
        self.hub.port_checks.append((ip, wait))
        return ip in self.hub.reachable

    def find_hubs(self):
        self.hub.searches += 1
        self.timeline.append(("search",))
        return self.hub.found

    def ng_hub(self):
        self.hub.ng_asked.append(self.ip)
        return self.hub.ng_at if self.ip == IP else None


class EventSink(io.StringIO):
    """Collects --json lines; each is parsed and checked as it is written"""

    def __init__(self, timeline: list):
        super().__init__()
        self.timeline = timeline
        self.events: list[dict] = []

    def write(self, s):
        for line in s.splitlines():
            obj = json.loads(line)
            check_event(obj)
            self.events.append(obj)
            self.timeline.append(("event", obj))
        return super().write(s)


class Base(Case):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)
        backups = self.tmp / "backups"
        patcher = mock.patch.dict(os.environ, {"HNG_BACKUP_DIR": str(backups), "SSH_KEY": "/k/id"})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.reset = mock.patch.object(ih.ssh_hostkeys, "reset_host").start()
        self.addCleanup(mock.patch.stopall)
        self.hub = FakeHub(backups)
        self.timeline: list = []
        self.answers: list[dict] = []

    def run_json(self, *argv, answers=None):
        args = ih.parse_args(["--json", *argv])
        self.out = EventSink(self.timeline)
        self.err = io.StringIO()
        inp = io.StringIO("".join(json.dumps(a) + "\n" for a in (answers or [])))
        ui = ih.Ui(True, out=self.out, err=self.err, inp=inp, assume_yes=args.yes)
        self.inst = FakeInstaller(ui, args, self.hub, self.timeline)
        rc = ih.install(ui, self.inst)
        self.events = self.out.events
        self.assertEqual(self.events[-1]["type"], "result", "the result is the last line")
        self.assertEqual(sum(e["type"] == "result" for e in self.events), 1)
        self.assertEqual(rc == 0, self.events[-1]["status"] == "ok", "exit code 0 only for ok")
        hint = self.events[-1].get("error", {}).get("hint", "")
        self.assertNotRegex(hint, r"(^|\s|\()--[a-z]|install_hub\.py", "the window takes no options")
        return rc

    def run_text(self, *argv, inputs=()):
        args = ih.parse_args(list(argv))
        out, err = io.StringIO(), io.StringIO()
        ui = ih.Ui(False, args.verbose, out=out, err=err, assume_yes=args.yes)
        self.inst = FakeInstaller(ui, args, self.hub, self.timeline)
        with mock.patch("builtins.input", side_effect=list(inputs)):
            rc = ih.install(ui, self.inst)
        for hint in re.findall(r"Hint: (.*)", out.getvalue()):
            if "install_hub.py" in hint and self.inst.ip:
                self.assertIn(f"install_hub.py --hub-ip {self.inst.ip}", hint, "a new run needs the address")
        return rc, out.getvalue(), err.getvalue()

    @property
    def result(self):
        return self.events[-1]

    def final_status(self) -> dict[str, str]:
        """The last status of each step"""
        st: dict[str, str] = {}
        for e in self.events:
            if e["type"] == "step":
                st[e["id"]] = e["status"]
        return st

    def tools(self) -> list[str]:
        return [c[0] for c in self.inst.calls]

    def prompts(self) -> list[str]:
        return [e["id"] for e in self.events if e["type"] == "prompt"]


# A fresh stock Hub on USB, with its Wi-Fi already set
USB_ANSWERS = [{"id": "method", "value": "usb"}, {"id": "wifi_setup", "value": False},
               {"id": "battery", "value": True}]


class SkippedStockBackup(Base):
    """Issue #805 section 8.4: --no-backup reaches the root tools, which ask first (the stock backup is the
    only way back to Logitech's firmware); a skipped one ends in rollback "none" and the install goes on"""

    def test_root_without_the_stock_backup(self):
        self.hub.root_backup = False
        self.hub.extra_output = ih.backup_skip.SKIPPED_NONE + "\n"
        self.assertEqual(self.run_json("--no-backup", "--no-backup-without-rollback", answers=USB_ANSWERS), 0)
        self.assertEqual(self.inst.calls[0][1][-2:], ["--no-backup", "--no-backup-without-rollback"])
        self.assertEqual(self.tools(), ["root_hub_usb.py", "install_kernel6.py", "deploy_hub.py"])
        step = [e for e in self.events if e["type"] == "step" and e["id"] == "backup"][-1]
        self.assertEqual((step["status"], step["key"]), ("skipped", "backup.skipped_none"))
        self.assertEqual(self.result["rollback"], "none")
        self.assertNotIn("backup", self.result)

    def test_a_failure_after_the_skip_says_it_too(self):
        self.hub.root_backup, self.hub.deploy_rc = False, 1
        self.hub.extra_output = ih.backup_skip.SKIPPED_NONE + "\n"
        self.assertEqual(self.run_json("--no-backup", answers=USB_ANSWERS), 1)
        self.assertEqual(self.result["rollback"], "none")

    def test_rooted_hub_without_the_backup_only_run(self):
        self.hub.rooted = True
        self.hub.backup_only_works = False
        self.hub.backup_only_out = ih.backup_skip.SKIPPED_NONE + "\n"
        self.run_json("--hub-ip", IP, "--no-backup", answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.inst.calls[0][1], ["--backup-only", "--hub-ip", IP, *PUBKEY, "--no-backup"])
        self.assertEqual(self.final_status()["backup"], "skipped")
        self.assertEqual(self.result["rollback"], "none")

    def test_lan_root_gets_it_too(self):
        self.run_json("--method", "lan", "--hub-ip", IP, "--no-backup", answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.inst.calls[0][1], [IP, "--no-shell", *PUBKEY, "--no-backup"])

    def test_a_backup_taken_all_the_same_is_kept(self):
        """The root tool took it (the user said no to going without): no lost rollback"""
        self.run_json("--no-backup", answers=USB_ANSWERS)
        self.assertEqual(self.final_status()["backup"], "done")
        self.assertNotIn("rollback", self.result)

    def test_text_mode_says_there_is_no_way_back(self):
        self.hub.root_backup = False
        self.hub.extra_output = ih.backup_skip.SKIPPED_NONE + "\n"
        rc, out, _ = self.run_text("--method", "usb", "--no-backup", "--yes")
        self.assertEqual(rc, 0, out)
        self.assertIn("no way back to Logitech's firmware", out)


class HappyPaths(Base):
    def test_usb_fresh_hub_runs_every_step_in_order(self):
        self.assertEqual(self.run_json(answers=USB_ANSWERS), 0)
        self.assertEqual(self.tools(), ["root_hub_usb.py", "install_kernel6.py", "deploy_hub.py"])
        self.assertEqual(self.final_status(), {"detect": "done", "wifi": "skipped", "root": "done", "backup": "done",
                                               "kernel6": "done", "deploy": "done", "verify": "done"})
        order = [e["id"] for e in self.events if e["type"] == "step"]
        self.assertEqual(sorted(set(order), key=order.index), list(ih.STEPS), "steps come in the contract's order")
        self.assertEqual(self.result["hub"], {"address": IP, "web_ui": f"http://{IP}:8089/app/"})
        self.assertTrue(self.result["backup"].endswith(".tar"))
        k6 = self.inst.calls[1][1]
        self.assertEqual(k6[:3], [IP, "--no-deploy", "--yes"])
        self.assertNotIn("--skip-fw-check", self.inst.calls[0][1], "the firmware check runs (its question is a prompt)")
        self.assertEqual(self.inst.calls[2][1], [IP, "--skip-kernel-check", "--key", "/k/id", "--password-stdin"],
                         "kernel6 compared the system already; same key; no console for a password")
        self.assertIn("--password-stdin", self.inst.calls[0][1])

    def test_stock_commands_left_out_is_a_warning(self):
        """The deploy's line on the stock commands the import left out, and where their list is
        kept, becomes a warning of its own: with --json the deploy's output is only debug lines"""
        kept = "/b/migration_report_hub_20261220_120000/migration_dropped.json"
        self.hub.deploy_output = f"[+] Stock configurations converted\n[!] Stock commands left out: 3, listed in {kept}\n"
        self.assertEqual(self.run_json(answers=USB_ANSWERS), 0)
        warns = [e["message"] for e in self.events if e["type"] == "log" and e["level"] == "warn"]
        self.assertIn(f"Stock commands left out: 3, listed in {kept}", warns)

    def test_start_fresh_goes_to_the_deploy(self):
        self.run_json("--start-fresh", answers=USB_ANSWERS)
        deploy = next(argv for name, argv, _ in self.inst.calls if name == "deploy_hub.py")
        self.assertIn("--start-fresh", deploy)
        self.assertNotIn("--start-fresh", self.inst.calls[1][1], "kernel6 runs with --no-deploy")

    def test_lan_hub(self):
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": IP}, {"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[0][:2], ("root_hub_lan.py", [IP, "--no-shell", *PUBKEY]))
        self.assertEqual(self.final_status()["wifi"], "skipped")

    def test_wifi_password_goes_through_the_environment_only(self):
        self.run_json("--wifi-ssid", "Home", answers=[{"id": "method", "value": "usb"},
                                                      {"id": "wifi_password", "value": PASSWORD},
                                                      {"id": "battery", "value": True}])
        name, argv, env = self.inst.calls[0]
        self.assertEqual(argv[argv.index("--wifi-ssid") + 1], "Home")
        self.assertNotIn(PASSWORD, " ".join(argv))
        self.assertEqual(env, {"HARMONY_WIFI_PASS": PASSWORD})
        self.assertIn(PASSWORD, self.inst.ui.secrets, "redacted from everything shown afterwards")
        self.assertEqual(self.final_status()["wifi"], "done")
        self.assertEqual(self.prompts(), ["method", "wifi_password", "battery"])

    def test_wifi_setup_asked_when_no_ssid(self):
        self.run_json(answers=[{"id": "method", "value": "usb"}, {"id": "wifi_setup", "value": True},
                               {"id": "wifi_ssid", "value": "Home"}, {"id": "wifi_password", "value": PASSWORD},
                               {"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[0][2], {"HARMONY_WIFI_PASS": PASSWORD})

    def test_backup_only_when_the_root_tool_took_none(self):
        self.hub.root_backup = False
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[1][:2], ("root_hub_usb.py", ["--backup-only", "--hub-ip", IP, *PUBKEY]))

    def test_lan_backup_only_uses_the_lan_tool(self):
        self.hub.root_backup = False
        self.run_json("--method", "lan", "--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[1][:2], ("root_hub_lan.py", [IP, "--backup-only", *PUBKEY]))

    def test_root_address_wins_over_hub_ip(self):
        self.run_json("--hub-ip", "10.0.0.9", answers=USB_ANSWERS)
        self.assertEqual(self.result["hub"]["address"], IP)
        self.assertEqual(self.inst.calls[0][1][:2], ["--hub-ip", "10.0.0.9"])

    def test_first_install_logs_in_with_the_key_the_root_made(self):
        home = self.tmp / "home"
        (home / ".ssh").mkdir(parents=True)
        self.hub.key_dir = home / ".ssh"
        key = str(home / ".ssh" / "harmony_owner_ed25519")
        with mock.patch.dict(os.environ, {"HOME": home.as_posix()}):
            del os.environ["SSH_KEY"]
            self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.hub.ssh_keys[0], key)
        self.assertEqual(self.inst.calls[1][1][-2:], ["--key", key])
        self.assertEqual(self.inst.calls[2][1][2:4], ["--key", key])
        self.assertNotIn("--pubkey", self.inst.calls[0][1], "no key chosen: the root tool picks its own")

    def test_key_reaches_the_root_tools(self):
        for argv, tool in ((["--method", "usb"], "root_hub_usb.py"), (["--method", "lan", "--hub-ip", IP], "root_hub_lan.py")):
            with self.subTest(tool):
                self.hub = FakeHub(self.hub.backups)
                self.hub.root_backup = False
                self.run_json(*argv, "--key", "/u/my_key", answers=[{"id": "wifi_setup", "value": False},
                                                                     {"id": "battery", "value": True}])
                (root, root_argv, _), (backup, backup_argv, _) = self.inst.calls[:2]
                self.assertEqual((root, backup), (tool, tool))
                self.assertIn("--backup-only", backup_argv)
                for a in (root_argv, backup_argv):
                    self.assertEqual(a[a.index("--pubkey") + 1], "/u/my_key.pub")
                self.assertEqual(self.inst.calls[3][1][2:4], ["--key", "/u/my_key"])

    def test_battery_question_names_what_goes_from_cache(self):
        """and the key says which note it is, for the window's own words"""
        for rel, mtd, note, key in ((STOCK_REL, "", "Everything in /cache goes", "prompt.battery_stock"),
                                    (K6_REL, 'mtd5: 01000000 00020000 "cache"\n', "except the boot flags",
                                     "prompt.battery_old_layout"),
                                    (K6_REL, "", None, "prompt.battery")):
            with self.subTest(note):
                self.hub = FakeHub(self.hub.backups)
                self.hub.rooted, self.hub.rel, self.hub.mtd = True, rel, mtd
                self.run_json("--hub-ip", IP, answers=[{"id": "battery", "cancel": True}])
                prompt = next(e for e in self.events if e.get("id") == "battery")
                label = prompt["label"]
                self.assertTrue(label.startswith("Is the Hub powered"))
                self.assertEqual(prompt["key"], key)
                if note:
                    self.assertIn(note, label)
                    self.assertIn(note, prompt["params"]["note"])
                else:
                    self.assertNotIn("/cache", label)
                    self.assertNotIn("params", prompt)

    def test_yes_answers_the_battery_question(self):
        self.run_json("--yes", answers=USB_ANSWERS[:1])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.prompts(), ["method"], "--yes: battery yes, Wi-Fi kept")


class Resume(Base):
    def test_rooted_stock_hub_skips_wifi_and_root_and_takes_the_backup(self):
        self.hub.rooted = True
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.final_status(), {"detect": "done", "wifi": "skipped", "root": "skipped", "backup": "done",
                                               "kernel6": "done", "deploy": "done", "verify": "done"})
        self.assertEqual(self.tools(), ["root_hub_usb.py", "install_kernel6.py", "deploy_hub.py"])
        self.assertIn("--backup-only", self.inst.calls[0][1], "a rooted Hub is never rooted again")

    def test_rooted_lan_hub_backup_uses_the_lan_tool(self):
        self.hub.rooted = True
        self.run_json("--hub-ip", IP, "--method", "lan", answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        # found over SSH: --backup-only of the USB tool logs in over SSH only, as the LAN tool's does
        self.assertEqual(self.inst.calls[0][0], "root_hub_usb.py")

    def test_hub_on_6_18_skips_up_to_the_backup(self):
        self.hub.rooted, self.hub.rel, self.hub.kernel6_nothing = True, K6_REL, True
        self.hub.write_backup()
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.final_status(), {"detect": "done", "wifi": "skipped", "root": "skipped",
                                               "backup": "skipped", "kernel6": "skipped", "deploy": "done",
                                               "verify": "done"})
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"])

    def test_no_kernel6_on_6_18_skips_it(self):
        self.hub.rooted, self.hub.rel = True, K6_REL
        self.hub.write_backup()
        self.run_json("--hub-ip", IP, "--no-kernel6")
        self.assertEqual(self.final_status()["kernel6"], "skipped")
        self.assertEqual(self.tools(), ["deploy_hub.py"])
        self.assertEqual(self.prompts(), [], "nothing is asked")

    def test_6_18_hub_without_a_stock_backup_warns(self):
        self.hub.rooted, self.hub.rel = True, K6_REL
        self.run_json("--hub-ip", IP, "--no-kernel6")
        self.assertTrue(any(e["type"] == "log" and e["level"] == "warn" and "No stock backup" in e["message"]
                            and "source" not in e
                            for e in self.events))
        self.assertEqual(self.result["status"], "ok")

    def test_rooted_stock_hub_with_a_backup_keeps_it(self):
        self.hub.rooted = True
        self.hub.write_backup()
        earlier = next(self.hub.backups.glob("*.tar"))
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.final_status()["backup"], "skipped")
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"], "no new backup of a changed Hub")
        self.assertEqual(self.result["backup"], str(earlier))
        self.assertTrue(any(e["type"] == "log" and e["level"] == "warn" and str(earlier) in e["message"]
                            for e in self.events), "the warning names the archive kept")

    def test_kernel6_relocation_logs_moved_and_updates_ip(self):
        moved_ip = "10.0.0.99"
        self.hub.rooted = True
        self.hub.write_backup()
        self.hub.kernel6_relocated = moved_ip
        self.hub.reachable.add(moved_ip)
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.result["hub"]["address"], moved_ip)
        self.assertTrue(any(e["type"] == "log" and e["level"] == "info"
                            and f"moved from {IP} to {moved_ip}" in e["message"]
                            for e in self.events))
        deploy_calls = [c for c in self.inst.calls if c[0] == "deploy_hub.py"]
        self.assertEqual(len(deploy_calls), 1)
        self.assertIn(moved_ip, deploy_calls[0][1])

    def test_uboot_ng_only_when_asked(self):
        self.hub.rooted = True
        self.hub.write_backup()
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertNotIn("--uboot-ng", self.inst.calls[0][1])
        self.hub.kernel6_nothing = True
        self.run_json("--hub-ip", IP, "--uboot-ng", answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[0][0], "install_kernel6.py")
        self.assertIn("--uboot-ng", self.inst.calls[0][1])
        done = [e for e in self.events if e["type"] == "step" and e["id"] == "kernel6"][-1]
        self.assertEqual(done["status"], "done", "U-Boot-NG written although kernel and root were current")
        self.assertEqual(done["key"], "kernel6.uboot_ng")

    def test_a_refused_uboot_ng_still_deploys(self):
        """U-Boot-NG is optional: refused with nothing written (a Pro, no room), Harmony-NG is
        installed all the same, with a warning"""
        self.hub.rooted = True
        self.hub.write_backup()
        self.hub.uboot_ng_refused = True
        self.run_json("--hub-ip", IP, "--uboot-ng", answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"])
        done = [e for e in self.events if e["type"] == "step" and e["id"] == "kernel6"][-1]
        self.assertEqual(done["key"], "kernel6.uboot_ng_refused")
        self.assertTrue(any(e["type"] == "log" and e["level"] == "warn" and "U-Boot-NG" in e["message"]
                            for e in self.events))

    def test_uboot_ng_needs_the_kernel6_step(self):
        with self.assertRaises(SystemExit), mock.patch("sys.stderr", io.StringIO()):
            ih.parse_args(["--uboot-ng", "--no-kernel6"])

    def test_harmony_ng_3_on_the_stock_kernel_upgrades(self):
        self.hub.rooted, self.hub.ng_data = True, True
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.final_status()["backup"], "skipped")
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"], "no --backup-only: it refuses")
        self.assertTrue(any(e["type"] == "log" and "No stock backup" in e["message"] for e in self.events))
        self.assertIn("Harmony-NG 3.x", [e for e in self.events if e["type"] == "step"][1]["message"])

    def test_backups_from_before_the_run_do_not_count(self):
        self.hub.write_backup()
        self.hub.root_backup = self.hub.backup_only_works = False
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["error"]["code"], "backup_failed", "the run rooted the Hub: its own backup")

    def test_a_new_backup_counts_whatever_its_time(self):
        self.hub.write_backup()
        os.utime(next(self.hub.backups.glob("*.tar")), (2_000_000_000, 2_000_000_000))
        self.hub.root_backup = False
        real = self.hub.write_backup
        self.hub.write_backup = lambda: (real(), [os.utime(p, (1, 1)) for p in self.hub.backups.glob("*0001.tar")])
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertTrue(self.result["backup"].endswith("0001.tar"), "a coarse or FAT clock dates it earlier")

    def test_typed_lan_address_of_a_rooted_hub_skips_the_root(self):
        self.hub.rooted = True
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": IP}, {"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.final_status()["root"], "skipped")
        self.assertNotIn("root_hub_lan.py", self.tools())

    def test_hint_names_the_address_learned_from_the_root(self):
        self.hub.kernel6_rc = 1
        rc, out, _ = self.run_text("--method", "usb", inputs=["n", "y"])
        self.assertIn(f"do not restart the Hub and run install_hub.py --hub-ip {IP} again at once", out)
        self.hub = FakeHub(self.hub.backups)
        self.hub.root_rc = 1
        rc, out, _ = self.run_text("--method", "usb", inputs=["n"])
        self.assertIn("Hint: Fix the cause it names, then run install_hub.py again.", out, "no address known: none named")
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["error"]["hint"], "Fix the cause it names, then run the install again.")

    def test_battery_cancel_is_not_a_kernel_write(self):
        self.run_json(answers=USB_ANSWERS[:2] + [{"id": "battery", "value": False}])
        self.assertNotIn("restart", self.result["error"]["hint"])


class Failures(Base):
    def assert_failed(self, step, code, not_run=()):
        self.assertEqual(self.result["status"], "failed")
        self.assertEqual((self.result["error"]["step"], self.result["error"]["code"]), (step, code))
        self.assertEqual(self.final_status()[step], "failed")
        self.assertTrue(self.result["error"]["hint"])
        for tool in not_run:
            self.assertNotIn(tool, self.tools())

    def test_root_fails(self):
        self.hub.root_rc = 1
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("root", "root_failed", ("install_kernel6.py", "deploy_hub.py"))

    def test_no_ssh_after_the_root(self):
        self.hub.ssh_after_root = False
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("root", "no_ssh", ("install_kernel6.py", "deploy_hub.py"))

    def test_backup_fails_and_nothing_more_is_written(self):
        self.hub.root_backup = self.hub.backup_only_works = False
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("backup", "backup_failed", ("install_kernel6.py", "deploy_hub.py"))
        self.assertNotIn("battery", self.prompts())

    def test_empty_backup_is_not_a_backup(self):
        self.hub.backup_empty = True
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("backup", "backup_failed", ("install_kernel6.py",))

    def test_no_kernel6_on_a_stock_hub(self):
        self.run_json("--no-kernel6", answers=USB_ANSWERS)
        self.assert_failed("kernel6", "kernel6_required", ("install_kernel6.py", "deploy_hub.py"))

    def test_kernel6_fails(self):
        self.hub.kernel6_rc = 1
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("kernel6", "kernel6_failed", ("deploy_hub.py",))

    def test_deploy_fails(self):
        self.hub.deploy_rc = 1
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("deploy", "deploy_failed")

    def test_deploy_tool_missing(self):
        with mock.patch.object(ih.install_kernel6, "find_deploy_tool", return_value=None):
            self.run_json(answers=USB_ANSWERS)
        self.assert_failed("deploy", "deploy_missing")

    def test_daemon_not_running(self):
        self.hub.deploy_starts_daemon = False
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("verify", "verify_failed")

    def test_web_ui_not_answering(self):
        self.hub.web = False
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("verify", "verify_failed")

    def test_unknown_kernel(self):
        for rel in ("5.4.0-generic", "2.6.37-remote"):
            with self.subTest(rel):
                self.hub.rooted, self.hub.rel = True, rel
                self.run_json("--hub-ip", IP)
                self.assert_failed("detect", "unknown_kernel")
                self.assertEqual((self.tools(), self.prompts()), ([], []))

    def test_plugins_of_another_platform_are_updated_in_place(self):
        """Issue #805: a 4.0.0 beta Hub's plugins (platform v4) do not start on v4-time64. The verify
        step pulls each one the Hub does not start, never uninstalls, and names those left."""
        self.hub.plugins = [
            {"id": "webos", "name": "LG webOS", "compatible": False,
             "incompatible_reason": "This plugin is built for platform v4 but this Hub runs v4-time64"},
            {"id": "atv", "name": "Android TV", "compatible": False, "incompatible_reason": "platform"},
            {"id": "fine", "name": "Fine", "compatible": True},
        ]
        self.hub.pull_fails = {"atv"}
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual([pid for pid, _ in self.hub.pulled], ["webos", "atv"])
        self.assertTrue(all(t > ih.PLUGIN_PULL_WAIT for _, t in self.hub.pulled),
                        "ssh waits longer than wget, which waits for the Hub's whole pull")
        done = [e for e in self.events if e.get("type") == "step" and e.get("id") == "verify"
                and e.get("status") == "done"][-1]
        self.assertEqual(done["key"], "verify.done_plugins")
        self.assertEqual(done["params"]["names"], "Android TV")

    def test_a_pull_that_outlasts_wget_but_finishes_is_not_named(self):
        """The Hub's own list after the pulls decides, not each wget's exit status (review of #838)"""
        self.hub.plugins = [{"id": "webos", "name": "LG webOS", "compatible": False}]
        self.hub.pull_late = {"webos"}
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        done = [e for e in self.events if e.get("type") == "step" and e.get("id") == "verify"
                and e.get("status") == "done"][-1]
        self.assertEqual(done["key"], "verify.done")

    def test_plugin_list_unreadable_says_unchecked(self):
        self.hub.plugins = [{"id": "webos", "name": "LG webOS", "compatible": False}]
        self.hub.list_fails = True
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.hub.pulled, [])
        done = [e for e in self.events if e.get("type") == "step" and e.get("id") == "verify"
                and e.get("status") == "done"][-1]
        self.assertEqual(done["key"], "verify.done_plugins_unchecked")

    def test_plugin_list_unreadable_after_the_pulls_says_unchecked(self):
        """Every pull answered, but the list after them is not read: not "done" (self-review of #838)"""
        self.hub.plugins = [{"id": "webos", "name": "LG webOS", "compatible": False}]
        self.hub.list_fails_after_pull = True
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual([pid for pid, _ in self.hub.pulled], ["webos"])
        done = [e for e in self.events if e.get("type") == "step" and e.get("id") == "verify"
                and e.get("status") == "done"][-1]
        self.assertEqual(done["key"], "verify.done_plugins_unchecked")

    def test_no_plugin_to_update(self):
        self.hub.plugins = [{"id": "fine", "name": "Fine", "compatible": True}]
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.hub.pulled, [])

    def test_ssh_lost_at_verify(self):
        self.hub.ssh_down_after_deploy = True
        self.run_json(answers=USB_ANSWERS)
        self.assert_failed("verify", "verify_failed")
        self.assertIn("SSH", self.result["error"]["message"])

    def test_unexpected_error_still_ends_with_a_result(self):
        with mock.patch.object(FakeInstaller, "step_deploy", side_effect=ValueError("boom")):
            self.run_json(answers=USB_ANSWERS)
        self.assert_failed("deploy", "internal_error")
        self.assertIn("ValueError: boom", self.err.getvalue(), "the traceback goes to stderr")

    def test_lan_without_an_address(self):
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": "  "}])
        self.assert_failed("detect", "no_address")


class UsbHarmonyNg(Base):
    """A Hub on USB that already runs Harmony-NG: SSH on its USB network (or its Wi-Fi), never the root tool"""

    ANSWERS = [{"id": "method", "value": "usb"}, {"id": "battery", "value": True}]

    def owner_key(self, name: str = "id", kind: str = "ssh-ed25519") -> str:
        """A key pair in the test's folder, the key chosen with SSH_KEY; its private key's path"""
        key = self.tmp / name
        key.write_text("private")
        key.with_name(f"{name}.pub").write_text(f"{kind} AAAAC3NzaC1lZDI1NTE5AAAAIOwner owner\n")
        os.environ["SSH_KEY"] = str(key)
        return str(key)

    def keys(self) -> dict[str, str]:
        """The message key of each step's last event"""
        return {e["id"]: e["key"] for e in self.events if e["type"] == "step"}

    def test_key_that_logs_in_goes_the_ssh_way_at_the_usb_network(self):
        self.hub.harmony_ng_on_usb(key=True)
        self.assertEqual(self.run_json(answers=self.ANSWERS), 0)
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"], "no root tool, no key sent")
        self.assertEqual(self.final_status(), {"detect": "done", "wifi": "skipped", "root": "skipped",
                                               "backup": "skipped", "kernel6": "done", "deploy": "done",
                                               "verify": "done"})
        self.assertEqual(self.keys()["detect"], "detect.ssh_system")
        self.assertEqual(self.keys()["wifi"], "wifi.rooted")
        self.assertEqual(self.keys()["backup"], "backup.system")
        self.assertEqual(self.hub.port_checks, [(USB_IP, ih.USB_NETWORK_WAIT)], "the computer gets time for DHCP")
        self.assertEqual(self.inst.calls[0][1][0], USB_IP)
        self.assertEqual(self.inst.calls[1][1][0], USB_IP)
        self.assertEqual(self.result["hub"], {"address": USB_IP, "web_ui": f"http://{USB_IP}:8089/app/"})
        self.assertEqual(self.prompts(), ["method", "battery"])

    def test_no_key_yet_installs_it_over_usb_then_logs_in_with_it(self):
        key = self.owner_key()
        self.hub.harmony_ng_on_usb(key=False)
        self.assertEqual(self.run_json(answers=self.ANSWERS), 0)
        self.assertEqual(self.tools(), ["set_wifi_usb.py", "install_kernel6.py", "deploy_hub.py"])
        self.assertEqual(self.inst.calls[0][1], ["--ssh-key", f"{key}.pub"])
        self.assertEqual(self.keys(), {"detect": "detect.usb_ng", "wifi": "wifi.harmony_ng", "root": "root.done",
                                       "backup": "backup.system", "kernel6": "kernel6.done", "deploy": "deploy.done",
                                       "verify": "verify.done"})
        root = [e for e in self.events if e["type"] == "step" and e["id"] == "root"]
        self.assertEqual([e["key"] for e in root], ["root.usb_key", "root.done"])
        self.assertEqual(set(self.hub.ssh_keys), {key})
        self.assertEqual(self.inst.calls[2][1][2:4], ["--key", key])

    def test_no_key_chosen_installs_the_newest_owner_key(self):
        home = self.tmp / "home"
        ssh = home / ".ssh"
        ssh.mkdir(parents=True)
        (ssh / "harmony_owner_ed25519").write_text("private")
        (ssh / "harmony_owner_ed25519.pub").write_text("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOwner owner\n")
        rsa = ssh / "harmony_owner_rsa"   # newer, so ssh's first choice; the Hub takes Ed25519 only
        rsa.write_text("private")
        rsa.with_name("harmony_owner_rsa.pub").write_text("ssh-rsa AAAAB3 owner\n")
        os.utime(rsa, (2e9, 2e9))
        self.hub.harmony_ng_on_usb(key=False)
        with mock.patch.dict(os.environ, {"HOME": home.as_posix(), "USERPROFILE": str(home)}), \
                contextlib.redirect_stdout(io.StringIO()):   # the key the root tools' helper picks
            del os.environ["SSH_KEY"]
            self.run_json(answers=self.ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[0][1], ["--ssh-key", str(ssh / "harmony_owner_ed25519.pub")])
        self.assertEqual(self.hub.ssh_keys[0], str(rsa), "before the key goes over USB")
        self.assertEqual(self.hub.ssh_keys[-1], str(ssh / "harmony_owner_ed25519"), "then the key that went")

    def test_hub_refuses_the_key(self):
        self.owner_key()
        self.hub.harmony_ng_on_usb(key=False)
        self.hub.usb_key_rc = 1
        self.run_json(answers=self.ANSWERS)
        self.assertEqual((self.result["error"]["step"], self.result["error"]["code"]), ("root", "usb_key_failed"))
        self.assertEqual(self.result["error"]["hint_key"], "hint.usb_key_failed")
        self.assertEqual(self.tools(), ["set_wifi_usb.py"], "nothing more")
        self.assertEqual(self.result["hub"], {"address": USB_IP}, "a new run starts there")

    def test_key_installed_but_root_does_not_log_in(self):
        self.owner_key()
        self.hub.harmony_ng_on_usb(key=False)
        self.hub.ssh_after_usb_key = False
        self.run_json(answers=self.ANSWERS)
        error = self.result["error"]
        self.assertEqual((error["code"], error["key"]), ("no_ssh", "error.no_ssh_usb_key"))
        self.assertEqual(self.tools(), ["set_wifi_usb.py"])

    def test_no_key_to_install(self):
        for kind, why in (("", "the chosen key has no .pub"), ("ssh-rsa", "the Hub takes Ed25519 only")):
            with self.subTest(why):
                if kind:
                    self.owner_key("rsa", kind)
                self.hub.harmony_ng_on_usb(key=False)
                self.run_json(answers=self.ANSWERS)
                self.assertEqual((self.result["error"]["step"], self.result["error"]["code"]), ("root", "ssh_key"))
                self.assertEqual(self.result["error"]["hint_key"], "hint.ssh_key")
                self.assertEqual(self.tools(), [], "nothing is sent to the Hub")

    def test_usb_network_not_up_and_no_wifi(self):
        self.hub.harmony_ng_on_usb(key=True, usb_network=False)
        self.run_json(answers=self.ANSWERS)
        self.assertEqual((self.result["error"]["step"], self.result["error"]["code"]), ("detect", "usb_network"))
        self.assertEqual(self.result["error"]["params"], {"ip": USB_IP})
        self.assertEqual(self.result["error"]["hint_key"], "hint.usb_network")
        self.assertEqual(self.tools(), [], "not the root tool, whose answer is only that it cannot")
        self.assertNotIn("hub", self.result)
        self.assertEqual(self.hub.port_checks, [(USB_IP, ih.USB_NETWORK_WAIT)], "no Wi-Fi address to try")

    def test_usb_network_not_up_takes_the_wifi_address(self):
        """Harmony-NG 3.x on the stock kernel has no USB network: its Wi-Fi address, once"""
        self.hub.harmony_ng_on_usb(key=True, usb_network=False, wifi_ip=IP)
        self.hub.rel, self.hub.ng_data = STOCK_REL, True
        self.assertEqual(self.run_json(answers=self.ANSWERS), 0)
        self.assertEqual(self.hub.port_checks, [(USB_IP, ih.USB_NETWORK_WAIT), (IP, 0)])
        self.assertEqual(self.keys()["detect"], "detect.ssh_ng3")
        self.assertEqual(self.keys()["kernel6"], "kernel6.done")
        self.assertEqual(self.result["hub"]["address"], IP)

    def test_usb_network_wins_over_the_wifi_address(self):
        self.hub.harmony_ng_on_usb(key=True, wifi_ip=IP)
        self.run_json(answers=self.ANSWERS)
        self.assertEqual(self.result["hub"]["address"], USB_IP)
        self.assertEqual(self.hub.port_checks, [(USB_IP, ih.USB_NETWORK_WAIT)])

    def test_stock_hub_on_usb_is_unchanged(self):
        for usb, why in (({"connect_status": "connected", "ip_address": IP}, "stock answers"),
                         ({}, "no answer over USB: the root tool says why")):
            with self.subTest(why):
                self.hub = FakeHub(self.hub.backups)
                self.hub.usb = usb
                self.run_json(answers=USB_ANSWERS)
                self.assertEqual(self.tools()[0], "root_hub_usb.py")
                self.assertEqual(self.hub.port_checks, [])
                self.assertEqual(self.keys()["detect"], "detect.usb")

    def test_hub_ip_that_does_not_answer_gives_way_to_the_usb_network(self):
        self.hub.harmony_ng_on_usb(key=True)
        self.run_json("--hub-ip", "10.0.0.9", answers=self.ANSWERS)
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.result["hub"]["address"], USB_IP)

    def test_hub_ip_that_answers_reads_nothing_over_usb(self):
        self.hub.harmony_ng_on_usb(key=True, usb_network=False, wifi_ip=IP)
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["hub"]["address"], IP)
        self.assertNotIn(("usb",), self.timeline)
        self.assertEqual(self.hub.port_checks, [])

    def test_network_only_reads_nothing_over_usb(self):
        self.hub.harmony_ng_on_usb(key=False, wifi_ip=IP)
        self.run_json("--method", "lan", "--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertNotIn(("usb",), self.timeline)
        self.assertEqual(self.tools()[0], "root_hub_lan.py")

    def test_a_backup_taken_before_is_kept(self):
        """A Hub whose key went over USB was rooted before this run: no new backup, whatever it runs"""
        self.owner_key()
        self.hub.harmony_ng_on_usb(key=False)
        self.hub.rel = STOCK_REL
        self.hub.write_backup()
        earlier = next(self.hub.backups.glob("*.tar"))
        self.run_json(answers=self.ANSWERS)
        self.assertEqual(self.keys()["backup"], "backup.earlier")
        self.assertEqual(self.result["backup"], str(earlier))
        self.assertEqual(self.tools(), ["set_wifi_usb.py", "install_kernel6.py", "deploy_hub.py"])

    def test_text_mode_hints_name_the_options(self):
        self.hub.harmony_ng_on_usb(key=True, usb_network=False)
        rc, out, _ = self.run_text("--method", "usb")
        self.assertEqual(rc, 1)
        self.assertIn("--hub-ip", out)


class UsbWaysOut(Case):
    """usb_status and ssh_port_answers, with the USB device and the network replaced"""

    def installer(self) -> ih.Installer:
        self.out = io.StringIO()
        return ih.Installer(ih.Ui(True, out=self.out, err=io.StringIO()), ih.parse_args(["--json"]))

    def test_usb_status_reads_and_closes_the_device(self):
        hid, again = mock.Mock(), mock.Mock()
        status = {"ssid": "Home", "password": PASSWORD, "firmware": "harmony-ng"}
        inst = self.installer()
        with mock.patch.object(ih.set_wifi_usb, "connect", return_value=hid), \
                mock.patch.object(ih.set_wifi_usb, "read_status", return_value=(again, status)) as read:
            self.assertEqual(inst.usb_status(), status)
        read.assert_called_once_with(hid)
        again.close.assert_called_once_with()
        hid.close.assert_not_called()
        self.assertIn("ssid=Home, firmware=harmony-ng", self.out.getvalue(), "the reply in the debug log")
        self.assertNotIn(PASSWORD, self.out.getvalue(), "a password sent back stays out of it")

    def test_usb_status_closes_the_device_on_a_stop(self):
        hid = mock.Mock()
        with mock.patch.object(ih.set_wifi_usb, "connect", return_value=hid), \
                mock.patch.object(ih.set_wifi_usb, "read_status", side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                self.installer().usb_status()
        hid.close.assert_called_once_with()

    def test_usb_status_without_a_hub(self):
        for connect in (mock.Mock(return_value=None), mock.Mock(side_effect=ih.set_wifi_usb.UsbAccessError("perm"))):
            with self.subTest(connect), mock.patch.object(ih.set_wifi_usb, "connect", connect), \
                    mock.patch.object(ih.set_wifi_usb, "read_status") as read:
                self.assertEqual(self.installer().usb_status(), {})
                read.assert_not_called()

    def test_ssh_port_answers_waits_for_it(self):
        clock = iter(range(100))
        with mock.patch.object(ih.root_hub_usb, "check_tcp_port", side_effect=[False, False, True]) as port, \
                mock.patch.object(ih.time, "monotonic", side_effect=lambda: next(clock)), \
                mock.patch.object(ih.time, "sleep") as sleep:
            self.assertTrue(self.installer().ssh_port_answers(USB_IP, 20))
        port.assert_called_with(USB_IP, 22)
        self.assertEqual(sleep.call_count, 2)

    def test_ssh_port_answers_gives_up_after_wait(self):
        clock = iter(range(100))
        with mock.patch.object(ih.root_hub_usb, "check_tcp_port", return_value=False) as port, \
                mock.patch.object(ih.time, "monotonic", side_effect=lambda: next(clock)), \
                mock.patch.object(ih.time, "sleep"):
            self.assertFalse(self.installer().ssh_port_answers(USB_IP, 3))
            self.assertEqual(port.call_count, 3, "at 0, 1 and 2 s")
            port.reset_mock()
            self.assertFalse(self.installer().ssh_port_answers(USB_IP, 0))
            self.assertEqual(port.call_count, 1, "no wait: one try")


class ResultHub(Base):
    """result.hub with every status once the address is known: the window retries with --hub-ip"""

    def test_failure_after_the_root(self):
        self.hub.kernel6_rc = 1
        self.run_json(answers=USB_ANSWERS)
        self.assertEqual((self.result["status"], self.result["hub"]), ("failed", {"address": IP}))

    def test_cancel_after_the_root(self):
        self.run_json(answers=USB_ANSWERS[:2] + [{"id": "battery", "cancel": True}])
        self.assertEqual((self.result["status"], self.result["hub"]), ("cancelled", {"address": IP}))

    def test_none_before_the_address_is_known(self):
        self.run_json(answers=[{"id": "method", "cancel": True}])
        self.assertNotIn("hub", self.result)
        self.hub.root_rc = 1
        self.run_json(answers=USB_ANSWERS)
        self.assertNotIn("hub", self.result, "the root tool named no address")


class Hints(Base):
    """Plain text names the options; --json does not (run_json checks every hint)"""

    def test_both_modes(self):
        self.hub.rooted, self.hub.rel = True, "5.4.0-generic"
        self.run_json("--hub-ip", IP)
        self.assertEqual(self.result["error"]["hint"], "Check the Hub's address.")
        self.hub.rel, self.hub.kernel6_rc = STOCK_REL, 1
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["error"]["hint"], "Read the last lines of the log: when it says the kernel write "
                                                       "failed, do not restart the Hub and run the install again at once.")
        rc, out, _ = self.run_text("--hub-ip", IP, inputs=["y"])
        self.assertIn(f"Hint: Read the last lines of install_kernel6.py: when it says the kernel write failed, do not "
                      f"restart the Hub and run install_hub.py --hub-ip {IP} again at once.", out)
        self.hub.rel = "5.4.0-generic"
        rc, out, _ = self.run_text("--hub-ip", IP)
        self.assertIn("Hint: Check the address (--hub-ip).", out)

    def test_after_a_usb_root_the_hint_names_the_address(self):
        """the root tool named the address: a new run without it would root the Hub over USB again"""
        rc, out, _ = self.run_text("--method", "usb", "--yes", "--no-kernel6")
        self.assertIn(f"Hint: Run install_hub.py --hub-ip {IP} again without --no-kernel6.", out)
        self.hub = FakeHub(self.hub.backups)
        with mock.patch.object(ih.install_kernel6, "find_deploy_tool", return_value=None):
            rc, out, _ = self.run_text("--method", "usb", "--yes")
        self.assertIn(f"Hint: Run install_hub.py --hub-ip {IP} from the release bundle", out)


class PromptDefaults(Case):
    """prompt.default is typed by kind, and never sent for a secret"""

    def test_each_kind(self):
        out = EventSink([])
        ui = ih.Ui(True, out=out, err=io.StringIO(), inp=io.StringIO("".join(
            json.dumps(a) + "\n" for a in ({"id": "c", "value": True}, {"id": "h", "value": "lan"},
                                           {"id": "t", "value": "x"}, {"id": "s", "value": "pw"}))))
        ui.prompt("c", "confirm", ih.text("prompt.c", "C?"), default=False)
        ui.prompt("h", "choice", ih.text("prompt.h", "H?"), default="usb",
                  choices=[{"value": "usb", "label": "U", "key": "prompt.u"}, {"value": "lan", "label": "L", "key": "prompt.l"}])
        ui.prompt("t", "text", ih.text("prompt.t", "T?"), default="10.0.0.5")
        ui.prompt("s", "secret", ih.text("prompt.s", "S?"), default="leak")
        self.assertEqual([e.get("default") for e in out.events], [False, "usb", "10.0.0.5", None])
        for bad in ({"kind": "confirm", "default": "false"}, {"kind": "text", "default": 1},
                    {"kind": "secret", "default": "x"},
                    {"kind": "choice", "default": "bt", "choices": [{"value": "usb", "label": "U"}]}):
            with self.subTest(bad), self.assertRaises(AssertionError):
                check_event({"v": 1, "type": "prompt", "id": "x", "label": "X", **bad})

    def test_relayed_tool_questions_send_booleans(self):
        inst = ih.Installer(ih.Ui(True, out=(out := EventSink([])), err=io.StringIO(),
                                  inp=io.StringIO('{"id":"icons","value":true}\n{"id":"tool_confirm","value":false}\n')),
                            ih.parse_args([]))
        self.assertEqual(inst.answer("Build icons.tar.gz now (about 1,350 device and activity icons: ...)? [Y/n] "), "y")
        self.assertEqual(inst.answer("Go on? [y/N] "), "n")
        self.assertEqual([e["default"] for e in out.events if e["type"] == "prompt"], [True, False])


class OrderRule(Base):
    """Nothing but the root tool (and its --backup-only) runs before the backup step is done"""

    def first_backup_done(self) -> int:
        return next(i for i, t in enumerate(self.timeline) if t[0] == "event" and t[1]["type"] == "step"
                    and t[1]["id"] == "backup" and t[1]["status"] in ("done", "skipped"))

    def check(self):
        cut = self.first_backup_done()
        before = [t for t in self.timeline[:cut] if t[0] == "tool"]
        self.assertTrue(all(t[1].startswith("root_hub_") for t in before), before)
        self.assertTrue(any(t[0] == "tool" and t[1] == "install_kernel6.py" for t in self.timeline[cut:]))

    def test_fresh_usb(self):
        self.run_json(answers=USB_ANSWERS)
        self.check()

    def test_resume_rooted(self):
        self.hub.rooted = True
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.check()

    def test_backup_only_path(self):
        self.hub.root_backup = False
        self.run_json(answers=USB_ANSWERS)
        self.check()


class Prompts(Base):
    def test_cancel(self):
        rc = self.run_json(answers=[{"id": "method", "cancel": True}] + USB_ANSWERS)
        self.assertEqual((rc, self.result["status"], self.result["error"]["code"]), (2, "cancelled", "cancelled"))
        self.assertEqual((self.tools(), self.result["error"]["step"]), ([], "detect"))

    def test_end_of_input_is_a_cancel(self):
        self.run_json(answers=[])
        self.assertEqual((self.result["status"], self.result["error"]["step"]), ("cancelled", "detect"))
        self.assertEqual(self.tools(), [])

    def test_battery_no_is_a_cancel_before_any_change(self):
        self.run_json(answers=USB_ANSWERS[:2] + [{"id": "battery", "value": False}])
        self.assertEqual((self.result["status"], self.result["error"]["step"]), ("cancelled", "kernel6"))
        self.assertNotIn("install_kernel6.py", self.tools())

    def test_wrong_answers_are_ignored(self):
        self.run_json(answers=[{"id": "other", "value": "lan"}, {"id": "method", "value": "bluetooth"},
                               {"id": "method", "value": "usb"}, {"id": "wifi_setup", "value": "yes"},
                               {"id": "wifi_setup", "value": False}, {"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        warns = [e for e in self.events if e["type"] == "log" and e["level"] == "warn"]
        self.assertEqual(len(warns), 3)
        self.assertEqual(self.tools()[0], "root_hub_usb.py", "the answer for another id was not taken")

    def test_not_json_is_ignored(self):
        out = EventSink([])
        ui = ih.Ui(True, out=out, err=io.StringIO(), inp=io.StringIO('nope\n{"id":"x","value":"ok"}\n'))
        self.assertEqual(ui.prompt("x", "text", ih.text("prompt.x", "X")), "ok")
        self.assertEqual(out.events[-1]["level"], "warn")

    def test_choice_prompt_shape(self):
        self.run_json(answers=[{"id": "method", "cancel": True}])
        p = next(e for e in self.events if e["type"] == "prompt")
        self.assertEqual((p["kind"], p["default"]), ("choice", "usb"))
        self.assertEqual([c["value"] for c in p["choices"]], ["usb", "lan"])

    def test_secret_prompt_has_no_default(self):
        self.run_json("--wifi-ssid", "Home", answers=[{"id": "method", "value": "usb"},
                                                      {"id": "wifi_password", "cancel": True}])
        p = [e for e in self.events if e["type"] == "prompt"][-1]
        self.assertEqual((p["kind"], "default" in p), ("secret", False))


NG_HUB = ih.hub_discovery.FoundHub("ng", IP, "Living Room", "4.1.0")
STOCK_HUB = ih.hub_discovery.FoundHub("stock", "10.0.0.6", "Den", "4.15.600")
OTHER_NG = ih.hub_discovery.FoundHub("ng", "10.0.0.7", "Attic", "4.0.0")


class Discovery(Base):
    """Without an address the Hubs on the network are offered first; a Harmony-NG Hub is updated over SSH"""

    def method_prompt(self) -> dict:
        return next(e for e in self.events if e["type"] == "prompt" and e["id"] == "method")

    def test_the_only_hub_on_harmony_ng_is_offered_first(self):
        self.hub.found = [NG_HUB]
        self.run_json(answers=[{"id": "method", "cancel": True}])
        self.assertEqual(self.method_prompt()["default"], f"hub:{IP}", "Enter updates it over the network")

    def test_a_harmony_ng_hub_is_updated_over_the_network(self):
        self.hub.found = [STOCK_HUB, NG_HUB]
        self.hub.rooted, self.hub.rel, self.hub.kernel6_nothing = True, K6_REL, True
        self.run_json(answers=[{"id": "method", "value": f"hub:{IP}"}, {"id": "battery", "value": True}])
        prompt = self.method_prompt()
        self.assertEqual([c["value"] for c in prompt["choices"]], ["hub:10.0.0.6", f"hub:{IP}", "usb", "lan"])
        self.assertEqual(prompt["default"], "usb", "a stock Hub there too: Enter keeps meaning USB")
        update = prompt["choices"][1]
        self.assertEqual(update, {"value": f"hub:{IP}", "label": f"Update Living Room at {IP} over the network "
                                  "(Harmony-NG)", "key": "prompt.method_update",
                                  "params": {"name": "Living Room", "address": IP}})
        self.assertEqual((prompt["choices"][0]["key"], prompt["choices"][0]["label"]),
                         ("prompt.method_install", "Install on Den at 10.0.0.6 (stock firmware)"))
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.final_status(), {"detect": "done", "wifi": "skipped", "root": "skipped",
                                               "backup": "skipped", "kernel6": "skipped", "deploy": "done",
                                               "verify": "done"})
        self.assertEqual(self.tools(), ["install_kernel6.py", "deploy_hub.py"])
        self.assertEqual(self.hub.ng_asked, [], "SSH let it in: nothing more to ask")
        searching = [e for e in self.events if e["type"] == "step" and e["status"] == "progress"]
        self.assertEqual(searching[0]["key"], "detect.searching")
        self.assertLess(self.timeline.index(("search",)), self.timeline.index(("event", prompt)))

    def test_several_hubs_or_one_stock_hub_offer_usb_first(self):
        for found in ([NG_HUB, OTHER_NG], [STOCK_HUB], [NG_HUB, STOCK_HUB]):
            with self.subTest(found=[hub.name for hub in found]):
                self.hub.found = found
                self.run_json(answers=[{"id": "method", "cancel": True}])
                self.assertEqual(self.method_prompt()["default"], "usb")

    def test_a_stock_hub_is_installed_at_its_address(self):
        """SSH does not let it in and it is no Harmony-NG Hub: USB or network is asked, the address kept"""
        self.hub.found = [STOCK_HUB]
        self.run_json(answers=[{"id": "method", "value": "hub:10.0.0.6"}, {"id": "method", "value": "usb"},
                               {"id": "wifi_setup", "value": False}, {"id": "method", "cancel": True}])
        methods = [e for e in self.events if e["type"] == "prompt" and e["id"] == "method"]
        self.assertEqual([c["value"] for c in methods[1]["choices"]], ["usb", "lan"], "the Hubs are offered once")
        self.assertEqual(self.hub.ng_asked, ["10.0.0.6"])
        self.assertEqual(self.inst.calls[0][:2], ("root_hub_usb.py", ["--hub-ip", "10.0.0.6", *PUBKEY,
                                                                       "--password-stdin"]))

    def test_a_harmony_ng_hub_ssh_does_not_let_in_stops_before_any_tool(self):
        self.hub.found, self.hub.ng_at = [NG_HUB], NG_HUB
        self.run_json(answers=[{"id": "method", "value": f"hub:{IP}"}])
        self.assertEqual((self.result["status"], self.result["error"]["code"]), ("failed", "ng_no_ssh"))
        self.assertEqual(self.result["error"]["params"], {"name": "Living Room", "ip": IP})
        self.assertEqual(self.result["error"]["hint_key"], "hint.ng_no_ssh")
        self.assertEqual(self.result["hub"], {"address": IP})
        self.assertEqual((self.tools(), self.prompts()), ([], ["method"]), "no root tool, no second question")
        rc, out, _ = self.run_text("--hub-ip", IP)
        self.assertIn(f"Hint: Run install_hub.py --hub-ip {IP} on the computer that installed Harmony-NG on this "
                      "Hub, or give its SSH key with --key. If the Hub has just restarted, wait a minute and try "
                      "again.", out)

    def test_a_typed_address_of_a_harmony_ng_hub_is_asked_too(self):
        self.hub.ng_at = NG_HUB
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": IP}])
        self.assertEqual(self.result["error"]["code"], "ng_no_ssh")
        self.assertNotIn("root_hub_lan.py", self.tools(), "the LAN root tool is not run against Harmony-NG")

    def test_an_address_or_a_method_given_skips_the_search(self):
        self.hub.found = [NG_HUB]
        self.hub.rooted = True
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "cancel": True}])
        self.run_json("--method", "usb", answers=[{"id": "wifi_setup", "cancel": True}])
        self.assertEqual(self.hub.searches, 0)
        self.assertNotIn("method", self.prompts())

    def test_nothing_found_keeps_usb_and_network(self):
        self.run_json(answers=[{"id": "method", "cancel": True}])
        self.assertEqual(self.hub.searches, 1)
        self.assertEqual([c["value"] for c in self.method_prompt()["choices"]], ["usb", "lan"])

    def test_plain_text_lists_the_hubs_as_choices(self):
        self.hub.found = [NG_HUB]
        self.hub.rooted, self.hub.rel = True, K6_REL
        self.hub.write_backup()
        rc, out, _ = self.run_text("--no-kernel6", inputs=[""])   # Enter: the answer offered
        self.assertEqual(rc, 0, out)
        self.assertIn(f"  1. Update Living Room at {IP} over the network (Harmony-NG)\n  2. USB cable", out)
        self.assertIn(f"[detect] done: Hub at {IP} answers over SSH", out, "Enter took the Harmony-NG Hub")


class Discover(Case):
    """--discover lists the Hubs and changes nothing: hub events with --json, no result, exit code 0"""

    def discover(self, *argv, found=()):
        out = io.StringIO()
        with mock.patch.object(ih.hub_discovery, "discover", return_value=list(found)) as search, \
                mock.patch.object(ih, "json_stdout", return_value=out), \
                mock.patch.object(ih.shutil, "which", side_effect=AssertionError("no SSH check")), \
                mock.patch("sys.stdout", out):
            rc = ih.main(["--discover", *argv])
        search.assert_called_once_with()
        return rc, out.getvalue()

    def test_json_sends_one_hub_event_each(self):
        rc, out = self.discover("--json", found=[NG_HUB, ih.hub_discovery.FoundHub("stock", "10.0.0.6", "Den")])
        events = [json.loads(line) for line in out.splitlines()]
        for event in events:
            check_event(event)
        self.assertEqual(rc, 0)
        self.assertEqual(events, [
            {"v": 1, "type": "hub", "kind": "ng", "address": IP, "name": "Living Room", "version": "4.1.0"},
            {"v": 1, "type": "hub", "kind": "stock", "address": "10.0.0.6", "name": "Den"}])

    def test_json_with_nothing_found_sends_nothing(self):
        self.assertEqual(self.discover("--json"), (0, ""))

    def test_plain_text(self):
        self.assertEqual(self.discover(found=[NG_HUB, STOCK_HUB]),
                         (0, f"Living Room at {IP} (Harmony-NG 4.1.0)\nDen at 10.0.0.6 (stock firmware 4.15.600)\n"))
        self.assertEqual(self.discover(), (0, "No Hub answered on the network.\n"))


class HostKey(Base):
    def setUp(self):
        super().setUp()
        self.hub.rooted, self.hub.host_key_changed = True, True
        self.reset.side_effect = lambda ip: setattr(self.hub, "host_key_changed", False)

    def test_declined_stops(self):
        self.run_json("--hub-ip", IP, answers=[{"id": "host_key", "value": False}])
        self.assertEqual(self.result["error"]["code"], "host_key_changed")
        self.reset.assert_not_called()
        self.assertEqual(self.tools(), [])

    def test_accepted_resets_and_goes_on(self):
        self.run_json("--hub-ip", IP, answers=[{"id": "host_key", "value": True}, {"id": "battery", "value": True}])
        self.reset.assert_called_once_with(IP)
        self.assertEqual(self.result["status"], "ok")

    def test_yes_does_not_answer_it(self):
        self.run_json("--hub-ip", IP, "--yes", answers=[{"id": "host_key", "cancel": True}])
        self.assertIn("host_key", self.prompts())
        self.reset.assert_not_called()
        self.assertEqual(self.result["status"], "cancelled")


class Interrupt(Base):
    def test_ctrl_c_in_a_tool(self):
        for tool, step in (("root_hub_usb.py", "root"), ("install_kernel6.py", "kernel6"), ("deploy_hub.py", "deploy")):
            with self.subTest(tool):
                self.hub = FakeHub(self.hub.backups)
                self.hub.interrupt_in = tool
                rc = self.run_json(answers=USB_ANSWERS)
                self.assertEqual(rc, 2)
                self.assertEqual((self.result["status"], self.result["error"]["code"], self.result["error"]["step"]),
                                 ("cancelled", "interrupted", step))
                self.assertIn("run the install again", self.result["error"]["hint"].lower())
                self.assertEqual("hub" in self.result, step != "root", "the address once the root tool named it")
                self.assertEqual("do not restart" in self.result["error"]["hint"], step == "kernel6")

    def test_the_result_says_how_a_stopped_tool_ended(self):
        """The message names the tool's stop as a message of its own, which the window translates"""
        stop = ih.Text("stop.ended", "root_hub_usb.py was stopped in the middle of its step and ended it",
                       {"tool": "root_hub_usb.py"})
        for error, key, start in ((KeyboardInterrupt(), "error.interrupted_stop", "Interrupted. "),
                                  (ih.Cancelled("x"), "error.cancelled_stop", "Cancelled: ")):
            def stopped(inst, *_):
                inst.tool_stop = stop
                raise error
            with self.subTest(key), mock.patch.object(FakeInstaller, "run_tool", stopped):
                self.run_json(answers=USB_ANSWERS)
                err = self.result["error"]
                self.assertEqual(err["message"], f"{start}{stop}.")
                self.assertEqual((err["key"], err["params"]),
                                 (key, {"stop": {"key": "stop.ended", "params": {"tool": "root_hub_usb.py"}}}))


class Redaction(Base):
    LEAKS = (PASSWORD, "AAAAC3NzaC1lZDI1NTE5AAAAIabcdefghijklmnop", "b3BlbnNzaC1rZXktdjEAAAAA", "12345678",
             "SN-998877", "tok_abcdef")

    def test_no_secret_in_any_output(self):
        self.hub.extra_output = self.hub_output()
        self.run_json("--wifi-ssid", "Home", "--verbose",
                      answers=[{"id": "method", "value": "usb"}, {"id": "wifi_password", "value": PASSWORD},
                               {"id": "battery", "value": True}])
        dump = json.dumps(self.events) + self.err.getvalue()
        for leak in self.LEAKS:
            self.assertNotIn(leak, dump)

    def test_a_secret_split_over_two_reads_is_redacted(self):
        script = self.tmp / "tool.py"
        half = len(PASSWORD) // 2
        script.write_text(f"import sys, time\nsys.stdout.write('psk is {PASSWORD[:half]}'); sys.stdout.flush()\n"
                          f"time.sleep(0.05)\nsys.stdout.write('{PASSWORD[half:]} set\\n')\n")
        for json_mode in (True, False):
            with self.subTest(json=json_mode):
                out, err = (EventSink([]) if json_mode else io.StringIO()), io.StringIO()
                ui = ih.Ui(json_mode, out=out, err=err)
                ui.secrets.append(PASSWORD)
                ih.Installer(ui, ih.parse_args([])).run_tool(script, [])
                shown = (err if json_mode else out).getvalue()
                self.assertIn("psk is *** set", shown)
                self.assertNotIn(PASSWORD[:half], shown)

    def test_progress_lines_show_as_they_move(self):
        """\r progress (an upload, a firmware write) is shown at once, not after the tool falls silent"""
        import time
        script = self.tmp / "tool.py"
        script.write_text("import sys, time\nfor n in range(1, 41):\n    sys.stdout.write(f'\\r{n}/40'); "
                          "sys.stdout.flush(); time.sleep(0.05)\nprint()\n")
        seen = []

        class Clock(io.StringIO):
            def write(self, text):
                seen.append((time.monotonic(), text))
                return super().write(text)

        ui = ih.Ui(False, out=Clock(), err=io.StringIO())
        start = time.monotonic()
        ih.Installer(ui, ih.parse_args([])).run_tool(script, [])
        first = next(t for t, text in seen if "/40" in text)
        self.assertLess(first - start, 1.0, "the first progress step waited for the end")
        self.assertGreater(sum("/40" in text for _, text in seen), 10, "shown step by step")

    def test_tool_output_is_redacted(self):
        script = self.tmp / "tool.py"
        script.write_text("import sys\nsys.stdout.write(" + repr(self.hub_output()) + ")\n")
        for json_mode in (True, False):
            with self.subTest(json=json_mode):
                out, err = (EventSink([]) if json_mode else io.StringIO()), io.StringIO()
                ui = ih.Ui(json_mode, verbose=True, out=out, err=err)
                ui.secrets.append(PASSWORD)
                rc, text = ih.Installer(ui, ih.parse_args([])).run_tool(script, ["--x"])
                self.assertEqual(rc, 0)
                self.assertIn("root@10.0.0.5", text, "the caller gets the whole output")
                shown = out.getvalue() + err.getvalue()
                self.assertIn("root@10.0.0.5", shown)
                for leak in self.LEAKS:
                    self.assertNotIn(leak, shown)
                if json_mode:
                    lines = [e["message"] for e in out.events if e.get("source") == "tool"]
                    self.assertEqual(lines[0], "$ tool.py --x")
                    self.assertIn("token: ***", lines, "each full line is a debug line")
                    self.assertIn("Connect: ssh root@10.0.0.5", lines)
                    self.assertEqual(len(lines), 1 + self.hub_output().count("\n") + 1)

    def hub_output(self) -> str:
        return (f"password={PASSWORD}\nkey ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIabcdefghijklmnop me\n"
                "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA\n-----END OPENSSH PRIVATE KEY-----\n"
                '{"unitId": "12345678", "serialNumber": "SN-998877"}\ntoken: tok_abcdef\n'
                f"echo {PASSWORD}\nConnect: ssh root@10.0.0.5")

    def test_events_are_redacted(self):
        out = EventSink([])
        ui = ih.Ui(True, out=out, err=io.StringIO())
        ui.secrets.append(PASSWORD)
        ui.step("root", "failed", ih.text("root.x", "bad {detail}", detail=ih.text("root.y", "{pw}", pw=PASSWORD)))
        ui.log("error", f"unitid={PASSWORD}")
        dump = out.getvalue()
        self.assertNotIn(PASSWORD, dump)
        self.assertEqual([e["message"] for e in out.events], ["bad ***", "unitid=***"])
        self.assertEqual(out.events[0]["params"], {"detail": {"key": "root.y", "params": {"pw": "***"}}},
                         "a parameter is redacted too, also inside a message parameter")
        text = io.StringIO()
        ui = ih.Ui(False, out=text, err=text)
        ui.secrets.append(PASSWORD)
        ui.step("root", "failed", ih.text("root.x", PASSWORD))
        ui.result("failed", error={"step": "root", "code": "x", "message": PASSWORD, "hint": "h"})
        self.assertNotIn(PASSWORD, text.getvalue())

    def test_redact_rules(self):
        cases = {
            "unit id: 998877": "unit id: ***", "hub_id=55": "hub_id=***", "psk='abc def'": "psk=***",
            '"accountId":"77"': '"accountId":***', "Wi-Fi password for 'Home'": "Wi-Fi password for 'Home'",
            "serial no = X1": "serial no = ***",
        }
        for text, want in cases.items():
            with self.subTest(text):
                self.assertEqual(ih.redact(text, []), want)
        self.assertEqual(ih.redact("a pw b pwx", ["pw", "pwx"]), "a *** b ***", "longest secret first")
        self.assertEqual(ih.redact("x", [""]), "x", "an empty password redacts nothing")
        self.assertEqual(ih.redact("b3BlbnNzaC1rZXktdjEAAAAA\nshort", []), "***\nshort", "a key body line alone")

    def test_debug_replies_are_cut(self):
        self.assertEqual(ih.clip("a" * 100), "a" * 100)
        cut = ih.clip("é" * 2000)   # 4000 bytes
        self.assertTrue(cut.endswith(" … (+1952 bytes)"), cut[-30:])
        self.assertLessEqual(len(cut.split(" … ")[0].encode()), ih.REPLY_LIMIT)


class TextMode(Base):

    def test_plain_text_and_verbose(self):
        self.hub.rooted, self.hub.rel = True, K6_REL
        self.hub.write_backup()
        rc, out, err = self.run_text("--hub-ip", IP, "--no-kernel6")
        self.assertEqual(rc, 0)
        self.assertIn(f"Web UI: http://{IP}:8089/app/", out)
        self.assertNotIn("{", out)
        self.assertNotIn("[debug", err)
        rc, out, err = self.run_text("--hub-ip", IP, "--no-kernel6", "--verbose")
        self.assertIn("[debug:ssh] $ uname -r", err)
        self.assertNotIn("--password-stdin", self.inst.calls[-1][1], "plain text: the tools ask on the terminal")

    def test_text_prompts(self):
        rc, out, _ = self.run_text(inputs=["2", IP, "y"])
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.inst.calls[0][0], "root_hub_lan.py")

    def test_text_failure_names_the_hint(self):
        self.hub.root_rc = 1
        rc, out, _ = self.run_text("--method", "usb", inputs=["n"])
        self.assertEqual(rc, 1)
        self.assertIn("Install failed at step root", out)
        self.assertIn("Hint:", out)


BACKUP_SAVING = ih.text("backup.saving", "Stock backup of /cache and /data")


def counting_tool(*lines: str) -> str:
    """A tool that prints lines, each [progress] count as tools/progress.py writes it to a pipe"""
    return "".join(f"print({ln!r}, flush=True)\n" for ln in lines)


# A tool that writes the kernel in a part a stop must not cut, and would restart the Hub after it
UNCUT_TOOL = (f"import sys, time\nsys.path.insert(0, {str(REPO_DIR / 'tools')!r})\nimport uncut\n"
              "with uncut.section('writing the kernel'):\n    time.sleep(1)\n    print('kernel written', flush=True)\n"
              "time.sleep(30)\nprint('restarting', flush=True)\n")


class ToolQuestions(Base):
    """--json: the tools' questions become prompts; their stdin carries only the answers"""

    # every question of the tools install_hub.py runs, by a piece of its text: the prompt id it gets
    # (None: never asked, install_hub.py gives the answer on the command line)
    TOOL_QUESTIONS = {
        "Enter Wi-Fi password for": "wifi_password",
        "Enter Wi-Fi SSID (2.4 GHz)": "wifi_ssid",
        "SSID cannot be empty": "wifi_ssid",
        "latest official firmware": "firmware_update",
        "Enter Harmony Hub IP address": None,
        "battery-backed power source": "tool_confirm",
        "runs the stock kernel": "tool_confirm",
        "Write these local images": "tool_confirm",
        "icons": "icons",
        "Enter fallback Wi-Fi SSID": "fallback_wifi_ssid",
        "Enter fallback Wi-Fi password": "fallback_wifi_password",
    }

    @staticmethod
    def source_questions() -> list[tuple[str, str]]:
        """(where, text) of each input(), getpass() and ask_secret() question in the tools' source; an
        f-string's fields are kept as their expressions"""
        import ast

        def text(node):
            if isinstance(node, ast.Constant) and isinstance(node.value, str):
                return node.value
            if isinstance(node, ast.JoinedStr):
                return "".join(v.value if isinstance(v, ast.Constant) else ast.unparse(v.value) for v in node.values)
            return None

        found = []
        for rel in ("tools/root_hub_usb.py", "tools/root_hub_lan.py", "tools/install_kernel6.py", "build/deploy_hub.py"):
            for fn in ast.walk(ast.parse((REPO_DIR / rel).read_text())):
                if not isinstance(fn, ast.FunctionDef):
                    continue
                strings = {t.id: text(a.value) for a in ast.walk(fn) if isinstance(a, ast.Assign)
                           for t in a.targets if isinstance(t, ast.Name)}
                for call in ast.walk(fn):
                    if isinstance(call, ast.Call) and call.args and (
                            getattr(call.func, "id", None) == "input" or getattr(call.func, "attr", None) in ("getpass", "ask_secret")):
                        arg = call.args[0]
                        q = strings.get(arg.id) if isinstance(arg, ast.Name) else text(arg)
                        if q:   # None: ask_secret's own getpass(prompt), a parameter
                            found.append((f"{rel}:{call.lineno}", q))
        return found

    def test_each_tool_question_gets_its_prompt_id(self):
        """Taken from the tools' source: a reworded question fails here, not on a Hub"""
        questions = self.source_questions()
        for where, q in questions:
            keys = [k for k in self.TOOL_QUESTIONS if k in q]
            with self.subTest(where, question=q):
                self.assertEqual(len(keys), 1, "a question not in TOOL_QUESTIONS (or in two of its entries)")
                ids = [pid for pattern, pid, *_ in ih.QUESTIONS if re.search(pattern, q.rstrip("\n").lstrip("\n"))]
                self.assertEqual(ids[0] if ids else None, self.TOOL_QUESTIONS[keys[0]])
        self.assertEqual({k for k in self.TOOL_QUESTIONS if any(k in q for _, q in questions)}, set(self.TOOL_QUESTIONS),
                         "a TOOL_QUESTIONS entry no tool asks any more")

    def run_child(self, code: str, answers: list[dict], *argv, tool_argv=(), clock=None) -> tuple[int, str, io.StringIO]:
        """clock: the times the installer reads, one per count of the tool; the run is then in the
        backup step, started"""
        script = self.tmp / "tool.py"
        script.write_text(code)
        self.out = EventSink([])
        inp = io.StringIO("".join(json.dumps(a) + "\n" for a in answers) + "left for install_hub\n")
        args = ih.parse_args(list(argv))
        ui = ih.Ui(True, out=self.out, err=io.StringIO(), inp=inp, assume_yes=args.yes)
        self.ui, self.installer = ui, ih.Installer(ui, args)
        if clock is not None:
            times = iter(clock)
            self.installer.clock = lambda: next(times)
            self.installer.current = "backup"
            ui.step("backup", "start", BACKUP_SAVING)
        rc, text = self.installer.run_tool(script, list(tool_argv))
        return rc, text, inp

    def prompt(self, pid):
        return next(e for e in self.out.events if e["type"] == "prompt" and e["id"] == pid)

    def test_confirm_goes_to_the_tool_and_nothing_else(self):
        code = ("a = input('[?] Download and install latest official firmware (4.15.600) first? (y/N): ')\n"
                "print('got', repr(a))\n")
        rc, text, inp = self.run_child(code, [{"id": "firmware_update", "value": True}])
        self.assertEqual(rc, 0)
        self.assertIn("got 'y'", text)
        self.assertEqual(inp.read(), "left for install_hub\n", "the tool never reads the GUI's answers")
        p = self.prompt("firmware_update")
        self.assertEqual((p["kind"], p["default"]), ("confirm", False))
        self.assertTrue(p["label"].startswith("[?] Download and install latest official firmware (4.15.600)"))

    def test_tool_questions_carry_their_key_and_params(self):
        """The window translates a tool's question by its key, with what the question names; a question
        it has no key for keeps the tool's own words"""
        code = ("input('[?] Download and install latest official firmware (4.15.600) first? (y/N): ')\n"
                "input('Build icons.tar.gz now (about 1,350 icons: ...)? [Y/n] ')\n"
                "input('SSID cannot be empty. Enter Wi-Fi SSID: ')\n"
                "input(\"Enter Wi-Fi password for 'Home': \")\n"
                "input('    Enter fallback Wi-Fi SSID (leave blank to skip for Ethernet-only): ')\n"
                "input('Go on? [y/N] ')\n")
        rc, text, _ = self.run_child(code, [{"id": "firmware_update", "value": False}, {"id": "icons", "value": True},
                                            {"id": "wifi_ssid", "value": "Home"},
                                            {"id": "wifi_password", "value": PASSWORD},
                                            {"id": "fallback_wifi_ssid", "value": ""},
                                            {"id": "tool_confirm", "value": False}])
        self.assertEqual(rc, 0, text)
        self.assertEqual([(e["id"], e.get("key"), e.get("params")) for e in self.out.events if e["type"] == "prompt"],
                         [("firmware_update", "prompt.firmware_update", {"version": "4.15.600"}),
                          ("icons", "prompt.icons", {"file": "icons.tar.gz"}),
                          ("wifi_ssid", "prompt.wifi_ssid_empty", None),
                          ("wifi_password", "prompt.root_wifi_password", {"ssid": "Home"}),
                          ("fallback_wifi_ssid", "prompt.fallback_wifi_ssid", None),
                          ("tool_confirm", None, None)])

    def test_yes_still_asks_the_firmware_question_and_builds_the_icons(self):
        code = ("a = input('[?] Download and install latest official firmware (4) first? (y/N): ')\n"
                "b = input('Build icons.tar.gz now (about 1,350 device and activity icons: ...)? [Y/n] ')\n"
                "print('got', a, b)\n")
        rc, text, _ = self.run_child(code, [{"id": "firmware_update", "value": False}], "--yes")
        self.assertIn("got n y", text)
        self.assertEqual([e["id"] for e in self.out.events if e["type"] == "prompt"], ["firmware_update"])

    def test_text_and_secret_questions_of_the_real_tools(self):
        """The USB root tool's Wi-Fi questions and the deploy's fallback password, as the tools ask them
        with --password-stdin; stdin is no terminal (the GUI has no console)"""
        code = (f"import sys\nsys.path[:0] = [{str(REPO_DIR / 'tools')!r}, {str(REPO_DIR / 'build')!r}]\n"
                "import argparse, root_hub_usb, deploy_hub\n"
                "assert not sys.stdin.isatty() and '--password-stdin' in sys.argv\n"
                "s = input('\\nEnter Wi-Fi SSID (2.4 GHz): ')\n"
                "a = argparse.Namespace(wifi_pass=None, wifi_enc='WPA2-PSK', password_stdin=True)\n"
                "p = root_hub_usb.wifi_password(a, s)\n"
                "f = deploy_hub.HubDeployer(hub_host='hub.invalid', ssh_key='/k', password_stdin=True).ask_secret("
                "'    Enter fallback Wi-Fi password (blank for open network): ')\n"
                "print('got', s, p == f, len(p))\n")
        with mock.patch.dict(os.environ):
            os.environ.pop("HARMONY_WIFI_PASS", None)
            rc, text, _ = self.run_child(code, [{"id": "wifi_ssid", "value": "Home"},
                                                {"id": "wifi_password", "value": PASSWORD},
                                                {"id": "fallback_wifi_password", "value": PASSWORD}],
                                         tool_argv=["--password-stdin"])
        self.assertEqual(rc, 0, text)
        self.assertIn(f"got Home True {len(PASSWORD)}", text)
        self.assertEqual([e["id"] for e in self.out.events if e["type"] == "prompt"],
                         ["wifi_ssid", "wifi_password", "fallback_wifi_password"])
        self.assertEqual(self.prompt("wifi_password")["kind"], "secret")
        self.assertIn(PASSWORD, self.ui.secrets)
        self.assertNotIn(PASSWORD, self.out.getvalue())

    # a tool whose cleanup must run when it is stopped, as deploy_hub.py starts the Hub's services again;
    # the end of its input is a yes (deploy_hub.py's icon question), so only Ctrl+C stops it
    CLEANUP = ("import time\ntry:\n    try:\n        a = input('Go on? [y/N] ')\n    except EOFError:\n"
               "        a = 'y'\n    time.sleep(30)\nfinally:\n    print('services started again', flush=True)\n")

    def setUp(self):
        super().setUp()
        stop_wait = mock.patch.object(ih, "STOP_WAIT", 5)
        stop_wait.start()
        self.addCleanup(stop_wait.stop)

    def test_unknown_yes_no_question_and_cancel(self):
        with self.assertRaises(ih.Cancelled):
            self.run_child(self.CLEANUP, [{"id": "tool_confirm", "cancel": True}])
        self.assertEqual(self.prompt("tool_confirm")["label"], "Go on? [y/N]")
        self.assertIn("services started again", self.ui.err.getvalue(), str(self.installer.tool_stop))  # not killed
        self.assertIn("tool.py was stopped in the middle of its step and ended it", str(self.installer.tool_stop))

    def test_stop_from_the_window_reaches_the_tool_once(self):
        """--json: the window's Stop (SIGINT) reaches install_hub.py alone; the tool gets it and cleans up"""
        with mock.patch.object(ih.Installer, "answer", side_effect=KeyboardInterrupt), \
                self.assertRaises(KeyboardInterrupt):
            self.run_child(self.CLEANUP, [])
        self.assertIn("services started again", self.ui.err.getvalue())

    def started(self, code: str) -> subprocess.Popen:
        """a child tool that has printed its first line (its Ctrl+C handling is in place)"""
        proc = subprocess.Popen([sys.executable, "-c", "print('ready', flush=True)\n" + code],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                start_new_session=True, bufsize=0)   # stop_tool reads the pipe itself
        self.addCleanup(lambda: (proc.kill(), proc.wait(), proc.stdout.close()))
        self.assertEqual(proc.stdout.readline(), b"ready\n")
        return proc

    def stop(self, proc, name="deploy_hub.py", interrupted=False, uncut=False) -> tuple[ih.Installer, str]:
        """uncut: the tool's next line starts a part a stop must not cut, read before the stop as run_tool
        reads it"""
        ui = ih.Ui(True, out=EventSink([]), err=io.StringIO())
        inst = ih.Installer(ui, ih.parse_args([]))
        if uncut:
            inst.track(proc.stdout.readline().rstrip(b"\n"))
        chunks: list[bytes] = []
        with slow_to_end(proc, inst) if uncut else contextlib.nullcontext():
            inst.stop_tool(proc, pathlib.Path(name), chunks, interrupted)
        return inst, b"".join(chunks).decode()

    def test_windows_kills_at_once_and_starts_the_services_again(self):
        """No SIGINT on Windows, and the end of input is an answer for the tools (CLEANUP goes on): a
        cancel kills the tool at once; a killed deploy has the Hub's services started again over SSH"""
        import importlib.util
        import time
        deploy = REPO_DIR / "build" / "deploy_hub.py"
        spec = importlib.util.spec_from_file_location("deploy_hub_restart", deploy)
        deploy_hub = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(deploy_hub)
        for script, ssh_rc in ((deploy, 0), (deploy, 255), (self.tmp / "root_hub_usb.py", 0)):
            with self.subTest(script.name, ssh_rc=ssh_rc):
                proc = self.started(self.CLEANUP)
                ui = ih.Ui(True, out=EventSink([]), err=io.StringIO())
                inst = ih.Installer(ui, ih.parse_args(["--hub-ip", IP]))
                sent = []
                inst.ssh = lambda cmd: sent.append(cmd) or subprocess.CompletedProcess([], ssh_rc, "", "")
                start = time.monotonic()
                with mock.patch.object(ih, "WINDOWS", True):
                    inst.stop_tool(proc, script, [], interrupted=False)
                self.assertLess(time.monotonic() - start, 3, "killed, not waited for")
                self.assertTrue(str(inst.tool_stop).startswith(f"{script.name} was killed in the middle of its step"))
                if script == deploy:
                    self.assertEqual(sent, [deploy_hub.HubDeployer.RESTART_CMD])
                    self.assertIn("started again" if ssh_rc == 0 else f"init.sh start on {IP}", str(inst.tool_stop))
                else:
                    self.assertEqual(sent, [])
        proc = self.started(UNCUT_TOOL)
        with mock.patch.object(ih, "WINDOWS", True):
            inst, out = self.stop(proc, name="install_kernel6.py", uncut=True)
        self.assertIn("kernel written", out, "never in the middle of its kernel write")
        self.assertNotIn("restarting", out, "killed once the write has ended")

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_a_stop_reaches_a_silent_tool_at_once(self):
        """A SIGINT handled while install_hub.py waits for a silent tool's output (sent here to another
        thread, as one that lands just before the read) stops the tool now, not at its next line"""
        import threading
        import time
        code = ("import time\ntry:\n    print('ready', flush=True)\n    time.sleep(30)\n    print('step ended')\n"
                "except KeyboardInterrupt:\n    print('stopped', flush=True)\n")

        def stop_later():
            wait_for(lambda: hasattr(self, "ui") and "ready" in self.ui.err.getvalue(), 30)
            time.sleep(0.5)   # install_hub.py waits for the next line by then
            signal.pthread_kill(threading.get_ident(), signal.SIGINT)

        threading.Thread(target=stop_later).start()
        with self.assertRaises(KeyboardInterrupt):
            self.run_child(code, [])
        self.assertNotIn("step ended", self.ui.err.getvalue(), "the stop waited for the tool's next line")
        self.assertIn("stopped", self.ui.err.getvalue())

    def test_killed_only_after_the_time_limit(self):
        """Ctrl+C in a terminal reached the tool already: it is not sent a second one, which would cut
        its cleanup short; a tool that does not end is killed after STOP_WAIT"""
        proc = self.started("import signal, time\nsignal.signal(signal.SIGINT, lambda *a: print('second ctrl+c'))\n"
                            "time.sleep(30)\n")
        with mock.patch.object(ih, "STOP_WAIT", 1):
            inst, out = self.stop(proc, interrupted=True)
        self.assertNotIn("second ctrl+c", out)
        self.assertIsNotNone(proc.poll())
        self.assertIn("was killed: the Hub may be half done", str(inst.tool_stop))

    def test_a_second_ctrl_c_kills_the_tool(self):
        proc = self.started("import signal, time\nsignal.signal(signal.SIGINT, signal.SIG_IGN)\ntime.sleep(30)\n")
        real_wait, second = proc.wait, [KeyboardInterrupt()]

        def wait(timeout=None):
            if second:
                raise second.pop()
            return real_wait(timeout)
        inst = ih.Installer(ih.Ui(True, out=EventSink([]), err=io.StringIO()), ih.parse_args([]))
        with mock.patch.object(proc, "wait", wait), self.assertRaises(KeyboardInterrupt):
            inst.stop_tool(proc, pathlib.Path("deploy_hub.py"), [], interrupted=True)
        self.assertIsNotNone(real_wait(5), "killed")
        self.assertEqual((inst.tool_stop.key, inst.tool_stop.params), ("stop.killed_half", {"tool": "deploy_hub.py"}))
        self.assertEqual(str(inst.tool_stop), "deploy_hub.py was killed in the middle of its step: the Hub may be half done")

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_kernel_tool_ends_its_write(self):
        """Its SIGINT is held until the write has ended, past the time limit; then it stops there"""
        proc = self.started(UNCUT_TOOL)
        with mock.patch.object(ih, "STOP_WAIT", 0.5):
            inst, out = self.stop(proc, name="install_kernel6.py", uncut=True)
        self.assertIn("kernel written", out)
        self.assertNotIn("restarting", out)
        self.assertEqual(inst.tool_stop.key, "stop.ended")

    def test_a_tool_that_ends_inside_its_uncut_part_lets_the_window_stop_again(self):
        """A tool that fails (or is killed) in the middle of such a part never says it ended: run_tool does"""
        code = (f"import sys\nsys.path.insert(0, {str(REPO_DIR / 'tools')!r})\nimport uncut\n"
                "with uncut.section('writing the kernel'):\n    import os\n    os._exit(3)\n")
        rc, _, _ = self.run_child(code, [])
        self.assertEqual(rc, 3)
        self.assertFalse(self.installer.tool_uncut)
        steps = [e for e in self.out.events if e["type"] == "step"]
        self.assertEqual([e.get("uncut", False) for e in steps], [True, False])

    def counts(self) -> list[dict]:
        return [{k: v for k, v in e.items() if k not in ("v", "type", "id", "status")}
                for e in self.out.events if e["type"] == "step" and e["status"] == "progress"]

    def test_a_tools_counts_are_progress_events_at_most_once_a_second(self):
        rc, text, _ = self.run_child(counting_tool("[progress] 0 / 1000 bytes", "[progress] 400 / 1000 bytes",
                                                   "[progress] 700 / 1000 bytes", "[progress] 1000 / 1000 bytes"),
                                     [], clock=[0.0, 0.5, 1.2, 1.3])
        self.assertEqual(rc, 0)
        keyed = {"message": str(BACKUP_SAVING), "key": "backup.saving"}
        self.assertEqual(self.counts(), [
            {**keyed, "done_bytes": 0, "total_bytes": 1000, "percent": 0},
            {**keyed, "done_bytes": 700, "total_bytes": 1000, "percent": 70},
            {**keyed, "done_bytes": 1000, "total_bytes": 1000, "percent": 100},   # the end, however soon
        ])
        self.assertFalse([e for e in self.out.events if e["type"] == "log" and "[progress]" in e["message"]],
                         "a count is an event, not a debug line")
        self.assertIn("[progress] 400 / 1000 bytes", text, "the tool's output keeps it")

    def test_an_unknown_total_and_a_wait_send_no_percentage(self):
        self.run_child(counting_tool("[progress] 300 / ? bytes", "[progress] 120 / 600 s", "[progress] 7 / ? s"),
                       [], clock=[0.0, 2.0, 4.0])
        self.assertEqual([{k: v for k, v in c.items() if k not in ("message", "key")} for c in self.counts()],
                         [{"done_bytes": 300}, {"elapsed_s": 120, "limit_s": 600}, {"elapsed_s": 7}])

    def test_a_count_past_its_total_or_of_an_empty_transfer_stays_valid(self):
        self.run_child(counting_tool("[progress] 1200 / 1000 bytes", "[progress] 0 / 0 bytes"), [],
                       clock=[0.0, 2.0])
        self.assertEqual([(c["done_bytes"], c.get("total_bytes")) for c in self.counts()], [(1000, 1000), (0, None)])

    def test_another_step_sends_its_first_count_at_once(self):
        self.run_child("", [], clock=[0.0, 0.1, 0.2])
        self.installer.count("bytes", 10, 100)
        self.installer.current = "kernel6"
        self.ui.step("kernel6", "start", ih.text("kernel6.switching", "Switching to the Linux 6.18 system"))
        self.installer.count("bytes", 20, 100)
        self.installer.count("bytes", 30, 100)   # the same step within the second: left out
        self.assertEqual([(c["key"], c["done_bytes"]) for c in self.counts()],
                         [("backup.saving", 10), ("kernel6.switching", 20)])

    def test_counts_inside_an_uncut_part_keep_it(self):
        code = (f"import sys\nsys.path.insert(0, {str(REPO_DIR / 'tools')!r})\nimport uncut\n"
                "with uncut.section('writing the kernel'):\n    print('[progress] 5 / 10 bytes', flush=True)\n")
        self.run_child(code, [], clock=[0.0])
        self.assertEqual([(c.get("uncut", False), c["key"], c.get("done_bytes")) for c in self.counts()],
                         [(True, "stop.uncut", None), (True, "stop.uncut", 5), (False, "backup.saving", None)])

    def test_a_tool_without_counts_sends_none(self):
        self.run_child(counting_tool("Uploading", "done"), [], clock=[])
        self.assertEqual(self.counts(), [])

    def test_tool_output_is_utf8(self):
        rc, text, _ = self.run_child("import os\nprint('encoding', os.environ.get('PYTHONIOENCODING'))\n", [])
        self.assertIn("encoding utf-8", text, "a Windows code page cannot stop the tool on an SSID")

    def test_plain_lines_are_not_questions(self):
        rc, text, inp = self.run_child("print('Step 1: done')\nprint('ok? [y/N] seen')\n", [])
        self.assertEqual(rc, 0)
        self.assertFalse(any(e["type"] == "prompt" for e in self.out.events))


class Process(Case):
    """The real program: with --json, stdout has only JSON lines, also what ssh prints"""

    def test_stdout_is_only_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            fake_ssh = t / "bin" / "ssh"
            fake_ssh.parent.mkdir()
            fake_ssh.write_text(f"#!/bin/sh\necho \"$*\" >> {t / 'ssh.log'}\necho 'noise on stdout'\n"
                                f"printf '%s' '{HOST_KEY_ERR}' >&2\nexit 255\n")
            fake_ssh.chmod(0o755)
            env = {**os.environ, "PATH": f"{fake_ssh.parent}{os.pathsep}{os.environ['PATH']}", "HOME": tmp,
                   "HARMONY_KNOWN_HOSTS": str(t / "kh"), "HNG_BACKUP_DIR": str(t / "b")}
            res = subprocess.run([sys.executable, str(REPO_DIR / "tools" / "install_hub.py"), "--json",
                                  "--hub-ip", IP], env=env,
                                 input='{"id":"host_key","value":true}\n{"id":"host_key","cancel":true}\n',
                                 capture_output=True, text=True, timeout=60)
            log = [ln for ln in (t / "ssh.log").read_text().splitlines() if ln]
        lines = res.stdout.splitlines()
        events = [json.loads(ln) for ln in lines]
        for e in events:
            check_event(e)
        self.assertEqual(events[-1]["status"], "cancelled")
        self.assertEqual(res.returncode, 2)
        self.assertTrue(any(e["type"] == "log" and e["source"] == "hub" and "noise on stdout" in e["message"]
                            for e in events), "the Hub's answer is a debug line")
        self.assertTrue(any(e["type"] == "prompt" and e["id"] == "host_key" for e in events))
        self.assertEqual(sum(e["type"] == "prompt" for e in events), 2, "asked again after the reset")
        self.assertIn({"v": 1, "type": "log", "level": "debug", "source": "ssh", "message": f"$ {ih.PROBE}"}, events)
        self.assertIn("SSH host key", res.stderr, "reset_host's own text goes to stderr")
        self.assertIn("-o BatchMode=yes", log[0])
        self.assertIn("HostKeyAlias=", log[0], "the shared host key options")
        # the login of the session the commands share (tools/ssh_session.py: PROBE then goes over its stdin)
        self.assertTrue(log[0].endswith(f"root@{IP} {ih.install_core.ssh_session.SHELL}"), log[0])

    def test_no_ssh_client(self):
        with tempfile.TemporaryDirectory() as tmp:
            res = subprocess.run([sys.executable, str(REPO_DIR / "tools" / "install_hub.py"), "--json", "--hub-ip", IP],
                                 env={**os.environ, "PATH": tmp}, capture_output=True, text=True, timeout=60)
        events = [json.loads(ln) for ln in res.stdout.splitlines()]
        check_event(events[-1])
        self.assertEqual((res.returncode, events[-1]["error"]["code"]), (1, "no_ssh_client"))
        self.assertEqual(events[-1]["hub"], {"address": IP}, "the address given, as in every result")
        self.assertIn("OpenSSH", events[-1]["error"]["hint"])
        self.assertEqual(res.stderr, "", "no traceback")


class Texts(Case):
    """The texts a window translates: one English per key, whose fields are its params"""

    def test_each_text_call(self):
        import ast
        tree = ast.parse((REPO_DIR / "tools/install_hub.py").read_text())
        english: dict[str, str] = {}
        for call in ast.walk(tree):
            if not (isinstance(call, ast.Call) and getattr(call.func, "id", None) == "text"):
                continue
            key, template = call.args
            with self.subTest(ast.unparse(call)):
                self.assertIsInstance(key, ast.Constant, "a literal key, which the window's test finds")
                self.assertRegex(key.value, SCRIPT_KEY)
                fields = {f for n in ast.walk(template) if isinstance(n, ast.Constant) and isinstance(n.value, str)
                          for f in re.findall(r"\{(\w+)\}", n.value)}
                self.assertEqual(fields, {k.arg for k in call.keywords}, "each field is a param, each param a field")
                self.assertEqual(english.setdefault(key.value, ast.unparse(template)), ast.unparse(template),
                                 "one English per key")

    def test_question_keys(self):
        """A tool question's key is its own: never one of a text() call, whose English differs"""
        import ast
        tree = ast.parse((REPO_DIR / "tools/install_hub.py").read_text())
        text_keys = {c.args[0].value for c in ast.walk(tree)
                     if isinstance(c, ast.Call) and getattr(c.func, "id", None) == "text"}
        keys = [key for *_, key in ih.QUESTIONS if key]
        self.assertEqual(len(keys), len(set(keys)), "one question per key")
        self.assertFalse(set(keys) & text_keys, "a key shared with a text() call")
        for pattern, pid, _, _, key in ih.QUESTIONS:
            with self.subTest(pid):
                self.assertTrue(key is None or SCRIPT_KEY.fullmatch(key))
                self.assertEqual(key is None, pid == "tool_confirm", "only an unknown question keeps the tool's words")

    def test_a_param_is_text_a_number_or_a_message(self):
        t = ih.text("root.x", "{a} {b} {c}", a=pathlib.Path("/p"), b=3, c=ih.text("root.y", "y"))
        self.assertEqual(str(t), "/p 3 y")
        self.assertEqual(t.params, {"a": "/p", "b": 3, "c": ih.Text("root.y", "y")})
        ui = ih.Ui(True, out=io.StringIO())
        self.assertEqual(ui.keyed(t), {"key": "root.x", "params": {"a": "/p", "b": 3, "c": {"key": "root.y"}}})
        self.assertEqual(ui.keyed(ih.Text(None, "a tool's question")), {}, "no key: the window shows the English")
        self.assertEqual(ui.keyed("plain"), {})


class KnownHosts(Case):
    def test_a_known_hosts_file_that_cannot_be_written(self):
        out = EventSink([])
        with mock.patch.object(ih, "json_stdout", return_value=out), \
                mock.patch.object(ih.shutil, "which", return_value="/bin/ssh"), \
                mock.patch.object(ih.ssh_hostkeys, "known_hosts_problem", return_value="/k/known_hosts is not a regular file"):
            self.assertEqual(ih.main(["--json"]), 1)
        err = out.events[-1]["error"]
        self.assertEqual((err["code"], err["message"], err["key"], err["params"], err["hint_key"]),
                         ("known_hosts", "/k/known_hosts is not a regular file", "error.known_hosts",
                          {"problem": "/k/known_hosts is not a regular file"}, "hint.known_hosts"))


class Stdin(Case):
    def test_answers_are_read_as_utf8_whatever_the_locale(self):
        stdin = io.TextIOWrapper(io.BytesIO('{"id":"wifi_ssid","value":"Café"}\n'.encode()), encoding="cp1252")
        with mock.patch("sys.stdin", stdin), mock.patch.object(ih, "json_stdout", return_value=io.StringIO()), \
                mock.patch.object(ih.shutil, "which", return_value="/bin/ssh"), \
                mock.patch.object(ih.ssh_hostkeys, "known_hosts_problem", return_value=None), \
                mock.patch.object(ih, "install", lambda ui, inst: ui.inp.readline()):
            self.assertIn('"Café"', ih.main(["--json"]))


class WebUi(Case):
    def test_answers_only_with_200(self):
        import http.server
        import threading

        class Handler(http.server.BaseHTTPRequestHandler):
            code = 200

            def do_GET(self):
                self.send_response(Handler.code)
                self.end_headers()

            def log_message(self, *a):
                pass

        srv = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        out = EventSink([])
        inst = ih.Installer(ih.Ui(True, out=out, err=io.StringIO()), ih.parse_args(["--hub-ip", "127.0.0.1"]))
        with mock.patch.object(ih, "WEB_UI_PORT", srv.server_port):
            self.assertTrue(inst.web_ui_answers())
            self.assertIn(f"GET http://127.0.0.1:{srv.server_port}/app/", [e["message"] for e in out.events])
            Handler.code = 503
            self.assertFalse(inst.web_ui_answers())
        srv.shutdown()
        srv.server_close()
        with mock.patch.object(ih, "WEB_UI_PORT", srv.server_port):
            self.assertFalse(inst.web_ui_answers(), "nothing listening")

    def test_relocated_ip_helper_validates_private_ipv4(self):
        self.assertEqual(ih._relocated_ip("done\nHUB_RELOCATED_IP=192.168.1.127\n"), "192.168.1.127")
        self.assertIsNone(ih._relocated_ip("HUB_RELOCATED_IP=8.8.8.8\n"))
        self.assertIsNone(ih._relocated_ip("HUB_RELOCATED_IP=127.0.0.1\n"))
        self.assertIsNone(ih._relocated_ip("HUB_RELOCATED_IP=not-an-ip\n"))
        self.assertIsNone(ih._relocated_ip("no marker here\n"))


class VerifyRelocation(unittest.TestCase):
    def test_step_verify_relocates_with_strict_pinned_key(self):
        sink = EventSink([])
        ui = ih.Ui(True, out=sink, err=io.StringIO())
        inst = ih.Installer(ui, ih.parse_args(["--hub-ip", "192.168.1.127"]))
        inst.key = None
        found = [
            ih.hub_discovery.FoundHub(ih.hub_discovery.NG, "192.168.2.99", "Other", "4.1.2"),
            ih.hub_discovery.FoundHub(ih.hub_discovery.NG, "192.168.1.128", "Pro 2400", "4.1.2"),
        ]
        with mock.patch.object(inst, "ssh", return_value=mock.Mock(returncode=255, stdout="")), \
             mock.patch.object(ih.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
             mock.patch.object(ih.install_kernel6, "find_key", return_value="/tmp/owner_key"), \
             mock.patch.object(inst, "find_hubs", return_value=found), \
             mock.patch.object(ih.subprocess, "run", return_value=mock.Mock(returncode=0, stdout="1234\n")) as run_mock, \
             mock.patch.object(ih.ssh_hostkeys, "record_pinned_keys") as rec_mock, \
             mock.patch.object(inst, "web_ui_answers", return_value=True), \
             mock.patch.object(inst, "update_plugins", return_value=[]), \
             mock.patch.object(inst, "run", side_effect=inst.step_verify):
            rc = ih.install(ui, inst)
        self.assertEqual(rc, 0)
        self.assertEqual(inst.ip, "192.168.1.128")
        cmd = run_mock.call_args[0][0]
        self.assertIn("StrictHostKeyChecking=yes", cmd)
        self.assertNotIn("StrictHostKeyChecking=no", cmd)
        self.assertIn("-i", cmd)
        self.assertEqual(cmd[cmd.index("-i") + 1], "/tmp/owner_key")
        rec_mock.assert_called_once_with("192.168.1.128", ["ssh-ed25519 AAAA1"])
        moved = [e for e in sink.events if e.get("key") == "verify.moved"]
        self.assertEqual(len(moved), 1)
        self.assertEqual(moved[0].get("params"), {"old": "192.168.1.127", "new": "192.168.1.128"})
        result = [e for e in sink.events if e.get("type") == "result"][-1]
        self.assertEqual(result["hub"]["address"], "192.168.1.128")
        self.assertEqual(result["hub"]["web_ui"], "http://192.168.1.128:8089/app/")

    def test_step_verify_fails_when_no_pinned_candidate_matches(self):
        out = EventSink([])
        inst = ih.Installer(ih.Ui(True, out=out, err=io.StringIO()), ih.parse_args(["--hub-ip", "192.168.1.127"]))
        with mock.patch.object(inst, "ssh", return_value=mock.Mock(returncode=255, stdout="")), \
             mock.patch.object(ih.ssh_hostkeys, "pinned_keys_for_host", return_value=["ssh-ed25519 AAAA1"]), \
             mock.patch.object(inst, "find_hubs", return_value=[]):
            with self.assertRaises(ih.StepFailed) as ctx:
                inst.step_verify()
        self.assertEqual(ctx.exception.code, "verify_failed")


if __name__ == "__main__":
    unittest.main()
