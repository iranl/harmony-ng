#!/usr/bin/env python3
"""tools/install_remote.py against a fake remote: the tools it runs, ssh and the USB state are replaced.

- each kind of remote: stock in USB HID mode, stock on its USB network, stock already open, Linux 6.18;
- the order rule: nothing written to a stock remote after the root before a checked backup;
- every line of --json against docs/INSTALL_HUB_EVENTS.md (the remote's events), result last;
- detect: no remote, no USB access, a USB network that does not answer (the restart hint), a remote
  plugged in late, the Windows driver (asked, installed, refused, still missing), a key that does not log in;
- the remote's network adapter with only a 169.254.x.x address (a static one set, refused, the command on
  Linux and macOS), and a remote that answers a ping but not SSH;
- prompts (the switch, --yes), the tools' own questions (their source read), stops (the remote's texts);
- the message keys: each made by a test, one English per key across install_hub.py and install_core.py.
"""

from __future__ import annotations

import ast
import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import install_core  # noqa: E402
import install_remote as ir  # noqa: E402
from test_progress import COUNTS, check_counts  # noqa: E402
from test_uncut import slow_to_end  # noqa: E402

UsbMode = ir.usb_state.UsbMode
IP = ir.REMOTE_IP
STOCK_REL, K6_REL = "2.6.37-ge384483", "6.18.2-harmony"
GUID = "{4D36E972-E325-11CE-BFC1-08002BE10318}"
REMOTE_UI = b"remote_ui of this release"
REMOTE_UI_MD5 = hashlib.md5(REMOTE_UI).hexdigest()
SCRIPT_KEY = re.compile(r"(?:detect|network|wifi|root|backup|kernel6|deploy|verify|prompt|error|hint|stop)\.[a-z0-9_]+")
MADE: set[str] = set()   # the message keys the tests made the script produce
REAL_TEXT = ir.text


def made_text(key, template, **params):
    MADE.add(key)
    return REAL_TEXT(key, template, **params)


def setUpModule():
    ir.text = made_text


def tearDownModule():
    """Every message key of install_remote.py is made by a test, when the whole module ran"""
    ir.text = REAL_TEXT
    if unittest.defaultTestLoader.getTestCaseNames(Keys) and Keys.ran_all:
        missing = sorted(source_keys("tools/install_remote.py") - MADE)
        assert not missing, f"message keys no test makes: {missing}"


def source_keys(rel: str) -> set[str]:
    tree = ast.parse((REPO_DIR / rel).read_text())
    return {n.value for n in ast.walk(tree) if isinstance(n, ast.Constant) and isinstance(n.value, str)
            and SCRIPT_KEY.fullmatch(n.value)}


def check_keyed(obj: dict, prefix: str = "") -> None:
    key, params = obj.get(f"{prefix}key"), obj.get(f"{prefix}params")
    assert key is None or SCRIPT_KEY.fullmatch(key), obj
    if key:
        MADE.add(key)
    assert params is None or (key is not None and isinstance(params, dict) and params), obj
    for value in (params or {}).values():
        assert isinstance(value, (str, int)) or (isinstance(value, dict) and "key" in value), obj


def check_event(obj: dict) -> None:
    """One event of install_remote.py --json, or AssertionError"""
    assert obj.get("v") == 1, obj
    t, have = obj.get("type"), set(obj) - {"v", "type"}
    if t == "step":
        assert {"id", "status", "message", "key"} <= have <= {"id", "status", "message", "key", "params", "uncut",
                                                              "skippable", "speed", "percent", *COUNTS}, obj
        assert obj.get("skippable", True) is True and not {"skippable", "speed"} & have or obj["status"] == "progress"
        check_counts(obj)
        assert obj["id"] in ir.STEPS and obj["status"] in {"start", "progress", "done", "skipped", "failed"}, obj
        assert obj.get("uncut", True) is True and ("uncut" not in obj or obj["status"] == "progress"), obj
        check_keyed(obj)
    elif t == "prompt":
        assert {"id", "kind", "label"} <= have <= {"id", "kind", "label", "key", "params", "default"}, obj
        assert "key" in obj or obj["id"] == "tool_confirm", obj
        assert obj["kind"] == "confirm" and isinstance(obj.get("default", False), bool), obj
        check_keyed(obj)
    elif t == "log":
        assert {"level", "message"} <= have <= {"level", "message", "source"}, obj
        assert obj.get("source", "tool") in {"tool", "usb", "ssh", "remote"}, obj
    elif t == "result":
        assert {"status"} <= have <= {"status", "remote", "backup", "rollback", "speed", "error"}, obj
        assert obj.get("rollback", "none") == "none", obj
        assert "speed" not in obj or (set(obj["speed"]) == {"up_kbps", "down_kbps", "slow"}
                                      and isinstance(obj["speed"]["slow"], bool)), obj
        assert ("remote" in obj) == (obj["status"] == "ok") == ("error" not in obj), obj
        if "remote" in obj:
            assert obj["remote"]["address"] == IP and isinstance(obj["remote"]["paired"], bool), obj
            assert set(obj["remote"]) <= {"address", "version", "paired"}, obj
        if "error" in obj:
            error = obj["error"]
            assert {"step", "code", "message", "hint", "key", "hint_key"} <= set(error), obj
            assert error["step"] in ir.STEPS, obj
            check_keyed(error), check_keyed(error, "hint_")
    else:
        raise AssertionError(f"not an event of install_remote.py: {obj}")


class FakeRemote:
    """What is on USB, and what the tools do to the remote"""

    def __init__(self, backups: pathlib.Path):
        self.backups = backups
        self.states: list[ir.usb_state.UsbState] = []   # the USB states read in turn (the last one stays)
        self.rel = STOCK_REL
        self.rooted = False              # root logs in over SSH
        self.ui_running = False
        self.ui_starts_after = 0         # SSH checks before remote_ui runs after the deploy
        self.ui_md5 = REMOTE_UI_MD5
        self.ssh_down = False            # SSH fails from the verify on
        self.root_rc = self.prepare_rc = self.kernel6_rc = self.deploy_rc = 0
        self.kernel6_out = ""            # what install_remote_kernel6.py prints
        self.root_backup = True          # setup_remote.py takes the backup
        self.root_out = "[+] SUCCESS\n"  # what setup_remote.py prints
        self.backup_out = ""             # what setup_remote.py --backup prints
        self.backup_works = True         # setup_remote.py --backup
        self.ssh_after_root = True
        self.driver_works = True
        self.driver_exit = 1             # setup_remote_driver.ps1's exit status when it does not work
        self.driver_fixes = True         # the driver brings the USB network up
        self.address_allowed = True      # the user accepts Windows' administrator request
        self.after_address: list[ir.usb_state.UsbState] = []   # the USB states once the address is set
        self.pings = False               # the remote answers a ping
        self.interrupt_in: str | None = None
        self.checks = 0
        self.hub = False                 # a Harmony Hub is on USB
        self.paired = True               # the remote keeps a pairing with a Hub

    def usb(self, mode: str, ssh: bool = False, http: bool = False, **fields) -> ir.usb_state.UsbState:
        return ir.usb_state.UsbState(mode=mode, ssh_reachable=ssh, http_reachable=http, **fields)

    def stock_hid(self) -> None:
        self.states = [self.usb(UsbMode.USB_HID, fw_version="4.15.330", fw_skin=111)]

    def stock_http(self) -> None:
        self.states = [self.usb(UsbMode.USB_ETHERNET, http=True)]

    def opened(self, rel: str) -> None:
        self.rel, self.rooted = rel, True
        self.states = [self.usb(UsbMode.USB_ETHERNET, ssh=True)]

    def no_address(self, **fields) -> ir.usb_state.UsbState:
        return self.usb(UsbMode.USB_ETHERNET, adapter_guid=GUID, ip_address="169.254.12.34", needs_address=True,
                        **fields)

    def with_address(self, **answers) -> ir.usb_state.UsbState:
        return self.usb(UsbMode.USB_ETHERNET, adapter_guid=GUID, ip_address="192.168.2.2", ip_valid=True, **answers)

    def write_backup(self) -> None:
        self.backups.mkdir(parents=True, exist_ok=True)
        path = self.backups / f"remote_backup_{len(list(self.backups.glob('*.tar'))):04d}.tar"
        with tarfile.open(path, "w") as tar:
            info = tarfile.TarInfo("data/x")
            info.size = 3
            tar.addfile(info, io.BytesIO(b"abc"))


class FakeInstaller(ir.Installer):
    def __init__(self, ui, args, remote: FakeRemote, timeline: list, tmp: pathlib.Path):
        super().__init__(ui, args)
        self.remote, self.timeline, self.tmp = remote, timeline, tmp
        self.calls: list[tuple[str, list[str]]] = []
        self.envs: list[dict[str, str]] = []   # the environment each tool got from the script
        self.driver_runs = 0
        self.addressed: list[str] = []   # the adapters given a static address
        self.pinged_from: list[str] = []

    def usb_state(self):
        r = self.remote
        self.timeline.append(("usb",))
        return r.states.pop(0) if len(r.states) > 1 else r.states[0]

    def hub_on_usb(self):
        return self.remote.hub

    def install_driver(self):
        self.driver_runs += 1
        self.driver_exit = 0 if self.remote.driver_works else self.remote.driver_exit
        if self.remote.driver_fixes:
            self.remote.states = [self.remote.usb(UsbMode.USB_ETHERNET, http=True)]
        return self.remote.driver_works

    def set_address(self, adapter_guid):
        self.addressed.append(adapter_guid)
        if self.remote.address_allowed:
            self.remote.states = self.remote.after_address
        return self.remote.address_allowed

    def ping(self, source):
        self.pinged_from.append(source)
        return self.remote.pings

    def remote_ui_file(self):
        local = self.tmp / "remote_ui"
        local.write_bytes(REMOTE_UI)
        return local

    def run_tool(self, script, argv, env=None):
        """Installer.run_tool (what it reads in the output), over fake_tool instead of the tools"""
        def run(_, *a):   # as the real one: each whole line goes to track() as it comes
            rc, out = self.fake_tool(*a)
            for line in out.splitlines():
                self.track(line.encode())
            return rc, out

        with mock.patch.object(install_core.ToolSteps, "run_tool", run):
            return super().run_tool(script, argv, env)

    def fake_tool(self, script, argv, env=None):
        name, r = script.name, self.remote
        self.calls.append((name, list(argv)))
        self.envs.append(dict(env or {}))
        self.timeline.append(("tool", name, "--backup" in argv))
        if r.interrupt_in == name:
            raise KeyboardInterrupt
        if name == "setup_remote.py" and "--backup" in argv:
            if r.backup_works:
                r.write_backup()
            return 0, r.backup_out
        if name == "setup_remote.py":
            if r.root_rc:
                return r.root_rc, "[-] Error\n"
            r.rooted = r.ssh_after_root
            if r.root_backup:
                r.write_backup()
            return 0, r.root_out
        if name == "deploy_remote.py" and r.rel == STOCK_REL:
            return r.prepare_rc, ""
        if name == "deploy_remote.py":
            r.ui_running = not r.deploy_rc
            return r.deploy_rc, ""
        if name == "install_remote_kernel6.py":
            if not r.kernel6_rc:
                r.rel = K6_REL
            return r.kernel6_rc, r.kernel6_out
        raise AssertionError(name)

    def ssh(self, command):
        r = self.remote
        self.ui.debug("ssh", f"$ {command}")
        self.timeline.append(("ssh", command))
        if not r.rooted or r.ssh_down and command == ir.REMOTE_UI:
            return subprocess.CompletedProcess([], 255, "", "Permission denied (publickey).")
        if command == ir.PROBE:
            return subprocess.CompletedProcess([], 0, r.rel + "\n", "")
        if command == ir.REMOTE_UI:
            r.checks += 1
            running = r.ui_running and r.checks > r.ui_starts_after
            out = f"pid={'412' if running else ''}\n{r.ui_md5}  /data/remote_ui\n" + ("paired\n" if r.paired else "")
            return subprocess.CompletedProcess([], 0, out, "")
        raise AssertionError(command)


class EventSink(io.StringIO):
    def __init__(self, timeline: list):
        super().__init__()
        self.timeline, self.events = timeline, []

    def write(self, s):
        for line in s.splitlines():
            obj = json.loads(line)
            check_event(obj)
            self.events.append(obj)
            self.timeline.append(("event", obj))
        return super().write(s)


class Base(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)
        self.backups = self.tmp / "backups"
        patcher = mock.patch.dict(os.environ, {"HNG_BACKUP_DIR": str(self.backups), "SSH_KEY": "/k/id"})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.clock = [0.0]
        mock.patch.object(ir.time, "monotonic", lambda: self.clock[0]).start()
        mock.patch.object(ir.time, "sleep", lambda s: self.clock.__setitem__(0, self.clock[0] + s)).start()
        self.addCleanup(mock.patch.stopall)
        self.remote = FakeRemote(self.backups / "remote")
        self.remote.stock_hid()
        self.timeline: list = []

    def run_json(self, *argv, answers=None) -> int:
        args = ir.parse_args(["--json", *argv])
        self.out = EventSink(self.timeline)
        inp = io.StringIO("".join(json.dumps(a) + "\n" for a in (answers or [])))
        ui = ir.Ui(True, out=self.out, err=io.StringIO(), inp=inp, assume_yes=args.yes)
        self.inst = FakeInstaller(ui, args, self.remote, self.timeline, self.tmp)
        rc = ir.install(ui, self.inst)
        self.events = self.out.events
        self.assertEqual([e["type"] for e in self.events].count("result"), 1)
        self.assertEqual(self.events[-1]["type"], "result", "the result is the last line")
        self.assertEqual(rc == 0, self.result["status"] == "ok", "exit code 0 only for ok")
        self.assertNotRegex(self.result.get("error", {}).get("hint", ""), r"(^|\s)--[a-z]|install_remote\.py",
                            "the window takes no options")
        return rc

    def run_text(self, *argv, inputs=()) -> tuple[int, str]:
        args = ir.parse_args(list(argv))
        out = io.StringIO()
        ui = ir.Ui(False, out=out, err=io.StringIO(), assume_yes=args.yes)
        self.inst = FakeInstaller(ui, args, self.remote, self.timeline, self.tmp)
        with mock.patch("builtins.input", side_effect=list(inputs)):
            rc = ir.install(ui, self.inst)
        return rc, out.getvalue()

    @property
    def result(self) -> dict:
        return self.events[-1]

    def error(self) -> tuple[str, str]:
        return self.result["error"]["code"], self.result["error"]["step"]

    def final_status(self) -> dict[str, str]:
        return {e["id"]: e["status"] for e in self.events if e["type"] == "step"}

    def tools(self) -> list[str]:
        return [name + (" --backup" if "--backup" in argv else "") for name, argv in self.inst.calls]

    def prompts(self) -> list[str]:
        return [e["id"] for e in self.events if e["type"] == "prompt"]


SWITCH = [{"id": "switch", "value": True}]
STOCK_TOOLS = ["setup_remote.py", "deploy_remote.py", "install_remote_kernel6.py", "deploy_remote.py"]


class Kinds(Base):
    def test_stock_remote_in_usb_hid_mode_runs_every_step(self):
        self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.tools(), STOCK_TOOLS)
        self.assertEqual(self.final_status(), {**dict.fromkeys(ir.STEPS, "done"), "network": "skipped"},
                         "its USB network comes up once it is opened")
        detect = next(e for e in self.events if e["type"] == "step" and e["status"] == "done")
        self.assertEqual((detect["key"], detect["params"]),
                         ("detect.remote_hid", {"model": ir.harmony_firmware.SKIN_NAMES[111], "version": "4.15.330"}))
        self.assertEqual(self.inst.calls[1][1], ["--ip", IP, "--key", "/k/id"], "the switch's tools first")
        self.assertEqual(self.inst.calls[2][1], [IP, "--key", "/k/id", "--yes"], "the switch was asked here")
        self.assertEqual(self.prompts(), ["switch"])
        self.assertTrue(self.result["backup"].endswith(".tar"))

    def test_stock_remote_on_its_usb_network(self):
        self.remote.stock_http()
        self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.tools(), STOCK_TOOLS)
        self.assertEqual(self.events[1]["key"], "detect.remote_http")
        network = [e for e in self.events if e["type"] == "step" and e["id"] == "network"]
        self.assertEqual([(e["status"], e["key"]) for e in network], [("skipped", "network.remote_up")])
        self.assertEqual(self.clock[0], 0, "it answers: no waiting")

    def test_options_reach_the_tools(self):
        self.run_json("--skip-fw-check", "--no-screen", "--key", "/my/key", answers=SWITCH)
        self.assertEqual(self.inst.calls[0], ("setup_remote.py", ["--key", "/my/key", "--skip-fw-check"]))
        self.assertEqual(self.inst.calls[-1], ("deploy_remote.py", ["--ip", IP, "--key", "/my/key", "--no-screen"]))

    def test_remote_on_6_18_is_updated(self):
        self.remote.opened(K6_REL)
        self.remote.write_backup()
        self.assertEqual(self.run_json(), 0)
        self.assertEqual(self.tools(), ["install_remote_kernel6.py", "deploy_remote.py"])
        self.assertEqual(self.inst.calls[0][1], [IP, "--key", "/k/id"], "an update asks nothing")
        self.assertEqual(self.prompts(), [])
        st = self.final_status()
        self.assertEqual((st["root"], st["backup"], st["kernel6"]), ("skipped", "skipped", "done"))
        self.assertNotIn("backup", self.result, "no backup of this run")

    def test_a_remote_on_this_system_is_not_written_again(self):
        """Issue #805, section 9: install_remote_kernel6.py finds the release's system on the remote, writes
        nothing and does not restart it: the step says so; the deploy still runs"""
        self.remote.opened(K6_REL)
        self.remote.kernel6_out = f"  {ir.install_remote_kernel6.SYSTEM_CURRENT}: no kernel write and no restart\n"
        self.assertEqual(self.run_json(), 0)
        self.assertEqual(self.tools(), ["install_remote_kernel6.py", "deploy_remote.py"])
        kernel6 = [e for e in self.events if e["type"] == "step" and e["id"] == "kernel6"]
        self.assertEqual((kernel6[-1]["status"], kernel6[-1]["key"]), ("skipped", "kernel6.remote_unchanged"))

    def test_force_writes_the_system_again(self):
        self.remote.opened(K6_REL)
        self.run_json("--force")
        self.assertEqual(self.inst.calls[0], ("install_remote_kernel6.py", [IP, "--key", "/k/id", "--force"]))

    def test_the_switch_takes_no_force(self):
        """A stock remote's switch writes the kernel whatever is on the remote: no --force for the tool"""
        self.run_json("--force", answers=SWITCH)
        self.assertNotIn("--force", dict(self.inst.calls)["install_remote_kernel6.py"])

    def test_6_18_remote_without_a_backup_warns(self):
        self.remote.opened(K6_REL)
        self.run_json()
        self.assertTrue(any(e["type"] == "log" and e["level"] == "warn" and "No backup" in e["message"]
                            for e in self.events))

    def test_no_kernel6_on_6_18_skips_it(self):
        self.remote.opened(K6_REL)
        self.run_json("--no-kernel6")
        self.assertEqual(self.tools(), ["deploy_remote.py"])
        self.assertEqual(self.final_status()["kernel6"], "skipped")

    def test_no_kernel6_on_a_stock_remote_stops(self):
        self.run_json("--no-kernel6")
        self.assertEqual(self.error(), ("kernel6_required", "kernel6"))
        self.assertEqual(self.tools(), ["setup_remote.py"])

    def test_opened_stock_remote_gets_a_backup_of_its_own(self):
        """The backups of every remote share one folder: the one there (another remote's) is not this one's"""
        self.remote.opened(STOCK_REL)
        self.remote.write_backup()   # remote A's
        self.run_json(answers=SWITCH)
        self.assertEqual(self.tools(), ["setup_remote.py --backup", *STOCK_TOOLS[1:]])
        self.assertEqual(self.final_status()["backup"], "done")
        self.assertTrue(self.result["backup"].endswith("remote_backup_0001.tar"), "B's, not A's")
        backup_done = next(i for i, t in enumerate(self.timeline)
                           if t[0] == "event" and t[1].get("id") == "backup" and t[1].get("status") == "done")
        self.assertTrue(all(i > backup_done for i, t in enumerate(self.timeline)
                            if t[0] == "tool" and t[1] != "setup_remote.py"), "nothing written before it")

    def test_opened_stock_remote_whose_backup_fails_stops(self):
        self.remote.opened(STOCK_REL)
        self.remote.write_backup()   # another remote's
        self.remote.backup_works = False
        self.run_json(answers=SWITCH)
        self.assertEqual(self.error(), ("backup_failed", "backup"))
        self.assertEqual(self.tools(), ["setup_remote.py --backup"])

    def test_opened_stock_remote_without_a_backup_takes_one(self):
        self.remote.opened(STOCK_REL)
        self.run_json(answers=SWITCH)
        self.assertEqual(self.tools(), ["setup_remote.py --backup", *STOCK_TOOLS[1:]])
        self.assertEqual(self.final_status()["backup"], "done")

    def test_first_install_logs_in_with_the_key_setup_made(self):
        with mock.patch.dict(os.environ, {"SSH_KEY": ""}), \
                mock.patch.object(ir.install_kernel6, "find_key", side_effect=[None, "/made/key"]):
            self.run_json(answers=SWITCH)
        self.assertEqual(self.inst.calls[0][1], [], "no key yet: setup_remote.py makes one")
        self.assertEqual(self.inst.calls[1][1], ["--ip", IP, "--key", "/made/key"])

    def test_yes_answers_the_switch(self):
        self.assertEqual(self.run_json("--yes"), 0)
        self.assertEqual(self.prompts(), [])

    def test_plain_text(self):
        rc, out = self.run_text(inputs=["y"])
        self.assertEqual(rc, 0)
        self.assertIn("[kernel6] done: The remote runs the Linux 6.18 system", out)
        self.assertIn("For another remote, plug it in and run install_remote.py again.", out)

    def test_another_remote_after_the_first(self):
        """Every remote answers at 192.168.2.1: a second run finds the next one as it finds the first"""
        self.run_json(answers=SWITCH)
        first = self.result["backup"]
        self.remote = FakeRemote(self.backups / "remote")
        self.remote.stock_hid()
        self.timeline.clear()
        self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.tools(), STOCK_TOOLS)
        self.assertNotEqual(self.result["backup"], first, "its own backup, not the first remote's")


class OrderRule(Base):
    """Apart from the root, nothing is written to a stock remote before a checked backup"""

    def check(self):
        backup_done = next(i for i, t in enumerate(self.timeline) if t[0] == "event" and t[1].get("id") == "backup"
                           and t[1].get("status") in ("done", "skipped"))
        writes = [i for i, t in enumerate(self.timeline)
                  if t[0] == "tool" and t[1] in ("deploy_remote.py", "install_remote_kernel6.py")]
        self.assertTrue(writes and all(i > backup_done for i in writes), self.timeline)

    def test_fresh(self):
        self.run_json(answers=SWITCH)
        self.check()

    def test_backup_taken_afterwards(self):
        self.remote.root_backup = False
        self.run_json(answers=SWITCH)
        self.assertEqual(self.tools()[:2], ["setup_remote.py", "setup_remote.py --backup"])
        self.check()


class Failures(Base):
    def test_setup_fails(self):
        self.remote.root_rc = 1
        self.run_json()
        self.assertEqual(self.error(), ("root_failed", "root"))

    def test_no_ssh_after_the_root(self):
        self.remote.ssh_after_root = False
        self.run_json()
        self.assertEqual(self.error(), ("no_ssh", "root"))
        self.assertEqual(self.result["error"]["hint_key"], "hint.remote_restart")

    def test_a_backup_from_before_the_run_does_not_count(self):
        self.remote.write_backup()
        self.remote.root_backup = self.remote.backup_works = False
        self.run_json()
        self.assertEqual(self.error(), ("backup_failed", "backup"))

    def test_no_backup_and_nothing_more_is_written(self):
        self.remote.root_backup = self.remote.backup_works = False
        self.run_json()
        self.assertEqual(self.error(), ("backup_failed", "backup"))
        self.assertEqual(self.tools(), ["setup_remote.py", "setup_remote.py --backup"])

    def test_switch_declined_writes_nothing(self):
        self.run_json(answers=[{"id": "switch", "value": False}])
        self.assertEqual((self.result["status"], self.tools()), ("cancelled", ["setup_remote.py"]))

    def test_preparing_the_switch_fails(self):
        self.remote.prepare_rc = 1
        self.run_json(answers=SWITCH)
        self.assertEqual(self.error(), ("deploy_failed", "kernel6"))
        self.assertNotIn("install_remote_kernel6.py", self.tools())

    def test_kernel6_fails(self):
        self.remote.kernel6_rc = 1
        self.run_json(answers=SWITCH)
        self.assertEqual(self.error(), ("kernel6_failed", "kernel6"))
        self.assertEqual(self.result["error"]["hint_key"], "hint.remote_kernel_write", "never restart then")

    def test_deploy_fails(self):
        self.remote.deploy_rc = 1
        self.run_json(answers=SWITCH)
        self.assertEqual(self.error(), ("deploy_failed", "deploy"))
        self.assertEqual(self.result["error"]["hint_key"], "hint.remote_resume")

    def test_remote_ui_starts_after_a_restart(self):
        self.remote.ui_starts_after = 3
        self.assertEqual(self.run_json(answers=SWITCH), 0)

    def test_remote_ui_does_not_run(self):
        self.remote.ui_starts_after = 1000
        self.run_json(answers=SWITCH)
        self.assertEqual((self.error(), self.result["error"]["key"]),
                         (("verify_failed", "verify"), "error.remote_verify_ui"))
        self.assertGreaterEqual(self.clock[0], ir.VERIFY_WAIT, "waited for it")

    def test_ssh_lost_at_verify(self):
        self.remote.opened(K6_REL)
        self.remote.ssh_down = True
        self.run_json("--no-kernel6")
        self.assertEqual(self.result["error"]["key"], "error.remote_verify_ssh")

    def test_says_whether_the_remote_is_paired_and_its_version(self):
        for paired, key in ((True, "verify.remote_paired"), (False, "verify.remote_unpaired")):
            with self.subTest(paired=paired):
                self.remote = FakeRemote(self.backups / "remote")
                self.remote.opened(K6_REL)
                self.remote.paired = paired
                self.run_json("--no-kernel6")
                verify = [e for e in self.events if e["type"] == "step" and e["id"] == "verify"][-1]
                version = (REPO_DIR / "VERSION").read_text().strip()
                self.assertEqual((verify["key"], verify["params"]), (key, {"version": version}))
                self.assertEqual(self.result["remote"], {"address": IP, "version": version, "paired": paired})
        with mock.patch.object(ir, "VERSION", self.tmp / "none"):
            self.run_json("--no-kernel6")
        self.assertEqual(self.result["remote"], {"address": IP, "paired": False}, "no version without the file")

    def test_another_remote_ui(self):
        self.remote.ui_md5 = "f" * 32
        self.run_json(answers=SWITCH)
        self.assertEqual(self.result["error"]["key"], "error.remote_verify_version")

    def test_unknown_kernel(self):
        self.remote.opened("5.4.0-generic")
        self.run_json()
        self.assertEqual(self.error(), ("unknown_kernel", "detect"))

    def test_tool_missing(self):
        with mock.patch.object(ir, "DEPLOY", (self.tmp / "none" / "deploy_remote.py",)):
            self.run_json(answers=SWITCH)
        self.assertEqual((self.error(), self.result["error"]["params"]),
                         (("tool_missing", "kernel6"), {"tool": "deploy_remote.py"}))

    def test_unexpected_error_still_ends_with_a_result(self):
        with mock.patch.object(FakeInstaller, "run_tool", side_effect=RuntimeError("boom")):
            self.run_json()
        self.assertEqual(self.error(), ("internal_error", "root"))

    def test_ctrl_c_in_a_tool(self):
        for tool, step in (("setup_remote.py", "root"), ("install_remote_kernel6.py", "kernel6")):
            with self.subTest(tool):
                self.remote = FakeRemote(self.backups / "remote")
                self.remote.stock_hid()
                self.remote.interrupt_in = tool
                self.assertEqual(self.run_json(answers=SWITCH), 2)
                self.assertEqual((self.result["status"], self.error()), ("cancelled", ("interrupted", step)))
                self.assertEqual("do not restart" in self.result["error"]["hint"], step == "kernel6")


class Detect(Base):
    def test_no_remote_waits_then_says_where_to_plug_it(self):
        self.remote.states = [self.remote.usb(UsbMode.DISCONNECTED)]
        self.run_json()
        self.assertEqual(self.error(), ("no_remote", "detect"))
        self.assertEqual(self.result["error"]["hint_key"], "hint.remote_plug")
        self.assertGreaterEqual(self.clock[0], ir.NETWORK_WAIT)
        self.assertEqual(self.tools(), [])

    def test_a_remote_plugged_in_late(self):
        self.remote.states = [self.remote.usb(UsbMode.DISCONNECTED)] * 3 + [
            self.remote.usb(UsbMode.USB_HID, fw_version="4.15.330", fw_skin=111)]
        self.assertEqual(self.run_json(answers=SWITCH), 0)

    def test_no_usb_access(self):
        self.remote.states = [self.remote.usb(UsbMode.DISCONNECTED, error_details="/dev/bus/usb/001/004: no access")]
        self.run_json()
        self.assertEqual((self.error(), self.result["error"]["message"]),
                         (("usb_access", "detect"), "/dev/bus/usb/001/004: no access"))

    def test_usb_network_that_does_not_answer(self):
        self.remote.states = [self.remote.usb(UsbMode.USB_ETHERNET)]
        for windows, hint in ((False, "hint.remote_no_answer"), (True, "hint.remote_no_answer_windows")):
            with self.subTest(windows=windows), mock.patch.object(install_core, "WINDOWS", windows):
                self.run_json()
                self.assertEqual((self.error(), self.result["error"]["hint_key"]), (("no_answer", "network"), hint))
                self.assertIn("Restart the remote with the USB cable plugged in", self.result["error"]["hint"])
                rc, out = self.run_text()
                self.assertEqual("setup_remote_driver.ps1" in out, windows)

    def run_without_address(self, *after_address, windows=True, **kwargs) -> int:
        self.remote.states = [self.remote.no_address(remediation_cmd="sudo give-an-address")]
        self.remote.after_address = list(after_address)
        with mock.patch.object(install_core, "WINDOWS", windows):
            return self.run_json(**kwargs)

    def test_adapter_without_an_address_gets_one(self):
        self.assertEqual(self.run_without_address(self.remote.with_address(), self.remote.with_address(http=True),
                                                  answers=SWITCH), 0)
        self.assertEqual(self.inst.addressed, [GUID], "once, on the remote's own adapter")
        network = [(e["status"], e["key"]) for e in self.events if e["type"] == "step" and e["id"] == "network"]
        self.assertEqual(network, [("start", "network.remote_waiting"), ("progress", "network.remote_address"),
                                   ("done", "network.remote_up")])
        self.assertEqual(self.prompts(), ["switch"], "Windows asks, the script does not ask too")
        self.assertGreaterEqual(self.clock[0], ir.NETWORK_WAIT + ir.DHCP_WAIT, "DHCP had its time first")

    def test_address_from_dhcp_after_all(self):
        self.remote.states = [self.remote.no_address()] * 13 + [self.remote.with_address(http=True)]
        with mock.patch.object(install_core, "WINDOWS", True):
            self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.inst.addressed, [])

    def test_usable_address_is_left_alone(self):
        self.remote.states = [self.remote.with_address()]
        with mock.patch.object(install_core, "WINDOWS", True):
            self.run_json()
        self.assertEqual((self.error(), self.inst.addressed), (("no_answer", "network"), []))
        self.assertEqual(self.result["error"]["hint_key"], "hint.remote_no_answer_windows")

    def test_administrator_rights_refused(self):
        self.remote.address_allowed = False
        self.run_without_address()
        self.assertEqual((self.error(), self.result["error"]["hint_key"]),
                         (("usb_address", "network"), "hint.remote_address_windows"))
        self.assertEqual(len(self.inst.addressed), 1, "asked once")

    def test_address_set_but_the_remote_stays_silent(self):
        self.run_without_address(self.remote.with_address())
        self.assertEqual((self.error(), self.result["error"]["key"]),
                         (("no_answer", "network"), "error.remote_no_answer"))
        self.assertEqual((len(self.inst.addressed), self.inst.pinged_from), (1, ["192.168.2.2"]))

    def test_linux_and_macos_name_the_command(self):
        self.run_without_address(windows=False)
        self.assertEqual((self.error(), self.inst.addressed), (("usb_address", "network"), []))
        self.assertEqual((self.result["error"]["hint_key"], self.result["error"]["hint_params"]),
                         ("hint.remote_address_command", {"command": "sudo give-an-address"}))

    def test_ping_answers_but_ssh_does_not(self):
        self.remote.pings = True
        self.remote.states = [self.remote.with_address()]
        for windows in (False, True):
            with self.subTest(windows=windows), mock.patch.object(install_core, "WINDOWS", windows):
                self.run_json()
                self.assertEqual((self.error(), self.result["error"]["key"], self.result["error"]["hint_key"]),
                                 (("no_answer", "network"), "error.remote_ssh_silent", "hint.remote_ssh_silent"))

    def test_ssh_that_does_not_let_root_in(self):
        self.remote.states = [self.remote.usb(UsbMode.USB_ETHERNET, ssh=True)]
        self.run_json()
        self.assertEqual(self.error(), ("no_ssh", "detect"))
        self.assertEqual(self.tools(), [], "never the root tool on a remote that runs SSH")

    def test_windows_driver_installed(self):
        self.remote.states = [self.remote.usb(UsbMode.DRIVER_ERROR)]
        self.assertEqual(self.run_json(answers=[{"id": "driver", "value": True}, *SWITCH]), 0)
        self.assertEqual(self.inst.driver_runs, 1)
        network = [(e["status"], e["key"]) for e in self.events if e["type"] == "step" and e["id"] == "network"]
        self.assertEqual(network, [("start", "network.remote_waiting"), ("progress", "network.remote_driver"),
                                   ("done", "network.remote_up")])
        self.assertEqual(self.clock[0], 0, "asked at once: waiting brings no driver")

    def test_windows_driver_refused_or_failed(self):
        for answer, works in ((False, True), (True, False)):
            with self.subTest(answer=answer, works=works):
                self.remote.states = [self.remote.usb(UsbMode.DRIVER_ERROR)]
                self.remote.driver_works = works
                self.run_json("--yes", answers=[{"id": "driver", "value": answer}])
                self.assertEqual(self.error(), ("usb_driver", "network"))
                self.assertEqual(self.inst.driver_runs, int(answer), "installed only when the user agrees")
                self.assertEqual(self.clock[0], 0, "a refused or failed install stops at once")

    def test_windows_on_arm_driver_bound_by_hand(self):
        """#986: the script could bind no RNDIS driver (exit status 3): the hint names the Device Manager steps"""
        self.remote.states = [self.remote.usb(UsbMode.DRIVER_ERROR)]
        self.remote.driver_works, self.remote.driver_exit = False, ir.DRIVER_MANUAL
        self.run_json(answers=[{"id": "driver", "value": True}])
        self.assertEqual((self.error(), self.result["error"]["hint_key"]),
                         (("usb_driver", "network"), "hint.remote_driver_manual"))
        self.assertIn("Remote NDIS Compatible Device", self.result["error"]["hint"])

    def test_windows_driver_that_brings_no_network(self):
        self.remote.states = [self.remote.usb(UsbMode.DRIVER_ERROR)]
        self.remote.driver_fixes = False
        self.run_json(answers=[{"id": "driver", "value": True}])
        self.assertEqual(self.error(), ("usb_driver", "network"))
        self.assertGreaterEqual(self.clock[0], ir.DRIVER_WAIT)

    def test_a_hub_on_usb_instead_of_a_remote(self):
        self.remote.states = [self.remote.usb(UsbMode.DISCONNECTED)]
        self.remote.hub = True
        self.run_json()
        self.assertEqual((self.error(), self.result["error"]["hint_key"]),
                         (("hub_on_usb", "detect"), "hint.remote_hub_on_usb"))

    def test_a_hub_on_usb_beside_the_remote_changes_nothing(self):
        self.remote.hub = True
        self.assertEqual(self.run_json(answers=SWITCH), 0)

    def test_a_usb_network_that_comes_up(self):
        """The network there, answering nothing within detect's wait, then answering: the network step"""
        silent, web = self.remote.usb(UsbMode.USB_ETHERNET), self.remote.usb(UsbMode.USB_ETHERNET, http=True)
        self.remote.states = [silent] * 11 + [web]
        self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.events[1]["key"], "detect.remote_network")
        self.assertEqual(self.final_status()["network"], "done")


# A tool that writes the kernel in a part a stop must not cut, and would restart the remote after it
UNCUT_TOOL = (f"import sys, time\nsys.path.insert(0, {str(REPO_DIR / 'tools')!r})\nimport uncut\n"
              "with uncut.section('writing the kernel'):\n    time.sleep(1)\n    print('kernel written', flush=True)\n"
              "time.sleep(30)\nprint('restarting', flush=True)\n")


class Stops(Base):
    """A stopped tool: the remote's own texts; install_remote_kernel6.py ends its step"""

    def started(self, code: str) -> subprocess.Popen:
        proc = subprocess.Popen([sys.executable, "-c", "print('ready', flush=True)\n" + code],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                start_new_session=True, bufsize=0)   # stop_tool reads the pipe itself
        self.addCleanup(lambda: (proc.kill(), proc.wait(), proc.stdout.close()))
        self.assertEqual(proc.stdout.readline(), b"ready\n")
        return proc

    def installer(self) -> ir.Installer:
        return ir.Installer(ir.Ui(True, out=EventSink([]), err=io.StringIO()), ir.parse_args([]))

    def test_a_tool_that_does_not_end_is_killed(self):
        proc = self.started("import signal, time\nsignal.signal(signal.SIGINT, signal.SIG_IGN)\ntime.sleep(30)\n")
        inst = self.installer()
        with mock.patch.object(ir.Installer, "stop_wait", 0.5):   # its Ctrl+C reached it already (a terminal)
            inst.stop_tool(proc, pathlib.Path("deploy_remote.py"), [], interrupted=True)
        self.assertEqual((inst.tool_stop.key, str(inst.tool_stop)),
                         ("stop.remote_timeout", "deploy_remote.py did not end its step within 0.5 s and was killed: "
                                                 "the remote may be half done"))

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_a_second_ctrl_c_kills_the_tool(self):
        proc = self.started("import signal, time\nsignal.signal(signal.SIGINT, signal.SIG_IGN)\ntime.sleep(30)\n")
        real_wait, second = proc.wait, [KeyboardInterrupt()]

        def wait(timeout=None):
            if second:
                raise second.pop()
            return real_wait(timeout)
        inst = self.installer()
        with mock.patch.object(proc, "wait", wait), self.assertRaises(KeyboardInterrupt):
            inst.stop_tool(proc, pathlib.Path("deploy_remote.py"), [], interrupted=True)
        self.assertEqual(inst.tool_stop.key, "stop.remote_killed_half")

    def stopped_in_its_uncut_part(self, windows: bool, read: bool = True) -> tuple[ir.Installer, bytes]:
        """A tool stopped in the middle of a part a stop must not cut (tools/uncut.py), as Cancel stops it;
        the line that starts the part read before the stop (as run_tool reads it), or still in the pipe"""
        proc = self.started(UNCUT_TOOL)
        inst, chunks = self.installer(), []
        inst.current = "kernel6"
        pending = b""
        if read:
            inst.track(proc.stdout.readline().rstrip(b"\n"))
        else:
            pending = proc.stdout.read(1)   # the line has come: only its first byte is read
        with mock.patch.object(ir.Installer, "stop_wait", 0.5), mock.patch.object(ir.Installer, "windows", windows), \
                slow_to_end(proc, inst):
            inst.stop_tool(proc, pathlib.Path("install_remote_kernel6.py"), chunks, interrupted=False, pending=pending)
        return inst, b"".join(chunks)

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_the_kernel_write_ends_then_the_tool_stops(self):
        """Its SIGINT waits for the end of the write, past stop_wait; then it stops there, its restart not
        reached"""
        inst, out = self.stopped_in_its_uncut_part(windows=False)
        self.assertIn(b"kernel written", out)
        self.assertNotIn(b"restarting", out)
        self.assertEqual(inst.tool_stop.key, "stop.ended")
        uncut = [e.get("uncut", False) for e in inst.ui.out.events if e["type"] == "step"]
        self.assertEqual(uncut, [True, False], "the window is told where the part starts and ends")

    def test_windows_kills_once_the_kernel_write_has_ended(self):
        """No SIGINT on Windows: the tool is killed, but not before its write has ended"""
        inst, out = self.stopped_in_its_uncut_part(windows=True)
        self.assertIn(b"kernel written", out)
        self.assertNotIn(b"restarting", out, "killed at the end of the part")
        self.assertEqual(inst.tool_stop.key, "stop.killed")

    def test_windows_sees_a_part_started_just_before_the_stop(self):
        """Its line still unread when the kill would come: the write ends all the same"""
        inst, out = self.stopped_in_its_uncut_part(windows=True, read=False)
        self.assertIn(b"kernel written", out)
        self.assertEqual(inst.tool_stop.key, "stop.killed")

    def test_a_tool_outside_its_uncut_part_is_killed_at_once_on_windows(self):
        proc = self.started("import time\ntime.sleep(30)\n")
        inst = self.installer()
        with mock.patch.object(ir.Installer, "windows", True):
            inst.stop_tool(proc, pathlib.Path("install_remote_kernel6.py"), [], interrupted=False)
        self.assertEqual(inst.tool_stop.key, "stop.killed")


class ToolQuestions(unittest.TestCase):
    """Each question of the tools install_remote.py runs, by a piece of its text: the prompt id it gets
    (None: never asked with --json; install_remote.py passes what answers it)"""

    TOOL_QUESTIONS = {
        "latest official firmware": "firmware_update",
        "FACTORY-RESET": None,               # setup_remote.py --factory-reset only
        "Type 'RESET'": None,                # deploy_remote.py --factory-reset only
        "Continue? [y/N]": None,             # install_remote_kernel6.py without --yes (the switch asks here)
        "Continue without the firmware check": None,   # asked only on a terminal (stdin is a pipe here)
        "Flash ": None,                      # flash_firmware's skip_confirm (setup_remote.py passes it)
    }

    @staticmethod
    def source_questions() -> list[tuple[str, str]]:
        def text(node):
            if isinstance(node, ast.Constant) and isinstance(node.value, str):
                return node.value
            if isinstance(node, ast.JoinedStr):
                return "".join(v.value if isinstance(v, ast.Constant) else ast.unparse(v.value) for v in node.values)
            return None
        found = []
        for rel in ("remote/setup_remote.py", "remote/deploy_remote.py", "tools/install_remote_kernel6.py",
                    "tools/harmony_firmware.py", "tools/usb_state.py"):
            for call in ast.walk(ast.parse((REPO_DIR / rel).read_text())):
                if isinstance(call, ast.Call) and call.args and getattr(call.func, "id", None) == "input":
                    if q := text(call.args[0]):
                        found.append((f"{rel}:{call.lineno}", q))
        return found

    def test_the_firmware_question_names_the_remote(self):
        """A real child asks setup_remote.py's question: the window gets the remote's key, the tool the answer"""
        with tempfile.TemporaryDirectory() as tmp:
            script = pathlib.Path(tmp) / "setup_remote.py"
            script.write_text("a = input('[?] Download and install latest official firmware (4.15.330) first? "
                              "(y/N): ')\nprint('got', repr(a))\n")
            out = EventSink([])
            ui = ir.Ui(True, out=out, err=io.StringIO(), inp=io.StringIO('{"id":"firmware_update","value":true}\n'))
            rc, text = ir.Installer(ui, ir.parse_args([])).run_tool(script, [])
        self.assertEqual((rc, "got 'y'" in text), (0, True))
        prompt = next(e for e in out.events if e["type"] == "prompt")
        self.assertEqual((prompt["id"], prompt["key"], prompt["params"], prompt["default"]),
                         ("firmware_update", "prompt.firmware_update", {"version": "4.15.330"}, False))

    def test_each_tool_question_gets_its_prompt_id(self):
        questions = self.source_questions()
        self.assertGreaterEqual(len(questions), 6)
        for where, q in questions:
            with self.subTest(where, question=q):
                known = [pid for piece, pid in self.TOOL_QUESTIONS.items() if piece in q]
                self.assertEqual(len(known), 1, f"a new tool question: list it in TOOL_QUESTIONS ({q!r})")
                if known[0]:
                    ids = [pid for pattern, pid, *_ in ir.QUESTIONS if re.search(pattern, q.strip("\n"))]
                    self.assertEqual(ids[:1], known)


class SkippedBackups(Base):
    """Issue #805 section 8.4: --no-backup and the skip of a running backup reach the tools that back the
    remote up, which decide (and ask) themselves; a backup for a way back that none replaces ends in
    rollback "none"."""

    def test_options_reach_the_tools_that_back_up(self):
        skip = str(self.tmp / "skip")
        self.run_json("--no-backup", "--no-backup-without-rollback", "--skip-file", skip, answers=SWITCH)
        backup_args = ["--no-backup", "--no-backup-without-rollback", "--skip-file", skip]
        for name, argv in self.inst.calls:
            if name in ("setup_remote.py", "install_remote_kernel6.py"):
                self.assertEqual(argv[-len(backup_args):] if name == "setup_remote.py" else argv[3:7], backup_args,
                                 (name, argv))
            else:
                self.assertNotIn("--no-backup", argv, name)

    def test_backup_skipped_without_any_goes_on_and_says_so(self):
        r = self.remote
        r.root_backup = False
        r.root_out = "[+] SUCCESS\n" + ir.backup_skip.SKIPPED_NONE + "\n"
        self.assertEqual(self.run_json(answers=SWITCH), 0)
        self.assertEqual(self.final_status()["backup"], "skipped")
        step = next(e for e in self.events if e["type"] == "step" and e["id"] == "backup" and e["status"] == "skipped")
        self.assertEqual(step["key"], "backup.skipped_none")
        self.assertNotIn("setup_remote.py --backup", self.tools())
        self.assertEqual(self.result["rollback"], "none")
        self.assertNotIn("backup", self.result)

    def test_skip_of_the_backup_run_afterwards(self):
        r = self.remote
        r.opened(STOCK_REL)
        r.backup_works = False
        r.backup_out = ir.backup_skip.SKIPPED_NONE + "\n"
        self.run_json(answers=SWITCH)
        self.assertEqual(self.final_status()["backup"], "skipped")
        self.assertEqual(self.result["rollback"], "none")

    def test_the_switch_keeping_a_complete_backup_is_no_lost_rollback(self):
        self.remote.kernel6_out = ir.backup_skip.SKIPPED_KEPT + "/b/remote-1\n"
        self.run_json(answers=SWITCH)
        self.assertNotIn("rollback", self.result)

    def test_switch_without_a_backup_is_a_lost_rollback(self):
        self.remote.kernel6_out = ir.backup_skip.SKIPPED_NONE + "\n"
        self.run_json(answers=SWITCH)
        self.assertEqual(self.result["rollback"], "none")

    def test_a_failure_after_the_skip_says_it_too(self):
        self.remote.kernel6_out, self.remote.kernel6_rc = ir.backup_skip.SKIPPED_NONE + "\n", 1
        self.assertEqual(self.run_json(answers=SWITCH), 1)
        self.assertEqual(self.result["rollback"], "none")

    def test_a_backup_that_can_be_skipped_is_said_from_its_start_to_its_end(self):
        """The window's Skip button shows in between; a tool that ends in the middle ends it too"""
        out = EventSink([])
        inst = ir.Installer(ir.Ui(True, out=out, err=io.StringIO()), ir.parse_args(["--key", "/k/id"]))
        inst.ui.step("root", "start", ir.text("root.remote_rooting", "Opening"))
        inst.current = "root"
        tool = self.tmp / "tool.py"
        for last in (ir.backup_skip.SKIPPABLE_END, "killed here"):
            tool.write_text(f"print({ir.backup_skip.SKIPPABLE!r}); print('[progress] 5 / 9 bytes'); print({last!r})\n")
            out.events.clear()
            inst.counted = None
            inst.run_tool(tool, [])
            steps = [e for e in out.events if e["type"] == "step"]
            self.assertEqual([(e.get("skippable", False), e.get("done_bytes")) for e in steps],
                             [(True, None), (True, 5), (False, None)])

    def test_an_uncut_part_in_a_backup_that_can_be_skipped_keeps_both(self):
        """Each event says both again: one left out reads as ended in the window"""
        out = EventSink([])
        inst = ir.Installer(ir.Ui(True, out=out, err=io.StringIO()), ir.parse_args(["--key", "/k/id"]))
        inst.ui.step("root", "start", ir.text("root.remote_rooting", "Opening"))
        inst.current = "root"
        out.events.clear()
        skip, uncut, speed = ir.backup_skip, ir.install_core.uncut, ir.link_speed.LINE.format(up=900, down=900)
        for line in (skip.SKIPPABLE, uncut.START + "x", speed, uncut.END, uncut.START + "x", skip.SKIPPABLE_END,
                     uncut.END):
            inst.track(line.encode())
        self.assertEqual([(e.get("skippable", False), e.get("uncut", False)) for e in out.events if e["type"] == "step"],
                         [(True, False), (True, True), (True, True), (True, False), (True, True), (False, True),
                          (False, False)])

    def test_the_backup_kept_instead_is_named(self):
        self.remote.kernel6_out = ir.backup_skip.SKIPPED_KEPT + "/b/remote-1\n"
        self.run_json(answers=SWITCH)
        self.assertTrue(any(e["type"] == "log" and e["level"] == "info" and "/b/remote-1" in e["message"]
                            for e in self.events))

    def test_text_mode_says_there_is_no_way_back(self):
        self.remote.kernel6_out = ir.backup_skip.SKIPPED_NONE + "\n"
        rc, out = self.run_text("--yes")
        self.assertEqual(rc, 0)
        self.assertIn("no way back to its original firmware", out)


class LinkSpeed(Base):
    """Issue #805 section 8.1: the speed a tool measured goes to the result, a slow link to a warning, and
    the later tools do not measure again"""

    def test_speed_in_the_result_and_measured_once(self):
        self.remote.root_out = "[+] SUCCESS\nLink speed: up 900 KB/s, down 1100 KB/s\n"
        self.run_json(answers=SWITCH)
        self.assertEqual(self.result["speed"], {"up_kbps": 900, "down_kbps": 1100, "slow": False})
        self.assertNotIn(ir.link_speed.CHECKED_ENV, self.inst.envs[0])
        self.assertTrue(all(env.get(ir.link_speed.CHECKED_ENV) == "1" for env in self.inst.envs[1:]))
        self.assertFalse(any(e["type"] == "log" and e["level"] == "warn" and "slow" in e["message"]
                             for e in self.events))

    def test_slow_link_warns(self):
        self.remote.root_out = "[+] SUCCESS\nLink speed: up 20 KB/s, down 21 KB/s\n"
        self.run_json(answers=SWITCH)
        self.assertTrue(self.result["speed"]["slow"])
        warn = [e["message"] for e in self.events if e["type"] == "log" and e["level"] == "warn"]
        self.assertTrue(any(e.get("speed", {}).get("slow") for e in self.events if e["type"] == "step"))
        self.assertTrue(any("20 KB/s" in m and "not a hub, dock or monitor" in m for m in warn), warn)

    def test_speed_comes_with_a_failure_too(self):
        self.remote.root_out = "[+] SUCCESS\nLink speed: up 20 KB/s, down 21 KB/s\n"
        self.remote.kernel6_rc = 1
        self.assertEqual(self.run_json(answers=SWITCH), 1)
        self.assertEqual(self.result["speed"], {"up_kbps": 20, "down_kbps": 21, "slow": True})

    def test_the_warning_comes_while_the_tool_still_runs(self):
        """The slow backup it is about has not begun: not at the tool's end"""
        out = EventSink([])
        inst = ir.Installer(ir.Ui(True, out=out, err=io.StringIO()), ir.parse_args(["--key", "/k/id"]))
        tool = self.tmp / "tool.py"
        tool.write_text("print('Link speed: up 20 KB/s, down 21 KB/s'); print('backup ' + input())\n")
        with mock.patch.object(inst.ui, "log", side_effect=lambda level, *_: level == "warn" and self.stop(inst)), \
                self.assertRaises(KeyboardInterrupt):
            inst.run_tool(tool, [])   # the tool waits for an answer nobody gives

    @staticmethod
    def stop(inst):
        raise KeyboardInterrupt

    def test_no_measure_no_speed(self):
        self.run_json(answers=SWITCH)
        self.assertNotIn("speed", self.result)
        self.assertFalse(any(self.inst.envs))


class Keys(unittest.TestCase):
    """The texts a window translates: one English per key in install_remote.py, install_core.py and
    install_hub.py together (the window has one text per key)"""
    ran_all = False

    def test_one_english_per_key_across_the_installers(self):
        english: dict[str, tuple[str, str]] = {}
        for rel in ("tools/install_core.py", "tools/install_hub.py", "tools/install_remote.py"):
            for call in ast.walk(ast.parse((REPO_DIR / rel).read_text())):
                if not (isinstance(call, ast.Call) and getattr(call.func, "id", None) == "text"):
                    continue
                key, template = call.args
                with self.subTest(rel, key=getattr(key, "value", None)):
                    self.assertIsInstance(key, ast.Constant, "a literal key, which the window's test finds")
                    self.assertRegex(key.value, SCRIPT_KEY)
                    fields = {f for n in ast.walk(template) if isinstance(n, ast.Constant) and isinstance(n.value, str)
                              for f in re.findall(r"\{(\w+)\}", n.value)}
                    self.assertEqual(fields, {k.arg for k in call.keywords},
                                     "each field is a param, each param a field")
                    first = english.setdefault(key.value, (rel, ast.unparse(template)))
                    self.assertEqual(first[1], ast.unparse(template), f"one English per key (first in {first[0]})")
        Keys.ran_all = True


class Core(unittest.TestCase):
    """install_core's pieces, as install_remote.py uses them"""

    def test_dated_backups_are_the_prefix_s_own(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = pathlib.Path(tmp)
            for name in ("remote_backup_20261218_101010.tar", "remote_backup_latest.tar", "golden_remote_backup.tar",
                         "stock_hub_backup_20261218.tar"):
                (folder / name).write_bytes(b"")
            self.assertEqual(ir.dated_backups(folder, ir.REMOTE_BACKUP), {"remote_backup_20261218_101010.tar"})

    def test_the_remote_s_replies_are_its_own_debug_lines(self):
        out = EventSink([])
        inst = ir.Installer(ir.Ui(True, out=out, err=io.StringIO()), ir.parse_args(["--key", "/k/id"]))
        done = subprocess.CompletedProcess([], 0, "6.18.2-harmony\n", "")
        with mock.patch.object(install_core.ssh_session.Session, "run", autospec=True, return_value=done) as run:
            inst.ssh(ir.PROBE)
            inst.ssh(ir.PROBE)
            first = run.call_args_list[0].args[0]
            self.assertIs(run.call_args.args[0], first, "one session (one login) for the commands")
            inst.key = "/k/other"
            inst.ssh(ir.PROBE)
        session, command = run.call_args_list[0].args[:2]
        self.assertEqual((session.ssh_base[-1], command), (f"root@{IP}", ir.PROBE))
        self.assertIn("/k/id", session.ssh_base)
        self.assertIsNot(run.call_args.args[0], first, "another key: another login")
        out.events = out.events[:2]
        self.assertEqual([(e["source"], e["message"]) for e in out.events],
                         [("ssh", f"$ {ir.PROBE}"), ("remote", "6.18.2-harmony")])

    def test_a_plain_text_hint_names_this_installer(self):
        ui = ir.Ui(False, out=io.StringIO())
        with mock.patch.object(install_core.shutil, "which", return_value=None):
            error = install_core.setup_error(ui, "install_remote.py")
        self.assertEqual(error["code"], "no_ssh_client")
        self.assertIn("run install_remote.py again", error["hint"])


class Packaging(unittest.TestCase):
    def test_release_bundles_ship_what_it_imports(self):
        """The remote bundle's tools/ holds install_remote.py and the modules of tools/ it imports;
        the Hub bundle's holds install_core.py, which install_hub.py imports now"""
        text = (REPO_DIR / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
        shipped = {staging: " ".join(ln for ln in text.splitlines() if "cp -f" in ln and ln.rstrip().endswith(staging))
                   for staging in ("staging_hub/tools/", "staging_remote/tools/")}
        imported = {n.names[0].name for rel in ("tools/install_remote.py", "tools/install_core.py")
                    for n in ast.walk(ast.parse((REPO_DIR / rel).read_text()))
                    if isinstance(n, ast.Import) and (REPO_DIR / "tools" / f"{n.names[0].name}.py").is_file()}
        self.assertIn("usb_state", imported)
        for module in {"install_remote", *imported}:
            self.assertIn(f"tools/{module}.py", shipped["staging_remote/tools/"], module)
        self.assertIn("tools/install_core.py", shipped["staging_hub/tools/"])
        self.assertIn("> staging_remote/VERSION", text, "the version install_remote.py reports")
        no_images = text[text.index("if [ -d artifacts/kernel6-remote-images ]"):]
        no_images = no_images[no_images.index("else"):no_images.index("fi")]
        self.assertIn("exit 1", no_images, "no release whose remote screen has no install_remote.py")


class Driver(unittest.TestCase):
    def test_runs_elevated_and_exits_with_the_script_s_code(self):
        command = ir.driver_command(pathlib.PureWindowsPath(r"C:\Users\O'Neil\hng\tools\setup_remote_driver.ps1"))
        self.assertEqual(command, "$ErrorActionPreference = 'Stop'; $p = Start-Process powershell.exe -Verb RunAs -Wait -PassThru -ArgumentList "
                                  "'-NoProfile -ExecutionPolicy Bypass -File \"C:\\Users\\O''Neil\\hng\\tools\\"
                                  "setup_remote_driver.ps1\" -NonInteractive'; exit $p.ExitCode")

    def test_the_address_goes_to_one_adapter(self):
        inst = ir.Installer(ir.Ui(True, out=io.StringIO(), err=io.StringIO()), ir.parse_args([]))
        with mock.patch.object(ir.subprocess, "run",
                               return_value=subprocess.CompletedProcess([], 0, "", "")) as run:
            self.assertTrue(inst.set_address(GUID))
        self.assertIn(f"-NonInteractive -AdapterGuid {GUID.strip('{}')}'; exit", run.call_args.args[0][3])

    def test_a_failed_install_is_reported(self):
        inst = ir.Installer(ir.Ui(True, out=io.StringIO(), err=io.StringIO()), ir.parse_args([]))
        for rc, want in ((0, True), (1, False), (ir.DRIVER_MANUAL, False)):
            ended = subprocess.CompletedProcess([], rc, "", "")
            with mock.patch.object(ir.subprocess, "run", return_value=ended) as run:
                self.assertEqual(inst.install_driver(), want)
            self.assertEqual(run.call_args.args[0][:3], ["powershell.exe", "-NoProfile", "-Command"])
            self.assertEqual(inst.driver_exit, rc)
        with mock.patch.object(ir.subprocess, "run", side_effect=FileNotFoundError("powershell.exe")):
            self.assertFalse(inst.install_driver())
        self.assertIsNone(inst.driver_exit)


class Ping(unittest.TestCase):
    def ping(self, platform: str, rc: int, out: bytes) -> tuple[bool, list[str]]:
        with mock.patch.object(ir.sys, "platform", platform), \
                mock.patch.object(install_core, "WINDOWS", platform == "win32"), \
                mock.patch.object(ir.subprocess, "run",
                                  return_value=subprocess.CompletedProcess([], rc, out, b"")) as run:
            return ir.ping("192.168.2.2"), run.call_args.args[0]

    def test_from_the_usb_address_on_each_system(self):
        reply = b"64 bytes from 192.168.2.1: icmp_seq=0 ttl=64 time=0.9 ms"
        for platform, option in (("win32", "-S"), ("darwin", "-S"), ("linux", "-I")):
            found, argv = self.ping(platform, 0, reply)
            self.assertTrue(found)
            self.assertEqual(argv[argv.index(option):], [option, "192.168.2.2", IP])

    def test_no_reply(self):
        self.assertFalse(self.ping("linux", 1, b"")[0])
        self.assertFalse(self.ping("win32", 0, b"Antwort von 192.168.2.2: Zielhost nicht erreichbar. \x81")[0],
                         "this computer's own answer")
        with mock.patch.object(ir.subprocess, "run", side_effect=subprocess.TimeoutExpired("ping", 10)):
            self.assertFalse(ir.ping("192.168.2.2"))


class UsbState(unittest.TestCase):
    """--usb-state, for the window's cable screen: whether a Harmony Hub is on USB"""

    def test_hub_over_usb_hid_or_its_usb_network(self):
        hid = mock.Mock()
        with mock.patch.object(ir.harmony_hid, "HarmonyHid", return_value=hid) as made, \
                mock.patch.object(ir.usb_state, "probe_tcp", return_value=False) as probe:
            hid.open.return_value = True
            self.assertTrue(ir.hub_on_usb())
            made.assert_called_with(pid=ir.harmony_hid.HUB_PID)
            hid.close.assert_called_once()
            probe.assert_not_called()
            hid.open.return_value = False
            self.assertFalse(ir.hub_on_usb())
            probe.assert_called_with(ir.HUB_USB_NETWORK, 22)
            probe.return_value = True
            self.assertTrue(ir.hub_on_usb())

    def test_the_hub_usb_network_is_install_hub_s(self):
        import root_hub_usb
        self.assertEqual(ir.HUB_USB_NETWORK, root_hub_usb.USB_NETWORK_HUB)

    def test_json_and_plain_text(self):
        for found in (True, False):
            out = io.StringIO()
            with self.subTest(found=found), mock.patch.object(ir, "hub_on_usb", return_value=found), \
                    mock.patch.object(ir, "json_stdout", return_value=out), \
                    mock.patch.object(install_core.shutil, "which", return_value=None):
                self.assertEqual(ir.main(["--usb-state", "--json"]), 0, "no SSH client needed")
                self.assertEqual(json.loads(out.getvalue()), {"v": 1, "type": "usb", "hub": found})
        with mock.patch.object(ir, "hub_on_usb", return_value=True), mock.patch("sys.stdout", io.StringIO()) as plain:
            ir.main(["--usb-state"])
        self.assertEqual(plain.getvalue(), "A Harmony Hub is on USB.\n")


class Process(unittest.TestCase):
    def test_no_ssh_client(self):
        """Before anything is asked of USB: the real program, with no ssh in the PATH"""
        with tempfile.TemporaryDirectory() as tmp:
            res = subprocess.run([sys.executable, str(REPO_DIR / "tools" / "install_remote.py"), "--json"],
                                 env={**os.environ, "PATH": tmp}, capture_output=True, text=True, timeout=60)
        events = [json.loads(ln) for ln in res.stdout.splitlines()]
        check_event(events[-1])
        self.assertEqual((res.returncode, events[-1]["error"]["code"]), (1, "no_ssh_client"))
        self.assertEqual(res.stderr, "", "no traceback")


if __name__ == "__main__":
    unittest.main()
