#!/usr/bin/env python3
"""
Host harness for hub_daemon tests: builds hub_daemon_test and the mock hardware library,
starts the daemon in dry-run mode on a temporary mock root (HARMONY_MOCK_DIR) with the sample
configuration from tests/fixtures/ha/sample_config, and gives the tests a plain-stdlib
WebSocket client and HTTP helpers.

Used by most daemon tests and record_fixtures.py. Pure stdlib.

Timing (every deadline on time.monotonic()):
- start(): waits up to HARMONY_TEST_START_S seconds (default 20, or start_timeout=) for
  GET /health, 1 s per probe; a daemon that does not come up raises with the end of its log.
- http_get()/http_post(): default timeout HARMONY_TEST_HTTP_TIMEOUT seconds (default 10); a
  test whose check is a time bound passes its own timeout=.
- stop(): SIGKILL to the daemon and to every process it started (plugins, scripts), then waits
  for it; raises when it is not reaped within 10 s (a port still bound would fail the next test).
- WsClient.recv_frame() keeps a frame that arrived in part across a timeout (the daemon sends
  the rest of a frame on a later main-loop pass); WsClient.drain() first waits for the answer
  to a ping of its own, so it returns only after the daemon handled everything sent before.
"""

import base64
import hashlib
import http.client
import json
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(TESTS_DIR, ".."))
BUILD_DIR = os.path.join(REPO_ROOT, "build", "tmp", "test_host")
HUB_BIN = os.path.join(BUILD_DIR, "hub_daemon_test")
MOCK_LIB = os.path.join(BUILD_DIR, "libmock_hardware.so")
# plugin sockets and logs of the harness daemon: short (a socket path has 108 bytes, a long
# checkout path did not fit) and one per checkout
PLUGIN_RUN_DIR = "/tmp/hhp-%s" % hashlib.sha1(BUILD_DIR.encode()).hexdigest()[:8]
# the folder an unpacked icon archive goes to (HARMONY_TMP_WWW): not the host's /tmp/www
TMP_WWW = "/tmp/hhw-%s" % hashlib.sha1(BUILD_DIR.encode()).hexdigest()[:8]
# the front light (hub_led.h): plain files here; without "led" the daemon has no light
LED_DIR = "/tmp/hhl-%s" % hashlib.sha1(BUILD_DIR.encode()).hexdigest()[:8]
SAMPLE_CONFIG = os.path.join(TESTS_DIR, "fixtures", "ha", "sample_config")

# How long start() waits for GET /health (a daemon under ASan or TSan on a loaded runner starts
# several times slower), and the default timeout of http_get()/http_post()
START_TIMEOUT_S = float(os.environ.get("HARMONY_TEST_START_S", "20"))
HTTP_TIMEOUT_S = float(os.environ.get("HARMONY_TEST_HTTP_TIMEOUT", "10"))

# Sources of the host build of hub_daemon (keep in sync with build/compile_all.sh;
# tests/run_tests.sh builds through build_hub_daemon_test)
HUB_DAEMON_SOURCES = [
    "hub_daemon.c", "http_server.c", "http_util.c", "http_auth.c", "http_api_auth.c", "http_oidc.c", "oidc_claims.c",
    "http_api_activities.c", "http_api_devices.c", "http_api_device_combine.c", "device_combine.c", "http_api_commands.c",
    "http_api_custom_icons.c", "icon_pack.c", "http_api_network.c", "hub_network_util.c", "wifi_config.c",
    "http_api_remotes.c", "http_api_ota.c", "http_api_backup.c", "backup_secrets.c", "http_api_system.c", "http_api_ssh_keys.c", "ssh_keys.c",
    "http_api_plugins.c", "plugin_mgr.c", "plugin_events.c", "plugin_ipc.c",
    "http_api_remote_plugins.c", "remote_plugin_pkg.c", "remote_plugin_catalog.c", "remote_plugin_gateway.c",
    "config_store.c", "bt_migrate.c", "remote_map_compact.c", "config_sanitize.c", "orchestrator.c",
    "orchestrator_queue.c", "sleep_timer.c", "activity_step_file.c", "hub_mqtt.c", "hub_mqtt_topics.c", "hub_mqtt_ha.c", "hub_ws.c", "hub_ntp.c",
    "resource_cache.c", "cJSON.c", "ir_encoder.c", "ir_i2s.c", "hw_action.c", "device_command.c", "hub_led_ack.c", "hub_led_night.c", "icon_trim.c", "hw_hold.c", "hw_macro.c", "bt_script.c",
    "ws_server.c", "state_watch.c", "device_state.c", "bt_ack.c", "bt_route.c", "bt_adapters.c", "hub_events.c", "hub_info.c", "hub_mdns.c", "hub_ssdp.c", "hbus_config.c", "hbus_server.c", "hub_cmd.c", "mfg_id.c", "mqtt_client.c", "sha256.c", "ota_verify.c", "tweetnacl.c",
    "timezone_db.c", "tls_client.c", "http_client.c", "net_action.c", "key_latency.c", "ha_catalog.c", "ha_bridge.c", "ha_bridge_daemon.c", "ha_command.c", "ha_command_daemon.c",
    "ota_autocheck.c", "ota_autocheck_daemon.c", "backup_gist.c", "backup_gist_daemon.c", "http_api_backup_gist.c",
]


def bearssl_host_lib():
    """Host libbearssl.a (tests/build_bearssl_host.sh builds it once per BearSSL commit)."""
    res = subprocess.run(["sh", os.path.join(TESTS_DIR, "build_bearssl_host.sh")],
                         capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        raise RuntimeError("host BearSSL build failed")
    return res.stdout.strip().splitlines()[-1]


HUB_FETCH = os.path.join(BUILD_DIR, "hub_fetch_test")


def build_hub_fetch_test(force=False):
    """Host hub_fetch (static host BearSSL): the daemon runs it for TLS (HARMONY_HUB_FETCH)."""
    src = os.path.join(REPO_ROOT, "payload", "source")
    srcs = [os.path.join(src, s) for s in ("hub_fetch.c", "backup_seal.c", "backup_seal.h", "tls_client.c", "http_client.c",
                                           "tls_client.h", "http_client.h")]
    if (os.path.exists(HUB_FETCH) and not force and
            all(os.path.getmtime(f) <= os.path.getmtime(HUB_FETCH) for f in srcs)):
        return HUB_FETCH
    os.makedirs(BUILD_DIR, exist_ok=True)
    cmd = ["gcc", "-Wall", "-O2", "-I" + src, "-I" + os.path.join(REPO_ROOT, "build", "tmp", "bearssl", "inc"),
           "-o", HUB_FETCH] + [f for f in srcs if f.endswith(".c")] + [bearssl_host_lib()]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        raise RuntimeError("hub_fetch_test compilation failed")
    return HUB_FETCH


def _sources_newer_than(out):
    """True when any daemon source or header is newer than the binary (a stale test binary
    silently tests old code)."""
    try:
        out_mtime = os.path.getmtime(out)
    except OSError:
        return True
    src_dir = os.path.join(REPO_ROOT, "payload", "source")
    for name in os.listdir(src_dir):
        if name.endswith((".c", ".h")) and os.path.getmtime(os.path.join(src_dir, name)) > out_mtime:
            return True
    return False


def _build_command_changed(out, cmd):
    """True when the binary was built with another command (other flags, sources or output):
    a binary left by a coverage or sanitizer build must not stand in for the plain one."""
    try:
        with open(out + ".cmd") as f:
            return f.read() != "\n".join(cmd)
    except OSError:
        return True


def build_hub_daemon_test(force=False, extra_cflags=None, out=HUB_BIN):
    """Compile the host daemon with -DTEST_HARNESS=1 (when missing, when a source changed, when
    the compile command changed, or with force)."""
    cmd = ["gcc", "-Wall", "-O2", "-g", "-Werror=implicit-function-declaration", "-DTEST_HARNESS=1",
           "-I" + os.path.join(REPO_ROOT, "payload", "source"),
           # plugin sockets and logs not in the host's /tmp/plugins
           '-DHARMONY_PLUGINS_RUN_DIR="%s"' % PLUGIN_RUN_DIR,
           '-DHARMONY_TMP_WWW="%s"' % TMP_WWW,
           '-DHUB_LED_SYSFS="%s/led"' % LED_DIR, '-DHUB_LED_BUSY_FILE="%s/busy"' % LED_DIR,
           '-DHUB_LED_STEADY_FILE="%s/steady"' % LED_DIR]
    # as on the Hub: no BearSSL in the daemon, TLS through hub_fetch (build_hub_fetch_test)
    cmd += ["-DNET_NO_TLS"]
    cmd += list(extra_cflags or [])
    cmd += [os.path.join(REPO_ROOT, "payload", "source", s) for s in HUB_DAEMON_SOURCES]
    cmd += ["-lpthread", "-lm", "-o", out]
    if (os.path.exists(out) and not force and not _sources_newer_than(out)
            and not _build_command_changed(out, cmd)):
        return out
    os.makedirs(BUILD_DIR, exist_ok=True)
    try:
        os.unlink(out + ".cmd")
    except OSError:
        pass
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        raise RuntimeError("hub_daemon_test compilation failed")
    with open(out + ".cmd", "w") as f:
        f.write("\n".join(cmd))
    return out


def build_mock_lib(force=False):
    src = os.path.join(TESTS_DIR, "mock_hardware", "mock_hardware.c")
    # rebuilt when the source is newer: a stale library tests old mock behaviour
    if os.path.exists(MOCK_LIB) and not force and os.path.getmtime(MOCK_LIB) >= os.path.getmtime(src):
        return MOCK_LIB
    os.makedirs(BUILD_DIR, exist_ok=True)
    cmd = ["gcc", "-Wall", "-O2", "-fPIC", "-shared",
           os.path.join(TESTS_DIR, "mock_hardware", "mock_hardware.c"), "-ldl", "-o", MOCK_LIB]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        raise RuntimeError("libmock_hardware.so compilation failed")
    return MOCK_LIB


class HubHarness:
    """A hub_daemon_test on its own mock root. Use as a context manager."""

    def __init__(self, port=8997, hub_bin=None, env=None, args=None, config_dir=SAMPLE_CONFIG,
                 log_path=None, host="127.0.0.1", extra_config_files=None, extra_data_files=None,
                 extra_root_files=None, dry_run=True, start_timeout=None):
        self.port = port
        self.start_timeout = START_TIMEOUT_S if start_timeout is None else float(start_timeout)
        # 127.0.0.2 is not trusted as loopback by http_auth, so auth tests use it
        self.host = host
        self.extra_config_files = dict(extra_config_files or {})
        self.extra_data_files = dict(extra_data_files or {})  # files under /data/harmony itself (mqtt.json)
        self.extra_root_files = dict(extra_root_files or {})  # files under /data (path relative to it)
        self.hub_bin = hub_bin or HUB_BIN
        self.extra_env = dict(env or {})
        self.extra_args = list(args or [])
        self.dry_run = dry_run
        self.config_dir = config_dir
        self.mock_dir = None
        self.proc = None
        self.log_path = log_path
        self.log_file = None

    @property
    def base_url(self):
        return "http://%s:%d" % (self.host, self.port)

    @property
    def data_dir(self):
        """The daemon's /data/harmony as seen on the host"""
        return os.path.join(self.mock_dir, "data", "harmony")

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, exc_type, *exc):
        try:
            self.stop()
        except RuntimeError:
            if exc_type is None:
                raise  # not over the test's own error
        return False

    def start(self):
        build_mock_lib()
        if self.hub_bin == HUB_BIN:
            build_hub_daemon_test()  # rebuilds when missing or older than a source
        elif not os.path.exists(self.hub_bin):
            raise RuntimeError("hub binary not found: %s" % self.hub_bin)
        self.mock_dir = tempfile.mkdtemp(prefix="hub_harness_")
        cfg = os.path.join(self.data_dir, "config")
        os.makedirs(cfg, exist_ok=True)
        for name in ("devices.json", "activities.json", "settings.json"):
            src = os.path.join(self.config_dir, name)
            if os.path.exists(src):
                shutil.copy(src, os.path.join(cfg, name))
        for name in (f"remote_slot{n}_map.json" for n in range(1, 7)):
            src = os.path.join(self.config_dir, name)
            if os.path.exists(src):
                shutil.copy(src, os.path.join(self.data_dir, name))
        for name, content in self.extra_config_files.items():
            with open(os.path.join(cfg, name), "w") as f:
                f.write(content if isinstance(content, str) else json.dumps(content))
        for name, content in self.extra_data_files.items():
            with open(os.path.join(self.data_dir, name), "w") as f:
                f.write(content if isinstance(content, str) else json.dumps(content))
        for name, content in self.extra_root_files.items():
            path = os.path.join(self.mock_dir, "data", name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                f.write(content if isinstance(content, str) else json.dumps(content))
        self._launch("wb")

    def restart(self, while_down=None):
        """Kills the daemon and starts it again on the same mock root: its files stay, /tmp too, as
        when it crashes. while_down() is called in between."""
        self._kill()
        if while_down:
            while_down()
        self._launch("ab")

    def _launch(self, log_mode):
        """Starts the daemon on the mock root and waits until it answers; cleans up when it does not"""
        env = os.environ.copy()
        env["HARMONY_MOCK_DIR"] = self.mock_dir
        env["HARMONY_MOCK_ROLE"] = "hub"
        env["LD_PRELOAD"] = MOCK_LIB
        env["HARMONY_HUB_FETCH"] = build_hub_fetch_test()
        env.update(self.extra_env)
        if self.log_path:
            self.log_file = open(self.log_path, log_mode)
            out = self.log_file
        else:
            out = subprocess.DEVNULL
        # Another daemon already on the port (a test left running, a second suite run) would
        # answer the health check while ours failed to bind: refuse to start instead.
        if _port_answers(self.host, self.port):
            self.stop()
            raise RuntimeError("port %d is already in use by another process" % self.port)
        cmd = [self.hub_bin]
        if self.dry_run:
            cmd.append("--dry-run")
        cmd.extend(["--port", str(self.port)] + self.extra_args)
        self.proc = subprocess.Popen(cmd, env=env, stdout=out, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + self.start_timeout
        while self.proc.poll() is None:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            # 1 s per probe: a probe sent while the daemon still initialises waits in the
            # listen backlog until the main loop runs, and must not eat the whole budget
            st, _ = self.http_get("/health", timeout=max(0.05, min(1.0, remaining)))
            if st == 200:
                if self.proc.poll() is not None:
                    break  # the answer came from another process
                return
            time.sleep(0.05)
        code = self.proc.poll()
        tail = self._log_tail()
        try:
            self.stop()
        except RuntimeError:
            pass
        raise RuntimeError("hub_daemon_test did not come up on port %d within %.0f s (%s)%s" % (
            self.port, self.start_timeout, "exit status %s" % code if code is not None else "still running",
            "\n--- end of its log ---\n" + tail if tail else ""))

    def _log_tail(self, nbytes=2048):
        """The last bytes of the daemon log (log_path), for error messages"""
        if not self.log_path:
            return ""
        try:
            if self.log_file:
                self.log_file.flush()
            with open(self.log_path, "rb") as f:
                f.seek(0, os.SEEK_END)
                f.seek(max(0, f.tell() - nbytes))
                return f.read().decode("utf-8", "replace")
        except (OSError, ValueError):
            return ""

    def stop(self):
        """Kills the daemon and everything it started, removes the mock root. Raises
        RuntimeError when the daemon is not reaped within 10 s (after the rest is cleaned up)."""
        try:
            self._kill()
        finally:
            if self.mock_dir and os.path.isdir(self.mock_dir):
                shutil.rmtree(self.mock_dir, ignore_errors=True)
            self.mock_dir = None

    def _kill(self):
        stuck = None
        if self.proc:
            kill_process_tree(self.proc.pid)
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                stuck = self.proc.pid
            self.proc = None
        if self.log_file:
            self.log_file.close()
            self.log_file = None
        if stuck is not None:
            raise RuntimeError("hub_daemon_test (pid %d) not reaped 10 s after SIGKILL" % stuck)

    def http_get(self, path, headers=None, timeout=None):
        """(status, parsed JSON or text); status 0 on a connection error or a timeout.
        timeout: seconds, HTTP_TIMEOUT_S (10) when None."""
        return _http(self.host, self.port, "GET", path, None, headers or {},
                     HTTP_TIMEOUT_S if timeout is None else timeout)

    def http_post(self, path, payload, headers=None, timeout=None, raw=None):
        """As http_get; payload is sent as JSON, or raw (bytes) as it is."""
        if timeout is None:
            timeout = HTTP_TIMEOUT_S
        data = raw if raw is not None else json.dumps(payload).encode("utf-8")
        hdrs = {"Content-Type": "application/json"}
        hdrs.update(headers or {})
        return _http(self.host, self.port, "POST", path, data, hdrs, timeout)

    def ws(self, path="/ws", headers=None, timeout=5.0):
        return WsClient(self.host, self.port, path, headers=headers, timeout=timeout)


def _proc_children():
    """{ppid: [pid, ...]} of every process in /proc"""
    kids = {}
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            with open("/proc/%s/stat" % name, "rb") as f:
                stat = f.read()
        except OSError:
            continue
        # "pid (comm) state ppid ...": comm may hold spaces and parentheses
        fields = stat[stat.rfind(b")") + 2:].split()
        if len(fields) > 1:
            kids.setdefault(int(fields[1]), []).append(int(name))
    return kids


def kill_process_tree(pid):
    """SIGKILL to pid and every live descendant (plugins call setsid(), so a process group kill
    misses them; system() and popen() children too). The tree is stopped (SIGSTOP) first so
    nothing forks while it is collected. Does not wait for pid."""
    try:
        os.kill(pid, signal.SIGSTOP)
    except OSError:
        return  # gone already (its children, if any, belong to init now)
    tree = [pid]
    for _ in range(5):  # a child forked just before its parent stopped: look again
        kids = _proc_children()
        found = [pid]
        i = 0
        while i < len(found):
            for k in kids.get(found[i], []):
                if k not in found:
                    found.append(k)
            i += 1
        new = [p for p in found if p not in tree]
        for p in new:
            try:
                os.kill(p, signal.SIGSTOP)
            except OSError:
                pass
        tree += new
        if not new:
            break
    for p in tree:
        try:
            os.kill(p, signal.SIGKILL)
        except OSError:
            pass


def _port_answers(host, port):
    """True when something accepts TCP connections on host:port"""
    try:
        s = socket.create_connection((host, port), timeout=0.5, source_address=source_address_for(host))
        s.close()
        return True
    except OSError:
        return False


def source_address_for(host):
    """Connecting to 127.0.0.2 from the default source gives the peer 127.0.0.1, which the
    daemon trusts as loopback: bind the client to the same address to be seen as 127.0.0.2."""
    return (host, 0) if host != "127.0.0.1" else None


def _http(host, port, method, path, data, headers, timeout):
    """(status, parsed JSON or text); status 0 on a connection error"""
    try:
        conn = http.client.HTTPConnection(host, port, timeout=timeout, source_address=source_address_for(host))
        conn.request(method, path, body=data, headers=headers)
        r = conn.getresponse()
        body = r.read().decode("utf-8", "replace")
        conn.close()
        try:
            return r.status, json.loads(body)
        except ValueError:
            return r.status, body
    except Exception as e:
        return 0, str(e)


class WsHandshakeError(Exception):
    def __init__(self, status, headers):
        Exception.__init__(self, "WebSocket upgrade refused: %s" % status)
        self.status = status
        self.headers = headers


# msgId of the pings drain() sends (above any id a test uses; cJSON keeps it as an int)
DRAIN_MSGID_BASE = 2000000000


class WsClient:
    """Minimal RFC 6455 client: text frames, ping/pong, close. Client frames are masked.

    Every wait has a deadline on time.monotonic(). A frame that arrived in part stays in
    self.buf across a timeout and is completed by the next read."""

    def __init__(self, host, port, path="/ws", headers=None, timeout=5.0):
        self.sock = socket.create_connection((host, port), timeout=timeout, source_address=source_address_for(host))
        self.timeout = timeout
        self.path = path
        self.buf = b""
        # drain() sends its ping only on hub_daemon's /ws (the legacy HBUS port speaks another
        # protocol); its answers that come after drain() gave up are dropped by recv_json()
        self.drain_sentinel = path.startswith("/ws")
        self._drain_n = 0
        self._drain_ids = set()
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = ("GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n" % (path, host, port, key))
        for k, v in (headers or {}).items():
            req += "%s: %s\r\n" % (k, v)
        req += "\r\n"
        self.sock.sendall(req.encode("utf-8"))
        resp = b""
        while b"\r\n\r\n" not in resp:
            chunk = self.sock.recv(4096)
            if not chunk:
                break
            resp += chunk
        head, _, rest = resp.partition(b"\r\n\r\n")
        lines = head.decode("utf-8", "replace").split("\r\n")
        self.status = int(lines[0].split(" ")[1]) if len(lines[0].split(" ")) > 1 else 0
        self.headers = {}
        for ln in lines[1:]:
            if ":" in ln:
                k, v = ln.split(":", 1)
                self.headers[k.strip().lower()] = v.strip()
        if self.status != 101:
            self.sock.close()
            raise WsHandshakeError(self.status, self.headers)
        self.buf = rest

    def _fill(self, n, deadline):
        """Reads until self.buf holds at least n bytes; raises socket.timeout at the deadline
        with what came so far kept in self.buf."""
        while len(self.buf) < n:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise socket.timeout()
            self.sock.settimeout(remaining)
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("socket closed")
            self.buf += chunk

    def _read_exact(self, n, deadline):
        """n bytes taken from the stream (kept for callers of the old API; recv_frame() does not
        use it, since a timeout between two calls loses the bytes already taken)."""
        self._fill(n, deadline)
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def recv_frame(self, timeout=None):
        """Returns (opcode, payload bytes) or None on timeout. Nothing is taken from the
        buffer before the whole frame is there, so a timeout in the middle of a frame leaves
        it for the next call."""
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        try:
            self._fill(2, deadline)
            b0, b1 = self.buf[0], self.buf[1]
            opcode = b0 & 0x0F
            masked = b1 & 0x80
            ln = b1 & 0x7F
            hlen = 2 + (2 if ln == 126 else 8 if ln == 127 else 0) + (4 if masked else 0)
            self._fill(hlen, deadline)
            if ln == 126:
                ln = struct.unpack("!H", self.buf[2:4])[0]
            elif ln == 127:
                ln = struct.unpack("!Q", self.buf[2:10])[0]
            mask = self.buf[hlen - 4:hlen] if masked else None
            self._fill(hlen + ln, deadline)
        except socket.timeout:
            return None
        data, self.buf = self.buf[hlen:hlen + ln], self.buf[hlen + ln:]
        if mask:
            data = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
        return opcode, data

    def _recv_json(self, timeout):
        """Next text frame as JSON, late drain() pongs included"""
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            fr = self.recv_frame(remaining)
            if fr is None:
                return None
            op, data = fr
            if op == 0x1:
                try:
                    return json.loads(data.decode("utf-8", "replace"))
                except ValueError:
                    continue
            if op == 0x9:
                self.send_frame(0xA, data)
            if op == 0x8:
                raise ConnectionError("close frame")

    def _is_drain_reply(self, msg):
        return (isinstance(msg, dict) and msg.get("type") == "pong"
                and msg.get("msgId") in self._drain_ids)

    def recv_json(self, timeout=None):
        """Next text frame parsed as JSON (pings are answered, pongs skipped); None on timeout.
        The answer to a ping drain() sent is never returned."""
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        while True:
            msg = self._recv_json(max(0.0, deadline - time.monotonic()))
            if msg is None:
                return None
            if self._is_drain_reply(msg):
                self._drain_ids.discard(msg.get("msgId"))
                continue
            return msg

    def wait_for(self, msg_type, timeout=5.0, where=None):
        """Collects frames until one with type == msg_type (and where(msg) true); returns
        (match, all frames seen including it), match None on timeout."""
        seen = []
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None, seen
            msg = self.recv_json(remaining)
            if msg is None:
                return None, seen
            seen.append(msg)
            if msg.get("type") == msg_type and (where is None or where(msg)):
                return msg, seen

    def drain(self, quiet=0.3, sentinel=None, sentinel_timeout=5.0):
        """Reads and returns every frame up to now: first until the answer to a ping of its own
        (the daemon answers in order, so whatever it queued for this client before it read the
        ping comes before; up to sentinel_timeout seconds), then until no frame arrives for
        `quiet` seconds (events that other threads raise a bit later).

        Before, only the quiet gap ended it: a runner paused for longer than `quiet` ended the
        drain early and the previous step's events landed in the next wait. sentinel=False
        gives the old behaviour; the default (None) sends the ping on /ws connections only.
        The ping's answer is never returned, here or later."""
        seen = []
        use = self.drain_sentinel if sentinel is None else sentinel
        if use:
            self._drain_n += 1
            mid = DRAIN_MSGID_BASE + self._drain_n
            try:
                self.send_json({"action": "ping", "msgId": mid})
                self._drain_ids.add(mid)
            except OSError:
                use = False  # the reads below report the closed connection as before
        if use:
            deadline = time.monotonic() + max(sentinel_timeout, quiet)
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                msg = self._recv_json(remaining)
                if msg is None:
                    break
                if self._is_drain_reply(msg):
                    self._drain_ids.discard(msg.get("msgId"))
                    if msg.get("msgId") == mid:
                        break
                    continue
                seen.append(msg)
        while True:
            msg = self.recv_json(quiet)
            if msg is None:
                return seen
            seen.append(msg)

    def send_frame(self, opcode, data=b""):
        mask = os.urandom(4)
        hdr = bytes([0x80 | opcode])
        ln = len(data)
        if ln < 126:
            hdr += bytes([0x80 | ln])
        elif ln < 65536:
            hdr += bytes([0x80 | 126]) + struct.pack("!H", ln)
        else:
            hdr += bytes([0x80 | 127]) + struct.pack("!Q", ln)
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
        self.sock.sendall(hdr + mask + masked)

    def send_text(self, text):
        self.send_frame(0x1, text.encode("utf-8"))

    def send_json(self, obj):
        self.send_text(json.dumps(obj))

    def ping(self, data=b""):
        self.send_frame(0x9, data)

    def close(self):
        try:
            self.send_frame(0x8, b"")
        except Exception:
            pass
        try:
            self.sock.close()
        except Exception:
            pass


if __name__ == "__main__":
    build_mock_lib()
    build_hub_daemon_test(force="--force" in sys.argv)
    print(HUB_BIN)
