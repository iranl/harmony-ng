#!/usr/bin/env python3
"""
Hub daemon scenarios on the mock hardware layer (hub_daemon_test in dry-run mode, mock root
/tmp/harmony_mock). No remote process runs here: the remote UI, its input, framebuffer and
battery code are tested by test_remote_mock_ui.c and the remote unit tests.

  - daemon start and health (the answer must come from this daemon)
  - activity stop leaves the Hub idle
  - remote unpair: FORGET reaches hub_btstack's command file, the map loses the address
  - Pronto IR blast
  - IR learning from the mock IR receiver (timings, playback, 408/409/503 cases, a stalled
    receiver)
  - MQTT password save rules and the authentication guard
"""

import os
import sys
import time
import subprocess
import urllib.request
import urllib.error
import json
import signal
import fcntl
import threading
import urllib.error

# Add current dir to import mock hardware tools
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
MOCK_DIR = os.path.join(SCRIPT_DIR, "mock_hardware")
sys.path.insert(0, MOCK_DIR)

from mock_controller import MockHardwareController
from mock_rf_router import CC2544VirtualRouter

REPO_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
TEST_PORT = 8998
MOCK_BASE = "/tmp/harmony_mock"

from ir_rx_signal import ir_rx_bitstream  # noqa: E402  (the receiver's data, shared with test_ws_events)

# Unit id of the co-simulation Hub and the MQTT client id derived from it (mqtt_client_id_for_hub:
# "harmony_hub_" and the last 11 letters or digits)
COSIM_UNIT_ID = "20151231235959-123456"
COSIM_CLIENT_ID = "harmony_hub_" + "".join(c for c in COSIM_UNIT_ID if c.isalnum())[-11:].lower()


def mfg_image(unit_id):
    """A mfg partition image with the unit id record where hub_info reads it (0x9000)"""
    import struct

    def rec(v):
        b = v.encode("ascii")
        return struct.pack("!I", len(b)) + b
    recs = b"harmony!" + rec("unitid") + rec(unit_id) + rec("arch") + rec("0x11")
    img = bytearray(b"\xff" * 0x10000)
    img[0x9000:0x9000 + len(recs)] = recs
    return bytes(img)


def learned_durations(raw):
    """The P/S durations (us) of a learned raw string F<carrier hex>P<hex>S<hex>..."""
    out, num = [], ""
    for ch in raw[1:] + "P":
        if ch in "PS":
            if num:
                out.append(int(num, 16))
            num = ""
        elif ch not in " ":
            num += ch
    return out[1:]  # the first number is the carrier


class CoSimulationRunner:
    def __init__(self):
        self.mock_ctrl = MockHardwareController(MOCK_BASE)
        self.rf_router = CC2544VirtualRouter(MOCK_BASE)
        self.hub_proc = None
        self.hub_log_path = os.path.join(REPO_ROOT, "build/tmp/test_host", "co_sim_hub_daemon.log")
        self.passed = 0
        self.failed = 0

    def record(self, test_name, success, detail=""):
        if success:
            self.passed += 1
            print(f"  [\033[92mPASS\033[0m] {test_name} ({detail})")
        else:
            self.failed += 1
            print(f"  [\033[91mFAIL\033[0m] {test_name} - {detail}")

    def http_get(self, path):
        url = f"http://127.0.0.1:{TEST_PORT}{path}"
        req = urllib.request.Request(url, headers={"Accept": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=3.0) as resp:
                return resp.status, json.loads(resp.read().decode())
        except Exception as e:
            return 0, str(e)

    def http_post(self, path, payload):
        url = f"http://127.0.0.1:{TEST_PORT}{path}"
        data = json.dumps(payload).encode()
        req = urllib.request.Request(url, data=data, headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=3.0) as resp:
                return resp.status, json.loads(resp.read().decode())
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode(errors="replace")
        except Exception as e:
            return 0, str(e)

    def http_post_status(self, path, payload, timeout=15.0):
        """POST that keeps the status code of an error reply (http_post turns those into 0)"""
        url = f"http://127.0.0.1:{TEST_PORT}{path}"
        req = urllib.request.Request(url, data=json.dumps(payload).encode(),
                                     headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return resp.status, json.loads(resp.read().decode() or "{}")
        except urllib.error.HTTPError as e:
            try:
                return e.code, json.loads(e.read().decode() or "{}")
            except ValueError:
                return e.code, {}
        except Exception as e:
            return 0, {"error": str(e)}

    def run(self):
        print("\n=======================================================")
        print("  Harmony Hub & Remote Co-Simulation Suite")
        print("=======================================================\n")

        # 1. Setup Mock Hardware Environment
        print("[-] Step 1: Initializing Virtual Hardware Environment...")
        self.mock_ctrl.setup_environment()
        self.rf_router.start()
        time.sleep(0.2)
        print(f"    mock hardware under {MOCK_BASE}")

        # 2. Start Hub Daemon in Host Test Mode
        hub_bin = os.path.join(REPO_ROOT, "build/tmp/test_host/hub_daemon_test")
        # Rebuild when any daemon source is newer than the binary: building only when it was
        # missing kept testing an old daemon after a source change
        src_dir = os.path.join(REPO_ROOT, "payload/source")
        newest_src = max((os.path.getmtime(os.path.join(src_dir, f)) for f in os.listdir(src_dir)
                          if f.endswith((".c", ".h"))), default=0)
        if not os.path.exists(hub_bin) or os.path.getmtime(hub_bin) < newest_src:
            print(f"[-] Compiling host test daemon at {hub_bin}...")
            from hub_harness import build_hub_daemon_test
            try:
                build_hub_daemon_test()
            except RuntimeError as e:
                print(f"Compilation failed: {e}")
                sys.exit(1)

        print(f"[-] Launching Hub Daemon on port {TEST_PORT}...")
        env = os.environ.copy()
        env["HARMONY_MOCK_DIR"] = MOCK_BASE
        env["HARMONY_MOCK_ROLE"] = "hub"
        libmock = os.path.join(REPO_ROOT, "build/tmp/test_host/libmock_hardware.so")
        if os.path.exists(libmock):
            env["LD_PRELOAD"] = libmock

        # a unit id in a mfg partition image: the MQTT client id of this Hub is derived from it
        self.mfg_path = os.path.join(MOCK_BASE, "mfg_cosim.bin")
        os.makedirs(MOCK_BASE, exist_ok=True)
        with open(self.mfg_path, "wb") as f:
            f.write(mfg_image(COSIM_UNIT_ID))

        self.hub_proc = subprocess.Popen(
            [hub_bin, "--dry-run", "--port", str(TEST_PORT), "--mfg-file", self.mfg_path],
            env=env, stdout=open(self.hub_log_path, "w"), stderr=subprocess.STDOUT
        )

        # Wait for daemon to respond
        live = False
        for _ in range(15):
            time.sleep(0.2)
            st, _ = self.http_get("/health")
            if st == 200:
                live = True
                break

        # The answer must come from this daemon: one left running by an earlier aborted run
        # holds the port, this one exits on the bind error, and the health check still passes
        if live and self.hub_proc.poll() is not None:
            live = False
            print(f"[!] Port {TEST_PORT} is answered by another process; the test daemon exited")
        self.record("Hub Daemon Startup & Health", live, f"Port {TEST_PORT}")
        if not live:
            self.cleanup()
            return

        # 3. Test Activity Switch API & State Engine
        print("[-] Step 2: Testing Activity Execution in Co-Simulation...")
        st, res = self.http_post("/api/activity-stop", {"dry_run": 1})
        idle = None
        for _ in range(25):
            ast, idle = self.http_get("/api/activity")
            idle = idle if isinstance(idle, dict) else {}
            if ast == 200 and str(idle.get("activity")) == "-1" and not idle.get("busy"):
                break
            time.sleep(0.2)
        self.record("Activity stop leaves the Hub idle (activity -1, not busy)",
                    st == 200 and str((idle or {}).get("activity")) == "-1" and not (idle or {}).get("busy"),
                    f"HTTP {st} {idle}")

        # 3b. Forget the BLE remote: the command reaches hub_btstack, the map loses its address
        print("[-] Step 2b: Forgetting the pinned BLE remote...")
        cmd_file = "/tmp/hub_btstack_cmd"
        map_path = os.path.join(MOCK_BASE, "data", "harmony", "bt_remote_map.json")
        try:
            os.makedirs(os.path.dirname(map_path), exist_ok=True)
            with open(map_path, "w") as f:
                json.dump({"remote": {"bdaddr": "11:22:33:44:55:66"}, "mapping": {"KEY_UP": "DirectionUp"}}, f)
            if os.path.exists(cmd_file):
                os.remove(cmd_file)
            st, res = self.http_post("/api/remote-unpair", {})
            res = res if isinstance(res, dict) else {"error": res}
            cmd = open(cmd_file).read().strip() if os.path.exists(cmd_file) else ""
            # The daemon runs with --dry-run: the command is logged instead of sent
            time.sleep(0.2)
            if not cmd and "BTstack command simulated: FORGET" in open(self.hub_log_path).read():
                cmd = "FORGET"
            self.record("Remote unpair: FORGET sent to hub_btstack",
                        st == 200 and res.get("ok") is True and res.get("state") == "standby" and cmd == "FORGET",
                        f"HTTP {st} {res} cmd={cmd!r}")
            m = {}
            if os.path.exists(map_path):
                with open(map_path) as f:
                    m = json.load(f)
            self.record("Remote unpair: map keeps its mapping, loses the address",
                        res.get("map_cleared") is True and "bdaddr" not in m.get("remote", {})
                        and m.get("mapping", {}).get("KEY_UP") == "DirectionUp",
                        f"map_cleared={res.get('map_cleared')} {m}")
        finally:
            for p in (cmd_file, map_path):
                if os.path.exists(p):
                    os.remove(p)

        # 4. Test Direct Pronto Hex Blast & Verify Waveform in Mock Blaster
        print("[-] Step 3: Testing IR Blast & Mock IR Receiver...")
        pronto = "0000 0067 0000 000d 0060 0018 0030 0018 0018 0018 0030 0018 0018 0018 0030 0018 0018 0018 0018 0018 0030 0018 0018 0018 0018 0018 0018 0018 0018 03a0"
        st, blast_res = self.http_post("/api/ir-send", {"pronto": pronto, "port": 7, "repeats": 1})
        self.record("Pronto Hex IR Blast Command", st == 200 and blast_res.get("ok") is True, f"HTTP {st}")

        # 4b. Learn an IR signal from the receiver (POST /api/capture) and play it back
        print("[-] Step 3b: Learning an IR signal from the Hub's IR receiver...")
        rx_path = os.path.join(MOCK_BASE, "i2s_rx")
        # Sony SIRC 12-bit frame: 2.4 ms header, then 1.2 ms (1) or 0.6 ms (0) marks, 0.6 ms spaces
        bits12 = [1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0]
        sirc = [2400, 600]
        for i, b in enumerate(bits12):
            sirc.append(1200 if b else 600)
            if i < len(bits12) - 1:
                sirc.append(600)
        try:
            with open(rx_path, "wb") as f:
                f.write(ir_rx_bitstream(sirc, idle_after_us=30000))
            st, cap = self.http_post_status("/api/capture", {"timeout": 3})
            raw = cap.get("raw", "") if isinstance(cap, dict) else ""
            got = learned_durations(raw) if raw else []
            # a single frame (no second one seen) ends with the default 40 ms gap
            want = sirc + [40000]
            # whole carrier pulses make a mark up to half a period (13 us at 38 kHz) off its nominal length
            exact = len(got) == len(want) and all(abs(a - b) <= 15 for a, b in zip(got, want))
            self.record("IR learn: a Sony 12-bit frame comes back with every pulse and space (+-15 us)",
                        st == 200 and exact and cap.get("keycode") == raw,
                        f"HTTP {st} {len(got)}/{len(want)} durations {got[:6]} {raw[:60]}")
            carrier = cap.get("carrier_hz") or 0
            self.record("IR learn: carrier, pulse count and length reported",
                        37500 <= carrier <= 38500 and raw.startswith("F%X" % carrier) and
                        cap.get("pulses") == len(want) and cap.get("duration_us") == sum(got),
                        f"pulses={cap.get('pulses')} duration_us={cap.get('duration_us')} carrier={carrier}")
            self.record("IR learn: one frame is reported as one", cap.get("frames") == 1, f"frames={cap.get('frames')}")

            # a whole press: three Sony frames 45 ms apart (start to start) are kept, as the stock
            # capture keeps them (it reads until 200 ms without light)
            press = []
            for r in range(3):
                press += sirc
                if r < 2:
                    press.append(45000 - sum(sirc))
            with open(rx_path, "wb") as f:
                f.write(ir_rx_bitstream(press, idle_after_us=250000))
            st, cap3 = self.http_post_status("/api/capture", {"timeout": 3})
            raw3 = cap3.get("raw", "") if isinstance(cap3, dict) else ""
            got3 = learned_durations(raw3) if raw3 else []
            want3 = press + [45000 - sum(sirc)]
            whole = len(got3) == len(want3) and all(abs(a - b) <= 15 for a, b in zip(got3[:-1], want3[:-1]))
            self.record("IR learn: every frame of a press is kept (three Sony frames, each gap as measured)",
                        st == 200 and whole and cap3.get("frames") == 3,
                        f"HTTP {st} frames={cap3.get('frames') if isinstance(cap3, dict) else None} {len(got3)}/{len(want3)} durations")

            st, tst = self.http_post_status("/api/ir-test-learned", {"deviceId": "", "raw": raw, "keycode": raw})
            self.record("IR learn: the learned code plays back (ir-test-learned)",
                        st == 200 and tst.get("ok") is True, f"HTTP {st} {tst}")
            st, tst = self.http_post_status("/api/ir-test-learned", {"deviceId": ""})
            self.record("IR learn: ir-test-learned without a code is 400", st == 400, f"HTTP {st}")

            with open(rx_path, "wb") as f:
                f.write(b"\xff" * 4096)  # the line stays idle: nobody pressed a button
            st, cap = self.http_post_status("/api/capture", {"timeout": 1})
            self.record("IR learn: no signal is 408", st == 408, f"HTTP {st} {cap}")

            os.remove(rx_path)
            st, cap = self.http_post_status("/api/capture", {"timeout": 1})
            self.record("IR learn: no receiver is 503", st == 503, f"HTTP {st} {cap}")

            with open(rx_path, "wb") as f:
                f.write(ir_rx_bitstream(sirc))
            with open("/tmp/harmony_i2s.lock", "a+") as lk:
                fcntl.flock(lk, fcntl.LOCK_EX)  # an IR send holds the I2S hardware
                st, cap = self.http_post_status("/api/capture", {"timeout": 1})
                fcntl.flock(lk, fcntl.LOCK_UN)
            self.record("IR learn: does not wait for the I2S lock an IR send holds (200)",
                        st == 200 and str(cap.get("raw", "")).startswith("F"), f"HTTP {st} {cap}")

            # one capture at a time: a second request while the first waits for a signal
            with open(rx_path, "wb") as f:
                f.write(b"\xff" * 4096)  # nobody presses a button: the first capture keeps waiting
            results = {}
            t = threading.Thread(target=lambda: results.update(first=self.http_post_status("/api/capture", {"timeout": 2})))
            t.start()
            time.sleep(0.5)
            st, cap = self.http_post_status("/api/capture", {"timeout": 1})
            t.join()
            self.record("IR learn: a second capture while one runs is 409",
                        st == 409 and "already running" in str(cap), f"HTTP {st} {cap}")

            # a stalled receive DMA (seen once on a Hub): read never returns, close waits for the DMA
            stall_path = os.path.join(MOCK_BASE, "i2s_rx_stall")
            with open(rx_path, "wb") as f:
                f.write(b"\xff" * 4096)
            open(stall_path, "w").close()
            try:
                t0 = time.time()
                st, cap = self.http_post_status("/api/capture", {"timeout": 8})
                took = time.time() - t0
                self.record("IR learn: a stalled receiver ends the capture with 503 within ~2 s",
                            st == 503 and "stopped delivering" in str(cap) and took < 4.5, f"HTTP {st} {took:.1f}s {cap}")
                t0 = time.time()
                st, cap = self.http_post_status("/api/capture", {"timeout": 8})
                took = time.time() - t0
                self.record("IR learn: while the stalled session is closing, a capture fails at once",
                            st == 503 and "not responding" in str(cap) and took < 1.0, f"HTTP {st} {took:.1f}s {cap}")
            finally:
                os.remove(stall_path)
            time.sleep(0.5)
            st, cap = self.http_post_status("/api/capture", {"timeout": 1})
            self.record("IR learn: capturing works again once the stalled session closed", st == 408, f"HTTP {st} {cap}")
        finally:
            if os.path.exists(rx_path):
                os.remove(rx_path)

        # 7. Settings: MQTT password and enabling authentication
        print("[-] Step 7: Testing the MQTT password save and the authentication guard...")
        data_dir = os.path.join(MOCK_BASE, "data", "harmony")
        users_path = os.path.join(data_dir, "config", "users.json")
        mqtt_path = os.path.join(data_dir, "mqtt.json")
        os.makedirs(os.path.dirname(users_path), exist_ok=True)  # mkdir() is not virtualized by the mock
        for pth in (users_path, mqtt_path):
            if os.path.exists(pth):
                os.remove(pth)
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "host": "127.0.0.1", "username": "u",
                                                  "password": "typed-secret", "keep_password": 1})
        saved = {}
        try:
            with open(mqtt_path) as f:
                saved = json.load(f)
        except (OSError, ValueError):
            pass
        self.record("MQTT save stores a typed password even with keep_password", st == 200 and saved.get("password") == "typed-secret",
                    f"HTTP {st}, password stored: {'password' in saved}")
        # Client id: a first save without one stores this Hub's own (two Hubs sharing one take
        # the broker connection from each other), the status shows it; a stored id is kept
        st_s, mst = self.http_get("/api/mqtt-status")
        def_cid = mst.get("defaultClientId", "") if isinstance(mst, dict) else ""
        self.record("MQTT status offers the client id derived from this Hub's unit id",
                    st_s == 200 and def_cid == COSIM_CLIENT_ID, f"HTTP {st_s} {def_cid!r}, expected {COSIM_CLIENT_ID!r}")
        self.record("MQTT first save without a client id stores the Hub's own",
                    saved.get("clientId") == COSIM_CLIENT_ID, f"stored {saved.get('clientId')!r}")
        # an older cached form fills in the id all Hubs once shared: a first save stores the Hub's own
        os.remove(mqtt_path)
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "host": "127.0.0.1", "username": "u",
                                                  "password": "typed-secret", "clientId": "harmony_hub"})
        with open(mqtt_path) as f:
            saved = json.load(f)
        self.record("MQTT first save sending the once shared harmony_hub stores the Hub's own",
                    st == 200 and saved.get("clientId") == COSIM_CLIENT_ID, f"HTTP {st} {saved.get('clientId')!r}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "clientId": "harmony_hub"})
        with open(mqtt_path) as f:
            saved = json.load(f)
        self.record("MQTT later save of harmony_hub, typed on purpose, is stored",
                    st == 200 and saved.get("clientId") == "harmony_hub", f"HTTP {st} {saved.get('clientId')!r}")
        with open(mqtt_path) as f:
            legacy = json.load(f)
        legacy.pop("clientId", None)
        with open(mqtt_path, "w") as f:
            json.dump(legacy, f)
        st_s, mst = self.http_get("/api/mqtt-status")
        self.record("MQTT status shows the id a stored configuration without one connects with",
                    st_s == 200 and isinstance(mst, dict) and mst.get("config", {}).get("clientId") == "harmony-local-mqtt", f"HTTP {st_s}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "clientId": ""})
        with open(mqtt_path) as f:
            saved = json.load(f)
        self.record("MQTT save of a stored configuration without a client id keeps the old default",
                    st == 200 and saved.get("clientId") == "harmony-local-mqtt", f"HTTP {st} {saved.get('clientId')!r}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "clientId": "my_hub"})
        st2, _ = self.http_post("/api/mqtt-save", {"enabled": False})
        with open(mqtt_path) as f:
            saved = json.load(f)
        self.record("MQTT save keeps a typed client id when a later save sends none",
                    st == 200 and st2 == 200 and saved.get("clientId") == "my_hub", f"HTTP {st}/{st2} {saved.get('clientId')!r}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "password": ""})
        try:
            with open(mqtt_path) as f:
                saved = json.load(f)
        except (OSError, ValueError):
            saved = {}
        self.record("MQTT save with an empty password keeps the stored one", st == 200 and saved.get("password") == "typed-secret", f"HTTP {st}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "username": "", "password": ""})
        try:
            with open(mqtt_path) as f:
                saved = json.load(f)
        except (OSError, ValueError):
            saved = {}
        self.record("MQTT save clearing the user name removes the stored password",
                    st == 200 and saved.get("username") == "" and "password" not in saved, f"HTTP {st}, password stored: {'password' in saved}")
        st, _ = self.http_post("/api/mqtt-save", {"enabled": False, "username": "", "password": "orphan"})
        try:
            with open(mqtt_path) as f:
                saved = json.load(f)
        except (OSError, ValueError):
            saved = {}
        self.record("MQTT save stores no password without a user name", st == 200 and "password" not in saved, f"HTTP {st}")
        st, res = self.http_post("/system", {"action": "auth", "authEnabled": 1, "authUsername": "owner", "authPassword": ""})
        self.record("Enabling auth without an admin password is refused", st == 400 and not os.path.exists(users_path),
                    f"HTTP {st}, users.json created: {os.path.exists(users_path)}")
        st, res = self.http_post("/system", {"action": "auth", "authEnabled": 1, "authUsername": "owner", "authPassword": "pw-1"})
        users = {}
        try:
            with open(users_path) as f:
                users = json.load(f)
        except (OSError, ValueError):
            pass
        names = [u.get("username") for u in users.get("users", [])]
        self.record("Enabling auth with a password creates that admin only", st == 200 and names == ["owner"] and users.get("auth_enabled") is True,
                    f"HTTP {st}, users {names}")
        st, _ = self.http_post("/system", {"action": "auth", "authEnabled": 0})
        self.record("Auth can be turned off again (loopback is admin)", st == 200, f"HTTP {st}")
        for pth in (users_path, mqtt_path):
            if os.path.exists(pth):
                os.remove(pth)

        print("\n=======================================================")
        if self.failed == 0:
            print(f"  \033[92mALL {self.passed} CO-SIMULATION CHECKS PASSED!\033[0m")
        else:
            print(f"  \033[91m{self.failed} CHECKS FAILED out of {self.passed + self.failed}\033[0m")
        print("=======================================================\n")

        self.cleanup()

    def cleanup(self):
        if self.hub_proc:
            try:
                self.hub_proc.terminate()
                self.hub_proc.wait(timeout=1.0)
            except Exception:
                try: os.kill(self.hub_proc.pid, signal.SIGKILL)
                except: pass
        self.rf_router.stop()
        self.mock_ctrl.close()

if __name__ == "__main__":
    runner = CoSimulationRunner()
    runner.run()
    sys.exit(0 if runner.failed == 0 else 1)
