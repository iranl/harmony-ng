"""Export an opted-in Hub device's raw Pronto commands for the Touch."""

import argparse
import json
import runpy
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hub_devices", type=Path)
    parser.add_argument("touch_config", type=Path)
    parser.add_argument("touch_device_id")
    parser.add_argument("output_directory", type=Path)
    args = parser.parse_args()

    def read_json(path):
        return json.loads(path.read_text(encoding="utf-8-sig"))

    hub = read_json(args.hub_devices)
    hub_devices = hub["devices"] if isinstance(hub, dict) else hub
    touch_devices = read_json(args.touch_config)["devices"]
    matches = [d for d in touch_devices if str(d["id"]) == args.touch_device_id]
    if len(matches) != 1 or not 1 <= len(args.touch_device_id.encode()) <= 7:
        parser.error("Expected one matching Touch device ID")
    touch = matches[0]
    matches = [d for d in hub_devices if d.get("name") == touch["name"]]
    if len(matches) != 1:
        parser.error("Expected one Hub device with the exact synced device name")
    commands = {}
    for cmd in matches[0].get("commands", []):
        commands.setdefault(cmd["name"], []).append(cmd)
    pack = runpy.run_path(str(Path(__file__).with_name("build-touch-local-ir-command.py")))["pack_pronto_with_repeats"]
    output = args.output_directory / args.touch_device_id.encode().hex()
    exported = 0
    for label in dict.fromkeys(touch.get("commands", [])):
        if not label:
            continue
        matching = commands.get(label, [])
        if len(matching) != 1 or len(label.encode()) > 22:
            print(f"Skipped {label}: no unique exact Hub command")
            continue
        cmd = matching[0]
        if str(cmd.get("transport", "ir")).lower() != "ir":
            print(f"Skipped {label}: non-IR transport")
            continue
        try:
            repeats = int(cmd.get("repeats") or 1)
            if not 1 <= repeats <= 10:
                raise ValueError("repeat count out of range")
            frame, used_repeats = pack(cmd.get("raw") or cmd.get("keyCode") or "", repeats)
        except (ValueError, TypeError) as error:
            print(f"Skipped {label}: {error}")
            continue
        if used_repeats < repeats:
            print(f"Reduced {label} repeats from {repeats} to {used_repeats} to fit the Touch transmitter buffer")
        output.mkdir(parents=True, exist_ok=True)
        (output / (label.encode().hex() + ".bin")).write_bytes(frame)
        exported += 1
    print(f"Exported {exported} command(s) for {touch['name']}")
    return 0 if exported else 1


if __name__ == "__main__":
    raise SystemExit(main())
