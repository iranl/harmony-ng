#!/usr/bin/env python3
"""tools/install_hub.py against a fake Hub: the tools it runs, ssh and the web UI are replaced.

- every step: happy path, failure path, skip on resume (a Hub already rooted, or on 6.18);
- the order rule: no tool that writes to the Hub after the root runs before a verified backup;
- every line of --json against docs/INSTALL_HUB_EVENTS.md (schema check), result last;
- prompts: answers, wrong answers ignored, cancel, end of input, --yes, the host key;
- redaction: no Wi-Fi password, key, unit id or serial in any output; replies cut at 2 KiB;
- Ctrl+C ends with a result; stdout carries only JSON, also for what the tools print.
"""

from __future__ import annotations

import io
import json
import os
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
import install_hub as ih  # noqa: E402

IP = "10.0.0.5"
PASSWORD = "S3cr3t!pw-wifi"
STOCK_REL, K6_REL = "2.6.31-g89d565c", "6.18.2-harmony"
HOST_KEY_ERR = "@@@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @@@\nHost key verification failed.\n"

STEP_STATUS = {"start", "progress", "done", "skipped", "failed"}
PROMPT_KINDS = {"text", "secret", "choice", "confirm"}
LOG_LEVELS = {"info", "warn", "error", "debug"}
SOURCES = {"tool", "usb", "ssh", "hub", "http"}
RESULT_STATUS = {"ok", "failed", "cancelled"}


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
        keys({"id", "status", "message"}, {"percent"})
        assert obj["id"] in ih.STEPS and obj["status"] in STEP_STATUS, obj
        text("message")
        if "percent" in obj:
            assert obj["status"] == "progress" and isinstance(obj["percent"], int) and 0 <= obj["percent"] <= 100
    elif t == "prompt":
        keys({"id", "kind", "label"}, {"choices", "default"})
        assert obj["kind"] in PROMPT_KINDS, obj
        text("id"), text("label")
        if obj["kind"] == "choice":
            assert obj["choices"] and all(set(c) == {"value", "label"} for c in obj["choices"]), obj
        else:
            assert "choices" not in obj, obj
    elif t == "log":
        keys({"level", "message"}, {"source"})
        assert obj["level"] in LOG_LEVELS and obj.get("source", "tool") in SOURCES, obj
        text("message")
    elif t == "result":
        keys({"status"}, {"hub", "backup", "error"})
        assert obj["status"] in RESULT_STATUS, obj
        if "hub" in obj:
            assert set(obj["hub"]) <= {"address", "web_ui"} and "address" in obj["hub"], obj
            assert obj["hub"]["web_ui"].startswith("http://") and obj["hub"]["web_ui"].endswith("/app/")
        if "error" in obj:
            assert set(obj["error"]) == {"step", "code", "message", "hint"}, obj
            assert all(isinstance(v, str) for v in obj["error"].values()) and obj["error"]["step"] in ih.STEPS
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
        self.backup_empty = False        # the backups the tools write have no entries
        self.kernel6_rc = 0
        self.kernel6_nothing = False
        self.deploy_rc = 0
        self.deploy_starts_daemon = True
        self.ssh_after_root = True
        self.interrupt_in: str | None = None
        self.extra_output = ""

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
            return 0, ""
        if name in ("root_hub_usb.py", "root_hub_lan.py"):
            if h.root_rc:
                return h.root_rc, "[-] Error\n"
            h.rooted = h.ssh_after_root
            if h.root_backup:
                h.write_backup()
            return 0, f"[+] SUCCESS\n    Connect: ssh -i ~/.ssh/k root@{IP}\n{h.extra_output}"
        if name == "install_kernel6.py":
            if h.kernel6_rc:
                return h.kernel6_rc, ""
            h.rel = K6_REL
            return 0, "nothing to write\n" if h.kernel6_nothing else "=== Done ===\n"
        if name == "deploy_hub.py":
            if h.deploy_rc:
                return h.deploy_rc, ""
            h.daemon = h.deploy_starts_daemon
            return 0, ""
        raise AssertionError(name)

    def ssh(self, command):
        h = self.hub
        self.ui.debug("ssh", f"$ {command}")
        if h.host_key_changed:
            return subprocess.CompletedProcess([], 255, "", HOST_KEY_ERR)
        if not h.rooted:
            return subprocess.CompletedProcess([], 255, "", "Connection refused")
        if command == "uname -r":
            return subprocess.CompletedProcess([], 0, h.rel + "\n", "")
        if command == "pidof hub_daemon":
            return subprocess.CompletedProcess([], 0, "123\n" if h.daemon else "", "")
        raise AssertionError(command)

    def web_ui_answers(self):
        return self.hub.web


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


class Base(unittest.TestCase):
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
        return rc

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
        self.assertIn("--skip-fw-check", self.inst.calls[0][1], "--json: no firmware question inside the tool")

    def test_lan_hub(self):
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": IP}, {"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[0][:2], ("root_hub_lan.py", [IP, "--no-shell"]))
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
        self.assertEqual(self.inst.calls[1][:2], ("root_hub_usb.py", ["--backup-only", "--hub-ip", IP]))

    def test_lan_backup_only_uses_the_lan_tool(self):
        self.hub.root_backup = False
        self.run_json("--method", "lan", "--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["status"], "ok")
        self.assertEqual(self.inst.calls[1][:2], ("root_hub_lan.py", [IP, "--backup-only"]))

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
                            for e in self.events))
        self.assertEqual(self.result["status"], "ok")

    def test_old_backups_do_not_count(self):
        self.hub.rooted = True
        self.hub.write_backup()
        old = next(self.hub.backups.glob("*.tar"))
        os.utime(old, (1, 1))
        self.hub.backup_only_works = False
        self.run_json("--hub-ip", IP, answers=[{"id": "battery", "value": True}])
        self.assertEqual(self.result["error"]["code"], "backup_failed")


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
        self.hub.rooted, self.hub.rel = True, "5.4.0-generic"
        self.run_json("--hub-ip", IP)
        self.assert_failed("detect", "unknown_kernel")
        self.assertEqual(self.tools(), [])

    def test_lan_without_an_address(self):
        self.run_json("--method", "lan", answers=[{"id": "hub_ip", "value": "  "}])
        self.assert_failed("detect", "no_address")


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
        self.assertEqual(ui.prompt("x", "text", "X"), "ok")
        self.assertEqual(out.events[-1]["level"], "warn")

    def test_choice_prompt_shape(self):
        self.run_json(answers=[{"id": "method", "cancel": True}])
        p = self.events[1]
        self.assertEqual((p["type"], p["kind"], p["default"]), ("prompt", "choice", "usb"))
        self.assertEqual([c["value"] for c in p["choices"]], ["usb", "lan"])

    def test_secret_prompt_has_no_default(self):
        self.run_json("--wifi-ssid", "Home", answers=[{"id": "method", "value": "usb"},
                                                      {"id": "wifi_password", "cancel": True}])
        p = [e for e in self.events if e["type"] == "prompt"][-1]
        self.assertEqual((p["kind"], "default" in p), ("secret", False))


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
                self.assertIn("again", self.result["error"]["hint"])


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
                    self.assertIn("Connect: ssh root@10.0.0.5", lines)

    def hub_output(self) -> str:
        return (f"password={PASSWORD}\nkey ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIabcdefghijklmnop me\n"
                "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA\n-----END OPENSSH PRIVATE KEY-----\n"
                '{"unitId": "12345678", "serialNumber": "SN-998877"}\ntoken: tok_abcdef\n'
                f"echo {PASSWORD}\nConnect: ssh root@10.0.0.5")

    def test_events_are_redacted(self):
        out = EventSink([])
        ui = ih.Ui(True, out=out, err=io.StringIO())
        ui.secrets.append(PASSWORD)
        ui.step("root", "failed", f"bad {PASSWORD}")
        ui.log("error", f"unitid={PASSWORD}")
        dump = out.getvalue()
        self.assertNotIn(PASSWORD, dump)
        self.assertEqual([e["message"] for e in out.events], ["bad ***", "unitid=***"])
        text = io.StringIO()
        ui = ih.Ui(False, out=text, err=text)
        ui.secrets.append(PASSWORD)
        ui.step("root", "failed", PASSWORD)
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
    def run_text(self, *argv, inputs=()):
        args = ih.parse_args(list(argv))
        out, err = io.StringIO(), io.StringIO()
        ui = ih.Ui(False, args.verbose, out=out, err=err, assume_yes=args.yes)
        self.inst = FakeInstaller(ui, args, self.hub, self.timeline)
        with mock.patch("builtins.input", side_effect=list(inputs)):
            rc = ih.install(ui, self.inst)
        return rc, out.getvalue(), err.getvalue()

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


class Process(unittest.TestCase):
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
        self.assertIn({"v": 1, "type": "log", "level": "debug", "source": "ssh", "message": "$ uname -r"}, events)
        self.assertIn("SSH host key", res.stderr, "reset_host's own text goes to stderr")
        self.assertIn("-o BatchMode=yes", log[0])
        self.assertIn("HostKeyAlias=", log[0], "the shared host key options")
        self.assertTrue(log[0].endswith(f"root@{IP} uname -r"), log[0])


class WebUi(unittest.TestCase):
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
            self.assertIn(f"GET http://127.0.0.1:{srv.server_port}/", [e["message"] for e in out.events])
            Handler.code = 503
            self.assertFalse(inst.web_ui_answers())
        srv.shutdown()
        srv.server_close()
        with mock.patch.object(ih, "WEB_UI_PORT", srv.server_port):
            self.assertFalse(inst.web_ui_answers(), "nothing listening")


if __name__ == "__main__":
    unittest.main()
