"""End-to-end checks of the Android Lab package. No physical Hub or remote required.

Install with suite.ps1 -Lab -Probe -Install -Serial ... first. No package data,
network settings, device accounts or real credentials are reset by this runner.
"""
from argparse import ArgumentParser
from contextlib import contextmanager
from http.client import HTTPConnection
from http.server import ThreadingHTTPServer
from pathlib import Path
import copy
import json
import os
import re
import subprocess
import tempfile
import threading
import time

import hub

HERE = Path(__file__).resolve().parent
NAME = "io.github.avias8.harmonyng.android.lab"
PORT = 18189
HOST_PORT = None
PROBE = NAME + ".probe/proof.Probe"
HOME = "press-Living_Room,see-Activities"
LOGIN = "press-Living_Room,see-Username,press-Username,text-user,press-Password,text-fixture"
DETAILS = HOME + ",press-Hub_details,wait-1150"
MORE = DETAILS + ",scroll-Check_for,wait-445,scroll-Remotes,wait-705"
MAP = HOME + ",press-Remotes,see-Map_buttons,wait-600,press-Map_buttons,see-Photo,wait-620"
EDIT = MAP + ",press-Red,press-Apple_TV,scroll-Apple_TV,wait-670,press-Matter_buttons,wait-540,press-Button_4"
RADIO = HOME + ",press-Remotes,see-Map_buttons,wait-480,scroll-Map_buttons,wait-670"
ELITE = (RADIO + ",scroll-Map_buttons,wait-560,scroll-Map_buttons,wait-620,"
         "press-Map_buttons_for_Harmony_Elite,see-Assign,press-Assign,wait-630,scroll-Default,"
         "wait-550,press-Living_Room_TV,scroll-Living_Room_TV,wait-330,press-Filter_list,text-search,wait-540")
SETUP = "see-Open_Harmony,wait-360,press-Open_Harmony,wait-840"
BACKUP = SETUP + ",see-Back_up_Hub_settings,press-Back_up_settings"


def require(ok, reason):
    if not ok:
        raise AssertionError(reason)


def one_save(observed, route):
    require(observed["security"]["save_attempts"] == 1 and
            [c["command"] for c in observed["commands"]] == [route], "Unexpected mapping save count")


def control(*actions):
    """Contact only the synthetic Hub in the current Python process."""
    for key in actions:
        require(HOST_PORT is not None, "Start the local fixture first")
        http = HTTPConnection("127.0.0.1", HOST_PORT, timeout=4)
        try:
            http.request("GET", "/api/test/" + key)
            response = http.getresponse()
            require(response.status == 200, f"Unknown fixture action {key}")
            result = json.loads(response.read())
        finally:
            http.close()
    return result


class Lab:
    def __init__(self, args, dest):
        self.args = args
        self.dest = dest
        self.history = []
        sdk = Path(os.environ.get("ANDROID_HOME", "")) / "platform-tools"
        binary = sdk / ("adb.exe" if os.name == "nt" else "adb")
        self.adb = [str(binary) if binary.is_file() else "adb", "-s", args.serial]

    def call(self, *cmd):
        for attempt in range(3):
            try:
                return subprocess.run(self.adb + list(cmd), capture_output=True, text=True,
                                      encoding="utf-8", timeout=25, check=True).stdout.strip()
            except subprocess.CalledProcessError as err:
                if cmd[0] != "pull" or attempt == 2:
                    raise RuntimeError(err.stderr.strip() or "ADB operation failed") from None
                time.sleep(1)

    @contextmanager
    def fixture(self):
        require(self.call("get-state") == "device", "ADB not authorized")
        require(self.call("shell", "pm", "path", NAME).startswith("package:"), "Install the Lab APK")
        require(PROBE in self.call("shell", "pm", "list", "instrumentation", NAME),
                "Install the matching -Lab -Probe APK")
        global HOST_PORT
        # Each run has a separate loopback-only Hub. The phone and the Quest
        # can exercise different fault cases without sharing any model state.
        with ThreadingHTTPServer(("127.0.0.1", 0), hub.AndroidHub) as service:
            HOST_PORT = service.server_port
            worker = threading.Thread(target=service.serve_forever, daemon=True)
            worker.start()
            sock = "tcp:" + str(PORT)
            try:
                # Never displace another developer's mapping.
                self.call("reverse", "--no-rebind", sock, f"tcp:{HOST_PORT}")
                try:
                    control("issue", "clear")
                    yield
                finally:
                    self.call("reverse", "--remove", sock)
            finally:
                HOST_PORT = None
                service.shutdown()
                worker.join(timeout=5)

    def scenario(self, name, steps, *, example=None, switch=None, shots=True):
        print("Running", name, flush=True)
        before = control("clear", "observed")
        args = ["shell", "am", "instrument", "-w"]
        if example:
            args += ["-e", "example", example]
        require(re.fullmatch(r"[A-Za-z0-9_,.\-]+", steps), "Invalid lab argument")
        args += ["-e", "steps", steps, PROBE]
        self.call("shell", "input", "keyevent", "KEYCODE_WAKEUP")
        timeout = time.monotonic() + (210 if "hotspots" in steps else 80)
        log = self.dest / (name + ".log")
        fired = False
        with log.open("wb") as output:
            proc = subprocess.Popen(self.adb + args, stdout=output, stderr=subprocess.STDOUT)
            try:
                wake = time.monotonic() + 1.6
                while proc.poll() is None:
                    if time.monotonic() > timeout:
                        raise TimeoutError(name)
                    if time.monotonic() >= wake:
                        self.call("shell", "input", "keyevent", "KEYCODE_WAKEUP")
                        wake = time.monotonic() + 1.6
                    if switch and not fired and ("test_" + switch[0] + ".png").encode() in log.read_bytes():
                        control(switch[1])
                        fired = True
                    time.sleep(.14)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=10)
                    self.call("shell", "am", "force-stop", NAME)
        result = log.read_text(encoding="utf-8", errors="replace")
        if shots:
            for shot in re.findall(r"test_([A-Za-z_0-9]+)\.png", result):
                path = f"/sdcard/Android/data/{NAME}/files/test_{shot}.png"
                target = self.dest / (shot + ".png")
                self.call("pull", path, str(target))
                with target.open("rb") as stream:
                    require(stream.read(8) == b"\x89PNG\r\n\x1a\n", f"No image for {shot}")
                self.call("shell", "unlink", path)
        require(proc.returncode == 0 and "INSTRUMENTATION_CODE: -1" in result, result[-1400:])
        require(not switch or fired, "Missed fault injection")
        observed = control("observed")
        observed["connections"] -= before["connections"]
        observed["issued"] -= before["issued"]
        observed["rejected"] -= before["rejected"]
        if "hotspots" in steps:
            observed["buttons"] = re.findall(r"INSTRUMENTATION_STATUS: Photo=(.*)", result)
            require(len(set(observed["buttons"])) == 51, "Missing or repeated PS3 buttons")
        self.history.append(dict(name=name, observed=observed))
        (self.dest / "observed.json").write_text(json.dumps(self.history, indent=2), encoding="utf-8")
        return observed

    def access(self):
        # A previous lab run may have a remembered synthetic grant. Reject
        # that token in the fixture, never delete the real app's credentials.
        control("online")
        s = self.scenario("once", "vault," + LOGIN +
                          ",press-Sign_in_once,see-Activities,wait-410,shot-once")
        require(s["security"]["passwords"] == 1 and not s["issued"], "A session issued a token")
        control("issue")
        s = self.scenario("unavailable", LOGIN + ",press-Sign_in_and_remember,see-Activities,shot-noVault",
                          example="vault-unavailable")
        require(s["security"]["passwords"] == 1 and not s["issued"], "Vault failure persisted a login")
        s = self.scenario("storage-failed", LOGIN + ",press-Sign_in_and_remember,see-Activities,shot-full",
                          example="vault-full")
        require(s["issued"] == 1 and s["security"]["revocations"] == 1, "Unused token not revoked")
        self.remember()
        s = self.scenario("restart", HOME + ",wait-520,shot-home")
        require(not s["issued"] and not s["security"]["passwords"], "Unexpected credential prompt")
        control("offline")
        s = self.scenario("offline", "press-Living_Room,wait-1950,shot-offline")
        require(not s["commands"] and not s["security"]["revocations"], "Offline state changed access")
        control("issue")
        s = self.scenario("back-online", HOME + ",wait-340")
        require(not s["issued"] and not s["security"]["passwords"], "Offline state lost credentials")
        s = self.scenario("signout", MORE + ",scroll-More_plugins,wait-550,shot-security,press-Sign_out,"
                          "wait-1400,shot-signedOut")
        require(s["security"]["revocations"] == 1 and not s["commands"], "Sign-out did not revoke access")
        s = self.scenario("after-signout", "press-Living_Room,see-Username,shot-afterSignout")
        require(not s["connections"] and not s["rejected"], "Reused a signed-out credential")
        self.remember("relogin")
        control("online")
        s = self.scenario("expired", "press-Living_Room,see-Username,shot-expired")
        require(s["rejected"] and not s["connections"] and not s["commands"], "Expired grant not rejected")
        control("issue")
        self.remember("renewed")

    def remember(self, name="remember"):
        s = self.scenario(name, LOGIN + ",press-Sign_in_and_remember,see-Activities,wait-540,shot-" + name)
        require(s["issued"] == 1 and s["security"]["passwords"] == s["security"]["logouts"] == 1,
                "Login promotion failed")

    def companion(self):
        for name, steps in [
            ("privacy", "see-Help,press-Privacy,see-Finding_and_using,absent-Enter_address,"
                        "wait-550,shot-privacy,back,see-Enter_address"),
            ("help", "press-Help,see-Find_a_Hub,see-Close,wait-570,shot-help,"
                     "scroll-Find_a_Hub,wait-500,scroll-Connect_a_cable,wait-570,"
                     "shot-helpFooter,press-Done,see-Enter_address"),
        ]:
            s = self.scenario(name, steps)
            require(not s["commands"] and not s["security"]["passwords"] and not s["security"]["save_attempts"],
                    "Reading offline help affected the Hub")
        s = self.scenario("remote", HOME + ",press-Remote,see-OK,wait-350,shot-remote,press-OK,"
                          "wait-550,shot-sent,wait-5800,shot-reconnected", switch=("sent", "drop"))
        require(s["connections"] >= 2, "No new socket after interruption")
        require([(c["transport"], c["command"]) for c in s["commands"]] == [("ws", "Select")],
                "Lost, repeated or replayed command")
        s = self.scenario("navigate", HOME + ",press-Remote,see-OK,press-More_commands,"
                          "see-Guide,wait-450,shot-commands,absent-OK,back,see-OK,press-Touchpad,wait-470,"
                          "shot-touchpad,press-Favorites,wait-540,shot-favorites,press-Devices,"
                          "wait-600,shot-devices")
        require(not s["commands"], "Unexpected command from navigation")
        s = self.scenario("photos", MAP + ",shot-PS3," +
                          ("hotspots-touch" if self.args.touch else "hotspots") + ",wait-450")
        require(not s["commands"] and not s["security"]["save_attempts"], "Editing caused a write")
        for fault in ("operator", "changed"):
            try:
                start = "before" + fault
                s = self.scenario("block-" + fault, EDIT + ",shot-" + start + ",wait-1450,press-Save_to_Hub,"
                                  "see-Check_Hub,wait-420,shot-blocked" + fault, switch=(start, fault))
                require(not s["commands"] and not s["security"]["save_attempts"], "Unsafe save attempt")
            finally:
                control("admin", "original")
        control("lost")
        expected = copy.deepcopy(hub.model.routes["remote-mapping"])
        expected["activities"]["2"] = {
            "ps3:red": dict(deviceId="smart", command="Button4", action="device_cmd", type="command")
        }
        s = self.scenario("lost-reply", EDIT + ",press-Save_to_Hub,see-Check_Hub,wait-430,shot-interrupted,"
                          "press-Check_Hub,see-Saved,absent-Save_to_Hub,absent-Check_Hub,shot-readback")
        one_save(s, "remote-mapping")
        require(hub.model.routes["remote-mapping"] == expected,
                "Activity-specific mapping changed unrelated keys or defaults")

    def mappings(self):
        ps3 = copy.deepcopy(hub.model.routes["remote-mapping"])
        rf = "rf-mapping?slot=1"
        elite = "rf-mapping?slot=2"
        s = self.scenario("radio", RADIO + ",see-84,see-Light_1,shot-feedback,press-Map_buttons_for_Harmony_Companion,"
                          "see-Buttons,wait-730,press-Buttons,press-Red,wait-440,scroll-Default,wait-470,"
                          "press-Matter_buttons,press-Button_2,press-Save_to_Hub,see-Saved,wait-450,shot-radio")
        one_save(s, rf)
        button = dict(deviceId="smart", command="Button2", action="device_cmd", type="command")
        expected = {"activities": {"-1": {"Red": button}}}
        require(hub.model.routes[rf] == expected, "Default Matter assignment did not match")

        # Open a new app process for restoration. It must rebuild the hidden
        # command and retained hardware keys entirely from the last readback.
        for restore in (False, True):
            action = "restore" if restore else "hide"
            steps = (",see-3_on_screen,press-Restore_to_screen" if restore else
                     ",see-4_on_screen,shot-filtered,press-Hide_from_screen")
            s = self.scenario(action, ELITE + steps + ",press-Save_to_Hub,see-Saved,wait-510,shot-" + action)
            one_save(s, elite)
            commands = ["PowerOn", "PowerOff", "InputHDMI1"]
            def keys(names):
                return [dict(deviceId="1", command=c, label=c) for c in names]
            held = [c for c in hub.model.keys if c not in commands + ["Home"]]
            tv = dict(screen_buttons=keys(commands + (["Home"] if restore else [])), mapper_held=keys(held))
            if not restore:
                tv["mapper_hidden"] = keys(["Home"])
            require(hub.model.routes[elite] == {"activities": {"-1": {}}, "devices": {"1": tv}},
                    "Unexpected touchscreen inventory after " + action)
            require(hub.model.routes[rf] == expected and hub.model.routes["remote-mapping"] == ps3,
                    "Changing the touchscreen modified another remote")

    def equipment(self):
        control("plugins-ready", "baseline")
        enter = MORE + ",press-Device_library,see-Import_READYWARE,wait-690,"
        s = self.scenario("invalid-json", enter + "document-invalid,press-Import_READYWARE,picked,wait-990,"
                          "absent-Add_to_Hub,shot-invalid")
        require(not s["commands"], "Invalid file triggered an action")
        s = self.scenario("import", enter + "document-ir,press-Import_READYWARE,picked,see-Add_to_Hub,"
                          "wait-350,shot-import,press-Add_to_Hub,wait-1560,shot-imported")
        # The first batch travels inside device-save. Further commands-batch
        # requests are only needed when the payload exceeds the size budget.
        require([c["command"] for c in s["commands"]] == ["device-save"],
                "Unexpected READYWARE writes")
        saved = [d for d in hub.model.devices if d.get("name") == "Infrared device"]
        require(len(saved) == 1 and saved[0]["type"] == "IR" and
                sorted(c["name"] for c in saved[0]["commands"] if c.get("raw")) == ["Mute", "Power"],
                "Unexpected READYWARE command readback")
        control("baseline", "plugins-empty")
        s = self.scenario("matter", DETAILS + ",see-Add_Matter_support,shot-matter,"
                          "press-Add_Matter_support,see-Google_Home,wait-650,shot-installed,"
                          "press-Google_Home,wait-650,shot-google")
        require([(c["command"], c["plugin"]) for c in s["commands"]] ==
                [("plugins/install", "harmony-matter")], "Unexpected Matter installation")
        control("plugins-full")
        s = self.scenario("remove-plugin", MORE + ",press-More_plugins,see-Plugin_library,wait-780,"
                          "shot-library,scroll-Matter_bridge,wait-540,press-Apple_TV,wait-900,scroll-Apple_TV,"
                          "wait-550,press-Remove,wait-730,shot-confirm,press-Confirm_removal,wait-1310,shot-removed")
        require([(c["command"], c["plugin"]) for c in s["commands"]] ==
                [("plugins/uninstall", "apple-tv")], "Unexpected plugin removal")
        control("apple-ir", "plugins-full")
        s = self.scenario("apple-tv", MORE + ",press-More_plugins,see-Plugin_library,wait-760,"
                          "scroll-Matter_bridge,wait-710,press-Set_up,see-Hostname,wait-420,shot-appleForm,"
                          "press-Hostname,text-player,press-Request_four,see-Pairing_code,wait-420,shot-applePin,"
                          "press-Pairing_code,text-pin,wait-510,press-Pair,see-Combine_devices,shot-appleChoice,"
                          "press-Combine_devices,wait-1470,shot-combined")
        require([(c["command"], c.get("action")) for c in s["commands"]] ==
                [("plugins/pair", "start"), ("plugins/pair", "pin"), ("device-save", None)],
                "Unexpected Apple TV commands")
        box = next(d for d in hub.model.devices if d["id"] == "ir-box")
        keys = {c["id"]: c for c in box["commands"] if c.get("id")}
        require(box["type"] == "Combined" and len(box["commands"]) == 43 and
                keys["ok-original"]["irKeyCode"] == "0000 006D 0001 0000 0010 0020" and
                keys["ok-original"]["raw"] == "PLUGIN:apple-tv:Select" and
                keys["learned"]["raw"] == "0000 006D 0001 0000 0010 0030",
                "Combined device lost IR fallback, key identity or learned code")
        control("plugins-ready", "baseline")

    def setup(self):
        for name, steps in (
                ("local-key", "press-Use_an_existing_owner_key,see-Owner_key_saved,wait-500"),
                ("keep-key", "press-Owner_key_saved,see-Forget_this_owner_key,wait-470,shot-keepKey,"
                 "press-Keep_key,see-Owner_key_saved"),
                ("forget-key", "press-Owner_key_saved,press-Forget_on_this_device,see-Use_an_existing_owner_key"),
                ("key-cleared", "see-Use_an_existing_owner_key,absent-Owner_key_saved")):
            result = self.scenario(name, SETUP + "," + steps, example="start-owner")
            require(not result["commands"] and not result["connections"], "Owner key preview reached a Hub")

        for error in ("interrupted", "truncated"):
            self.scenario("backup-" + error, BACKUP + ",see-Installation_paused,wait-540,"
                          "see-Copy_diagnostic_details,absent-Allow_once,absent-Continue_installation,shot-" + error + ",press-Retry_backup,"
                          "see-Installation_paused", example="install-backup-" + error)
        self.scenario("cancel", BACKUP + ",see-Cancel_installation,press-Cancel_installation,"
                      "see-Installation_cancelled,shot-cancelled,see-Manage_a_Hub", example="install-backup-cancel")
        for name, case, action in (
                ("declineTool", "no-tools", "shot-archiveDecline"),
                ("allowTool", "no-metadata", "shot-archiveOffer,press-Retry_read,see-Additional_backup_support_required,"
                 "wait-580,press-Allow_once,see-Preview_backup_verified,see-Archive_and_SHA,"
                 "wait-480,shot-archiveReady"),
                ("cleanupFailed", "no-cleanup", "press-Allow_once,see-Installation_blocked,"
                 "see-Saved_privately,absent-Continue_installation,wait-500,shot-archiveCleanup")):
            s = self.scenario(name, BACKUP + ",see-Additional_backup_support_required,wait-560,"
                              "absent-Continue_installation," + action + ",press-Stop_here,see-Manage_a_Hub",
                              example="install-backup-" + case)
            require(not s["commands"] and not s["connections"], "Temporary tool preview reached a Hub")
        for other in (False, True):
            case = "wrongUnit" if other else "roundTrip"
            steps = (BACKUP + ",see-Preview_backup_verified,wait-550,shot-" + case + "Backup,"
                     "document-save,press-Save_verified_ZIP,picked,archive,wait-530,press-Stop_here,"
                     "see-Manage_a_Hub,scroll-Manage_a_Hub,wait-630,press-Recover_Hub_settings,"
                     "see-Import_verified,document-restore,press-Import_verified,picked,wait-1100,"
                     "shot-" + case + "Import,disabled-Put_it_back")
            if other:
                steps += ",see-Choose_an_intact,absent-Put_back_its_Logitech_setup"
            else:
                steps += (",see-Verified_settings_added,press-Put_back_its_Logitech,wait-530,"
                          "shot-restoreChosen,press-Put_it_back,see-Review_recovery,wait-430,"
                          "shot-restoreReview,press-Cancel,see-Put_it_back,press-Put_it_back,"
                          "see-Review_recovery,back,see-Put_it_back,press-Put_it_back,"
                          "see-Review_recovery,press-Confirm_restore,wait-1700,shot-restoring,"
                          "see-Start_over,wait-520,shot-restored")
            s = self.scenario(case, steps, example="install-backup-other" if other else "install-backup")
            require(not s["commands"] and not s["connections"], "Settings rehearsal reached a Hub")
        self.scenario("trust", BACKUP + ",see-Installation_paused,press-Choose_trusted,see-Ready_to_retry,"
                      "press-Retry_backup,see-Preview_backup_verified,wait-380,shot-retry,press-Stop_here",
                      example="install-backup-trust")
        self.scenario("handset", SETUP + ",see-Check_remote,shot-connect,press-Check_remote,"
                      "see-Back_up_and_update,wait-320,shot-review,press-Back_up_and_update,"
                      "see-Choose_a_Hub,wait-520,shot-checked", example="handset-connect")
        for title, example, checks in (
                ("upgrade", "update-summary", "see-Your_Hub_is_upgraded,see-Finish"),
                ("newer", "update-newer", "see-Check_Hub_compatibility,see-Upgrade_unavailable,disabled-Back_up_and_upgrade"),
                ("recovery", "recover-setup", "see-Recover_this_Hub,see-Put_it_back"),
                ("resources", "plugins-crowded", "press-Hub_and_plugin_details,see-Hide_details,see-Storage,see-RAM._Unknown"),
                ("ram32", "plugins-ram32", "press-Hub_and_plugin_details,see-RAM._28.0_MB_of_32.0_MB"),
                ("ram64", "plugins-ram64", "press-Hub_and_plugin_details,see-RAM._46.0_MB_of_64.0_MB"),
                ("matterHome", "plugins-matter", "see-In_Apple_Home,see-Matter_settings"),
                ("matterGoogle", "plugins-matter-google", "see-In_Google_Home,see-Matter_settings")):
            s = self.scenario(title, SETUP + "," + checks + ",wait-650,shot-" + title, example=example)
            require(not s["commands"] and not s["connections"], "Example accessed a network Hub")

    def run(self):
        with self.fixture():
            if not self.args.reuse_login:
                self.access()
            for group in self.args.groups:
                if group != "access":
                    getattr(self, group)()
            print(len(self.history), "Lab scenarios passed", self.dest, flush=True)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True, help="Target listed by adb devices")
    parser.add_argument("--reuse-login", action="store_true", help="Use a previous synthetic Lab grant")
    parser.add_argument("--touch", action="store_true", help="Use touch injection for PS3 keys on an awake phone")
    parser.add_argument("--groups", nargs="+", choices=("access", "companion", "mappings", "equipment", "setup"),
                        default=("companion", "mappings", "equipment", "setup"),
                        help="The sign-in checks run first to establish a synthetic login")
    args = parser.parse_args()
    parent = HERE.parent / "target" / "validation"
    parent.mkdir(parents=True, exist_ok=True)
    dest = Path(tempfile.mkdtemp(prefix="phone-" if args.touch else "panel-", dir=parent))
    print("Evidence", dest, flush=True)
    Lab(args, dest).run()
