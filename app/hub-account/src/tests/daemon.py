"""Isolated side of daemon.rs. The only I/O to the desktop is a private pipe."""
import json
import socket
import sys
import tempfile

sys.path.insert(0, "/test/tests")
import hub_harness as hh  # noqa: E402
from test_mdns import MDNS_PORT, UNIT_ID, mfg_blob, wait_running  # noqa: E402


def dispatch(hub, request):
    if "mdns" in request:
        # Send the desktop query as-is. The host test daemon must never bind
        # the real multicast responder port or answer a physical device.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(2)
            sock.connect(("127.0.0.1", MDNS_PORT))
            sock.send(bytes(request["mdns"]))
            return list(sock.recv(4096))

    headers = {"Content-Type": "application/json"}
    if request.get("token"):
        headers["Authorization"] = "Bearer " + request["token"]
    if request["method"] == "WS":
        try:
            ws = hub.ws(headers=headers)
        except hh.WsHandshakeError as err:
            return err.status, {}
        ws.close()
        return ws.status, {}
    body = request.get("body")
    return hh._http(hub.host, hub.port, request["method"], request["path"],
                    body.encode("utf-8") if body else None, headers, 4)


def main():
    # No TLS downloads or cross toolchain needed. All tested routes are local.
    hh.build_hub_fetch_test = lambda: "/bin/false"
    with tempfile.NamedTemporaryFile() as factory:
        factory.write(mfg_blob(UNIT_ID))
        factory.flush()
        args = ["--mfg-file", factory.name, "--mdns-port", str(MDNS_PORT)]
        # The daemon trusts 127.0.0.1 automatically. The harness binds BOTH
        # ends to 127.0.0.2 so these calls exercise real account checks.
        with hh.HubHarness(host="127.0.0.2", port=9201, args=args) as hub:
            if not wait_running(hub):
                raise RuntimeError("No test mDNS responder")
            for line in sys.stdin:
                # Responses may carry test credentials. Never log either stream.
                print(json.dumps(dispatch(hub, json.loads(line))), flush=True)


if __name__ == "__main__":
    main()
